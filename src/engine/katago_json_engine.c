#include "engine/katago_json_engine.h"

#include "base/json.h"
#include "base/log.h"
#include "base/vec.h"
#include "engine/katago_remote.h"
#include "platform/line_channel.h"
#include "platform/os.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { RECONNECTS = 6 };   // tries in a row before the engine is given up as failed

typedef struct KataGoJsonEngine {
    Engine base;   // must be first
    String name;
    LineChannel *channel;
    EngineStatus status;

    // How the process is started (again, when a remote connection drops).
    String program, working_dir, first_line;
    StringVec args;
    bool remote;
    i32 max_visits, move_visits;
    i32 retries;        // reconnects since the last answer
    bool was_connected; // the address worked once: a drop is worth connecting again
    String last_error;  // the helper's last word on why it has no connection (never holds the address)
    f64 retry_at;       // os_time_seconds() of the next one; 0 = none pending

    // The position every query is for.
    PositionSpec *position;
    bool has_position;

    KataGoJsonWire wire;        // one query out at a time
    bool analyzing;
    AnalysisRequest request;
    AnalysisSnapshot snapshot;
    PositionSpec *out_position; // the position the analysis that is out is for

    bool thinking;
    MoveRequest move;
    PositionSpec *move_position;   // the position the move is for (the user may walk on while the engine thinks)

    PositionSpec *score_position;  // the position the score is for
    u64 score_position_id;

    String text;   // owns the text of the last event
} KataGoJsonEngine;

static KataGoJsonEngine *as_json(Engine *e) { return (KataGoJsonEngine *)e; }
static const KataGoJsonEngine *as_json_const(const Engine *e) { return (const KataGoJsonEngine *)e; }

// ---- Protocol ---------------------------------------------------------------------

static void push_move(String *out, Move m, i32 width, i32 height) {
    char coord[8];
    point_to_gtp(m.point, width, height, coord);
    string_pushf(out, "[\"%s\",\"%s\"]", m.color == STONE_WHITE ? "W" : "B", coord);
}

static void push_json_text(String *out, StringView s) {
    string_push_char(out, '"');
    for (isize i = 0; i < s.len; ++i) {
        char c = s.data[i];
        if ((u8)c < 0x20) continue;
        if (c == '"' || c == '\\') string_push_char(out, '\\');
        string_push_char(out, c);
    }
    string_push_char(out, '"');
}

String katago_json_query(const PositionSpec *p, const KataGoJsonQuery *query) {
    String q = string_from(SV("{\"id\":"));
    push_json_text(&q, query->id);
    string_push(&q, SV(",\"moves\":["));
    for (i32 i = 0; i < p->move_count; ++i) {
        if (i) string_push_char(&q, ',');
        push_move(&q, p->moves[i], p->width, p->height);
    }
    string_push(&q, SV("],\"initialStones\":["));
    for (i32 i = 0; i < p->setup_count; ++i) {
        if (i) string_push_char(&q, ',');
        push_move(&q, p->setup[i], p->width, p->height);
    }
    string_push(&q, SV("],\"rules\":"));
    push_json_text(&q, p->rules.len ? p->rules : SV("chinese"));
    // Who moves first: with moves, the colour of the first one; without, the side to move
    // (White after handicap stones).
    Stone first = p->move_count > 0 ? p->moves[0].color : p->to_play;
    string_pushf(&q, ",\"komi\":%g,\"boardXSize\":%d,\"boardYSize\":%d,\"initialPlayer\":\"%s\",\"analyzeTurns\":[%d],\"maxVisits\":%d",
                 (f64)p->komi, p->width, p->height, first == STONE_WHITE ? "W" : "B", p->move_count, MAX(query->max_visits, 1));
    if (query->report_every > 0) string_pushf(&q, ",\"reportDuringSearchEvery\":%.2f", query->report_every);
    if (query->ownership) string_push(&q, SV(",\"includeOwnership\":true"));
    if (query->region.active) {
        String vertices = { 0 };
        for (i32 y = query->region.y0; y <= query->region.y1; ++y) {
            for (i32 x = query->region.x0; x <= query->region.x1; ++x) {
                char coord[8];
                point_to_gtp((Point){ (i8)x, (i8)y }, p->width, p->height, coord);
                string_pushf(&vertices, "\"%s\",", coord);
            }
        }
        string_push(&vertices, SV("\"pass\""));
        string_pushf(&q, ",\"allowMoves\":[{\"player\":\"B\",\"moves\":[%s],\"untilDepth\":60},{\"player\":\"W\",\"moves\":[%s],\"untilDepth\":60}]",
                     string_cstr(&vertices), string_cstr(&vertices));
        string_free(&vertices);
    }
    // Values from Black's side, as every other user of this protocol asks for them.
    string_push(&q, SV(",\"overrideSettings\":{\"reportAnalysisWinratesAs\":\"BLACK\""));
    if (query->max_time > 0) string_pushf(&q, ",\"maxTime\":%.2f", (f64)query->max_time);
    string_push(&q, SV("}}"));
    return q;
}

