// The parts of the WebSocket client that are the same on every system: the URL,
// the opening handshake's texts and the frames (RFC 6455).
#include "platform/websocket.h"

#include "base/codec.h"

#include <string.h>

bool ws_url_parse(StringView url, WsUrl *out) {
    *out = (WsUrl){ 0 };
    url = sv_trim(url);
    if (sv_starts_with(url, SV("wss://"))) {
        out->secure = true;
        url = sv_drop(url, 6);
    } else if (sv_starts_with(url, SV("ws://"))) {
        url = sv_drop(url, 5);
    } else {
        return false;
    }
    isize slash = sv_find(url, SV("/")), query = sv_find(url, SV("?"));
    isize end = slash >= 0 && (query < 0 || slash < query) ? slash : query >= 0 ? query : url.len;
    StringView authority = sv_take(url, end), rest = sv_drop(url, end);
    if (sv_find(authority, SV("@")) >= 0 || authority.len == 0) return false;   // no user:password in the URL
    StringView host = authority;
    i64 port = out->secure ? 443 : 80;
    if (sv_starts_with(authority, SV("["))) {   // [IPv6]:port
        isize close = sv_find(authority, SV("]"));
        if (close < 0) return false;
        host = sv_take(sv_drop(authority, 1), close - 1);
        StringView after = sv_drop(authority, close + 1);
        if (after.len && (!sv_starts_with(after, SV(":")) || !sv_parse_i64(sv_drop(after, 1), &port))) return false;
    } else {
        isize colon = sv_find(authority, SV(":"));
        if (colon >= 0) {
            host = sv_take(authority, colon);
            if (!sv_parse_i64(sv_drop(authority, colon + 1), &port)) return false;
        }
    }
    if (host.len == 0 || port < 1 || port > 65535) return false;
    for (isize i = 0; i < url.len; ++i) {
        if ((u8)url.data[i] <= 0x20 || url.data[i] == 0x7f) return false;   // no spaces or control characters anywhere
    }
    out->host = string_from(host);
    out->port = (i32)port;
    out->path = string_from(sv_starts_with(rest, SV("/")) ? rest : SV("/"));
    if (sv_starts_with(rest, SV("?"))) string_push(&out->path, rest);
    return true;
}

void ws_url_free(WsUrl *url) {
    string_free(&url->host);
    string_free(&url->path);
}

void ws_frame_encode(u8 opcode, StringView payload, const u8 mask[4], String *out) {
    string_push_char(out, (char)(0x80 | (opcode & 0x0f)));
    u64 n = (u64)payload.len;
    if (n < 126) {
        string_push_char(out, (char)(0x80 | n));
    } else if (n <= 0xffff) {
        string_push_char(out, (char)(0x80 | 126));
        string_push_char(out, (char)(n >> 8));
        string_push_char(out, (char)(n & 0xff));
    } else {
        string_push_char(out, (char)(0x80 | 127));
        for (i32 shift = 56; shift >= 0; shift -= 8) string_push_char(out, (char)((n >> shift) & 0xff));
    }
    string_push(out, sv_from_parts((const char *)mask, 4));
    isize start = out->len;
    string_push(out, payload);
    for (isize i = 0; i < payload.len; ++i) out->data[start + i] = (char)((u8)out->data[start + i] ^ mask[i & 3]);
}

isize ws_frame_decode(StringView data, bool *fin, u8 *opcode, StringView *payload) {
    if (data.len < 2) return 0;
    const u8 *b = (const u8 *)data.data;
    if (b[0] & 0x70) return -1;   // no extension was asked for
    if (b[1] & 0x80) return -1;   // a server does not mask
    *fin = (b[0] & 0x80) != 0;
    *opcode = b[0] & 0x0f;
    u64 n = b[1] & 0x7f;
    isize header = 2;
    if (n == 126) {
        if (data.len < 4) return 0;
        n = ((u64)b[2] << 8) | b[3];
        header = 4;
    } else if (n == 127) {
        if (data.len < 10) return 0;
        n = 0;
        for (i32 i = 0; i < 8; ++i) n = (n << 8) | b[2 + i];
        header = 10;
        if (n > (u64)1 << 31) return -1;   // nothing a KataGo answer comes near
    }
    if (*opcode >= 0x8 && (n > 125 || !*fin)) return -1;   // control frames are short and whole
    if ((u64)(data.len - header) < n) return 0;
    *payload = sv_from_parts(data.data + header, (isize)n);
    return header + (isize)n;
}

