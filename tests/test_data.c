// Validates the shipped data files so a typo in JSON fails CI, not the user.
#include "test.h"

#include <string.h>

#include "app/config.h"
#include "app/installer.h"
#include "base/sexpr.h"
#include "app/i18n.h"
#include "base/kv.h"
#include "app/keymap.h"
#include "platform/os.h"
#include "engine/engine_profile.h"

static String asset_path(StringView relative) {
    String assets = path_join(SV(GIFU_SOURCE_DIR), SV("assets"));
    String full = path_join(string_sv(&assets), relative);
    string_free(&assets);
    return full;
}

static void test_themes_parse(void) {
    String dir = asset_path(SV("themes"));
    StringVec names = { 0 };
    CHECK(os_list_dir(string_sv(&dir), &names));
    int themes = 0;
    vec_foreach(String, n, &names) {
        if (!sv_ends_with(string_sv(n), SV(".theme"))) continue;
        String path = path_join(string_sv(&dir), string_sv(n));
        KvFile kv = { 0 };
        CHECK(kv_load(&kv, string_sv(&path)));
        CHECK(kv_get(&kv, SV("name"), SV("")).len > 0);
        vec_foreach(KvEntry, e, &kv.entries) {
            // Every key is either "extends", a known group, or a colour.
            static const char *const GROUPS[] = { "extends", "name", "dark", "colors.", "background.", "board.", "stones.", "shape.", "fonts." };
            bool ok = false;
            for (int g = 0; g < (int)countof(GROUPS); ++g) ok |= sv_starts_with(e->key, sv(GROUPS[g]));
            if (!ok) fprintf(stderr, "    %s:%d: unexpected key '%.*s'\n", string_cstr(n), e->line, SV_ARG(e->key));
            CHECK(ok);
        }
        kv_free(&kv);
        string_free(&path);
        themes++;
    }
    CHECK(themes >= 4);
    string_vec_free(&names);
    string_free(&dir);
}

static void test_kv(void) {
    KvFile kv = { 0 };
    kv_parse(&kv, SV("# comment\n; also comment\nname = Coffee Paper\ncolors.text=#33251A\nquoted = \"  spaced # not a comment \"\n"
                     "esc = a\\u00E9b\nlong = one \\\n  two\ndup = 1\ndup = 2\nflag = yes\n"));
    CHECK_SV(kv_get(&kv, SV("name"), SV("")), SV("Coffee Paper"));
    CHECK_SV(kv_get(&kv, SV("colors.text"), SV("")), SV("#33251A"));
    CHECK_SV(kv_get(&kv, SV("quoted"), SV("")), SV("  spaced # not a comment "));
    CHECK_SV(kv_get(&kv, SV("esc"), SV("")), SV("aéb"));
    CHECK_SV(kv_get(&kv, SV("long"), SV("")), SV("one two"));
    CHECK_SV(kv_get(&kv, SV("dup"), SV("")), SV("2"));
    CHECK_EQ(kv.entries.items[1].line, 4);
    bool b = false;
    CHECK(kv_parse_bool(kv_get(&kv, SV("flag"), SV("")), &b) && b);
    kv_free(&kv);
}

static bool load_kv_asset(const char *relative, KvFile *kv) {
    String path = asset_path(sv(relative));
    bool ok = kv_load(kv, string_sv(&path));
    string_free(&path);
    return ok;
}

