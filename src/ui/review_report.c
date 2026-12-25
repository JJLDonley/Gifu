// The game review's pages of the Deep report (the window and its tabs: deep_report.c). What
// GoRanks' game pages show, drawn with Gifu's themes: two player cards (the grader's rank for
// the game and each phase, the main measures) and one page a kind of data: the timeline (the
// Overview tab), Phases, problem moves (the Mistakes tab), Charts, Area chart, All moves. The
// data is core/game_review.h's; nothing is graded here.
//
// The move under review is the one played from the position on the board: a click on a
// move goes to the position before it, where the board shows KataGo's best move, the
// other good moves and the move played (board_view.c).
#include "ui/report_parts.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { REVIEW_LINE_MAX = 4096, HIGHLIGHT_MAX = 64, SPAN_MAX = 64, PROBLEM_ROWS = 12, CARD_HEIGHT = 116 };

static const f32 PROBLEM_LOSS = 2.0f;   // a problem move lost this many points or more
static const f32 LOSS_CAP = 15.0f;      // the Point loss chart's full height

typedef struct ReviewPage {
    Ui *ui;
    const GameReview *review;
    GameNode **turns;   // turns[t]: the node after t moves on the active line
    isize turn_count;
    f32 page_h;
    i32 total;          // moves in the game
    i32 cursor;         // the move under review: the next one from the current position (0 = none)
    i32 hover;          // the move under the mouse this frame (0 = none)
} ReviewPage;

static StringView tr(Ui *ui, const char *key, const char *fallback) { return app_tr(ui->app, key, fallback); }

static const char *const PHASE_KEYS[REVIEW_PHASES] = { "report.range_all", "report.phase_opening", "report.phase_middle", "report.phase_endgame" };
static const char *const PHASE_FALLBACK[REVIEW_PHASES] = { "Overall", "Opening", "Middle", "Endgame" };

// ---- Text ---------------------------------------------------------------------------------------

static StringView color_name(Ui *ui, Stone color) {
    return color == STONE_BLACK ? tr(ui, "label.black", "Black") : tr(ui, "label.white", "White");
}

// "7.6d", "2.4k", "10.2", "AI".
static StringView rank_text(Ui *ui, f64 rank) {
    char number[16];
    ReviewRankName name = review_rank_text(rank, number, sizeof(number));
    return name == REVIEW_RANK_AI ? tr(ui, "review.rank_ai", "AI") : arena_format(&ui->frame, "%s", number);
}

// A move quality: KataGo's own from 11.95, else a rank.
static StringView level_text(Ui *ui, f64 level) { return rank_text(ui, level); }

static StringView loss_text(Ui *ui, f64 loss) {
    if (isnan(loss)) return SV("–");
    if (loss < 0) return arena_format(&ui->frame, "%.2f (" SV_FMT ")", review_fixed(loss, 2), SV_ARG(tr(ui, "review.gain", "gain")));
    return arena_format(&ui->frame, "%.2f", review_fixed(loss, 2));
}

static StringView win_rate_text(Ui *ui, f64 lost) {   // win rate lost, 0..1, as a percentage; a mistake is its points and its win rate
    return isnan(lost) ? SV("–") : arena_format(&ui->frame, "%.1f%%", review_fixed(lost * 100.0, 1));
}

static StringView share_text(Ui *ui, f64 share) {   // 0..1 as a percentage
    return isnan(share) ? SV("–") : arena_format(&ui->frame, "%.0f%%", review_round(share * 100.0, 0));
}

static StringView ratio_text(Ui *ui, i32 part, i32 whole) {
    return whole > 0 ? arena_format(&ui->frame, "%.0f%%", review_round(100.0 * part / whole, 0)) : SV("–");
}

static StringView point_text(Ui *ui, Point p, i32 size) {
    char text[8];
    point_to_gtp(p, size, size, text);
    return arena_format(&ui->frame, "%s", text);
}

// Everything about one move on a line: "Move 41 (Black, Opening) · Played / Best: E11 / C6 · Point loss: 0.54 · ...".
static StringView move_line(ReviewPage *p, const ReviewMove *m) {
    Ui *ui = p->ui;
    i32 size = p->review->size;
    StringView tough = review_move_tough(m) ? arena_format(&ui->frame, " ● " SV_FMT, SV_ARG(review_move_found(m) ? tr(ui, "review.found", "found")
                                                                                                                  : tr(ui, "review.missed", "missed")))
                                            : SV("");
    return arena_format(&ui->frame, SV_FMT " %d (" SV_FMT ", " SV_FMT ")  ·  " SV_FMT ": " SV_FMT " / " SV_FMT "  ·  " SV_FMT ": " SV_FMT "  ·  " SV_FMT ": " SV_FMT SV_FMT
                                    "  ·  " SV_FMT ": " SV_FMT,
                        SV_ARG(tr(ui, "label.move", "Move")), m->move, SV_ARG(color_name(ui, m->color)), SV_ARG(tr(ui, PHASE_KEYS[m->phase], PHASE_FALLBACK[m->phase])),
                        SV_ARG(tr(ui, "review.played_best", "Played / Best")), SV_ARG(point_text(ui, m->played, size)), SV_ARG(point_text(ui, m->best, size)),
                        SV_ARG(tr(ui, "review.point_loss", "Point loss")), SV_ARG(loss_text(ui, m->loss)),
                        SV_ARG(tr(ui, "review.difficulty", "Difficulty (9d)")), SV_ARG(share_text(ui, m->difficulty)), SV_ARG(tough),
                        SV_ARG(tr(ui, "review.engine_likeness", "Engine likeness")), SV_ARG(share_text(ui, m->engine_like)));
}

// The line under a page: the move under the mouse, else the move under review.
static void info_line(ReviewPage *p, StringView extra) {
    Ui *ui = p->ui;
    const ReviewMove *m = game_review_move(p->review, p->hover ? p->hover : p->cursor);
    StringView text = m ? move_line(p, m) : tr(ui, "review.hint", "Hover a move for its data; click it to see the position before it on the board.");
    if (m && extra.len) text = arena_format(&ui->frame, SV_FMT "  ·  " SV_FMT, SV_ARG(text), SV_ARG(extra));
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_px(ui, 18)) }, .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        ui_label_fit(ui, text, FONT_UI, 12, p->hover ? ui->theme->colors.text : ui->theme->colors.text_muted, false);
    }
}

// The board goes to the position before `move`: the move becomes the one under review.
static void review_goto(ReviewPage *p, i32 move) {
    if (move >= 1 && move < p->turn_count) app_goto(p->ui->app, p->turns[move - 1]);
}

// ---- Shared drawing -----------------------------------------------------------------------------

static Color tough_color(const ThemeColors *c) { return report_mid_loss_color(c); }

static void dashed_vertical(const Ui *ui, f32 x, f32 y0, f32 y1, Color color) {
    for (f32 y = y0; y < y1; y += 6.0f * ui->scale) DrawLineEx((Vector2){ x, y }, (Vector2){ x, fminf(y + 3.0f * ui->scale, y1) }, 1.0f, color);
}

static void text_right(Ui *ui, FontRole role, f32 size, StringView text, f32 right, f32 y, Color color) {
    font_draw(ui->fonts, role, size, text, (Vector2){ right - font_measure(ui->fonts, role, size, text).x, y }, color);
}

// x of a move on a chart whose plot runs from x0 to x1 over moves 1..total.
static f32 move_x(f32 x0, f32 x1, i32 total, f32 move) { return x0 + (x1 - x0) * (move - 1.0f) / (f32)MAX(1, total - 1); }

// The dashed lines after the opening (move 60) and the middle game (move 150).
static void phase_lines(const Ui *ui, f32 x0, f32 x1, i32 total, f32 y0, f32 y1) {
    static const i32 LAST[2] = { 60, 150 };
    for (i32 i = 0; i < 2; ++i) {
        if (LAST[i] < total) dashed_vertical(ui, move_x(x0, x1, total, (f32)LAST[i] + 0.5f), y0, y1, color_with_alpha(ui->theme->colors.text_muted, 0.45f));
    }
}

static void move_ticks(Ui *ui, f32 x0, f32 x1, i32 total, f32 y) {
    f32 size = 11.0f * ui->scale;
    for (i32 t = 20; t <= total; t += 20) {
        char label[12];
        snprintf(label, sizeof(label), "%d", t);
        font_draw_centered(ui->fonts, FONT_MONO, size, sv(label), (Vector2){ move_x(x0, x1, total, (f32)t), y }, color_with_alpha(ui->theme->colors.text_muted, 0.9f));
    }
}

// ---- Cards --------------------------------------------------------------------------------------

f32 review_report_cards_height(const Ui *ui) { return ui_px(ui, CARD_HEIGHT) + ui_px(ui, 14); }   // and the window's gap under them

static void card_cell(Ui *ui, StringView value, StringView small, StringView label, f32 size) {
    const ThemeColors *c = &ui->theme->colors;
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = ui_u16(ui, 1) } }) {
        CLAY({ .layout = { .childGap = ui_u16(ui, 4), .childAlignment = { .y = CLAY_ALIGN_Y_BOTTOM } } }) {
            ui_label(ui, value, FONT_UI_BOLD, size, c->text);
            if (small.len) ui_label(ui, small, FONT_UI, 11, c->text_muted);
        }
        ui_label(ui, label, FONT_UI, 11, c->text_muted);
    }
}

