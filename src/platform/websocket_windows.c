// WebSocket client on Windows: WinHTTP makes the connection (TLS and the
// certificate check are the system's) and frames the messages.
#include "platform/websocket.h"

#include "platform/os.h"
#include "platform/thread.h"

#include <windows.h>
#include <winhttp.h>

#include <stdlib.h>

struct WebSocket {
    HINTERNET session, connection, socket;
    Mutex send_lock;
};

static void set_error(String *error, const char *what, DWORD code) {
    if (!error) return;
    string_clear(error);
    const char *why = code == ERROR_WINHTTP_NAME_NOT_RESOLVED    ? "the server's name was not found"
                      : code == ERROR_WINHTTP_CANNOT_CONNECT     ? "the server cannot be reached"
                      : code == ERROR_WINHTTP_TIMEOUT            ? "the server did not answer in time"
                      : code == ERROR_WINHTTP_SECURE_FAILURE     ? "the server's certificate was not accepted"
                      : code == ERROR_WINHTTP_CONNECTION_ERROR   ? "the connection was lost"
                      : code == ERROR_WINHTTP_OPERATION_CANCELLED ? "the connection was closed"
                                                                  : NULL;
    if (why) string_pushf(error, "%s: %s", what, why);
    else string_pushf(error, "%s (Windows error %lu)", what, (unsigned long)code);
}

WebSocket *websocket_connect(StringView url_text, String *error) {
    WsUrl url;
    if (!ws_url_parse(url_text, &url)) {
        if (error) {
            string_clear(error);
            string_push_cstr(error, "not a ws:// or wss:// address");
        }
        return NULL;
    }
    WebSocket *ws = calloc(1, sizeof(WebSocket));
    if (!ws) abort();
    wchar_t *host = os_utf8_to_wide(string_sv(&url.host)), *path = os_utf8_to_wide(string_sv(&url.path));
    HINTERNET request = NULL;
    DWORD failed = 0;
    const char *step = "cannot connect";
    ws->session = WinHttpOpen(L"Gifu", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ws->session) ws->session = WinHttpOpen(L"Gifu", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (ws->session) ws->connection = WinHttpConnect(ws->session, host, (INTERNET_PORT)url.port, 0);
    if (ws->connection) {
        request = WinHttpOpenRequest(ws->connection, L"GET", path, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                     url.secure ? WINHTTP_FLAG_SECURE : 0);
    }
    if (!request || !WinHttpSetOption(request, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, NULL, 0) ||
        !WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request, NULL)) {
        failed = GetLastError();
    } else {
        DWORD status = 0, size = sizeof(status);
        WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
                            WINHTTP_NO_HEADER_INDEX);
        if (status != 101) {
            if (error) {
                string_clear(error);
                string_pushf(error, "the server did not open a WebSocket (HTTP %lu)", (unsigned long)status);
            }
            step = NULL;
            failed = 1;
        } else {
            ws->socket = WinHttpWebSocketCompleteUpgrade(request, 0);
            if (!ws->socket) failed = GetLastError();
        }
    }
    if (request) WinHttpCloseHandle(request);
    free(host);
    free(path);
    ws_url_free(&url);
    if (failed || !ws->socket) {
        if (step) set_error(error, step, failed);
        if (ws->connection) WinHttpCloseHandle(ws->connection);
        if (ws->session) WinHttpCloseHandle(ws->session);
        free(ws);
        return NULL;
    }
    mutex_init(&ws->send_lock);
    return ws;
}

bool websocket_send_text(WebSocket *ws, StringView text) {
    mutex_lock(&ws->send_lock);
    DWORD result = WinHttpWebSocketSend(ws->socket, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE, (PVOID)text.data, (DWORD)text.len);
    mutex_unlock(&ws->send_lock);
    return result == NO_ERROR;
}

bool websocket_receive(WebSocket *ws, String *message, String *error) {
    string_clear(message);
    char buffer[16384];
    for (;;) {
        DWORD read = 0;
        WINHTTP_WEB_SOCKET_BUFFER_TYPE type = 0;
        DWORD result = WinHttpWebSocketReceive(ws->socket, buffer, sizeof(buffer), &read, &type);
        if (result != NO_ERROR) {
            set_error(error, "the connection ended", result);
            return false;
        }
        if (type == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) {
            USHORT status = 0;
            BYTE reason[124];
            DWORD reason_len = 0;
            WinHttpWebSocketQueryCloseStatus(ws->socket, &status, reason, sizeof(reason), &reason_len);
            if (error) {
                string_clear(error);
                string_push_cstr(error, "closed by the server");
                if (reason_len) string_pushf(error, ": %.*s", (int)reason_len, (const char *)reason);
            }
            return false;
        }
        string_push(message, sv_from_parts(buffer, (isize)read));
        if (type == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE || type == WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE) return true;
    }
}

void websocket_close(WebSocket *ws) {
    if (!ws) return;
    WinHttpWebSocketClose(ws->socket, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, NULL, 0);
    WinHttpCloseHandle(ws->socket);
    WinHttpCloseHandle(ws->connection);
    WinHttpCloseHandle(ws->session);
    mutex_destroy(&ws->send_lock);
    free(ws);
}
