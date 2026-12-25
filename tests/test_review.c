#include "test.h"

#include <math.h>
#include <string.h>

#include "base/codec.h"
#include "core/game_review.h"
#include "core/sgf.h"

// A small review file: 6 moves, Black graded for the game and the opening, White not at all.
static String sample_review(void) {
    String s = string_from(SV(
        "{\"version\":1,\"grader\":\"TEST-1\",\"visits\":1000,\"network\":\"net.bin.gz\",\"file\":\"game\",\"komi\":\"6.5\","
        "\"info\":{\"PB\":\"A\",\"PW\":\"B\"},"
        "\"grades\":{\"B\":{\"overall\":[7.6,null],\"opening\":[8.25,0.9]},\"W\":{}},"
        "\"rows\":{\"B\":{\"overall\":{\"moves\":3,\"top1\":0.5,\"accuracy\":71.25,\"match_pct\":66.7,\"mean_loss\":0.84,\"critical_top1\":null,"
        "\"difficulty_9d\":31.5,\"hard_positions\":1,\"hard_found_pct\":100,\"engine_like_pct\":0}},\"W\":{}},"
        "\"moves\":{\"B\":["
        "{\"move\":1,\"phase\":\"opening\",\"played\":\"Q16\",\"engine_best\":\"Q16\",\"engine_rank\":0,\"loss\":0,\"accuracy\":100,\"p_err_9d\":0.1,"
        "\"p_assisted\":0.7,\"counted\":1,\"decided\":0,\"area\":\"corner-tr\",\"area_best\":\"corner-tr\",\"same_area\":1,\"liked\":1},"
        "{\"move\":3,\"phase\":\"opening\",\"played\":\"D4\",\"engine_best\":\"Q4\",\"engine_rank\":2,\"loss\":0.05,\"accuracy\":24,\"p_err_9d\":0.62,"
        "\"p_assisted\":0.8,\"counted\":1,\"decided\":0,\"area\":\"corner-bl\",\"area_best\":\"corner-br\",\"same_area\":0,\"found\":1},"
        "{\"move\":5,\"phase\":\"opening\",\"played\":\"K10\",\"engine_best\":\"C16\",\"engine_rank\":null,\"loss\":3.5,\"accuracy\":2,\"p_err_9d\":0.7,"
        "\"p_assisted\":null,\"counted\":0,\"decided\":0,\"area\":\"center\",\"area_best\":\"corner-tl\",\"same_area\":0,\"direction_error\":1,"
        "\"low_value_area\":1,\"forced_faced\":1,\"forced_error\":1,\"found\":0}],"
        "\"W\":["
        "{\"move\":2,\"phase\":\"opening\",\"played\":\"D16\",\"engine_best\":\"D16\",\"engine_rank\":0,\"loss\":-0.2,\"accuracy\":100,\"p_err_9d\":null,"
        "\"p_assisted\":0.2,\"counted\":1,\"decided\":0,\"area\":\"\",\"area_best\":\"\"},"
        "{\"move\":4,\"phase\":\"opening\",\"played\":\"Q4\",\"engine_best\":\"Q4\",\"engine_rank\":0,\"loss\":0,\"accuracy\":100,\"p_err_9d\":0.55,"
        "\"p_assisted\":0.9,\"counted\":1,\"decided\":1,\"area\":\"corner-br\",\"area_best\":\"corner-br\",\"same_area\":1}]},"
        // Black: seven moves in a row of which one is not high-quality, a mistake, then six high ones.
        "\"levels\":{\"B\":[[1,12],[3,12],[5,12],[7,12],[9,6],[11,12],[13,12],[15,3],[17,9],[19,9],[21,9],[23,9],[25,9],[27,9],[29,6],[31,6]],"
        "\"W\":[[2,12],[4,12],[6,-30],[8,12]]},"
        "\"board\":{\"size\":19,\"setup\":[],\"moves\":[[\"B\",\"Q16\"],[\"W\",\"D16\"],[\"B\",\"D4\"],[\"W\",\"Q4\"],[\"B\",\"K10\"],[\"W\",\"pass\"]],"
        "\"root\":\"\",\"good\":{\"0\":\"Q16 D4 Q4 D16 R16\",\"2\":\"Q4\"},\"own\":{\"1\":\""));
    for (i32 i = 0; i < 361; ++i) string_push_char(&s, i == 0 ? 'a' : i == 360 ? 'u' : i == 1 ? 'k' : 'p');   // -100, 0, 50 ... 100
    string_push(&s, SV("\"}},\"evals\":[[0,0.47,-0.3,1000,[[\"Q16\",600,0.47,-0.3,0.2],[\"D4\",250,0.46,-0.4,0.2],[\"pass\",1,0.01,-60,0]]],"
                       "[9,0.5,0,10,[]]]}"));
    return s;
}

