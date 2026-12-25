#include "core/game_review.h"

#include "base/codec.h"
#include "base/json.h"
#include "platform/os.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- Reading a review -------------------------------------------------------------------------
// The tool's review.json and the review kept in the game file (CGD, CGM, CGA) hold the same fields.

static const char *const PHASE_NAMES[REVIEW_PHASES] = { "overall", "opening", "middle", "end" };
static const char *const AREA_NAMES[REVIEW_AREAS] = { "corner-tl", "corner-tr", "corner-bl", "corner-br", "side-top",
                                                      "side-bottom", "side-left", "side-right", "center" };
static const char *const MEASURE_KEYS[REVIEW_MEASURES] = { "top1", "accuracy", "match_pct", "mean_loss", "critical_top1",
                                                           "difficulty_9d", "hard_positions", "hard_found_pct", "engine_like_pct" };
static const char *const COLOR_KEYS[3] = { "", "B", "W" };

static f64 number_or_nan(JsonValue v) { return json_is_number(v) ? json_number(v, 0) : (f64)NAN; }
static bool flag(JsonValue object, const char *key) { return json_int(json_get(object, key), 0) == 1; }

static ReviewPhase phase_of(StringView name) {
    for (i32 p = 0; p < REVIEW_PHASES; ++p) {
        if (sv_eq(name, sv(PHASE_NAMES[p]))) return (ReviewPhase)p;
    }
    return REVIEW_OVERALL;
}

static ReviewArea area_of(StringView name) {
    for (i32 a = 0; a < REVIEW_AREAS; ++a) {
        if (sv_eq(name, sv(AREA_NAMES[a]))) return (ReviewArea)a;
    }
    return REVIEW_AREA_NONE;
}

static Point point_of(JsonValue v, i32 size) {
    Point p = POINT_PASS;
    StringView text = json_string(v, SV(""));
    if (!text.len || !point_from_gtp(text, size, size, &p)) return POINT_PASS;
    return p;
}

static void read_move(JsonValue m, Stone color, i32 size, ReviewMoveVec *out) {
    JsonValue found = json_get(m, "found");
    ReviewMove mv = {
        .move = (i32)json_int(json_get(m, "move"), 0),
        .color = color,
        .phase = phase_of(json_string(json_get(m, "phase"), SV(""))),
        .played = point_of(json_get(m, "played"), size),
        .best = point_of(json_get(m, "engine_best"), size),
        .engine_rank = json_is_number(json_get(m, "engine_rank")) ? (i32)json_int(json_get(m, "engine_rank"), -1) : -1,
        .loss = number_or_nan(json_get(m, "loss")),
        .wr_loss = NAN,
        .accuracy = number_or_nan(json_get(m, "accuracy")),
        .difficulty = number_or_nan(json_get(m, "p_err_9d")),
        .engine_like = number_or_nan(json_get(m, "p_assisted")),
        .found = json_is_number(found) ? (i8)(json_int(found, 0) == 1) : (i8)-1,
        .counted = flag(m, "counted"),
        .decided = flag(m, "decided"),
        .liked = flag(m, "liked"),
        .area = area_of(json_string(json_get(m, "area"), SV(""))),
        .area_best = area_of(json_string(json_get(m, "area_best"), SV(""))),
        .same_area = flag(m, "same_area"),
        .direction_error = flag(m, "direction_error"),
        .local_error = flag(m, "local_error"),
        .resolved_play = flag(m, "resolved_play"),
        .low_value_area = flag(m, "low_value_area"),
        .forced_faced = flag(m, "forced_faced"),
        .forced_error = flag(m, "forced_error"),
    };
    if (mv.move > 0) vec_push(out, mv);
}

static void read_moves(JsonValue list, Stone color, i32 size, ReviewMoveVec *out) {
    JsonValue m = json_array_first(list);
    for (isize i = 0, n = json_array_len(list); i < n; ++i, m = json_array_next(m)) read_move(m, color, size, out);
}

// Each move's win rate lost, from the evaluations before and after it; then the blunders made again: the same player's
// next move is a blunder too and KataGo's best point is the same point. A run of them is one mistake.
static void mark_repeats(GameReview *r) {
    for (Stone color = STONE_BLACK; color <= STONE_WHITE; ++color) {
        ReviewMove *prev = NULL;
        vec_foreach(ReviewMove, m, &r->moves[color]) {
            i32 t = m->move;
            if (t >= 1 && t < r->turn_count && r->turns[t - 1].has_eval && r->turns[t].has_eval) {
                f64 lost = (f64)r->turns[t - 1].eval.black_winrate - (f64)r->turns[t].eval.black_winrate;
                m->wr_loss = color == STONE_BLACK ? lost : -lost;
            }
            if (prev && prev->move == t - 2 && review_move_blunder(prev) && review_move_blunder(m) && point_eq(prev->best, m->best)) {
                m->repeat_of = prev->repeat_of ? prev->repeat_of : prev->move;
                for (ReviewMove *first = prev; first >= r->moves[color].items; --first) {
                    if (first->move == m->repeat_of) {
                        first->repeat_count++;
                        break;
                    }
                }
            }
            prev = m;
        }
    }
}

static void review_alloc(GameReview *r, i32 size, i32 turn_count) {
    r->size = size;
    r->turn_count = turn_count;
    r->turns = calloc((size_t)turn_count, sizeof(ReviewTurn));
    r->own = calloc((size_t)turn_count * (size_t)(size * size), sizeof(i8));
    if (!r->turns || !r->own) abort();
}

