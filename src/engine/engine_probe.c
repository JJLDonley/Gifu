#include "engine/engine_probe.h"

#include "base/json.h"
#include "base/vec.h"
#include "engine/engine_profile.h"
#include "platform/line_channel.h"
#include "platform/os.h"

#include <stdio.h>
#include <stdlib.h>

enum { ASK_NAME = 1, ASK_VERSION, ASK_KATA, ASK_LZ };
#define ANALYSIS_ID "gifu-check"

struct EngineProbe {
    EngineProbeKind kind;
    LineChannel *channel;
    EngineProbeResult result;
};

bool gtp_reply_parse(StringView line, i32 *id, bool *ok, StringView *text) {
    if (line.len == 0 || (line.data[0] != '=' && line.data[0] != '?')) return false;
    *ok = line.data[0] == '=';
    isize i = 1;
    i32 n = 0;
    bool digits = false;
    for (; i < line.len && line.data[i] >= '0' && line.data[i] <= '9' && n < 100000000; ++i) n = n * 10 + (line.data[i] - '0'), digits = true;
    *id = digits ? n : -1;
    *text = sv_trim(sv_drop(line, i));
    return true;
}

static void copy_text(char *out, usize capacity, StringView text) { snprintf(out, capacity, SV_FMT, SV_ARG(text)); }

static void fail(EngineProbe *p, const char *why) {
    p->result.state = ENGINE_PROBE_FAILED;
    snprintf(p->result.error, sizeof(p->result.error), "%s", why);
}

EngineProbe *engine_probe_start(EngineProbeKind kind, StringView command, String *error) {
    StringVec words = { 0 };
    engine_command_split(command, &words);
    if (words.len == 0) {
        if (error) *error = string_from(SV("the command is empty"));
        return NULL;
    }
    StringView args[64];
    isize argc = 0;
    for (isize i = 1; i < words.len && argc < (isize)countof(args); ++i) args[argc++] = string_sv(&words.items[i]);
    // Where Gifu runs it later: the program's own folder (engine_profile.c program_dir).
    StringView program = string_sv(&words.items[0]), dir = path_dirname(program);
    ProcessSpec spec = { program, args, argc, os_dir_exists(dir) ? dir : SV(""), NULL, 0 };
    LineChannel *channel = line_channel_start(&spec, error);
    string_vec_free(&words);
    if (!channel) return NULL;
    EngineProbe *p = calloc(1, sizeof(EngineProbe));
    if (!p) abort();
    p->kind = kind;
    p->channel = channel;
    if (kind == ENGINE_PROBE_GTP) {
        static const char *const ASK[] = { "1 name", "2 version", "3 known_command kata-analyze", "4 known_command lz-analyze" };
        for (isize i = 0; i < (isize)countof(ASK); ++i) line_channel_send(channel, sv(ASK[i]));
    } else {
        line_channel_send(channel, SV("{\"id\":\"" ANALYSIS_ID "\",\"action\":\"query_version\"}"));
    }
    return p;
}

static void on_gtp_line(EngineProbe *p, StringView line) {
    i32 id;
    bool ok;
    StringView text;
    if (line.len && line.data[0] == '{') {   // KataGo's analysis engine answers a GTP command with a JSON error
        fail(p, "this command starts KataGo's analysis engine. The engine command must start GTP (katago gtp ...)");
        return;
    }
    if (!gtp_reply_parse(line, &id, &ok, &text)) return;
    if (id == ASK_NAME && ok) copy_text(p->result.name, sizeof(p->result.name), text);
    if (id == ASK_VERSION && ok) copy_text(p->result.version, sizeof(p->result.version), text);
    if (id == ASK_KATA) p->result.kata_analyze = ok && sv_eq(text, SV("true"));
    if (id == ASK_LZ) {
        p->result.lz_analyze = ok && sv_eq(text, SV("true"));
        p->result.state = ENGINE_PROBE_DONE;   // the last question: it answered them all
    }
}

static void on_analysis_line(EngineProbe *p, StringView line) {
    i32 id;
    bool ok;
    StringView text;
    if (gtp_reply_parse(line, &id, &ok, &text)) {   // a GTP engine answers the query with "? unknown command"
        fail(p, "this command starts a GTP engine. The whole-game command must start KataGo's analysis engine (katago analysis ...)");
        return;
    }
    JsonDoc doc = { 0 };
    String err = { 0 };
    if (json_parse(line, &doc, &err)) {
        if (sv_eq(json_string(json_get(json_root(&doc), "id"), SV("")), SV(ANALYSIS_ID))) {
            copy_text(p->result.name, sizeof(p->result.name), SV("KataGo"));
            copy_text(p->result.version, sizeof(p->result.version), json_string(json_get(json_root(&doc), "version"), SV("")));
            p->result.state = ENGINE_PROBE_DONE;
        }
        json_free(&doc);
    }
    string_free(&err);
}

EngineProbeResult engine_probe_poll(EngineProbe *p) {
    Line line;
    while (p->result.state == ENGINE_PROBE_RUNNING && line_channel_poll(p->channel, &line)) {
        StringView text = sv_trim(string_sv(&line.text));
        if (line.kind == LINE_EXITED) {
            fail(p, "the program ended before it answered");
        } else if (line.kind == LINE_STDERR) {
            if (text.len) copy_text(p->result.log, sizeof(p->result.log), text);
        } else if (p->kind == ENGINE_PROBE_GTP) {
            on_gtp_line(p, text);
        } else {
            on_analysis_line(p, text);
        }
        line_free(&line);
    }
    return p->result;
}

void engine_probe_stop(EngineProbe *p) {
    if (!p) return;
    line_channel_stop(p->channel, p->kind == ENGINE_PROBE_GTP ? SV("quit") : SV(""));
    free(p);
}

const char *engine_probe_profile_kind(const EngineProbeResult *result) { return result->kata_analyze ? "katago-gtp" : "gtp"; }