// A rank in a cell: above 9d the level's name, its number small beside it.
static void grade_cell(Ui *ui, const ReviewGrade *g, StringView phase, f32 size) {
    if (!g->valid) {
        card_cell(ui, SV("–"), SV(""), phase, size);
        return;
    }
    StringView label = isnan(g->pm) ? phase : arena_format(&ui->frame, SV_FMT " ± %.1f", SV_ARG(phase), review_fixed(g->pm, 1));
    card_cell(ui, rank_text(ui, g->rank), SV(""), label, size);
}

static void player_card(Ui *ui, const GameReview *r, Stone color) {
    const ThemeColors *c = &ui->theme->colors;
    const ReviewRow *row = &r->row[color][REVIEW_OVERALL];
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_px(ui, CARD_HEIGHT)) }, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                       .padding = { ui_u16(ui, 12), ui_u16(ui, 12), ui_u16(ui, 8), ui_u16(ui, 8) }, .childGap = ui_u16(ui, 6) },
           .backgroundColor = color_to_clay(c->surface_alt), .cornerRadius = CLAY_CORNER_RADIUS(ui_px(ui, 6)) }) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .childGap = ui_u16(ui, 6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            ui_stone_dot(ui, color);
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) } } }) {
                ui_label_fit(ui, report_player_name(ui, color), FONT_UI_BOLD, 14, c->text, false);
            }
            ui_label(ui, string_sv(&r->grader), FONT_UI, 11, c->text_muted);   // whose ranks these are
        }
        // The level played: the whole game, then each phase (a phase is graded from 20 of the player's moves).
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .childGap = ui_u16(ui, 6), .childAlignment = { .y = CLAY_ALIGN_Y_BOTTOM } } }) {
            for (i32 p = 0; p < REVIEW_PHASES; ++p) grade_cell(ui, &r->grade[color][p], tr(ui, PHASE_KEYS[p], PHASE_FALLBACK[p]), p == REVIEW_OVERALL ? 18 : 15);
        }
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .childGap = ui_u16(ui, 6) } }) {
            f64 acc = row->value[REVIEW_ACCURACY], match = row->value[REVIEW_MATCH], loss = row->value[REVIEW_MEAN_LOSS], found = row->value[REVIEW_HARD_FOUND];
            bool has = row->valid;
            f64 best = row->value[REVIEW_TOP1];   // first: the share of best moves (review_move_best's rule)
            card_cell(ui, has && !isnan(best) ? arena_format(&ui->frame, "%.0f%%", review_round(best * 100.0, 0)) : SV("–"), SV(""), tr(ui, "review.m_top1", "Best move %"), 14);
            card_cell(ui, has && !isnan(acc) ? arena_format(&ui->frame, "%.1f", review_fixed(acc, 1)) : SV("–"), SV(""), tr(ui, "review.accuracy", "Accuracy"), 14);
            card_cell(ui, has && !isnan(match) ? arena_format(&ui->frame, "%.1f%%", review_fixed(match, 1)) : SV("–"), SV(""), tr(ui, "review.match", "Match %"), 14);
            card_cell(ui, has && !isnan(loss) ? arena_format(&ui->frame, "%.2f", review_fixed(loss, 2)) : SV("–"), SV(""), tr(ui, "review.mean_loss", "Avg point loss"), 14);
            card_cell(ui, has && !isnan(found) ? arena_format(&ui->frame, "%.0f%%", review_round(found, 0)) : SV("–"), SV(""), tr(ui, "review.hard_found", "Key move found %"), 14);
        }
    }
}

void review_report_cards(Ui *ui, const GameReview *review) {
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .childGap = ui_u16(ui, 12) } }) {
        player_card(ui, review, STONE_BLACK);
        player_card(ui, review, STONE_WHITE);
    }
}

StringView review_report_summary(Ui *ui, const GameReview *r) {
    StringView network = string_sv(&r->network);   // the file's name without ".bin.gz"
    static const char *const ENDINGS[] = { ".gz", ".bin", ".txt" };
    for (isize i = 0; i < countof(ENDINGS); ++i) {
        if (sv_ends_with(network, sv(ENDINGS[i]))) network = sv_take(network, network.len - (isize)strlen(ENDINGS[i]));
    }
    StringView komi = sv_trim(string_sv(&r->komi));   // a game file may write "6.500000": shown as "6.5"
    f64 number = 0;
    if (sv_parse_f64(komi, &number)) komi = arena_format(&ui->frame, "%g", number);
    return arena_format(&ui->frame, SV_FMT " " SV_FMT "  ·  %d " SV_FMT "  ·  KataGo " SV_FMT, SV_ARG(tr(ui, "review.komi", "komi")),
                        SV_ARG(komi), r->visits, SV_ARG(tr(ui, "review.visits", "visits a move")), SV_ARG(network));
}

StringView ui_review_progress_text(Ui *ui) {
    ReviewStage stage = REVIEW_STAGE_NONE;
    f64 seconds = 0;
    if (!app_review_progress(ui->app, &stage, &seconds)) return SV("");
    // KataGo searches every position (nearly all of the time), then the human SL network is asked about each;
    // the tables, the grades and the file take seconds.
    isize done = 0, total = 0;
    app_game_analysis_progress(ui->app, &done, &total);
    StringView step = stage == REVIEW_STAGE_TABLES  ? tr(ui, "review.stage_tables", "making the tables")
                      : stage == REVIEW_STAGE_GRADE ? tr(ui, "review.stage_grade", "grading")
                      : stage == REVIEW_STAGE_PAGE  ? tr(ui, "review.stage_page", "writing the review")
                      : app_review_profiling(ui->app) ? tr(ui, "review.stage_human", "human SL network")
                                                    : arena_format(&ui->frame, "%td / %td", done, total);
    i32 s = (i32)seconds;
    return arena_format(&ui->frame, SV_FMT "  ·  " SV_FMT "  ·  %d:%02d", SV_ARG(tr(ui, "review.running", "Reviewing")), SV_ARG(step), s / 60, s % 60);
}

void review_report_empty(Ui *ui) {
    const ThemeColors *c = &ui->theme->colors;
    StringView running = ui_review_progress_text(ui);
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = ui_u16(ui, 10),
                       .padding = { 0, 0, ui_u16(ui, 8), 0 } } }) {
        ui_label(ui, running.len ? running : tr(ui, "review.none", "No review of this game yet."), FONT_UI_BOLD, 15, c->text);
        StringView text = tr(ui, "review.none_text",
                             "Analyze game makes it: KataGo's b18 network and the human SL network search every position (Game analysis visits a move, "
                             "Settings), then the grader gives each player a rank for the game, the opening, the middle game and the endgame. One analysis "
                             "fills every tab. It reads even 19x19 games; other games are analysed without it.");
        ui_label(ui, ui_wrap_text(ui, text, FONT_UI, 13, ui->modal_width - ui_px(ui, 60)), FONT_UI, 13, c->text_muted);
    }
}

// ---- Timeline -----------------------------------------------------------------------------------
// Per player four lanes: Best move (a mark on every move that was KataGo's first choice or as
// good), Good move (20 %+ of the best move's visits) with the highlights over it, Key moments
// (Tough Spots: found / missed) and Engine-like (spans). Marks of moves that follow each other
// join into bars.

enum { LANES = 4 };

typedef struct Timeline {
    ReviewPage *page;
    ReviewHighlight highlights[3][HIGHLIGHT_MAX];
    i32 highlight_count[3];
    ReviewSpan spans[3][SPAN_MAX];
    i32 span_count[3];
} Timeline;

typedef struct TimelineGeometry {
    f32 x0, x1;       // the plot: move 1 .. the last move
    f32 block[2];     // top of Black's and White's lanes
    f32 block_h, lane_h, gap;
    f32 mark_w;       // one player's move is every other move
    f32 bottom;       // under White's lanes
} TimelineGeometry;

static TimelineGeometry timeline_geometry(const Ui *ui, Rectangle r, i32 total) {
    TimelineGeometry g = { 0 };
    f32 top = ui_px(ui, 20), axis = ui_px(ui, 20), between = ui_px(ui, 24);
    g.gap = ui_px(ui, 4);
    g.x0 = r.x + ui_px(ui, 104);
    g.x1 = r.x + r.width - ui_px(ui, 96);
    g.block_h = fmaxf((r.height - top - axis - between) * 0.5f, ui_px(ui, 60));
    g.lane_h = (g.block_h - (LANES - 1) * g.gap) / LANES;
    g.block[0] = r.y + top;
    g.block[1] = g.block[0] + g.block_h + between;
    g.bottom = g.block[1] + g.block_h;
    g.mark_w = fmaxf(2.0f, (g.x1 - g.x0) / (f32)MAX(1, total) * 2.0f);
    return g;
}

static f32 lane_y(const TimelineGeometry *g, i32 side, i32 lane) { return g->block[side] + (f32)lane * (g->lane_h + g->gap); }

// The highlight a move lies in, or NULL.
static const ReviewHighlight *highlight_at(const Timeline *t, Stone color, i32 move) {
    for (i32 i = 0; i < t->highlight_count[color]; ++i) {
        if (t->highlights[color][i].from <= move && move <= t->highlights[color][i].to) return &t->highlights[color][i];
    }
    return NULL;
}