static void test_review_parse(void) {
    String text = sample_review();
    GameReview r;
    String error = { 0 };
    CHECK(game_review_parse(string_sv(&text), &r, &error));
    CHECK(r.valid && r.size == 19 && r.turn_count == 7 && r.visits == 1000);
    CHECK_SV(string_sv(&r.grader), SV("TEST-1"));
    CHECK_SV(string_sv(&r.network), SV("net.bin.gz"));
    CHECK_SV(string_sv(&r.komi), SV("6.5"));
    // grades: a missing ± and a missing phase stay missing
    CHECK(r.grade[STONE_BLACK][REVIEW_OVERALL].valid && isnan(r.grade[STONE_BLACK][REVIEW_OVERALL].pm));
    CHECK_NEAR(r.grade[STONE_BLACK][REVIEW_OPENING].rank, 8.25, 1e-9);
    CHECK_NEAR(r.grade[STONE_BLACK][REVIEW_OPENING].pm, 0.9, 1e-9);
    CHECK(!r.grade[STONE_BLACK][REVIEW_MIDDLE].valid && !r.grade[STONE_WHITE][REVIEW_OVERALL].valid);
    const ReviewRow *row = &r.row[STONE_BLACK][REVIEW_OVERALL];
    CHECK(row->valid && row->moves == 3 && isnan(row->value[REVIEW_CRITICAL_TOP1]));
    CHECK_NEAR(row->value[REVIEW_TOP1], 0.5f, 1e-4f);
    CHECK_NEAR(row->value[REVIEW_MEAN_LOSS], 0.84f, 1e-4f);
    CHECK(!r.row[STONE_BLACK][REVIEW_END].valid && !r.row[STONE_WHITE][REVIEW_OVERALL].valid);
    // moves
    CHECK_EQ(r.moves[STONE_BLACK].len, 3);
    CHECK_EQ(r.moves[STONE_WHITE].len, 2);
    const ReviewMove *m1 = game_review_move(&r, 1), *m3 = game_review_move(&r, 3), *m5 = game_review_move(&r, 5), *m2 = game_review_move(&r, 2);
    CHECK(m1 && m3 && m5 && m2 && !game_review_move(&r, 6));
    if (m1 && m3 && m5 && m2) {
        CHECK(m1->color == STONE_BLACK && m2->color == STONE_WHITE && m1->phase == REVIEW_OPENING);
        CHECK(m1->played.x == 15 && m1->played.y == 3 && point_eq(m1->played, m1->best));   // Q16
        CHECK(m3->played.x == 3 && m3->played.y == 15 && m3->best.x == 15 && m3->best.y == 15);
        CHECK(m5->engine_rank == -1 && isnan(m5->engine_like) && isnan(m2->difficulty));
        CHECK(m1->area == REVIEW_CORNER_TR && m5->area == REVIEW_CENTER && m5->area_best == REVIEW_CORNER_TL && m2->area == REVIEW_AREA_NONE);
        // the pages' rules
        CHECK(review_move_best(m1) && review_move_best(m3) && !review_move_best(m5));   // first choice; 0.05 points lost
        CHECK(review_move_good(m1) && review_move_good(m3) && !review_move_good(m5));
        CHECK(!review_move_tough(m1) && review_move_tough(m3) && review_move_tough(m5) && !review_move_tough(m2));
        CHECK(m1->found == -1 && review_move_found(m3) && !review_move_found(m5));
        CHECK(review_move_liked(m1) && review_move_liked(m3) && !review_move_liked(m5));
    }
    // the board: ownership letters, good moves (four at most), KataGo's search
    CHECK(game_review_own(&r, 0) == NULL && game_review_own(&r, 7) == NULL);
    const i8 *own = game_review_own(&r, 1);
    CHECK(own != NULL);
    if (own) CHECK(own[0] == -100 && own[1] == 0 && own[2] == 50 && own[360] == 100);
    CHECK(r.turns[0].good_count == 4 && r.turns[0].good[0].x == 15 && r.turns[0].good[0].y == 3 && r.turns[2].good_count == 1 && r.turns[1].good_count == 0);
    CHECK(r.turns[0].has_eval && !r.turns[1].has_eval);   // (the search of a turn past the game's end is dropped)
    const NodeEval *e = &r.turns[0].eval;
    CHECK(e->valid && e->visits == 1000 && e->source == EVAL_KATAGO && e->top_count == 3);
    CHECK_NEAR(e->black_winrate, 0.47f, 1e-4f);
    CHECK_NEAR(e->black_score, -0.3f, 1e-4f);
    CHECK_NEAR(e->top_share[0], 0.6f, 1e-4f);
    CHECK(e->top[1].x == 3 && e->top[1].y == 15 && point_is_pass(e->top[2]));

    // highlights: no stretch of 5 clean moves here (review/highlights has them)
    ReviewHighlight h[8];
    CHECK_EQ(game_review_highlights(&r, STONE_BLACK, h, 8), 0);

    // engine-like spans: counted moves over 50 %
    ReviewSpan spans[4];
    CHECK_EQ(game_review_spans(&r, STONE_BLACK, spans, 4), 1);
    CHECK(spans[0].from == 1 && spans[0].to == 3);
    CHECK_EQ(game_review_spans(&r, STONE_WHITE, spans, 4), 1);
    CHECK(spans[0].from == 4 && spans[0].to == 4);

    ReviewShares s = game_review_shares(&r, STONE_BLACK);
    CHECK(s.scored == 3 && s.best == 2 && s.good == 2 && s.tough == 2 && s.found == 1);

    ReviewAreaStats a;
    game_review_area_stats(&r, STONE_BLACK, &a);
    CHECK(a.moves == 3 && a.direction_errors == 1 && a.local_errors == 0 && a.low_value_area == 1 && a.forced_faced == 1 && a.forced_errors == 1 && a.same_area == 1);
    CHECK(a.played[REVIEW_CORNER_TR] == 1 && a.played[REVIEW_CORNER_BL] == 1 && a.played[REVIEW_CENTER] == 1);
    CHECK(a.best[REVIEW_CORNER_TR] == 1 && a.best[REVIEW_CORNER_BR] == 1 && a.best[REVIEW_CORNER_TL] == 1 && a.agree[REVIEW_CORNER_TR] == 1 && a.agree[REVIEW_CORNER_BR] == 0);
    game_review_area_stats(&r, STONE_WHITE, &a);
    CHECK(a.moves == 1 && a.played[REVIEW_CORNER_BR] == 1);   // the move without an area is left out

    game_review_free(&r);
    CHECK(!r.valid && r.turns == NULL);
    string_free(&text);

    // not a review
    CHECK(!game_review_parse(SV("{\"version\":2}"), &r, &error));
    string_free(&error);
    CHECK(!game_review_parse(SV("{\"version\":1,\"board\":{\"size\":19,\"moves\":[]}}"), &r, &error));
    string_free(&error);
    CHECK(!game_review_parse(SV("not json"), &r, &error));
    string_free(&error);
}

