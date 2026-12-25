// batch_analyzer.h - whole-game analysis interface (dependency-inversion boundary).
//
// Unlike the interactive Engine (one position, streaming), a BatchAnalyzer
// takes whole games and answers per move, letting the engine batch many
// positions on the GPU. Implementation: KataGo's JSON `analysis` mode.
#pragma once

#include "engine/engine.h"

typedef struct AnalysisJob {
    StringView id;               // echoed back in results
    i32 width, height;
    f32 komi;
    StringView rules;
    const Move *setup;           // initial stones
    i32 setup_count;
    const Move *moves;           // played after the setup
    i32 move_count;
    Stone first_player;          // who plays moves[0] (matters with setup stones)
    i32 max_visits;
    const i32 *turns;            // turns to analyse (NULL = all, 0..move_count)
    i32 turn_count;
    StringView human_profile;    // humanSLProfile for this query (needs a human model; "" = config's)
    bool include_human_policy;   // fill TurnResult.human_policy (needs a human model)
} AnalysisJob;

typedef struct TurnResult {
    String job_id;               // owned; free with turn_result_free
    i32 turn;                    // 0 = before moves[0]; k = after k moves
    bool ok;
    NodeEval eval;               // Black's perspective, with top moves
    f32 *human_policy;           // owned, width*height row-major from the top-left (illegal = 0), or NULL
    f32 human_pass;              // human policy of passing
    String error;
} TurnResult;

typedef struct BatchAnalyzer BatchAnalyzer;

typedef struct BatchAnalyzerVTable {
    // Queues a game: results arrive for turns 0..move_count (in any order).
    bool (*submit)(BatchAnalyzer *a, const AnalysisJob *job);
    bool (*poll)(BatchAnalyzer *a, TurnResult *out);
    bool (*alive)(const BatchAnalyzer *a);
    void (*cancel)(BatchAnalyzer *a, StringView job_id);   // stop work on a job
    void (*destroy)(BatchAnalyzer *a);
} BatchAnalyzerVTable;

struct BatchAnalyzer {
    const BatchAnalyzerVTable *vtable;
};

static inline bool batch_analyzer_submit(BatchAnalyzer *a, const AnalysisJob *job) { return a->vtable->submit(a, job); }
static inline bool batch_analyzer_poll(BatchAnalyzer *a, TurnResult *out) { return a->vtable->poll(a, out); }
static inline bool batch_analyzer_alive(const BatchAnalyzer *a) { return a->vtable->alive(a); }
static inline void batch_analyzer_cancel(BatchAnalyzer *a, StringView job_id) { a->vtable->cancel(a, job_id); }
static inline void batch_analyzer_destroy(BatchAnalyzer *a) {
    if (a) a->vtable->destroy(a);
}
void turn_result_free(TurnResult *r);

// KataGo JSON analysis engine (`katago analysis -model M -config C`).
typedef struct KataGoAnalyzerSettings {
    StringView program, model, config, working_dir;
    StringView human_model;       // optional -human-model (human SL network)
    const StringView *launcher;   // optional prefix (ssh ...)
    isize launcher_count;
    StringView overrides;         // extra ",key=value" pairs (katago_tuning_overrides)
    // A remote KataGo (engine/katago_remote.h): `program` is this program, run as the helper that holds the
    // connection to `remote_url`; model, config and overrides are the server's own.
    StringView remote_url;
    i32 remote_max_visits;        // the most visits the server gives one position
    i32 remote_open;              // positions at the server at a time
    // The user's own command: `program` with `args` and nothing else. KataGo's analysis engine reports
    // win rates for Black unless its config says otherwise, which is what Gifu reads.
    bool as_written;
    const StringView *args;
    isize arg_count;
} KataGoAnalyzerSettings;
BatchAnalyzer *katago_analyzer_create(const KataGoAnalyzerSettings *settings, String *error);

// Builds the JSON query line for a job (exposed for tests).
String katago_analysis_query(const AnalysisJob *job);
// The same for a remote KataGo, which answers one position per query: the query for the position after
// `turn` moves, its id the job's with KATAGO_REMOTE_TURN_MARK and the turn after it. Values are asked for
// from Black's side in the query itself (no config of ours is in use there), with at most `max_visits` visits.
#define KATAGO_REMOTE_TURN_MARK "#t"
String katago_analysis_query_remote(const AnalysisJob *job, i32 max_visits, i32 turn);
// The job's id from such a query's id (the id itself when it has no mark).
StringView katago_remote_job_id(StringView query_id);
// Parses one response line (exposed for tests). Returns false for non-result lines.
bool katago_analysis_parse_response(StringView line, i32 width, i32 height, TurnResult *out);
