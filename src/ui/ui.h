// ui.h - the UI layer: owns window-side resources (fonts, themes, textures),
// builds the Clay layout from data (assets/data/layout.lisp) every frame and
// draws it. Talks to the App only via commands and app_* functions.
#pragma once

#include "app/app.h"
#include "core/estimate.h"
#include "app/custom_engines.h"
#include "app/installer.h"
#include "engine/engine_probe.h"
#include "base/sexpr.h"
#include "ui/anim.h"
#include "ui/background.h"
#include "ui/layout_model.h"
#include "ui/clay_render.h"
#include "ui/font_cache.h"
#include "ui/theme.h"

// ---- Board geometry -----------------------------------------------------------------------

typedef struct BoardGeometry {
    Rectangle bounds;   // custom element rectangle
    Rectangle board;    // board surface
    Vector2 origin;     // centre of point (0,0)
    f32 cell;
    i32 width, height;
    bool valid;
} BoardGeometry;

// ---- Text editing ----------------------------------------------------------------------------

#include "ui/text_edit.h"
#include "ui/stone_anim.h"
#include "ui/sound.h"   // TextEdit (editing model, no raylib)



// ---- Ui --------------------------------------------------------------------------------------


typedef enum UiDialog {
    UI_DIALOG_NONE,
    UI_DIALOG_SETTINGS,
    UI_DIALOG_NEW_GAME,
    UI_DIALOG_SETUP,
    UI_DIALOG_GAME_INFO,
    UI_DIALOG_KOMI,
    UI_DIALOG_REPORT,
    UI_DIALOG_THEME_EDITOR,
    UI_DIALOG_LAYOUT_EDITOR,
    UI_DIALOG_UPDATE,
    UI_DIALOG_PROFILE,
    UI_DIALOG_CONSOLE,
} UiDialog;

// Theme editor state (theme_editor.c): `edit` is the live copy ui->theme points to while open.
typedef struct ThemeEditor {
    bool open;
    Theme edit;
    isize base_index;       // theme the edit started from (Reset, "Start from")
    isize original_index;   // theme active when the editor opened (Cancel goes back to it)
    i32 group, selected;    // colour group tab, selected colour
    i32 drag;               // slider being dragged (channel + 1), 0 = none
    f32 hsv[4];             // hue 0..360, saturation, value, alpha (selected colour)
    TextEdit name, hex;
    u32 version;            // bumped on every edit (board layer cache key)
    bool background_stale;  // background colour changed: rebuild the paper when the drag ends
    // The editor as a window of its own (app/window_link.h): the window edits, the app follows and saves.
    u32 sent;               // the window: the edit the app was last sent (version * 2 + settled)
    f64 sent_time;
    Color followed;         // the app: the background colour its paper was last built for
} ThemeEditor;

// "Customize layout" dialog state (layout_editor.c).
typedef struct LayoutEditor {
    bool open;
    LayoutModel model;
    String source;          // text the model's positions refer to (the active layout file)
    bool had_user_file;     // <config_dir>/layout.lisp existed when the dialog opened
    String original_user;   // ...and its contents (Undo changes)
    TextEdit preset_name;   // "Save as preset"
} LayoutEditor;

// Sidebar drag in the live window (layout_drag.c).
typedef enum LayoutDragKind { LAYOUT_DRAG_NONE, LAYOUT_DRAG_PANEL, LAYOUT_DRAG_WIDTH, LAYOUT_DRAG_HEIGHT } LayoutDragKind;
typedef struct LayoutDrag {
    LayoutDragKind kind;
    bool active;              // panel drags: moved past the threshold
    LayoutSlot from;          // panel being moved / stack item being resized
    Vector2 press;
    f32 start_value, value;   // width / height in layout units
    LayoutSlot target;        // drop gap
    bool has_target;
    char label[64];
} LayoutDrag;

