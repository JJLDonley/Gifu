#include "ui/ui.h"
#include "app/window_link.h"
#include "base/console.h"
#include "platform/os.h"

#include "base/log.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- Fonts ---------------------------------------------------------------------------------

typedef struct CjkOrder {
    const char *language;
    const char *faces[4];
} CjkOrder;

// Fallback order per UI language: the language's own glyph forms first.
static const CjkOrder CJK_ORDERS[] = {
    { "zh_CN", { "SC", "TC", "JP", "KR" } },
    { "zh_TW", { "TC", "SC", "JP", "KR" } },
    { "ja", { "JP", "SC", "TC", "KR" } },
    { "ko", { "KR", "SC", "TC", "JP" } },
    { "en", { "SC", "JP", "TC", "KR" } },
};

static i32 add_asset_face(Ui *ui, StringView relative, bool lazy) {
    String path = os_file_exists(relative) ? string_from(relative) : path_join(string_sv(&ui->app->assets_dir), relative);
    i32 id = font_cache_add_face(ui->fonts, string_sv(&path), lazy);
    string_free(&path);
    return id;
}

static void setup_fonts(Ui *ui) {
    const Theme *t = ui->theme;
    i32 cjk[4];
    const CjkOrder *order = &CJK_ORDERS[countof(CJK_ORDERS) - 1];
    for (i32 i = 0; i < (i32)countof(CJK_ORDERS); ++i) {
        if (sv_eq(string_sv(&ui->app->config.language), sv(CJK_ORDERS[i].language))) order = &CJK_ORDERS[i];
    }
    for (i32 i = 0; i < 4; ++i) {
        char rel[96];
        snprintf(rel, sizeof(rel), "fonts/cjk/NotoSansCJK%s-Regular.otf", order->faces[i]);
        cjk[i] = add_asset_face(ui, sv(rel), true);   // lazy: loaded on first missing glyph
    }
    i32 ui_face = add_asset_face(ui, string_sv(&t->fonts.ui), false);
    i32 bold_face = add_asset_face(ui, string_sv(&t->fonts.ui_bold), false);
    i32 mono_face = add_asset_face(ui, string_sv(&t->fonts.mono), false);
    i32 chain_ui[] = { ui_face, cjk[0], cjk[1], cjk[2], cjk[3] };
    i32 chain_bold[] = { bold_face, ui_face, cjk[0], cjk[1], cjk[2], cjk[3] };
    i32 chain_mono[] = { mono_face, ui_face, cjk[0], cjk[1], cjk[2], cjk[3] };
    font_cache_set_chain(ui->fonts, FONT_UI, chain_ui, countof(chain_ui));
    font_cache_set_chain(ui->fonts, FONT_UI_BOLD, chain_bold, countof(chain_bold));
    font_cache_set_chain(ui->fonts, FONT_MONO, chain_mono, countof(chain_mono));
    Clay_ResetMeasureTextCache();
}

// ---- Themes ---------------------------------------------------------------------------------

void ui_reload_themes(Ui *ui) {
    themes_free(&ui->themes);
    String builtin = path_join(string_sv(&ui->app->assets_dir), SV("themes"));
    String user = path_join(string_sv(&ui->app->config_dir), SV("themes"));
    StringView dirs[] = { string_sv(&builtin), string_sv(&user) };
    themes_load(&ui->themes, dirs, countof(dirs));
    string_free(&builtin);
    string_free(&user);
    log_info("loaded %td themes", ui->themes.len);
}

static void picture_load(Ui *ui, StringView file, Texture2D *out) {
    String path = os_file_exists(file) ? string_from(file) : path_join(string_sv(&ui->app->assets_dir), file);
    *out = LoadTexture(string_cstr(&path));
    if (out->id) {
        GenTextureMipmaps(out);
        SetTextureFilter(*out, TEXTURE_FILTER_TRILINEAR);
    } else {
        log_warn("picture: cannot read %s", string_cstr(&path));
    }
    string_free(&path);
}

// A picture's name in the settings is a file's: nothing that leaves its folder.
static bool picture_name_ok(StringView name) {
    if (!name.len || sv_eq(name, SV("theme"))) return false;
    for (isize i = 0; i < name.len; ++i) {
        char c = name.data[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) return false;
    }
    return true;
}

// The board's picture and the stones' pictures: the ones chosen in Settings -> Board
// (assets/textures/boards/<name>.png, assets/textures/stones/<name>-black.png and -white.png),
// else the theme's own board texture and drawn stones. Cheap when nothing changed: every frame.
void ui_sync_pictures(Ui *ui) {
    const Theme *t = ui->theme;
    const Config *c = &ui->app->config;
    String board = { 0 };
    ui->board_picture = picture_name_ok(string_sv(&c->board_picture));
    if (ui->board_picture) board = string_format("textures/boards/" SV_FMT ".png", SV_ARG(string_sv(&c->board_picture)));
    else if ((t->board.style == BOARD_STYLE_WOOD || t->board.style == BOARD_STYLE_IMAGE) && t->board.texture.len) board = string_from(string_sv(&t->board.texture));
    if (!sv_eq(string_sv(&ui->board_texture_for), string_sv(&board))) {
        if (ui->board_texture.id) UnloadTexture(ui->board_texture);
        ui->board_texture = (Texture2D){ 0 };
        if (board.len) picture_load(ui, string_sv(&board), &ui->board_texture);
        ui->pictures_version++;
        string_free(&ui->board_texture_for);
        ui->board_texture_for = string_from(string_sv(&board));
    }
    if (ui->board_picture && !ui->board_texture.id) ui->board_picture = false;   // (a picture that is not there: the theme's board)
    string_free(&board);

    StringView stones = picture_name_ok(string_sv(&c->stone_pictures)) ? string_sv(&c->stone_pictures) : SV("");
    if (!sv_eq(string_sv(&ui->stone_textures_for), stones)) {
        for (i32 i = 0; i < 2; ++i) {
            if (ui->stone_textures[i].id) UnloadTexture(ui->stone_textures[i]);
            ui->stone_textures[i] = (Texture2D){ 0 };
        }
        if (stones.len) {
            String black = string_format("textures/stones/" SV_FMT "-black.png", SV_ARG(stones));
            String white = string_format("textures/stones/" SV_FMT "-white.png", SV_ARG(stones));
            picture_load(ui, string_sv(&black), &ui->stone_textures[0]);
            picture_load(ui, string_sv(&white), &ui->stone_textures[1]);
            string_free(&black);
            string_free(&white);
        }
        string_free(&ui->stone_textures_for);
        ui->stone_textures_for = string_from(stones);
    }
}

