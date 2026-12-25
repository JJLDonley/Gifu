// sound.h - the sounds of the board: a stone placed, stones captured.
//
// A sound set is a folder of assets/sounds: stone1.mp3, stone2.mp3, ... and capture1.mp3, ...
// (as many of each as it has, up to UI_SOUND_VARIANTS; one of them is played, never the same
// one twice in a row). The set is Settings -> Board (sound.set; "none" is silence).
//
// The sound device is opened and a set's files are read when the first sound is due, so a
// Gifu with sounds off, a pop-up's own window and a computer without a sound device never
// open one. A device that cannot be had is tried once: Gifu is then silent.
#pragma once

#include "base/str.h"
#include "ui/move_sound.h"

#include <raylib.h>

enum { UI_SOUND_VARIANTS = 8 };

typedef struct UiSoundList {
    Sound sounds[UI_SOUND_VARIANTS];
    i32 count;
    i32 last;   // the one played last
} UiSoundList;

typedef struct UiSounds {
    bool device_tried, device_ready;
    String set;   // the set that is loaded ("" = none)
    UiSoundList stone, capture;
    u32 random;
} UiSounds;

struct Ui;
// The board of this frame: plays what the change from the last frame's board sounds like.
void ui_sound_board(struct Ui *ui, const Board *board);
void ui_sound_shutdown(struct Ui *ui);