static void test_keymap(void) {
    KeyChord c;
    CHECK(key_chord_parse(SV("Ctrl+Shift+O"), &c) && c.key == 'O' && c.mods == (KEYMOD_CTRL | KEYMOD_SHIFT));
    CHECK(key_chord_parse(SV("Right"), &c) && c.key == 262 && c.mods == 0);
    CHECK(!key_chord_parse(SV("Ctrl+"), &c));
    // Mouse buttons bind like keys (middle and the thumb buttons; left / right stay with the board).
    CHECK(key_chord_parse(SV("Mouse4"), &c) && c.key == KEY_MOUSE_BASE + 3 && key_chord_is_mouse(c.key));
    CHECK(key_chord_parse(SV("Ctrl+MouseMiddle"), &c) && c.key == KEY_MOUSE_BASE + 2 && c.mods == KEYMOD_CTRL);
    {
        char text[32];
        key_chord_format((KeyChord){ KEY_MOUSE_BASE + 4, KEYMOD_SHIFT }, text, (i32)sizeof(text));
        CHECK(strcmp(text, "Shift+Mouse5") == 0);
    }
    CHECK(!key_chord_parse(SV("MouseLeft"), &c));
    KvFile kv = { 0 };
    CHECK(load_kv_asset("data/keymap.kv", &kv));
    Keymap km = { 0 };
    keymap_load_kv(&km, &kv, SV("keymap.kv"));
    CHECK_EQ(km.bindings.len, kv.entries.len);   // every line is a valid binding
    CHECK(keymap_lookup(&km, (KeyChord){ 262, 0 }) != NULL);
    // A user layer overrides a chord.
    KvFile user = { 0 };
    kv_parse(&user, SV("Right = nav.last\n"));
    keymap_load_kv(&km, &user, SV("user"));
    CHECK_SV(string_sv(&keymap_lookup(&km, (KeyChord){ 262, 0 })->command), SV("nav.last"));
    keymap_free(&km);
    kv_free(&user);

    // Settings -> Keys: the saved file holds only the differences, and loading it
    // over the defaults gives the edited keymap back (unbound defaults as "none").
    Keymap defaults = { 0 }, edited = { 0 };
    keymap_load_kv(&defaults, &kv, SV("keymap.kv"));
    keymap_load_kv(&edited, &kv, SV("keymap.kv"));
    keymap_clear_command(&edited, SV("nav.back"));                        // Left, Up and Mouse4
    keymap_set(&edited, (KeyChord){ 'S', KEYMOD_CTRL }, SV("game.resign"));   // taken from file.save
    keymap_set(&edited, (KeyChord){ 'Q', KEYMOD_ALT }, SV("nav.back"));
    CHECK(keymap_find_command(&edited, SV("file.save")) == NULL);
    String diff = keymap_diff_kv(&edited, &defaults);
    KvFile saved = { 0 };
    kv_parse(&saved, string_sv(&diff));
    CHECK_EQ(saved.entries.len, 5);   // Left/Up/Mouse4 = none, Ctrl+S, Alt+Q
    Keymap reloaded = { 0 };
    keymap_load_kv(&reloaded, &kv, SV("keymap.kv"));
    keymap_load_kv(&reloaded, &saved, SV("user"));
    CHECK_EQ(reloaded.bindings.len, edited.bindings.len);
    vec_foreach(KeyBinding, b, &edited.bindings) {
        const KeyBinding *r = keymap_lookup(&reloaded, b->chord);
        CHECK(r && sv_eq(string_sv(&r->command), string_sv(&b->command)));
    }
    CHECK(keymap_lookup(&reloaded, (KeyChord){ 263, 0 }) == NULL);   // Left unbound
    keymap_free(&reloaded);
    kv_free(&saved);
    string_free(&diff);
    keymap_free(&edited);
    keymap_free(&defaults);
    kv_free(&kv);
}

// data/icons.kv: every entry is "@icon [text]" for a command id (ui.c checks the
// ids and icon names against the registries at startup).
static void test_icons(void) {
    KvFile kv = { 0 };
    CHECK(load_kv_asset("data/icons.kv", &kv));
    CHECK(kv.entries.len >= 10);
    CHECK(sv_find(kv_get(&kv, SV("names_setting"), SV("")), SV("analysis.candidates")) >= 0);
    vec_foreach(KvEntry, e, &kv.entries) {
        if (sv_eq(e->key, SV("names_setting"))) continue;
        if (sv_starts_with(e->key, SV("setting."))) {   // <setting key> [when_on] [tip=...]
            StringView rest = e->value;
            CHECK(config_field(sv_chop_token(&rest)) != NULL);
            continue;
        }
        CHECK(sv_find_char(e->key, '.') > 0);
        CHECK(sv_starts_with(e->value, SV("@")));
    }
    CHECK(sv_eq(kv_get(&kv, SV("analysis.candidates"), SV("")), SV("@candidates")));
    CHECK(sv_eq(kv_get(&kv, SV("view.coordinates"), SV("")), SV("@coordinates")));
    kv_free(&kv);
}