// Markup mode tools (markup_tools.c).
typedef enum MarkTool {
    MARK_TOOL_BLACK, MARK_TOOL_WHITE, MARK_TOOL_TRIANGLE, MARK_TOOL_SQUARE, MARK_TOOL_CIRCLE, MARK_TOOL_CROSS,
    MARK_TOOL_LETTER, MARK_TOOL_NUMBER, MARK_TOOL_ARROW, MARK_TOOL_LINE, MARK_TOOL_PEN, MARK_TOOL_SHADE, MARK_TOOL_ERASER,
    MARK_TOOL_PLAY,   // plays moves (alternating colours, captures) like the board in Analysis mode
    MARK_TOOLS
} MarkTool;
typedef struct MarkupDrag {
    bool active, erase, rect;
    Point start, last;
    GameNode *stone_node;   // stone tools: the setup node a drag paints on, and what it puts on each point
    Stone stone_want;
    f32 pen[256][2];      // board coordinates
    i32 pen_count;
    f64 last_click;       // double click (shade: fill the empty region)
    Point last_click_point;
} MarkupDrag;

typedef struct Ui {
    App *app;
    FontCache *fonts;
    ThemeVec themes;
    isize theme_index;
    const Theme *theme;
    Background background;
    Texture2D board_texture;
    String board_texture_for;
    u64 pictures_version;          // counts the pictures' reloads (the board's cached layer follows it)
    bool board_picture;            // the board shows the picture chosen in Settings -> Board, whatever the theme's board is
    Texture2D stone_textures[2];   // black, white: the stone pictures chosen in Settings -> Board (id 0: the theme's drawn stones)
    String stone_textures_for;
    MoveSoundState move_sound;     // the board seen last, for the sound of a move (move_sound.c)
    UiSounds sounds;               // sound.c
    // Layout tree (assets/data/layout.lisp or <config_dir>/layout.lisp).
    Arena layout_arena;
    const Sexpr *layout_root;
    String layout_file;
    String layout_preset;
    i8 layout_coordinates;  // the layout's (app :coordinates on|off): 1 / 0, or -1 = the setting   // a preset in use instead of layout.lisp (the game layout), or empty
    i64 layout_mtime;
    f64 layout_checked;
    const Sexpr *panel_node;   // props of the (panel ...) being rendered
    i32 menu_count;

    Arena frame;          // reset every frame (Clay strings, custom element payloads)
    void *clay_memory;
    f32 scale;
    bool debug;
    char help_topic[32];   // open "?" popover (empty = none)
    i32 deep_report_tab;
    bool deep_report_editing;   // the Deep report's Edit button: its settings shown as inputs
    i32 profile_tab;
    i32 deep_report_filter;   // All moves tab: bit 0 Black, bit 1 White, bit 2 losses >= 2 points
    // The Deep report's other half, the game review (review_report.c).
    i32 review_phase;         // Phases tab: ReviewPhase
    i32 review_side;          // Area chart tab: 0 Black, 1 White
    i32 review_sort[3];       // Problem moves (Black, White) and All moves: 0 = as listed, else +/-(column + 1), minus = downwards
    ThemeEditor theme_editor;
    LayoutEditor layout_editor;
    i32 form_tab;          // selected section of a tabbed form (Settings)
    f32 modal_width;       // the open dialog's width this frame (set before its body is laid out)
    // View -> Console: which kinds of lines are shown (bit = ConsoleKind), the command being typed, and whether the
    // list follows the newest line.
    u8 console_show;
    TextEdit console_input;
    bool console_follow;
    i64 console_last_seen;
    Vector2 modal_offset;  // the dialog dragged by its title bar, from the centre of the window
    Vector2 modal_grab;    // mouse minus offset when the drag started
    bool modal_dragging;
    i32 modal_for;         // the dialog the offset belongs to (a newly opened dialog starts centred)
    char key_capture[64];  // Settings -> Keys: the command waiting for its new key ("" = none)
    u8 press_state[128];   // --press: 0 waiting, 1 pressed, 2 logged after, 3 logged later
    bool key_capture_add;  // the captured key is added to the command's keys (else replaces them)
    bool help_button_hovered;   // a "?" button is under the mouse (this frame)
    u32 tip_id;                 // element the mouse rests on (tooltip), 0 = none
    f64 tip_since;              // when it got there (or was last clicked)
    bool tip_seen;              // some tooltip element was hovered this frame
    u32 dropdown_open;          // the form dropdown whose list is open (element id), 0 = none
    bool dropdown_seen;         // that dropdown was drawn this frame (else it closes)
    bool dropdown_reveal;       // scroll the open list to its chosen option (opened / key)

    // Input for this frame.
    Vector2 mouse;
    bool mouse_pressed, mouse_released, mouse_down;
    f32 wheel;
    u32 active_id;        // Clay id of the button being pressed
    u32 focus_id;         // Clay id of the focused text input (0 = none)
    // Number inputs (ui_number_input): an edit buffer per field, reused by id.
    struct { u32 id; TextEdit edit; f64 shown; u64 frame; } number_fields[32];
    u64 number_frame;
    u32 window_changes;   // App.window_changes as last followed
    bool focus_claimed;   // a focused input was laid out this frame
    bool text_dragging;
    u32 scrollbar_drag;   // scrollbar thumb being dragged (Clay id), 0 = none
    f32 scrollbar_grab;   // mouse y minus the thumb's offset when it was grabbed
    bool theme_menu_open;
    i32 open_menu;        // index into layout.menus, -1 = closed
    // The board's right-click menu: (board-menu empty|stone ...) from the layout.
    const Sexpr *board_menus[2];   // [0] empty point, [1] a stone played as a move
    i32 board_menu;                // which one is open, -1 = closed
    Vector2 board_menu_at;
    bool board_menu_fresh;         // opened this frame: the click that opened it does not close it
    // A stone dragged to another point (a move edited in the game's history).
    GameNode *drag_node;
    Point drag_from;
    bool drag_moved;
    bool pointer_over_menu;
    // Modal dialogs, built from assets/data/forms.lisp.
    UiDialog dialog;
    Arena forms_arena;
    const Sexpr *forms_root;   // assets/data/forms.lisp
    TextEdit form_edits[16];                    // text fields, keyed by config field
    const struct ConfigField *form_edit_fields[16];
    i32 form_edit_count;
    f64 form_secret_shown[16];                  // :secret text fields: GetTime() of the last frame drawn revealed (0 = hidden)
    u32 language_version;

    // Win-rate bar animation (holds the last value while new analysis arrives).
    bool eval_known;
    bool estimate_known;
    TerritoryEstimate estimate_shown;   // territory / confidence widgets (eased)
    bool human_wr_known;
    f32 human_wr_shown, ai_wr_shown;    // human win rate widget (eased, Black's view)
    f32 eval_black_winrate, eval_black_score;   // displayed (animated) values

    // Engine setup (downloads).
    Installer installer;
    bool setup_init, setup_reloaded;
    bool setup_engine, setup_human;
    bool setup_libraries;   // NVIDIA's libraries for the chosen build
    u32 setup_networks;   // network families to download (bit i: katago_family_at(i))

    // Custom engines (custom_engines.c; a tab of Settings).
    struct {
        bool loaded;
        CustomEngineVec list;
        bool editing;                           // the form is open
        String editing_id;                      // the engine in the form ("" = a new one)
        TextEdit name, command, analysis;
        EngineProbe *probe, *analysis_probe;    // the check before saving: the engine, then its whole-game command
        EngineProbeResult found;                // what the engine said it is
        f64 check_started;
        char log[200];                          // the checked program's latest log line
        char message[512];                      // how the last check or save went
        bool message_bad;
        // With the pop-up in a window of its own (app/window_link.h) the app checks and saves:
        u32 stored;                             // the app: counts the list's saves. The window: the count it has read the list for
        bool away_form;                         // the app: the form's text came from the window
        bool away_checking, away_analysis;      // the window: the app is checking (the whole-game command)
    } custom;

    // Comment editor state.
    TextEdit comment;
    GameNode *comment_node;
    u32 comment_generation;   // app->tree_generation when comment_node was taken

    // Variation tree.
    GameNode *tree_scrolled_to;
    GameNode *move_list_scrolled_to;
    i32 tab_selected[16];   // per tab group (sidebar entry index)
    bool in_tab;            // panels inside a tab group skip their card title

    // Toolbar modes (layout.lisp: (modes (mode analysis ...) (mode markup ...))).
    char toolbar_mode[24];           // active mode name ("" = the first)
    char toolbar_prev[24];           // the one sliding out
    f64 toolbar_switched;            // when (GetTime)
    const Sexpr *toolbar_modes;      // the (modes ...) node this frame
    bool markup_mode;                // the active mode is "markup": clicks mark the board
    MarkTool markup_tool;
    i32 markup_color;                // palette index (config markup.colors)
    bool markup_color_editing;       // the colour editor popover is open
    i32 markup_slider;               // H/S/V slider being dragged (+1)
    MarkupDrag markup_drag;

    // The sidebar as laid out this frame (for drag and drop).
    LayoutDrag layout_drag;
    const Sexpr *sidebar_column;   // (column ... (tabs ...)) next to the board
    bool sidebar_left;
    bool in_sidebar_tabs;          // rendering the sidebar's tab group
    i32 sidebar_tabs_slot, sidebar_tab_count;
    isize sidebar_stack_count;
    f32 sidebar_gap;
    isize panel_stack_index;       // stack index of the panel being rendered (-1 = not in the stack)

    AnimStore anim;
    // Smooth wheel scrolling: the hovered scroll container glides to a target.
    u32 scroll_id;          // Clay id of the container being animated
    f32 scroll_target;      // desired scrollPosition.y (<= 0)
    f32 scroll_last;        // position we set last frame (detects drags / clamps)

    // Board rendering: the static layer (surface, grid, coordinates) is cached
    // in a render texture and rebuilt only when its inputs change.
    RenderTexture2D board_layer;
    u64 board_layer_key;
    StoneAnim stone_anim;   // stones easing in / fading out (stone_anim.c)
    u64 candidates_position;

    // Board interaction (computed from last layout).
    BoardGeometry board_geo;
    Point hover_point;
    i32 hover_candidate;  // index into app->analysis or -1
    i32 hover_list_candidate;   // hovered in the candidates panel
    // Region (tsumego) selection: the next drag on the board defines it.
    bool region_select;
    bool region_dragging;
    Point region_start, region_end;
    GameNode *graph_hover;
} Ui;

