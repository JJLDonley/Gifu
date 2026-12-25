// game_review.h - a game's review: what the GoRanks review tool wrote for one analysed
// game (the grader's ranks, each player's measures per phase, every move's data, KataGo's
// search of every position), and the rules its pages are drawn by.
//
// The review is kept in the game itself, as SGF properties (see "The review in the game
// file"), so the game's file is all there is. Gifu derives only what the pages show from it
// (highlights, spans, shares, area counts); the grading itself is the tool's.
#pragma once

#include "base/vec.h"
#include "core/game_tree.h"

typedef enum ReviewPhase { REVIEW_OVERALL, REVIEW_OPENING, REVIEW_MIDDLE, REVIEW_END, REVIEW_PHASES } ReviewPhase;

// The board's areas, cut at the 4th line.
typedef enum ReviewArea {
    REVIEW_AREA_NONE = -1,
    REVIEW_CORNER_TL,
    REVIEW_CORNER_TR,
    REVIEW_CORNER_BL,
    REVIEW_CORNER_BR,
    REVIEW_SIDE_TOP,
    REVIEW_SIDE_BOTTOM,
    REVIEW_SIDE_LEFT,
    REVIEW_SIDE_RIGHT,
    REVIEW_CENTER,
    REVIEW_AREAS
} ReviewArea;

// One player's measures over one phase. A value that is not there is NAN. (Numbers the
// pages print are f64: they are rounded for display exactly as the tool's own pages do.)
typedef enum ReviewMeasure {
    REVIEW_TOP1,             // share of best moves (KataGo's first choice, or 0.1 point or less lost), 0..1
    REVIEW_ACCURACY,         // 0..100
    REVIEW_MATCH,            // % of moves with 20 %+ of the best move's visits
    REVIEW_MEAN_LOSS,        // points lost per move
    REVIEW_CRITICAL_TOP1,    // first-choice share at the key moments, 0..1
    REVIEW_DIFFICULTY,       // how hard the positions were for a 9d, %
    REVIEW_HARD_POSITIONS,   // Tough Spots faced
    REVIEW_HARD_FOUND,       // % of them answered well
    REVIEW_ENGINE_LIKE,      // % of counted moves that look engine-assisted
    REVIEW_MEASURES
} ReviewMeasure;

typedef struct ReviewRow {
    bool valid;
    i32 moves;
    f64 value[REVIEW_MEASURES];
} ReviewRow;

// A rank on the grader's scale: 1k = 0, 1d..9d = 1..9, 10 pro, 11 top pro, 12 AI (15k = -14).
// (f64: a rank is rounded for display exactly as the tool's own pages round it.)
typedef struct ReviewGrade {
    bool valid;
    f64 rank;
    f64 pm;   // its ±, NAN when the grader gives none
} ReviewGrade;

typedef struct ReviewMove {
    i32 move;   // move number, from 1
    Stone color;
    ReviewPhase phase;
    Point played, best;   // best: KataGo's first choice in that position
    i32 engine_rank;      // the played move's place among KataGo's candidates (0 = its first choice), -1 = none
    f64 loss;             // points lost (negative: gained), NAN = none
    f64 wr_loss;          // win rate lost, the mover's own, 0..1 (negative: gained), NAN = none
    f64 accuracy;         // the played move's visits as % of the best move's, NAN = none
    f64 difficulty;       // how often a 9d goes wrong here, 0..1, NAN = none
    f64 engine_like;      // P(engine-assisted), 0..1, NAN = none (decided positions are left out)
    i8 found;             // at a Tough Spot: 1 = lost under 2.5 % win rate, 0 = lost more; -1 = not given
    bool counted, decided, liked;
    i32 repeat_of;      // a blunder made again (see review_move_blunder): the number of the first move of its run, 0 = not a repeat
    i32 repeat_count;   // on the first move of a run: how many of the player's next moves repeat it
    ReviewArea area, area_best;
    bool same_area, direction_error, local_error, resolved_play, low_value_area, forced_faced, forced_error;
} ReviewMove;

typedef Vec(ReviewMove) ReviewMoveVec;

// A move's quality: the policy network its choice is closest to (rank scale; 12 = KataGo).
// Only informative moves have one.
typedef struct ReviewLevel {
    i32 move;
    f64 quality;
} ReviewLevel;

