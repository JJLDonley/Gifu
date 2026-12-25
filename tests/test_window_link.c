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

void register_window_link_tests(void) {
    test_register("window_link/settings_changed", test_settings_changed);
    test_register("window_link/paths", test_paths);
    test_register("window_link/state", test_state);
    test_register("window_link/allowed", test_allowed);
    test_register("window_link/kinds", test_kinds);
}