void ui_apply_theme(Ui *ui, isize index) {
    if (index < 0 || index >= ui->themes.len) return;
    ui->theme_index = index;
    ui->theme = &ui->themes.items[index];
    const Theme *t = ui->theme;
    String cache = path_join(string_sv(&ui->app->config_dir), SV("cache"));
    background_build(&ui->background, t, string_sv(&ui->app->assets_dir), string_sv(&cache));
    string_free(&cache);

    ui_sync_pictures(ui);
    setup_fonts(ui);
    string_free(&ui->app->config.theme);
    ui->app->config.theme = string_from(string_sv(&t->id));
}

// ---- UI commands ----------------------------------------------------------------------------

#define UI(ctx) ((Ui *)(ctx))
static void cmd_coordinates(void *c) {
    Ui *ui = UI(c);
    if (ui->layout_coordinates >= 0) ui->layout_coordinates = !ui->layout_coordinates;   // this layout's choice, until it reloads
    else ui->app->config.show_coordinates = !ui->app->config.show_coordinates;
}
static bool shows_coordinates(const void *c) { return ui_show_coordinates((const Ui *)c); }
static void cmd_next_theme(void *c) { ui_apply_theme(UI(c), (UI(c)->theme_index + 1) % UI(c)->themes.len); }
static void cmd_zoom_in(void *c) {
    UI(c)->app->config.ui_scale = MIN(UI(c)->app->config.ui_scale + 0.1f, 3.0f);
    Clay_ResetMeasureTextCache();
}
static void cmd_zoom_out(void *c) {
    UI(c)->app->config.ui_scale = MAX(UI(c)->app->config.ui_scale - 0.1f, 0.5f);
    Clay_ResetMeasureTextCache();
}
// The pop-ups that open as a window of their own (app/window_link.h WindowKind), by their window's name.
static const struct { UiDialog dialog; const char *window; } DIALOG_WINDOWS[] = {
    { UI_DIALOG_REPORT, "report" }, { UI_DIALOG_SETTINGS, "settings" }, { UI_DIALOG_NEW_GAME, "new_game" },
    { UI_DIALOG_GAME_INFO, "game_info" }, { UI_DIALOG_KOMI, "komi" }, { UI_DIALOG_CONSOLE, "console" },
    { UI_DIALOG_UPDATE, "update" }, { UI_DIALOG_SETUP, "setup" }, { UI_DIALOG_PROFILE, "profile" },
    { UI_DIALOG_THEME_EDITOR, "theme_editor" }, { UI_DIALOG_LAYOUT_EDITOR, "layout_editor" },
};
static StringView dialog_window(UiDialog dialog) {
    for (isize i = 0; i < countof(DIALOG_WINDOWS); ++i) {
        if (DIALOG_WINDOWS[i].dialog == dialog) return sv(DIALOG_WINDOWS[i].window);
    }
    return SV("");
}
static UiDialog window_dialog(StringView window) {
    for (isize i = 0; i < countof(DIALOG_WINDOWS); ++i) {
        if (sv_eq(window, sv(DIALOG_WINDOWS[i].window))) return DIALOG_WINDOWS[i].dialog;
    }
    return UI_DIALOG_NONE;
}
// Open: inside the app's window, or as a window of its own.
static bool dialog_shown(const Ui *ui, UiDialog dialog) {
    StringView window = dialog_window(dialog);
    return ui->dialog == dialog || (window.len && app_window_open(ui->app, window));
}
// As a window of its own (Settings: "Open pop-ups as separate windows"), where that pop-up can be one. A run
// that saves a picture of the app's window and ends keeps its pop-ups in that picture.
bool ui_show_dialog_window(Ui *ui, UiDialog dialog) {
    App *app = ui->app;
    StringView window = dialog_window(dialog);
    if (!window.len) return false;
    if (app_window_open(app, window)) return true;
    bool pictured = app->options.screenshot.len && !app->options.window_screenshot.len;
    return app->config.popup_windows && !pictured && ui->dialog != dialog && app_window_show(app, window);
}
static void open_dialog(Ui *ui, UiDialog dialog) {
    App *app = ui->app;
    StringView window = dialog_window(dialog);
    if (window.len && app_window_open(app, window)) {   // again closes it, as it does inside the app's window
        app_window_close(app, window);
        return;
    }
    if (ui_show_dialog_window(ui, dialog)) return;
    ui->dialog = ui->dialog == dialog ? UI_DIALOG_NONE : dialog;
    ui->focus_id = 0;
    anim_set(&ui->anim, CLAY_ID("ModalDialog").id, 0.0f);   // replay the open animation
}
static void cmd_settings(void *c) { open_dialog(UI(c), UI_DIALOG_SETTINGS); }
static void cmd_console(void *c) { open_dialog(UI(c), UI_DIALOG_CONSOLE); UI(c)->console_follow = true; }
static bool console_shown(const void *c) { return dialog_shown((const Ui *)c, UI_DIALOG_CONSOLE); }
static bool settings_shown(const void *c) { return dialog_shown((const Ui *)c, UI_DIALOG_SETTINGS); }
static void cmd_new_game(void *c) { open_dialog(UI(c), UI_DIALOG_NEW_GAME); }
static void cmd_theme_editor(void *c) {
    Ui *ui = UI(c);
    if (app_window_open(ui->app, SV("theme_editor"))) app_window_close(ui->app, SV("theme_editor"));   // again closes it
    else if (!ui_show_dialog_window(ui, UI_DIALOG_THEME_EDITOR)) theme_editor_open(ui);
}
static void cmd_layout_editor(void *c) {
    Ui *ui = UI(c);
    if (app_window_open(ui->app, SV("layout_editor"))) app_window_close(ui->app, SV("layout_editor"));   // again closes it
    else if (ui_show_dialog_window(ui, UI_DIALOG_LAYOUT_EDITOR)) layout_editor_tell(ui);   // (which layout is in use)
    else layout_editor_open(ui);
}
static bool layout_editor_shown(const void *c) { return dialog_shown((const Ui *)c, UI_DIALOG_LAYOUT_EDITOR); }
static bool theme_editor_shown(const void *c) { return dialog_shown((const Ui *)c, UI_DIALOG_THEME_EDITOR); }
static void cmd_deep_report(void *c) { open_dialog(UI(c), UI_DIALOG_REPORT); }
static void cmd_profile(void *c) {
    open_dialog(UI(c), UI_DIALOG_PROFILE);
    App *app = UI(c)->app;   // first look: build it (cached games load at once)
    if (dialog_shown(UI(c), UI_DIALOG_PROFILE) && !app->profile_ready && app->config.profile_names.len && app->config.profile_folder.len) {
        app_profile_build(app);
    }
}
static bool profile_shown(const void *c) { return ((const Ui *)c)->dialog == UI_DIALOG_PROFILE; }
static bool deep_report_shown(const void *c) { return dialog_shown((const Ui *)c, UI_DIALOG_REPORT); }
static bool deep_report_allowed(const void *c) { return !app_eval_hidden(((const Ui *)c)->app); }
static void cmd_game_info(void *c) {
    if (!dialog_shown(UI(c), UI_DIALOG_GAME_INFO)) app_game_info_load(UI(c)->app);   // fresh copy of the SGF root
    open_dialog(UI(c), UI_DIALOG_GAME_INFO);
}
static void cmd_komi(void *c) {
    if (!dialog_shown(UI(c), UI_DIALOG_KOMI)) app_game_info_load(UI(c)->app);
    open_dialog(UI(c), UI_DIALOG_KOMI);
}
static void cmd_setup(void *c) {
    UI(c)->setup_init = false;   // re-check what is installed
    open_dialog(UI(c), UI_DIALOG_SETUP);
}
// Analysis -> Custom engines...: Settings, at its Custom engines tab (opened, or brought there when it is open).
static void cmd_custom_engines(void *c) {
    Ui *ui = UI(c);
    i32 tab = ui_form_tab_of(ui, "settings", SV("custom_engines"));
    ui->custom.loaded = false;   // read the list again
    ui->form_tab = tab;
    if (!dialog_shown(ui, UI_DIALOG_SETTINGS)) open_dialog(ui, UI_DIALOG_SETTINGS);
    if (app_window_open(ui->app, SV("settings"))) {   // in a window of its own: that window goes to the tab
        char text[32];
        snprintf(text, sizeof(text), "tab %d", tab);
        app_window_tell(ui->app, SV("settings"), sv(text));
    }
}
static void cmd_branches(void *c) { UI(c)->app->config.show_branches = !UI(c)->app->config.show_branches; }
static bool shows_branches(const void *c) { return ((const Ui *)c)->app->config.show_branches; }
// Cycles none -> last move -> last 5 -> last 10 -> all.
static void cmd_move_numbers(void *c) {
    static const i32 STEPS[] = { 0, 1, 5, 10, -1 };
    i32 *mode = &UI(c)->app->config.move_numbers, next = 0;
    for (i32 i = 0; i < countof(STEPS); ++i) {
        if (STEPS[i] == *mode) next = STEPS[(i + 1) % countof(STEPS)];
    }
    *mode = next;
    app_set_status(UI(c)->app, next == 0 ? "Move numbers: none" : next < 0 ? "Move numbers: all" : "Move numbers: last %d", next);
}
static bool shows_move_numbers(const void *c) { return ((const Ui *)c)->app->config.move_numbers != 0; }
// R: start selecting a region, or clear the current one.
static void cmd_region(void *c) {
    Ui *ui = UI(c);
    if (ui->app->region.active || ui->region_select) {
        ui->region_select = ui->region_dragging = false;
        if (ui->app->region.active) app_set_region(ui->app, (BoardRegion){ 0 });
        return;
    }
    ui->region_select = true;
    app_set_status(ui->app, "Drag a rectangle on the board to limit analysis to it");
}
static bool region_on(const void *c) { return ((const Ui *)c)->app->region.active || ((const Ui *)c)->region_select; }

