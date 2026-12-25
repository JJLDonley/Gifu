// A window of the app in a process of its own (app/window_link.h): the lines the two send each other,
// and what a view-only process cannot do.
#include "test.h"

#include "app/window_link.h"
#include "platform/platform.h"

#include <string.h>

// A move is named by the child numbers from the root, so the two copies of a game agree on it.
static void test_paths(void) {
    GameTree *t = game_tree_new(19, 19, 7.5);
    Point a = { 3, 3 }, b = { 15, 15 }, c = { 3, 15 }, d = { 15, 3 };
    game_tree_play(t, (Move){ STONE_BLACK, a });
    game_tree_play(t, (Move){ STONE_WHITE, b });
    GameNode *main_end = t->current;
    game_tree_goto(t, t->root->first_child);
    game_tree_play(t, (Move){ STONE_WHITE, c });   // a variation: the second child of move 1
    game_tree_play(t, (Move){ STONE_BLACK, d });
    GameNode *variation_end = t->current;

    String path = { 0 };
    window_path_write(t->root, &path);
    CHECK_SV(string_sv(&path), SV("-"));
    CHECK(window_path_find(t, string_sv(&path)) == t->root);
    string_clear(&path);
    window_path_write(main_end, &path);
    CHECK_SV(string_sv(&path), SV("0.0"));
    CHECK(window_path_find(t, string_sv(&path)) == main_end);
    string_clear(&path);
    window_path_write(variation_end, &path);
    CHECK_SV(string_sv(&path), SV("0.1.0"));
    CHECK(window_path_find(t, string_sv(&path)) == variation_end);
    // A path of another game: no node, not a wrong one.
    CHECK(window_path_find(t, SV("0.2")) == NULL);
    CHECK(window_path_find(t, SV("0.0.0.0")) == NULL);
    CHECK(window_path_find(t, SV("")) == NULL);
    CHECK(window_path_find(t, SV("x")) == NULL);
    CHECK(window_path_find(t, SV("-1")) == NULL);
    string_free(&path);
    game_tree_free(t);
}

static void test_state(void) {
    WindowState s = { .analysing = true, .done = 120, .total = 211, .reviewing = true, .review_stage = 1, .review_seconds = 42.5, .review_profiling = true,
                      .ranking = false, .rank_done = 3, .rank_total = 9, .can_analyze = true, .engine_pending = true }, back = { 0 };
    String text = { 0 };
    window_state_write(&s, &text);
    CHECK(window_state_parse(string_sv(&text), &back));
    CHECK(back.analysing && back.done == 120 && back.total == 211 && back.reviewing && back.review_stage == 1);
    CHECK_NEAR(back.review_seconds, 42.5, 1e-9);
    CHECK(back.review_profiling && !back.ranking && back.rank_done == 3 && back.rank_total == 9 && back.can_analyze && back.engine_pending);
    CHECK(!window_state_parse(SV("1 2 3"), &back));
    CHECK(!window_state_parse(SV(""), &back));
    string_free(&text);
}

// A window asks the app for what its pop-up's buttons and the arrow keys do; a key pressed in it runs nothing else.
static void test_allowed(void) {
    CHECK(window_command_allowed(SV("nav.forward")) && window_command_allowed(SV("nav.first")) && window_command_allowed(SV("analysis.game")));
    CHECK(window_command_allowed(SV("game.new")) && window_command_allowed(SV("keymap.reset")) && window_command_allowed(SV("engine.setup")));
    CHECK(!window_command_allowed(SV("file.save")) && !window_command_allowed(SV("file.open")) && !window_command_allowed(SV("file.quit")));
    CHECK(!window_command_allowed(SV("analysis.toggle")) && !window_command_allowed(SV("edit.undo")) && !window_command_allowed(SV("")));
}

// The pop-ups that can be windows, by name.
static void test_kinds(void) {
    const WindowKind *report = window_kind_find(SV("report")), *settings = window_kind_find(SV("settings"));
    CHECK(report && report->game && report->width > 0 && report->height > 0);
    CHECK(settings && !settings->game);
    CHECK(window_kind_find(SV("new_game")) && window_kind_find(SV("game_info")) && window_kind_find(SV("komi")));
    CHECK(!window_kind_find(SV("")) && !window_kind_find(SV("Report")) && !window_kind_find(SV("../report")));
    const WindowKind *update = window_kind_find(SV("update")), *setup = window_kind_find(SV("setup"));
    CHECK(update && update->updates && !update->ui && !update->game);
    CHECK(setup && setup->ui && !setup->updates);
    CHECK(settings->ui && !settings->updates);            // (its Custom engines tab)
    CHECK(!window_kind_find(SV("custom")));               // no pop-up of its own: a tab of Settings
    CHECK(window_kind_find(SV("console"))->console);
    const WindowKind *theme = window_kind_find(SV("theme_editor"));
    CHECK(theme && !theme->game && !theme->ui && !theme->updates && !theme->profile);
    CHECK(window_kind_find(SV("layout_editor")) && !window_kind_find(SV("layout")));
}

