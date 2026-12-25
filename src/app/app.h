// app.h - application state and controller (no drawing).
//
// Owns the game tree, the engine, user config and the data-driven registries
// (commands, keymap, engine profiles, i18n). The UI layer reads App state and
// triggers changes only through commands and the app_* functions below.
#pragma once

#include "app/commands.h"
#include "app/config.h"
#include "app/i18n.h"
#include "app/keymap.h"
#include "core/sgf.h"
#include "engine/engine_profile.h"
#include "engine/game_job.h"
#include "engine/rank_estimator.h"
#include "app/board_sync.h"
#include "app/profile_builder.h"
#include "core/move_edit.h"
#include "core/game_review.h"
#include "app/review_job.h"
#include "app/updater.h"

typedef struct AppOptions {
    StringView sgf_path;
    StringView theme;        // overrides config
    StringView engine;       // overrides config (profile id), "none" disables
    StringView screenshot;   // render, save PNG, exit
    f64 screenshot_delay;    // seconds before capture
    bool portable;           // keep config next to the executable
    i32 start_move;          // advance N moves after loading (-1 = end)
    i32 window_width, window_height;   // --size WxH (0 = from config)
    StringView run_commands[8];   // command ids executed once the UI is up (--run)
    StringView press[128];        // --press CHORD@SECONDS[+WAIT]: keys injected for testing
    i32 press_count;
    StringView state_log;         // --state-log FILE: JSON lines around each injected key
    // --window NAME: this run is one window of a running Gifu, started by it (app/window_link.h). It is a
    // view: no engine, no file written, no settings saved.
    StringView window;
    StringView window_screenshot;   // --window-screenshot FILE: for tests, the pop-up windows this run opens save that picture and close
    f64 window_screenshot_delay;
    i32 run_command_count;
    StringView settings[16];      // "key=value" config overrides (--set)
    i32 setting_count;
    StringView analyze_files[256];   // --analyze: headless batch analysis
    i32 analyze_count;
    StringView output_dir;           // --out
    bool headless;                   // no window, no interactive engine
    bool rank;                       // --rank: estimate ranks of analyze_files instead
    bool regrade;                    // --regrade: grade analyze_files again from the analysis they hold
    StringView region;               // --region A1:G7 (tsumego focus)
    StringView capture;              // --capture FILE.png: save a screen capture (headless)
    bool window_pos_set;             // --window-pos X,Y
    i32 window_x, window_y;
    StringView capture_area;         // --capture-area X,Y,W,H (desktop coordinates)
    StringView read_board;           // --read-board FILE.png | screen: print the board read from a picture
    bool update;                     // --update: install the newest release from the command line
    bool profile;                    // --profile: build the profile and print it
    StringView update_channel;       // --channel stable|alpha (with --update)
    i64 updated_from;                // --updated-from PID: the version this one replaced (clean up after it)
    StringView install;              // --install engine,network,human (headless)
    StringView install_backend;      // --backend opencl|eigenavx2|eigen|cuda12.8-cudnn9.8.0
    StringView install_dir;          // --install-dir (default <root>/katago)
} AppOptions;

enum { APP_LOG_LINES = 200 };

// One running engine and what it currently holds.
typedef struct EngineSlot {
    Engine *engine;
    const EngineProfile *profile;
    EngineStatus status;
    String error;
    GameNode *synced_node;       // node the engine currently holds
    u64 synced_position_id;
    AnalysisSnapshot *analysis;  // latest snapshot for synced_node (second slot; main uses App.analysis)
    bool analysis_valid;
    bool waiting_move;
    u64 human_requested;           // synced_position_id the human policy was requested for...
    char human_requested_profile[40];   // ...at this human profile
} EngineSlot;

// The interface's part in the pop-ups' own windows (app/window_link.h), for the pop-ups whose state is the
// interface's and not the app's (a download, an engine being checked): the app's side writes what such a
// pop-up shows and does what its buttons ask; the window's side takes what the app sent.
struct WindowKind;
typedef struct WindowUi {
    void *ui;
    void (*state)(void *ui, const struct WindowKind *kind, String *out);   // the app: what that pop-up shows now
    bool (*call)(void *ui, StringView name, StringView args);              // the app: a button of a pop-up; false: no such call
    void (*apply)(void *ui, StringView state);                             // the window: what the app sent
    void (*tell)(void *ui, StringView text);                               // the window: a word from the app ("tab 3")
    void (*closed)(void *ui, const struct WindowKind *kind);               // the app: that pop-up's window is gone
} WindowUi;