static void test_engine_profiles(void) {
    KvFile kv = { 0 };
    CHECK(load_kv_asset("data/engines.kv", &kv));
    PathVars vars = { string_from(SV(GIFU_SOURCE_DIR)), string_from(SV(".")) };
    EngineProfileVec profiles = { 0 };
    engine_profiles_from_kv(&kv, &vars, &profiles);
    CHECK(profiles.len >= 1);
    vec_foreach(EngineProfile, p, &profiles) {
        CHECK(sv_find(string_sv(&p->program), SV("${")) < 0);
        printf("    profile %-16s available=%d model=%s\n", string_cstr(&p->id), engine_profile_available(p), string_cstr(&p->model));
        // Leela's network copies (--weights FILE) are shipped from leela/weights/.
        for (isize i = 0; i + 1 < p->args.len; ++i) {
            if (!sv_eq(string_sv(&p->args.items[i]), SV("--weights"))) continue;
            String shipped = path_join(SV(GIFU_SOURCE_DIR "/leela/weights"), path_basename(string_sv(&p->args.items[i + 1])));
            if (!os_file_exists(string_sv(&shipped))) fprintf(stderr, "    %s: missing %s\n", string_cstr(&p->id), string_cstr(&shipped));
            CHECK(os_file_exists(string_sv(&shipped)));
            string_free(&shipped);
        }
    }
    for (const char *const *id = (const char *const[]){ "leela", "leela-fp16", "leela-q8", "leela-q6", "leela-opencl", "leela-opencl-fp16",
                                                        "leela-opencl-q8", "leela-opencl-q6", NULL };
         *id; ++id) {
        CHECK(engine_profiles_find(&profiles, sv(*id)) != NULL);
    }
    // Every engine build the download window offers has a profile: a downloaded build can be chosen.
    for (isize b = 0; b < katago_backend_count(); ++b) {
        String folder = string_format("/katago/%s-%s/katago", os_platform_name(), katago_backend_at(b)->dir);
        bool found = false;
        vec_foreach(EngineProfile, p, &profiles) {
            if (sv_find(string_sv(&p->program), string_sv(&folder)) >= 0 && p->analysis_config.len && !p->human_required) found = true;
        }
        if (!found) fprintf(stderr, "    no engine profile for the %s build\n", katago_backend_at(b)->id);
        CHECK(found);
        string_free(&folder);
    }
    // Every engine list: GPU profiles first, then CPU ones; each shipped profile says which.
    for (isize i = 0; i < profiles.len; ++i) {
        CHECK(profiles.items[i].device_set);
        if (i > 0) CHECK(!(profiles.items[i - 1].cpu && !profiles.items[i].cpu));
        CHECK(profiles.items[i].cpu == (sv_find(string_sv(&profiles.items[i].name), SV("CPU")) >= 0));
    }
    // User layer: override one field set, add args.
    KvFile user = { 0 };
    kv_parse(&user, SV("katago-opencl.name = Mine\nkatago-opencl.program = /x/katago\nkatago-opencl.arg = -a\nkatago-opencl.arg = b c\n"));
    engine_profiles_from_kv(&user, &vars, &profiles);
    const EngineProfile *p = engine_profiles_find(&profiles, SV("katago-opencl"));
    CHECK(p && sv_eq(string_sv(&p->name), SV("Mine")) && p->args.len == 2);
    KvFile remote = { 0 };
    kv_parse(&remote, SV("gpu.launcher = ssh -T  user@box\ngpu.program = /opt/katago\n"));
    engine_profiles_from_kv(&remote, &vars, &profiles);
    const EngineProfile *r = engine_profiles_find(&profiles, SV("gpu"));
    CHECK(r && r->launcher.len == 3 && engine_profile_available(r));
    if (r && r->launcher.len == 3) CHECK_SV(string_sv(&r->launcher.items[2]), SV("user@box"));
    kv_free(&remote);
    if (p && p->args.len == 2) CHECK_SV(string_sv(&p->args.items[1]), SV("b c"));
    engine_profiles_free(&profiles);
    // The game review's KataGo: installed, on this computer, with the human SL network and an analysis config.
    {
        String k = path_join(SV(GIFU_TEST_OUTPUT_DIR), SV("test-review-katago"));
        os_remove_tree(string_sv(&k));
        CHECK(os_make_dirs(string_sv(&k)));
        static const char *const FILES[] = { "katago", "leela", "human.bin.gz", "analysis.cfg" };
        for (isize i = 0; i < countof(FILES); ++i) {
            String file = path_join(string_sv(&k), sv(FILES[i]));
            CHECK(os_write_file(string_sv(&file), SV("x")));
            string_free(&file);
        }
        const char *d = string_cstr(&k);
        String all = string_format(
            "leela.kind = gtp\nleela.program = %s/leela\n"                                                                                      // not KataGo
            "far.kind = katago-gtp\nfar.launcher = ssh box\nfar.program = /opt/katago\nfar.analysis_config = /opt/a.cfg\nfar.human_model = %s/human.bin.gz\n"   // on another machine
            "plain.kind = katago-gtp\nplain.program = %s/katago\nplain.analysis_config = %s/analysis.cfg\n"                                      // no human network
            "style.kind = katago-gtp\nstyle.program = %s/katago\nstyle.human_model = %s/human.bin.gz\n"                                          // no analysis config
            "gone.kind = katago-gtp\ngone.program = %s/missing\ngone.analysis_config = %s/analysis.cfg\ngone.human_model = %s/human.bin.gz\n",   // not installed
            d, d, d, d, d, d, d, d, d);
        KvFile none = { 0 }, some = { 0 };
        kv_parse(&none, string_sv(&all));
        engine_profiles_from_kv(&none, &vars, &profiles);
        CHECK(profiles.len == 5 && engine_profiles_find_human_katago(&profiles, NULL) == NULL);
        CHECK(engine_profiles_find_human_katago(&profiles, engine_profiles_find(&profiles, SV("style"))) == NULL);
        String more = string_format("slow.kind = katago-gtp\nslow.device = cpu\nslow.program = %s/katago\nslow.analysis_config = %s/analysis.cfg\nslow.human_model = %s/human.bin.gz\n"
                                    "fast.kind = katago-gtp\nfast.device = gpu\nfast.program = %s/katago\nfast.analysis_config = %s/analysis.cfg\nfast.human_model = %s/human.bin.gz\n",
                                    d, d, d, d, d, d);
        kv_parse(&some, string_sv(&more));
        engine_profiles_from_kv(&some, &vars, &profiles);
        const EngineProfile *slow = engine_profiles_find(&profiles, SV("slow")), *fast = engine_profiles_find(&profiles, SV("fast"));
        CHECK(slow && fast && slow->cpu && !fast->cpu);
        CHECK(engine_profiles_find_human_katago(&profiles, NULL) == fast);                                            // the GPU one first
        CHECK(engine_profiles_find_human_katago(&profiles, engine_profiles_find(&profiles, SV("leela"))) == fast);   // whatever engine is in use
        CHECK(engine_profiles_find_human_katago(&profiles, engine_profiles_find(&profiles, SV("style"))) == fast);
        CHECK(engine_profiles_find_human_katago(&profiles, slow) == slow);                                            // the one in use when it can
        kv_free(&none);
        kv_free(&some);
        string_free(&all);
        string_free(&more);
        string_free(&k);
        engine_profiles_free(&profiles);
    }
    // A model folder: the chosen network (Settings -> KataGo) wins over the newest one.
    String dir = path_join(SV(GIFU_TEST_OUTPUT_DIR), SV("test-models"));
    os_remove_tree(string_sv(&dir));
    CHECK(os_make_dirs(string_sv(&dir)));
    String a = path_join(string_sv(&dir), SV("kata1-b6c96-s1-d1.txt.gz")), b = path_join(string_sv(&dir), SV("kata1-b18c384nbt-s2-d2.bin.gz"));
    CHECK(os_write_file(string_sv(&a), SV("x")) && os_write_file(string_sv(&b), SV("x")));
    KvFile models = { 0 };
    String text = string_format("m.model = " SV_FMT "\n", SV_ARG(string_sv(&dir)));
    kv_parse(&models, string_sv(&text));
    vars.network = SV("kata1-b6c96-s1-d1.txt.gz");
    engine_profiles_from_kv(&models, &vars, &profiles);
    const EngineProfile *m = engine_profiles_find(&profiles, SV("m"));
    CHECK(m && sv_eq(string_sv(&m->model), string_sv(&a)));
    engine_profiles_free(&profiles);
    vars.network = SV("missing.bin.gz");   // gone: falls back to the newest
    engine_profiles_from_kv(&models, &vars, &profiles);
    m = engine_profiles_find(&profiles, SV("m"));
    CHECK(m && sv_ends_with(string_sv(&m->model), SV(".gz")));
    engine_profiles_free(&profiles);
    kv_free(&models);
    os_remove_tree(string_sv(&dir));
    string_free(&text), string_free(&a), string_free(&b), string_free(&dir);
    string_free(&vars.root);
    string_free(&vars.exe_dir);
    kv_free(&user);
    kv_free(&kv);
}