// What a review says of the whole game: the grader, the analysis it read, each player's grades, measures and move levels.
static void read_head(JsonValue root, GameReview *r) {
    r->visits = (i32)json_int(json_get(root, "visits"), 0);
    r->grader = string_from(json_string(json_get(root, "grader"), SV("")));
    r->network = string_from(json_string(json_get(root, "network"), SV("")));
    r->komi = string_from(json_string(json_get(root, "komi"), SV("")));
    for (Stone color = STONE_BLACK; color <= STONE_WHITE; ++color) {
        const char *ck = COLOR_KEYS[color];
        JsonValue grades = json_get(json_get(root, "grades"), ck), rows = json_get(json_get(root, "rows"), ck);
        for (i32 p = 0; p < REVIEW_PHASES; ++p) {
            JsonValue g = json_get(grades, PHASE_NAMES[p]);   // [rank, ± or null]
            if (json_is_array(g) && json_is_number(json_array_at(g, 0))) {
                r->grade[color][p] = (ReviewGrade){ true, json_number(json_array_at(g, 0), 0), number_or_nan(json_array_at(g, 1)) };
            }
            JsonValue row = json_get(rows, PHASE_NAMES[p]);
            if (!json_is_object(row)) continue;
            ReviewRow *rr = &r->row[color][p];
            rr->valid = true;
            rr->moves = (i32)json_int(json_get(row, "moves"), 0);
            for (i32 m = 0; m < REVIEW_MEASURES; ++m) rr->value[m] = number_or_nan(json_get(row, MEASURE_KEYS[m]));
        }
        JsonValue levels = json_get(json_get(root, "levels"), ck);
        isize n = json_array_len(levels);
        for (isize i = 0; i < n; ++i) {
            JsonValue pair = json_array_at(levels, i);
            ReviewLevel level = { (i32)json_int(json_array_at(pair, 0), 0), json_number(json_array_at(pair, 1), 0) };
            vec_push(&r->levels[color], level);
        }
        JsonValue highlights = json_get(root, "highlights"), list = json_get(highlights, ck);
        if (json_is_object(highlights)) r->graded_stretches = true;
        n = json_array_len(list);
        for (isize i = 0; i < n; ++i) {   // [from, to, grade]
            JsonValue h = json_array_at(list, i);
            if (!json_is_number(json_array_at(h, 2))) continue;
            ReviewStretch stretch = { (i32)json_int(json_array_at(h, 0), 0), (i32)json_int(json_array_at(h, 1), 0), json_number(json_array_at(h, 2), 0) };
            vec_push(&r->stretches[color], stretch);
        }
    }
}

enum { REVIEW_EVAL_TOP = 32 };   // the candidates the tool keeps of a search, best first

// KataGo's search of a position as the evaluation Gifu keeps on a node.
static NodeEval eval_of(f64 black_winrate, f64 black_lead, i64 visits) {
    return (NodeEval){ .valid = true, .black_winrate = (f32)black_winrate, .black_score = (f32)black_lead, .visits = (i32)visits, .source = EVAL_KATAGO };
}

static void eval_add(NodeEval *e, StringView move, f64 visits, i32 size) {
    Point p;
    if (e->top_count >= NODE_EVAL_TOP || !point_from_gtp(move, size, size, &p)) return;
    e->top_share[e->top_count] = e->visits > 0 ? (f32)visits / (f32)e->visits : 0.0f;
    e->top[e->top_count++] = p;
}

// evals: [[turn, black win rate, black lead, visits, [[move, visits], ...]], ...]
static void read_evals(JsonValue list, GameReview *r) {
    isize n = json_array_len(list);
    for (isize i = 0; i < n; ++i) {
        JsonValue row = json_array_at(list, i);
        i64 turn = json_int(json_array_at(row, 0), -1);
        if (turn < 0 || turn >= r->turn_count) continue;
        NodeEval e = eval_of(json_number(json_array_at(row, 1), 0.5), json_number(json_array_at(row, 2), 0), json_int(json_array_at(row, 3), 0));
        JsonValue top = json_array_at(row, 4);
        isize count = json_array_len(top);
        for (isize k = 0; k < count && e.top_count < NODE_EVAL_TOP; ++k) {
            JsonValue c = json_array_at(top, k);
            eval_add(&e, json_string(json_array_at(c, 0), SV("")), json_number(json_array_at(c, 1), 0), r->size);
        }
        r->turns[turn].has_eval = true;
        r->turns[turn].eval = e;
    }
}