typedef struct App {
    AppOptions options;
    String exe_dir;
    String root_dir;     // install root (contains assets/ and katago/)
    String assets_dir;
    String config_dir;

    Config config;
    I18n i18n;
    Keymap keymap;
    KvFile icons;             // data/icons.kv + user icons.kv: command id -> "@icon [text]"
    Keymap keymap_defaults;   // assets/data/keymap.kv alone: Settings -> Keys saves only the differences
    CommandRegistry commands;
    EngineProfileVec engine_profiles;

    GameTree *tree;
    u32 tree_generation;      // +1 whenever the game is replaced (pointers into the old one are stale)
    GameTree *retired_tree;   // the game replaced this frame: freed at the next app_update (the UI may still draw it)
    String sgf_path;
    // Automatic saving (sgf.autosave): to the game's file, or for a game that has
    // none to <config_dir>/autosave/game-<date>.sgf.
    u64 autosaved_revision;
    f64 autosave_last;
    String autosave_path;
    bool dirty;                 // unsaved edits (app_mark_edited); analysis alone never sets it

    // Engines: `main` drives analysis, the board and the graph; `second` is an
    // optional extra engine for side-by-side comparison and engine-vs-engine games.
    EngineSlot main;
    EngineSlot second;
    EngineSlot opponent;   // ai.engine: plays against you (e.g. Leela) while the main engine analyses
    bool opponent_paused_engine;   // the main engine was stopped to make room for the opponent (engine.max_processes)
    bool analysis_enabled;
    // During a game against the AI the main engine keeps analysing, hidden (its own
    // moves pause it): the positions are analysed when the player switches to the
    // analysis (Space), and the graph and report are complete.
    bool analysis_capped;              // live analysis reached analysis.max_visits here and was stopped
    bool background_analysis;
    AnalysisSnapshot *analysis;   // latest snapshot for the current node
    bool analysis_valid;
    HumanPolicy *human_policy;          // human SL network policy ...
    const GameNode *human_policy_node;  // ... for this position ...
    char human_policy_profile[40];      // ... at this human profile (app_human_policy_for)

    String log_lines[APP_LOG_LINES];
    i32 log_head, log_count;

    // Whole-game analysis: the engine walks these nodes, analysing each one to
    // config.analysis_game_visits, while the user keeps navigating freely.
    // Two strategies: the JSON analyzer (whole game in one query, fast) when
    // the engine profile has an analysis_config, else walking positions over GTP.
    bool batch_running;
    bool batch_restore_analysis;   // analysis_enabled before the batch started
    GameNode **batch_nodes;        // GTP walk
    isize batch_count, batch_index;
    BatchAnalyzer *analyzer;       // JSON analyzer (started on first use, released when idle)
    GameJob flash_job;

    // Human rank estimate (human SL network, own KataGo process).
    RankEstimator *rank_job;    // over GTP, inside a running engine...
    RankBatch *rank_batch;      // ...or on the JSON analyzer (with Analyze game, or when a process slot is free)
    EngineSlot *rank_slot;      // engine lent to the rank job (not polled by the app meanwhile)
    char human_profile_effective[48];      // app_human_profile's buffer
    char ai_human_profile_effective[48];   // app_ai_human_profile's buffer
    bool rank_pending;          // requested while the engine was starting: runs once it is ready
    bool restart_main_pending, restart_second_pending;   // engine settings changed, not applied yet
    GameNode *rank_end;         // last node of the line the job is scoring
    const GameTree *rank_tree;  // `rank` is derived from the CGR[] of this tree's active line...
    u64 rank_revision;          // ...at this revision...
    GameNode *rank_line_end;    // ...ending at this node (recomputed when any of them changes)
    RankSummary rank;
    i32 rank_stored;            // scored moves already written to the tree by the running job
    bool rank_valid;            // some move on the active line has a rank estimate
    bool human_available;       // some available profile has a human network (set when profiles load)
    bool flash_running;
    u32 flash_serial;

    // Game review (GoRanks, app.c): Analyze game runs the review tool when <root>/goranks
    // is installed. One KataGo analysis gives the evaluations and the review.
    bool review_installed;             // <root>/goranks/bin/game_review exists (checked when the engines load)
    ReviewJob *review_job;             // the tool, running on the active line
    i32 review_job_moves;              // ...of this many moves
    bool review_job_regrade;           // ...from the analysis the game holds: KataGo does not run
    const GameTree *review_job_tree;   // the line it was started for: its last node, in this game
    u32 review_job_generation;
    GameNode *review_job_end;
    u64 review_job_key;
    bool review_paused_engine;         // the live engine was stopped to free the GPU for it
    bool review_job_remote;            // it runs on the remote KataGo
    GameReview review;                 // the active line's review (valid = there is one), read from the game itself
    u64 review_key;                    // the game it was looked up for...
    bool review_key_valid;
    const GameTree *review_tree;       // ...in this tree, at this revision, for the line ending here
    u32 review_generation;
    u64 review_revision;
    const GameNode *review_end;

    BoardRegion region;         // tsumego: analysis restricted to this rectangle

    // Updates from GitHub releases (app_updates.c).
    struct Updater *updater;
    UpdaterStatus update;              // snapshot, refreshed a few times a second
    f64 update_polled;
    String update_selected;            // the release picked in the dialog's list ("" = the default)
    bool update_manual;
    bool ownership_wanted;
    // Editing moves in the middle of the game (app_edit.c): undo / redo history,
    // the point a board menu was opened on, and a stone being moved.
    Vec(MoveEditRecord) undo, redo;
    Point edit_point;
    GameNode *moving_node;
    // A style move (ai.style territorial...): analysing `style_node` until `style_deadline`.
    GameNode *style_node;
    GameNode *style_gave_up;           // no analysis came for this position: KataGo's own move instead
    f64 style_deadline;
    // Profile (app.c, profile_builder.c): the user's games added up.
    struct ProfileBuilder *profile_builder;
    ProfileData profile;
    bool profile_ready;
    u32 profile_revision;              // counts the builds taken (the profile's own window is sent each: app/window_link.h)
    bool profile_paused_engine;        // the live engine was stopped to free the GPU             // a widget needs KataGo's ownership map (territory, confidence)                // the user asked: show the result even if up to date
    bool update_dialog_request;        // the UI opens the update dialog

    // Board sync from the screen (app_sync.c).
    BoardSync *board_sync;
    BoardSyncState board_sync_state;
    struct LineChannel *area_picker;   // `gifu --select-area` helper while picking
    struct WindowHost *windows;        // the pop-ups that are open as windows of their own (app/window_link.h)
    u32 window_changes;                // counts the settings changes made in them: the app's own window follows (ui.c)
    char window_failed[24];            // a pop-up whose own window did not come up: ui.c opens it inside the app's window
    WindowUi window_ui;                // the interface's part in those windows (set by ui_init)
    struct WindowState *window_state;  // in such a window's process: what the main app is doing (NULL in the app)
    GameNode *sync_node;               // where sync left off (new moves go after it, wherever the user looks)
    const GameTree *sync_tree;         // ...in this tree
    ScreenRect desktop;                // every monitor (filled by the UI each frame)

    // Play vs AI: which colours the engine plays (indexed by Stone).
    bool ai_plays[3];
    // Which layout preset: play (after New game or an AI button) or analysis (Space
    // in the play layout, and at startup). ui.c follows it.
    bool play_layout;
    bool eval_source_pinned;   // the user chose whose evaluations to show (Deep report); else they follow the engine
    bool ai_move_once;          // "engine, play one move now"
    bool match_mode;            // engine vs engine: main plays Black, second plays White

    u32 language_version;       // bumped when UI strings change (UI reloads fonts)

    // Game result (engine final_score), shown as a banner while the scored node is the current one. Tied to the
    // node and the game (tree_generation), not to the engine's synced position: that goes stale when the engine is
    // stopped, restarted or fails, which kept the banner up over the analysis.
    String result;
    u64 result_position;
    const GameNode *result_node;
    u32 result_generation;
    bool score_requested;       // final_score sent, waiting for the answer
    bool score_pending;         // user asked; send once the engine is ready and synced
    const GameNode *auto_scored_node;   // two passes already handled here
    String status_message;
    f64 status_until;
    bool quit_requested;
} App;