static int compare_order(const void *a, const void *b) { return ((const Candidate *)a)->order - ((const Candidate *)b)->order; }

static bool parse_root(JsonValue root, i32 width, i32 height, Stone to_play, i32 max_candidates, AnalysisSnapshot *out, bool *during_search) {
    JsonValue infos = json_get(root, "moveInfos"), root_info = json_get(root, "rootInfo");
    if (!json_exists(json_get(root, "turnNumber")) || !json_is_array(infos)) return false;
    bool white = to_play == STONE_WHITE;
    *during_search = json_bool(json_get(root, "isDuringSearch"), false);
    out->width = width;
    out->height = height;
    out->to_play = to_play;
    out->no_score = false;
    out->source = EVAL_KATAGO;
    out->candidate_count = 0;
    out->total_visits = (i32)json_int(json_get(root_info, "visits"), 0);
    JsonValue m = json_array_first(infos);
    for (isize i = 0, n = json_array_len(infos); i < n && out->candidate_count < ANALYSIS_MAX_CANDIDATES; ++i, m = json_array_next(m)) {
        Candidate *c = &out->candidates[out->candidate_count];
        *c = (Candidate){ 0 };
        if (!point_from_gtp(json_string(json_get(m, "move"), SV("")), width, height, &c->move)) c->move = POINT_PASS;
        f32 winrate = (f32)json_number(json_get(m, "winrate"), 0.5), lcb = (f32)json_number(json_get(m, "lcb"), winrate);
        f32 score = (f32)json_number(json_get(m, "scoreLead"), 0.0);
        c->visits = (i32)json_int(json_get(m, "visits"), 0);
        c->order = (i32)json_int(json_get(m, "order"), (i64)i);
        c->winrate = white ? 1.0f - winrate : winrate;
        c->lcb = white ? 1.0f - lcb : lcb;
        c->score_lead = white ? -score : score;
        c->score_stdev = (f32)json_number(json_get(m, "scoreStdev"), 0.0);
        c->prior = (f32)json_number(json_get(m, "prior"), 0.0);
        JsonValue pv = json_get(m, "pv"), step = json_array_first(pv);
        for (isize k = 0, len = json_array_len(pv); k < len && c->pv_len < ANALYSIS_MAX_PV; ++k, step = json_array_next(step)) {
            Point p;
            if (!point_from_gtp(json_string(step, SV("")), width, height, &p)) break;
            c->pv[c->pv_len++] = p;
        }
        out->candidate_count++;
    }
    if (out->candidate_count > 1) qsort(out->candidates, (usize)out->candidate_count, sizeof(Candidate), compare_order);
    if (max_candidates > 0 && out->candidate_count > max_candidates) out->candidate_count = max_candidates;
    if (out->total_visits == 0) {
        for (i32 i = 0; i < out->candidate_count; ++i) out->total_visits += out->candidates[i].visits;
    }
    // Ownership: row-major from the top-left, +1 = Black's (as asked for); ours is the side to move's.
    JsonValue own = json_get(root, "ownership");
    isize points = (isize)width * height;
    out->has_ownership = json_array_len(own) == points && points <= BOARD_MAX_POINTS;
    if (out->has_ownership) {
        JsonValue v = json_array_first(own);
        for (isize i = 0; i < points; ++i, v = json_array_next(v)) {
            f32 o = (f32)json_number(v, 0.0);
            out->ownership[i] = white ? -o : o;
        }
    }
    return out->candidate_count > 0 || out->has_ownership;
}

