// window_link.h - a pop-up of the app as a window of its own, in a process of its own.
//
// The main app starts `gifu --window NAME`: the same program, showing one of its pop-ups (WindowKind) as
// the whole of a window and nothing else, so that it can stand anywhere on the screen, beside the app or on
// another monitor. The two talk in lines over the window's stdin and stdout.
//
// The window is a view. Its process is view only (os_set_view_only): it starts no engine and no other
// program, writes no file and saves no settings. It has a copy of the settings (and, where it shows the
// game, of the game), sent by the app, and asks the app for everything that changes something:
//
//   app -> window (stdin)                      window -> app (stdout, each line starts "@gifu ")
//     config N BASE64   the settings' text       ready              reading; the app sends from here on
//                                                shown              its window is on the screen
//     keymap BASE64     the changed keys         set N KEY = VALUE  a setting changed in the window
//     game BASE64       the game as SGF          run COMMAND        run a command (window_command_allowed)
//     at PATH           the current move         call NAME ARGS     what a button of the pop-up does (window_link.c)
//     state ...         what the app is doing    goto PATH          go to that move
//     line KIND TIME BASE64 BASE64   a console line (its source, its text)
//     quit              close
//
// N: the window numbers its changes, and the app sends with the settings the number of the last one it has
// applied. The window takes only settings that have all its changes in them, so what is typed in the window
// while older settings are on their way is not undone.
// PATH: the child numbers from the root to a node, "0.0.1"; "-" is the root. The window closes when the
// app says quit or goes away; the app notices when the window is closed.
#pragma once

#include "base/str.h"
#include "core/game_tree.h"

typedef struct App App;

// A pop-up that can be a window of its own.
typedef struct WindowKind {
    const char *name;                 // gifu --window NAME
    const char *title_key, *title;    // the window's title: its i18n key, and the English
    i32 width, height;                // the window at 100 %
    bool game;                        // it shows the game: the app sends it the game and the current move
    bool console;                     // it shows the console: the app sends it the console's lines
} WindowKind;
const WindowKind *window_kind_find(StringView name);   // NULL: no such pop-up

// What the app is doing, as the window shows it (progress lines, the Analyze game button).
typedef struct WindowState {
    bool analysing;          // a game analysis or a game review runs
    i64 done, total;         // its positions
    bool reviewing;          // it is a game review
    i32 review_stage;        // ReviewStage
    f64 review_seconds;
    bool review_profiling;
    bool ranking;            // a rank estimate runs
    i32 rank_done, rank_total;
    bool can_analyze;        // Analyze game can be pressed
    bool engine_pending;     // engine settings changed: Apply restarts the engine
} WindowState;

// ---- The lines (pure) ---------------------------------------------------------------------------------
void window_path_write(const GameNode *node, String *out);
GameNode *window_path_find(const GameTree *tree, StringView path);   // NULL: no such node
void window_state_write(const WindowState *state, String *out);
NODISCARD bool window_state_parse(StringView text, WindowState *out);
bool window_command_allowed(StringView id);    // the commands a window may ask the app to run
// The changes made in a window: `before` and `now` are the settings' text (config_write_all); appends a
// "key = value" line for each setting that differs.
void window_settings_changed(StringView before, StringView now, String *out);

// ---- The main app -------------------------------------------------------------------------------------
NODISCARD bool app_window_show(App *app, StringView name);   // opens that pop-up as a window; false: it cannot (see the status line)
void app_window_close(App *app, StringView name);
bool app_window_open(const App *app, StringView name);
void window_host_update(App *app);             // every frame
void window_host_stop(App *app);               // closes every window

// ---- The window's process -----------------------------------------------------------------------------
// First thing in the process: the app's lines are read from now on (on a thread), and the app is told.
void window_client_begin(void);
void window_client_shown(void);                // its window is open: the app knows the pop-up is on the screen
void window_client_attach(App *app);           // after the app's commands are registered
void window_client_update(App *app);           // every frame: applies what the app sent
void window_client_goto(App *app, const GameNode *node);
// What a button of the pop-up does in the app: in a window's process the app is asked to do it (true: asked,
// the caller does nothing itself); false in the app, which does it.
bool window_client_call(App *app, const char *name, StringView args);
void window_client_keymap(App *app, StringView changed);   // (app.c) the changed keys the app sent
