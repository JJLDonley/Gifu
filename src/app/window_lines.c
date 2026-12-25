// window_lines.c - the lines a window of the app and the app send each other (window_link.h): the parts
// that need neither the app nor a window, so the tests reach them.
#include "app/window_link.h"

#include <stdlib.h>

// ---- The lines (pure) ---------------------------------------------------------------------------------

void window_settings_changed(StringView before, StringView now, String *out) {
    while (now.len) {
        StringView line = sv_chop_line(&now), old = sv_chop_line(&before);   // the same settings in the same order
        if (sv_eq(line, old)) continue;
        StringView rest = line;
        StringView key = sv_trim(sv_chop_char(&rest, '='));
        if (!window_setting_allowed(key)) continue;
        string_push(out, line);
        string_push_char(out, '\n');
    }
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
    string_pushf(out, "%d %lld %lld %d %d %.1f %d %d %d %d %d", s->analysing, (long long)s->done, (long long)s->total, s->reviewing, s->review_stage,
                 s->review_seconds, s->review_profiling, s->ranking, s->rank_done, s->rank_total, s->can_analyze);
}

bool window_state_parse(StringView text, WindowState *out) {
    f64 v[11];
    for (i32 i = 0; i < (i32)countof(v); ++i) {
        if (!sv_parse_f64(sv_chop_token(&text), &v[i])) return false;
    }
    *out = (WindowState){ .analysing = v[0] != 0, .done = (i64)v[1], .total = (i64)v[2], .reviewing = v[3] != 0, .review_stage = (i32)v[4],
                          .review_seconds = v[5], .review_profiling = v[6] != 0, .ranking = v[7] != 0, .rank_done = (i32)v[8],
                          .rank_total = (i32)v[9], .can_analyze = v[10] != 0 };
    return true;
}

// Moving through the game and Analyze game: what the report's own buttons and the arrow keys do.
bool window_command_allowed(StringView id) { return sv_starts_with(id, SV("nav.")) || sv_eq(id, SV("analysis.game")); }

// The report's own settings (its Edit button, the rank compared with).
bool window_setting_allowed(StringView key) { return sv_starts_with(key, SV("report.")); }
