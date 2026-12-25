#include "engine/katago_remote.h"

#include "base/json.h"
#include "base/vec.h"
#include "engine/batch_analyzer.h"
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

// ---- One position at a time --------------------------------------------------------------------

// A string as JSON text.
static void json_write_string(StringView s, String *out) {
    string_push_char(out, '"');
    for (isize i = 0; i < s.len; ++i) {
        unsigned char c = (unsigned char)s.data[i];
        if (c == '"' || c == '\\') string_push_char(out, '\\'), string_push_char(out, (char)c);
        else if (c < 0x20) string_pushf(out, "\\u%04x", c);
        else string_push_char(out, (char)c);
    }
    string_push_char(out, '"');
}

void remote_pacer_init(RemotePacer *p, i32 limit) { *p = (RemotePacer){ .limit = limit < 1 ? 1 : limit > 64 ? 64 : limit }; }

static void query_free(RemoteQuery *q) {
    string_free(&q->line);
    string_free(&q->id);
}

void remote_pacer_free(RemotePacer *p) {
    vec_foreach(RemoteQuery, q, &p->waiting) query_free(q);
    vec_foreach(RemoteQuery, q, &p->open) query_free(q);
    vec_free(&p->waiting);
    vec_free(&p->open);
}

static void take_out(RemoteQueryVec *v, isize at) {
    query_free(&v->items[at]);
    for (isize i = at + 1; i < v->len; ++i) v->items[i - 1] = v->items[i];
    v->len--;
}

// Sends what the server has room for.
static void pump(RemotePacer *p, f64 now, StringVec *send) {
    while (p->open.len < p->limit && p->waiting.len > 0) {
        RemoteQuery q = p->waiting.items[0];
        for (isize i = 1; i < p->waiting.len; ++i) p->waiting.items[i - 1] = p->waiting.items[i];
        p->waiting.len--;
        vec_push(send, q.line);   // the list owns the text now
        q.line = (String){ 0 };
        q.heard = now;
        vec_push(&p->open, q);
    }
}

// What KataGo says of a query that was stopped before its search began.
static String no_results(const RemoteQuery *q) {
    String out = string_from(SV("{\"id\":"));
    json_write_string(string_sv(&q->id), &out);
    string_pushf(&out, ",\"isDuringSearch\":false,\"noResults\":true,\"turnNumber\":%d}", q->turn);
    return out;
}

static void stop_query(RemotePacer *p, StringView id, bool all, f64 now, bool *at_server, StringVec *print) {
    for (isize i = p->waiting.len - 1; i >= 0; --i) {
        if (!all && !sv_eq(string_sv(&p->waiting.items[i].id), id)) continue;
        vec_push(print, no_results(&p->waiting.items[i]));
        take_out(&p->waiting, i);
    }
    vec_foreach(RemoteQuery, q, &p->open) {
        if (!all && !sv_eq(string_sv(&q->id), id)) continue;
        *at_server = true;
        if (!q->stopped) q->stopped = true, q->heard = now;
    }
}

void remote_pacer_query(RemotePacer *p, StringView line, f64 now, StringVec *send, StringVec *print) {
    JsonDoc doc = { 0 };
    String error = { 0 };
    bool parsed = json_parse(line, &doc, &error);
    string_free(&error);
    JsonValue root = json_root(&doc);
    if (!parsed || !json_is_object(root)) {   // not ours to judge: the server says what is wrong with it
        vec_push(send, string_from(line));
        if (parsed) json_free(&doc);
        return;
    }
    StringView action = json_string(json_get(root, "action"), SV(""));
    if (json_exists(json_get(root, "action"))) {
        bool at_server = true;   // a question (the version...) goes at once
        if (sv_eq(action, SV("terminate"))) {
            at_server = false;
            stop_query(p, json_string(json_get(root, "terminateId"), SV("")), false, now, &at_server, print);
        } else if (sv_eq(action, SV("terminate_all"))) {
            at_server = false;
            stop_query(p, SV(""), true, now, &at_server, print);
        }
        if (at_server) vec_push(send, string_from(line));
        pump(p, now, send);
    } else {
        JsonValue turns = json_get(root, "analyzeTurns");
        RemoteQuery q = { .line = string_from(line), .id = string_from(json_string(json_get(root, "id"), SV(""))) };
        q.turn = (i32)(json_array_len(turns) > 0 ? json_int(json_array_first(turns), 0) : json_array_len(json_get(root, "moves")));
        vec_push(&p->waiting, q);
        pump(p, now, send);
    }
    json_free(&doc);
}