// A blunder made again on the player's next move with the same best point is the same mistake.
static void test_review_repeats(void) {
    // White: 2 and 4 lose over 10 points with Q4 best; 6 loses 0.5 points but 40 % win rate, Q4 best again; 8 is a blunder
    // with another best point; 10 has Q4 best again after it. Black's 1 and 3: a small loss, then a blunder.
    StringView text = SV(
        "{\"version\":1,\"grader\":\"TEST-1\",\"visits\":1000,\"grades\":{},\"rows\":{},"
        "\"moves\":{\"B\":[{\"move\":1,\"phase\":\"opening\",\"played\":\"A1\",\"engine_best\":\"K10\",\"engine_rank\":3,\"loss\":1},{\"move\":3,\"phase\":\"opening\",\"played\":\"A2\",\"engine_best\":\"K10\",\"engine_rank\":3,\"loss\":12}],"
        "\"W\":[{\"move\":2,\"phase\":\"opening\",\"played\":\"D16\",\"engine_best\":\"Q4\",\"engine_rank\":3,\"loss\":12},{\"move\":4,\"phase\":\"opening\",\"played\":\"D4\",\"engine_best\":\"Q4\",\"engine_rank\":3,\"loss\":11},{\"move\":6,\"phase\":\"opening\",\"played\":\"C3\",\"engine_best\":\"Q4\",\"engine_rank\":3,\"loss\":0.5},{\"move\":8,\"phase\":\"opening\",\"played\":\"C5\",\"engine_best\":\"R4\",\"engine_rank\":3,\"loss\":12},{\"move\":10,\"phase\":\"opening\",\"played\":\"C7\",\"engine_best\":\"Q4\",\"engine_rank\":3,\"loss\":12}]},"
        "\"levels\":{},\"board\":{\"size\":19,\"setup\":[],\"moves\":[[\"B\",\"A1\"],[\"W\",\"D16\"],[\"B\",\"A2\"],[\"W\",\"D4\"],[\"B\",\"A3\"],"
        "[\"W\",\"C3\"],[\"B\",\"A4\"],[\"W\",\"C5\"],[\"B\",\"A5\"],[\"W\",\"C7\"]],\"root\":\"\",\"good\":{},\"own\":{}},"
        "\"evals\":[[5,0.2,-5,1000,[]],[6,0.6,3,1000,[]]]}");
    GameReview r;
    String error = { 0 };
    CHECK(game_review_parse(text, &r, &error));
    const ReviewMove *w2 = game_review_move(&r, 2), *w4 = game_review_move(&r, 4), *w6 = game_review_move(&r, 6), *w8 = game_review_move(&r, 8),
                     *w10 = game_review_move(&r, 10), *b1 = game_review_move(&r, 1), *b3 = game_review_move(&r, 3);
    CHECK(w2 && w4 && w6 && w8 && w10 && b1 && b3);
    if (w2 && w4 && w6 && w8 && w10 && b1 && b3) {
        CHECK(isnan(w2->wr_loss) && isnan(w8->wr_loss));   // no evaluation on one side of the move
        CHECK_NEAR(w6->wr_loss, 0.4, 1e-6);                // Black's win rate went from 20 % to 60 %
        CHECK(review_move_blunder(w2) && review_move_blunder(w4) && review_move_blunder(w6) && review_move_blunder(w8));
        CHECK(!review_move_blunder(b1) && review_move_blunder(b3));
        CHECK(w2->repeat_of == 0 && w2->repeat_count == 2);   // the first of the run stands for 4 and 6
        CHECK(w4->repeat_of == 2 && w6->repeat_of == 2 && w4->repeat_count == 0);
        CHECK(w8->repeat_of == 0 && w8->repeat_count == 0);   // another best point: a new mistake
        CHECK(w10->repeat_of == 0);                           // Q4 again, but not on the move after the run
        CHECK(b3->repeat_of == 0 && b1->repeat_count == 0);   // the move before was no blunder
    }
    game_review_free(&r);
}

