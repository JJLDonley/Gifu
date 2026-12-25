// engine_profile.h - data-driven engine definitions and the engine factory.
//
// assets/data/engines.kv, then <config_dir>/engines.kv. Keys are
// "<profile-id>.<field>"; profiles keep their first-appearance order:
//   katago-opencl.name     = KataGo · OpenCL
//   katago-opencl.kind     = katago-gtp
//   katago-opencl.program  = ${root}/katago/${platform}-opencl/katago${exe}
//   katago-opencl.model    = ${root}/katago/networks
//   katago-opencl.config   = ...
//   katago-opencl.analysis_config = ...           (enables fast whole-game analysis)
//   katago-opencl.human_model = ${root}/katago/networks/human  (human SL network,
//                                                   loaded when present: -human-model; the
//                                                   strength is humanSLProfile from config)
//   katago-human.human_required = true              (unavailable without it)
//   katago-opencl.arg      = -override-config     (repeat for each argument)
//   katago-opencl.platforms = linux, windows        (optional)
//   remote.launcher = ssh -T user@gpu-box           (space-separated prefix; program,
//                                                   model and config are remote paths)
//
// Strings may contain variables: ${root} (install root), ${exe_dir},
// ${platform} (windows|linux|macos) and ${exe} (".exe" on Windows, else "").
// A `model` that names a directory picks the most recently installed network inside it.
#pragma once

#include "base/kv.h"
#include "platform/os.h"
#include "engine/batch_analyzer.h"
#include "engine/engine.h"
#include "engine/katago_tuning.h"

typedef struct EngineProfile {
    String id;
    String name;
    String kind;        // "katago-gtp"
    String program;
    String model;
    String config;
    String analysis_config;   // enables the JSON batch analyzer for this engine
    String human_model;       // human SL network (empty = none / not installed)
    bool human_required;      // profile is unusable without its human network (human-style play)
    bool cpu;                 // device = cpu (else gpu); lists show GPU profiles first
    bool device_set;          // device given (else guessed: "CPU" in the name)
    String working_dir;
    StringVec args;
    StringVec launcher;   // e.g. ssh -T user@host: the engine runs remotely
    StringVec platforms;   // empty = all
    // An engine of the user's own, given as the command that starts it (field `command`): program and args are
    // that command, run exactly as written. Gifu adds no argument, so the KataGo settings do not apply to it.
    bool as_written;
    // The same for whole games (field `analysis_command`, e.g. katago analysis -model M -config C).
    String analysis_program;
    StringVec analysis_args;
} EngineProfile;

typedef Vec(EngineProfile) EngineProfileVec;

typedef struct PathVars {
    String root;
    String exe_dir;
    // A model / human_model that is a directory resolves to this file in it when it
    // exists (Settings -> KataGo), else to the most recently installed network.
    StringView network, human_network;
} PathVars;

String path_vars_expand(const PathVars *vars, StringView text);

// A command line as typed in a terminal, in its words: spaces separate them, "..." and '...' keep a word with
// spaces together (the quotes go; \" inside "..." is a quote). Backslashes stay: Windows paths have them.
void engine_command_split(StringView command, StringVec *out);

// Adds/overrides profiles from a key=value file (only those for this platform).
void engine_profiles_from_kv(const KvFile *kv, const PathVars *vars, EngineProfileVec *out);
void engine_profiles_free(EngineProfileVec *profiles);
const EngineProfile *engine_profiles_find(const EngineProfileVec *profiles, StringView id);
// True when the program (and model, if any) exist on disk.
bool engine_profile_available(const EngineProfile *profile);
// The KataGo the game review runs, whatever the engine in use is: an installed KataGo on this
// computer with the human SL network and an analysis config. `preferred` when it is one, else
// the first such profile on the GPU, else on the CPU. NULL: none is installed.
const EngineProfile *engine_profiles_find_human_katago(const EngineProfileVec *profiles, const EngineProfile *preferred);

// Factory: maps profile.kind to a concrete Engine implementation. `human_profile`
// (e.g. "rank_5k", "preaz_1d", "proyear_1990") sets humanSLProfile when the
// profile has a human_model; ignored otherwise.
// `tuning` (may be NULL) adds the user's KataGo settings.
Engine *engine_create(const EngineProfile *profile, StringView human_profile, const KataGoTuning *tuning, String *error);
// Batch analyzer for the profile (NULL with an error when it has no analysis_config).
BatchAnalyzer *batch_analyzer_create(const EngineProfile *profile, const KataGoTuning *tuning, String *error);
bool engine_profile_can_batch(const EngineProfile *profile);
// First available profile with a human network (preferring `preferred`), or NULL.
const EngineProfile *engine_profiles_find_human(const EngineProfileVec *profiles, StringView preferred);