bool ui_init(Ui *ui, App *app);
void ui_shutdown(Ui *ui);
void ui_frame(Ui *ui);
void ui_apply_theme(Ui *ui, isize index);
void ui_sync_pictures(Ui *ui);   // the board's and the stones' pictures, as the theme and Settings -> Board have them
void ui_reload_themes(Ui *ui);   // built-in + user themes, again (after saving one)
void theme_editor_open(Ui *ui);
void theme_editor_cancel(Ui *ui);
void theme_editor_dialog(Ui *ui);
bool theme_editor_call(Ui *ui, StringView name, StringView args);   // the app: what the editor's own window asks (theme_*)
void layout_editor_open(Ui *ui);
void layout_editor_close(Ui *ui);
void layout_editor_dialog(Ui *ui);
bool layout_editor_call(Ui *ui, StringView name, StringView args);   // the app: what the editor's own window asks (layout_*)
void layout_editor_tell(Ui *ui);                                     // the app: its window reads the layout again
void layout_editor_told(Ui *ui, StringView preset_field);            // the window: the layout changed in the app

// ---- Shared helpers (widgets.c) ---------------------------------------------------------------

static inline f32 ui_px(const Ui *ui, f32 v) { return v * ui->scale; }
static inline u16 ui_u16(const Ui *ui, f32 v) { return (u16)(v * ui->scale + 0.5f); }
Clay_String ui_str(Ui *ui, StringView s);
Clay_String ui_fmt(Ui *ui, const char *fmt, ...) PRINTF_LIKE(2, 3);
CustomElement *ui_custom(Ui *ui, CustomDrawFn draw, void *user);