static void draw_timeline(void *user, Rectangle r) {
    Timeline *t = user;
    ReviewPage *p = t->page;
    Ui *ui = p->ui;
    const ThemeColors *c = &ui->theme->colors;
    const GameReview *review = p->review;
    TimelineGeometry g = timeline_geometry(ui, r, p->total);
    f32 label = 12.0f * ui->scale, pad = ui_px(ui, 3);
    static const char *const LANE_KEYS[LANES] = { "review.lane_best", "review.lane_good", "review.lane_key", "review.lane_engine" };
    static const char *const LANE_FALLBACK[LANES] = { "Best move", "Good move", "Key moments", "Engine-like" };
    phase_lines(ui, g.x0, g.x1, p->total, g.block[0] - pad, g.bottom + pad);
    for (Stone color = STONE_BLACK; color <= STONE_WHITE; ++color) {
        i32 side = color - STONE_BLACK;
        Color mark = report_player_color(c, color);
        DrawRectangleRounded((Rectangle){ g.x0, g.block[side] - pad, g.x1 - g.x0, g.block_h + 2 * pad }, 0.04f, 6, color_with_alpha(c->surface_alt, 0.6f));
        // the player, over the lane names
        f32 name_y = g.block[side] - ui_px(ui, 17);
        DrawCircleV((Vector2){ r.x + ui_px(ui, 6), name_y + label * 0.55f }, ui_px(ui, 5), color == STONE_BLACK ? c->black_stone : c->white_stone);
        DrawCircleLinesV((Vector2){ r.x + ui_px(ui, 6), name_y + label * 0.55f }, ui_px(ui, 5), color == STONE_BLACK ? c->black_stone_edge : c->white_stone_edge);
        font_draw(ui->fonts, FONT_UI_BOLD, label, report_player_name(ui, color), (Vector2){ r.x + ui_px(ui, 16), name_y }, c->text);
        for (i32 k = 0; k < LANES; ++k) {
            text_right(ui, FONT_UI, label, tr(ui, LANE_KEYS[k], LANE_FALLBACK[k]), g.x0 - ui_px(ui, 8), lane_y(&g, side, k) + (g.lane_h - label) * 0.5f, c->text_muted);
        }
        // every move's marks
        vec_foreach(ReviewMove, m, &review->moves[color]) {
            f32 x = move_x(g.x0, g.x1, p->total, (f32)m->move) - g.mark_w * 0.5f;
            if (review_move_best(m)) DrawRectangleRec((Rectangle){ x, lane_y(&g, side, 0) + pad, g.mark_w, g.lane_h - 2 * pad }, mark);
            if (review_move_good(m)) DrawRectangleRec((Rectangle){ x, lane_y(&g, side, 1) + pad, g.mark_w, g.lane_h - 2 * pad }, mark);
        }
        // highlights, over the good-move lane: labelled with the level of the stretch, as long as the text fits
        for (i32 i = 0; i < t->highlight_count[color]; ++i) {
            const ReviewHighlight *h = &t->highlights[color][i];
            f32 x = move_x(g.x0, g.x1, p->total, (f32)h->from) - g.mark_w * 0.5f;
            f32 w = fmaxf(ui_px(ui, 6), move_x(g.x0, g.x1, p->total, (f32)h->to) - move_x(g.x0, g.x1, p->total, (f32)h->from) + g.mark_w);
            Rectangle box = { x, lane_y(&g, side, 1) + 1.0f, w, g.lane_h - 2.0f };
            DrawRectangleRounded(box, 0.3f, 6, c->candidate_good);
            DrawRectangleRoundedLinesEx(box, 0.3f, 6, 1.0f, color_with_alpha(c->candidate_text, 0.55f));
            char number[16], one[16], whole[16];
            ReviewRankName name = review_rank_text(h->level, number, sizeof(number));
            i32 rounded = (i32)floor(h->level + 0.5);
            snprintf(one, sizeof(one), "%.1f", review_fixed(h->level, 1));
            if (h->level >= 9.95) rounded = (i32)floor(review_fixed(h->level, 1));   // above 9d: the number alone, and the level reached (11.7 is 11, not 12)
            snprintf(whole, sizeof(whole), rounded >= 10 ? "%d" : rounded >= 1 ? "%dd" : "%dk", rounded >= 1 ? rounded : 1 - rounded);
            StringView ai = tr(ui, "review.rank_ai", "AI");
            StringView choices[4] = { level_text(ui, h->level), name == REVIEW_RANK_AI ? ai : sv(number), name == REVIEW_RANK_AI ? ai : sv(one),
                                      name == REVIEW_RANK_AI ? ai : sv(whole) };
            for (i32 k = 0; k < 4; ++k) {
                if (font_measure(ui->fonts, FONT_UI_BOLD, label, choices[k]).x + ui_px(ui, 6) > w) continue;
                font_draw_centered(ui->fonts, FONT_UI_BOLD, label, choices[k], (Vector2){ x + w * 0.5f, box.y + box.height * 0.5f }, c->candidate_text);
                break;
            }
        }
        // key moments: a Tough Spot answered well (dot) or not (cross)
        vec_foreach(ReviewMove, m, &review->moves[color]) {
            if (!review_move_tough(m)) continue;
            Vector2 at = { move_x(g.x0, g.x1, p->total, (f32)m->move), lane_y(&g, side, 2) + g.lane_h * 0.5f };
            f32 s = fminf(ui_px(ui, 4.5f), g.lane_h * 0.36f);
            if (review_move_found(m)) {
                DrawCircleV(at, s + 1.5f, c->surface);
                DrawCircleV(at, s, c->candidate_good);
            } else {
                DrawLineEx((Vector2){ at.x - s, at.y - s }, (Vector2){ at.x + s, at.y + s }, 2.4f * ui->scale, c->candidate_bad);
                DrawLineEx((Vector2){ at.x - s, at.y + s }, (Vector2){ at.x + s, at.y - s }, 2.4f * ui->scale, c->candidate_bad);
            }
        }
        // engine-like spans
        for (i32 i = 0; i < t->span_count[color]; ++i) {
            f32 a = move_x(g.x0, g.x1, p->total, (f32)t->spans[color][i].from), b = move_x(g.x0, g.x1, p->total, (f32)t->spans[color][i].to);
            Rectangle box = { a - pad, lane_y(&g, side, 3) + 2.0f, fmaxf(ui_px(ui, 6), b - a + 2 * pad), g.lane_h - 4.0f };
            DrawRectangleRounded(box, 0.3f, 6, tough_color(c));
            DrawRectangleRoundedLinesEx(box, 0.3f, 6, 1.0f, color_with_alpha(c->text, 0.6f));
        }
        // the player's shares, right of the lanes
        ReviewShares s = game_review_shares(review, color);
        f32 tx = g.x1 + ui_px(ui, 8);
        char text[48];
        if (s.scored) snprintf(text, sizeof(text), "%.1f%%", review_fixed(100.0 * s.best / s.scored, 1));
        else snprintf(text, sizeof(text), "–");
        font_draw(ui->fonts, FONT_UI_BOLD, label, sv(text), (Vector2){ tx, lane_y(&g, side, 0) + (g.lane_h - label) * 0.5f }, c->text);
        if (s.scored) snprintf(text, sizeof(text), "%.1f%%", review_fixed(100.0 * s.good / s.scored, 1));
        font_draw(ui->fonts, FONT_UI_BOLD, label, sv(text), (Vector2){ tx, lane_y(&g, side, 1) + (g.lane_h - label) * 0.5f }, c->text);
        font_draw(ui->fonts, FONT_UI, label, arena_format(&ui->frame, "%d/%d " SV_FMT, s.found, s.tough, SV_ARG(tr(ui, "review.found", "found"))),
                  (Vector2){ tx, lane_y(&g, side, 2) + (g.lane_h - label) * 0.5f }, c->text);
    }
    move_ticks(ui, g.x0, g.x1, p->total, g.bottom + pad + ui_px(ui, 9));
    if (p->hover) {
        f32 x = move_x(g.x0, g.x1, p->total, (f32)p->hover);
        DrawLineEx((Vector2){ x, g.block[0] - pad }, (Vector2){ x, g.bottom + pad }, 1.0f, color_with_alpha(c->text_muted, 0.6f));
    }
    if (p->cursor) {
        f32 x = move_x(g.x0, g.x1, p->total, (f32)p->cursor);
        DrawLineEx((Vector2){ x, g.block[0] - pad - 2.0f }, (Vector2){ x, g.bottom + pad }, 1.5f, c->accent);
    }
}

// The move of `color` nearest to x, if within `reach` pixels (0 = none).
static i32 nearest_move(const GameReview *review, Stone color, f32 x0, f32 x1, i32 total, f32 x, f32 reach) {
    i32 best = 0;
    f32 best_d = reach;
    vec_foreach(ReviewMove, m, &review->moves[color]) {
        f32 d = fabsf(move_x(x0, x1, total, (f32)m->move) - x);
        if (d <= best_d) best = m->move, best_d = d;
    }
    return best;
}