// board.own["<turn>"]: one letter a point, 'a' = -100 ... 'u' = 100 (Black's), row by row from the top.
// board.good["<turn>"]: the good moves, best first, separated by spaces.
static void read_board(JsonValue board, GameReview *r) {
    isize points = (isize)r->size * r->size;
    JsonObjectIter it;
    StringView key;
    JsonValue value;
    json_object_iter_init(json_get(board, "own"), &it);
    while (json_object_iter_next(&it, &key, &value)) {
        i64 turn = 0;
        StringView text = json_string(value, SV(""));
        if (!sv_parse_i64(key, &turn) || turn < 0 || turn >= r->turn_count || text.len < points) continue;
        i8 *own = r->own + turn * points;
        for (isize i = 0; i < points; ++i) own[i] = (i8)CLAMP(((i32)text.data[i] - 'a') * 10 - 100, -100, 100);
        r->turns[turn].has_own = true;
    }
    json_object_iter_init(json_get(board, "good"), &it);
    while (json_object_iter_next(&it, &key, &value)) {
        i64 turn = 0;
        if (!sv_parse_i64(key, &turn) || turn < 0 || turn >= r->turn_count) continue;
        ReviewTurn *t = &r->turns[turn];
        StringView rest = json_string(value, SV(""));
        while (rest.len && t->good_count < REVIEW_GOOD_MAX) {
            StringView word = sv_chop_token(&rest);
            Point p;
            if (word.len && point_from_gtp(word, r->size, r->size, &p) && !point_is_pass(p)) t->good[t->good_count++] = p;
        }
    }
}

bool game_review_parse(StringView json, GameReview *out, String *error) {
    *out = (GameReview){ 0 };
    JsonDoc doc = { 0 };
    if (!json_parse(json, &doc, error)) return false;
    JsonValue root = json_root(&doc), board = json_get(root, "board");
    i64 size = json_int(json_get(board, "size"), 0);
    isize moves = json_array_len(json_get(board, "moves"));
    if (json_int(json_get(root, "version"), 0) != 1 || size < 2 || size > BOARD_MAX_SIZE || moves < 1) {
        if (error) *error = string_from(SV("not a game review (version 1)"));
        json_free(&doc);
        return false;
    }
    GameReview *r = out;
    review_alloc(r, (i32)size, (i32)moves + 1);
    read_head(root, r);
    for (Stone color = STONE_BLACK; color <= STONE_WHITE; ++color) {
        read_moves(json_get(json_get(root, "moves"), COLOR_KEYS[color]), color, r->size, &r->moves[color]);
    }
    read_board(board, r);
    read_evals(json_get(root, "evals"), r);
    mark_repeats(r);
    r->valid = true;
    json_free(&doc);
    return true;
}

void game_review_free(GameReview *r) {
    string_free(&r->grader);
    string_free(&r->network);
    string_free(&r->komi);
    for (Stone color = STONE_BLACK; color <= STONE_WHITE; ++color) {
        vec_free(&r->moves[color]);
        vec_free(&r->levels[color]);
        vec_free(&r->stretches[color]);
    }
    free(r->turns);
    free(r->own);
    *r = (GameReview){ 0 };
}

// ---- The review in the game file --------------------------------------------------------------
// CGV[1]          the root: the version of what follows
// CGD[json]       the root: the review of one line of the game. "key" and "turns" name the line
//                 (game_review_line), then grader, visits, network, komi, grades, rows, levels and highlights as the
//                 tool wrote them, and "analysis": what the analysis of every position shares (size, root,
//                 setup, profiles, visits)
// CGM[json]       a move: its review numbers, as the tool wrote them
// CGA[..][..][..] a position: KataGo's search of it, the human SL network's answers and the extra
//                 candidates (the tool's analysis record: engine, human, candidates), each
//                 base64(gzip(JSON)); empty = none

enum { ANALYSIS_PARTS = 3 };
static const char *const ANALYSIS_PART[ANALYSIS_PARTS] = { "engine", "human", "candidates" };

static void pack(StringView json, String *out) {
    String gz = { 0 };
    gzip_compress(json, &gz);
    base64_encode(string_sv(&gz), out);
    string_free(&gz);
}

static bool unpack(StringView packed, String *out) {
    String gz = { 0 };
    bool ok = packed.len > 0 && base64_decode(packed, &gz) && gzip_decompress(string_sv(&gz), out);
    string_free(&gz);
    return ok;
}

static GameNode *node_after(GameNode *node) {   // every node of a tree, parents first
    if (node->first_child) return node->first_child;
    while (node && !node->next_sibling) node = node->parent;
    return node ? node->next_sibling : NULL;
}

void game_review_clear(GameTree *tree) {
    static const char *const PROPS[] = { REVIEW_PROP_VERSION, REVIEW_PROP_REVIEW, REVIEW_PROP_MOVE, REVIEW_PROP_ANALYSIS };
    for (GameNode *n = tree->root; n; n = node_after(n)) {
        for (isize i = 0; i < countof(PROPS); ++i) {
            if (game_node_find_prop(n, sv(PROPS[i]))) game_node_remove_prop(tree, n, sv(PROPS[i]));
        }
    }
}

static void push_field(String *out, JsonValue object, const char *key, bool *first) {
    JsonValue v = json_get(object, key);
    if (!json_exists(v)) return;
    string_pushf(out, "%s\"%s\":", *first ? "" : ",", key);
    *first = false;
    json_write(v, out);
}