bool app_init(App *app, const AppOptions *options);
void app_shutdown(App *app);
// Pumps engine events and keeps the engine synced with the current node.
void app_update(App *app);

StringView app_tr(const App *app, const char *key, const char *fallback);
// Settings -> Keys: edit the key bindings; each change is saved to <config_dir>/keymap.kv.
void app_keymap_bind(App *app, StringView command, KeyChord chord, bool add);   // add: keep its other keys
void app_keymap_clear(App *app, StringView command);
void app_keymap_reset(App *app);
void app_set_status(App *app, const char *fmt, ...) PRINTF_LIKE(2, 3);
void app_log(App *app, StringView line);

void app_start_game(App *app, const NewGameSpec *spec);
bool app_open_sgf(App *app, StringView path);
bool app_save_sgf(App *app, StringView path);
MoveError app_play(App *app, Point point);
void app_goto(App *app, GameNode *node);
void app_view_set_game(App *app, GameTree *tree);   // a window's process: the game the main app sent (takes the tree)
void app_restart_engine(App *app);
// Stops every engine process (main, second, opponent, game analysis, rank); app_reload_engines restarts.
void app_stop_engines(App *app);
void app_second_engine(App *app, bool on);
// Restricts (or with region.active=false, frees) analysis to a board rectangle.
void app_set_region(App *app, BoardRegion region);
// Adds a setup node that fills the board around the problem (the selected
// region, or the stones' bounding box) and limits analysis to the problem.
bool app_tsumego_frame(App *app);
// Engine-restarting settings (engine, engine2, katago.*) wait for this (Settings -> Apply, or closing Settings).
void app_apply_engine_settings(App *app);
// The Console: a typed command to the engine (false: it takes none, said in the status line), whether the
// streaming analysis lines are kept, and Clear.
bool app_console_send(App *app, StringView command);
void app_console_capture(App *app, bool analysis_lines);
void app_console_clear(App *app);
bool app_engine_settings_pending(const App *app);
// An edit to the game (the only thing that marks it unsaved; analysis does not).
void app_mark_edited(App *app);
// True if app->human_policy is the policy of `node` at the current human profile.
bool app_human_policy_for(const App *app, const GameNode *node);
// Effective humanSLProfile (ai.human_profile + ai.human_white_rank).
void app_apply_loss_limits(App *app);   // report.winrate_limits / score_limits -> core/game_report
StringView app_human_profile(App *app);
StringView app_ai_human_profile(App *app);   // the AI's human-like play (ai.human_profile + White rank)
// The user's KataGo settings (Settings -> KataGo) for engine_create / batch_analyzer_create.
KataGoTuning app_katago_tuning(const App *app);
// Game info dialog: copies the root SGF properties (players, ranks, komi,
// result, event, date) into the transient game_info.* settings, and back.
void app_game_info_load(App *app);
void app_game_info_apply(App *app);
// Where KataGo lives: <root>/katago (created by the installer).
String app_katago_dir(const App *app);
// True when a running engine (main or second) has a human SL network.
bool app_has_human_engine(const App *app);
// Playing the engine without "Show evaluation": no win rate, score, graph, candidates, territory...
const EngineSlot *app_playing_slot(const App *app);   // the engine playing the AI's moves, or NULL
bool app_eval_hidden(const App *app);
// Playing against the AI: no move suggestions at all (board candidates, their
// variations, human-policy rings, the candidates list), whatever "Show evaluation"
// says. That option only brings back the win rate and score.
bool app_hints_hidden(const App *app);
// Starts / stops the rank estimate for the active line.
void app_rank_start(App *app);
void app_rank_stop(App *app);
// Progress of a running estimate (false when idle).
bool app_rank_progress(const App *app, i32 *done, i32 *total);
// Re-reads engine profiles (e.g. after an install) and restarts the engine.
void app_reload_engines(App *app);   // start/stop the comparison engine
void app_set_analysis(App *app, bool enabled);
// The game result card: shown while the scored node is the current one (same game); cleared by Analyze and by a
// new or opened game.
bool app_result_shown(const App *app);
void app_clear_result(App *app);
AnalysisRequest app_analysis_request(const App *app);
void app_reload_language(App *app);
// Called after a setting changed through the generic config API (settings dialog);
// applies side effects such as restarting the engine or reloading strings.
void app_config_changed(App *app, StringView key);
void app_batch_start(App *app);   // analyse the active line from the start