Clay_TextElementConfig *ui_text_style(Ui *ui, FontRole role, f32 size, Color color);
void ui_label(Ui *ui, StringView text, FontRole role, f32 size, Color color);
// A one-line label that takes the room it is given and never more: text that does
// not fit ends in "…" (or starts with it: elide_left, for paths). Use it wherever a
// label sits in a box of limited width (dropdowns, rows, tabs).
void ui_label_fit(Ui *ui, StringView text, FontRole role, f32 size, Color color, bool elide_left);
// Text that Gifu did not write and that may hold a piece with no space in it (a file path, a command, a line an
// engine printed, an address): as rows no wider than `width` pixels, broken at a space where a row has one in
// its second half and inside the piece where it has none. ui_label leaves the breaking to the layout, which
// breaks only at spaces: a piece wider than its box then makes the box, and the pop-up around it, wider, and
// what stands at the right (buttons) leaves the window.
void ui_label_rows(Ui *ui, StringView text, FontRole role, f32 size, Color color, f32 width);
// The width a pop-up's body gives its content (ui_modal_shell), in pixels.
f32 ui_modal_inner(const Ui *ui);
void ui_stone_dot(Ui *ui, Stone color);   // small stone marker (panels.c)
void deep_report_dialog(Ui *ui);          // deep_report.c
// A game review being made: "Reviewing 87 / 194 · 2:13", then its last steps by name (empty when none is). review_report.c
StringView ui_review_progress_text(Ui *ui);
void profile_dialog_body(Ui *ui, void *user);   // deep_report.c: the user's profile
// Inserts line breaks so text fits max_width: breaks at spaces for Latin
// words and between any two characters of CJK text. Result lives in the frame arena.
StringView ui_wrap_text(Ui *ui, StringView text, FontRole role, f32 size, f32 max_width);