bool game_review_store(GameTree *tree, GameNode *const *turns, isize turn_count, u64 key, StringView review_json, StringView raw_gz,
                       String *error) {
    static const char *const HEAD[] = { "grader", "visits", "network", "komi", "grades", "rows", "levels", "highlights" };
    static const char *const SHARED[] = { "size", "root", "setup", "profiles", "visits" };
    JsonDoc review_doc = { 0 }, record_doc = { 0 };
    String raw = { 0 };
    if (!json_parse(review_json, &review_doc, error)) return false;
    bool ok = false;
    StringView record_text = { 0 };
    if (gzip_decompress(raw_gz, &raw)) {
        StringView rest = string_sv(&raw);
        record_text = sv_chop_line(&rest);   // one game, one line
    }
    if (!record_text.len) {
        if (error) {
            string_clear(error);
            string_push_cstr(error, "the analysis cannot be read");
        }
    } else if (json_parse(record_text, &record_doc, error)) {
        JsonValue review = json_root(&review_doc), record = json_root(&record_doc);
        if (json_int(json_get(review, "version"), 0) != 1 || json_array_len(json_path(review, "board.moves")) != turn_count - 1 ||
            json_array_len(json_get(record, "moves")) != turn_count - 1) {
            if (error) {
                string_clear(error);
                string_push_cstr(error, "the review is of another game");
            }
        } else {
            game_review_clear(tree);
            String text = { 0 };
            string_pushf(&text, "{\"key\":\"%016llx\",\"turns\":%d", (unsigned long long)key, (int)turn_count);
            bool first = false;
            // graded again from the game's own analysis: the network is the one that analysis was made with
            bool own_network = json_string(json_get(record, "network"), SV("")).len > 0;
            for (isize i = 0; i < countof(HEAD); ++i) push_field(&text, own_network && strcmp(HEAD[i], "network") == 0 ? record : review, HEAD[i], &first);
            string_push_cstr(&text, ",\"analysis\":{");
            first = true;
            for (isize i = 0; i < countof(SHARED); ++i) push_field(&text, record, SHARED[i], &first);
            string_push_cstr(&text, "}}");
            game_node_set_prop(tree, turns[0], SV(REVIEW_PROP_VERSION), SV("1"));
            game_node_set_prop(tree, turns[0], SV(REVIEW_PROP_REVIEW), string_sv(&text));
            for (Stone color = STONE_BLACK; color <= STONE_WHITE; ++color) {
                JsonValue list = json_get(json_get(review, "moves"), COLOR_KEYS[color]), m = json_array_first(list);
                for (isize i = 0, n = json_array_len(list); i < n; ++i, m = json_array_next(m)) {
                    i64 t = json_int(json_get(m, "move"), 0);
                    if (t < 1 || t >= turn_count) continue;
                    string_clear(&text);
                    json_write(m, &text);
                    game_node_set_prop(tree, turns[t], SV(REVIEW_PROP_MOVE), string_sv(&text));
                }
            }
            for (isize t = 0; t < turn_count; ++t) {
                char name[24];
                snprintf(name, sizeof(name), "%d", (int)t);
                String part[ANALYSIS_PARTS] = { 0 };
                i32 last = -1;
                for (i32 p = 0; p < ANALYSIS_PARTS; ++p) {
                    JsonValue v = json_get(json_get(record, ANALYSIS_PART[p]), name);
                    if (!json_exists(v)) continue;
                    string_clear(&text);
                    json_write(v, &text);
                    pack(string_sv(&text), &part[p]);
                    last = p;
                }
                for (i32 p = 0; p <= last; ++p) {
                    if (p == 0) game_node_set_prop(tree, turns[t], SV(REVIEW_PROP_ANALYSIS), string_sv(&part[p]));
                    else game_node_add_prop_value(tree, turns[t], SV(REVIEW_PROP_ANALYSIS), string_sv(&part[p]));
                }
                for (i32 p = 0; p < ANALYSIS_PARTS; ++p) string_free(&part[p]);
            }
            string_free(&text);
            ok = true;
        }
    }
    string_free(&raw);
    json_free(&review_doc);
    json_free(&record_doc);
    return ok;
}

// The root's CGD when it is the review of this line; `doc` is then the caller's to free.
static bool stored_review(GameNode *const *turns, isize turn_count, u64 key, JsonDoc *doc, String *error) {
    *doc = (JsonDoc){ 0 };
    StringView text = game_node_prop(turns[0], SV(REVIEW_PROP_REVIEW));
    if (!text.len || !sv_eq(sv_trim(game_node_prop(turns[0], SV(REVIEW_PROP_VERSION))), SV("1"))) return false;
    if (!json_parse(text, doc, error)) return false;
    char hex[24];
    snprintf(hex, sizeof(hex), "%016llx", (unsigned long long)key);
    JsonValue root = json_root(doc);
    i64 size = json_int(json_path(root, "analysis.size"), 0);
    if (sv_eq(json_string(json_get(root, "key"), SV("")), sv(hex)) && json_int(json_get(root, "turns"), 0) == turn_count && size >= 2 &&
        size <= BOARD_MAX_SIZE) {
        return true;
    }
    json_free(doc);   // the review of another line (the game went on, or another variation is shown)
    *doc = (JsonDoc){ 0 };
    return false;
}