void app_set_komi(App *app, f64 komi);   // KM[] of the game; the engines re-analyse

// Editing moves (app_edit.c): insert / delete / swap / relocate with undo.
bool app_move_edit(App *app, const MoveEdit *edit);   // false (with a status) when not possible
bool app_delete_branch(App *app, GameNode *node);     // "Delete node", undoable
void app_undo(App *app);
void app_redo(App *app);
void app_edit_history_clear(App *app);                // a different game
void app_edit_begin_move(App *app, Point from);       // the next click on an empty point moves that stone
bool app_edit_finish_move(App *app, Point to);        // true if a move was pending (handled)
void app_edit_register_commands(App *app);

// Profile: (re)builds it in the background from config profile.folder / profile.names.
void app_profile_build(App *app);
void app_profile_cancel(App *app);
void app_profile_open_game(App *app, StringView path);   // one of the profile's games, into the app
ProfileStatus app_profile_status(const App *app);   // PROFILE_IDLE when no build has run
void app_update_profile_now(App *app);              // takes a finished build (app_update does it each frame)

// Updates (app_updates.c).
void app_updates_init(App *app);         // once a day: a background check
void app_updates_check(App *app);        // Help -> Check for updates
void app_updates_install(App *app, StringView version);   // download, verify, unpack; then app_updates_restart
UpdateChannel app_updates_channel(const App *app);           // from updates.releases
void app_updates_set_channel(App *app, UpdateChannel channel);   // the user's choice; checks again
void app_updates_restart(App *app);      // installs the downloaded version and quits
void app_updates_skip(App *app);         // never offer this version again
void app_updates_open_page(App *app, StringView version);   // that release's page, in the browser
void app_updates_update(App *app);       // every frame
// A newer version is waiting (found by the last check, not skipped, not yet installed):
// Help -> Check for updates gets a "!" badge.
bool app_update_pending(const App *app);
void app_updates_shutdown(App *app);