bool katago_json_parse(StringView line, i32 width, i32 height, Stone to_play, i32 max_candidates, AnalysisSnapshot *out, bool *during_search) {
    JsonDoc doc = { 0 };
    if (!json_parse(line, &doc, NULL)) return false;
    bool ok = parse_root(json_root(&doc), width, height, to_play, max_candidates, out, during_search);
    json_free(&doc);
    return ok;
}

// ---- The process -----------------------------------------------------------------

static bool start_channel(KataGoJsonEngine *k, String *error) {
    StringView args[32];
    isize argc = 0;
    vec_foreach(String, a, &k->args) {
        if (argc < (isize)countof(args)) args[argc++] = string_sv(a);
    }
    ProcessSpec spec = { string_sv(&k->program), args, argc, string_sv(&k->working_dir), NULL, 0 };
    k->channel = line_channel_start(&spec, error);
    if (!k->channel) return false;
    if (k->first_line.len) line_channel_send(k->channel, string_sv(&k->first_line));
    // A local `katago analysis` says nothing until asked: its version tells us it is up.
    if (!k->remote) line_channel_send(k->channel, SV("{\"id\":\"version\",\"action\":\"query_version\"}"));
    return true;
}

static void send(KataGoJsonEngine *k, StringView line) {
    if (k->channel) line_channel_send(k->channel, line);
}

// ---- One query at a time ---------------------------------------------------------

KataGoJsonKind katago_json_wire_next(const KataGoJsonWire *w) {
    if (w->out != KATAGO_JSON_NONE) return KATAGO_JSON_NONE;
    if (w->want[KATAGO_JSON_MOVE]) return KATAGO_JSON_MOVE;
    if (w->want[KATAGO_JSON_SCORE]) return KATAGO_JSON_SCORE;
    return w->want[KATAGO_JSON_ANALYSIS] ? KATAGO_JSON_ANALYSIS : KATAGO_JSON_NONE;
}

void katago_json_wire_sent(KataGoJsonWire *w, KataGoJsonKind kind, f64 now) {
    static const char LETTER[KATAGO_JSON_KINDS] = { '?', 'a', 'm', 's' };
    w->out = kind;
    w->want[kind] = false;
    w->stale = false;
    w->heard = now;
    snprintf(w->id, sizeof(w->id), "%c%d", LETTER[kind], ++w->serial);
}

bool katago_json_wire_drop(KataGoJsonWire *w, f64 now) {
    if (w->out == KATAGO_JSON_NONE || w->stale) return false;
    w->stale = true;
    w->heard = now;   // (waited for from now)
    return true;
}

void katago_json_wire_answered(KataGoJsonWire *w, bool last, f64 now) {
    w->heard = now;
    if (last) w->out = KATAGO_JSON_NONE, w->id[0] = 0, w->stale = false;
}

bool katago_json_wire_overdue(const KataGoJsonWire *w, f64 now) {
    return w->out != KATAGO_JSON_NONE && now - w->heard > (w->stale ? 15.0 : 330.0);
}

// The query that is out is not wanted any more: asked to stop, and waited for.
static void drop_out(KataGoJsonEngine *k, KataGoJsonKind kind) {
    if (k->wire.out != kind || !katago_json_wire_drop(&k->wire, os_time_seconds())) return;
    String q = string_format("{\"id\":\"stop\",\"action\":\"terminate\",\"terminateId\":\"%s\"}", k->wire.id);
    send(k, string_sv(&q));
    string_free(&q);
}

