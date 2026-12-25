// window_link.h - a window of the app in a process of its own.
//
// The main app starts `gifu --window report`: the same program, showing one of its windows (the Deep
// report) and nothing else. The two talk in lines over the window's stdin and stdout.
//
// The window is a view. Its process is view only (os_set_view_only): it starts no engine and no other
// program, writes no file and saves no settings. It has a copy of the game and of the settings, sent by
// the app, and asks the app for everything that changes something:
//
//   app -> window (stdin)                    window -> app (stdout, each line starts "@gifu ")
//     config BASE64    the settings' text      ready            reading; the app sends from here on
//     game BASE64      the game as SGF         goto PATH        go to that move
//     at PATH          the current move        run COMMAND      run a command (window_command_allowed)
//     state ...        what the app is doing   set KEY = VALUE  change a setting (window_setting_allowed)
//     quit             close
//
// PATH: the child numbers from the root to a node, "0.0.1"; "-" is the root. The window closes when the
// app says quit or goes away; the app notices when the window is closed.
#pragma once

#include "base/str.h"
#include "core/game_tree.h"

typedef struct App App;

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
} WindowState;

// ---- The lines (pure) ---------------------------------------------------------------------------------
void window_path_write(const GameNode *node, String *out);
GameNode *window_path_find(const GameTree *tree, StringView path);   // NULL: no such node
void window_state_write(const WindowState *state, String *out);
NODISCARD bool window_state_parse(StringView text, WindowState *out);
bool window_command_allowed(StringView id);    // the commands a window may ask the app to run
bool window_setting_allowed(StringView key);   // the settings a window may change
// The window's own changes to its settings: `before` and `now` are the settings' text (config_write_text);
// appends a "key = value" line for each changed setting a window may change.
void window_settings_changed(StringView before, StringView now, String *out);

// ---- The main app -------------------------------------------------------------------------------------
void app_report_window_toggle(App *app);       // opens the Deep report in its own window, or closes it
bool app_report_window_open(const App *app);
void window_host_update(App *app);             // every frame
void window_host_stop(App *app);

// ---- The window's process -----------------------------------------------------------------------------
// First thing in the process: the app's lines are read from now on (on a thread), and the app is told.
void window_client_begin(void);
void window_client_attach(App *app);           // after the app's commands are registered
void window_client_update(App *app);           // every frame: applies what the app sent
void window_client_goto(App *app, const GameNode *node);