static void cmd_menu(void *c) { UI(c)->open_menu = UI(c)->open_menu >= 0 ? -1 : 0; }

// Cycles the first tabs component in the layout.
static void cmd_next_tab(void *c) { UI(c)->tab_selected[0]++; }
static void cmd_debug(void *c) {
    UI(c)->debug = !UI(c)->debug;
    Clay_SetDebugModeEnabled(UI(c)->debug);
}

static void cmd_check_updates(void *c) { app_updates_check(UI(c)->app); }
static bool update_pending(const void *c) { return app_update_pending(((const Ui *)c)->app); }
static void cmd_website(void *c) {
    UNUSED(c);
    os_open_url(SV("https://github.com/JJLDonley/Gifu"));
}

// The interface's part in the pop-ups' own windows (app/window_link.h WindowUi).
static void window_ui_state(void *c, const WindowKind *kind, String *out) {
    if (sv_eq(sv(kind->name), SV("setup"))) engine_setup_state(UI(c), out);
    else if (sv_eq(sv(kind->name), SV("settings"))) custom_engines_state(UI(c), out);   // (its Custom engines tab)
}
static bool window_ui_call(void *c, StringView name, StringView args) {
    return engine_setup_call(UI(c), name, args) || custom_engines_call(UI(c), name, args) || theme_editor_call(UI(c), name, args) ||
           layout_editor_call(UI(c), name, args);
}
// A pop-up's own window is gone: an unsaved theme goes with it, as Cancel does inside the app's window.
static void window_ui_closed(void *c, const WindowKind *kind) {
    if (sv_eq(sv(kind->name), SV("theme_editor")) && UI(c)->dialog != UI_DIALOG_THEME_EDITOR) theme_editor_cancel(UI(c));
    if (sv_eq(sv(kind->name), SV("layout_editor")) && UI(c)->dialog != UI_DIALOG_LAYOUT_EDITOR) layout_editor_close(UI(c));
}
static void window_ui_apply(void *c, StringView state) {
    if (UI(c)->dialog == UI_DIALOG_SETUP) engine_setup_apply(UI(c), state);
    else if (UI(c)->dialog == UI_DIALOG_SETTINGS) custom_engines_apply(UI(c), state);
}
// "tab N": the tabbed pop-up in this window goes to that tab, and the window comes to the front.
static void window_ui_tell(void *c, StringView text) {
    i64 tab = 0;
    StringView word = sv_chop_token(&text);
    if (sv_eq(word, SV("layout"))) {   // the layout changed in the app (Customize layout's own window)
        layout_editor_told(UI(c), text);
    } else if (sv_eq(word, SV("tab")) && sv_parse_i64(sv_trim(text), &tab) && tab >= 0 && tab < 32) {
        UI(c)->form_tab = (i32)tab;
        UI(c)->custom.loaded = false;
        SetWindowFocused();
    }
}