// Any text as one word of a line: spaces, line ends, other alphabets, nothing at all.
static void test_fields(void) {
    String line = { 0 }, value = { 0 };
    string_push(&line, SV("3 1"));
    window_field_write(&line, SV("C:\\Program Files\\KataGo\\katago.exe gtp -model \"a b.bin.gz\""));
    window_field_write(&line, SV(""));
    window_field_write(&line, SV("two\nlines 囲碁"));
    CHECK(sv_find_char(string_sv(&line), '\n') < 0);
    StringView rest = string_sv(&line);
    CHECK_SV(sv_chop_token(&rest), SV("3"));
    CHECK_SV(sv_chop_token(&rest), SV("1"));
    CHECK(window_field_read(&rest, &value));
    CHECK_SV(string_sv(&value), SV("C:\\Program Files\\KataGo\\katago.exe gtp -model \"a b.bin.gz\""));
    CHECK(window_field_read(&rest, &value) && value.len == 0);
    CHECK(window_field_read(&rest, &value));
    CHECK_SV(string_sv(&value), SV("two\nlines 囲碁"));
    CHECK(!window_field_read(&rest, &value));   // no word left
    rest = SV("not*base64");
    CHECK(!window_field_read(&rest, &value));
    string_free(&line);
    string_free(&value);
}

// The settings changed in a window go back to the app: the changed ones, each as its line.
static void test_settings_changed(void) {
    StringView before = SV("# Gifu settings\n\ntheme = cream\nui.scale = 1\n\nreport.compare_with_rank = 16\nreport.match_percent = 20\n");
    StringView now = SV("# Gifu settings\n\ntheme = dark\nui.scale = 1\n\nreport.compare_with_rank = 9\nreport.match_percent = 20\n");
    String out = { 0 };
    window_settings_changed(before, now, &out);
    CHECK_SV(string_sv(&out), SV("theme = dark\nreport.compare_with_rank = 9\n"));
    string_clear(&out);
    window_settings_changed(before, before, &out);
    CHECK(out.len == 0);
    string_free(&out);
}

// The user's profile goes to its window as a line: the totals, and each game with any text in its names.
static void test_profile(void) {
    ProfileData a = { 0 }, b = { 0 };
    a.skipped = 3;
    a.totals.games[STONE_BLACK] = 2, a.totals.wins[STONE_BLACK] = 1, a.totals.losses[STONE_WHITE] = 4;
    a.totals.report.player[STONE_BLACK].moves = 120, a.totals.report.player[STONE_BLACK].accuracy = 61.5f;
    a.totals.report.player[STONE_WHITE].worst[0] = (GameNode *)&a, a.totals.report.player[STONE_WHITE].worst_count = 1;   // (never sent on)
    ProfileGame g1 = { string_from(SV("C:\\Go games\\2026 12 01 vs 柯潔.sgf")), string_from(SV("2026-12-01")), string_from(SV("柯潔 9p")), STONE_WHITE,
                       PROFILE_RESULT_LOSS, 58.25f, 97 };
    ProfileGame g2 = { string_from(SV("/home/me/games/a b.sgf")), { 0 }, string_from(SV("someone")), STONE_BLACK, PROFILE_RESULT_WIN, 71.0f, 110 };
    vec_push(&a.games, g1);
    vec_push(&a.games, g2);
    String line = { 0 };
    window_profile_write(&a, &line);
    CHECK(sv_find_char(string_sv(&line), '\n') < 0);
    CHECK(window_profile_parse(string_sv(&line), &b));
    CHECK(b.skipped == 3 && b.games.len == 2);
    CHECK(b.totals.games[STONE_BLACK] == 2 && b.totals.wins[STONE_BLACK] == 1 && b.totals.losses[STONE_WHITE] == 4);
    CHECK(b.totals.report.player[STONE_BLACK].moves == 120 && b.totals.report.player[STONE_BLACK].accuracy == 61.5f);
    CHECK(b.totals.report.player[STONE_WHITE].worst[0] == NULL && b.totals.report.player[STONE_WHITE].worst_count == 0);
    if (b.games.len == 2) {
        CHECK_SV(string_sv(&b.games.items[0].path), string_sv(&g1.path));
        CHECK_SV(string_sv(&b.games.items[0].opponent), SV("柯潔 9p"));
        CHECK(b.games.items[0].color == STONE_WHITE && b.games.items[0].result == PROFILE_RESULT_LOSS && b.games.items[0].moves == 97);
        CHECK(b.games.items[0].accuracy > 58.24f && b.games.items[0].accuracy < 58.26f);
        CHECK(b.games.items[1].date.len == 0 && b.games.items[1].color == STONE_BLACK);
    }
    profile_data_free(&b);
    // A line cut short, and totals of another size (another version's window): not read.
    CHECK(!window_profile_parse(sv_take(string_sv(&line), line.len - 12), &b));
    String other = string_from(SV("8 0 0 AAAAAAAAAAA="));
    CHECK(!window_profile_parse(string_sv(&other), &b));
    string_free(&other);
    string_free(&line);
    profile_data_free(&a);
}

void register_window_link_tests(void) {
    test_register("window_link/profile", test_profile);
    test_register("window_link/settings_changed", test_settings_changed);
    test_register("window_link/paths", test_paths);
    test_register("window_link/state", test_state);
    test_register("window_link/allowed", test_allowed);
    test_register("window_link/kinds", test_kinds);
    test_register("window_link/fields", test_fields);
}