// Vector icons (icons.c). Buttons accept "@name optional text" labels.
i32 icon_find(StringView name);   // "@prev" or "prev"; -1 if unknown
void icon_draw(i32 icon, Rectangle r, Color color, f32 stroke);
void ui_icon(Ui *ui, i32 icon, f32 size, Color color);
// Theme colours / fonts some icons use (the candidates icon); set once per frame.
void icons_set_context(FontCache *fonts, Color candidate, Color candidate_text, i32 move_numbers);

// BUTTON_SMALL: a ghost button with less padding and smaller text (compact steppers).
typedef enum ButtonStyle { BUTTON_GHOST, BUTTON_NORMAL, BUTTON_PRIMARY, BUTTON_SMALL } ButtonStyle;
// Immediate-mode button; returns true when clicked this frame.
bool ui_button(Ui *ui, Clay_ElementId id, StringView label, ButtonStyle style, bool checked, bool enabled);
// After the element `id`: when the mouse rests on it, a small box with `text` beside it.
void ui_tooltip(Ui *ui, Clay_ElementId id, StringView text);
// Pressed and released on element `id` (any element: rows, cards...).
bool ui_clicked(Ui *ui, Clay_ElementId id, bool enabled);
// Text input (single or multi-line). The caller owns `edit`.
TextInputResult ui_text_input(Ui *ui, Clay_ElementId id, TextEdit *edit, f32 font_size, i32 min_rows, StringView placeholder);
// A single-line field for a number: digits, one '.', a leading '-' when lo < 0.
// Shows `*value` with `fmt` until clicked; Enter or a click elsewhere applies the typed
// number (clamped to lo..hi), Escape restores it. True when *value changed.
// `enabled` false: the same box, read-only (it cannot take the focus).
bool ui_number_input(Ui *ui, Clay_ElementId id, f64 *value, f64 lo, f64 hi, const char *fmt, f32 width, f32 font_size, bool enabled);
// Small on/off switch; returns true when toggled this frame.
bool ui_toggle(Ui *ui, Clay_ElementId id, bool on);
// Button bound to a registered command (label from i18n "command.<id>").
// A command's icon from data/icons.kv ("@name [text]"), "" when it has none.
StringView ui_command_icon(const Ui *ui, StringView command_id);
// The command is in icons.kv's names_setting (shown by name with "Names instead of icons").
bool ui_command_names_setting(const Ui *ui, StringView command_id);
// A setting's choice (as forms.lisp defines it) as a small dropdown, e.g. beside a
// toolbar button (icons.kv "setting.<command>"); `tooltip` shows on hover.
void ui_setting_dropdown(Ui *ui, StringView key, StringView tooltip, u32 index);
// A dropdown list (the settings' look): the button shows labels[chosen] (`none_label`
// when chosen < 0). `available` NULL = all. `index` makes its element ids unique.
// Returns the index picked this frame (click, or Up / Down while open), else -1.
isize ui_dropdown(Ui *ui, u32 index, f32 width, f32 text_size, StringView tooltip,
                  const StringView *labels, const bool *available, isize count, isize chosen, StringView none_label);