static void test_i18n(void) {
    static const char *const LANGS[] = { "en", "zh_CN", "zh_TW", "ja", "ko" };
    for (int i = 0; i < (int)countof(LANGS); ++i) {
        I18n t = { 0 };
        String rel = string_format("l10n/%s.properties", LANGS[i]);
        String path = asset_path(string_sv(&rel));
        CHECK(i18n_load(&t, string_sv(&path)));
        CHECK(i18n_get(&t, SV("command.file.open"), SV("")).len > 0);
        i18n_free(&t);
        string_free(&path);
        string_free(&rel);
    }
}

// Every field in forms.lisp must bind to a real config key.
static void test_settings_keys(void) {
    String path = asset_path(SV("data/forms.lisp"));
    String text = { 0 };
    CHECK(os_read_file(string_sv(&path), &text));
    Arena arena = { 0 };
    Sexpr *root = NULL;
    SexprError err = { 0 };
    bool ok = sexpr_parse(&arena, string_sv(&text), &root, &err);
    if (!ok) fprintf(stderr, "    forms.lisp:%d:%d: %s\n", err.line, err.column, err.message);
    CHECK(ok);
    int fields = 0, forms = 0;
    for (const Sexpr *form = ok ? root->first : NULL; form; form = form->next) {
        CHECK(sexpr_is_list(form, "form"));
        forms++;
        for (const Sexpr *sec = sexpr_next_child(form, NULL); sec; sec = sexpr_next_child(form, sec)) {
            for (const Sexpr *f = sexpr_next_child(sec, NULL); f; f = sexpr_next_child(sec, f), ++fields) {
                const Sexpr *key = sexpr_next_arg(f, NULL);
                StringView k = key ? key->text : SV("");
                if (sexpr_is_list(f, "command")) {   // a command button: checked against the registry at startup
                    CHECK(sv_find_char(k, '.') > 0);
                    continue;
                }
                if (sexpr_is_list(f, "keymap")) continue;   // the key bindings editor: no settings key
                if (sexpr_is_list(f, "custom_engines")) continue;   // the user's own engines: their own file
                if (!config_field(k)) fprintf(stderr, "    forms.lisp:%d: unknown settings key '%.*s'\n", f->line, SV_ARG(k));
                CHECK(config_field(k) != NULL);
                // The sounds and pictures offered are files of assets/: every option has its own.
                static const struct {
                    const char *key, *first, *second;   // the files of an option VALUE (%.*s)
                    const char *none;                   // the option that names no file
                } FILES[] = {
                    { "sound.set", "sounds/%.*s/stone1.mp3", "sounds/%.*s/capture1.mp3", "none" },
                    { "board.picture", "textures/boards/%.*s.png", NULL, "theme" },
                    { "board.stone_pictures", "textures/stones/%.*s-black.png", "textures/stones/%.*s-white.png", "theme" },
                };
                for (int a = 0; a < (int)countof(FILES); ++a) {
                    if (!sv_eq(k, sv(FILES[a].key))) continue;
                    int options = 0;
                    for (const Sexpr *o = sexpr_next_child(f, NULL); o; o = sexpr_next_child(f, o)) {
                        const Sexpr *value = sexpr_is_list(o, "option") ? sexpr_next_arg(o, NULL) : NULL;
                        if (!value) continue;
                        options++;
                        if (sv_eq(value->text, sv(FILES[a].none))) continue;
                        const char *names[] = { FILES[a].first, FILES[a].second };
                        for (int n = 0; n < 2; ++n) {
                            if (!names[n]) continue;
                            String relative = string_format(names[n], SV_ARG(value->text));
                            String file = asset_path(string_sv(&relative));
                            String bytes = { 0 };
                            bool there = os_read_file(string_sv(&file), &bytes) && bytes.len > 0;
                            if (!there) fprintf(stderr, "    forms.lisp:%d: no file %s\n", o->line, string_cstr(&file));
                            CHECK(there);
                            string_free(&bytes);
                            string_free(&file);
                            string_free(&relative);
                        }
                    }
                    CHECK(options >= 2);
                    const ConfigField *field = config_field(k);   // the default is one of the options' files too
                    CHECK(field && field->default_string);
                }
            }
        }
    }
    CHECK(forms >= 2);
    CHECK(fields >= 15);
    arena_free(&arena);
    string_free(&text);
    string_free(&path);
}

