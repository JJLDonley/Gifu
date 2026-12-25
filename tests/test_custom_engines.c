// The user's own engines: the command as written, the saved list, and the check that asks a command
// what engine it starts (against this test program playing the engines).
#include "test.h"

#include "app/custom_engines.h"
#include "engine/engine_probe.h"
#include "engine/engine_profile.h"
#include "platform/line_channel.h"
#include "platform/os.h"

#include <stdio.h>
#include <string.h>

// ---- The engines the check is tried on: gifu_tests --engine-child MODE --------------------------

static void reply(i32 id, const char *text) {
    printf("=%d %s\n\n", id, text);
    fflush(stdout);
}

// A GTP engine: `katago` knows kata-analyze and lz-analyze, else neither.
static int play_gtp(bool katago) {
    char line[512];
    fprintf(stderr, "loading the network\n");
    fflush(stderr);
    while (fgets(line, sizeof(line), stdin)) {
        i32 id = 0;
        char command[64] = "", arg[64] = "";
        if (sscanf(line, "%d %63s %63s", &id, command, arg) < 2) {
            printf("? unknown command\n\n");
            fflush(stdout);
            continue;
        }
        if (strcmp(command, "name") == 0) reply(id, katago ? "KataGo" : "GNU Go");
        else if (strcmp(command, "version") == 0) reply(id, katago ? "1.16.0" : "3.8");
        else if (strcmp(command, "known_command") == 0) reply(id, katago ? "true" : "false");
        else if (strcmp(command, "quit") == 0) return reply(id, ""), 0;
        else printf("?%d unknown command\n\n", id), fflush(stdout);
    }
    return 0;
}

// KataGo's analysis engine: one JSON answer for each line.
static int play_analysis(void) {
    char line[512];
    while (fgets(line, sizeof(line), stdin)) {
        if (strstr(line, "query_version")) printf("{\"action\":\"query_version\",\"git_hash\":\"abc\",\"id\":\"gifu-check\",\"version\":\"1.16.0\"}\n");
        else printf("{\"error\":\"Could not parse input line as json\"}\n");
        fflush(stdout);
    }
    return 0;
}

int engine_child_main(const char *mode) {
    if (strcmp(mode, "katago") == 0) return play_gtp(true);
    if (strcmp(mode, "plain") == 0) return play_gtp(false);
    if (strcmp(mode, "analysis") == 0) return play_analysis();
    fprintf(stderr, "no network file\n");   // "broken": says why and ends
    return 1;
}

// ---- Tests ------------------------------------------------------------------------------------

static void test_split(void) {
    StringVec w = { 0 };
    engine_command_split(SV("  \"C:\\My KataGo\\katago.exe\" gtp -model D:\\nets\\b28.bin.gz  -config 'my gtp.cfg' -x \"a \\\"b\\\"\" \"\" "), &w);
    CHECK_EQ(w.len, 9);
    if (w.len == 9) {
        CHECK_SV(string_sv(&w.items[0]), SV("C:\\My KataGo\\katago.exe"));
        CHECK_SV(string_sv(&w.items[1]), SV("gtp"));
        CHECK_SV(string_sv(&w.items[3]), SV("D:\\nets\\b28.bin.gz"));
        CHECK_SV(string_sv(&w.items[5]), SV("my gtp.cfg"));
        CHECK_SV(string_sv(&w.items[7]), SV("a \"b\""));
        CHECK_SV(string_sv(&w.items[8]), SV(""));
    }
    string_vec_free(&w);
    engine_command_split(SV("   "), &w);
    CHECK_EQ(w.len, 0);
    engine_command_split(SV("ssh -T me@box /opt/katago/katago gtp"), &w);
    CHECK_EQ(w.len, 5);
    string_vec_free(&w);
}