static void test_review_highlights(void) {
    // Black, overall 8.0: moves 1-11 clean (six moves), 13 loses 3 points, 15-23 clean (five moves; 19 loses 2 points but is
    // KataGo's first choice). Move levels: 12, 12, 9 in the first stretch, 0, 3, 0, 3 in the second, 0 at move 13.
    // White: four clean moves, too few.
    String s = string_from(SV("{\"version\":1,\"grader\":\"TEST-1\",\"visits\":1000,\"grades\":{\"B\":{\"overall\":[8.0,1.0]},\"W\":{\"overall\":[8.0,1.0]}},"
                              "\"rows\":{},\"moves\":{\"B\":["));
    for (i32 i = 0; i < 12; ++i) {
        i32 move = 2 * i + 1;
        string_pushf(&s, "%s{\"move\":%d,\"phase\":\"opening\",\"played\":\"A%d\",\"engine_best\":\"B%d\",\"engine_rank\":%d,\"loss\":%s}", i ? "," : "", move,
                     i + 1, i + 1, move == 19 ? 0 : 2, move == 13 ? "3" : move == 19 ? "2" : "0.4");
    }
    string_push(&s, SV("],\"W\":["));
    for (i32 i = 0; i < 4; ++i) {
        string_pushf(&s, "%s{\"move\":%d,\"phase\":\"opening\",\"played\":\"C%d\",\"engine_best\":\"C%d\",\"engine_rank\":0,\"loss\":0}", i ? "," : "", 2 * i + 2, i + 1,
                     i + 1);
    }
    string_push(&s, SV("]},\"levels\":{\"B\":[[1,12],[3,12],[5,9],[13,0],[15,0],[17,3],[19,0],[23,3]],\"W\":[[2,12],[4,12],[6,12],[8,12]]},"
                       "\"board\":{\"size\":19,\"setup\":[],\"moves\":["));
    for (i32 t = 1; t <= 23; ++t) string_pushf(&s, "%s[\"%s\",\"%c%d\"]", t > 1 ? "," : "", t % 2 ? "B" : "W", t % 2 ? 'A' : 'C', (t + 1) / 2);
    string_push(&s, SV("],\"root\":\"\",\"good\":{},\"own\":{}},\"evals\":[]}"));
    GameReview r;
    String error = { 0 };
    CHECK(game_review_parse(string_sv(&s), &r, &error));
    ReviewHighlight h[4];
    // the game's level: 39 / 8; the first stretch 11, the second 1.5
    CHECK_EQ(game_review_highlights(&r, STONE_BLACK, h, 4), 1);
    CHECK(h[0].from == 1 && h[0].to == 11 && h[0].moves == 6 && h[0].good == 0);
    CHECK_NEAR(h[0].level, 8.0 + 0.5 * (11.0 - 39.0 / 8.0), 1e-9);   // the second stretch comes out at 6.31: under 7d
    CHECK_EQ(game_review_highlights(&r, STONE_WHITE, h, 4), 0);
    game_review_free(&r);
    // the same review with the grader's own stretches: their grades are the levels; shown from 7d up and only above the
    // player's overall grade (8.0): the second stretch, at 7.5, is not a highlight
    String g = { 0 };
    string_push(&g, sv_slice(string_sv(&s), 0, s.len - 1));
    string_push(&g, SV(",\"highlights\":{\"B\":[[1,11,9.25],[15,23,7.5]],\"W\":[]}}"));
    CHECK(game_review_parse(string_sv(&g), &r, &error));
    CHECK(r.graded_stretches);
    CHECK_EQ(game_review_highlights(&r, STONE_BLACK, h, 4), 1);
    CHECK(h[0].from == 1 && h[0].to == 11 && h[0].moves == 6 && h[0].good == 0);
    CHECK_NEAR(h[0].level, 9.25, 1e-9);
    CHECK_EQ(game_review_highlights(&r, STONE_WHITE, h, 4), 0);
    game_review_free(&r);
    string_free(&g);
    string_free(&s);
    string_free(&error);
}