// One position's part of the review, from KataGo's search of it: ownership, the good moves and the evaluation,
// by the tool's own rules (viewer_export's board, game_review's evals).
static void read_position(JsonValue e, GameReview *r, isize turn) {
    isize points = (isize)r->size * r->size;
    ReviewTurn *t = &r->turns[turn];
    JsonValue own = json_get(e, "ownership"), root = json_get(e, "root"), moves = json_get(e, "moves");
    if (json_array_len(own) >= points) {
        i8 *to = r->own + turn * points;
        JsonValue v = json_array_first(own);
        for (isize i = 0; i < points; ++i, v = json_array_next(v)) {
            f64 step = rint((json_number(v, 0) + 100) / 10);   // 21 steps of 10, halves to even
            to[i] = (i8)(CLAMP((i32)step, 0, 20) * 10 - 100);
        }
        t->has_own = true;
    }
    isize count = json_array_len(moves), searched = 0;
    if (count < 1) count = 0;
    JsonValue *by_order = calloc((size_t)count + 1, sizeof(JsonValue)), *cands = calloc((size_t)count + 1, sizeof(JsonValue));
    if (!by_order || !cands) abort();
    JsonValue m = json_array_first(moves);
    for (isize i = 0; i < count; ++i, m = json_array_next(m)) {
        i64 order = json_int(json_get(m, "order"), -1);
        if (order >= 0 && order < count && !json_exists(by_order[order])) by_order[order] = m;
        if (json_number(json_get(m, "visits"), 0) == 0) continue;
        isize at = searched++;   // the searched candidates, best first
        for (; at > 0 && json_number(json_get(cands[at - 1], "order"), 0) > json_number(json_get(m, "order"), 0); --at) cands[at] = cands[at - 1];
        cands[at] = m;
    }
    // good: not the best one, with at least 20 % of the best move's visits (the moves that count for Match %)
    f64 floor_visits = searched ? json_number(json_get(cands[0], "visits"), 0) * 20.0 / 100.0 : 0;
    for (isize c = 1; c < searched && t->good_count < REVIEW_GOOD_MAX; ++c) {
        Point p;
        if (json_number(json_get(cands[c], "visits"), 0) < floor_visits) continue;
        StringView word = json_string(json_get(cands[c], "move"), SV(""));
        if (word.len && point_from_gtp(word, r->size, r->size, &p) && !point_is_pass(p)) t->good[t->good_count++] = p;
    }
    if (json_exists(root)) {
        NodeEval ev = eval_of(json_number(json_get(root, "winrate"), 0), json_number(json_get(root, "scoreLead"), 0),
                              (i64)json_number(json_get(root, "visits"), 0));
        i32 kept = 0;
        for (isize order = 0; order < count && kept < REVIEW_EVAL_TOP && ev.top_count < NODE_EVAL_TOP; ++order) {
            if (!json_exists(by_order[order])) continue;
            kept++;
            eval_add(&ev, json_string(json_get(by_order[order], "move"), SV("")), (f64)(i64)json_number(json_get(by_order[order], "visits"), 0),
                     r->size);
        }
        t->has_eval = true;
        t->eval = ev;
    }
    free(by_order);
    free(cands);
}

bool game_review_read(GameNode *const *turns, isize turn_count, u64 key, GameReview *out, String *error) {
    *out = (GameReview){ 0 };
    JsonDoc doc = { 0 };
    if (!stored_review(turns, turn_count, key, &doc, error)) return false;
    JsonValue root = json_root(&doc);
    GameReview *r = out;
    review_alloc(r, (i32)json_int(json_path(root, "analysis.size"), 0), (i32)turn_count);
    read_head(root, r);
    String json = { 0 };
    for (isize t = 0; t < turn_count; ++t) {
        const GameNode *node = turns[t];
        StringView move = t > 0 && node->has_move ? game_node_prop(node, SV(REVIEW_PROP_MOVE)) : SV("");
        JsonDoc part = { 0 };
        if (move.len && json_parse(move, &part, NULL)) {
            JsonValue m = json_root(&part);
            // the move's own number is in it: numbers copied to another move by an edit are not this move's
            if (json_int(json_get(m, "move"), 0) == t) read_move(m, node->move.color, r->size, &r->moves[node->move.color]);
            json_free(&part);
        }
        string_clear(&json);
        if (unpack(game_node_prop(node, SV(REVIEW_PROP_ANALYSIS)), &json) && json_parse(string_sv(&json), &part, NULL)) {
            read_position(json_root(&part), r, t);
            json_free(&part);
        }
    }
    string_free(&json);
    json_free(&doc);
    mark_repeats(r);
    r->valid = true;
    return true;
}

// The moves the tool reads (move i is turns[i + 1]): not a pass, and played by the player whose turn it is. The tool
// searches the position before each of them and the one after; a game that ends in passes has nothing for the rest.
static bool move_read(GameNode *const *turns, isize i) {
    Stone expect = i == 0 ? STONE_BLACK : (turns[i]->move.color == STONE_BLACK ? STONE_WHITE : STONE_BLACK);
    return !point_is_pass(turns[i + 1]->move.point) && turns[i + 1]->move.color == expect;
}