typedef Vec(ReviewLevel) ReviewLevelVec;

// A stretch of clean play with the grader's own grade of it (the review's "highlights"; see ReviewHighlight).
typedef struct ReviewStretch {
    i32 from, to;   // move numbers
    f64 grade;      // on the grader's scale
} ReviewStretch;

typedef Vec(ReviewStretch) ReviewStretchVec;

enum { REVIEW_GOOD_MAX = 4 };

// The position after `turn` moves (turn 0: the empty board).
typedef struct ReviewTurn {
    bool has_eval;
    NodeEval eval;   // KataGo's search of it
    bool has_own;    // ownership in GameReview.own
    i32 good_count;
    Point good[REVIEW_GOOD_MAX];   // the good moves here, best first (20 %+ of the best move's visits)
} ReviewTurn;

typedef struct GameReview {
    bool valid;
    String grader;    // "MS7-S-0QP"
    String network;   // KataGo network file the analysis used
    String komi;
    i32 visits;       // per move
    i32 size;         // board size
    i32 turn_count;   // positions: the game's moves + 1
    ReviewGrade grade[3][REVIEW_PHASES];   // by Stone
    ReviewRow row[3][REVIEW_PHASES];
    ReviewMoveVec moves[3];     // the analysed moves of each player, in order
    ReviewLevelVec levels[3];
    bool graded_stretches;          // the review holds its own stretches (older reviews do not)
    ReviewStretchVec stretches[3];
    ReviewTurn *turns;          // turn_count of them
    i8 *own;                    // turn_count * size * size: -100..100, positive = Black's
} GameReview;

// The tool's own file (review.json).
NODISCARD bool game_review_parse(StringView json, GameReview *out, String *error);
void game_review_free(GameReview *review);

// ---- The review in the game file ----------------------------------------------------------------
// Deep Analysis keeps everything in the game: KataGo's full analysis of every position and the
// review made from it. `turns`, `turn_count` and `key` are a line's, from game_review_line.
#define REVIEW_PROP_VERSION "CGV"    // the root: version of the three below (1)
#define REVIEW_PROP_REVIEW "CGD"     // the root: the review of one line (grader, visits, network, grades, measures, levels)
#define REVIEW_PROP_MOVE "CGM"       // a move: its review numbers
#define REVIEW_PROP_ANALYSIS "CGA"   // a position: KataGo's search, the human SL network's answers (packed)

// Puts the tool's review (review.json) and its analysis (raw.jsonl.gz, as read from the file) on the
// line's nodes; a review the game held before is removed. False (and nothing changed): they are not
// of this line, or cannot be read.
NODISCARD bool game_review_store(GameTree *tree, GameNode *const *turns, isize turn_count, u64 key, StringView review_json, StringView raw_gz,
                                 String *error);
// The line's review. False without one (error stays empty) or when it cannot be read.
NODISCARD bool game_review_read(GameNode *const *turns, isize turn_count, u64 key, GameReview *out, String *error);
// The line's analysis as the tool reads it (raw.jsonl.gz: it grades again without a new analysis) and
// the visits it was made with. False unless every position of the line has its analysis.
NODISCARD bool game_review_raw(GameNode *const *turns, isize turn_count, u64 key, String *raw_gz, i32 *visits);
// What the human SL network said about the moves played, from the line's stored analysis: for the move
// of turns[t] (t from 1), p[t * count + k] is the probability human profile k gave it, and answered[t]
// says all `count` are there (a pass has none). `p` holds turn_count * count numbers, `answered`
// turn_count. False: the line has no stored review, or its analysis asked other profiles than
// `profiles` ("rank_20k", ...) in this order.
NODISCARD bool game_review_human_played(GameNode *const *turns, isize turn_count, u64 key, const char *const *profiles, i32 count, f32 *p, bool *answered);
void game_review_clear(GameTree *tree);   // removes the four properties from every node

// The analysed move with this number, or NULL.
const ReviewMove *game_review_move(const GameReview *review, i32 move);
// Ownership of the position after `turn` moves (size * size values, row by row from the top), or NULL.
const i8 *game_review_own(const GameReview *review, i32 turn);