static void check_rank(f64 rank, ReviewRankName name, const char *text) {
    char out[16];
    CHECK(review_rank_text(rank, out, sizeof(out)) == name);
    CHECK_SV(sv(out), sv(text));
}

static void test_review_round(void) {
    // plus a half, rounded down
    CHECK_NEAR(review_round(0.5, 0), 1.0, 1e-12);
    CHECK_NEAR(review_round(2.5, 0), 3.0, 1e-12);
    CHECK_NEAR(review_round(-2.5, 0), -2.0, 1e-12);
    CHECK_NEAR(review_round(100.0 * 0.285, 0), 28.0, 1e-12);   // the product is 28.499999999999996
    CHECK_NEAR(review_round(5.35 * 10.0, 0), 54.0, 1e-12);
    // the nearest decimal number, an exact half away from zero
    CHECK_NEAR(review_fixed(0.125, 2), 0.13, 1e-12);
    CHECK_NEAR(review_fixed(-0.125, 2), -0.13, 1e-12);
    CHECK_NEAR(review_fixed(0.25, 1), 0.3, 1e-12);
    CHECK_NEAR(review_fixed(2.5, 0), 3.0, 1e-12);
    CHECK_NEAR(review_fixed(1.005, 2), 1.0, 1e-12);     // stored just under the half
    CHECK_NEAR(review_fixed(70.05, 1), 70.0, 1e-12);    // likewise
    CHECK_NEAR(review_fixed(8.345, 2), 8.35, 1e-12);    // stored just over it
    CHECK_NEAR(review_fixed(59.2, 1), 59.2, 1e-12);
    CHECK(isnan(review_fixed((f64)NAN, 2)));
    CHECK(!signbit(review_fixed(-0.0, 2)));             // "0.00",
    CHECK(signbit(review_fixed(-0.004, 2)));            // "-0.00"
}

static void test_review_rank_text(void) {
    check_rank(7.6, REVIEW_RANK_PLAIN, "7.6d");
    check_rank(1.0, REVIEW_RANK_PLAIN, "1.0d");
    check_rank(0.0, REVIEW_RANK_PLAIN, "1.0k");
    check_rank(-1.4, REVIEW_RANK_PLAIN, "2.4k");
    check_rank(-14.0, REVIEW_RANK_PLAIN, "15.0k");
    check_rank(0.7, REVIEW_RANK_PLAIN, "1d");   // between 1k and 1d: the nearer
    check_rank(0.3, REVIEW_RANK_PLAIN, "1k");
    check_rank(5.35, REVIEW_RANK_PLAIN, "5.4d");   // a half rounds up, as on the tool's pages
    check_rank(8.45, REVIEW_RANK_PLAIN, "8.5d");
    check_rank(9.94, REVIEW_RANK_PLAIN, "9.9d");
    check_rank(9.96, REVIEW_RANK_PLAIN, "10.0");   // above 9d: the number alone, never "10.0d"
    check_rank(10.23, REVIEW_RANK_PLAIN, "10.2");
    check_rank(10.5, REVIEW_RANK_PLAIN, "10.5");
    check_rank(11.7, REVIEW_RANK_PLAIN, "11.7");
    check_rank(11.94, REVIEW_RANK_PLAIN, "11.9");
    check_rank(11.95, REVIEW_RANK_AI, "12.0");   // KataGo's own level
    check_rank(12.0, REVIEW_RANK_AI, "12.0");
}

static GameNode *play(GameTree *t, Stone c, i8 x, i8 y) {
    CHECK(game_tree_play(t, (Move){ c, { x, y } }) == MOVE_OK);
    return t->current;
}

