// custom_engines.h - the user's own engines (Analysis -> Custom engines...).
//
// An engine is a name and the command that starts it, as typed in a terminal; Gifu runs the command
// exactly as written. The list lives in <config_dir>/custom_engines.kv, in the engine profile format
// (engine/engine_profile.h), and is loaded after engines.kv:
//
//   custom-1.name = My KataGo
//   custom-1.kind = katago-gtp                      what the engine said it is when it was checked
//   custom-1.command = "D:\KataGo\katago.exe" gtp -model D:\nets\b28.bin.gz -config D:\KataGo\gtp.cfg
//   custom-1.analysis_command = ...                 optional: KataGo's analysis engine, for whole games
//
// The window writes this file whole. Hand-written profiles belong in <config_dir>/engines.kv.
#pragma once

#include "base/kv.h"
#include "base/vec.h"

#define CUSTOM_ENGINES_FILE "custom_engines.kv"

typedef struct CustomEngine {
    String id;                 // "custom-N"
    String name;
    String kind;               // "katago-gtp" (analyses with a score) | "gtp"
    String command;
    String analysis_command;   // may be empty
} CustomEngine;

typedef Vec(CustomEngine) CustomEngineVec;

void custom_engines_from_kv(const KvFile *kv, CustomEngineVec *out);
void custom_engines_write(const CustomEngineVec *list, String *out);
void custom_engines_load(StringView path, CustomEngineVec *out);   // a missing file is an empty list
NODISCARD bool custom_engines_save(StringView path, const CustomEngineVec *list);
void custom_engines_free(CustomEngineVec *list);
void custom_engine_free(CustomEngine *engine);

// Adds an engine (a new id) or, with `id` of one in the list, replaces it. Line breaks in the texts become
// spaces. Returns its place in the list.
isize custom_engines_put(CustomEngineVec *list, StringView id, StringView name, StringView kind, StringView command,
                         StringView analysis_command);
void custom_engines_remove(CustomEngineVec *list, isize index);