void remote_pacer_answer(RemotePacer *p, StringView line, f64 now, StringVec *send) {
    JsonDoc doc = { 0 };
    String error = { 0 };
    bool parsed = json_parse(line, &doc, &error);
    string_free(&error);
    if (!parsed) return;
    JsonValue root = json_root(&doc);
    StringView id = json_string(json_get(root, "id"), SV(""));
    bool last = !json_bool(json_get(root, "isDuringSearch"), false) && !json_exists(json_get(root, "warning")) &&
                !json_exists(json_get(root, "action"));
    for (isize i = 0; i < p->open.len && json_is_object(root); ++i) {
        if (!sv_eq(string_sv(&p->open.items[i].id), id)) continue;
        if (last) take_out(&p->open, i);
        else if (!p->open.items[i].stopped) p->open.items[i].heard = now;   // (a stopped one is waited for from the stop on)
        break;
    }
    json_free(&doc);
    pump(p, now, send);
}

void remote_pacer_tick(RemotePacer *p, f64 now, StringVec *send, StringVec *print) {
    for (isize i = p->open.len - 1; i >= 0; --i) {
        RemoteQuery *q = &p->open.items[i];
        if (now - q->heard <= (q->stopped ? REMOTE_PACER_STOP_WAIT : REMOTE_PACER_WAIT)) continue;
        if (q->stopped) {
            vec_push(print, no_results(q));
        } else {
            String out = string_from(SV("{\"id\":"));
            json_write_string(string_sv(&q->id), &out);
            string_push(&out, SV(",\"error\":\"the remote KataGo did not answer\"}"));
            vec_push(print, out);
        }
        take_out(&p->open, i);
    }
    pump(p, now, send);
}

// ---- The helper ---------------------------------------------------------------------------------

typedef struct Link {
    WebSocket *ws;
    Mutex lock;        // the pacer, the sending and the printing: one at a time
    RemotePacer pacer;
    bool stand_in;     // in the place of `katago analysis`: answers are joined back (below)
    FILE *marks;       // stand-in: <logDir>/remote.log, or NULL
    StringVec send, print;   // (with the lock held)
} Link;

static void print_answer(Link *l, StringView text);

// With the lock held: sends and prints what the pacer gave.
static void link_flush(Link *l) {
    vec_foreach(String, line, &l->send) {
        if (!websocket_send_text(l->ws, string_sv(line))) {
            fprintf(stderr, "remote KataGo: the connection was lost\n");
            fflush(stderr);
            exit(3);
        }
        string_free(line);
    }
    vec_clear(&l->send);
    vec_foreach(String, line, &l->print) {
        print_answer(l, string_sv(line));
        string_free(line);
    }
    vec_clear(&l->print);
    fflush(stdout);
}

static i32 link_answers_main(void *arg) {
    Link *l = arg;
    String message = { 0 }, error = { 0 };
    while (websocket_receive(l->ws, &message, &error)) {
        // A message is one answer, or several separated by line ends.
        StringView rest = string_sv(&message);
        mutex_lock(&l->lock);
        while (rest.len) {
            StringView line = sv_trim(sv_chop_line(&rest));
            if (!line.len) continue;
            print_answer(l, line);
            remote_pacer_answer(&l->pacer, line, os_time_seconds(), &l->send);
        }
        link_flush(l);
        mutex_unlock(&l->lock);
    }
    fprintf(stderr, "remote KataGo: %s\n", string_cstr(&error));
    fflush(stderr);
    exit(3);   // the reader of our output sees it end: the connection is gone
    return 0;
}

