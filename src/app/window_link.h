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
//     updates ...       the releases and an update's progress (WindowKind.updates)
//     ui ...            what the app's interface is doing (WindowKind.ui)
//     tell ...          a word for the pop-up, once ("tab 3": go to that tab)
//     profile ...       the user's profile, when it was built anew (WindowKind.profile)
//     building ...      whether there is a profile, and how a build goes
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
#include "app/profile_builder.h"

typedef struct App App;

// A pop-up that can be a window of its own.
typedef struct WindowKind {
    const char *name;                 // gifu --window NAME
    const char *title_key, *title;    // the window's title: its i18n key, and the English
    i32 width, height;                // the window at 100 %
    bool game;                        // it shows the game: the app sends it the game and the current move
    bool console;                     // it shows the console: the app sends it the console's lines
    bool updates;                     // it shows the releases and an update's progress: the app sends them
    bool ui;                          // it shows what the app's interface is doing (a download, a check): WindowUi
    bool profile;                     // it shows the user's profile: the app sends it, and how a build goes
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
// Any text as one word of a line: " " and the text in base64 ("-" for none) are appended; read back in order.
// The user's profile as a line and back (the totals as they are in memory: the window is the same program).
void window_profile_write(const ProfileData *profile, String *out);
NODISCARD bool window_profile_parse(StringView text, ProfileData *out);   // `out` is filled anew (the caller frees what it held)
void window_field_write(String *out, StringView value);
NODISCARD bool window_field_read(StringView *line, String *value);   // `value` is replaced; false: no word left, or not one of these

// ---- The main app -------------------------------------------------------------------------------------
NODISCARD bool app_window_show(App *app, StringView name);   // opens that pop-up as a window; false: it cannot (see the status line)
void app_window_close(App *app, StringView name);
void app_window_tell(App *app, StringView name, StringView text);   // a word for that open window's pop-up (sent when it reads)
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
ProfileStatus window_client_profile_status(void);   // in a window's process: how the app's build goes
bool window_client_call(App *app, const char *name, StringView args);
void window_client_keymap(App *app, StringView changed);   // (app.c) the changed keys the app sent
