// window_lines.c - the lines a window of the app and the app send each other (window_link.h): the parts
// that need neither the app nor a window, so the tests reach them.
#include "app/window_link.h"

#include "base/codec.h"

#include <stdlib.h>
#include <string.h>

// ---- The lines (pure) ---------------------------------------------------------------------------------

void window_settings_changed(StringView before, StringView now, String *out) {
    while (now.len) {
        StringView line = sv_chop_line(&now), old = sv_chop_line(&before);   // the same settings in the same order
        if (sv_eq(line, old)) continue;
        if (!line.len || line.data[0] == '#') continue;
        string_push(out, line);
        string_push_char(out, '\n');
    }
}

void window_field_write(String *out, StringView value) {
    string_push_char(out, ' ');
    if (value.len) base64_encode(value, out);
    else string_push_char(out, '-');
}

bool window_field_read(StringView *line, String *value) {
    StringView word = sv_chop_token(line);
    string_clear(value);
    if (!word.len) return false;
    if (sv_eq(word, SV("-"))) return true;
    return base64_decode(word, value);
}

// SIZE SKIPPED COUNT, the totals (their bytes), then each game: its file, date and opponent, and COLOUR
// RESULT ACCURACY MOVES. SIZE is the totals' size: a window of another version does not read them.
void window_profile_write(const ProfileData *profile, String *out) {
    string_pushf(out, "%d %d %td ", (i32)sizeof(ProfileTotals), profile->skipped, profile->games.len);
    base64_encode((StringView){ (const char *)&profile->totals, (isize)sizeof(ProfileTotals) }, out);
    vec_foreach(ProfileGame, g, &profile->games) {
        window_field_write(out, string_sv(&g->path));
        window_field_write(out, string_sv(&g->date));
        window_field_write(out, string_sv(&g->opponent));
        string_pushf(out, " %d %d %.4f %d", (i32)g->color, (i32)g->result, (f64)g->accuracy, g->moves);
    }
}

bool window_profile_parse(StringView text, ProfileData *out) {
    *out = (ProfileData){ 0 };
    i64 size = 0, skipped = 0, count = 0;
    String totals = { 0 };
    bool ok = sv_parse_i64(sv_chop_token(&text), &size) && sv_parse_i64(sv_chop_token(&text), &skipped) && sv_parse_i64(sv_chop_token(&text), &count) &&
              size == (i64)sizeof(ProfileTotals) && count >= 0 && count < 1000000 && base64_decode(sv_chop_token(&text), &totals) &&
              totals.len == (isize)sizeof(ProfileTotals);
    if (ok) {
        memcpy(&out->totals, totals.data, sizeof(ProfileTotals));
        for (i32 s = 0; s < 3; ++s) {   // (a profile keeps no moves; and no address crosses processes)
            PlayerReport *p = &out->totals.report.player[s];
            memset(p->worst, 0, sizeof(p->worst));
            memset(p->worst_points, 0, sizeof(p->worst_points));
            p->worst_count = p->worst_points_count = 0;
        }
        out->skipped = (i32)skipped;
    }
    string_free(&totals);
    for (i64 i = 0; ok && i < count; ++i) {
        ProfileGame g = { 0 };
        i64 color = 0, result = 0, moves = 0;
        f64 accuracy = 0.0;
        ok = window_field_read(&text, &g.path) && window_field_read(&text, &g.date) && window_field_read(&text, &g.opponent) &&
             sv_parse_i64(sv_chop_token(&text), &color) && sv_parse_i64(sv_chop_token(&text), &result) && sv_parse_f64(sv_chop_token(&text), &accuracy) &&
             sv_parse_i64(sv_chop_token(&text), &moves) && (color == STONE_BLACK || color == STONE_WHITE) && result >= PROFILE_RESULT_UNKNOWN &&
             result <= PROFILE_RESULT_LOSS;
        g.color = (Stone)color, g.result = (ProfileResult)result, g.accuracy = (f32)accuracy, g.moves = (i32)moves;
        vec_push(&out->games, g);
    }
    if (!ok) profile_data_free(out);
    return ok;
}

