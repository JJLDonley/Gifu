// move_sound.h - which sound a change of the board makes.
//
// Pure (no raylib): board_view.c feeds it every frame's board, as it feeds stone_anim.c. One stone
// more is a move: its sound is the stone's, or the capture's when stones left the board with it.
// Anything else is silent: going back, a jump (opening a file, ten moves on), another board size,
// stones set or taken away while editing.
#pragma once

#include "core/board.h"

typedef enum MoveSound { MOVE_SOUND_NONE, MOVE_SOUND_STONE, MOVE_SOUND_CAPTURE } MoveSound;

typedef struct MoveSoundState {
    u8 prev_cells[BOARD_MAX_POINTS];   // the board seen last frame
    i32 prev_width, prev_height;       // 0: no board seen yet
    Board scratch;                     // the board seen last, with the new stone played on it
} MoveSoundState;

MoveSound move_sound_update(MoveSoundState *state, const Board *board);

// Which of a sound's `count` recordings to play after `last` (-1: none yet): never the same one
// again when there are several. `random` is any number.
i32 move_sound_pick(i32 count, i32 last, u32 random);