static void timeline_page(ReviewPage *p) {
    Ui *ui = p->ui;
    Timeline *t = arena_new(&ui->frame, Timeline);
    t->page = p;
    for (Stone color = STONE_BLACK; color <= STONE_WHITE; ++color) {
        t->highlight_count[color] = game_review_highlights(p->review, color, t->highlights[color], HIGHLIGHT_MAX);
        t->span_count[color] = game_review_spans(p->review, color, t->spans[color], SPAN_MAX);
    }
    report_block(ui, tr(ui, "review.timeline_title", "GAME TIMELINE"), SV("review_timeline"));
    Clay_ElementId id = CLAY_ID("ReviewTimeline");
    f32 height = fmaxf(p->page_h - ui_px(ui, 70), ui_px(ui, 240));
    CLAY({ .id = id, .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(height) } }, .custom = { .customData = ui_custom(ui, draw_timeline, t) } }) {}
    // Over a player's lanes: that player's move there. A click goes to it.
    Clay_ElementData data = Clay_GetElementData(id);
    StringView extra = SV("");
    if (data.found && Clay_PointerOver(id)) {
        Rectangle r = { data.boundingBox.x, data.boundingBox.y, data.boundingBox.width, data.boundingBox.height };
        TimelineGeometry g = timeline_geometry(ui, r, p->total);
        Stone color = ui->mouse.y < g.block[1] - ui_px(ui, 12) ? STONE_BLACK : STONE_WHITE;
        p->hover = nearest_move(p->review, color, g.x0, g.x1, p->total, ui->mouse.x, g.mark_w);
        if (p->hover) {
            SetMouseCursor(MOUSE_CURSOR_POINTING_HAND);
            if (ui->mouse_pressed) review_goto(p, p->hover);
        }
    }
    const ReviewMove *m = game_review_move(p->review, p->hover ? p->hover : p->cursor);
    if (m) {   // what the timeline says about the move: its lane, and the highlight it is part of
        StringView kind = m->engine_rank == 0     ? tr(ui, "review.kind_first", "KataGo's first choice")
                          : review_move_best(m)   ? tr(ui, "review.kind_best", "a best move (as good as KataGo's first choice)")
                          : review_move_good(m)   ? tr(ui, "review.kind_good", "a good move (20%+ of the best move's visits)")
                                                  : tr(ui, "review.kind_other", "not among KataGo's good moves");
        const ReviewHighlight *h = highlight_at(t, m->color, m->move);
        extra = h ? arena_format(&ui->frame, SV_FMT "  ·  " SV_FMT " %d–%d: %d/%d, " SV_FMT, SV_ARG(kind), SV_ARG(tr(ui, "review.highlight", "highlight")), h->from, h->to,
                                 h->good, h->moves, SV_ARG(level_text(ui, h->level)))
                  : kind;
    }
    info_line(p, extra);
}

// ---- Phases ---------------------------------------------------------------------------------------
// A butterfly chart of the two players' measures, over the whole game or one phase.

static void phases_page(ReviewPage *p) {
    Ui *ui = p->ui;
    const ThemeColors *c = &ui->theme->colors;
    i32 phase = CLAMP(ui->review_phase, 0, REVIEW_PHASES - 1);
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .childGap = ui_u16(ui, 6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        for (i32 ph = 0; ph < REVIEW_PHASES; ++ph) {
            if (ui_button(ui, CLAY_IDI("ReviewPhase", (u32)ph), tr(ui, PHASE_KEYS[ph], PHASE_FALLBACK[ph]), BUTTON_NORMAL, ph == phase, true)) ui->review_phase = phase = ph;
        }
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) } } }) {}
        static const char *const RANGE[REVIEW_PHASES] = { "", "1–60", "61–150", "151+" };
        if (phase != REVIEW_OVERALL) {
            CLAY_TEXT(ui_fmt(ui, SV_FMT " %s", SV_ARG(tr(ui, "report.range_moves", "Moves")), RANGE[phase]), ui_text_style(ui, FONT_UI, 13, c->text_muted));
        }
        ui_help_button(ui, SV("review_phases"));
    }
    const ReviewRow *rows[3] = { NULL, &p->review->row[STONE_BLACK][phase], &p->review->row[STONE_WHITE][phase] };
    // the players over their halves, the moves each has in this phase between them
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .childGap = ui_u16(ui, 8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .childGap = ui_u16(ui, 8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            ui_stone_dot(ui, STONE_BLACK);
            ui_label(ui, report_player_name(ui, STONE_BLACK), FONT_UI_BOLD, 15, c->text);
        }
        CLAY_TEXT(ui_fmt(ui, "%d / %d " SV_FMT, rows[STONE_BLACK]->valid ? rows[STONE_BLACK]->moves : 0, rows[STONE_WHITE]->valid ? rows[STONE_WHITE]->moves : 0,
                         SV_ARG(tr(ui, "review.moves", "moves"))),
                  ui_text_style(ui, FONT_UI, 12, c->text_muted));
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .childGap = ui_u16(ui, 8),
                           .childAlignment = { .x = CLAY_ALIGN_X_RIGHT, .y = CLAY_ALIGN_Y_CENTER } } }) {
            ui_label(ui, report_player_name(ui, STONE_WHITE), FONT_UI_BOLD, 15, c->text);
            ui_stone_dot(ui, STONE_WHITE);
        }
    }
    // Each measure on its own scale: 0-100 for percentages, the larger of the two players (at least 3 points, 1 spot)
    // for Avg point loss and Tough Spots. Game difficulty, Tough Spots and Engine likeness have no better side.
    static const struct {
        ReviewMeasure measure;
        const char *key, *fallback, *format;
        i32 decimals;             // of the value as shown (0: review_round, more: review_fixed, as the pages do)
        f32 times, full, least;   // shown = value * times; a full bar = `full`, or the larger value (not under `least`) when 0
        bool lower_better, neutral;
    } ROWS[] = {
        { REVIEW_TOP1, "review.m_top1", "Best move %", "%.0f%%", 0, 100, 100, 0, false, false },
        { REVIEW_ACCURACY, "review.accuracy", "Accuracy", "%.1f", 1, 1, 100, 0, false, false },
        { REVIEW_MATCH, "review.match", "Match %", "%.1f%%", 1, 1, 100, 0, false, false },
        { REVIEW_MEAN_LOSS, "review.mean_loss", "Avg point loss", "%.2f", 2, 1, 0, 3, true, false },
        { REVIEW_CRITICAL_TOP1, "review.m_critical", "Key moment top move %", "%.0f%%", 0, 100, 100, 0, false, false },
        { REVIEW_DIFFICULTY, "review.m_difficulty", "Game difficulty (9d) %", "%.1f%%", 1, 1, 100, 0, false, true },
        { REVIEW_HARD_POSITIONS, "review.m_tough", "Tough Spots", "%.0f", 0, 1, 0, 1, false, true },
        { REVIEW_HARD_FOUND, "review.hard_found", "Key move found %", "%.0f%%", 0, 1, 100, 0, false, false },
        { REVIEW_ENGINE_LIKE, "review.m_engine", "Engine likeness %", "%.1f%%", 1, 1, 100, 0, false, true },
    };
    f32 row_px = fmaxf((p->page_h - ui_px(ui, 84)) / (f32)countof(ROWS), ui_px(ui, 26));
    f32 font = report_font_for_row(ui, row_px, 12.0f, 16.0f);
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM } }) {
        for (isize i = 0; i < countof(ROWS); ++i) {
            ButterflyRow row = { .label = tr(ui, ROWS[i].key, ROWS[i].fallback), .format = ROWS[i].format, .scale = ROWS[i].full,
                                 .lower_better = ROWS[i].lower_better, .neutral = ROWS[i].neutral, .label_em = 12.5f };
            f32 larger = ROWS[i].least;
            for (Stone color = STONE_BLACK; color <= STONE_WHITE; ++color) {
                f64 v = rows[color]->valid ? rows[color]->value[ROWS[i].measure] : (f64)NAN;
                row.known[color] = !isnan(v);
                f64 shown = v * (f64)ROWS[i].times;
                row.value[color] = !row.known[color] ? 0.0f : (f32)(ROWS[i].decimals ? review_fixed(shown, ROWS[i].decimals) : review_round(shown, 0));
                larger = fmaxf(larger, row.value[color]);
            }
            if (row.scale <= 0) row.scale = larger;
            report_butterfly_row(ui, &row, row_px, font, 100 + (u32)i);
        }
    }
}

// ---- Tables: Problem moves, All moves ----------------------------------------------------------------

enum { COL_MOVE, COL_PLAYER, COL_PLAYED, COL_BEST, COL_LOSS, COL_DIFFICULTY, COL_TOUGH, COL_ENGINE, COL_WIN_RATE };

static i32 g_sort_column, g_sort_size;
static bool g_sort_down;

// A column's number for a move; NAN sorts last either way.
static f32 sort_number(const ReviewMove *m, i32 column) {
    switch (column) {
        case COL_MOVE: return (f32)m->move;
        case COL_PLAYER: return (f32)m->color;
        case COL_LOSS: return m->loss;
        case COL_WIN_RATE: return m->wr_loss;
        case COL_DIFFICULTY: return m->difficulty;
        case COL_TOUGH: return review_move_tough(m) ? 1.0f : 0.0f;
        case COL_ENGINE: return m->engine_like;
        default: return NAN;
    }
}

static int compare_moves(const void *pa, const void *pb) {
    const ReviewMove *a = *(const ReviewMove *const *)pa, *b = *(const ReviewMove *const *)pb;
    int order = 0;
    if (g_sort_column == COL_PLAYED || g_sort_column == COL_BEST) {   // points sort as their names do
        char ta[8], tb[8];
        point_to_gtp(g_sort_column == COL_PLAYED ? a->played : a->best, g_sort_size, g_sort_size, ta);
        point_to_gtp(g_sort_column == COL_PLAYED ? b->played : b->best, g_sort_size, g_sort_size, tb);
        order = strcmp(ta, tb);
    } else {
        f32 x = sort_number(a, g_sort_column), y = sort_number(b, g_sort_column);
        if (isnan(x) || isnan(y)) return isnan(x) ? (isnan(y) ? a->move - b->move : 1) : -1;
        order = x < y ? -1 : x > y ? 1 : 0;
    }
    if (order == 0) return a->move - b->move;
    return g_sort_down ? -order : order;
}

