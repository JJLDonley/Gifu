// katago_json_engine.h - KataGo spoken to in its analysis protocol (JSON queries,
// one a line), implements Engine.
//
// The interactive engine for a KataGo that is not ours to start with `katago gtp`:
// the remote one behind `gifu --remote-katago` (engine/katago_remote.h), or any
// `katago analysis` process. Every request is a query of its own for a whole
// position, so nothing has to be kept in step with the other side's board.
// It analyses, plays and estimates the score; it has no human SL network calls.
//
// One query is out at a time (KataGoJsonWire): a position is sent, and the next one goes out when that one
// has been answered. That is what every server of this protocol can do, whether or not it stops a search
// when asked or reports while it searches. A query whose answer is no longer wanted (the user walked on) is
// asked to stop and waited for; of what was asked for meanwhile only the newest is sent.
#pragma once

#include "engine/engine.h"
#include "platform/process.h"

typedef struct KataGoJsonSettings {
    StringView name;
    ProcessSpec process;      // what speaks the protocol on its stdin / stdout
    StringView first_line;    // sent before anything else (the remote helper's address); empty: nothing
    bool remote;              // the process is the remote helper: ready when it says so, restarted when the connection drops
    i32 max_visits;           // the most visits one search may use (the server's limit)
    i32 move_visits;          // visits for a move when the request names none
} KataGoJsonSettings;

Engine *katago_json_engine_create(const KataGoJsonSettings *settings, String *error);

// ---- exposed for tests ----

// One query at a time.
typedef enum KataGoJsonKind { KATAGO_JSON_NONE, KATAGO_JSON_ANALYSIS, KATAGO_JSON_MOVE, KATAGO_JSON_SCORE, KATAGO_JSON_KINDS } KataGoJsonKind;
typedef struct KataGoJsonWire {
    KataGoJsonKind out;              // the query that is out; KATAGO_JSON_NONE: none, the next can go
    char id[24];                     // its id
    bool stale;                      // its answer is not wanted any more: waited for, then dropped
    f64 heard;                       // seconds: when it went out, or when its last answer came
    bool want[KATAGO_JSON_KINDS];    // what to send when none is out
    i32 serial;                      // ids: a<n> analysis, m<n> move, s<n> score
} KataGoJsonWire;
// What to send now: a move before a score before the analysis. KATAGO_JSON_NONE: wait (a query is out) or nothing is wanted.
KataGoJsonKind katago_json_wire_next(const KataGoJsonWire *wire);
void katago_json_wire_sent(KataGoJsonWire *wire, KataGoJsonKind kind, f64 now);   // that query went out (its id is in wire->id)
// The query that is out is not wanted any more. True: it is to be asked to stop (the first time it is dropped).
bool katago_json_wire_drop(KataGoJsonWire *wire, f64 now);
void katago_json_wire_answered(KataGoJsonWire *wire, bool last, f64 now);         // an answer for wire->id; `last`: no more follow
// No answer for too long: a dropped query after 15 s (nobody said it stopped), a wanted one after 330 s. The
// remote helper gives every query an answer sooner than that (engine/katago_remote.h): this is the last resort.
bool katago_json_wire_overdue(const KataGoJsonWire *wire, f64 now);

typedef struct KataGoJsonQuery {
    StringView id;
    i32 max_visits;
    f64 report_every;         // seconds between answers while searching; 0 = only the final one
    bool ownership;
    BoardRegion region;       // active: only moves inside it
    f32 max_time;             // seconds; 0 = no limit
} KataGoJsonQuery;

// The query line for a search of `position`.
String katago_json_query(const PositionSpec *position, const KataGoJsonQuery *query);
// One answer line of a search into `out` (values turned to the side to move's view; position_id
// and to_play are the caller's). `during_search`: more answers follow. False: not a search answer.
NODISCARD bool katago_json_parse(StringView line, i32 width, i32 height, Stone to_play, i32 max_candidates, AnalysisSnapshot *out,
                                 bool *during_search);
