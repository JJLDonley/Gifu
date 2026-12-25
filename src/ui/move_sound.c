#include "ui/move_sound.h"

#include <string.h>

MoveSound move_sound_update(MoveSoundState *s, const Board *board) {
    i32 n = board->width * board->height;
    bool same_board = board->width == s->prev_width && board->height == s->prev_height;
    i32 placed = 0, placed_at = -1, removed = 0;
    for (i32 i = 0; same_board && i < n; ++i) {
        u8 before = s->prev_cells[i], after = board->cells[i];
        if (before == after) continue;
        if (before == STONE_EMPTY) placed++, placed_at = i;
        else if (after == STONE_EMPTY) removed++;
        else placed = 2;   // a stone that changed colour: no move does that
    }
    MoveSound sound = MOVE_SOUND_NONE;
    if (same_board && placed == 1) {
        // A move, if playing that stone on the board seen last gives this board. (Stepping back over a
        // capture also adds one stone and takes others away: it is not one.)
        Board *was = &s->scratch;
        board_init(was, board->width, board->height);
        memcpy(was->cells, s->prev_cells, (usize)n);
        Move move = { (Stone)board->cells[placed_at], board_point(board, placed_at) };
        if (board_play(was, move, (BoardRules){ 0 }) == MOVE_OK && memcmp(was->cells, board->cells, (usize)n) == 0) {
            sound = removed > 0 ? MOVE_SOUND_CAPTURE : MOVE_SOUND_STONE;
        }
    }
    memcpy(s->prev_cells, board->cells, (usize)n);
    s->prev_width = board->width;
    s->prev_height = board->height;
    return sound;
}

i32 move_sound_pick(i32 count, i32 last, u32 random) {
    if (count <= 1) return 0;
    if (last < 0 || last >= count) return (i32)(random % (u32)count);
    i32 pick = (i32)(random % (u32)(count - 1));   // one of the others
    return pick >= last ? pick + 1 : pick;
}
