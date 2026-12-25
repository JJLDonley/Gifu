#include "test.h"

#include "ui/move_sound.h"
#include "ui/stone_anim.h"

#include <math.h>
#include <stdlib.h>

// A move sounds like a stone, a move that captures like a capture, and nothing else sounds.
static void test_move_sound_moves(void) {
    MoveSoundState *s = calloc(1, sizeof(MoveSoundState));
    Board b;
    board_init(&b, 9, 9);
    CHECK_EQ(move_sound_update(s, &b), MOVE_SOUND_NONE);   // the first board seen: silent
    CHECK_EQ(move_sound_update(s, &b), MOVE_SOUND_NONE);   // nothing changed
    BoardRules rules = { 0 };
    CHECK_EQ(board_play(&b, (Move){ STONE_BLACK, { 0, 0 } }, rules), MOVE_OK);
    CHECK_EQ(move_sound_update(s, &b), MOVE_SOUND_STONE);
    CHECK_EQ(move_sound_update(s, &b), MOVE_SOUND_NONE);   // once, not every frame
    CHECK_EQ(board_play(&b, (Move){ STONE_WHITE, { 1, 0 } }, rules), MOVE_OK);
    CHECK_EQ(move_sound_update(s, &b), MOVE_SOUND_STONE);
    Board before_capture = b;
    CHECK_EQ(board_play(&b, (Move){ STONE_WHITE, { 0, 1 } }, rules), MOVE_OK);   // takes the corner stone
    CHECK_EQ(board_at(&b, (Point){ 0, 0 }), STONE_EMPTY);
    CHECK_EQ(move_sound_update(s, &b), MOVE_SOUND_CAPTURE);
    // Going back (the captured stone returns, the capturing one leaves): silent.
    CHECK_EQ(move_sound_update(s, &before_capture), MOVE_SOUND_NONE);
    // A pass changes nothing: silent.
    CHECK_EQ(move_sound_update(s, &before_capture), MOVE_SOUND_NONE);
    free(s);
}

static void test_move_sound_jumps(void) {
    MoveSoundState *s = calloc(1, sizeof(MoveSoundState));
    Board b;
    board_init(&b, 19, 19);
    CHECK_EQ(move_sound_update(s, &b), MOVE_SOUND_NONE);
    // Several stones at once (a file opened, ten moves on): silent.
    board_set(&b, (Point){ 3, 3 }, STONE_BLACK);
    board_set(&b, (Point){ 15, 15 }, STONE_WHITE);
    board_set(&b, (Point){ 3, 15 }, STONE_BLACK);
    CHECK_EQ(move_sound_update(s, &b), MOVE_SOUND_NONE);
    // A stone that only leaves (an edit, a step back): silent.
    board_set(&b, (Point){ 3, 3 }, STONE_EMPTY);
    CHECK_EQ(move_sound_update(s, &b), MOVE_SOUND_NONE);
    // A stone that changes colour: silent.
    board_set(&b, (Point){ 15, 15 }, STONE_BLACK);
    CHECK_EQ(move_sound_update(s, &b), MOVE_SOUND_NONE);
    // A stone placed while one of its own colour leaves (a stone dragged to another point): silent.
    board_set(&b, (Point){ 3, 15 }, STONE_EMPTY);
    board_set(&b, (Point){ 4, 15 }, STONE_BLACK);
    CHECK_EQ(move_sound_update(s, &b), MOVE_SOUND_NONE);
    // One stone set down: it sounds.
    board_set(&b, (Point){ 9, 9 }, STONE_WHITE);
    CHECK_EQ(move_sound_update(s, &b), MOVE_SOUND_STONE);
    // Another board size: silent, also when it holds one stone.
    Board small;
    board_init(&small, 9, 9);
    board_set(&small, (Point){ 4, 4 }, STONE_BLACK);
    CHECK_EQ(move_sound_update(s, &small), MOVE_SOUND_NONE);
    free(s);
}

// One of several sounds is never played twice in a row; a single one always is.
static void test_move_sound_pick(void) {
    CHECK_EQ(move_sound_pick(0, -1, 7), 0);
    CHECK_EQ(move_sound_pick(1, 0, 7), 0);
    bool seen[5] = { 0 };
    i32 last = -1;
    u32 random = 12345;
    for (i32 k = 0; k < 200; ++k) {
        random = random * 1664525u + 1013904223u;
        i32 pick = move_sound_pick(5, last, random >> 8);
        CHECK(pick >= 0 && pick < 5);
        CHECK(pick != last);
        seen[pick] = true;
        last = pick;
    }
    for (i32 i = 0; i < 5; ++i) CHECK(seen[i]);
}

// Stones off their points: a little, the same every time, and not all the same way.
static void test_stone_offset(void) {
    f32 min_x = 1, max_x = -1, min_y = 1, max_y = -1;
    for (i32 i = 0; i < 361; ++i) {
        for (Stone c = STONE_BLACK; c <= STONE_WHITE; ++c) {
            StoneOffset o = stone_offset(i, c), again = stone_offset(i, c);
            CHECK(o.x == again.x && o.y == again.y);
            CHECK(fabsf(o.x) <= STONE_OFFSET_MAX && fabsf(o.y) <= STONE_OFFSET_MAX);
            min_x = fminf(min_x, o.x), max_x = fmaxf(max_x, o.x), min_y = fminf(min_y, o.y), max_y = fmaxf(max_y, o.y);
        }
    }
    CHECK(min_x < -STONE_OFFSET_MAX * 0.8f && max_x > STONE_OFFSET_MAX * 0.8f);
    CHECK(min_y < -STONE_OFFSET_MAX * 0.8f && max_y > STONE_OFFSET_MAX * 0.8f);
}

void register_move_sound_tests(void) {
    test_register("move_sound/moves", test_move_sound_moves);
    test_register("move_sound/jumps", test_move_sound_jumps);
    test_register("move_sound/pick", test_move_sound_pick);
    test_register("move_sound/stone_offset", test_stone_offset);
}