static void register_ui_commands(Ui *ui) {
    CommandDef defs[] = {
        { "view.coordinates", "Coordinates", "Coords", cmd_coordinates, NULL, shows_coordinates, ui },
        { "view.next_theme", "Next theme", "Theme", cmd_next_theme, NULL, NULL, ui },
        { "view.zoom_in", "Zoom in", "+", cmd_zoom_in, NULL, NULL, ui },
        { "view.zoom_out", "Zoom out", "-", cmd_zoom_out, NULL, NULL, ui },
        { "view.debug", "Layout debugger", "Debug", cmd_debug, NULL, NULL, ui },
        { "view.settings", "Settings", "Settings", cmd_settings, NULL, settings_shown, ui },
        { "view.console", "Console", "Console", cmd_console, NULL, console_shown, ui },
        { "file.new", "New game", "New", cmd_new_game, NULL, NULL, ui },
        { "game.info", "Game info…", "Info", cmd_game_info, NULL, NULL, ui },
        { "game.komi", "Komi…", "Komi", cmd_komi, NULL, NULL, ui },
        { "view.theme_editor", "Edit theme…", "Theme", cmd_theme_editor, NULL, theme_editor_shown, ui },
        { "view.layout_editor", "Customize layout…", "Layout", cmd_layout_editor, NULL, layout_editor_shown, ui },
        { "analysis.report", "Deep report", "Deep report", cmd_deep_report, deep_report_allowed, deep_report_shown, ui },
        { "analysis.profile", "My profile…", "Profile", cmd_profile, NULL, profile_shown, ui },
        { "engine.setup", "Download engines…", "Setup", cmd_setup, NULL, NULL, ui },
        { "engine.custom", "Custom engines…", "Custom", cmd_custom_engines, NULL, NULL, ui },
        { "help.check_updates", "Check for updates…", "Updates", cmd_check_updates, NULL, NULL, ui, update_pending },
        { "help.website", "Gifu on GitHub", "GitHub", cmd_website, NULL, NULL, ui },
        { "view.next_tab", "Next tab", "Tab", cmd_next_tab, NULL, NULL, ui },
        { "view.menu", "Menu", "Menu", cmd_menu, NULL, NULL, ui },
        { "analysis.region", "Analyze region", "Region", cmd_region, NULL, region_on, ui },
        { "view.move_numbers", "Move numbers", "123", cmd_move_numbers, NULL, shows_move_numbers, ui },
        { "view.branches", "Branch moves", "Branches", cmd_branches, NULL, shows_branches, ui },
    };
    command_register_all(&ui->app->commands, defs, countof(defs));
}

// ---- Lifecycle ----------------------------------------------------------------------------------

// Clay reports errors once per occurrence, often every frame: log at most once a
// second, with what the UI was doing (enough to find the cause from a user's log).
static void clay_error(Clay_ErrorData error) {
    static f64 last;
    static i32 suppressed;
    f64 now = GetTime();
    if (now - last < 1.0) {
        suppressed++;
        return;
    }
    last = now;
    const Ui *ui = error.userData;
    if (!ui || !ui->app) {
        log_warn("clay: %.*s", (int)error.errorText.length, error.errorText.chars);
        return;
    }
    const App *app = ui->app;
    log_warn("clay: %.*s [type %d; %d more in the last second; window %dx%d%s; dialog %d, menu %d, drag %d; sync %s; %d moves]",
             (int)error.errorText.length, error.errorText.chars, (int)error.errorType, suppressed, GetScreenWidth(), GetScreenHeight(),
             IsWindowMinimized() ? " minimized" : "", (int)ui->dialog, ui->open_menu, (int)ui->layout_drag.kind,
             app->board_sync ? "on" : app->area_picker ? "picking" : "off", app->tree->current->move_number);
    suppressed = 0;
    static i32 traces;
    if (traces++ < 3) os_log_backtrace();   // where it came from (the first few times)
}

// Warns about layout nodes / command ids that nothing registered.
typedef struct RefCheck {
    CommandRegistry *commands;
    i32 missing;
} RefCheck;

static void check_node(const Sexpr *node, void *user) {
    RefCheck *rc = user;
    StringView head = sexpr_head(node);
    if (!layout_component_exists(head)) {
        log_warn("layout:%d: unknown component '" SV_FMT "'", node->line, SV_ARG(head));
        rc->missing++;
    }
    bool is_button = sv_eq(head, SV("button")), is_menu = sv_eq(head, SV("menu")) || sv_eq(head, SV("board-menu"));
    if (!is_button && !is_menu) return;
    const Sexpr *first = sexpr_next_arg(node, NULL);
    for (const Sexpr *a = is_menu && first ? sexpr_next_arg(node, first) : first; a; a = is_button ? NULL : sexpr_next_arg(node, a)) {
        if (sv_eq(a->text, SV("-")) || command_find(rc->commands, a->text)) continue;
        log_warn("layout:%d: unknown command '" SV_FMT "'", a->line, SV_ARG(a->text));
        rc->missing++;
    }
}

static void validate_command_refs(Ui *ui) {
    RefCheck rc = { &ui->app->commands, 0 };
    layout_visit(ui->layout_root, check_node, &rc);
    vec_foreach(KeyBinding, kb, &ui->app->keymap.bindings) {
        if (!command_find(rc.commands, string_sv(&kb->command))) log_warn("keymap: unknown command '%s'", string_cstr(&kb->command)), rc.missing++;
    }
    // (command ID) buttons in forms.lisp.
    for (const Sexpr *form = ui->forms_root ? ui->forms_root->first : NULL; form; form = form->next) {
        for (const Sexpr *sec = sexpr_next_child(form, NULL); sec; sec = sexpr_next_child(form, sec)) {
            for (const Sexpr *f = sexpr_next_child(sec, NULL); f; f = sexpr_next_child(sec, f)) {
                const Sexpr *id = sexpr_is_list(f, "command") ? sexpr_next_arg(f, NULL) : NULL;
                if (id && !command_find(rc.commands, id->text)) {
                    log_warn("forms: unknown command '" SV_FMT "'", SV_ARG(id->text));
                    rc.missing++;
                }
            }
        }
    }
    vec_foreach(KvEntry, e, &ui->app->icons.entries) {
        StringView rest = e->value;
        if (sv_starts_with(e->key, SV("setting."))) {   // setting.<command> = <setting> ...
            StringView setting = sv_chop_token(&rest);
            if (!command_find(rc.commands, sv_drop(e->key, 8))) log_warn("icons:%d: unknown command '" SV_FMT "'", e->line, SV_ARG(sv_drop(e->key, 8))), rc.missing++;
            if (!config_field(setting)) log_warn("icons:%d: unknown setting '" SV_FMT "'", e->line, SV_ARG(setting)), rc.missing++;
            continue;
        }
        if (sv_eq(e->key, SV("names_setting"))) {   // a list of command ids
            for (StringView id = sv_chop_token(&rest); id.len; id = sv_chop_token(&rest)) {
                if (!command_find(rc.commands, id)) log_warn("icons:%d: unknown command '" SV_FMT "'", e->line, SV_ARG(id)), rc.missing++;
            }
            continue;
        }
        StringView name = sv_chop_char(&rest, ' ');
        if (!command_find(rc.commands, e->key)) log_warn("icons:%d: unknown command '" SV_FMT "'", e->line, SV_ARG(e->key)), rc.missing++;
        if (icon_find(name) < 0) log_warn("icons:%d: unknown icon '" SV_FMT "'", e->line, SV_ARG(name)), rc.missing++;
    }
    if (rc.missing == 0) log_info("data: all layout components and command references resolve");
}