static void test_config_round_trip(void) {
    String dir = path_join(SV(GIFU_TEST_OUTPUT_DIR), SV("test-config"));
    String path = path_join(string_sv(&dir), SV("config.kv"));
    Config a;
    config_init_defaults(&a, string_sv(&path));
    CHECK_SV(string_sv(&a.theme), SV("cream"));
    config_set_string(&a, config_field(SV("theme")), SV("dark"));
    config_set_number(&a, config_field(SV("analysis.interval_cs")), 500);   // clamps to 100
    config_set_bool(&a, config_field(SV("board.show_coordinates")), false);
    CHECK_EQ(a.analysis_interval_cs, 100);
    CHECK(config_save(&a));
    Config b;
    config_init_defaults(&b, string_sv(&path));
    String err = { 0 };
    CHECK(config_load(&b, &err));
    CHECK_SV(string_sv(&b.theme), SV("dark"));
    CHECK_EQ(b.analysis_interval_cs, 100);
    CHECK(!b.show_coordinates);
    String text = { 0 };
    CHECK(os_read_file(string_sv(&path), &text));
    CHECK(sv_find(string_sv(&text), SV("analysis.interval_cs = 100")) >= 0);
    string_free(&text);
    config_free(&a);
    config_free(&b);
    string_free(&err);
    string_free(&path);
    string_free(&dir);
}