// ---- The pages' rules -------------------------------------------------------------------------
bool review_move_best(const ReviewMove *m);    // KataGo's first choice, or as good (0.1 point or less lost)
bool review_move_good(const ReviewMove *m);    // 20 %+ of the best move's visits (the Match rule)
bool review_move_tough(const ReviewMove *m);   // a Tough Spot: a 9d goes wrong half the time or more
// A blunder: not KataGo's first choice, and over 10 points or over 30 % win rate lost. Made again on the player's next
// move with the same best point it is the same mistake: ReviewMove.repeat_of, and the lists show the first of the run.
bool review_move_blunder(const ReviewMove *m);
bool review_move_found(const ReviewMove *m);   // ...answered well
bool review_move_liked(const ReviewMove *m);   // 10 %+ of the best move's visits

// A highlight: a stretch of clean play. The player's moves in a row with none losing over 1 point (KataGo's first
// choice never ends it), 5 or more. Its level is the grader's own grade of the stretch (GameReview.stretches);
// stretches from 7d up that are graded above the player's overall grade are highlights. A review without them (graded_stretches false) gets the earlier rule: the player's
// overall grade, moved by half of how far the move levels of the stretch lie from those of the whole game, which needs
// an overall grade and 3 moves with a level in the stretch.
typedef struct ReviewHighlight {
    i32 from, to;       // move numbers
    i32 moves, good;    // the player's moves in it, and how many of them are KataGo's first choice
    f64 level;          // its grade, on the grader's scale
} ReviewHighlight;
i32 game_review_highlights(const GameReview *review, Stone color, ReviewHighlight *out, i32 cap);

// Engine-like spans: consecutive counted moves with engine likeness over 50 %.
typedef struct ReviewSpan {
    i32 from, to;
} ReviewSpan;
i32 game_review_spans(const GameReview *review, Stone color, ReviewSpan *out, i32 cap);

// A player's shares on the timeline.
typedef struct ReviewShares {
    i32 scored;        // moves with an accuracy
    i32 best, good;    // of those
    i32 tough, found;  // Tough Spots faced / answered well
} ReviewShares;
ReviewShares game_review_shares(const GameReview *review, Stone color);

// Where a player plays, against KataGo's best moves in the same positions.
typedef struct ReviewAreaStats {
    i32 moves;   // moves with an area
    i32 direction_errors, local_errors, resolved_play, low_value_area, forced_faced, forced_errors, same_area;
    i32 played[REVIEW_AREAS];   // the player's moves in each area
    i32 best[REVIEW_AREAS];     // KataGo's best moves in each area
    i32 agree[REVIEW_AREAS];    // ...of which the player also played there
} ReviewAreaStats;
void game_review_area_stats(const GameReview *review, Stone color, ReviewAreaStats *out);

// A rank as it is shown: "7.6d", "2.4k"; from 9.95 the number alone ("10.2", "11.4"). From 11.95 the level is
// KataGo's own (the return value; `out` still holds the number). `out` needs 16 bytes.
typedef enum ReviewRankName { REVIEW_RANK_PLAIN, REVIEW_RANK_AI } ReviewRankName;
ReviewRankName review_rank_text(f64 rank, char *out, isize size);
// A number as the tool's own pages print it, for a printf with the same number of decimals.
// The pages round in two ways, and each number here uses the one its page uses:
// review_round: value * 10^decimals, plus a half, rounded down (percentages, counts, ranks);
// review_fixed: the nearest decimal number, an exact half away from zero (printf: to even).
f64 review_round(f64 value, i32 decimals);
f64 review_fixed(f64 value, i32 decimals);

// ---- The game a review belongs to ---------------------------------------------------------------
// The review covers even 19x19 games: the root without stones, then moves. `line` is the
// active line (game_tree_active_line). Fills turns[t] with the node of the position after
// t moves (turns[0] = the root) and the key that names this game's moves, komi and rules.
// False when the line is not such a game (or has more than cap - 1 moves).
bool game_review_line(const GameTree *tree, GameNode *const *line, isize count, GameNode **turns, isize cap, isize *turn_count, u64 *key);
// The line as an SGF file for the review tool: the game's information and its moves.
String game_review_sgf(const GameTree *tree, GameNode *const *turns, isize turn_count);