// Sorts by the table's chosen column (ui->review_sort: +/-(column + 1), 0 = left as listed).
static void sort_rows(const ReviewMove **rows, i32 count, i32 sort, i32 size) {
    if (sort == 0 || count < 2) return;
    g_sort_column = abs(sort) - 1;
    g_sort_down = sort < 0;
    g_sort_size = size;
    qsort(rows, (size_t)count, sizeof(rows[0]), compare_moves);
}

// A column title: a click sorts the table by it (largest first), another click the other way.
static void sort_head(Ui *ui, StringView label, i32 table, i32 column, f32 width, bool right) {
    const ThemeColors *c = &ui->theme->colors;
    i32 *sort = &ui->review_sort[table];
    bool active = abs(*sort) - 1 == column;
    Clay_ElementId id = CLAY_IDI("ReviewSort", (u32)(table * 16 + column));
    bool over = Clay_PointerOver(id);
    Color color = active ? c->accent : over ? c->text : c->text_muted;
    CLAY({ .id = id,
           .layout = { .sizing = { width > 0 ? CLAY_SIZING_FIXED(ui_px(ui, width)) : CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .childGap = ui_u16(ui, 3),
                       .childAlignment = { .x = right ? CLAY_ALIGN_X_RIGHT : CLAY_ALIGN_X_LEFT, .y = CLAY_ALIGN_Y_CENTER } } }) {
        ui_label(ui, label, active ? FONT_UI_BOLD : FONT_UI, 13, color);
        if (active) ui_icon(ui, icon_find(*sort < 0 ? SV("down") : SV("up")), 12, color);
    }
    if (over) SetMouseCursor(MOUSE_CURSOR_POINTING_HAND);
    if (over && ui->mouse_pressed) *sort = active && *sort < 0 ? column + 1 : -(column + 1);
}

static void table_cell(Ui *ui, StringView text, FontRole role, Color color, f32 width, bool right) {
    CLAY({ .layout = { .sizing = { width > 0 ? CLAY_SIZING_FIXED(ui_px(ui, width)) : CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) },
                       .childAlignment = { .x = right ? CLAY_ALIGN_X_RIGHT : CLAY_ALIGN_X_LEFT } } }) {
        ui_label(ui, text, role, 13, color);
    }
}

static Color loss_color(const ThemeColors *c, f64 loss) {
    return isnan(loss) ? c->text_muted : loss >= 5.0 ? c->candidate_bad : loss >= PROBLEM_LOSS ? report_mid_loss_color(c) : c->text;
}

// One player's biggest losses (2 points or more), worst first, twelve at most. A blunder made again on the next move
// with the same best point is listed once, on the first move of the run ("×N": N moves running).
static void problem_column(ReviewPage *p, Stone color) {
    Ui *ui = p->ui;
    const ThemeColors *c = &ui->theme->colors;
    const ReviewMoveVec *moves = &p->review->moves[color];
    const ReviewMove **rows = arena_new_array(&ui->frame, const ReviewMove *, moves->len + 1);
    i32 count = 0;
    vec_foreach(ReviewMove, m, moves) {
        if (isnan(m->loss) || m->loss < PROBLEM_LOSS || m->repeat_of) continue;
        i32 at = count++;
        while (at > 0 && rows[at - 1]->loss < m->loss) {   // insertion sort, biggest loss first
            rows[at] = rows[at - 1];
            --at;
        }
        rows[at] = m;
    }
    bool capped = count >= PROBLEM_ROWS;
    count = MIN(count, PROBLEM_ROWS);
    i32 table = color - STONE_BLACK;
    sort_rows(rows, count, ui->review_sort[table], p->review->size);
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM } }) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .childGap = ui_u16(ui, 6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER },
                           .padding = { 0, 0, 0, ui_u16(ui, 6) } } }) {
            ui_stone_dot(ui, color);
            ui_label(ui, report_player_name(ui, color), FONT_UI_BOLD, 14, c->text);
            StringView what = count == 0 ? tr(ui, "review.no_problems", "no move lost 2 points or more")
                              : capped   ? tr(ui, "review.problems_most", "the 12 biggest losses of 2+ points")
                                         : arena_format(&ui->frame, "%d " SV_FMT, count, SV_ARG(tr(ui, "review.problems_count", "losses of 2+ points")));
            ui_label(ui, what, FONT_UI, 12, c->text_muted);
        }
        if (count > 0) {
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .childGap = ui_u16(ui, 8),
                               .padding = { ui_u16(ui, 6), ui_u16(ui, 6), 0, ui_u16(ui, 4) } },
                   .border = { .color = color_to_clay(c->border), .width = { .bottom = 1 } } }) {
                sort_head(ui, tr(ui, "label.move", "Move"), table, COL_MOVE, 52, false);
                sort_head(ui, tr(ui, "report.played", "Played"), table, COL_PLAYED, 54, false);
                sort_head(ui, tr(ui, "report.best", "Best"), table, COL_BEST, 54, false);
                sort_head(ui, tr(ui, "review.loss", "Loss"), table, COL_LOSS, 0, true);
                sort_head(ui, tr(ui, "report.win_loss", "Win rate lost"), table, COL_WIN_RATE, 94, true);
                sort_head(ui, tr(ui, "review.difficulty_short", "Difficulty"), table, COL_DIFFICULTY, 84, true);
            }
        }
        for (i32 i = 0; i < count; ++i) {
            const ReviewMove *m = rows[i];
            Clay_ElementId id = CLAY_IDI("ReviewProblem", (u32)(table * 64 + i));
            bool over = Clay_PointerOver(id), current = m->move == p->cursor;
            CLAY({ .id = id,
                   .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_px(ui, 25)) }, .childGap = ui_u16(ui, 8),
                               .padding = { ui_u16(ui, 6), ui_u16(ui, 6), 0, 0 }, .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                   .backgroundColor = color_to_clay(current ? color_with_alpha(c->accent, 0.14f) : over ? c->hover : (Color){ 0 }),
                   .cornerRadius = CLAY_CORNER_RADIUS(ui_px(ui, 3)) }) {
                table_cell(ui, m->repeat_count > 0 ? arena_format(&ui->frame, "%d ×%d", m->move, m->repeat_count + 1) : arena_format(&ui->frame, "%d", m->move),
                           FONT_MONO, c->text, 52, false);
                table_cell(ui, point_text(ui, m->played, p->review->size), FONT_MONO, c->candidate_bad, 54, false);
                table_cell(ui, point_text(ui, m->best, p->review->size), FONT_MONO, c->candidate_good, 54, false);
                table_cell(ui, loss_text(ui, m->loss), FONT_MONO, loss_color(c, m->loss), 0, true);
                table_cell(ui, win_rate_text(ui, m->wr_loss), FONT_MONO, c->text, 94, true);
                table_cell(ui, review_move_tough(m) ? arena_format(&ui->frame, SV_FMT " ●", SV_ARG(share_text(ui, m->difficulty))) : share_text(ui, m->difficulty),
                           FONT_MONO, review_move_tough(m) ? tough_color(c) : c->text, 84, true);
            }
            if (over) p->hover = m->move;
            if (over && ui->mouse_pressed) review_goto(p, m->move);
        }
    }
}

static void problems_page(ReviewPage *p) {
    Ui *ui = p->ui;
    ui_label(ui, tr(ui, "review.problems_note", "● = a Tough Spot (a 9d goes wrong there half the time or more): a loss there is easier to forgive."), FONT_UI, 12,
             ui->theme->colors.text_muted);
    ui_label(ui, tr(ui, "review.problems_repeat", "×N = a blunder made again on the next move with the same best point, N moves running: listed once."), FONT_UI, 12,
             ui->theme->colors.text_muted);
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .childGap = ui_u16(ui, 24) } }) {
        problem_column(p, STONE_BLACK);
        problem_column(p, STONE_WHITE);
    }
    info_line(p, SV(""));
}

