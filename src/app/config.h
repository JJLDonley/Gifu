// config.h - user settings (<config_dir>/config.kv, key=value).
//
// Every setting is described once in a field table (config.c): its dotted
// JSON key, type, default and range. Loading, saving, the settings dialog
// (assets/data/forms.lisp) and change notifications all go through that
// table, so adding a setting is one line plus data. User overrides for other
// data live beside it: keymap.kv, engines.kv, layout.lisp, themes/.
#pragma once

#include "base/kv.h"

typedef struct Config {
    String path;
    String theme;          // theme id, e.g. "light", "dark", "cream", "coffee-paper"
    String language;       // "en", "zh_CN", "zh_TW", "ja", "ko"
    f32 ui_scale;
    bool toolbar_labels;         // icons.kv names_setting buttons show their names instead of icons
    bool ui_scale_with_window;   // shrink / grow the interface with the window (around 1400x900)
    bool popup_windows;          // pop-ups open as windows of their own (app/window_link.h), not inside the app's window
    String board_picture;        // Settings -> Board: a board picture over the theme's board ("theme": none)
    String stone_pictures;       // ... and stone pictures ("theme": the theme's drawn stones)
    bool offset_stones;          // stones slightly off their points
    String sound_set;            // the sounds of a move ("none": silence)
    f32 sound_volume;            // 0..1
    String engine;         // engine profile id
    String engine2;
    String ai_engine;   // opponent engine profile id ("" = the analysis engine plays)
    String ai_style;    // the analysis engine's playing style (app/ai_style.h)
    i32 ai_max_visits;   // visits per engine move (0 = the engine's config)
    bool ai_click_plays_ai;   // a click on the board during the AI's turn plays the AI's move
    String ai_layout;   // layout preset while the AI plays ("" = keep the current one)
    String analysis_layout;   // layout preset when no AI plays (the default on startup)
    String profile_names, profile_folder;   // Profile: who the user is, where their games are
    String install_backend;
    String human_profile;     // humanSLProfile for engines with a human network (rank_5k, preaz_1d, proyear_1990...)   // KataGo build the installer downloads (opencl, eigenavx2, ...)        // second engine (comparison / engine-vs-engine); "" = same as main
    String human_white_rank;  // "" = same as Black; else White imitates this rank ("1d") -> rank_{B}_{W}
    String analysis_human_profile;   // humanSLProfile of the Human moves overlay (engines start with it)
    String rules;          // KataGo rules name
    bool analyze_on_start;
    i32 analysis_interval_cs;
    i32 max_candidates;
    bool show_ownership;
    bool show_human_policy;   // human SL network moves on the board (needs a human_model engine)
    bool show_coordinates;
    bool show_candidates;
    i32 move_numbers;         // numbers on the stones: -1 all, 0 none, N the last N moves
    bool drag_stones;         // drag a stone to move it (the game is replayed from that move)
    bool show_branches;       // dots where the following moves (and variations) were played
    f32 ai_seconds_per_move;
    f32 human_winrate_level;   // Human win rate widget: player strength (core/human_winrate.h)
    bool ai_human_style;      // engine moves come from the human network at ai.human_profile
    i32 engine_max_processes;
    i32 report_compare_rank;
    String report_mistakes_sort, report_mistakes_by;
    f32 report_filter_winrate, report_filter_points;
    String report_winrate_limits, report_score_limits;
    i32 report_match_moves;
    f32 report_match_percent;
    // Thresholds (Settings -> Thresholds; user feedback 2026-11-25: every data cut-off editable).
    f32 candidate_min_pct;       // board: candidates after the 3rd hidden under this % of the best's visits
    f32 human_min_pct;           // human-moves overlay: moves under this probability (%) hidden ...
    f32 human_min_relative_pct;  // ... or under this % of the most likely move
    f32 ownership_min_pct;       // territory overlay: no mark under this ownership (%)
    f32 estimate_secure_pct;     // estimate: ownership counted as decided / dead stones (%)
    f32 estimate_likely_pct;     // estimate: likely territory (%)
    f32 move_list_min_loss;      // move list: win-rate losses under this (%) not shown
    f32 report_unlikely_pct;     // report: a move under this % for the reference rank is "unlikely"
    i32 report_phase_middle;     // middle game from this move (19x19)
    i32 report_phase_end;        // endgame from this move (19x19)
    i32 report_range, report_range_from, report_range_to;
    bool sgf_autosave;         // save the game (with its analysis) automatically
    i32 sgf_autosave_seconds;  // how often analysis changes are saved (edits: a few seconds after)
    String tsumego_attacker;  // "auto", "black" or "white" (Tsumego frame)
    i32 tsumego_margin;       // empty lines between the problem and the frame's wall
    String sync_capture;         // screen capture backend for board sync: auto, dxgi, gdi, x11, portal, grim, command
    String sync_capture_command; // "command" backend: writes a PNG to stdout, or to %f
    i32 sync_interval_ms;        // board sync: time between captures
    String sync_area;            // board sync: last picked area, "x,y,w,h" in desktop coordinates
    bool updates_check;          // look for a new release once a day
    String updates_releases;     // "auto" (pre-releases while running one), "stable" or "prerelease"
    String updates_url;          // GitHub /releases API endpoint
    String updates_last_check;   // "YYYY-MM-DD" of the last automatic check
    String updates_skip;         // a version the user chose to skip
    String updates_available;    // the newer version the last check found ("" = none): Help shows "!" until updated
    String markup_colors;        // shading / pen palette: "rrggbb,rrggbb,..."
    bool markup_count_empty;     // shading counts: empty points only
    String tsumego_ko_threats;   // "none", "attacker", "defender" or "both": who gets a ko threat in the frame
    // KataGo settings sent as -override-config (0 / -1 = keep the .cfg value).
    i32 katago_search_threads, katago_max_visits, katago_gpu, katago_nn_batch, katago_nn_cache_power;
    i32 katago_analysis_threads, katago_analysis_search_threads;
    String katago_overrides;
    String katago_remote_url;
    i32 katago_remote_max_visits;
    i32 katago_remote_parallel;
    String katago_network, katago_human_network;   // chosen network files ("" = newest installed)  // Deep report: rank index (0 = 20k .. 11 = 9d) the players are compared with // KataGo processes the GPU can hold at once (1 = one engine does everything)
    i32 analysis_game_visits;
    i32 analysis_max_visits;   // live analysis stops at this many visits per position (0 = never: ponders)
    i32 new_game_size;
    f32 new_game_komi;
    i32 new_game_handicap;
    String new_game_black;
    String new_game_white;
    String new_game_opponent;   // "none", "black" or "white": the colour the engine plays in a new game
    // Game info dialog (transient: copied from / to the SGF root).
    String game_info_black, game_info_white, game_info_black_rank, game_info_white_rank;
    String game_info_result, game_info_event, game_info_date;
    f32 game_info_komi;
    i32 window_width, window_height;
    String last_directory;
} Config;