bool ui_init(Ui *ui, App *app) {
    *ui = (Ui){ .app = app, .hover_candidate = -1, .hover_list_candidate = -1, .open_menu = -1, .board_menu = -1,
                .console_show = 0x1F & ~(1u << 3), .console_follow = true };   // every kind but the analysis stream
    ui->frame.default_block_size = 512 * 1024;
    ui->fonts = font_cache_create();

    ui_reload_themes(ui);

    String forms_path = path_join(string_sv(&app->assets_dir), SV("data/forms.lisp"));
    String forms_text = { 0 };
    Sexpr *forms = NULL;
    SexprError err = { 0 };
    if (!os_read_file(string_sv(&forms_path), &forms_text)) {
        log_error("cannot read %s", string_cstr(&forms_path));
    } else if (!sexpr_parse(&ui->forms_arena, string_sv(&forms_text), &forms, &err)) {
        log_error("%s:%d:%d: %s", string_cstr(&forms_path), err.line, err.column, err.message);
    } else {
        ui->forms_root = forms;
    }
    string_free(&forms_text);
    string_free(&forms_path);
    ui->language_version = app->language_version;

    ui->layout_preset = string_from(string_sv(&app->config.analysis_layout));   // the startup layout (no flash of layout.lisp)
    if (!layout_load(ui) && ui->layout_preset.len) {   // no such preset: layout.lisp
        string_free(&ui->layout_preset);
        layout_load(ui);
    }

    Clay_SetMaxElementCount(16384);
    u32 memory_size = Clay_MinMemorySize();
    ui->clay_memory = malloc(memory_size);
    if (!ui->clay_memory) abort();
    Clay_Arena arena = Clay_CreateArenaWithCapacityAndMemory(memory_size, ui->clay_memory);
    Clay_Initialize(arena, (Clay_Dimensions){ (f32)GetScreenWidth(), (f32)GetScreenHeight() }, (Clay_ErrorHandler){ clay_error, ui });
    Clay_SetMeasureTextFunction(clay_measure_text, ui->fonts);
    // Culling drops off-screen clip containers but not their scrolled children,
    // which then render unclipped. The layout is small, so render everything.
    Clay_SetCullingEnabled(false);

    isize theme = themes_find(&ui->themes, string_sv(&app->config.theme));
    ui_apply_theme(ui, theme >= 0 ? theme : 0);
    register_ui_commands(ui);
    markup_tools_register(ui);
    ui->markup_tool = MARK_TOOL_TRIANGLE;
    validate_command_refs(ui);

    // First run: no usable engine -> offer the downloads right away.
    bool any_engine = false;
    vec_foreach(EngineProfile, p, &app->engine_profiles) any_engine |= engine_profile_available(p);
    if (!any_engine && !sv_eq(app->options.engine, SV("none")) && !app->options.window.len) ui->dialog = UI_DIALOG_SETUP;
    if (app->options.window.len) ui->dialog = window_dialog(app->options.window);   // a pop-up's own window: that pop-up
    app->window_ui = (WindowUi){ ui, window_ui_state, window_ui_call, window_ui_apply, window_ui_tell, window_ui_closed };
    ui->console_follow = true;
    return true;
}

void ui_shutdown(Ui *ui) {
    ui->app->window_ui = (WindowUi){ 0 };
    console_clear();   // the console's lines (View -> Console)
    for (i32 i = 0; i < (i32)countof(ui->number_fields); ++i) text_edit_free(&ui->number_fields[i].edit);
    theme_editor_cancel(ui);
    layout_editor_close(ui);
    text_edit_free(&ui->layout_editor.preset_name);
    text_edit_free(&ui->theme_editor.name);
    text_edit_free(&ui->theme_editor.hex);
    text_edit_free(&ui->console_input);
    custom_engines_shutdown(ui);
    if (ui->installer.started) {   // stop a running download cleanly
        installer_cancel(&ui->installer);
        installer_finish(&ui->installer);
    }
    board_view_free(ui);
    background_free(&ui->background);
    if (ui->board_texture.id) UnloadTexture(ui->board_texture);
    string_free(&ui->board_texture_for);
    for (i32 i = 0; i < 2; ++i) {
        if (ui->stone_textures[i].id) UnloadTexture(ui->stone_textures[i]);
    }
    string_free(&ui->stone_textures_for);
    ui_sound_shutdown(ui);
    font_cache_destroy(ui->fonts);
    themes_free(&ui->themes);
    layout_free(ui);
    arena_free(&ui->forms_arena);
    text_edit_free(&ui->comment);
    for (i32 i = 0; i < ui->form_edit_count; ++i) text_edit_free(&ui->form_edits[i]);
    arena_free(&ui->frame);
    free(ui->clay_memory);
}

// ---- Frame ----------------------------------------------------------------------------------------

static u8 current_mods(void) {
    u8 mods = 0;
    if (IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL)) mods |= KEYMOD_CTRL;
    if (IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT)) mods |= KEYMOD_SHIFT;
    if (IsKeyDown(KEY_LEFT_ALT) || IsKeyDown(KEY_RIGHT_ALT)) mods |= KEYMOD_ALT;
    if (IsKeyDown(KEY_LEFT_SUPER) || IsKeyDown(KEY_RIGHT_SUPER)) mods |= KEYMOD_SUPER;
    return mods;
}

// Holding a key repeats only commands that step (moves, zoom, undo): a held Space
// or Ctrl+S must not toggle analysis on and off, or save again and again.
static bool key_repeats(StringView id) {
    return sv_starts_with(id, SV("nav.")) || sv_starts_with(id, SV("view.zoom_")) || sv_eq(id, SV("edit.undo")) ||
           sv_eq(id, SV("edit.redo"));
}

// Settings -> Keys is waiting for a key: the next chord (modifiers + a key) is
// bound to the command, Escape cancels. Nothing else sees the keyboard meanwhile.
static void capture_key(Ui *ui) {
    for (i32 button = 2; button <= 6; ++button) {   // a mouse button (middle, thumb buttons) binds like a key
        if (!IsMouseButtonPressed(button)) continue;
        app_keymap_bind(ui->app, sv(ui->key_capture), (KeyChord){ KEY_MOUSE_BASE + button, current_mods() }, ui->key_capture_add);
        ui->key_capture[0] = 0;
        return;
    }
    for (i32 key = GetKeyPressed(); key; key = GetKeyPressed()) {
        if (key == KEY_ESCAPE) {
            ui->key_capture[0] = 0;
            app_set_status(ui->app, "Key not changed");
            return;
        }
        bool modifier = (key >= KEY_LEFT_SHIFT && key <= KEY_RIGHT_SUPER);
        if (modifier) continue;   // wait for the key that goes with them
        KeyChord chord = { key, current_mods() }, parsed;
        char text[64];
        key_chord_format(chord, text, (i32)sizeof(text));
        if (!key_chord_parse(sv(text), &parsed) || parsed.key != chord.key) {   // e.g. keypad keys: not in the key names
            app_set_status(ui->app, "That key cannot be bound: try another");
            continue;
        }
        app_keymap_bind(ui->app, sv(ui->key_capture), chord, ui->key_capture_add);
        ui->key_capture[0] = 0;
        return;
    }
}