static void moves_page(ReviewPage *p) {
    Ui *ui = p->ui;
    const ThemeColors *c = &ui->theme->colors;
    const GameReview *r = p->review;
    isize all = r->moves[STONE_BLACK].len + r->moves[STONE_WHITE].len;
    const ReviewMove **rows = arena_new_array(&ui->frame, const ReviewMove *, all + 1);
    i32 count = 0;
    for (Stone color = STONE_BLACK; color <= STONE_WHITE; ++color) {
        vec_foreach(ReviewMove, m, &r->moves[color]) rows[count++] = m;
    }
    enum { TABLE = 2 };
    sort_rows(rows, count, ui->review_sort[TABLE] ? ui->review_sort[TABLE] : COL_MOVE + 1, r->size);   // as listed: by move number
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM } }) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .childGap = ui_u16(ui, 10),
                           .padding = { ui_u16(ui, 6), ui_u16(ui, 18), 0, ui_u16(ui, 4) } },
               .border = { .color = color_to_clay(c->border), .width = { .bottom = 1 } } }) {
            sort_head(ui, tr(ui, "label.move", "Move"), TABLE, COL_MOVE, 60, false);
            sort_head(ui, tr(ui, "review.player", "Player"), TABLE, COL_PLAYER, 0, false);
            sort_head(ui, tr(ui, "report.played", "Played"), TABLE, COL_PLAYED, 70, false);
            sort_head(ui, tr(ui, "report.best", "Best"), TABLE, COL_BEST, 70, false);
            sort_head(ui, tr(ui, "review.point_loss", "Point loss"), TABLE, COL_LOSS, 92, true);
            sort_head(ui, tr(ui, "report.win_loss", "Win rate lost"), TABLE, COL_WIN_RATE, 104, true);
            sort_head(ui, tr(ui, "review.difficulty", "Difficulty (9d)"), TABLE, COL_DIFFICULTY, 112, true);
            sort_head(ui, tr(ui, "review.tough_spot", "Tough Spot"), TABLE, COL_TOUGH, 90, true);
            sort_head(ui, tr(ui, "review.engine_likeness", "Engine likeness"), TABLE, COL_ENGINE, 122, true);
        }
        Clay_ElementId list_id = CLAY_ID("ReviewMoves");
        CLAY({ .id = list_id,
               .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .padding = { 0, ui_u16(ui, 12), 0, 0 } },
               .clip = { .vertical = true, .childOffset = Clay_GetScrollOffset() } }) {
            for (i32 i = 0; i < count; ++i) {
                const ReviewMove *m = rows[i];
                Clay_ElementId id = CLAY_IDI("ReviewMoveRow", (u32)i);
                bool over = Clay_PointerOver(id), current = m->move == p->cursor;
                CLAY({ .id = id,
                       .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_px(ui, 28)) }, .childGap = ui_u16(ui, 10),
                                   .padding = { ui_u16(ui, 6), ui_u16(ui, 6), 0, 0 }, .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                       .backgroundColor = color_to_clay(current ? color_with_alpha(c->accent, 0.14f) : over ? c->hover : (Color){ 0 }),
                       .cornerRadius = CLAY_CORNER_RADIUS(ui_px(ui, 3)) }) {
                    table_cell(ui, arena_format(&ui->frame, "%d", m->move), FONT_MONO, c->text, 60, false);
                    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .childGap = ui_u16(ui, 6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
                        ui_stone_dot(ui, m->color);
                        ui_label(ui, color_name(ui, m->color), FONT_UI, 13, c->text);
                    }
                    table_cell(ui, point_text(ui, m->played, r->size), FONT_MONO, point_eq(m->played, m->best) ? c->candidate_good : c->text, 70, false);
                    table_cell(ui, point_text(ui, m->best, r->size), FONT_MONO, c->text_muted, 70, false);
                    table_cell(ui, loss_text(ui, m->loss), FONT_MONO, loss_color(c, m->loss), 92, true);
                    table_cell(ui, win_rate_text(ui, m->wr_loss), FONT_MONO, c->text, 104, true);
                    table_cell(ui, share_text(ui, m->difficulty), FONT_MONO, c->text, 112, true);
                    table_cell(ui, review_move_tough(m) ? SV("●") : SV(""), FONT_MONO, tough_color(c), 90, true);
                    table_cell(ui, share_text(ui, m->engine_like), FONT_MONO, !isnan(m->engine_like) && m->engine_like > 0.5f ? tough_color(c) : c->text, 122, true);
                }
                if (over && ui->mouse_pressed) review_goto(p, m->move);
            }
        }
        ui_scrollbar(ui, list_id, 0);
    }
}

// ---- Charts ---------------------------------------------------------------------------------------
// Three per-move charts over the same axis: Point loss (bars), Position difficulty for a 9d (lines,
// dots at the Tough Spots), Engine likeness (lines, the engine-like spans shaded).

typedef enum ChartKind { CHART_LOSS, CHART_DIFFICULTY, CHART_ENGINE, CHART_KINDS } ChartKind;

typedef struct Chart {
    ReviewPage *page;
    ChartKind kind;
    ReviewSpan spans[3][SPAN_MAX];
    i32 span_count[3];
} Chart;

typedef struct ChartGeometry {
    f32 x0, x1, y0, y1;   // the plot
} ChartGeometry;

static ChartGeometry chart_geometry(const Ui *ui, Rectangle r) {
    return (ChartGeometry){ r.x + ui_px(ui, 34), r.x + r.width - ui_px(ui, 10), r.y + ui_px(ui, 6), r.y + r.height - ui_px(ui, 18) };
}

// A move's value on the chart (NAN = none) on the chart's scale: points, or percent.
static f32 chart_value(const ReviewMove *m, ChartKind kind) {
    switch (kind) {
        case CHART_LOSS: return isnan(m->loss) ? NAN : fmaxf(m->loss, 0.0f);
        case CHART_DIFFICULTY: return m->difficulty * 100.0f;
        default: return m->engine_like * 100.0f;
    }
}

static void draw_chart(void *user, Rectangle r) {
    Chart *ch = user;
    ReviewPage *p = ch->page;
    Ui *ui = p->ui;
    const ThemeColors *c = &ui->theme->colors;
    ChartGeometry g = chart_geometry(ui, r);
    f32 top = ch->kind == CHART_LOSS ? LOSS_CAP : 100.0f, h = g.y1 - g.y0, size = 11.0f * ui->scale;
    DrawRectangleRec((Rectangle){ g.x0, g.y0, g.x1 - g.x0, h }, color_with_alpha(c->surface_alt, 0.6f));
    phase_lines(ui, g.x0, g.x1, p->total, g.y0, g.y1);
    for (Stone color = STONE_BLACK; color <= STONE_WHITE; ++color) {   // engine-like spans, behind everything
        for (i32 i = 0; i < ch->span_count[color]; ++i) {
            f32 a = move_x(g.x0, g.x1, p->total, (f32)ch->spans[color][i].from), b = move_x(g.x0, g.x1, p->total, (f32)ch->spans[color][i].to);
            DrawRectangleRec((Rectangle){ a - 3.0f, g.y0, fmaxf(6.0f, b - a + 6.0f), h }, color_with_alpha(tough_color(c), 0.22f));
        }
    }
    i32 steps = ch->kind == CHART_LOSS ? 3 : 4;   // 0 5 10 15 points; 0 25 50 75 100 %
    for (i32 k = 0; k <= steps; ++k) {
        f32 v = top * (f32)k / (f32)steps, y = g.y1 - h * (f32)k / (f32)steps;
        DrawLineEx((Vector2){ g.x0, y }, (Vector2){ g.x1, y }, 1.0f, color_with_alpha(c->text_muted, 0.18f));
        char label[12];
        snprintf(label, sizeof(label), "%.0f", (f64)v);
        text_right(ui, FONT_MONO, size, sv(label), g.x0 - ui_px(ui, 5), y - size * 0.5f, color_with_alpha(c->text_muted, 0.9f));
    }
    f32 bar = fmaxf(1.5f, (g.x1 - g.x0) / (f32)MAX(1, p->total) - 1.0f);
    for (Stone color = STONE_BLACK; color <= STONE_WHITE; ++color) {
        Color col = report_player_color(c, color);
        Vector2 prev = { 0 };
        i32 prev_move = 0, run = 0;
        vec_foreach(ReviewMove, m, &p->review->moves[color]) {
            f32 v = chart_value(m, ch->kind);
            if (isnan(v)) continue;
            Vector2 at = { move_x(g.x0, g.x1, p->total, (f32)m->move), g.y1 - h * fminf(v, top) / top };
            if (ch->kind == CHART_LOSS) {   // decided positions are faded
                DrawRectangleRec((Rectangle){ at.x - bar * 0.5f, at.y, bar, g.y1 - at.y }, color_with_alpha(col, m->decided ? 0.3f : 1.0f));
                continue;
            }
            // a line through the player's moves; where moves are missing the line breaks
            if (prev_move && m->move - prev_move <= 2) {
                DrawLineEx(prev, at, 1.8f * ui->scale, col);
                run++;
            } else {
                if (prev_move && run == 0) DrawCircleV(prev, 1.8f * ui->scale, col);   // a move on its own
                run = 0;
            }
            prev = at;
            prev_move = m->move;
        }
        if (ch->kind != CHART_LOSS && prev_move && run == 0) DrawCircleV(prev, 1.8f * ui->scale, col);
    }
    if (ch->kind == CHART_DIFFICULTY) {   // the Tough Spots
        for (Stone color = STONE_BLACK; color <= STONE_WHITE; ++color) {
            vec_foreach(ReviewMove, m, &p->review->moves[color]) {
                if (!review_move_tough(m)) continue;
                Vector2 at = { move_x(g.x0, g.x1, p->total, (f32)m->move), g.y1 - h * fminf(m->difficulty, 1.0f) };
                DrawCircleV(at, 5.0f * ui->scale, c->surface);
                DrawCircleV(at, 4.0f * ui->scale, tough_color(c));
            }
        }
    }
    move_ticks(ui, g.x0, g.x1, p->total, g.y1 + ui_px(ui, 9));
    if (p->hover) {
        f32 x = move_x(g.x0, g.x1, p->total, (f32)p->hover);
        DrawLineEx((Vector2){ x, g.y0 }, (Vector2){ x, g.y1 }, 1.0f, color_with_alpha(c->text_muted, 0.6f));
    }
    if (p->cursor) {
        f32 x = move_x(g.x0, g.x1, p->total, (f32)p->cursor);
        DrawLineEx((Vector2){ x, g.y0 }, (Vector2){ x, g.y1 }, 1.5f, c->accent);
    }
}