// The game a review belongs to: its key follows the moves, the komi and the rules; the SGF holds the line.
// The tool's analysis of the sample game (raw.jsonl.gz): seven positions searched, six answered by the human SL network.
static String sample_raw(void) {
    String rec = string_from(SV(
        "{\"file\":\"game.sgf\",\"path\":\"C:/somewhere/game.sgf\",\"size\":19,\"root\":{\"PB\":\"A\",\"PW\":\"B\",\"KM\":\"6.5\"},"
        "\"moves\":[[\"B\",\"Q16\"],[\"W\",\"D16\"],[\"B\",\"D4\"],[\"W\",\"Q4\"],[\"B\",\"K10\"],[\"W\",\"pass\"]],\"setup\":[],"
        "\"profiles\":[\"rank_1d\",\"rank_9d\"],\"visits\":1000,\"turns\":[0,1,2,3,4,5],\"human\":{"));
    for (i32 t = 0; t < 6; ++t) string_pushf(&rec, "%s\"%d\":[[[72,0.5],[60,0.25]],[[72,0.75]]]", t ? "," : "", t);
    string_push(&rec, SV("},\"engine\":{"));
    for (i32 t = 0; t < 7; ++t) {
        string_pushf(&rec, "%s\"%d\":{\"ownership\":[", t ? "," : "", t);
        // -100, then the halves (5, 15, -5, 25: a letter is a step of 10, halves go to the even step), 50 ... 100
        static const i32 FIRST[5] = { -100, 5, 15, -5, 25 };
        for (i32 i = 0; i < 361; ++i) string_pushf(&rec, "%s%d", i ? "," : "", i < 5 ? FIRST[i] : i == 360 ? 100 : 50);
        string_push(&rec, SV("],\"root\":{\"winrate\":0.47,\"scoreLead\":-0.3,\"visits\":1000},\"moves\":["));
        if (t == 0) {   // not in KataGo's order: "order" says which is best
            string_push(&rec, SV("{\"move\":\"Q4\",\"order\":3,\"visits\":100},{\"move\":\"Q16\",\"order\":0,\"visits\":600},"
                                 "{\"move\":\"pass\",\"order\":2,\"visits\":130},{\"move\":\"D4\",\"order\":1,\"visits\":250}"));
        } else {
            string_push(&rec, SV("{\"move\":\"C3\",\"order\":0,\"visits\":900}"));
        }
        string_push(&rec, SV("]}"));
    }
    string_push(&rec, SV("},\"candidates\":{}}\n"));
    String gz = { 0 };
    gzip_compress(string_sv(&rec), &gz);
    string_free(&rec);
    return gz;
}

static bool sample_line(GameTree *t, GameNode **line, GameNode **turns, isize cap, isize *turn_count, u64 *key) {
    return game_review_line(t, line, game_tree_active_line(t, line, cap), turns, cap, turn_count, key);
}