typedef enum ConfigType { CONFIG_BOOL, CONFIG_INT, CONFIG_FLOAT, CONFIG_STRING } ConfigType;

typedef struct ConfigField {
    const char *key;       // dotted JSON path, e.g. "analysis.interval_cs"
    ConfigType type;
    usize offset;          // into Config
    f64 min, max;          // numeric range
    const char *default_string;
    f64 default_number;
    bool transient;        // scratch value for a dialog: never loaded from or saved to config.kv
} ConfigField;

void config_init_defaults(Config *config, StringView path);
// Missing file is not an error (defaults are kept).
bool config_load(Config *config, String *error);
NODISCARD bool config_save(const Config *config);
// The settings as config.kv's text, and settings read from such text (any number of "key = value" lines):
// how a window in a process of its own gets them and sends its changes back (app/window_link.h).
void config_write_text(const Config *config, String *text);   // as the settings file has them
void config_write_all(const Config *config, String *text);    // and the settings that are not saved (a pop-up's fields)
void config_apply_text(Config *config, StringView text);
void config_free(Config *config);

// ---- Field access (used by the data-driven settings dialog) -----------------------------
const ConfigField *config_field(StringView key);
isize config_field_count(void);
const ConfigField *config_field_at(isize index);
bool config_get_bool(const Config *config, const ConfigField *field);
f64 config_get_number(const Config *config, const ConfigField *field);
StringView config_get_string(const Config *config, const ConfigField *field);
void config_set_bool(Config *config, const ConfigField *field, bool value);
void config_set_number(Config *config, const ConfigField *field, f64 value);   // clamped
void config_set_string(Config *config, const ConfigField *field, StringView value);