// A profile that is one command: program and arguments are the command's words, nothing else.
static void test_profile(void) {
    KvFile kv = { 0 };
    kv_parse(&kv, SV("mine.name = My KataGo\n"
                     "mine.kind = katago-gtp\n"
                     "mine.command = \"/opt/my katago/katago\" gtp -model /nets/b28.bin.gz -config /opt/gtp.cfg\n"
                     "mine.analysis_command = /opt/katago analysis -config /opt/analysis.cfg\n"
                     "other.kind = gtp\n"
                     "other.command = gnugo --mode gtp\n"));
    PathVars vars = { 0 };
    EngineProfileVec profiles = { 0 };
    engine_profiles_from_kv(&kv, &vars, &profiles);
    const EngineProfile *mine = engine_profiles_find(&profiles, SV("mine")), *other = engine_profiles_find(&profiles, SV("other"));
    CHECK(mine && other);
    if (mine && other) {
        CHECK(mine->as_written && other->as_written);
        CHECK_SV(string_sv(&mine->program), SV("/opt/my katago/katago"));
        CHECK_EQ(mine->args.len, 5);
        CHECK_SV(string_sv(&mine->args.items[0]), SV("gtp"));
        CHECK_SV(string_sv(&mine->args.items[4]), SV("/opt/gtp.cfg"));
        CHECK_SV(string_sv(&mine->analysis_program), SV("/opt/katago"));
        CHECK_EQ(mine->analysis_args.len, 3);
        CHECK(mine->model.len == 0 && mine->config.len == 0);
        // Listed whether or not the program is a file here (a name on the PATH, ssh...).
        CHECK(engine_profile_available(mine) && engine_profile_available(other));
        CHECK(engine_profile_can_batch(mine));
        CHECK(!engine_profile_can_batch(other));   // no whole-game command, and not KataGo
        CHECK_SV(string_sv(&other->program), SV("gnugo"));
        CHECK_EQ(other->args.len, 2);
        CHECK(engine_profiles_find_human_katago(&profiles, mine) == NULL);   // the game review runs an installed KataGo
    }
    engine_profiles_free(&profiles);
    kv_free(&kv);
}

static void test_list(void) {
    CustomEngineVec list = { 0 };
    StringView command = SV("\"C:\\My KataGo\\katago.exe\" gtp -model D:\\nets\\new.bin.gz -config \"D:\\a b\\gtp.cfg\" -override-config a=1,b=2 # x ; y");
    CHECK_EQ(custom_engines_put(&list, SV(""), SV("  My KataGo \n"), SV("katago-gtp"), command, SV("katago analysis\r\n-config a.cfg")), 0);
    CHECK_EQ(custom_engines_put(&list, SV(""), SV("GNU Go"), SV("gtp"), SV("gnugo --mode gtp"), SV("")), 1);
    CHECK_SV(string_sv(&list.items[0].id), SV("custom-1"));
    CHECK_SV(string_sv(&list.items[1].id), SV("custom-2"));
    CHECK_SV(string_sv(&list.items[0].name), SV("My KataGo"));
    CHECK_SV(string_sv(&list.items[0].analysis_command), SV("katago analysis  -config a.cfg"));   // one line
    // Written and read back unchanged: quotes, backslashes, '=', '#', ';'.
    String text = { 0 };
    custom_engines_write(&list, &text);
    KvFile kv = { 0 };
    kv_parse(&kv, string_sv(&text));
    CustomEngineVec back = { 0 };
    custom_engines_from_kv(&kv, &back);
    CHECK_EQ(back.len, 2);
    if (back.len == 2) {
        CHECK_SV(string_sv(&back.items[0].id), SV("custom-1"));
        CHECK_SV(string_sv(&back.items[0].name), SV("My KataGo"));
        CHECK_SV(string_sv(&back.items[0].kind), SV("katago-gtp"));
        CHECK_SV(string_sv(&back.items[0].command), command);
        CHECK_SV(string_sv(&back.items[0].analysis_command), SV("katago analysis  -config a.cfg"));
        CHECK_SV(string_sv(&back.items[1].command), SV("gnugo --mode gtp"));
        CHECK(back.items[1].analysis_command.len == 0);
    }
    // The same text is what the engine lists read.
    PathVars vars = { 0 };
    EngineProfileVec profiles = { 0 };
    engine_profiles_from_kv(&kv, &vars, &profiles);
    const EngineProfile *p = engine_profiles_find(&profiles, SV("custom-1"));
    CHECK(p && p->as_written && sv_eq(string_sv(&p->program), SV("C:\\My KataGo\\katago.exe")) && sv_eq(string_sv(&p->name), SV("My KataGo")));
    CHECK(p && p->args.len == 11 && sv_eq(string_sv(&p->args.items[4]), SV("D:\\a b\\gtp.cfg")));
    engine_profiles_free(&profiles);
    // Replace one in place; remove one; the next new id is the first free number.
    CHECK_EQ(custom_engines_put(&list, SV("custom-1"), SV("Renamed"), SV("gtp"), SV("x"), SV("")), 0);
    CHECK_EQ(list.len, 2);
    CHECK_SV(string_sv(&list.items[0].name), SV("Renamed"));
    custom_engines_remove(&list, 0);
    CHECK_EQ(list.len, 1);
    CHECK_SV(string_sv(&list.items[0].id), SV("custom-2"));
    CHECK_EQ(custom_engines_put(&list, SV(""), SV("Third"), SV("gtp"), SV("y"), SV("")), 1);
    CHECK_SV(string_sv(&list.items[1].id), SV("custom-1"));
    // The file itself.
    String path = path_join(SV(GIFU_TEST_OUTPUT_DIR), SV("test-custom/" CUSTOM_ENGINES_FILE));
    CHECK(custom_engines_save(string_sv(&path), &list));
    CustomEngineVec loaded = { 0 };
    custom_engines_load(string_sv(&path), &loaded);
    CHECK_EQ(loaded.len, 2);
    custom_engines_free(&loaded);
    custom_engines_load(SV("no/such/file.kv"), &loaded);
    CHECK_EQ(loaded.len, 0);
    custom_engines_free(&loaded);
    custom_engines_free(&back);
    custom_engines_free(&list);
    kv_free(&kv);
    string_free(&text);
    string_free(&path);
}