bool game_review_raw(GameNode *const *turns, isize turn_count, u64 key, String *raw_gz, i32 *visits) {
    JsonDoc doc = { 0 };
    if (!stored_review(turns, turn_count, key, &doc, NULL)) return false;
    JsonValue analysis = json_get(json_root(&doc), "analysis");
    String record = string_from(SV("{\"file\":\"game.sgf\",\"path\":\"game.sgf\"")), answered = { 0 }, part[ANALYSIS_PARTS] = { 0 }, json = { 0 };
    bool first = false, ok = true;
    push_field(&record, analysis, "size", &first);
    push_field(&record, analysis, "root", &first);
    string_push_cstr(&record, ",\"moves\":[");
    for (isize t = 1; t < turn_count; ++t) {
        char point[8];
        point_to_gtp(turns[t]->move.point, 19, 19, point);
        string_pushf(&record, "%s[\"%c\",\"%s\"]", t > 1 ? "," : "", turns[t]->move.color == STONE_BLACK ? 'B' : 'W', point);
    }
    string_push_cstr(&record, "]");
    push_field(&record, analysis, "setup", &first);
    push_field(&record, analysis, "profiles", &first);
    push_field(&record, analysis, "visits", &first);
    push_field(&record, json_root(&doc), "network", &first);   // the tool does not read it: game_review_store does
    for (isize t = 0; t < turn_count && ok; ++t) {
        const SgfProperty *a = game_node_find_prop(turns[t], SV(REVIEW_PROP_ANALYSIS));
        for (i32 p = 0; p < ANALYSIS_PARTS && ok; ++p) {
            StringView packed = a && p < a->value_count ? a->values[p] : SV("");
            bool before = t < turn_count - 1 && move_read(turns, t), after = t > 0 && move_read(turns, t - 1);
            bool needed = p == 0 ? before || after : p == 1 && before;   // searched around every move read, answered before it
            string_clear(&json);
            if (!packed.len || !unpack(packed, &json)) {
                ok = !needed && !packed.len;
                continue;
            }
            string_pushf(&part[p], "%s\"%d\":", part[p].len ? "," : "", (int)t);
            string_push(&part[p], string_sv(&json));
            if (p == 1) string_pushf(&answered, "%s%d", answered.len ? "," : "", (int)t);
        }
    }
    if (ok) {
        const char *const lead[4] = { ",\"turns\":[", "],\"human\":{", "},\"engine\":{", "},\"candidates\":{" };
        const String *const body[4] = { &answered, &part[1], &part[0], &part[2] };
        for (i32 i = 0; i < 4; ++i) {
            string_push_cstr(&record, lead[i]);
            string_push(&record, string_sv(body[i]));
        }
        string_push_cstr(&record, "}}\n");
        gzip_compress(string_sv(&record), raw_gz);
        *visits = (i32)json_int(json_get(analysis, "visits"), 0);
    }
    string_free(&record);
    string_free(&answered);
    string_free(&json);
    for (i32 p = 0; p < ANALYSIS_PARTS; ++p) string_free(&part[p]);
    json_free(&doc);
    return ok;
}

bool game_review_human_played(GameNode *const *turns, isize turn_count, u64 key, const char *const *profiles, i32 count, f32 *p, bool *answered) {
    JsonDoc doc = { 0 };
    if (!stored_review(turns, turn_count, key, &doc, NULL)) return false;
    JsonValue analysis = json_get(json_root(&doc), "analysis"), asked = json_get(analysis, "profiles");
    i64 size = json_int(json_get(analysis, "size"), 0);
    bool same = json_array_len(asked) == count;
    JsonValue name = json_array_first(asked);
    for (i32 k = 0; same && k < count; ++k, name = json_array_next(name)) same = sv_eq(json_string(name, SV("")), sv(profiles[k]));
    json_free(&doc);
    if (!same) return false;
    String json = { 0 };
    for (isize t = 0; t < turn_count; ++t) answered[t] = false;
    for (isize t = 1; t < turn_count; ++t) {
        Point played = turns[t]->move.point;
        const SgfProperty *a = game_node_find_prop(turns[t - 1], SV(REVIEW_PROP_ANALYSIS));   // the position the move was played in
        JsonDoc part = { 0 };
        string_clear(&json);
        if (point_is_pass(played) || !a || a->value_count < 2 || !unpack(a->values[1], &json) || !json_parse(string_sv(&json), &part, NULL)) continue;
        // [profile][entry] = [point (row * size + column, rows from the top), probability]: the most likely moves, then the played one
        i64 point = (i64)played.y * size + played.x;
        JsonValue entries = json_array_first(json_root(&part));
        i32 found = 0;
        for (i32 k = 0; k < count && json_array_len(json_root(&part)) == count; ++k, entries = json_array_next(entries)) {
            isize n = json_array_len(entries);
            JsonValue e = json_array_first(entries);
            for (isize i = 0; i < n; ++i, e = json_array_next(e)) {
                if (json_int(json_array_at(e, 0), -1) != point) continue;
                p[t * count + k] = (f32)CLAMP(json_number(json_array_at(e, 1), 0), 0.0, 1.0);
                found++;
                break;
            }
        }
        answered[t] = found == count;
        json_free(&part);
    }
    string_free(&json);
    return true;
}

const ReviewMove *game_review_move(const GameReview *r, i32 move) {
    for (Stone color = STONE_BLACK; color <= STONE_WHITE; ++color) {
        vec_foreach(ReviewMove, m, &r->moves[color]) {
            if (m->move == move) return m;
        }
    }
    return NULL;
}

const i8 *game_review_own(const GameReview *r, i32 turn) {
    if (turn < 0 || turn >= r->turn_count || !r->turns[turn].has_own) return NULL;
    return r->own + (isize)turn * r->size * r->size;
}

// ---- The pages' rules ------------------------------------------------------------------------

bool review_move_best(const ReviewMove *m) { return m->engine_rank == 0 || (!isnan(m->loss) && m->loss <= 0.1); }
bool review_move_good(const ReviewMove *m) { return !isnan(m->accuracy) && m->accuracy >= 20.0; }
bool review_move_tough(const ReviewMove *m) { return !isnan(m->difficulty) && m->difficulty >= 0.5; }
bool review_move_blunder(const ReviewMove *m) { return !point_eq(m->played, m->best) && (m->loss > 10.0 || m->wr_loss > 0.30); }
bool review_move_found(const ReviewMove *m) { return m->found >= 0 ? m->found == 1 : (!isnan(m->loss) && m->loss < 2.0); }
bool review_move_liked(const ReviewMove *m) { return m->liked || (!isnan(m->accuracy) && m->accuracy >= 10.0); }