// Board sync (app_sync.c): pick the board area on screen, then follow it.
void app_sync_select(App *app);    // runs the on-screen picker, then starts syncing
void app_sync_toggle(App *app);    // start with the saved area (or pick one) / stop
void app_sync_stop(App *app);
bool app_sync_running(const App *app);
void app_sync_update(App *app);    // every frame
void app_batch_stop(App *app);
bool app_game_analysis_running(const App *app);
// The GoRanks review of the active line (made by Analyze game, kept in the game itself: its
// file holds it), or NULL. Its evaluations are on the line's nodes.
const GameReview *app_review(App *app);
// The review's turn a node of the reviewed line is (the position after that many moves), else -1.
i32 app_review_turn(App *app, const GameNode *node);
// --regrade: the game in `path` is graded again from the analysis its file holds (KataGo does not run) and
// written to `out` (may be `path`). False: `error` says why, and nothing is written.
bool app_review_regrade_file(App *app, StringView path, StringView out, String *error);
// The review being made: its step and the seconds since it started (false: none is running).
bool app_review_progress(const App *app, ReviewStage *stage, f64 *seconds);
bool app_review_profiling(const App *app);   // the review's KataGo is answering for the human SL network, not searching
// Progress of the running whole-game analysis (positions done / total).
void app_game_analysis_progress(const App *app, isize *done, isize *total);

// Whose evaluations the graph, panels and reports show (each engine's are kept apart):
// the main engine's, or the other's when the game has only those; or the user's choice.
void app_follow_eval_source(App *app);
void app_set_eval_source(App *app, EvalSource source);
