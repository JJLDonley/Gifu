#include "engine/katago_remote.h"

#include "platform/os.h"
#include "platform/thread.h"
#include "platform/websocket.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// One line from stdin, without its line end, of any length. False at the end of the input.
static bool read_line(String *line) {
    string_clear(line);
    char buffer[8192];
    bool any = false;
    while (fgets(buffer, sizeof(buffer), stdin)) {
        any = true;
        isize n = (isize)strlen(buffer);
        bool whole = n > 0 && buffer[n - 1] == '\n';
        while (n > 0 && (buffer[n - 1] == '\n' || buffer[n - 1] == '\r')) --n;
        string_push(line, sv_from_parts(buffer, n));
        if (whole) return true;
    }
    return any;
}

static i32 answers_main(void *arg) {
    WebSocket *ws = arg;
    String message = { 0 }, error = { 0 };
    while (websocket_receive(ws, &message, &error)) {
        // A message is one answer, or several separated by line ends.
        StringView rest = string_sv(&message);
        while (rest.len) {
            StringView line = sv_trim(sv_chop_line(&rest));
            if (!line.len) continue;
            fwrite(line.data, 1, (size_t)line.len, stdout);
            fputc('\n', stdout);
        }
        fflush(stdout);
    }
    fprintf(stderr, "remote KataGo: %s\n", string_cstr(&error));
    fflush(stderr);
    exit(3);   // the reader of our output sees it end: the connection is gone
    return 0;
}

int katago_remote_bridge_main(void) {
    os_stdio_plain();
    String url = { 0 }, error = { 0 };
    if (!read_line(&url)) {
        string_free(&url);
        return 2;
    }
    WebSocket *ws = websocket_connect(string_sv(&url), &error);
    // The address is not needed again: wipe our copy of the key.
    if (url.data) memset(url.data, 0, (size_t)url.len);
    string_free(&url);
    if (!ws) {
        fprintf(stderr, "remote KataGo: %s\n", string_cstr(&error));
        string_free(&error);
        return 2;
    }
    string_free(&error);
    puts(KATAGO_REMOTE_CONNECTED);
    fflush(stdout);
    Thread answers;
    if (!thread_start(&answers, answers_main, ws)) return 2;
    thread_detach(&answers);
    String line = { 0 };
    int result = 0;   // our input ended: whoever started us is done (the answers thread ends with the process)
    while (read_line(&line)) {
        if (!line.len) continue;
        if (!websocket_send_text(ws, string_sv(&line))) {
            fprintf(stderr, "remote KataGo: the connection was lost\n");
            result = 3;
            break;
        }
    }
    string_free(&line);
    return result;
}