static void check_layout_node(const Sexpr *node, int *bad) {
    static const char *const KNOWN[] = { "app", "row", "column", "menubar", "menu", "toolbar", "navbar", "button", "separator",
                                         "spacer", "engine-status", "theme-picker", "move-counter", "status", "board", "panel", "tabs",
                                         "modes", "mode", "mode-switch", "markup-colors", "markup-counts", "board-menu" };
    bool ok = false;
    for (int i = 0; i < (int)countof(KNOWN); ++i) ok |= sv_eq(sexpr_head(node), sv(KNOWN[i]));
    if (!ok) fprintf(stderr, "    layout.lisp:%d: unknown component '%.*s'\n", node->line, SV_ARG(sexpr_head(node)));
    *bad += !ok;
    for (const Sexpr *c = sexpr_next_child(node, NULL); c; c = sexpr_next_child(node, c)) check_layout_node(c, bad);
}

static void test_layout_lisp(void) {
    String path = asset_path(SV("data/layout.lisp"));
    String text = { 0 };
    CHECK(os_read_file(string_sv(&path), &text));
    Arena arena = { 0 };
    Sexpr *root = NULL;
    SexprError err = { 0 };
    bool ok = sexpr_parse(&arena, string_sv(&text), &root, &err);
    if (!ok) fprintf(stderr, "    layout.lisp:%d:%d: %s\n", err.line, err.column, err.message);
    CHECK(ok);
    if (ok) {
        CHECK(sexpr_is_list(root->first, "app"));
        CHECK(root->first->next == NULL);
        int bad = 0;
        check_layout_node(root->first, &bad);
        CHECK_EQ(bad, 0);
        // The board's right-click menus.
        int board_menus = 0;
        for (const Sexpr *c = sexpr_next_child(root->first, NULL); c; c = sexpr_next_child(root->first, c)) board_menus += sexpr_is_list(c, "board-menu");
        CHECK_EQ(board_menus, 2);
    }
    arena_free(&arena);
    string_free(&text);
    string_free(&path);
}

void register_data_tests(void) {
    test_register("data/kv", test_kv);
    test_register("data/layout_lisp", test_layout_lisp);
    test_register("data/settings_keys", test_settings_keys);
    test_register("data/config_round_trip", test_config_round_trip);
    test_register("data/themes_parse", test_themes_parse);
    test_register("data/keymap", test_keymap);
    test_register("data/icons", test_icons);
    test_register("data/engine_profiles", test_engine_profiles);
    test_register("data/i18n", test_i18n);
}
