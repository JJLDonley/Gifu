// WebSocket client on Linux and macOS: ws:// over a socket, wss:// through the
// system's `openssl s_client` (TLS, the certificate checked against the system's
// store and the server's name), with the handshake and the frames done here.
#include "platform/websocket.h"

#include "base/codec.h"
#include "platform/process.h"
#include "platform/thread.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <netdb.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0   // macOS: SO_NOSIGPIPE on the socket instead
#endif
#ifndef SOCK_CLOEXEC
#define SOCK_CLOEXEC 0
#endif

struct WebSocket {
    int fd;             // ws://, else -1
    Process *tls;       // wss://: openssl s_client, spoken to through its pipes
    Mutex send_lock;
    String pending;     // bytes received and not yet read as frames
    bool closed;
};

static void set_error(String *error, const char *text) {
    if (!error) return;
    string_clear(error);
    string_push_cstr(error, text);
}

static bool raw_write(WebSocket *ws, StringView data) {
    if (ws->tls) return process_write(ws->tls, data);
    while (data.len > 0) {
        ssize_t n = send(ws->fd, data.data, (size_t)data.len, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        data = sv_drop(data, (isize)n);
    }
    return true;
}

static isize raw_read(WebSocket *ws, char *buffer, isize capacity) {
    if (ws->tls) return process_read_stdout(ws->tls, buffer, capacity);
    for (;;) {
        ssize_t n = recv(ws->fd, buffer, (size_t)capacity, 0);
        if (n < 0 && errno == EINTR) continue;
        return (isize)n;
    }
}

static void random_bytes(u8 *out, isize count) {
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    isize got = 0;
    if (fd >= 0) {
        while (got < count) {
            ssize_t n = read(fd, out + got, (size_t)(count - got));
            if (n <= 0) break;
            got += n;
        }
        close(fd);
    }
    for (; got < count; ++got) out[got] = (u8)rand();   // no /dev/urandom: the mask need not be secret from the server
}

static bool send_frame(WebSocket *ws, u8 opcode, StringView payload) {
    u8 mask[4];
    random_bytes(mask, 4);
    String frame = { 0 };
    ws_frame_encode(opcode, payload, mask, &frame);
    mutex_lock(&ws->send_lock);
    bool ok = !ws->closed && raw_write(ws, string_sv(&frame));
    mutex_unlock(&ws->send_lock);
    string_free(&frame);
    return ok;
}

// connect() with a time limit: a server that never answers would otherwise hold the caller for minutes.
enum { CONNECT_SECONDS = 20 };

static bool connect_within(int fd, const struct sockaddr *address, socklen_t size, int seconds) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0) return connect(fd, address, size) == 0;
    bool ok = connect(fd, address, size) == 0;
    if (!ok && errno == EINPROGRESS) {
        struct pollfd wait = { .fd = fd, .events = POLLOUT };
        int ready, failure = 0;
        socklen_t length = sizeof(failure);
        do ready = poll(&wait, 1, seconds * 1000);
        while (ready < 0 && errno == EINTR);
        ok = ready == 1 && getsockopt(fd, SOL_SOCKET, SO_ERROR, &failure, &length) == 0 && failure == 0;
    }
    fcntl(fd, F_SETFL, flags);
    return ok;
}

static int tcp_connect(const WsUrl *url, String *error) {
    struct addrinfo hints = { .ai_socktype = SOCK_STREAM, .ai_family = AF_UNSPEC }, *list = NULL;
    char port[16];
    snprintf(port, sizeof(port), "%d", url->port);
    if (getaddrinfo(string_cstr(&url->host), port, &hints, &list) != 0 || !list) {
        set_error(error, "cannot connect: the server's name was not found");
        return -1;
    }
    int fd = -1;
    for (struct addrinfo *a = list; a && fd < 0; a = a->ai_next) {
        fd = socket(a->ai_family, a->ai_socktype | SOCK_CLOEXEC, a->ai_protocol);
#ifdef SO_NOSIGPIPE
        if (fd >= 0) setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &(int){ 1 }, sizeof(int));
#endif
        if (fd >= 0 && !connect_within(fd, a->ai_addr, a->ai_addrlen, CONNECT_SECONDS)) {
            close(fd);
            fd = -1;
        }
    }
    freeaddrinfo(list);
    if (fd < 0) set_error(error, "cannot connect: the server cannot be reached");
    return fd;
}

// What `openssl s_client` said when it gave up, in a few words.
static void tls_error(Process *tls, String *error) {
    char buffer[4096];
    String said = { 0 };
    for (isize n; (n = process_read_stderr(tls, buffer, sizeof(buffer))) > 0 && said.len < 16384;) string_push(&said, sv_from_parts(buffer, n));
    StringView all = string_sv(&said);
    const char *why = sv_find(all, SV("ertificate")) >= 0 || sv_find(all, SV("erif")) >= 0 ? "the server's certificate was not accepted"
                      : sv_find(all, SV("etaddrinfo")) >= 0 || sv_find(all, SV("ame or service")) >= 0 ? "the server's name was not found"
                                                                                                   : "the server cannot be reached";
    if (error) {
        string_clear(error);
        string_pushf(error, "cannot connect: %s", why);
    }
    string_free(&said);
}