// Sends what is wanted next, when no query is out.
static void launch(KataGoJsonEngine *k) {
    if (k->status != ENGINE_STATUS_READY || !k->channel) return;
    KataGoJsonWire *w = &k->wire;
    if (!k->thinking) w->want[KATAGO_JSON_MOVE] = false;
    if (!k->analyzing || k->thinking || !k->has_position) w->want[KATAGO_JSON_ANALYSIS] = false;
    KataGoJsonKind kind = katago_json_wire_next(w);
    if (kind == KATAGO_JSON_NONE) return;
    katago_json_wire_sent(w, kind, os_time_seconds());
    f64 every = MAX(k->request.interval_centiseconds, 10) / 100.0;
    KataGoJsonQuery query = { .id = sv(w->id) };
    const PositionSpec *position = NULL;
    if (kind == KATAGO_JSON_MOVE) {
        i32 visits = k->move.max_visits > 0 ? k->move.max_visits : k->move_visits;
        query.max_visits = MIN(visits, k->max_visits), query.report_every = every, query.ownership = k->request.include_ownership;
        query.max_time = k->move.seconds;
        position = k->move_position;
    } else if (kind == KATAGO_JSON_SCORE) {
        query.max_visits = MIN(200, k->max_visits);
        position = k->score_position;
    } else {
        query.max_visits = k->request.max_visits > 0 ? MIN(k->request.max_visits, k->max_visits) : k->max_visits;
        query.report_every = every, query.ownership = k->request.include_ownership;
        query.region = k->request.region;
        memcpy(k->out_position, k->position, sizeof(PositionSpec));
        position = k->out_position;
    }
    String q = katago_json_query(position, &query);
    send(k, string_sv(&q));
    string_free(&q);
}

// ---- vtable ----------------------------------------------------------------------

static StringView kj_name(const Engine *e) { return string_sv(&as_json_const(e)->name); }
static EngineStatus kj_status(const Engine *e) { return as_json_const(e)->status; }
static bool kj_is_analyzing(const Engine *e) { return as_json_const(e)->analyzing; }
static bool kj_is_thinking(const Engine *e) { return as_json_const(e)->thinking; }

// The rules' name is kept in the query only, and a spec's rules point into the caller's text: a copy of the
// few known names outlives it.
static StringView known_rules(StringView name) {
    static const char *const RULES[] = { "chinese", "japanese", "korean", "aga", "tromp-taylor", "new-zealand", "stone-scoring",
                                         "chinese-ogs", "chinese-kgs", "bga", "aga-button" };
    for (isize i = 0; i < countof(RULES); ++i) {
        if (sv_eq_nocase(name, sv(RULES[i]))) return sv(RULES[i]);
    }
    return SV("chinese");
}

static void kj_set_position(Engine *e, const PositionSpec *pos) {
    KataGoJsonEngine *k = as_json(e);
    if (k->has_position && pos->id == k->position->id) return;
    memcpy(k->position, pos, sizeof(PositionSpec));
    k->position->rules = known_rules(pos->rules);
    k->has_position = true;
    memset(&k->snapshot, 0, sizeof(k->snapshot));
    k->snapshot.position_id = pos->id;
    k->snapshot.to_play = pos->to_play;
    if (k->analyzing && !k->thinking) {   // the search of the position before is not wanted any more
        drop_out(k, KATAGO_JSON_ANALYSIS);
        k->wire.want[KATAGO_JSON_ANALYSIS] = true;
        launch(k);
    }
}

static void kj_start_analysis(Engine *e, const AnalysisRequest *request) {
    KataGoJsonEngine *k = as_json(e);
    k->request = *request;
    k->analyzing = true;
    if (k->thinking) return;
    drop_out(k, KATAGO_JSON_ANALYSIS);   // (asked again with other settings)
    k->wire.want[KATAGO_JSON_ANALYSIS] = true;
    launch(k);
}

static void kj_stop_analysis(Engine *e) {
    KataGoJsonEngine *k = as_json(e);
    if (!k->analyzing) return;
    k->analyzing = false;
    k->wire.want[KATAGO_JSON_ANALYSIS] = false;
    drop_out(k, KATAGO_JSON_ANALYSIS);
}