// One key chord, from the keyboard or injected (--press): what the keymap says it
// runs, with the same rules either way. `first`: the press itself (not auto-repeat).
// Each press is logged with what it did, so a key that "does nothing" says why.
static void handle_chord(Ui *ui, KeyChord chord, bool first) {
    App *app = ui->app;
    char text[64];
    key_chord_format(chord, text, (i32)sizeof(text));
    bool escape = chord.key == KEY_ESCAPE && chord.mods == 0;
    if (ui->dropdown_open) {   // an open dropdown list has the keyboard (in a dialog or the toolbar)
        if (escape && first) ui->dropdown_open = 0;
        if (first) log_info("key %s: %s", text, escape ? "closes the dropdown" : "for the open dropdown");
        return;
    }
    // (The report as a window of its own leaves the keys to the game: its arrow keys move through it in the app.)
    bool report_window = app->options.window.len && ui->dialog == UI_DIALOG_REPORT && !escape;
    if (ui->dialog != UI_DIALOG_NONE && !report_window) {   // a dialog has the keyboard: Escape closes it
        // ... except the zoom keys (Ctrl+= / Ctrl+-): resizing the interface is useful exactly when a dialog is too
        // big or too small for the window.
        const KeyBinding *zb = escape ? NULL : keymap_lookup(&app->keymap, chord);
        if (zb && sv_starts_with(string_sv(&zb->command), SV("view.zoom_"))) {
            command_execute(&app->commands, string_sv(&zb->command));
            if (first) log_info("key %s: " SV_FMT " (dialog open)", text, SV_ARG(string_sv(&zb->command)));
            return;
        }
        if (escape && first) ui_close_dialog(ui);
        if (first) log_info("key %s: %s", text, escape ? "closes the dialog" : "ignored (a dialog is open)");
        return;
    }
    if (escape && first) {
        ui->theme_menu_open = false;
        ui->open_menu = -1;
        ui->region_select = ui->region_dragging = false;
    }
    const KeyBinding *b = keymap_lookup(&app->keymap, chord);
    if (!b) {
        if (first && !escape) log_info("key %s: not bound", text);
        return;
    }
    StringView id = string_sv(&b->command);
    if (!first && !key_repeats(id)) return;
    const CommandDef *cmd = command_find(&app->commands, id);
    if (!cmd) {
        if (first) log_warn("key %s: unknown command '" SV_FMT "'", text, SV_ARG(id));
        return;
    }
    if (!command_is_enabled(&app->commands, cmd)) {
        if (first) {
            char key[128];
            snprintf(key, sizeof(key), "command.%s", cmd->id);
            app_set_status(app, SV_FMT ": not available right now", SV_ARG(app_tr(app, key, cmd->label)));   // never silently ignored
            log_info("key %s: %s is not available now", text, cmd->id);
        }
        return;
    }
    command_execute(&app->commands, id);
    if (first) log_info("key %s: %s%s", text, cmd->id, cmd->checked ? (command_is_checked(&app->commands, cmd) ? " (on)" : " (off)") : "");
}

// --state-log: one JSON line of what keys can change (every command's enabled / on
// state, the position, dialog, menus, theme, toolbar, status), for checking keys.
static void log_state(Ui *ui, const char *label) {
    App *app = ui->app;
    if (!app->options.state_log.len) return;
    String s = string_format("{\"label\":\"%s\",\"t\":%.2f,\"move\":%d,\"node\":\"%p\",\"dialog\":%d,\"menu\":%d,"
                             "\"theme\":\"%s\",\"scale\":%.2f,\"toolbar\":\"%s\",\"play_layout\":%d,\"stones\":%d,\"debug\":%d,\"tab\":%d,\"analysis_on\":%d,\"status\":\"",
                             label, GetTime(), app->tree->current->move_number, (void *)app->tree->current, (int)ui->dialog, ui->open_menu,
                             string_cstr(&app->config.theme), app->config.ui_scale, ui->toolbar_mode, app->play_layout,
                             board_stone_count(&app->tree->current->board, STONE_BLACK) + board_stone_count(&app->tree->current->board, STONE_WHITE),
                             ui->debug, ui->tab_selected[0], app->analysis_enabled);
    for (isize i = 0; i < app->status_message.len; ++i) {
        char c = app->status_message.data[i];
        if (c == '"' || c == '\\') string_push(&s, SV("\\"));
        if ((u8)c >= 32) string_push(&s, (StringView){ &c, 1 });
    }
    string_push(&s, SV("\",\"commands\":{"));
    bool comma = false;
    vec_foreach(CommandDef, cmd, &app->commands.commands) {
        string_pushf(&s, "%s\"%s\":[%d,%d]", comma ? "," : "", cmd->id, command_is_enabled(&app->commands, cmd),
                     command_is_checked(&app->commands, cmd));
        comma = true;
    }
    string_push(&s, SV("}}\n"));
    String old = { 0 };
    if (!os_read_file(app->options.state_log, &old)) old = string_from(SV(""));   // first line
    string_push(&old, string_sv(&s));
    if (!os_write_file(app->options.state_log, string_sv(&old))) log_warn("cannot write the state log");
    string_free(&old);
    string_free(&s);
}

// --press CHORD@SECONDS[+WAIT]: injected presses (key testing). The state is logged
// just before, 0.3 s after and WAIT s after (default 0.8; engine work needs longer).
static void inject_keys(Ui *ui) {
    const AppOptions *o = &ui->app->options;
    f64 now = GetTime();
    for (i32 i = 0; i < o->press_count && i < (i32)countof(ui->press_state); ++i) {
        StringView spec = o->press[i];
        isize at = sv_find_char(spec, '@');
        StringView name = at >= 0 ? sv_take(spec, at) : spec;
        StringView times = at >= 0 ? sv_drop(spec, at + 1) : SV("0");
        isize plus = sv_find_char(times, '+');
        char buf[32];
        snprintf(buf, sizeof(buf), SV_FMT, SV_ARG(plus >= 0 ? sv_take(times, plus) : times));
        f64 when = atof(buf), wait = 0.8;
        if (plus >= 0) {
            snprintf(buf, sizeof(buf), SV_FMT, SV_ARG(sv_drop(times, plus + 1)));
            wait = atof(buf);
        }
        KeyChord chord;
        if (!key_chord_parse(name, &chord)) continue;
        char label[64];
        u8 *st = &ui->press_state[i];
        if (*st == 0 && now >= when) {
            *st = 1;
            snprintf(label, sizeof(label), "before %d " SV_FMT, i, SV_ARG(name));
            log_state(ui, label);
            handle_chord(ui, chord, true);
        } else if (*st == 1 && now >= when + 0.3) {
            *st = 2;
            snprintf(label, sizeof(label), "after %d " SV_FMT, i, SV_ARG(name));
            log_state(ui, label);
        } else if (*st == 2 && now >= when + wait) {
            *st = 3;
            snprintf(label, sizeof(label), "later %d " SV_FMT, i, SV_ARG(name));
            log_state(ui, label);
        }
    }
}