static void chart(ReviewPage *p, ChartKind kind, StringView title, StringView unit, f32 height) {
    Ui *ui = p->ui;
    Chart *ch = arena_new(&ui->frame, Chart);
    ch->page = p;
    ch->kind = kind;
    if (kind == CHART_ENGINE) {
        for (Stone color = STONE_BLACK; color <= STONE_WHITE; ++color) ch->span_count[color] = game_review_spans(p->review, color, ch->spans[color], SPAN_MAX);
    }
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .childGap = ui_u16(ui, 10), .childAlignment = { .y = CLAY_ALIGN_Y_BOTTOM } } }) {
        CLAY_TEXT(ui_str(ui, title), CLAY_TEXT_CONFIG({ .fontId = FONT_UI_BOLD, .fontSize = ui_u16(ui, 13), .textColor = color_to_clay(ui->theme->colors.text_muted),
                                                        .letterSpacing = 1 }));
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) } } }) { ui_label_fit(ui, unit, FONT_UI, 12, ui->theme->colors.text_muted, false); }
    }
    Clay_ElementId id = CLAY_IDI("ReviewChart", (u32)kind);
    CLAY({ .id = id, .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(height) } }, .custom = { .customData = ui_custom(ui, draw_chart, ch) } }) {}
    Clay_ElementData data = Clay_GetElementData(id);
    if (data.found && Clay_PointerOver(id)) {   // the nearest move that has a value on this chart
        ChartGeometry g = chart_geometry(ui, (Rectangle){ data.boundingBox.x, data.boundingBox.y, data.boundingBox.width, data.boundingBox.height });
        f32 best = ui_px(ui, 12);
        for (Stone color = STONE_BLACK; color <= STONE_WHITE; ++color) {
            vec_foreach(ReviewMove, m, &p->review->moves[color]) {
                f32 d = fabsf(move_x(g.x0, g.x1, p->total, (f32)m->move) - ui->mouse.x);
                if (isnan(chart_value(m, kind)) || d > best) continue;
                best = d;
                p->hover = m->move;
            }
        }
        if (p->hover) {
            SetMouseCursor(MOUSE_CURSOR_POINTING_HAND);
            if (ui->mouse_pressed) review_goto(p, p->hover);
        }
    }
}

static void charts_page(ReviewPage *p) {
    Ui *ui = p->ui;
    const ThemeColors *c = &ui->theme->colors;
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .childGap = ui_u16(ui, 12), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        report_legend_dot(ui, report_player_color(c, STONE_BLACK), report_player_name(ui, STONE_BLACK));
        report_legend_dot(ui, report_player_color(c, STONE_WHITE), report_player_name(ui, STONE_WHITE));
        report_legend_dot(ui, tough_color(c), tr(ui, "review.tough_spot", "Tough Spot"));
        report_legend_dot(ui, c->accent, tr(ui, "review.current_move", "the move under review"));
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) } } }) {}
        ui_help_button(ui, SV("review_chart"));
    }
    // the engine-like spans, named beside that chart's title
    StringView spans = SV("");
    for (Stone color = STONE_BLACK; color <= STONE_WHITE; ++color) {
        ReviewSpan list[SPAN_MAX];
        i32 n = game_review_spans(p->review, color, list, SPAN_MAX);
        for (i32 i = 0; i < n; ++i) {
            StringView range = list[i].from == list[i].to ? arena_format(&ui->frame, "%d", list[i].from) : arena_format(&ui->frame, "%d–%d", list[i].from, list[i].to);
            spans = arena_format(&ui->frame, SV_FMT "%s" SV_FMT " " SV_FMT, SV_ARG(spans), spans.len ? ", " : " — ", SV_ARG(color_name(ui, color)), SV_ARG(range));
        }
    }
    // the page: the key, three titled charts and the move's line, with the page's gap between them
    f32 height = fmaxf((p->page_h - ui_px(ui, 22 + 18 + 7 * 8 + 4) - (f32)CHART_KINDS * ui_px(ui, 19)) / (f32)CHART_KINDS, ui_px(ui, 72));
    chart(p, CHART_LOSS, tr(ui, "review.chart_loss", "POINT LOSS"), tr(ui, "review.chart_loss_unit", "points (15 or more fill the height); faded: decided positions"), height);
    chart(p, CHART_DIFFICULTY, tr(ui, "review.chart_difficulty", "POSITION DIFFICULTY (9D)"),
          tr(ui, "review.chart_difficulty_unit", "how often a 9d would go wrong in the position, %; dots: Tough Spots"), height);
    chart(p, CHART_ENGINE, tr(ui, "review.chart_engine", "ENGINE LIKENESS"),
          arena_format(&ui->frame, SV_FMT SV_FMT, SV_ARG(tr(ui, "review.chart_engine_unit", "P(engine-assisted), % (uncalibrated); shaded: engine-like spans")), SV_ARG(spans)),
          height);
    info_line(p, SV(""));
}

// ---- Area chart -----------------------------------------------------------------------------------
// Where one player plays against where KataGo's best moves are, by the board's nine areas (cut at
// the 4th line): two maps, the area grid and the direction / local error shares.

enum { AREA_BAND = 4 };

typedef struct AreaMap {
    ReviewPage *page;
    Stone color;
    bool best;   // KataGo's best moves instead of the player's
} AreaMap;

static Rectangle map_square(Rectangle r) {
    f32 side = fminf(r.width, r.height);
    return (Rectangle){ r.x + (r.width - side) * 0.5f, r.y + (r.height - side) * 0.5f, side, side };
}

static Color area_tint(const ThemeColors *c, bool corner, bool side) {
    return color_lerp(c->surface_alt, c->text_muted, corner ? 0.26f : side ? 0.12f : 0.0f);
}

static void draw_area_map(void *user, Rectangle r) {
    AreaMap *map = user;
    ReviewPage *p = map->page;
    Ui *ui = p->ui;
    const ThemeColors *c = &ui->theme->colors;
    i32 n = p->review->size;
    Rectangle b = map_square(r);
    f32 cell = b.width / (f32)n, band = cell * AREA_BAND;
    // the areas: corners darkest, sides lighter, the centre plain
    DrawRectangleRec(b, area_tint(c, false, false));
    for (i32 k = 0; k < 2; ++k) {
        f32 at = k ? b.width - band : 0;
        DrawRectangleRec((Rectangle){ b.x + band, b.y + at, b.width - 2 * band, band }, area_tint(c, false, true));
        DrawRectangleRec((Rectangle){ b.x + at, b.y + band, band, b.width - 2 * band }, area_tint(c, false, true));
        for (i32 j = 0; j < 2; ++j) DrawRectangleRec((Rectangle){ b.x + at, b.y + (j ? b.width - band : 0), band, band }, area_tint(c, true, false));
    }
    Color line = color_with_alpha(c->text_muted, 0.28f);
    for (i32 i = 0; i < n; ++i) {
        f32 o = cell * ((f32)i + 0.5f);
        DrawLineEx((Vector2){ b.x + cell * 0.5f, b.y + o }, (Vector2){ b.x + b.width - cell * 0.5f, b.y + o }, 1.0f, line);
        DrawLineEx((Vector2){ b.x + o, b.y + cell * 0.5f }, (Vector2){ b.x + o, b.y + b.width - cell * 0.5f }, 1.0f, line);
    }
    Color stone = map->color == STONE_BLACK ? c->black_stone : c->white_stone;
    Color edge = map->color == STONE_BLACK ? c->black_stone_edge : c->white_stone_edge;
    Color grey = color_lerp(c->surface_alt, c->text_muted, 0.55f);
    vec_foreach(ReviewMove, m, &p->review->moves[map->color]) {
        Point at = map->best ? m->best : m->played;
        if (m->area == REVIEW_AREA_NONE || point_is_pass(at)) continue;
        Vector2 centre = { b.x + cell * ((f32)at.x + 0.5f), b.y + cell * ((f32)at.y + 0.5f) };
        if (map->best) {
            DrawCircleV(centre, cell * 0.36f, color_with_alpha(c->candidate_best, 0.75f));
        } else {   // solid when KataGo liked the move, else the greyer the more it lost (10 points: all grey)
            f32 t = review_move_liked(m) ? 0.0f : 0.35f + 0.65f * CLAMP(isnan(m->loss) ? 0.0f : m->loss, 0.0f, 10.0f) / 10.0f;
            DrawCircleV(centre, cell * 0.42f, color_lerp(stone, grey, t));
            DrawCircleLinesV(centre, cell * 0.42f, color_with_alpha(edge, 0.7f));
        }
        if (m->move == p->hover || m->move == p->cursor) DrawRing(centre, cell * 0.50f, cell * 0.62f, 0, 360, 24, c->accent);
    }
}

static void area_map(ReviewPage *p, Stone color, bool best, StringView title, f32 side) {
    Ui *ui = p->ui;
    AreaMap *map = arena_new(&ui->frame, AreaMap);
    *map = (AreaMap){ p, color, best };
    Clay_ElementId id = CLAY_IDI("ReviewAreaMap", best ? 1u : 0u);
    CLAY({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = ui_u16(ui, 4) } }) {
        ui_label(ui, title, FONT_UI_BOLD, 12, ui->theme->colors.text_muted);
        CLAY({ .id = id, .layout = { .sizing = { CLAY_SIZING_FIXED(side), CLAY_SIZING_FIXED(side) } }, .custom = { .customData = ui_custom(ui, draw_area_map, map) } }) {}
    }
    Clay_ElementData data = Clay_GetElementData(id);
    if (!data.found || !Clay_PointerOver(id)) return;
    Rectangle b = map_square((Rectangle){ data.boundingBox.x, data.boundingBox.y, data.boundingBox.width, data.boundingBox.height });
    f32 cell = b.width / (f32)p->review->size;
    Point at = { (i8)floorf((ui->mouse.x - b.x) / cell), (i8)floorf((ui->mouse.y - b.y) / cell) };
    vec_foreach(ReviewMove, m, &p->review->moves[color]) {   // the stone under the mouse
        if (m->area != REVIEW_AREA_NONE && point_eq(best ? m->best : m->played, at)) p->hover = m->move;
    }
    if (p->hover) {
        SetMouseCursor(MOUSE_CURSOR_POINTING_HAND);
        if (ui->mouse_pressed) review_goto(p, p->hover);
    }
}