static void kj_request_move(Engine *e, const MoveRequest *request) {
    KataGoJsonEngine *k = as_json(e);
    if (k->thinking || !k->has_position) return;
    drop_out(k, KATAGO_JSON_ANALYSIS);   // the whole search goes to the move
    k->move = *request;
    memcpy(k->move_position, k->position, sizeof(PositionSpec));
    k->thinking = true;
    k->wire.want[KATAGO_JSON_MOVE] = true;
    launch(k);
}

static void kj_request_score(Engine *e, u64 position_id) {
    KataGoJsonEngine *k = as_json(e);
    if (!k->has_position || k->status != ENGINE_STATUS_READY) return;
    drop_out(k, KATAGO_JSON_SCORE);      // an older estimate
    drop_out(k, KATAGO_JSON_ANALYSIS);   // the estimate first: the analysis goes on after it
    if (k->analyzing && !k->thinking) k->wire.want[KATAGO_JSON_ANALYSIS] = true;
    memcpy(k->score_position, k->position, sizeof(PositionSpec));
    k->score_position_id = position_id;
    k->wire.want[KATAGO_JSON_SCORE] = true;
    launch(k);
}

static bool event_text(KataGoJsonEngine *k, EngineEvent *out, EngineEventKind kind, StringView text) {
    string_clear(&k->text);
    string_push(&k->text, text);
    *out = (EngineEvent){ .kind = kind, .status = k->status, .text = string_sv(&k->text) };
    return true;
}

static bool became_ready(KataGoJsonEngine *k, EngineEvent *out, StringView text) {
    k->status = ENGINE_STATUS_READY;
    k->was_connected = true;
    // What was asked for before the connection was there (or before it dropped) goes out now.
    k->wire.want[KATAGO_JSON_MOVE] = k->thinking;
    k->wire.want[KATAGO_JSON_ANALYSIS] = k->analyzing && !k->thinking;
    launch(k);
    return event_text(k, out, ENGINE_EVENT_STATUS, text);
}

// One answer line. True: `out` holds an event.
static bool on_answer(KataGoJsonEngine *k, StringView line, EngineEvent *out) {
    if (k->remote && sv_eq(sv_trim(line), SV(KATAGO_REMOTE_CONNECTED))) return became_ready(k, out, SV("connected"));
    JsonDoc doc = { 0 };
    if (!json_parse(line, &doc, NULL)) return false;
    JsonValue root = json_root(&doc);
    StringView id = json_string(json_get(root, "id"), SV(""));
    bool event = false;
    f64 now = os_time_seconds();
    k->retries = 0;   // the connection carries answers
    KataGoJsonWire *w = &k->wire;
    bool ours = id.len && w->out != KATAGO_JSON_NONE && sv_eq(id, sv(w->id));
    KataGoJsonKind kind = w->out;
    bool wanted = ours && !w->stale;
    if (sv_eq(id, SV("version"))) {
        if (k->status == ENGINE_STATUS_STARTING) event = became_ready(k, out, json_string(json_get(root, "version"), SV("")));
    } else if (sv_eq(id, SV("stop"))) {
        // (the answer to a request to stop a search; a server that does not know the request says so: neither matters)
    } else if (json_exists(json_get(root, "error"))) {
        StringView error = json_string(json_get(root, "error"), SV("the engine refused a query"));
        if (ours) {
            if (wanted && kind == KATAGO_JSON_MOVE) k->thinking = false;
            katago_json_wire_answered(w, true, now);
        }
        if (!ours || wanted) event = event_text(k, out, ENGINE_EVENT_ERROR, error);   // (a query that was dropped: of no interest)
        launch(k);
    } else if (json_exists(json_get(root, "warning"))) {
        event = event_text(k, out, ENGINE_EVENT_LOG, json_string(json_get(root, "warning"), SV("")));
    } else if (ours) {
        bool during = json_bool(json_get(root, "isDuringSearch"), false);
        if (!wanted) {   // dropped: only its end matters
        } else if (kind == KATAGO_JSON_SCORE) {
            if (!during && json_exists(json_get(root, "rootInfo"))) {
                // An estimate, not a count: KataGo's expected lead for Black, to the half point.
                f64 lead = round(json_number(json_path(root, "rootInfo.scoreLead"), 0.0) * 2.0) / 2.0;
                char text[24];
                if (lead == 0) snprintf(text, sizeof(text), "0");
                else snprintf(text, sizeof(text), "%c+%.1f", lead > 0 ? 'B' : 'W', fabs(lead));
                event_text(k, out, ENGINE_EVENT_SCORE, sv(text));
                out->position_id = k->score_position_id;
                event = true;
            }
        } else {
            bool is_move = kind == KATAGO_JSON_MOVE;
            const PositionSpec *p = is_move ? k->move_position : k->out_position;
            k->snapshot.position_id = p->id;
            if (parse_root(root, p->width, p->height, p->to_play, k->request.max_candidates, &k->snapshot, &during)) {
                if (is_move && !during) {
                    k->thinking = false;
                    Move move = { k->move.color, k->snapshot.candidate_count > 0 ? k->snapshot.candidates[0].move : POINT_PASS };
                    char coord[8];
                    point_to_gtp(move.point, p->width, p->height, coord);
                    event_text(k, out, ENGINE_EVENT_MOVE, sv(coord));
                    out->move = move;
                    out->position_id = k->move.position_id;
                } else {
                    k->snapshot.done = !during;
                    *out = (EngineEvent){ .kind = ENGINE_EVENT_ANALYSIS, .status = k->status, .analysis = &k->snapshot };
                }
                event = true;
            } else if (is_move && !during) {   // (a search that was stopped before it began says noResults)
                k->thinking = false;
                event = event_text(k, out, ENGINE_EVENT_ERROR, SV("the engine gave no move"));
            }
        }
        katago_json_wire_answered(w, !during, now);
        if (!during) launch(k);   // the next position, if one waits
    }
    json_free(&doc);
    return event;
}