static void handle_keys(Ui *ui) {
    App *app = ui->app;
    if (ui->key_capture[0] && ui->dialog == UI_DIALOG_NONE) ui->key_capture[0] = 0;   // Settings closed meanwhile
    if (ui->key_capture[0]) {
        capture_key(ui);
        return;
    }
    inject_keys(ui);
    if (ui->focus_id) return;   // a text input owns the keyboard
    u8 mods = current_mods();
    if (IsKeyPressed(KEY_ESCAPE) && !keymap_lookup(&app->keymap, (KeyChord){ KEY_ESCAPE, mods })) handle_chord(ui, (KeyChord){ KEY_ESCAPE, mods }, true);
    // Collect first: a command may change the keymap (Settings -> Keys -> Reset all keys).
    KeyChord chords[16];
    bool firsts[16];
    i32 n = 0;
    vec_foreach(KeyBinding, b, &app->keymap.bindings) {
        if (b->chord.mods != mods || n == 16) continue;
        if (key_chord_is_mouse(b->chord.key)) {   // a mouse button: the press only, no auto-repeat
            if (IsMouseButtonPressed(b->chord.key - KEY_MOUSE_BASE)) chords[n] = b->chord, firsts[n++] = true;
            continue;
        }
        bool pressed = IsKeyPressed(b->chord.key);
        if (pressed || IsKeyPressedRepeat(b->chord.key)) chords[n] = b->chord, firsts[n++] = pressed;
    }
    for (i32 i = 0; i < n; ++i) handle_chord(ui, chords[i], firsts[i]);
}

// Wheel scrolling: each notch moves the innermost hovered scroll container's
// target by ~3 lines; the position eases towards the target every frame.
static void smooth_scroll(Ui *ui) {
    const f32 NOTCH = 60.0f * ui->scale;
    if (ui->wheel != 0.0f) {
        // Innermost hovered container that can actually scroll vertically.
        Clay_ElementIdArray over = Clay_GetPointerOverIds();
        u32 found = 0;
        for (i32 i = over.length - 1; i >= 0 && !found; --i) {
            Clay_ElementId id = over.internalArray[i];   // the Get() accessor is private to clay.h
            Clay_ScrollContainerData data = Clay_GetScrollContainerData(id);
            if (data.found && data.config.vertical && data.contentDimensions.height > data.scrollContainerDimensions.height + 1) {
                found = id.id;
                if (ui->scroll_id != found || fabsf(data.scrollPosition->y - ui->scroll_last) > 1.0f) {
                    ui->scroll_target = data.scrollPosition->y;   // new container, or moved by a drag
                }
                ui->scroll_id = found;
                f32 min_y = -(data.contentDimensions.height - data.scrollContainerDimensions.height);
                ui->scroll_target = CLAMP(ui->scroll_target + ui->wheel * NOTCH, min_y, 0.0f);
            }
        }
        // A row that does not fit (the toolbar): the wheel moves it sideways.
        for (i32 i = over.length - 1; i >= 0 && !found; --i) {
            Clay_ScrollContainerData data = Clay_GetScrollContainerData(over.internalArray[i]);
            if (!data.found || data.config.vertical || !data.config.horizontal) continue;
            f32 overflow = data.contentDimensions.width - data.scrollContainerDimensions.width;
            if (overflow <= 1.0f) continue;
            data.scrollPosition->x = CLAMP(data.scrollPosition->x + ui->wheel * NOTCH, -overflow, 0.0f);
            found = 1;
        }
    }
    if (!ui->scroll_id) return;
    Clay_ElementId target = { .id = ui->scroll_id };
    Clay_ScrollContainerData data = Clay_GetScrollContainerData(target);
    if (!data.found) {
        ui->scroll_id = 0;
        return;
    }
    f32 *y = &data.scrollPosition->y;
    if (fabsf(*y - ui->scroll_last) > 1.0f && ui->wheel == 0.0f) {   // something else moved it (drag, auto-scroll)
        ui->scroll_id = 0;
        return;
    }
    f32 k = 1.0f - expf(-14.0f * ui->anim.dt);
    *y += (ui->scroll_target - *y) * k;
    if (fabsf(ui->scroll_target - *y) < 0.5f) *y = ui->scroll_target;
    ui->scroll_last = *y;
    if (*y == ui->scroll_target) ui->scroll_id = 0;   // done
}

static void handle_drops(Ui *ui) {
    if (!IsFileDropped()) return;
    FilePathList files = LoadDroppedFiles();
    if (files.count > 0) app_open_sgf(ui->app, sv(files.paths[0]));
    UnloadDroppedFiles(files);
}

static void update_title(Ui *ui) {
    static char last[512];
    char title[512];
    StringView name = ui->app->sgf_path.len ? path_basename(string_sv(&ui->app->sgf_path)) : SV("untitled");
    snprintf(title, sizeof(title), SV_FMT "%s — Gifu", SV_ARG(name), ui->app->dirty ? " •" : "");
    if (strcmp(title, last) != 0) {
        SetWindowTitle(title);
        snprintf(last, sizeof(last), "%s", title);
    }
}

// Board sync needs the whole desktop (every monitor) for its picker. (The window
// stays as it is: the picker is on top, and the other board must stay visible anyway.)
static void sync_window(Ui *ui) {
    App *app = ui->app;
    i32 x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    for (i32 m = 0; m < GetMonitorCount(); ++m) {
        Vector2 p = GetMonitorPosition(m);
        i32 mx = (i32)p.x, my = (i32)p.y, mw = GetMonitorWidth(m), mh = GetMonitorHeight(m);
        if (m == 0 || mx < x0) x0 = mx;
        if (m == 0 || my < y0) y0 = my;
        if (m == 0 || mx + mw > x1) x1 = mx + mw;
        if (m == 0 || my + mh > y1) y1 = my + mh;
    }
    app->desktop = (ScreenRect){ x0, y0, x1 - x0, y1 - y0 };
}