void window_path_write(const GameNode *node, String *out) {
    i32 depth = 0;
    for (const GameNode *n = node; n && n->parent; n = n->parent) ++depth;
    if (depth == 0) {
        string_push_char(out, '-');
        return;
    }
    i32 *index = malloc(sizeof(i32) * (usize)depth);
    if (!index) abort();
    i32 i = depth;
    for (const GameNode *n = node; n->parent; n = n->parent) index[--i] = game_node_sibling_index(n);
    for (i = 0; i < depth; ++i) string_pushf(out, i ? ".%d" : "%d", index[i]);
    free(index);
}

GameNode *window_path_find(const GameTree *tree, StringView path) {
    path = sv_trim(path);
    GameNode *node = tree->root;
    if (sv_eq(path, SV("-"))) return node;
    if (!path.len) return NULL;
    while (path.len) {
        i64 index = 0;
        if (!sv_parse_i64(sv_chop_char(&path, '.'), &index) || index < 0) return NULL;
        GameNode *child = node->first_child;
        for (i64 k = 0; child && k < index; ++k) child = child->next_sibling;
        if (!child) return NULL;
        node = child;
    }
    return node;
}

void window_state_write(const WindowState *s, String *out) {
    string_pushf(out, "%d %lld %lld %d %d %.1f %d %d %d %d %d %d", s->analysing, (long long)s->done, (long long)s->total, s->reviewing, s->review_stage,
                 s->review_seconds, s->review_profiling, s->ranking, s->rank_done, s->rank_total, s->can_analyze, s->engine_pending);
}

bool window_state_parse(StringView text, WindowState *out) {
    f64 v[12];
    for (i32 i = 0; i < (i32)countof(v); ++i) {
        if (!sv_parse_f64(sv_chop_token(&text), &v[i])) return false;
    }
    *out = (WindowState){ .analysing = v[0] != 0, .done = (i64)v[1], .total = (i64)v[2], .reviewing = v[3] != 0, .review_stage = (i32)v[4],
                          .review_seconds = v[5], .review_profiling = v[6] != 0, .ranking = v[7] != 0, .rank_done = (i32)v[8],
                          .rank_total = (i32)v[9], .can_analyze = v[10] != 0, .engine_pending = v[11] != 0 };
    return true;
}

// What the pop-ups' own buttons and the arrow keys do: moving through the game, Analyze game, Start game,
// the keys back to the defaults, and the pop-ups a pop-up opens (the app opens them). A key pressed in a
// window runs nothing else in the app.
bool window_command_allowed(StringView id) {
    static const char *const ALLOWED[] = { "analysis.game", "game.new", "keymap.reset", "view.theme_editor", "view.layout_editor",
                                           "analysis.profile", "help.check_updates", "engine.setup", "engine.custom", "view.settings" };
    if (sv_starts_with(id, SV("nav."))) return true;
    for (isize i = 0; i < countof(ALLOWED); ++i) {
        if (sv_eq(id, sv(ALLOWED[i]))) return true;
    }
    return false;
}

static const WindowKind KINDS[] = {
    { .name = "report", "report.deep_title", "Deep report", 1000, 860, .game = true },
    { .name = "settings", "command.view.settings", "Settings", 640, 780, .ui = true },   // (its Custom engines tab)
    { .name = "new_game", "command.file.new", "New game", 560, 640 },
    { .name = "game_info", "game_info.title", "Game info", 560, 600 },
    { .name = "komi", "komi.title", "Komi", 400, 240 },
    { .name = "console", "console.title", "Console", 1000, 640, .console = true },
    { .name = "update", "update.title", "Updates", 600, 620, .updates = true },
    { .name = "setup", "setup.title", "Engine setup", 640, 780, .ui = true },
    { .name = "profile", "profile.title", "My profile", 980, 820, .profile = true },
    { .name = "theme_editor", "theme_editor.title", "Theme editor", 1120, 780 },
    { .name = "layout_editor", "layout_editor.title", "Customize layout", 1180, 760 },
};

const WindowKind *window_kind_find(StringView name) {
    for (isize i = 0; i < countof(KINDS); ++i) {
        if (sv_eq(name, sv(KINDS[i].name))) return &KINDS[i];
    }
    return NULL;
}