// A query that was not answered in time is given up: the next one goes out. A wanted analysis is asked
// again; a move that never came is an error.
static bool give_up_overdue(KataGoJsonEngine *k, EngineEvent *out) {
    KataGoJsonWire *w = &k->wire;
    f64 now = os_time_seconds();
    if (!katago_json_wire_overdue(w, now)) return false;
    KataGoJsonKind kind = w->out;
    bool wanted = !w->stale, event = false;
    log_warn("%s: no answer to query %s%s", string_cstr(&k->name), w->id, wanted ? "" : " (dropped)");
    katago_json_wire_answered(w, true, now);
    if (wanted && kind == KATAGO_JSON_MOVE) {
        k->thinking = false;
        event = event_text(k, out, ENGINE_EVENT_ERROR, SV("the engine gave no move"));
    } else if (wanted && kind == KATAGO_JSON_ANALYSIS) {
        w->want[KATAGO_JSON_ANALYSIS] = true;
    }
    launch(k);
    return event;
}

static bool kj_poll(Engine *e, EngineEvent *out) {
    KataGoJsonEngine *k = as_json(e);
    if (!k->channel) {
        if (k->retry_at > 0 && os_time_seconds() >= k->retry_at) {   // a dropped remote connection: try again
            k->retry_at = 0;
            String error = { 0 };
            if (!start_channel(k, &error)) {
                k->status = ENGINE_STATUS_FAILED;
                k->analyzing = false;
                k->thinking = false;
                event_text(k, out, ENGINE_EVENT_STATUS, string_sv(&error));
                string_free(&error);
                return true;
            }
        }
        return false;
    }
    if (give_up_overdue(k, out)) return true;
    Line line;
    while (line_channel_poll(k->channel, &line)) {
        bool event = false;
        if (line.kind == LINE_STDOUT) {
            event = on_answer(k, string_sv(&line.text), out);
        } else if (line.kind == LINE_STDERR) {
            if (k->remote && sv_starts_with(string_sv(&line.text), SV("remote KataGo: "))) {
                string_clear(&k->last_error);
                string_push(&k->last_error, sv_trim(sv_drop(string_sv(&line.text), 15)));
            }
            event = event_text(k, out, ENGINE_EVENT_LOG, string_sv(&line.text));
        } else if (line.kind == LINE_EXITED) {
            line_channel_stop(k->channel, SV(""));
            k->channel = NULL;
            k->wire.out = KATAGO_JSON_NONE, k->wire.id[0] = 0, k->wire.stale = false;   // what was out is lost with the connection
            k->wire.want[KATAGO_JSON_SCORE] = false;
            if (k->remote && k->was_connected && k->retries < RECONNECTS) {
                k->retries++;
                k->status = ENGINE_STATUS_STARTING;
                k->retry_at = os_time_seconds() + MIN(k->retries, 10);
                event = event_text(k, out, ENGINE_EVENT_STATUS, SV("connection lost: connecting again"));
            } else {
                k->status = ENGINE_STATUS_FAILED;
                k->analyzing = false;
                k->thinking = false;
                if (k->remote && k->last_error.len) {   // the helper's reason: a refused key, no network...
                    event = event_text(k, out, ENGINE_EVENT_STATUS, string_sv(&k->last_error));
                } else {
                    event = event_text(k, out, ENGINE_EVENT_STATUS, k->remote ? SV("no connection to the remote KataGo") : SV("engine exited"));
                }
            }
        }
        line_free(&line);
        if (event) return true;
        if (!k->channel) return false;
    }
    return false;
}