static void test_reply(void) {
    i32 id;
    bool ok;
    StringView text;
    CHECK(gtp_reply_parse(SV("=3 KataGo"), &id, &ok, &text) && id == 3 && ok && sv_eq(text, SV("KataGo")));
    CHECK(gtp_reply_parse(SV("?12 unknown command"), &id, &ok, &text) && id == 12 && !ok && sv_eq(text, SV("unknown command")));
    CHECK(gtp_reply_parse(SV("= true"), &id, &ok, &text) && id == -1 && ok && sv_eq(text, SV("true")));
    CHECK(gtp_reply_parse(SV("=4"), &id, &ok, &text) && id == 4 && text.len == 0);
    CHECK(!gtp_reply_parse(SV("info move D4"), &id, &ok, &text));
    CHECK(!gtp_reply_parse(SV(""), &id, &ok, &text));
}

// This program as an engine: its path in quotes (it may have spaces).
static EngineProbeResult check(EngineProbeKind kind, const char *mode) {
    String dir = os_executable_dir();
    String exe = path_join(string_sv(&dir), SV("gifu_tests"));
    string_push_cstr(&exe, os_executable_suffix());
    String command = string_format("\"%s\" --engine-child %s", string_cstr(&exe), mode);
    String err = { 0 };
    EngineProbeResult r = { .state = ENGINE_PROBE_FAILED };
    EngineProbe *probe = engine_probe_start(kind, string_sv(&command), &err);
    if (!probe) fprintf(stderr, "    %s\n", string_cstr(&err));
    CHECK(probe != NULL);
    if (probe) {
        for (f64 until = os_time_seconds() + 30.0; os_time_seconds() < until;) {
            r = engine_probe_poll(probe);
            if (r.state != ENGINE_PROBE_RUNNING) break;
            os_sleep_ms(5);
        }
        engine_probe_stop(probe);
    }
    string_free(&err), string_free(&command), string_free(&exe), string_free(&dir);
    return r;
}

static void test_probe(void) {
    EngineProbeResult r = check(ENGINE_PROBE_GTP, "katago");
    CHECK(r.state == ENGINE_PROBE_DONE);
    CHECK(strcmp(r.name, "KataGo") == 0 && strcmp(r.version, "1.16.0") == 0);
    CHECK(r.kata_analyze && r.lz_analyze);
    CHECK(strcmp(engine_probe_profile_kind(&r), "katago-gtp") == 0);

    r = check(ENGINE_PROBE_GTP, "plain");
    CHECK(r.state == ENGINE_PROBE_DONE);
    CHECK(strcmp(r.name, "GNU Go") == 0 && !r.kata_analyze && !r.lz_analyze);
    CHECK(strcmp(engine_probe_profile_kind(&r), "gtp") == 0);

    r = check(ENGINE_PROBE_ANALYSIS, "analysis");
    CHECK(r.state == ENGINE_PROBE_DONE);
    CHECK(strcmp(r.version, "1.16.0") == 0);

    // The two commands in each other's place are told apart.
    r = check(ENGINE_PROBE_GTP, "analysis");
    CHECK(r.state == ENGINE_PROBE_FAILED && strstr(r.error, "analysis engine"));
    r = check(ENGINE_PROBE_ANALYSIS, "plain");
    CHECK(r.state == ENGINE_PROBE_FAILED && strstr(r.error, "GTP engine"));

    // A program that ends without answering: failed, with its last words.
    r = check(ENGINE_PROBE_GTP, "broken");
    CHECK(r.state == ENGINE_PROBE_FAILED && strstr(r.error, "ended before"));
    CHECK(strstr(r.log, "no network file"));

    // No such program, no command.
    String err = { 0 };
    CHECK(engine_probe_start(ENGINE_PROBE_GTP, SV("/no/such/engine gtp"), &err) == NULL);
    CHECK(err.len > 0);
    string_free(&err);
    CHECK(engine_probe_start(ENGINE_PROBE_GTP, SV("   "), &err) == NULL);
    string_free(&err);
    line_channel_wait_reapers(5000);
}

void register_custom_engine_tests(void) {
    test_register("custom_engines/command_split", test_split);
    test_register("custom_engines/profile", test_profile);
    test_register("custom_engines/list", test_list);
    test_register("custom_engines/gtp_reply", test_reply);
    test_register("custom_engines/check", test_probe);
}
