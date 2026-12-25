// engine_probe.h - asks a command what engine it starts.
//
// For an engine of the user's own (Analysis -> Custom engines...): the command is started the way Gifu will
// run it, asked a few questions and stopped. A GTP engine is asked its name, its version and whether it
// analyses (KataGo's kata-analyze gives candidates with a score, Leela Zero's lz-analyze without one);
// KataGo's analysis engine (the command for whole games) is asked its version. The owner polls: an engine may
// take seconds to answer (it loads its network first), or minutes when KataGo tunes itself for the GPU.
#pragma once

#include "base/str.h"

typedef enum EngineProbeKind {
    ENGINE_PROBE_GTP,        // the engine command: speaks GTP
    ENGINE_PROBE_ANALYSIS,   // the whole-game command: KataGo's JSON analysis engine
} EngineProbeKind;

typedef enum EngineProbeState {
    ENGINE_PROBE_RUNNING,
    ENGINE_PROBE_DONE,
    ENGINE_PROBE_FAILED,
} EngineProbeState;

typedef struct EngineProbeResult {
    EngineProbeState state;
    char name[64];       // GTP name ("KataGo", "Leela Zero"...); "KataGo" for the analysis engine
    char version[64];
    bool kata_analyze;   // analyses with a score
    bool lz_analyze;     // analyses (KataGo knows this one too)
    char log[200];       // the program's latest log line
    char error[240];     // FAILED: why
} EngineProbeResult;

typedef struct EngineProbe EngineProbe;

// NULL with `error` when the command is empty or its program cannot be started.
EngineProbe *engine_probe_start(EngineProbeKind kind, StringView command, String *error);
EngineProbeResult engine_probe_poll(EngineProbe *probe);
void engine_probe_stop(EngineProbe *probe);   // ends the program; NULL is fine

// The engine kind a profile for this engine gets: "katago-gtp" when it knows kata-analyze, else "gtp".
const char *engine_probe_profile_kind(const EngineProbeResult *result);

// One line of a GTP engine's output as a reply: "=3 KataGo" -> id 3, ok, "KataGo". False for other lines.
bool gtp_reply_parse(StringView line, i32 *id, bool *ok, StringView *text);