// The layout follows what you last did: New game or an AI button -> the play preset
// (ai.layout); Space in it -> the analysis preset (analysis.layout), also at startup.
// An empty setting means layout.lisp.
static void follow_game_layout(Ui *ui) {
    const App *app = ui->app;
    StringView want = app->play_layout ? string_sv(&app->config.ai_layout) : string_sv(&app->config.analysis_layout);
    if (!sv_eq(want, string_sv(&ui->layout_preset))) layout_use_preset(ui, want);
}

void ui_frame(Ui *ui) {
    arena_reset(&ui->frame);
    ui->number_frame++;
    bool window = ui->app->options.window.len > 0;   // a window of the app in a process of its own (app/window_link.h)
    if (window) {   // the theme is the app's: it sends its settings
        isize theme = themes_find(&ui->themes, string_sv(&ui->app->config.theme));
        if (theme >= 0 && theme != ui->theme_index) ui_apply_theme(ui, theme);
        if (ui->dialog == UI_DIALOG_NONE) ui->app->quit_requested = true;   // its pop-up was closed: so is the window
    } else {
        if (ui->app->window_failed[0]) {   // a pop-up's own window did not come up: here, as before
            UiDialog failed = window_dialog(sv(ui->app->window_failed));
            ui->app->window_failed[0] = '\0';
            if (failed != UI_DIALOG_NONE && ui->dialog == UI_DIALOG_NONE) {
                ui->dialog = failed, ui->focus_id = 0;
                anim_set(&ui->anim, CLAY_ID("ModalDialog").id, 0.0f);
            }
        }
        if (ui->window_changes != ui->app->window_changes) {   // settings changed in a pop-up's own window: the theme, the text size
            ui->window_changes = ui->app->window_changes;
            isize theme = themes_find(&ui->themes, string_sv(&ui->app->config.theme));
            if (theme >= 0 && theme != ui->theme_index) ui_apply_theme(ui, theme);
            Clay_ResetMeasureTextCache();
        }
        follow_game_layout(ui);
    }
    anim_begin_frame(&ui->anim, GetFrameTime());
    // Effective scale = user preference x monitor content scale (150% / 200%
    // displays). Glyphs are rasterized at the final pixel size, so text stays
    // sharp; re-measure text when the scale changes (e.g. moved to another monitor).
    Vector2 dpi = GetWindowScaleDPI();
    f32 dpi_scale = CLAMP(dpi.x, 1.0f, 4.0f);
    f32 scale = ui->app->config.ui_scale * dpi_scale;
    if (ui->app->config.ui_scale_with_window && !window) {   // (a window of its own is sized for its content)
        // Smaller windows get a smaller interface (and larger ones a larger one), measured
        // against the default 1400x900 window in logical pixels. Steps of 0.05, so dragging
        // the window edge does not re-measure every text each frame.
        f32 fit = fminf((f32)GetScreenWidth() / (1400.0f * dpi_scale), (f32)GetScreenHeight() / (900.0f * dpi_scale));
        scale *= roundf(CLAMP(fit, 0.65f, 1.25f) * 20.0f) / 20.0f;
    }
    if (scale != ui->scale) Clay_ResetMeasureTextCache();
    ui->scale = scale;
    ui->mouse = GetMousePosition();
    ui->mouse_pressed = IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
    ui->mouse_released = IsMouseButtonReleased(MOUSE_BUTTON_LEFT);
    ui->mouse_down = IsMouseButtonDown(MOUSE_BUTTON_LEFT);
    ui->wheel = GetMouseWheelMove();
    // A click outside an open help popover (and its button) closes it; uses last frame's layout.
    if (ui->help_topic[0] && ui->mouse_pressed && !Clay_PointerOver(CLAY_ID("HelpPopover")) && !ui->help_button_hovered) {
        ui->help_topic[0] = '\0';
    }
    ui->help_button_hovered = false;
    icons_set_context(ui->fonts, ui->theme->colors.candidate_best, ui->theme->colors.candidate_text, ui->app->config.move_numbers);
    if (!ui->dropdown_seen) ui->dropdown_open = 0;   // its field is gone (other tab, dialog closed)
    ui->dropdown_seen = false;
    if (!ui->tip_seen) ui->tip_id = 0;   // the mouse left every tooltip element last frame
    ui->tip_seen = false;

    if (ui->language_version != ui->app->language_version) {
        ui->language_version = ui->app->language_version;
        setup_fonts(ui);   // CJK fallback order follows the UI language
    }
    SetMouseCursor(MOUSE_CURSOR_DEFAULT);
    ui->focus_claimed = false;

    f64 T0 = os_time_seconds();   // section times, logged when the frame is slow (see the end)
    if (!window) handle_drops(ui);
    handle_keys(ui);
    if (!window) sync_window(ui);
    f64 T1 = os_time_seconds();

    Clay_SetLayoutDimensions((Clay_Dimensions){ (f32)GetScreenWidth(), (f32)GetScreenHeight() });
    Clay_SetPointerState((Clay_Vector2){ ui->mouse.x, ui->mouse.y }, ui->mouse_down);
    // Clay applies wheel deltas x10 with no easing, so it only gets drags here;
    // the wheel is handled by smooth_scroll().
    Clay_UpdateScrollContainers(ui->layout_drag.kind == LAYOUT_DRAG_NONE, (Clay_Vector2){ 0, 0 }, GetFrameTime());   // no drag-scroll while moving a panel
    smooth_scroll(ui);

    background_poll(&ui->background);   // paper generated in the background (board layer key includes its texture)
    f64 T2 = os_time_seconds();
    Clay_BeginLayout();
    layout_build(ui);
    Clay_RenderCommandArray commands = Clay_EndLayout();
    f64 T3 = os_time_seconds();
    if (!ui->focus_claimed) ui->focus_id = 0;   // focused input disappeared
    if (!window) board_view_handle_input(ui);
    if (ui->mouse_released) ui->active_id = 0;
    if (!window) {
        board_view_prepare(ui);   // render-texture work must happen outside BeginDrawing
        engine_setup_poll(ui);
        update_dialog_poll(ui);
    }
    custom_engines_poll(ui);

    f64 T4 = os_time_seconds();
    BeginDrawing();
    background_draw(&ui->background, ui->theme, (Rectangle){ 0, 0, (f32)GetScreenWidth(), (f32)GetScreenHeight() });
    clay_render(commands, ui->fonts);
    f64 T5 = os_time_seconds();
    EndDrawing();
    if (!window) update_title(ui);
    f64 T6 = os_time_seconds();
    static f64 last_report;
    if (T6 - T0 > 0.25 && T6 - last_report > 1.0) {   // a freeze: where the time went (at most once a second)
        last_report = T6;
        log_warn("slow frame %.2f s: keys/commands %.2f, scroll %.2f, layout %.2f, input+board %.2f, render %.2f, present %.2f", T6 - T0, T1 - T0,
                 T2 - T1, T3 - T2, T4 - T3, T5 - T4, T6 - T5);
    }
}