// ---- SHA-1, for the handshake's accept key only ----

static u32 rol(u32 v, i32 bits) { return (v << bits) | (v >> (32 - bits)); }

static void sha1(StringView text, u8 digest[20]) {
    u32 h[5] = { 0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u };
    u64 bits = (u64)text.len * 8;
    isize total = ((text.len + 8) / 64 + 1) * 64;
    for (isize offset = 0; offset < total; offset += 64) {
        u8 block[64];
        for (isize i = 0; i < 64; ++i) {
            isize at = offset + i;
            block[i] = at < text.len ? (u8)text.data[at] : at == text.len ? 0x80 : 0;
        }
        if (offset + 64 == total) {
            for (i32 i = 0; i < 8; ++i) block[56 + i] = (u8)(bits >> (56 - 8 * i));
        }
        u32 w[80];
        for (i32 i = 0; i < 16; ++i) w[i] = ((u32)block[4 * i] << 24) | ((u32)block[4 * i + 1] << 16) | ((u32)block[4 * i + 2] << 8) | block[4 * i + 3];
        for (i32 i = 16; i < 80; ++i) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        u32 a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (i32 i = 0; i < 80; ++i) {
            u32 f, k;
            if (i < 20) f = (b & c) | (~b & d), k = 0x5A827999u;
            else if (i < 40) f = b ^ c ^ d, k = 0x6ED9EBA1u;
            else if (i < 60) f = (b & c) | (b & d) | (c & d), k = 0x8F1BBCDCu;
            else f = b ^ c ^ d, k = 0xCA62C1D6u;
            u32 t = rol(a, 5) + f + e + k + w[i];
            e = d, d = c, c = rol(b, 30), b = a, a = t;
        }
        h[0] += a, h[1] += b, h[2] += c, h[3] += d, h[4] += e;
    }
    for (i32 i = 0; i < 5; ++i) {
        for (i32 k = 0; k < 4; ++k) digest[4 * i + k] = (u8)(h[i] >> (24 - 8 * k));
    }
}

String ws_accept_key(StringView key) {
    String joined = string_from(key);
    string_push(&joined, SV("258EAFA5-E914-47DA-95CA-C5AB0DC85B11"));
    u8 digest[20];
    sha1(string_sv(&joined), digest);
    string_free(&joined);
    String out = { 0 };
    base64_encode(sv_from_parts((const char *)digest, 20), &out);
    return out;
}

String ws_handshake_request(const WsUrl *url, StringView key) {
    String r = string_format("GET " SV_FMT " HTTP/1.1\r\nHost: " SV_FMT, SV_ARG(string_sv(&url->path)), SV_ARG(string_sv(&url->host)));
    if (url->port != (url->secure ? 443 : 80)) string_pushf(&r, ":%d", url->port);
    string_pushf(&r, "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: " SV_FMT
                     "\r\nSec-WebSocket-Version: 13\r\nUser-Agent: Gifu\r\n\r\n", SV_ARG(key));
    return r;
}

bool ws_handshake_check(StringView response, StringView key, String *error) {
    StringView rest = response, status = sv_trim(sv_chop_line(&rest));
    // "HTTP/1.1 101 Switching Protocols"
    StringView code = status;
    sv_chop_char(&code, ' ');
    if (!sv_starts_with(status, SV("HTTP/1.1 ")) || !sv_starts_with(code, SV("101"))) {
        if (error) {
            string_clear(error);
            string_pushf(error, "the server did not open a WebSocket (" SV_FMT ")", SV_ARG(sv_take(status, MIN(status.len, 60))));
        }
        return false;
    }
    String expect = ws_accept_key(key);
    bool accepted = false;
    while (rest.len) {
        StringView line = sv_trim(sv_chop_line(&rest));
        if (line.len > 21 && sv_eq_nocase(sv_take(line, 21), SV("sec-websocket-accept:"))) {
            accepted = sv_eq(sv_trim(sv_drop(line, 21)), string_sv(&expect));
        }
    }
    string_free(&expect);
    if (!accepted && error) {
        string_clear(error);
        string_push_cstr(error, "the server's WebSocket answer does not match the request");
    }
    return accepted;
}