static void kj_destroy(Engine *e) {
    KataGoJsonEngine *k = as_json(e);
    if (k->channel) line_channel_stop(k->channel, SV(""));
    string_free(&k->name);
    string_free(&k->program);
    string_free(&k->working_dir);
    if (k->first_line.data) memset(k->first_line.data, 0, (size_t)k->first_line.len);
    string_free(&k->first_line);
    string_vec_free(&k->args);
    string_free(&k->text);
    string_free(&k->last_error);
    free(k->position);
    free(k->move_position);
    free(k->out_position);
    free(k->score_position);
    free(k);
}

// View -> Console: a line typed by the user goes out as is (a query in the protocol's JSON).
static void kj_send_command(Engine *e, StringView command) { send(as_json(e), command); }

static const EngineVTable KATAGO_JSON_VTABLE = {
    .name = kj_name,
    .status = kj_status,
    .set_position = kj_set_position,
    .start_analysis = kj_start_analysis,
    .stop_analysis = kj_stop_analysis,
    .is_analyzing = kj_is_analyzing,
    .request_move = kj_request_move,
    .is_thinking = kj_is_thinking,
    .request_score = kj_request_score,
    .poll = kj_poll,
    .destroy = kj_destroy,
    .send_command = kj_send_command,
};

Engine *katago_json_engine_create(const KataGoJsonSettings *s, String *error) {
    KataGoJsonEngine *k = calloc(1, sizeof(KataGoJsonEngine));
    if (!k) abort();
    k->base.vtable = &KATAGO_JSON_VTABLE;
    k->name = string_from(s->name.len ? s->name : SV("KataGo"));
    k->program = string_from(s->process.program);
    k->working_dir = string_from(s->process.working_dir);
    k->first_line = string_from(s->first_line);
    for (isize i = 0; i < s->process.arg_count; ++i) vec_push(&k->args, string_from(s->process.args[i]));
    k->remote = s->remote;
    k->max_visits = MAX(s->max_visits, 1);
    k->move_visits = MAX(s->move_visits, 1);
    k->position = calloc(1, sizeof(PositionSpec));
    k->move_position = calloc(1, sizeof(PositionSpec));
    k->out_position = calloc(1, sizeof(PositionSpec));
    k->score_position = calloc(1, sizeof(PositionSpec));
    if (!k->position || !k->move_position || !k->out_position || !k->score_position) abort();
    k->status = ENGINE_STATUS_STARTING;
    if (!start_channel(k, error)) {
        kj_destroy(&k->base);
        return NULL;
    }
    log_info("started engine " SV_FMT " (analysis protocol)", SV_ARG(string_sv(&k->program)));
    return &k->base;
}
