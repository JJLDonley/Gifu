// katago_json_engine.h - KataGo spoken to in its analysis protocol (JSON queries,
// one a line), implements Engine.
//
// The interactive engine for a KataGo that is not ours to start with `katago gtp`:
// the remote one behind `gifu --remote-katago` (engine/katago_remote.h), or any
// `katago analysis` process. Every request is a query of its own for a whole
// position, so nothing has to be kept in step with the other side's board.
// It analyses, plays and estimates the score; it has no human SL network calls.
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
