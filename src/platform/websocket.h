// websocket.h - a WebSocket client (RFC 6455), ws:// and wss://.
//
// Gifu has no TLS library of its own: on Windows the system's WinHTTP makes the
// connection, elsewhere wss:// goes through the system's `openssl s_client` (the
// certificate is checked against the system's store, the name against the host)
// and ws:// through a plain socket, with the framing done here.
// Calls block: one thread may receive while another sends.
#pragma once

#include "base/str.h"

typedef struct WebSocket WebSocket;

// NULL with `error` set (never the URL itself: its path may hold a key).
WebSocket *websocket_connect(StringView url, String *error);
// One text message. Safe to call while another thread receives.
bool websocket_send_text(WebSocket *ws, StringView text);
// Waits for the next message (text or binary, fragments joined) into `message`.
// False: the connection is closed or failed (`error` says which).
bool websocket_receive(WebSocket *ws, String *message, String *error);
// Closes and frees. Not while another thread is inside a call.
void websocket_close(WebSocket *ws);

// ---- the parts shared by the systems (websocket_common.c; exposed for tests) ----

typedef struct WsUrl {
    bool secure;        // wss://
    String host;
    i32 port;
    String path;        // with the query; "/" when the URL has none
} WsUrl;

NODISCARD bool ws_url_parse(StringView url, WsUrl *out);
void ws_url_free(WsUrl *url);

enum {
    WS_OP_CONTINUATION = 0x0,
    WS_OP_TEXT = 0x1,
    WS_OP_BINARY = 0x2,
    WS_OP_CLOSE = 0x8,
    WS_OP_PING = 0x9,
    WS_OP_PONG = 0xA,
};

// A whole client frame (FIN set, masked with `mask`), appended to `out`.
void ws_frame_encode(u8 opcode, StringView payload, const u8 mask[4], String *out);
// The frame at the front of `data` as a server sends it (not masked). Returns the
// bytes it takes, 0 when more bytes are needed, -1 when it is not a valid frame.
isize ws_frame_decode(StringView data, bool *fin, u8 *opcode, StringView *payload);
// The Sec-WebSocket-Accept a server must answer for `key` (the request's Sec-WebSocket-Key).
String ws_accept_key(StringView key);
// The request that opens the connection (GET ... Upgrade: websocket).
String ws_handshake_request(const WsUrl *url, StringView key);
// Checks the server's answer (status line and headers, up to the empty line).
NODISCARD bool ws_handshake_check(StringView response, StringView key, String *error);