void ui_command_button(Ui *ui, StringView command_id, StringView icon, ButtonStyle style, u32 index);
void ui_command_button_ex(Ui *ui, StringView command_id, StringView icon, bool with_label, ButtonStyle style, u32 index);
Clay_ElementDeclaration ui_card(Ui *ui, Clay_ElementId id);
// Vertically scrolling area. Inside a tab group it grows to fill the (fixed
// size) tab box; elsewhere it is `height` px tall (or fits its content when
// height <= 0). Must be evaluated inside CLAY(...) so the scroll offset is
// read for the element being opened.
Clay_ElementDeclaration ui_scroll_area(Ui *ui, Clay_ElementId id, f32 height);
// A thin scrollbar on the right of scroll container `id` (call inside it), shown
// when its content is taller than it; the thumb can be dragged. `z_index`: the
// container's layer (floating z-order is absolute: a dialog's content needs > 200).
void ui_scrollbar(Ui *ui, Clay_ElementId id, i16 z_index);
void ui_card_title(Ui *ui, StringView title);
// Card title with a "?" button at the right that explains the panel
// (l10n keys help.<topic>.title / help.<topic>.text); shown in tabs too.
void ui_card_title_help(Ui *ui, StringView title, StringView topic);
void ui_help_button(Ui *ui, StringView topic);

// ---- Pieces (board_view.c, winrate_graph.c, panels.c, layout.c) ----------------------------------

void board_view_element(Ui *ui);
void board_view_handle_input(Ui *ui);
// Before BeginDrawing: refresh the cached board layer and stone animations.
void board_view_prepare(Ui *ui);
void board_view_free(Ui *ui);
void winrate_graph_element(Ui *ui, f32 height);
void variation_tree_element(Ui *ui, f32 height);