WebSocket *websocket_connect(StringView url_text, String *error) {
    WsUrl url;
    if (!ws_url_parse(url_text, &url)) {
        set_error(error, "not a ws:// or wss:// address");
        return NULL;
    }
    WebSocket *ws = calloc(1, sizeof(WebSocket));
    if (!ws) abort();
    ws->fd = -1;
    mutex_init(&ws->send_lock);
    bool ok = false;
    if (url.secure) {
        String target = string_format(SV_FMT ":%d", SV_ARG(string_sv(&url.host)), url.port);
        StringView args[] = {
            SV("s_client"), SV("-quiet"), SV("-verify_return_error"), SV("-verify_hostname"), string_sv(&url.host),
            SV("-servername"), string_sv(&url.host), SV("-connect"), string_sv(&target),
        };
        ProcessSpec spec = { SV("openssl"), args, countof(args), SV_NULL, NULL, 0 };
        String spawn_error = { 0 };
        ws->tls = process_spawn(&spec, &spawn_error);
        if (!ws->tls) set_error(error, "cannot connect: wss:// needs the openssl program, which is not installed");
        string_free(&spawn_error);
        string_free(&target);
        ok = ws->tls != NULL;
    } else {
        ws->fd = tcp_connect(&url, error);
        ok = ws->fd >= 0;
    }
    if (ok) {
        u8 nonce[16];
        random_bytes(nonce, sizeof(nonce));
        String key = { 0 };
        base64_encode(sv_from_parts((const char *)nonce, sizeof(nonce)), &key);
        String request = ws_handshake_request(&url, string_sv(&key));
        ok = raw_write(ws, string_sv(&request));
        // The answer ends at the first empty line; what follows is already frames.
        isize end = -1;
        char buffer[4096];
        while (ok && (end = sv_find(string_sv(&ws->pending), SV("\r\n\r\n"))) < 0 && ws->pending.len < 65536) {
            isize n = raw_read(ws, buffer, sizeof(buffer));
            if (n <= 0) break;
            string_push(&ws->pending, sv_from_parts(buffer, n));
        }
        if (!ok || end < 0) {
            if (ws->tls) tls_error(ws->tls, error);
            else set_error(error, "cannot connect: the server closed the connection");
            ok = false;
        } else {
            ok = ws_handshake_check(sv_take(string_sv(&ws->pending), end + 2), string_sv(&key), error);
            String rest = string_from(sv_drop(string_sv(&ws->pending), end + 4));
            string_free(&ws->pending);
            ws->pending = rest;
        }
        string_free(&request);
        string_free(&key);
    }
    ws_url_free(&url);
    if (!ok) {
        websocket_close(ws);
        return NULL;
    }
    return ws;
}

bool websocket_send_text(WebSocket *ws, StringView text) { return send_frame(ws, WS_OP_TEXT, text); }

bool websocket_receive(WebSocket *ws, String *message, String *error) {
    string_clear(message);
    bool in_message = false;
    char buffer[16384];
    for (;;) {
        bool fin = false;
        u8 opcode = 0;
        StringView payload = { 0 };
        isize used = ws_frame_decode(string_sv(&ws->pending), &fin, &opcode, &payload);
        if (used < 0) {
            set_error(error, "the connection ended: the server sent something that is not a WebSocket frame");
            return false;
        }
        if (used == 0) {
            isize n = raw_read(ws, buffer, sizeof(buffer));
            if (n <= 0) {
                set_error(error, "the connection was lost");
                return false;
            }
            string_push(&ws->pending, sv_from_parts(buffer, n));
            continue;
        }
        bool done = false, closed = false;
        if (opcode == WS_OP_TEXT || opcode == WS_OP_BINARY || (opcode == WS_OP_CONTINUATION && in_message)) {
            if (opcode != WS_OP_CONTINUATION) string_clear(message);
            string_push(message, payload);
            in_message = !fin;
            done = fin;
        } else if (opcode == WS_OP_PING) {
            String copy = string_from(payload);
            send_frame(ws, WS_OP_PONG, string_sv(&copy));
            string_free(&copy);
        } else if (opcode == WS_OP_CLOSE) {
            if (error) {
                string_clear(error);
                string_push_cstr(error, "closed by the server");
                if (payload.len > 2) string_pushf(error, ": " SV_FMT, SV_ARG(sv_drop(payload, 2)));
            }
            String copy = string_from(sv_take(payload, MIN(payload.len, 2)));
            send_frame(ws, WS_OP_CLOSE, string_sv(&copy));
            string_free(&copy);
            closed = true;
        }
        String rest = string_from(sv_drop(string_sv(&ws->pending), used));
        string_free(&ws->pending);
        ws->pending = rest;
        if (closed) return false;
        if (done) return true;
    }
}

void websocket_close(WebSocket *ws) {
    if (!ws) return;
    if (ws->fd >= 0 || ws->tls) {
        u8 status[2] = { 0x03, 0xe8 };   // 1000: normal
        send_frame(ws, WS_OP_CLOSE, sv_from_parts((const char *)status, 2));
    }
    mutex_lock(&ws->send_lock);
    ws->closed = true;
    mutex_unlock(&ws->send_lock);
    if (ws->fd >= 0) {
        shutdown(ws->fd, SHUT_RDWR);
        close(ws->fd);
    }
    if (ws->tls) process_destroy(ws->tls);
    mutex_destroy(&ws->send_lock);
    string_free(&ws->pending);
    free(ws);
}