static i32 link_clock_main(void *arg) {
    Link *l = arg;
    for (;;) {
        os_sleep_ms(500);
        mutex_lock(&l->lock);
        remote_pacer_tick(&l->pacer, os_time_seconds(), &l->send, &l->print);
        link_flush(l);
        mutex_unlock(&l->lock);
    }
    return 0;
}

// Starts the two threads beside the reader of our input. False: they could not be started.
static bool link_start(Link *l, i32 open) {
    mutex_init(&l->lock);
    remote_pacer_init(&l->pacer, open);
    Thread answers, clock;
    if (!thread_start(&answers, link_answers_main, l)) return false;
    thread_detach(&answers);
    if (!thread_start(&clock, link_clock_main, l)) return false;
    thread_detach(&clock);
    return true;
}

int katago_remote_bridge_main(i32 open) {
    os_stdio_plain();
    String url = { 0 }, error = { 0 };
    if (!read_line(&url)) {
        string_free(&url);
        return 2;
    }
    static Link l;
    l.ws = websocket_connect(string_sv(&url), &error);
    // The address is not needed again: wipe our copy of the key.
    if (url.data) memset(url.data, 0, (size_t)url.len);
    string_free(&url);
    if (!l.ws) {
        fprintf(stderr, "remote KataGo: %s\n", string_cstr(&error));
        string_free(&error);
        return 2;
    }
    string_free(&error);
    puts(KATAGO_REMOTE_CONNECTED);
    fflush(stdout);
    if (!link_start(&l, open)) return 2;
    String line = { 0 };
    while (read_line(&line)) {
        if (!line.len) continue;
        mutex_lock(&l.lock);
        remote_pacer_query(&l.pacer, string_sv(&line), os_time_seconds(), &l.send, &l.print);
        link_flush(&l);
        mutex_unlock(&l.lock);
    }
    string_free(&line);
    return 0;   // our input ended: whoever started us is done (the other threads end with the process)
}

// ---- In the place of `katago analysis` --------------------------------------------------------

static void push_field(String *out, StringView key, JsonValue value) {
    string_push(out, SV(",\""));
    string_push(out, key);
    string_push(out, SV("\":"));
    json_write(value, out);
}

