// sgf_analysis.h - engine analysis stored by other Go programs, so their
// analysed games show graphs / reports here. Read only: Gifu writes its own
// properties (CGE, CGL, CGR, and the game review's CGV, CGD, CGM, CGA).
//
//   LZ[] (Lizzie, LizzieYzy):
//     "<engine> <win% of the player who just moved> <visits> <score, side to move> <stdev>\n"
//     "move D4 visits 500 winrate 5404 prior 0 scoreMean 0.50 pv D4 ... info move ..."
//     (move winrates are side to move, x100 integers)
//   KT[] (KaTrain): three values, each base64(gzip(...)): ownership and policy as
//     half floats (empty here), then JSON {"moves": {...}, "root": {...}, "completed": true}
//     with Black's winrate / scoreLead.
// We only keep a summary (NodeEval: winrate, score, visits, top 3 moves).
#pragma once

#include "core/game_tree.h"

bool lz_parse(StringView text, Stone to_play, i32 width, i32 height, NodeEval *out);
bool kt_parse(const StringView *values, i32 count, i32 width, i32 height, NodeEval *out);