// The review kept in the game file: what Deep Analysis writes into the SGF and reads back.
static void test_review_game_file(void) {
    enum { N = 64 };
    GameNode *line[N], *turns[N];
    isize turn_count = 0;
    u64 key = 0;
    SgfError se;
    String review = sample_review(), raw = sample_raw(), error = { 0 };
    GameTree *t = sgf_parse(SV("(;GM[1]FF[4]SZ[19]KM[6.5]PB[A]PW[B];B[pd];W[dd];B[dp];W[pp];B[jj];W[])"), &se);
    CHECK(t != NULL);
    if (!t) return;
    CHECK(sample_line(t, line, turns, N, &turn_count, &key) && turn_count == 7);
    GameReview r, file;
    CHECK(!game_review_read(turns, turn_count, key, &r, &error) && error.len == 0);   // no review yet
    // not this game: nothing is put on it
    CHECK(!game_review_store(t, turns, turn_count - 1, key, string_sv(&review), string_sv(&raw), &error) && error.len > 0);
    CHECK(!game_review_store(t, turns, turn_count, key, string_sv(&review), SV("not gzip"), &error));
    CHECK(game_node_prop(t->root, SV("CGD")).len == 0 && game_node_prop(turns[1], SV("CGA")).len == 0);
    string_clear(&error);
    CHECK(game_review_store(t, turns, turn_count, key, string_sv(&review), string_sv(&raw), &error));
    CHECK_SV(game_node_prop(t->root, SV("CGV")), SV("1"));
    CHECK(game_node_prop(t->root, SV("CGD")).len > 0 && game_node_prop(turns[1], SV("CGM")).len > 0 && game_node_prop(turns[6], SV("CGM")).len == 0);
    const SgfProperty *a0 = game_node_find_prop(turns[0], SV("CGA")), *a6 = game_node_find_prop(turns[6], SV("CGA"));
    CHECK(a0 && a0->value_count == 2 && a6 && a6->value_count == 1);   // the last position is searched, not answered

    // read back: the whole-game part is the tool's, the positions come from the analysis
    CHECK(game_review_parse(string_sv(&review), &file, &error));
    CHECK(game_review_read(turns, turn_count, key, &r, &error));
    CHECK(r.valid && r.size == 19 && r.turn_count == 7 && r.visits == 1000);
    CHECK_SV(string_sv(&r.grader), SV("TEST-1"));
    CHECK_SV(string_sv(&r.network), SV("net.bin.gz"));
    CHECK_SV(string_sv(&r.komi), SV("6.5"));
    CHECK(memcmp(r.grade, file.grade, sizeof(r.grade)) == 0);
    CHECK_NEAR(r.row[STONE_BLACK][REVIEW_OVERALL].value[REVIEW_MEAN_LOSS], 0.84f, 1e-4f);
    CHECK(r.moves[STONE_BLACK].len == 3 && r.moves[STONE_WHITE].len == 2 && r.levels[STONE_BLACK].len == file.levels[STONE_BLACK].len);
    const ReviewMove *m5 = game_review_move(&r, 5);
    CHECK(m5 && m5->color == STONE_BLACK && m5->engine_rank == -1 && m5->area == REVIEW_CENTER && m5->found == 0 && m5->forced_error);
    const i8 *own = game_review_own(&r, 0);
    CHECK(own != NULL);
    if (own) CHECK(own[0] == -100 && own[1] == 0 && own[2] == 20 && own[3] == 0 && own[4] == 20 && own[5] == 50 && own[360] == 100);
    CHECK(game_review_own(&r, 6) != NULL);
    // good: 20 %+ of the best move's visits, not the best one, not a pass
    CHECK(r.turns[0].good_count == 1 && r.turns[0].good[0].x == 3 && r.turns[0].good[0].y == 15 && r.turns[1].good_count == 0);
    const NodeEval *e = &r.turns[0].eval;
    CHECK(r.turns[0].has_eval && r.turns[6].has_eval && e->valid && e->visits == 1000 && e->source == EVAL_KATAGO && e->top_count == 4);
    CHECK_NEAR(e->black_winrate, 0.47f, 1e-4f);
    CHECK_NEAR(e->top_share[1], 0.25f, 1e-4f);
    CHECK(e->top[0].x == 15 && e->top[0].y == 3 && e->top[1].x == 3 && e->top[1].y == 15 && point_is_pass(e->top[2]));   // by "order"
    GameReview other;
    CHECK(!game_review_read(turns, turn_count, key + 1, &other, &error));   // the review of another line
    // what the human SL network said about the moves played (the rank estimate is read off this): move 1
    // (Q16 = point 72) has both profiles' answers, move 2 (D16 = point 60) one only, the others none
    const char *const asked[2] = { "rank_1d", "rank_9d" }, *const others[2] = { "rank_1d", "rank_8d" };
    f32 p[7 * 2] = { 0 };
    bool answered[7];
    CHECK(game_review_human_played(turns, turn_count, key, asked, 2, p, answered));
    CHECK(answered[1] && !answered[0] && !answered[2] && !answered[3] && !answered[6]);
    CHECK_NEAR(p[1 * 2 + 0], 0.5f, 1e-6f);
    CHECK_NEAR(p[1 * 2 + 1], 0.75f, 1e-6f);
    CHECK(!game_review_human_played(turns, turn_count, key, others, 2, p, answered));      // not the profiles asked for
    CHECK(!game_review_human_played(turns, turn_count, key, asked, 1, p, answered));       // nor their number
    CHECK(!game_review_human_played(turns, turn_count, key + 1, asked, 2, p, answered));   // the review of another line
    game_review_free(&r);

    // the game's file holds all of it, and nothing of the folder the tool worked in
    String sgf = sgf_write(t);
    CHECK(sv_find(string_sv(&sgf), SV("CGV[1]")) > 0 && sv_find(string_sv(&sgf), SV("CGA[")) > 0 && sv_find(string_sv(&sgf), SV("somewhere")) < 0);
    GameTree *u = sgf_parse(string_sv(&sgf), &se);
    CHECK(u != NULL);
    if (u) {
        GameNode *uline[N], *uturns[N];
        isize ucount = 0;
        u64 ukey = 0;
        CHECK(sample_line(u, uline, uturns, N, &ucount, &ukey) && ukey == key);
        CHECK(game_review_read(uturns, ucount, ukey, &r, &error));
        own = game_review_own(&r, 3);
        CHECK(r.valid && r.moves[STONE_BLACK].len == 3 && own && own[2] == 20 && r.turns[0].good_count == 1);
        CHECK_NEAR(r.grade[STONE_BLACK][REVIEW_OPENING].rank, 8.25, 1e-9);
        game_review_free(&r);
        // the analysis as the tool reads it, to grade the game again
        String back = { 0 }, text = { 0 };
        i32 visits = 0;
        CHECK(game_review_raw(uturns, ucount, ukey, &back, &visits) && visits == 1000);
        CHECK(gzip_decompress(string_sv(&back), &text));
        CHECK(sv_find(string_sv(&text), SV("\"path\":\"game.sgf\"")) > 0 && sv_find(string_sv(&text), SV("[\"B\",\"K10\"],[\"W\",\"pass\"]]")) > 0);
        CHECK(sv_find(string_sv(&text), SV("\"turns\":[0,1,2,3,4,5],\"human\":{\"0\":[[[72,0.5]")) > 0);
        CHECK(sv_find(string_sv(&text), SV("\"engine\":{\"0\":{\"ownership\":[-100,5,15,-5,25,50")) > 0);
        CHECK(sv_find(string_sv(&text), SV("\"network\":\"net.bin.gz\"")) > 0);
        // graded again from it by a tool that names another network: the analysis keeps its own
        String again = sample_review();
        isize at = sv_find(string_sv(&again), SV("net.bin.gz"));
        CHECK(at > 0);
        if (at > 0) memcpy(again.data + at, "new", 3);
        CHECK(game_review_store(u, uturns, ucount, ukey, string_sv(&again), string_sv(&back), &error));
        CHECK(game_review_read(uturns, ucount, ukey, &r, &error));
        CHECK_SV(string_sv(&r.network), SV("net.bin.gz"));
        game_review_free(&r);
        // numbers copied to another move by an edit are not that move's
        game_node_set_prop(u, uturns[5], SV("CGM"), game_node_prop(uturns[3], SV("CGM")));
        CHECK(game_review_read(uturns, ucount, ukey, &r, &error) && r.moves[STONE_BLACK].len == 2 && !game_review_move(&r, 5));
        game_review_free(&r);
        // the game ends in a pass, which the tool does not read: the position after it need not be in the file
        game_node_remove_prop(u, uturns[6], SV("CGA"));
        String short_back = { 0 };
        CHECK(game_review_raw(uturns, ucount, ukey, &short_back, &visits) && visits == 1000);
        string_free(&short_back);
        // a position without its analysis: the report still reads, the game cannot be graded again from the file
        game_node_remove_prop(u, uturns[2], SV("CGA"));
        string_clear(&back);
        CHECK(!game_review_raw(uturns, ucount, ukey, &back, &visits));
        CHECK(game_review_read(uturns, ucount, ukey, &r, &error) && game_review_own(&r, 2) == NULL && game_review_own(&r, 1) != NULL);
        game_review_free(&r);
        game_review_clear(u);
        CHECK(!game_review_read(uturns, ucount, ukey, &r, &error));
        String cleared = sgf_write(u);
        CHECK(sv_find(string_sv(&cleared), SV("CG")) < 0);
        string_free(&cleared);
        string_free(&again);
        string_free(&back);
        string_free(&text);
        game_tree_free(u);
    }
    game_review_free(&file);
    string_free(&sgf);
    string_free(&review);
    string_free(&raw);
    string_free(&error);
    game_tree_free(t);
}