bool katago_remote_split_query(StringView query, StringVec *out) {
    JsonDoc doc = { 0 };
    String error = { 0 };
    bool parsed = json_parse(query, &doc, &error);
    string_free(&error);
    if (!parsed) return false;
    JsonValue root = json_root(&doc);
    if (!json_is_object(root)) {
        json_free(&doc);
        return false;
    }
    if (json_exists(json_get(root, "action"))) {   // terminate, query_version...: not an analysis
        vec_push(out, string_from(query));
        json_free(&doc);
        return true;
    }
    JsonValue id = json_get(root, "id"), turns = json_get(root, "analyzeTurns"), moves = json_get(root, "moves");
    bool many = json_is_array(turns) && json_is_string(id);
    // Every other field as it is, and the settings with the side the values are told from.
    String rest = { 0 };
    JsonObjectIter it;
    StringView key;
    JsonValue value;
    json_object_iter_init(root, &it);
    while (json_object_iter_next(&it, &key, &value)) {
        if (sv_eq(key, SV("id")) || sv_eq(key, SV("overrideSettings"))) continue;
        if (many && (sv_eq(key, SV("moves")) || sv_eq(key, SV("analyzeTurns")))) continue;
        push_field(&rest, key, value);
    }
    string_push(&rest, SV(",\"overrideSettings\":{\"reportAnalysisWinratesAs\":\"BLACK\""));
    JsonValue settings = json_get(root, "overrideSettings");
    if (json_is_object(settings)) {
        json_object_iter_init(settings, &it);
        while (json_object_iter_next(&it, &key, &value)) {
            if (!sv_eq(key, SV("reportAnalysisWinratesAs"))) push_field(&rest, key, value);
        }
    }
    string_push(&rest, SV("}}"));
    String name = { 0 };   // the id as JSON text: "g1.e"
    json_write(id, &name);
    if (!many) {
        String line = string_from(SV("{"));
        if (name.len) {
            string_push(&line, SV("\"id\":"));
            string_push(&line, string_sv(&name));
            string_push(&line, string_sv(&rest));
        } else {
            string_push(&line, sv_drop(string_sv(&rest), 1));   // without the comma before the first field
        }
        vec_push(out, line);
    } else {
        // The moves once, and where each one ends: the query of a turn takes the text up to there.
        String played = { 0 };
        Vec(isize) ends = { 0 };
        isize count = json_array_len(moves);
        JsonValue move = json_array_first(moves);
        for (isize i = 0; i < count; ++i, move = json_array_next(move)) {
            if (i) string_push_char(&played, ',');
            json_write(move, &played);
            vec_push(&ends, played.len);
        }
        isize asked = json_array_len(turns);
        JsonValue turn = json_array_first(turns);
        for (isize i = 0; i < asked; ++i, turn = json_array_next(turn)) {
            i64 t = json_int(turn, count);
            t = t < 0 ? 0 : t > count ? count : t;
            String line = string_from(SV("{\"id\":"));
            string_push(&line, sv_from_parts(name.data, name.len - 1));   // without the closing quote
            string_pushf(&line, KATAGO_REMOTE_TURN_MARK "%d\",\"moves\":[", (int)t);
            if (t > 0) string_push(&line, sv_from_parts(played.data, ends.items[t - 1]));
            string_push_char(&line, ']');
            string_push(&line, string_sv(&rest));
            vec_push(out, line);
        }
        string_free(&played);
        vec_free(&ends);
    }
    string_free(&name);
    string_free(&rest);
    json_free(&doc);
    return true;
}

bool katago_remote_join_answer(StringView answer, String *out, RemoteAnswer *info) {
    *info = (RemoteAnswer){ 0 };
    string_clear(out);
    JsonDoc doc = { 0 };
    String error = { 0 };
    bool parsed = json_parse(answer, &doc, &error);
    string_free(&error);
    if (!parsed) return false;
    JsonValue root = json_root(&doc);
    if (!json_is_object(root)) {
        json_free(&doc);
        return false;
    }
    JsonValue id_value = json_get(root, "id");
    StringView id = json_string(id_value, SV("")), job = katago_remote_job_id(id);
    info->answered = id.len > 0 && !json_bool(json_get(root, "isDuringSearch"), false) && !json_exists(json_get(root, "warning"));
    info->search = json_exists(json_get(root, "ownership"));
    info->profile = !info->search && (json_exists(json_get(root, "policy")) || json_exists(json_get(root, "humanPolicy")));
    bool marked = job.len < id.len;
    i64 turn = 0;
    if (marked && !sv_parse_i64(sv_drop(id, job.len + (isize)strlen(KATAGO_REMOTE_TURN_MARK)), &turn)) marked = false;
    string_push_char(out, '{');
    if (json_exists(id_value)) {
        String name = { 0 };
        json_write(id_value, &name);   // "g1.e#t12": the mark and the turn are plain characters, the same in JSON text
        string_push(out, SV("\"id\":"));
        if (marked) {
            string_push(out, sv_from_parts(name.data, name.len - (id.len - job.len) - 1));
            string_pushf(out, "\",\"turnNumber\":%d", (int)turn);
        } else {
            string_push(out, string_sv(&name));
        }
        string_free(&name);
    }
    JsonObjectIter it;
    StringView key;
    JsonValue value;
    json_object_iter_init(root, &it);
    while (json_object_iter_next(&it, &key, &value)) {
        if (sv_eq(key, SV("id")) || (marked && sv_eq(key, SV("turnNumber"))) || sv_starts_with(key, SV("_"))) continue;
        if (out->len > 1) string_push_char(out, ',');
        string_push_char(out, '"');
        string_push(out, key);
        string_push(out, SV("\":"));
        json_write(value, out);
    }
    string_push_char(out, '}');
    json_free(&doc);
    return true;
}

