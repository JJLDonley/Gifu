// report_parts.h - what the Deep report's two files share: the pieces of deep_report.c
// (the window, its tabs, the pages made from the plain analysis) that review_report.c (the
// game review's pages) draws with too, and the review pages' entry points.
#pragma once

#include "ui/ui.h"

// ---- deep_report.c ---------------------------------------------------------------------------
// A player's bar colour: kept apart from the page and from the other player's.
Color report_player_color(const ThemeColors *c, Stone color);
Color report_mid_loss_color(const ThemeColors *c);   // mid-size losses: amber
StringView report_player_name(Ui *ui, Stone color);
f32 report_font_for_row(Ui *ui, f32 row_px, f32 lo, f32 hi);   // logical font size that fits a row of row_px pixels

// One butterfly row: the label in the middle, Black's bar growing to the left and
// White's to the right, each with its value outside the bar. The better value is bold.
typedef struct ButterflyRow {
    StringView label;
    f32 value[3];        // by Stone
    bool known[3];
    const char *format;  // printf format of a value
    f32 scale;           // the value a full bar stands for (0: the larger of the two)
    bool lower_better;
    bool neutral;        // neither value is the better one (what the player faced, not how they played)
    f32 label_em;        // the label column's width in font sizes (0: the default)
} ButterflyRow;
void report_butterfly_row(Ui *ui, const ButterflyRow *row, f32 row_px, f32 font, u32 index);

void report_legend_dot(Ui *ui, Color color, StringView text);
void report_block(Ui *ui, StringView title, StringView help);   // a section title, with a "?" when `help` names a topic

// ---- review_report.c: the game review (core/game_review.h) -------------------------------------
enum { REVIEW_TAB_TIMELINE, REVIEW_TAB_PHASES, REVIEW_TAB_PROBLEMS, REVIEW_TAB_CHARTS, REVIEW_TAB_AREA, REVIEW_TAB_MOVES, REVIEW_TAB_COUNT };
// What the review was made with: komi, visits, KataGo's network, the grader.
StringView review_report_summary(Ui *ui, const GameReview *review);
// The two players' cards: the grader's rank for the game and each phase, then the main measures.
void review_report_cards(Ui *ui, const GameReview *review);
f32 review_report_cards_height(const Ui *ui);   // pixels the cards take
// One page (REVIEW_TAB_...), page_h pixels tall. The window names the tabs (deep_report.c).
void review_report_page(Ui *ui, const GameReview *review, i32 tab, f32 page_h);
// The page shown while there is no review of the game: how to make one.
void review_report_empty(Ui *ui);