enum { HL_MIN = 5, HL_LEVELS = 3 };
static const f64 HL_LOSS = 1.0, HL_SHARE = 0.5, HL_SHOW = 6.5, HL_FLOOR = -14.0, HL_TOP = 12.0;

static bool move_clean(const ReviewMove *m) { return m->engine_rank == 0 || (!isnan(m->loss) && m->loss <= HL_LOSS); }

// The mean level of the moves from..to that have one, and how many they are.
static f64 level_mean(const ReviewLevelVec *levels, i32 from, i32 to, i32 *count) {
    f64 sum = 0;
    *count = 0;
    vec_foreach(ReviewLevel, l, levels) {
        if (l->move < from || l->move > to) continue;
        sum += fmax(HL_FLOOR, l->quality);
        (*count)++;
    }
    return *count ? sum / (f64)*count : (f64)NAN;
}

i32 game_review_highlights(const GameReview *r, Stone color, ReviewHighlight *out, i32 cap) {
    const ReviewGrade *overall = &r->grade[color][REVIEW_OVERALL];
    const ReviewMoveVec *moves = &r->moves[color];
    if (r->graded_stretches) {   // the grader's own stretches and grades
        i32 shown = 0;
        vec_foreach(ReviewStretch, s, &r->stretches[color]) {
            ReviewHighlight h = { .from = s->from, .to = s->to, .level = fmax(HL_FLOOR, fmin(HL_TOP, s->grade)) };
            vec_foreach(ReviewMove, m, moves) {
                if (m->move < s->from || m->move > s->to) continue;
                h.moves++;
                h.good += m->engine_rank == 0;
            }
            bool above = !overall->valid || h.level > overall->rank;   // a highlight is better than the player's game as a whole
            if (h.moves >= HL_MIN && h.level >= HL_SHOW && above && shown < cap) out[shown++] = h;
        }
        return shown;
    }
    i32 game_levels = 0, count = 0;
    f64 game = level_mean(&r->levels[color], 0, INT32_MAX, &game_levels);
    if (!overall->valid || game_levels == 0) return 0;
    isize start = 0;
    for (isize i = 0; i <= moves->len; ++i) {
        bool next_turn = i > 0 && i < moves->len && moves->items[i].move == moves->items[i - 1].move + 2;
        bool clean = i < moves->len && move_clean(&moves->items[i]);
        if (clean && (i == start || next_turn)) continue;
        if (i - start >= HL_MIN) {   // the stretch [start, i)
            ReviewHighlight h = { .from = moves->items[start].move, .to = moves->items[i - 1].move, .moves = (i32)(i - start) };
            for (isize k = start; k < i; ++k) h.good += moves->items[k].engine_rank == 0;
            i32 with_level = 0;
            f64 level = level_mean(&r->levels[color], h.from, h.to, &with_level);
            h.level = fmax(HL_FLOOR, fmin(HL_TOP, overall->rank + HL_SHARE * (level - game)));
            if (with_level >= HL_LEVELS && h.level >= HL_SHOW && count < cap) out[count++] = h;
        }
        start = clean ? i : i + 1;   // a clean move after a gap in the turns starts the next stretch
    }
    return count;
}

i32 game_review_spans(const GameReview *r, Stone color, ReviewSpan *out, i32 cap) {
    i32 count = 0;
    bool open = false;
    ReviewSpan span = { 0 };
    vec_foreach(ReviewMove, m, &r->moves[color]) {
        if (!m->counted) continue;
        if (!isnan(m->engine_like) && m->engine_like > 0.5) {
            if (!open) span.from = m->move;
            span.to = m->move;
            open = true;
        } else if (open) {
            if (count < cap) out[count++] = span;
            open = false;
        }
    }
    if (open && count < cap) out[count++] = span;
    return count;
}

ReviewShares game_review_shares(const GameReview *r, Stone color) {
    ReviewShares s = { 0 };
    vec_foreach(ReviewMove, m, &r->moves[color]) {
        if (!isnan(m->accuracy)) {
            s.scored++;
            s.best += review_move_best(m);
            s.good += review_move_good(m);
        }
        if (review_move_tough(m)) {
            s.tough++;
            s.found += review_move_found(m);
        }
    }
    return s;
}

void game_review_area_stats(const GameReview *r, Stone color, ReviewAreaStats *out) {
    *out = (ReviewAreaStats){ 0 };
    vec_foreach(ReviewMove, m, &r->moves[color]) {
        if (m->area == REVIEW_AREA_NONE) continue;
        out->moves++;
        out->direction_errors += m->direction_error;
        out->local_errors += m->local_error;
        out->resolved_play += m->resolved_play;
        out->low_value_area += m->low_value_area;
        out->forced_faced += m->forced_faced;
        out->forced_errors += m->forced_error;
        out->same_area += m->same_area;
        out->played[m->area]++;
        if (m->area_best != REVIEW_AREA_NONE) {
            out->best[m->area_best]++;
            out->agree[m->area_best] += m->same_area;
        }
    }
}

// Rounds half up, as the pages do.
static f64 round_half_up(f64 v) { return floor(v + 0.5); }