// ---- Forms & dialogs (form.c) -------------------------------------------------------------------
typedef void (*ModalSection)(Ui *ui, void *user);
const Sexpr *ui_form(Ui *ui, const char *name);   // (form NAME ...) from forms.lisp
void form_render(Ui *ui, const Sexpr *form);
// Modal with title, scrolling form body and an optional footer (buttons).
void ui_modal(Ui *ui, const Sexpr *form, f32 width, ModalSection footer, void *user);
// Modal with any body (same header, close button, backdrop and animation).
void ui_modal_shell(Ui *ui, StringView title, f32 width, ModalSection body, ModalSection footer, void *user);
void engine_setup_dialog(Ui *ui);   // setup.c
void engine_setup_poll(Ui *ui);     // reload engines once an install finishes
// The same pop-up in a window of its own (app/window_link.h WindowUi): what it shows, its buttons, and the
// window's side taking what the app sent.
void engine_setup_state(Ui *ui, String *out);
bool engine_setup_call(Ui *ui, StringView name, StringView args);
void engine_setup_apply(Ui *ui, StringView state);
void update_dialog(Ui *ui);         // update_dialog.c
void console_dialog(Ui *ui);        // console_dialog.c
void custom_engines_field(Ui *ui);    // custom_engines.c: Settings -> Custom engines
i32 ui_form_tab_of(Ui *ui, const char *name, StringView type);   // form.c
void custom_engines_poll(Ui *ui);     // every frame
void custom_engines_shutdown(Ui *ui);
void custom_engines_state(Ui *ui, String *out);   // (as engine_setup_state)
bool custom_engines_call(Ui *ui, StringView name, StringView args);
void custom_engines_apply(Ui *ui, StringView state);
// Shows a pop-up as a window of its own where it can be one and the settings say so. False: it opens inside the app's window.
bool ui_show_dialog_window(Ui *ui, UiDialog dialog);
void panel_territory(Ui *ui);       // estimate_panels.c: territory estimate
void panel_confidence(Ui *ui);      // secure / likely / unclaimed bar
void panel_human_winrate(Ui *ui);   // the win chance for humans of a chosen strength
void update_dialog_poll(Ui *ui);    // opens it when the app asks
void ui_dialogs(Ui *ui);                           // renders the open dialog, if any
void ui_close_dialog(Ui *ui);
void panels_render(Ui *ui, StringView name);
bool layout_load(Ui *ui);    // (re)reads the layout file; keeps the old tree on errors
void layout_free(Ui *ui);
void layout_build(Ui *ui);   // hot-reloads, renders the tree and open dialogs
void layout_write_user(Ui *ui, StringView text);
// Uses a layout preset (layouts/NAME.lisp: the user's copy, else the built-in one)
// instead of layout.lisp until called with "" (no file is overwritten).
void layout_use_preset(Ui *ui, StringView name);
bool ui_show_coordinates(const Ui *ui);   // the layout's choice, else board.show_coordinates   // saves <config_dir>/layout.lisp and reloads it
void toolbar_switch(Ui *ui, StringView mode);      // slide to that toolbar mode
void toolbar_next(Ui *ui);
void markup_tools_register(Ui *ui);
void markup_tools_input(Ui *ui, const BoardGeometry *g);     // instead of playing moves, in Markup mode
void markup_tools_preview(Ui *ui, const BoardGeometry *g);   // the drag in progress
void markup_colors_element(Ui *ui);                          // (markup-colors): shading / pen palette
void markup_counts_element(Ui *ui);                          // (markup-counts): shaded points per colour

// layout_drag.c: drag panels / tabs and the sidebar dividers in the live window.
void layout_drag_update(Ui *ui);    // before the layout
void layout_drag_overlay(Ui *ui);   // after it (insertion marker, dragged label)
void layout_drag_stack_item(Ui *ui, Clay_ElementId id, isize index, const Sexpr *item);
void layout_drag_tab(Ui *ui, i32 index, StringView label);
void layout_drag_width_divider(Ui *ui, f32 width);
void layout_drag_height_handle(Ui *ui, isize index, f32 height, f32 gap);
f32 layout_drag_width(const Ui *ui, f32 width);
f32 ui_panel_height(const Ui *ui, f32 fallback);   // the panel's :height (live while being resized)
bool layout_component_exists(StringView name);
void layout_visit(const Sexpr *node, void (*visit)(const Sexpr *node, void *user), void *user);