// With the lock held: one answer line to our output; the stand-in's as KataGo would have given it.
static void print_answer(Link *l, StringView text) {
    if (!l->stand_in) {
        fwrite(text.data, 1, (size_t)text.len, stdout);
        fputc('\n', stdout);
        return;
    }
    String line = { 0 };
    RemoteAnswer info;
    if (katago_remote_join_answer(text, &line, &info)) {
        fwrite(line.data, 1, (size_t)line.len, stdout);
        fputc('\n', stdout);
        if (info.answered && l->marks && (info.search || info.profile)) {   // what the tool counts in KataGo's own log of its answers
            fputs(info.search ? "\"ownership\":\n" : "\"policy\":\n", l->marks);
            fflush(l->marks);
        }
    }
    string_free(&line);
}

int katago_remote_stand_in_main(int argc, char **argv) {
    os_stdio_plain();
    const char *address = getenv(KATAGO_REMOTE_ADDRESS_ENV), *open = getenv(KATAGO_REMOTE_OPEN_ENV);
    if (!address || !*address) {
        fprintf(stderr, "remote KataGo: no address was given\n");
        return 2;
    }
    static Link l;
    l.stand_in = true;
    String error = { 0 };
    l.ws = websocket_connect(sv(address), &error);
    if (!l.ws) {
        fprintf(stderr, "remote KataGo: %s\n", string_cstr(&error));
        string_free(&error);
        return 2;
    }
    string_free(&error);
    for (int i = 1; i + 1 < argc; ++i) {   // -override-config a=b,logDir=DIR,...
        if (strcmp(argv[i], "-override-config") != 0) continue;
        StringView settings = sv(argv[i + 1]);
        while (settings.len) {
            isize comma = sv_find(settings, SV(","));
            StringView one = comma < 0 ? settings : sv_from_parts(settings.data, comma);
            settings = comma < 0 ? SV("") : sv_drop(settings, comma + 1);
            if (!sv_starts_with(one, SV("logDir=")) || l.marks) continue;
            StringView dir = sv_drop(one, 7);
            String path = path_join(dir, SV("remote.log"));
            if (os_make_dirs(dir)) l.marks = fopen(string_cstr(&path), "ab");
            string_free(&path);
        }
    }
    if (!link_start(&l, open ? atoi(open) : 1)) return 2;
    fprintf(stderr, "remote KataGo: connected, ready to begin handling requests\n");
    fflush(stderr);
    String line = { 0 };
    StringVec split = { 0 };
    while (read_line(&line)) {
        if (!line.len) continue;
        if (!katago_remote_split_query(string_sv(&line), &split)) continue;
        mutex_lock(&l.lock);
        vec_foreach(String, q, &split) {
            remote_pacer_query(&l.pacer, string_sv(q), os_time_seconds(), &l.send, &l.print);
            string_free(q);
        }
        link_flush(&l);
        mutex_unlock(&l.lock);
        vec_clear(&split);
    }
    string_free(&line);
    // Our input ended: what was asked for is still answered, as KataGo does it (the connection's
    // end, or a server that says nothing, ends this too: see link_answers_main and the pacer's wait).
    for (;;) {
        mutex_lock(&l.lock);
        bool left = l.pacer.waiting.len > 0 || l.pacer.open.len > 0;
        mutex_unlock(&l.lock);
        if (!left) break;
        os_sleep_ms(50);
    }
    return 0;
}