static void test_review_line(void) {
    enum { N = 64 };
    GameNode *line[N], *turns[N];
    isize turn_count = 0;
    u64 key = 0, key2 = 0;
    GameTree *t = game_tree_new(19, 19, 6.5);
    CHECK(!game_review_line(t, line, game_tree_active_line(t, line, N), turns, N, &turn_count, &key));   // no moves
    play(t, STONE_BLACK, 15, 3);
    play(t, STONE_WHITE, 3, 15);
    GameNode *third = play(t, STONE_BLACK, 3, 3);
    CHECK(game_review_line(t, line, game_tree_active_line(t, line, N), turns, N, &turn_count, &key));
    CHECK(turn_count == 4 && turns[0] == t->root && turns[3] == third && key != 0);
    CHECK(!game_review_line(t, line, game_tree_active_line(t, line, N), turns, 3, &turn_count, &key2));   // more moves than there is room for

    String sgf = game_review_sgf(t, turns, 4);
    CHECK(sv_find(string_sv(&sgf), SV("SZ[19]KM[6.5]")) >= 0 && sv_find(string_sv(&sgf), SV(";B[pd];W[dp];B[dd])")) >= 0);
    string_free(&sgf);

    // the same moves: the same key; one more move, another komi: other keys
    GameTree *same = game_tree_new(19, 19, 6.5);
    play(same, STONE_BLACK, 15, 3);
    play(same, STONE_WHITE, 3, 15);
    play(same, STONE_BLACK, 3, 3);
    CHECK(game_review_line(same, line, game_tree_active_line(same, line, N), turns, N, &turn_count, &key2) && key2 == key);
    play(same, STONE_WHITE, 15, 15);
    CHECK(game_review_line(same, line, game_tree_active_line(same, line, N), turns, N, &turn_count, &key2) && key2 != key && turn_count == 5);
    game_tree_free(same);
    GameTree *komi = game_tree_new(19, 19, 7.5);
    play(komi, STONE_BLACK, 15, 3);
    play(komi, STONE_WHITE, 3, 15);
    play(komi, STONE_BLACK, 3, 3);
    CHECK(game_review_line(komi, line, game_tree_active_line(komi, line, N), turns, N, &turn_count, &key2) && key2 != key);
    game_tree_free(komi);
    game_tree_free(t);

    // other board sizes are not reviewed
    GameTree *small = game_tree_new(13, 13, 6.5);
    play(small, STONE_BLACK, 3, 3);
    play(small, STONE_WHITE, 9, 9);
    CHECK(!game_review_line(small, line, game_tree_active_line(small, line, N), turns, N, &turn_count, &key2));
    game_tree_free(small);
}

void register_review_tests(void) {
    test_register("review/parse", test_review_parse);
    test_register("review/rank_text", test_review_rank_text);
    test_register("review/round", test_review_round);
    test_register("review/repeats", test_review_repeats);
    test_register("review/highlights", test_review_highlights);
    test_register("review/line", test_review_line);
    test_register("review/game_file", test_review_game_file);
}