static f64 decimal_scale(i32 decimals) {
    f64 scale = 1.0;
    for (i32 i = 0; i < decimals; ++i) scale *= 10.0;
    return scale;
}

f64 review_round(f64 value, i32 decimals) {
    f64 scale = decimal_scale(decimals);
    return round_half_up(value * scale) / scale;
}

f64 review_fixed(f64 value, i32 decimals) {
    if (isnan(value) || isinf(value)) return value;
    if (value == 0.0) return 0.0;   // a stored -0 prints "0.00" (a small loss under zero keeps its sign: "-0.00")
    f64 scale = decimal_scale(decimals), size = fabs(value), scaled = size * scale;
    // an exact half (0.125 to two places): the product is exact and ends in .5
    if (scaled - floor(scaled) == 0.5 && fma(size, scale, -scaled) == 0.0) return copysign((floor(scaled) + 1.0) / scale, value);
    char text[352];   // the longest f64 with a few decimals
    snprintf(text, sizeof(text), "%.*f", (int)decimals, value);
    return strtod(text, NULL);
}

ReviewRankName review_rank_text(f64 rank, char *out, isize size) {
    f64 v = round_half_up(rank * 10.0) / 10.0;
    if (v >= 10.0) {   // from 9.95: the number alone, not "10.0d"
        snprintf(out, (size_t)size, "%.1f", v);
        return v >= 12.0 ? REVIEW_RANK_AI : REVIEW_RANK_PLAIN;
    }
    if (v >= 1.0) snprintf(out, (size_t)size, "%.1fd", v);
    else if (v <= 0.0) snprintf(out, (size_t)size, "%.1fk", 1.0 - v);
    else snprintf(out, (size_t)size, "%s", v >= 0.5 ? "1d" : "1k");
    return REVIEW_RANK_PLAIN;
}

// ---- The game a review belongs to ----------------------------------------------------------------

static u64 hash_bytes(u64 h, const void *data, isize len) {
    const u8 *p = data;
    for (isize i = 0; i < len; ++i) h = (h ^ p[i]) * 1099511628211ull;   // FNV-1a
    return h;
}

bool game_review_line(const GameTree *tree, GameNode *const *line, isize count, GameNode **turns, isize cap, isize *turn_count, u64 *key) {
    *turn_count = 0;
    *key = 0;
    if (count < 2 || cap < 2 || game_tree_width(tree) != 19 || game_tree_height(tree) != 19) return false;
    const GameNode *root = line[0];
    if (root->has_move) return false;
    for (i32 i = 0; i < root->board.width * root->board.height; ++i) {
        if (root->board.cells[i] != STONE_EMPTY) return false;   // handicap or a set-up position
    }
    i64 handicap = 0;
    if (sv_parse_i64(sv_trim(game_tree_info(tree, SV("HA"))), &handicap) && handicap > 0) return false;
    u64 h = 14695981039346656037ull;
    char komi[32];
    snprintf(komi, sizeof(komi), "%.2f", game_tree_komi(tree));
    h = hash_bytes(h, komi, (isize)strlen(komi));
    StringView rules = sv_trim(game_tree_info(tree, SV("RU")));
    h = hash_bytes(h, rules.data, rules.len);
    isize n = 0;
    turns[n++] = line[0];
    for (isize i = 1; i < count; ++i) {
        GameNode *node = line[i];
        if (!node->has_move) {
            // a node without a move may only carry text: stones set up mid-game are not a game the review reads
            if (game_node_find_prop(node, SV("AB")) || game_node_find_prop(node, SV("AW")) || game_node_find_prop(node, SV("AE"))) return false;
            continue;
        }
        if (n >= cap) return false;
        u8 move[3] = { (u8)node->move.color, (u8)node->move.point.x, (u8)node->move.point.y };
        h = hash_bytes(h, move, 3);
        turns[n++] = node;
    }
    if (n < 2) return false;
    *turn_count = n;
    *key = h;
    return true;
}

// An SGF property value: "]" and "\" escaped.
static void push_value(String *out, const char *ident, StringView value) {
    string_push_cstr(out, ident);
    string_push_char(out, '[');
    for (isize i = 0; i < value.len; ++i) {
        if (value.data[i] == ']' || value.data[i] == '\\') string_push_char(out, '\\');
        string_push_char(out, value.data[i]);
    }
    string_push_char(out, ']');
}

String game_review_sgf(const GameTree *tree, GameNode *const *turns, isize turn_count) {
    static const char *const INFO[] = { "PB", "PW", "BR", "WR", "DT", "RU", "RE", "EV", "RO" };
    String out = string_from(SV("(;GM[1]FF[4]CA[UTF-8]SZ[19]"));
    string_pushf(&out, "KM[%g]", game_tree_komi(tree));
    for (isize i = 0; i < countof(INFO); ++i) {
        StringView value = game_tree_info(tree, sv(INFO[i]));
        if (value.len) push_value(&out, INFO[i], value);
    }
    for (isize t = 1; t < turn_count; ++t) {
        char point[3];
        point_to_sgf(turns[t]->move.point, point);
        string_pushf(&out, "%s;%c[%s]", (t - 1) % 10 == 0 ? "\n" : "", turns[t]->move.color == STONE_BLACK ? 'B' : 'W', point);
    }
    string_push(&out, SV(")\n"));
    return out;
}