static void area_stat(Ui *ui, u32 index, StringView value, StringView label, StringView tip) {
    const ThemeColors *c = &ui->theme->colors;
    Clay_ElementId id = CLAY_IDI("ReviewAreaStat", index);
    CLAY({ .id = id, .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                                 .padding = { ui_u16(ui, 10), ui_u16(ui, 10), ui_u16(ui, 6), ui_u16(ui, 6) } },
           .backgroundColor = color_to_clay(c->surface_alt), .cornerRadius = CLAY_CORNER_RADIUS(ui_px(ui, 6)) }) {
        ui_label(ui, value, FONT_UI_BOLD, 16, c->text);
        ui_label(ui, label, FONT_UI, 11, c->text_muted);
    }
    ui_tooltip(ui, id, tip);
}

static void area_page(ReviewPage *p) {
    Ui *ui = p->ui;
    const ThemeColors *c = &ui->theme->colors;
    Stone color = ui->review_side == 1 ? STONE_WHITE : STONE_BLACK;
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .childGap = ui_u16(ui, 6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        for (Stone s = STONE_BLACK; s <= STONE_WHITE; ++s) {
            if (ui_button(ui, CLAY_IDI("ReviewSide", (u32)s), report_player_name(ui, s), BUTTON_NORMAL, s == color, true)) ui->review_side = s - STONE_BLACK;
        }
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) } } }) {}
        ui_help_button(ui, SV("review_area"));
    }
    color = ui->review_side == 1 ? STONE_WHITE : STONE_BLACK;
    ReviewAreaStats s;
    game_review_area_stats(p->review, color, &s);
    if (s.moves == 0) {
        ui_label(ui, tr(ui, "review.no_area", "No area data for this player's moves."), FONT_UI, 14, c->text_muted);
        return;
    }
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .childGap = ui_u16(ui, 8) } }) {
        area_stat(ui, 0, ratio_text(ui, s.direction_errors, s.moves), tr(ui, "review.direction_errors", "Direction errors"),
                  tr(ui, "review.direction_errors_tip", "lost 2+ points in a different area from KataGo's best"));
        area_stat(ui, 1, ratio_text(ui, s.local_errors, s.moves), tr(ui, "review.local_errors", "Local errors"),
                  tr(ui, "review.local_errors_tip", "lost 2+ points in the same area as KataGo's best"));
        area_stat(ui, 2, ratio_text(ui, s.resolved_play, s.moves), tr(ui, "review.resolved_play", "Resolved-area play"),
                  tr(ui, "review.resolved_play_tip", "played where ownership was already decided while KataGo's best was open"));
        area_stat(ui, 3, ratio_text(ui, s.low_value_area, s.moves), tr(ui, "review.low_value", "Lower-value area"),
                  tr(ui, "review.low_value_tip", "a different area from KataGo's best, losing 1+ point"));
        area_stat(ui, 4, ratio_text(ui, s.forced_errors, s.forced_faced), tr(ui, "review.forced_errors", "Forced errors"),
                  arena_format(&ui->frame, "%d " SV_FMT, s.forced_faced, SV_ARG(tr(ui, "review.forced_errors_tip", "forcing moves faced; answered locally but lost 2+ points"))));
    }
    // the two maps, then the areas laid out like the board
    static const ReviewArea GRID[3][3] = { { REVIEW_CORNER_TL, REVIEW_SIDE_TOP, REVIEW_CORNER_TR },
                                           { REVIEW_SIDE_LEFT, REVIEW_CENTER, REVIEW_SIDE_RIGHT },
                                           { REVIEW_CORNER_BL, REVIEW_SIDE_BOTTOM, REVIEW_CORNER_BR } };
    static const char *const AREA_KEYS[REVIEW_AREAS] = { "review.area_tl", "review.area_tr", "review.area_bl", "review.area_br", "review.area_top",
                                                         "review.area_bottom", "review.area_left", "review.area_right", "review.area_center" };
    static const char *const AREA_FALLBACK[REVIEW_AREAS] = { "top left", "top right", "bottom left", "bottom right", "top", "bottom", "left", "right", "center" };
    f32 side = CLAMP(p->page_h - ui_px(ui, 214), ui_px(ui, 150), ui_px(ui, 250));
    StringView name = report_player_name(ui, color);
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .childGap = ui_u16(ui, 14) } }) {
        area_map(p, color, false, arena_format(&ui->frame, SV_FMT, SV_ARG(name)), side);
        area_map(p, color, true, tr(ui, "review.katago_best", "KataGo's best moves"), side);
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = ui_u16(ui, 4) } }) {
            ui_label(ui, tr(ui, "review.area_grid", "Share of moves by area"), FONT_UI_BOLD, 12, c->text_muted);
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(side) }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = ui_u16(ui, 3) } }) {
                for (i32 y = 0; y < 3; ++y) {
                    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .childGap = ui_u16(ui, 3) } }) {
                        for (i32 x = 0; x < 3; ++x) {
                            ReviewArea a = GRID[y][x];
                            bool corner = x != 1 && y != 1, centre = x == 1 && y == 1;
                            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                                               .padding = { ui_u16(ui, 6), ui_u16(ui, 4), ui_u16(ui, 2), ui_u16(ui, 2) }, .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                                   .backgroundColor = color_to_clay(area_tint(c, corner, !corner && !centre)), .cornerRadius = CLAY_CORNER_RADIUS(ui_px(ui, 4)) }) {
                                ui_label(ui, tr(ui, AREA_KEYS[a], AREA_FALLBACK[a]), FONT_UI_BOLD, 11, c->text_muted);
                                ui_label(ui, arena_format(&ui->frame, SV_FMT " " SV_FMT, SV_ARG(tr(ui, "review.area_played", "played")),
                                                          SV_ARG(ratio_text(ui, s.played[a], s.moves))), FONT_UI, 12, c->text);
                                ui_label(ui, arena_format(&ui->frame, "KataGo " SV_FMT, SV_ARG(ratio_text(ui, s.best[a], s.moves))), FONT_UI, 12, c->text);
                                ui_label(ui, arena_format(&ui->frame, SV_FMT " " SV_FMT, SV_ARG(tr(ui, "review.agree", "agree")),
                                                          SV_ARG(ratio_text(ui, s.agree[a], s.best[a]))), FONT_UI, 11, c->text_muted);
                            }
                        }
                    }
                }
            }
        }
    }
    ui_label(ui, ui_wrap_text(ui, arena_format(&ui->frame, SV_FMT " " SV_FMT, SV_ARG(tr(ui, "review.area_note",
                              "Left map: solid = KataGo liked the move (10%+ of the best move's visits), greyer = the more it lost. Each area: the player's "
                              "share of moves there, KataGo's best moves' share, and how often the player also played there when KataGo's best was there. "
                              "Same area overall:")), SV_ARG(ratio_text(ui, s.same_area, s.moves))),
                              FONT_UI, 12, ui->modal_width - ui_px(ui, 60)),
             FONT_UI, 12, c->text_muted);
    info_line(p, SV(""));
}

// ---- The page -------------------------------------------------------------------------------------

void review_report_page(Ui *ui, const GameReview *review, i32 tab, f32 page_h) {
    ReviewPage *p = arena_new(&ui->frame, ReviewPage);
    *p = (ReviewPage){ .ui = ui, .review = review, .page_h = page_h, .total = review->turn_count - 1 };
    // The line's nodes by turn: a click goes to one, and the current one tells the move under review.
    GameNode **line = arena_new_array(&ui->frame, GameNode *, REVIEW_LINE_MAX * 2);
    p->turns = line + REVIEW_LINE_MAX;
    isize count = MIN(game_tree_active_line(ui->app->tree, line, REVIEW_LINE_MAX), (isize)REVIEW_LINE_MAX);
    u64 key = 0;
    if (!game_review_line(ui->app->tree, line, count, p->turns, REVIEW_LINE_MAX, &p->turn_count, &key)) p->turn_count = 0;
    const GameNode *current = ui->app->tree->current;
    while (current->parent && !current->has_move) current = current->parent;   // a node without a move shows its parent's position
    for (isize t = 0; t < p->turn_count; ++t) {
        if (p->turns[t] == current && t + 1 < p->turn_count) p->cursor = (i32)t + 1;
    }
    switch (tab) {
        case REVIEW_TAB_PHASES: phases_page(p); break;
        case REVIEW_TAB_PROBLEMS: problems_page(p); break;
        case REVIEW_TAB_CHARTS: charts_page(p); break;
        case REVIEW_TAB_AREA: area_page(p); break;
        case REVIEW_TAB_MOVES: moves_page(p); break;
        default: timeline_page(p); break;
    }
}
