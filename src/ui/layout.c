// Layout: a tree of components read from assets/data/layout.lisp (or the
// user's <config_dir>/layout.lisp, hot-reloaded on change).
//
//   (name :key value :flag positional-args... (child ...) ...)
//
// Each component name maps to a render function in COMPONENTS[]. Containers
// lay children out flex-style: children stretch across the cross axis, take
// their natural size along the main axis, or share leftover space with :grow.
// Common props: :grow :width N :height N :gap N :padding N.
#include "ui/ui.h"
#include "ui/anim.h"
#include "ui/clay_render.h"

#include "base/log.h"
#include "platform/os.h"

#include <math.h>
#include <stdio.h>

typedef struct LayoutCtx {
    bool horizontal;   // parent's main axis
    bool ghost;        // buttons render ghost-style (navbar)
    bool toolbar;      // inside (toolbar): buttons follow the icons / names setting
    u32 counter;       // unique index for element ids
    i32 tabs_index;    // stable per-tabs-node state slot
    i32 menu_index;
} LayoutCtx;

typedef void (*ComponentFn)(Ui *ui, const Sexpr *node, LayoutCtx *ctx);
static void render_node(Ui *ui, const Sexpr *node, LayoutCtx *ctx);
static void render_children(Ui *ui, const Sexpr *node, LayoutCtx *ctx);

// ---- Sizing --------------------------------------------------------------------------------------

static Clay_Sizing node_sizing(Ui *ui, const Sexpr *node, const LayoutCtx *ctx, bool stretch_cross) {
    bool grow = sexpr_flag(node, "grow");
    f64 w = sexpr_prop_number(node, "width", 0), h = sexpr_prop_number(node, "height", 0);
    Clay_SizingAxis main = grow ? CLAY_SIZING_GROW(0) : CLAY_SIZING_FIT(0);
    Clay_SizingAxis cross = stretch_cross ? CLAY_SIZING_GROW(0) : CLAY_SIZING_FIT(0);
    Clay_Sizing s = ctx->horizontal ? (Clay_Sizing){ main, cross } : (Clay_Sizing){ cross, main };
    if (node == ui->sidebar_column && w > 0) w = layout_drag_width(ui, (f32)w);   // live while dragging the divider
    if (w > 0) s.width = CLAY_SIZING_FIXED(ui_px(ui, (f32)w));
    if (h > 0) s.height = CLAY_SIZING_FIXED(ui_px(ui, (f32)h));
    return s;
}

static u16 prop_px(Ui *ui, const Sexpr *node, const char *key, f32 fallback) {
    return ui_u16(ui, (f32)sexpr_prop_number(node, key, fallback));
}

// ---- Leaf widgets ------------------------------------------------------------------------------------

static void separator(Ui *ui, const Sexpr *node, LayoutCtx *ctx) {
    UNUSED(node);
    Clay_Sizing s = ctx->horizontal ? (Clay_Sizing){ CLAY_SIZING_FIXED(1), CLAY_SIZING_FIXED(ui_px(ui, 22)) }
                                    : (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(1) };
    CLAY({ .layout = { .sizing = s }, .backgroundColor = color_to_clay(ui->theme->colors.border) }) {}
}

static void spacer(Ui *ui, const Sexpr *node, LayoutCtx *ctx) {
    UNUSED(ui), UNUSED(node);
    CLAY({ .layout = { .sizing = ctx->horizontal ? (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }
                                                 : (Clay_Sizing){ CLAY_SIZING_FIT(0), CLAY_SIZING_GROW(0) } } }) {}
}

static void button(Ui *ui, const Sexpr *node, LayoutCtx *ctx) {
    const Sexpr *cmd = sexpr_next_arg(node, NULL);
    if (!cmd) return;
    StringView style = sexpr_prop_text(node, "style", SV(""));
    ButtonStyle bs = sv_eq(style, SV("primary")) ? BUTTON_PRIMARY : sv_eq(style, SV("ghost")) || ctx->ghost ? BUTTON_GHOST : BUTTON_NORMAL;
    // A command's icon is data of the command (data/icons.kv), not of the layout:
    // every layout, saved ones included, shows the same icon. (:icon is ignored.)
    StringView icon = ui_command_icon(ui, cmd->text);
    bool with_label = sexpr_flag(node, "label");
    // Toolbar: the icon only (the name is in the tooltip; an old :label is ignored).
    // "Names instead of icons" (Settings > Appearance) applies only to the commands
    // listed in icons.kv's names_setting. A command without an icon shows its name.
    if (ctx->toolbar) with_label = false;
    if (ui->app->config.toolbar_labels && ui_command_names_setting(ui, cmd->text)) icon = SV("");
    ui_command_button_ex(ui, cmd->text, icon, with_label, bs, ctx->counter++);
    // A setting that goes with the command, beside its button (icons.kv
    // "setting.<command> = <setting> [when_on] [tip=<l10n key>]"), in every layout.
    char key[128];
    snprintf(key, sizeof(key), "setting." SV_FMT, SV_ARG(cmd->text));
    StringView rest = kv_get(&ui->app->icons, sv(key), SV(""));
    StringView setting = sv_chop_token(&rest), tip = SV("");
    bool shown = setting.len > 0;
    for (StringView t = sv_chop_token(&rest); t.len; t = sv_chop_token(&rest)) {
        if (sv_eq(t, SV("when_on"))) {
            const CommandDef *def = command_find(&ui->app->commands, cmd->text);
            shown &= def && command_is_checked(&ui->app->commands, def);
        } else if (sv_starts_with(t, SV("tip="))) {
            tip = app_tr(ui->app, arena_format(&ui->frame, SV_FMT, SV_ARG(sv_drop(t, 4))).data, "");
        }
    }
    if (shown) ui_setting_dropdown(ui, setting, tip, ctx->counter++);
}

static void status_text(Ui *ui, const Sexpr *node, LayoutCtx *ctx) {
    UNUSED(node), UNUSED(ctx);
    App *app = ui->app;
    if (app->status_message.len && os_time_seconds() < app->status_until) {
        ui_label(ui, string_sv(&app->status_message), FONT_UI, 13, ui->theme->colors.text_muted);
    }
}

static void engine_status_widget(Ui *ui, const Sexpr *node, LayoutCtx *ctx) {
    UNUSED(node), UNUSED(ctx);
    App *app = ui->app;
    const ThemeColors *c = &ui->theme->colors;
    // While an AI plays: the engine playing its moves, and whether it is loading,
    // thinking or failed (no analysis numbers), so nobody waits on a dead engine.
    const EngineSlot *playing = app_playing_slot(app);
    const EngineSlot *s = playing ? playing : &app->main;
    Color dot = c->text_muted, text_color = c->text_muted;
    StringView name = s->profile ? string_sv(&s->profile->name) : SV("");
    StringView text = app_tr(app, "label.no_engine", "No engine");
    bool pulse = false;
    // A failed engine may already be gone (its slot keeps the status and the error).
    EngineStatus status = s->engine ? s->status : s->status == ENGINE_STATUS_FAILED ? ENGINE_STATUS_FAILED : ENGINE_STATUS_STOPPED;
    switch (status) {
        case ENGINE_STATUS_STARTING:
            dot = (Color){ 230, 160, 40, 255 };
            pulse = true;
            text = name.len ? arena_format(&ui->frame, SV_FMT " " SV_FMT, SV_ARG(name), SV_ARG(app_tr(app, "label.engine_loading", "loading…")))
                            : app_tr(app, "label.engine_starting", "Engine starting…");
            break;
        case ENGINE_STATUS_READY: {
            dot = (Color){ 67, 160, 71, 255 };
            text = name;
            bool thinking = playing && (s->waiting_move || app->style_node != NULL);
            if (thinking) {
                pulse = true;
                text = arena_format(&ui->frame, SV_FMT " " SV_FMT, SV_ARG(name), SV_ARG(app_tr(app, "label.engine_thinking", "thinking…")));
            }
        } break;
        case ENGINE_STATUS_FAILED:
            dot = c->danger;
            text_color = c->danger;
            text = s->error.len ? arena_format(&ui->frame, SV_FMT " " SV_FMT ": %s", SV_ARG(name), SV_ARG(app_tr(app, "label.engine_failed_short", "failed")), string_cstr(&s->error))
                                : arena_format(&ui->frame, SV_FMT " " SV_FMT, SV_ARG(name), SV_ARG(app_tr(app, "label.engine_failed_short", "failed")));
            break;
        case ENGINE_STATUS_STOPPED:
            if (playing) {   // an AI is on but nothing can play its moves
                dot = c->danger;
                text_color = c->danger;
                text = app_tr(app, "label.no_engine_play", "No engine to play");
            } else if (app->review_paused_engine && app->review_job) {   // the game review's KataGo runs in the engine's place
                dot = (Color){ 67, 160, 71, 255 };
                pulse = true;
                text = name.len ? arena_format(&ui->frame, SV_FMT " · " SV_FMT, SV_ARG(name), SV_ARG(app_tr(app, "review.running", "Reviewing")))
                                : app_tr(app, "review.running", "Reviewing");
            }
            break;
    }
    if (pulse) dot = color_with_alpha(dot, 0.45f + 0.55f * (0.5f + 0.5f * sinf((f32)GetTime() * 6.0f)));
    // A click opens the console (View -> Console): what the engine prints while it starts, its errors.
    Clay_ElementId status_id = CLAY_ID("EngineStatus");
    bool status_over = Clay_PointerOver(status_id);
    if (status_over) SetMouseCursor(MOUSE_CURSOR_POINTING_HAND);
    if (ui_clicked(ui, status_id, true)) command_execute(&app->commands, SV("view.console"));
    ui_tooltip(ui, status_id, app_tr(app, "console.open_hint", "Open the console: engine start-up, commands and errors (F8)"));
    CLAY({ .id = status_id,
           .layout = { .childGap = ui_u16(ui, 6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER },
                       .padding = { ui_u16(ui, 8), ui_u16(ui, 8), 0, 0 } },
           .backgroundColor = color_to_clay(status_over ? c->hover : color_with_alpha(c->hover, 0.0f)),
           .cornerRadius = CLAY_CORNER_RADIUS(ui_px(ui, 4)) }) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_px(ui, 8)), CLAY_SIZING_FIXED(ui_px(ui, 8)) } },
               .backgroundColor = color_to_clay(dot), .cornerRadius = CLAY_CORNER_RADIUS(ui_px(ui, 4)) }) {}
        ui_label(ui, text, FONT_UI, 13, text_color);
        if (app_game_analysis_running(app)) {
            isize done = 0, total = 0;
            app_game_analysis_progress(app, &done, &total);
            CLAY_TEXT(ui_fmt(ui, "· %td/%td", done, total), ui_text_style(ui, FONT_MONO, 12, c->text_muted));
        } else if (app->analysis_valid && app->analysis_enabled && !app_eval_hidden(app)) {   // nothing about the analysis while playing the AI
            CLAY_TEXT(ui_fmt(ui, "· %d", app->analysis->total_visits), ui_text_style(ui, FONT_MONO, 12, c->text_muted));
        }
    }
}

static void theme_picker(Ui *ui, const Sexpr *node, LayoutCtx *ctx) {
    UNUSED(node), UNUSED(ctx);
    const ThemeColors *c = &ui->theme->colors;
    Clay_ElementId id = CLAY_ID("ThemePicker");
    CLAY({ .id = CLAY_ID("ThemePickerAnchor"), .layout = { .sizing = { CLAY_SIZING_FIT(0), CLAY_SIZING_FIT(0) } } }) {
        String label = string_format("@chevron_down " SV_FMT, SV_ARG(string_sv(&ui->theme->name)));
        if (ui_button(ui, id, string_sv(&label), BUTTON_NORMAL, false, true)) ui->theme_menu_open = !ui->theme_menu_open;
        string_free(&label);
        if (ui->theme_menu_open) {
            Clay_ElementId menu = CLAY_ID("ThemeMenu");
            CLAY({ .id = menu,
                   .floating = { .attachTo = CLAY_ATTACH_TO_PARENT, .zIndex = 100,
                                 .attachPoints = { .element = CLAY_ATTACH_POINT_RIGHT_TOP, .parent = CLAY_ATTACH_POINT_RIGHT_BOTTOM },
                                 .offset = { 0, ui_px(ui, 6) } },
                   .layout = { .sizing = { CLAY_SIZING_FIT(ui_px(ui, 180)), CLAY_SIZING_FIT(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                               .padding = CLAY_PADDING_ALL(ui_u16(ui, 6)), .childGap = ui_u16(ui, 2) },
                   .backgroundColor = color_to_clay(color_with_alpha(c->surface, 1.0f)),
                   .cornerRadius = CLAY_CORNER_RADIUS(ui_px(ui, ui->theme->shape.radius)),
                   .border = { .color = color_to_clay(c->border), .width = CLAY_BORDER_OUTSIDE(1) } }) {
                ui->pointer_over_menu = Clay_PointerOver(menu);
                for (isize i = 0; i < ui->themes.len; ++i) {
                    Clay_ElementId item = CLAY_IDI("ThemeItem", (u32)i);
                    bool current = i == ui->theme_index;
                    bool over = Clay_PointerOver(item);
                    CLAY({ .id = item,
                           .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) },
                                       .padding = { ui_u16(ui, 10), ui_u16(ui, 10), ui_u16(ui, 6), ui_u16(ui, 6) },
                                       .childGap = ui_u16(ui, 8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                           .backgroundColor = color_to_clay(over ? c->hover : (Color){ 0 }),
                           .cornerRadius = CLAY_CORNER_RADIUS(ui_px(ui, 4)) }) {
                        // Swatch: background + board colour of that theme.
                        const ThemeColors *tc = &ui->themes.items[i].colors;
                        CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_px(ui, 22)), CLAY_SIZING_FIXED(ui_px(ui, 14)) } },
                               .backgroundColor = color_to_clay(tc->background),
                               .cornerRadius = CLAY_CORNER_RADIUS(ui_px(ui, 3)),
                               .border = { .color = color_to_clay(tc->board), .width = CLAY_BORDER_OUTSIDE(3) } }) {}
                        ui_label(ui, string_sv(&ui->themes.items[i].name), current ? FONT_UI_BOLD : FONT_UI, 14, c->text);
                    }
                    if (over && ui->mouse_released) {
                        ui_apply_theme(ui, i);
                        ui->theme_menu_open = false;
                    }
                }
            }
            if (ui->mouse_pressed && !ui->pointer_over_menu && !Clay_PointerOver(id)) ui->theme_menu_open = false;
        }
    }
}

static void move_counter(Ui *ui, const Sexpr *node, LayoutCtx *ctx) {
    UNUSED(node), UNUSED(ctx);
    const GameNode *n = ui->app->tree->current;
    GameNode *line[2048];
    isize total = game_tree_active_line(ui->app->tree, line, countof(line));
    i32 last = total > 0 ? line[MIN(total, (isize)countof(line)) - 1]->move_number : 0;
    i32 siblings = n->parent ? game_node_child_count(n->parent) : 1;
    const ThemeColors *c = &ui->theme->colors;
    CLAY({ .layout = { .padding = { ui_u16(ui, 10), ui_u16(ui, 10), 0, 0 }, .childGap = ui_u16(ui, 6),
                       .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        CLAY_TEXT(ui_fmt(ui, SV_FMT " %d / %d", SV_ARG(app_tr(ui->app, "label.move", "Move")), n->move_number, last),
                  ui_text_style(ui, FONT_UI_BOLD, 14, c->text));
        if (siblings > 1) {
            CLAY_TEXT(ui_fmt(ui, "· " SV_FMT " %d/%d", SV_ARG(app_tr(ui->app, "label.variation", "Variation")),
                             game_node_sibling_index(n) + 1, siblings),
                      ui_text_style(ui, FONT_UI, 13, c->text_muted));
        }
    }
}

// ---- Board -------------------------------------------------------------------------------------------

// Floating card over the top of the board when the current position has a score.
static void result_banner(Ui *ui) {
    App *app = ui->app;
    bool show = app_result_shown(app);
    f32 t = anim_towards(&ui->anim, 0x8E5017u, show ? 1.0f : 0.0f, 12.0f, 0.0f);
    if (t < 0.01f) return;
    const ThemeColors *c = &ui->theme->colors;
    StringView text = string_sv(&app->result);
    StringView winner = sv_starts_with(text, SV("B")) ? app_tr(app, "label.black", "Black")
                        : sv_starts_with(text, SV("W")) ? app_tr(app, "label.white", "White")
                                                        : SV("");
    CLAY({ .id = CLAY_ID("ResultBanner"),
           .floating = { .attachTo = CLAY_ATTACH_TO_PARENT, .zIndex = 50,
                         .attachPoints = { .element = CLAY_ATTACH_POINT_CENTER_TOP, .parent = CLAY_ATTACH_POINT_CENTER_TOP },
                         .offset = { 0, ui_px(ui, 24) - (1.0f - t) * ui_px(ui, 16) } },
           .layout = { .padding = { ui_u16(ui, 18), ui_u16(ui, 10), ui_u16(ui, 10), ui_u16(ui, 10) }, .childGap = ui_u16(ui, 12),
                       .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
           .backgroundColor = color_to_clay(color_with_alpha(c->surface, 0.96f * t)),
           .cornerRadius = CLAY_CORNER_RADIUS(ui_px(ui, ui->theme->shape.radius)),
           .border = { .color = color_to_clay(color_with_alpha(c->border, t)), .width = CLAY_BORDER_OUTSIDE(1) } }) {
        ui_label(ui, app_tr(app, "label.result", "Result"), FONT_UI, 14, color_with_alpha(c->text_muted, t));
        CLAY_TEXT(ui_fmt(ui, SV_FMT "%s" SV_FMT, SV_ARG(text), winner.len ? "  " : "", SV_ARG(winner)),
                  ui_text_style(ui, FONT_UI_BOLD, 18, color_with_alpha(c->text, t)));
        ui_command_button(ui, SV("game.write_result"), SV(""), BUTTON_NORMAL, 0);
    }
}

// ---- Menu bar -------------------------------------------------------------------------------------


static void board(Ui *ui, const Sexpr *node, LayoutCtx *ctx) {
    CLAY({ .id = CLAY_ID("BoardArea"),
           .layout = { .sizing = node_sizing(ui, node, ctx, true), .padding = CLAY_PADDING_ALL(prop_px(ui, node, "padding", ui->theme->shape.gap)) } }) {
        board_view_element(ui);
        result_banner(ui);
    }
}

// ---- Panels & tabs ---------------------------------------------------------------------------------------

static void panel(Ui *ui, const Sexpr *node, LayoutCtx *ctx) {
    UNUSED(ctx);
    const Sexpr *name = sexpr_next_arg(node, NULL);
    if (!name) return;
    ui->panel_node = node;   // panels may read their own props (e.g. :height)
    panels_render(ui, name->text);
    ui->panel_node = NULL;
}

// Segmented tab bar + the selected panel in a box that fills the space it is
// given (overflow hidden; each panel scrolls inside). Selection is remembered
// per tabs node.
static void tabs(Ui *ui, const Sexpr *node, LayoutCtx *ctx) {
    const ThemeColors *c = &ui->theme->colors;
    i32 slot = MIN(ctx->tabs_index, (i32)countof(ui->tab_selected) - 1);   // no side effects inside MIN
    ctx->tabs_index++;
    StringView names[16];
    i32 count = 0;
    for (const Sexpr *a = sexpr_next_arg(node, NULL); a && count < (i32)countof(names); a = sexpr_next_arg(node, a)) names[count++] = a->text;
    if (count == 0) return;
    bool sidebar = ui->in_sidebar_tabs;
    if (sidebar) ui->sidebar_tabs_slot = slot, ui->sidebar_tab_count = count;
    i32 *selected = &ui->tab_selected[slot];
    *selected = ((*selected % count) + count) % count;   // view.next_tab wraps
    Clay_Sizing sizing = node_sizing(ui, node, ctx, true);
    if (sexpr_flag(node, "grow") && !ctx->horizontal) sizing.height = CLAY_SIZING_GROW(ui_px(ui, 160));
    // Short labels: "tab.<panel>", then "panel.<panel>", then the panel id.
    StringView labels[16];
    for (i32 t = 0; t < count; ++t) {
        char tab_key[96], panel_key[96];
        snprintf(tab_key, sizeof(tab_key), "tab." SV_FMT, SV_ARG(names[t]));
        snprintf(panel_key, sizeof(panel_key), "panel." SV_FMT, SV_ARG(names[t]));
        labels[t] = app_tr(ui->app, tab_key, app_tr(ui->app, panel_key, panel_key + 6).data);
    }
    // A narrow bar (small window, many tabs): all labels shrink to one size so
    // together they fit the bar (its width from the last frame). Tabs are as wide
    // as their label, so a short label leaves room for a long one; below 8 they clip.
    f32 font_size = 12.0f;
    Clay_ElementData bar = Clay_GetElementData(CLAY_IDI("SidebarTabBar", (u32)slot));
    if (bar.found) {
        f32 room = bar.boundingBox.width - ui_px(ui, 2 * 3) - ui_px(ui, 2) * (f32)(count - 1) - ui_px(ui, 2 * 4) * (f32)count;
        f32 total = 0;
        for (i32 t = 0; t < count; ++t) {
            Clay_TextElementConfig cfg = { .fontId = FONT_UI_BOLD, .fontSize = ui_u16(ui, 12) };
            Clay_StringSlice slice = { .length = (i32)labels[t].len, .chars = labels[t].data, .baseChars = labels[t].data };
            total += clay_measure_text(slice, &cfg, ui->fonts).width;
        }
        // 0.95: rounding of the font size and glyph metrics never quite scale linearly.
        if (total > room && total > 0) font_size = CLAMP(12.0f * 0.95f * room / total, 8.0f, 12.0f);
    }
    CLAY({ .layout = { .sizing = sizing, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = ui_u16(ui, 6) } }) {
        CLAY({ .id = CLAY_IDI("SidebarTabBar", (u32)slot),
               .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .childGap = ui_u16(ui, 2),
                           .padding = CLAY_PADDING_ALL(ui_u16(ui, 3)) },
               .backgroundColor = color_to_clay(c->surface),
               .cornerRadius = CLAY_CORNER_RADIUS(ui_px(ui, ui->theme->shape.radius)),
               .border = { .color = color_to_clay(c->border), .width = CLAY_BORDER_OUTSIDE((u16)ui->theme->shape.border_width) } }) {
            for (i32 t = 0; t < count; ++t) {
                StringView label = labels[t];
                Clay_ElementId id = CLAY_IDI("SidebarTab", (u32)(slot * 32 + t));
                bool active = t == *selected, over = Clay_PointerOver(id);
                f32 on = anim_towards(&ui->anim, id.id, active ? 1.0f : 0.0f, 14.0f, active ? 1.0f : 0.0f);
                f32 hov = anim_towards(&ui->anim, id.id ^ 0x7AB5u, over ? 1.0f : 0.0f, 16.0f, 0.0f);
                Color tab_bg = color_lerp(color_with_alpha(c->hover, hov * c->hover.a / 255.0f), c->accent, on);
                CLAY({ .id = id,
                       .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) },
                                   .padding = { ui_u16(ui, 4), ui_u16(ui, 4), ui_u16(ui, 5), ui_u16(ui, 5) },
                                   .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } },
                       .backgroundColor = color_to_clay(tab_bg),
                       .cornerRadius = CLAY_CORNER_RADIUS(ui_px(ui, ui->theme->shape.radius * 0.6f)),
                       .clip = { .horizontal = true } }) {   // many tabs: shrink (clip) instead of widening the sidebar
                    CLAY_TEXT(ui_str(ui, label), CLAY_TEXT_CONFIG({ .fontId = FONT_UI_BOLD, .fontSize = ui_u16(ui, font_size),
                                                                    .textColor = color_to_clay(color_lerp(c->text_muted, c->accent_text, on)),
                                                                    .wrapMode = CLAY_TEXT_WRAP_NONE }));
                }
                if (over && ui->mouse_pressed && !ui->pointer_over_menu) {
                    *selected = t;
                    if (sidebar) layout_drag_tab(ui, t, label);   // becomes a drag once the mouse moves
                }
            }
        }
        // No clip here: clip containers stop Clay from compressing their
        // children, so only the panel's own scroll area clips.
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM } }) {
            ui->in_tab = true;
            panels_render(ui, names[*selected]);
            ui->in_tab = false;
        }
    }
}

// ---- Containers ------------------------------------------------------------------------------------------

// The sidebar column's children: each stack item in a wrapper (drag source and
// drop reference), a resize handle under items with a :height, and the tabs.
static void render_sidebar_children(Ui *ui, const Sexpr *node, LayoutCtx *ctx, f32 gap) {
    isize index = 0;
    ui->sidebar_gap = gap;
    for (const Sexpr *c = sexpr_next_child(node, NULL); c; c = sexpr_next_child(node, c)) {
        if (sexpr_is_list(c, "tabs")) {
            ui->in_sidebar_tabs = true;
            render_node(ui, c, ctx);
            ui->in_sidebar_tabs = false;
            continue;
        }
        Clay_ElementId id = CLAY_IDI("SidebarItem", (u32)index);
        f64 height = sexpr_prop_number(c, "height", 0);
        Clay_SizingAxis h = sexpr_flag(c, "grow") ? CLAY_SIZING_GROW(0) : CLAY_SIZING_FIT(0);
        CLAY({ .id = id, .layout = { .sizing = { CLAY_SIZING_GROW(0), h }, .layoutDirection = CLAY_TOP_TO_BOTTOM } }) {
            ui->panel_stack_index = index;
            render_node(ui, c, ctx);
            ui->panel_stack_index = -1;
            if (height > 0 && sexpr_is_list(c, "panel")) layout_drag_height_handle(ui, index, (f32)height, gap);
        }
        layout_drag_stack_item(ui, id, index, c);
        index++;
    }
    ui->sidebar_stack_count = index;
}

static const Sexpr *child_list(const Sexpr *node, const char *head) {
    for (const Sexpr *c = sexpr_next_child(node, NULL); c; c = sexpr_next_child(node, c)) {
        if (sexpr_is_list(c, head)) return c;
    }
    return NULL;
}

static void render_container_children(Ui *ui, const Sexpr *node, LayoutCtx *ctx, f32 gap) {
    if (node == ui->sidebar_column) {
        render_sidebar_children(ui, node, ctx, gap);
        return;
    }
    // The row holding the board and the sidebar (a column with tabs): a width divider between them.
    const Sexpr *board_node = ctx->horizontal ? child_list(node, "board") : NULL, *column = NULL;
    for (const Sexpr *c = board_node ? sexpr_next_child(node, NULL) : NULL; c && !column; c = sexpr_next_child(node, c)) {
        if (sexpr_is_list(c, "column") && child_list(c, "tabs")) column = c;
    }
    if (!column) {
        render_children(ui, node, ctx);
        return;
    }
    ui->sidebar_column = column;
    ui->sidebar_left = true;   // column before the board?
    for (const Sexpr *c = sexpr_next_child(node, NULL); c != column; c = sexpr_next_child(node, c)) {
        if (c == board_node) ui->sidebar_left = false;
    }
    f32 width = (f32)sexpr_prop_number(column, "width", 400);
    for (const Sexpr *c = sexpr_next_child(node, NULL); c; c = sexpr_next_child(node, c)) {
        if (c == column && !ui->sidebar_left) layout_drag_width_divider(ui, width);   // on the board's side
        render_node(ui, c, ctx);
        if (c == column && ui->sidebar_left) layout_drag_width_divider(ui, width);
    }
}

static void container(Ui *ui, const Sexpr *node, LayoutCtx *ctx, bool horizontal) {
    Clay_Sizing sizing = node_sizing(ui, node, ctx, true);
    u16 gap = prop_px(ui, node, "gap", sexpr_flag(node, "padding") ? ui->theme->shape.gap : 0);
    u16 pad = prop_px(ui, node, "padding", 0);
    LayoutCtx child = *ctx;
    child.horizontal = horizontal;
    if (!sexpr_flag(node, "scroll")) {
        CLAY({ .layout = { .sizing = sizing, .padding = CLAY_PADDING_ALL(pad), .childGap = gap,
                           .layoutDirection = horizontal ? CLAY_LEFT_TO_RIGHT : CLAY_TOP_TO_BOTTOM } }) {
            render_container_children(ui, node, &child, gap);
        }
        ctx->counter = child.counter, ctx->tabs_index = child.tabs_index, ctx->menu_index = child.menu_index;
        return;
    }
    // :scroll (vertical): a viewport around an inner column sized to the viewport
    // but never below :min-height, so growing children fill tall windows and
    // short windows scroll instead of overflowing.
    Clay_ElementId viewport = Clay_GetElementIdWithIndex(CLAY_STRING("ScrollViewport"), ctx->counter++);
    Clay_ElementData last = Clay_GetElementData(viewport);
    f32 available = last.found ? last.boundingBox.height : (f32)GetScreenHeight();
    f32 inner_h = fmaxf(available, ui_px(ui, (f32)sexpr_prop_number(node, "min-height", 640)));
    CLAY({ .id = viewport, .layout = { .sizing = sizing },
           .clip = { .vertical = true, .childOffset = Clay_GetScrollOffset() } }) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(inner_h) }, .padding = CLAY_PADDING_ALL(pad),
                           .childGap = gap, .layoutDirection = CLAY_TOP_TO_BOTTOM } }) {
            child.horizontal = false;
            render_container_children(ui, node, &child, gap);
        }
    }
    ctx->counter = child.counter, ctx->tabs_index = child.tabs_index, ctx->menu_index = child.menu_index;
}

static void row(Ui *ui, const Sexpr *node, LayoutCtx *ctx) { container(ui, node, ctx, true); }
static void column(Ui *ui, const Sexpr *node, LayoutCtx *ctx) { container(ui, node, ctx, false); }

static void bar(Ui *ui, const Sexpr *node, LayoutCtx *ctx, bool top, bool ghost) {
    const Theme *t = ui->theme;
    Clay_BorderWidth border = { 0 };
    if (top) border.bottom = 1;
    else border.top = 1;
    LayoutCtx child = *ctx;
    child.horizontal = true;
    child.ghost = ghost;
    // Too many items for the window: the bar clips them and scrolls sideways with the
    // wheel (it never pushes the window wider, and buttons keep their labels).
    CLAY({ .id = CLAY_IDI("Bar", (u32)(top ? 0 : 1) + 2u * (u32)ctx->counter),
           .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) },
                       .padding = { ui_u16(ui, 12), ui_u16(ui, 12), ui_u16(ui, 8), ui_u16(ui, 8) },
                       .childGap = ui_u16(ui, 6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
           .backgroundColor = color_to_clay(t->colors.surface),
           .clip = { .horizontal = true, .childOffset = Clay_GetScrollOffset() },
           .border = { .color = color_to_clay(t->colors.border), .width = border } }) {
        render_children(ui, node, &child);
    }
    ctx->counter = child.counter, ctx->tabs_index = child.tabs_index, ctx->menu_index = child.menu_index;
}

// ---- Toolbar modes ---------------------------------------------------------------------------------------
// (modes (mode analysis :label KEY :fallback "Text" item...) (mode markup ...)): one row of
// items at a time; switching slides the rows vertically (MODE_SLIDE_SECONDS).
// (mode-switch) shows the modes as a segmented control.

#define MODE_SLIDE_SECONDS 0.15

static StringView mode_name(const Sexpr *mode) {
    const Sexpr *name = sexpr_next_arg(mode, NULL);
    return name ? name->text : SV("");
}

static const Sexpr *find_mode(const Sexpr *modes, StringView name, i32 *index) {
    i32 k = 0;
    const Sexpr *first = NULL;
    for (const Sexpr *c = sexpr_next_child(modes, NULL); c; c = sexpr_next_child(modes, c)) {
        if (!sexpr_is_list(c, "mode")) continue;
        if (!first) first = c;
        if (sv_eq(mode_name(c), name)) {
            if (index) *index = k;
            return c;
        }
        k++;
    }
    if (index) *index = 0;
    return first;
}

void toolbar_switch(Ui *ui, StringView mode) {
    if (sv_eq(sv(ui->toolbar_mode), mode)) return;
    snprintf(ui->toolbar_prev, sizeof(ui->toolbar_prev), "%s", ui->toolbar_mode);
    snprintf(ui->toolbar_mode, sizeof(ui->toolbar_mode), SV_FMT, SV_ARG(mode));
    ui->toolbar_switched = GetTime();
}

void toolbar_next(Ui *ui) {
    if (!ui->toolbar_modes) return;
    const Sexpr *current = find_mode(ui->toolbar_modes, sv(ui->toolbar_mode), NULL), *next = NULL, *first = NULL;
    bool after = false;
    for (const Sexpr *c = sexpr_next_child(ui->toolbar_modes, NULL); c; c = sexpr_next_child(ui->toolbar_modes, c)) {
        if (!sexpr_is_list(c, "mode")) continue;
        if (!first) first = c;
        if (after && !next) next = c;
        if (c == current) after = true;
    }
    if (!next) next = first;
    if (next) toolbar_switch(ui, mode_name(next));
}

static void mode_row(Ui *ui, const Sexpr *mode, LayoutCtx *ctx, Clay_SizingAxis height) {
    LayoutCtx child = *ctx;
    child.horizontal = true;
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), height }, .childGap = ui_u16(ui, 6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        if (mode) render_children(ui, mode, &child);
    }
    ctx->counter = child.counter, ctx->tabs_index = child.tabs_index, ctx->menu_index = child.menu_index;
}

static void modes(Ui *ui, const Sexpr *node, LayoutCtx *ctx) {
    ui->toolbar_modes = node;
    i32 ai = 0, pi = 0;
    const Sexpr *active = find_mode(node, sv(ui->toolbar_mode), &ai);
    const Sexpr *prev = ui->toolbar_prev[0] ? find_mode(node, sv(ui->toolbar_prev), &pi) : NULL;
    ui->markup_mode = active && sv_eq(mode_name(active), SV("markup"));
    Clay_ElementId id = CLAY_ID("ToolbarModes");
    Clay_ElementData last = Clay_GetElementData(id);
    f32 h = last.found ? last.boundingBox.height : 0;
    f32 t = (f32)((GetTime() - ui->toolbar_switched) / MODE_SLIDE_SECONDS);
    if (!prev || prev == active || t >= 1.0f || h <= 1.0f) {
        CLAY({ .id = id, .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) } } }) {
            mode_row(ui, active, ctx, CLAY_SIZING_FIT(0));
        }
        return;
    }
    // Later modes come in from below, earlier ones from above.
    bool down = ai > pi;
    f32 e = ease_out_cubic(CLAMP(t, 0.0f, 1.0f)), offset = down ? -e * h : -(1.0f - e) * h;
    CLAY({ .id = id, .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(h) } },
           .clip = { .vertical = true, .childOffset = { 0, offset } } }) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM } }) {
            mode_row(ui, down ? prev : active, ctx, CLAY_SIZING_FIXED(h));
            mode_row(ui, down ? active : prev, ctx, CLAY_SIZING_FIXED(h));
        }
    }
}

static void mode_switch(Ui *ui, const Sexpr *node, LayoutCtx *ctx) {
    UNUSED(node);
    const ThemeColors *c = &ui->theme->colors;
    if (!ui->toolbar_modes) return;   // known from the (modes) node, laid out every frame
    const Sexpr *active = find_mode(ui->toolbar_modes, sv(ui->toolbar_mode), NULL);
    CLAY({ .layout = { .sizing = { CLAY_SIZING_FIT(0), CLAY_SIZING_FIT(0) }, .childGap = ui_u16(ui, 2), .padding = CLAY_PADDING_ALL(ui_u16(ui, 2)) },
           .backgroundColor = color_to_clay(c->surface_alt),
           .cornerRadius = CLAY_CORNER_RADIUS(ui_px(ui, ui->theme->shape.radius)) }) {
        u32 k = 0;
        for (const Sexpr *m = sexpr_next_child(ui->toolbar_modes, NULL); m; m = sexpr_next_child(ui->toolbar_modes, m)) {
            if (!sexpr_is_list(m, "mode")) continue;
            char key[64], fallback[64];   // :label KEY (i18n), :fallback "Text"
            snprintf(key, sizeof(key), SV_FMT, SV_ARG(sexpr_prop_text(m, "label", mode_name(m))));
            snprintf(fallback, sizeof(fallback), SV_FMT, SV_ARG(sexpr_prop_text(m, "fallback", mode_name(m))));
            StringView label = app_tr(ui->app, key, fallback);
            if (ui_button(ui, CLAY_IDI("ToolbarModeTab", k++), label, BUTTON_GHOST, m == active, true)) toolbar_switch(ui, mode_name(m));
        }
    }
    ctx->counter++;
}

static void markup_colors_component(Ui *ui, const Sexpr *node, LayoutCtx *ctx) {
    UNUSED(node), UNUSED(ctx);
    markup_colors_element(ui);
}
static void markup_counts_component(Ui *ui, const Sexpr *node, LayoutCtx *ctx) {
    UNUSED(node), UNUSED(ctx);
    markup_counts_element(ui);
}

static void toolbar(Ui *ui, const Sexpr *node, LayoutCtx *ctx) {
    // The switch comes before (modes) in the bar: find the modes first.
    ui->toolbar_modes = NULL;
    for (const Sexpr *c = sexpr_next_child(node, NULL); c; c = sexpr_next_child(node, c)) {
        if (sexpr_is_list(c, "modes")) ui->toolbar_modes = c;
    }
    if (!ui->toolbar_modes) ui->markup_mode = false;
    bool was = ctx->toolbar;
    ctx->toolbar = true;
    bar(ui, node, ctx, true, false);
    ctx->toolbar = was;
}
static void navbar(Ui *ui, const Sexpr *node, LayoutCtx *ctx) { bar(ui, node, ctx, false, true); }

// ---- Menu bar --------------------------------------------------------------------------------------------

// A small "!" pill: something in this menu (or this item) needs the user (e.g. an update).
static void attention_badge(Ui *ui) {
    const ThemeColors *c = &ui->theme->colors;
    CLAY({ .layout = { .padding = { ui_u16(ui, 5), ui_u16(ui, 5), 0, 0 }, .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } },
           .backgroundColor = color_to_clay(c->accent),
           .cornerRadius = CLAY_CORNER_RADIUS(ui_px(ui, 8)) }) {
        ui_label(ui, SV("!"), FONT_UI_BOLD, 12, c->accent_text);
    }
}

static bool menu_needs_attention(Ui *ui, const Sexpr *menu) {
    const Sexpr *title = sexpr_next_arg(menu, NULL);
    for (const Sexpr *a = sexpr_next_arg(menu, title); a; a = sexpr_next_arg(menu, a)) {
        if (command_needs_attention(&ui->app->commands, command_find(&ui->app->commands, a->text))) return true;
    }
    return false;
}

// (menu TITLE-KEY :fallback "File" command command - command ...); also the board's
// (board-menu empty|stone command ...), floating at the mouse (`at`, root-relative).
static void menu_panel(Ui *ui, const Sexpr *menu, i32 menu_index, const Vector2 *at) {
    App *app = ui->app;
    const ThemeColors *c = &ui->theme->colors;
    Clay_ElementId panel_id = CLAY_IDI("MenuPanel", (u32)menu_index);
    Clay_FloatingElementConfig floating = { .attachTo = CLAY_ATTACH_TO_PARENT, .zIndex = 150,
                                            .attachPoints = { .element = CLAY_ATTACH_POINT_LEFT_TOP, .parent = CLAY_ATTACH_POINT_LEFT_BOTTOM },
                                            .offset = { 0, ui_px(ui, 2) } };
    if (at) {   // keep it on screen: open up / left of the mouse near the edges (last frame's size)
        Clay_ElementData last = Clay_GetElementData(panel_id);
        f32 w = last.found ? last.boundingBox.width : ui_px(ui, 240), h = last.found ? last.boundingBox.height : ui_px(ui, 200);
        f32 x = at->x + w > (f32)GetScreenWidth() ? at->x - w : at->x, y = at->y + h > (f32)GetScreenHeight() ? at->y - h : at->y;
        floating = (Clay_FloatingElementConfig){ .attachTo = CLAY_ATTACH_TO_ROOT, .zIndex = 150, .offset = { fmaxf(x, 0), fmaxf(y, 0) } };
    }
    CLAY({ .id = panel_id,
           .floating = floating,
           .layout = { .sizing = { CLAY_SIZING_FIT(ui_px(ui, 240)), CLAY_SIZING_FIT(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                       .padding = CLAY_PADDING_ALL(ui_u16(ui, 5)) },
           .backgroundColor = color_to_clay(color_with_alpha(c->surface, 1.0f)),
           .cornerRadius = CLAY_CORNER_RADIUS(ui_px(ui, ui->theme->shape.radius * 0.8f)),
           .border = { .color = color_to_clay(c->border), .width = CLAY_BORDER_OUTSIDE(1) } }) {
        if (Clay_PointerOver(panel_id)) ui->pointer_over_menu = true;
        i32 k = 0;
        const Sexpr *title = sexpr_next_arg(menu, NULL);
        for (const Sexpr *a = sexpr_next_arg(menu, title); a; a = sexpr_next_arg(menu, a), ++k) {
            StringView id_text = a->text;
            if (sv_eq(id_text, SV("-"))) {
                CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(1) } }, .backgroundColor = color_to_clay(c->border) }) {}
                continue;
            }
            const CommandDef *cmd = command_find(&app->commands, id_text);
            if (!cmd) continue;
            bool enabled = command_is_enabled(&app->commands, cmd);
            bool checked = command_is_checked(&app->commands, cmd);
            char key[128];
            snprintf(key, sizeof(key), "command.%s", cmd->id);
            char shortcut[48] = "";
            const KeyBinding *binding = keymap_find_command(&app->keymap, id_text);
            if (binding) key_chord_format(binding->chord, shortcut, sizeof(shortcut));
            Clay_ElementId item = CLAY_IDI("MenuItem", (u32)(menu_index * 64 + k));
            bool over = Clay_PointerOver(item) && enabled;
            f32 hover = anim_towards(&ui->anim, item.id, over ? 1.0f : 0.0f, 20.0f, 0.0f);
            Color fg = enabled ? color_lerp(c->text, c->accent_text, hover) : color_with_alpha(c->text_muted, 0.5f);
            CLAY({ .id = item,
                   .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .childGap = ui_u16(ui, 8),
                               .padding = { ui_u16(ui, 6), ui_u16(ui, 10), ui_u16(ui, 5), ui_u16(ui, 5) },
                               .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                   .backgroundColor = color_to_clay(color_with_alpha(c->accent, hover * c->accent.a / 255.0f)),
                   .cornerRadius = CLAY_CORNER_RADIUS(ui_px(ui, 4)) }) {
                CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_px(ui, 16)), CLAY_SIZING_FIXED(ui_px(ui, 16)) } } }) {
                    if (checked) ui_icon(ui, icon_find(SV("check")), 16, fg);
                }
                CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) } } }) {
                    ui_label(ui, app_tr(app, key, cmd->label), FONT_UI, 14, fg);
                }
                if (command_needs_attention(&app->commands, cmd)) attention_badge(ui);
                if (shortcut[0]) ui_label(ui, sv(shortcut), FONT_UI, 12, enabled ? color_with_alpha(fg, 0.7f) : fg);
            }
            if (over && ui->mouse_released) {
                ui->open_menu = ui->board_menu = -1;
                command_execute(&app->commands, id_text);
            }
        }
    }
}

static void menu_dropdown(Ui *ui, const Sexpr *menu, i32 menu_index) { menu_panel(ui, menu, menu_index, NULL); }

// The board's right-click menu (opened by board_view_handle_input).
static void board_context_menu(Ui *ui) {
    if (ui->board_menu < 0) return;
    const Sexpr *menu = ui->board_menus[ui->board_menu];
    if (!menu || ui->dialog != UI_DIALOG_NONE || IsKeyPressed(KEY_ESCAPE)) {
        ui->board_menu = -1;
        return;
    }
    Clay_ElementId panel_id = CLAY_IDI("MenuPanel", 200u + (u32)ui->board_menu);
    // A click outside closes it (last frame's layout); a right-click elsewhere reopens it there.
    bool outside = !Clay_PointerOver(panel_id);
    if (outside && (ui->mouse_pressed || IsMouseButtonPressed(MOUSE_BUTTON_RIGHT)) && !ui->board_menu_fresh) {
        ui->board_menu = -1;
        ui->pointer_over_menu = ui->mouse_pressed;   // the click only closes the menu (no stone)
        return;
    }
    ui->board_menu_fresh = false;
    menu_panel(ui, menu, 200 + ui->board_menu, &ui->board_menu_at);
}

// (board-menu ...) is data for the board, not a component: nothing to draw.
static void board_menu_component(Ui *ui, const Sexpr *node, LayoutCtx *ctx) { UNUSED(ui), UNUSED(node), UNUSED(ctx); }

static void menubar(Ui *ui, const Sexpr *node, LayoutCtx *ctx) {
    UNUSED(ctx);
    const ThemeColors *c = &ui->theme->colors;
    CLAY({ .id = CLAY_ID("MenuBar"),
           .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .childGap = ui_u16(ui, 2),
                       .padding = { ui_u16(ui, 8), ui_u16(ui, 8), ui_u16(ui, 3), ui_u16(ui, 3) } },
           .backgroundColor = color_to_clay(c->surface) }) {
        bool any_title_hovered = false;
        i32 i = 0;
        for (const Sexpr *menu = sexpr_next_child(node, NULL); menu; menu = sexpr_next_child(node, menu)) {
            if (!sexpr_is_list(menu, "menu")) continue;
            const Sexpr *title = sexpr_next_arg(menu, NULL);
            StringView title_key = title ? title->text : SV("");
            StringView title_text = i18n_get(&ui->app->i18n, title_key, sexpr_prop_text(menu, "fallback", title_key));
            Clay_ElementId id = CLAY_IDI("MenuTitle", (u32)i);
            bool open = ui->open_menu == i, over = Clay_PointerOver(id);
            any_title_hovered |= over;
            f32 t = anim_towards(&ui->anim, id.id, open ? 1.0f : over ? 0.6f : 0.0f, 20.0f, 0.0f);
            CLAY({ .id = id,
                   .layout = { .padding = { ui_u16(ui, 10), ui_u16(ui, 10), ui_u16(ui, 4), ui_u16(ui, 4) }, .childGap = ui_u16(ui, 5),
                               .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                   .backgroundColor = color_to_clay(color_with_alpha(c->hover, t * 2.0f * c->hover.a / 255.0f)),
                   .cornerRadius = CLAY_CORNER_RADIUS(ui_px(ui, 4)) }) {
                ui_label(ui, title_text, FONT_UI, 14, c->text);
                if (menu_needs_attention(ui, menu)) attention_badge(ui);
                if (open) menu_dropdown(ui, menu, i);
            }
            if (over && ui->mouse_pressed) ui->open_menu = open ? -1 : i;
            if (over && ui->open_menu >= 0 && !open) ui->open_menu = i;   // slide between menus
            ++i;
        }
        ui->menu_count = i;
        if (ui->open_menu >= i) ui->open_menu = -1;
        if (ui->open_menu >= 0) ui->pointer_over_menu |= any_title_hovered;
        if (ui->open_menu >= 0 && ui->mouse_pressed && !ui->pointer_over_menu) ui->open_menu = -1;
    }
}

// ---- Registry --------------------------------------------------------------------------------------------

static void app_root(Ui *ui, const Sexpr *node, LayoutCtx *ctx) {
    CLAY({ .id = CLAY_ID("Root"),
           .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM } }) {
        ctx->horizontal = false;
        render_children(ui, node, ctx);
    }
}

static const struct {
    const char *name;
    ComponentFn render;
} COMPONENTS[] = {
    { "app", app_root },          { "row", row },
    { "column", column },         { "menubar", menubar },
    { "toolbar", toolbar },       { "navbar", navbar },
    { "button", button },         { "separator", separator },
    { "spacer", spacer },         { "engine-status", engine_status_widget },
    { "theme-picker", theme_picker }, { "move-counter", move_counter },
    { "status", status_text },    { "board", board },
    { "panel", panel },           { "tabs", tabs },
    { "modes", modes },           { "mode-switch", mode_switch },
    { "markup-colors", markup_colors_component }, { "markup-counts", markup_counts_component },
    { "board-menu", board_menu_component },
};

bool layout_component_exists(StringView name) {
    for (i32 i = 0; i < (i32)countof(COMPONENTS); ++i) {
        if (sv_eq(name, sv(COMPONENTS[i].name))) return true;
    }
    return sv_eq(name, SV("menu")) || sv_eq(name, SV("mode"));   // only valid inside menubar / modes
}

static void render_node(Ui *ui, const Sexpr *node, LayoutCtx *ctx) {
    StringView name = sexpr_head(node);
    for (i32 i = 0; i < (i32)countof(COMPONENTS); ++i) {
        if (sv_eq(name, sv(COMPONENTS[i].name))) {
            COMPONENTS[i].render(ui, node, ctx);
            return;
        }
    }
    ui_label(ui, arena_format(&ui->frame, "unknown component: " SV_FMT, SV_ARG(name)), FONT_UI, 12, ui->theme->colors.danger);
}

static void render_children(Ui *ui, const Sexpr *node, LayoutCtx *ctx) {
    for (const Sexpr *c = sexpr_next_child(node, NULL); c; c = sexpr_next_child(node, c)) render_node(ui, c, ctx);
}

// ---- Loading ---------------------------------------------------------------------------------------------

// A preset by name: the user's <config>/layouts/NAME.lisp, else the built-in one.
static String preset_path(const Ui *ui, StringView name, bool user_only) {
    String rel = string_format("layouts/" SV_FMT ".lisp", SV_ARG(name));
    String user = path_join(string_sv(&ui->app->config_dir), string_sv(&rel));
    if (user_only || os_file_exists(string_sv(&user))) {
        string_free(&rel);
        return user;
    }
    string_free(&user);
    String data = string_format("data/" SV_FMT, SV_ARG(string_sv(&rel)));
    String builtin = path_join(string_sv(&ui->app->assets_dir), string_sv(&data));
    string_free(&data);
    string_free(&rel);
    return builtin;
}

static String layout_path(const Ui *ui) {
    if (ui->layout_preset.len) return preset_path(ui, string_sv(&ui->layout_preset), false);
    String user = path_join(string_sv(&ui->app->config_dir), SV("layout.lisp"));
    if (os_file_exists(string_sv(&user))) return user;
    string_free(&user);
    return path_join(string_sv(&ui->app->assets_dir), SV("data/layout.lisp"));
}

bool ui_show_coordinates(const Ui *ui) { return ui->layout_coordinates >= 0 ? ui->layout_coordinates == 1 : ui->app->config.show_coordinates; }

void layout_use_preset(Ui *ui, StringView name) {
    if (sv_eq(name, string_sv(&ui->layout_preset))) return;
    string_free(&ui->layout_preset);
    ui->layout_preset = string_from(name);
    if (!layout_load(ui) && name.len) {   // no such preset: back to the usual layout
        string_free(&ui->layout_preset);
        layout_load(ui);
    }
}

static Sexpr *find_child_list(Sexpr *list, const char *head, Sexpr **prev) {
    if (prev) *prev = NULL;
    for (Sexpr *c = list->first, *before = NULL; c; before = c, c = c->next) {
        if (sexpr_is_list(c, head)) {
            if (prev) *prev = before;
            return c;
        }
    }
    return NULL;
}

static Sexpr *last_element(Sexpr *list) {
    Sexpr *c = list->first;
    while (c && c->next) c = c->next;
    return c;
}

// Replaces `old` (a child of `parent`, after `prev`) with `node`.
static void replace_child(Sexpr *parent, Sexpr *prev, Sexpr *old, Sexpr *node) {
    node->next = old->next;
    if (prev) prev->next = node;
    else parent->first = node;
}

// A saved layout (Customize layout, drag and drop, presets) is a copy of the
// whole file. Things the app adds later must still reach it:
//   - menus: nothing in the app edits them, so they come from the built-in layout
//     (a saved (menubar :custom ...) is kept);
//   - toolbar modes: a flat saved toolbar becomes the Analysis mode (its items up to
//     the spacer), with the other modes from the built-in layout.
static void upgrade_saved_layout(Ui *ui, Arena *arena, Sexpr *app_node) {
    String path = path_join(string_sv(&ui->app->assets_dir), SV("data/layout.lisp"));
    String text = { 0 };
    Sexpr *root = NULL;
    SexprError err = { 0 };
    bool ok = os_read_file(string_sv(&path), &text) && sexpr_parse(arena, string_sv(&text), &root, &err) && sexpr_is_list(root->first, "app");
    string_free(&text);
    string_free(&path);
    if (!ok) return;
    // Look everything up in the built-in tree before splicing (splicing relinks its nodes).
    Sexpr *builtin = root->first, *prev, *unused;
    Sexpr *menus = find_child_list(builtin, "menubar", &unused), *bar = find_child_list(builtin, "toolbar", &unused);
    Sexpr *builtin_modes = bar ? find_child_list(bar, "modes", &unused) : NULL;
    // Older saved layouts get the built-in board menus (copied now: the menubar
    // splice below relinks the built-in list right before them).
    Sexpr *board_menus = NULL, *board_menus_tail = NULL;
    if (!find_child_list(app_node, "board-menu", &unused)) {
        for (Sexpr *c = builtin->first; c; c = c->next) {
            if (!sexpr_is_list(c, "board-menu")) continue;
            Sexpr *copy = arena_new(arena, Sexpr);
            *copy = *c;
            copy->next = NULL;
            if (board_menus_tail) board_menus_tail->next = copy;
            else board_menus = copy;
            board_menus_tail = copy;
        }
    }
    Sexpr *saved_menus = find_child_list(app_node, "menubar", &prev);
    if (saved_menus && menus && !sexpr_flag(saved_menus, "custom")) replace_child(app_node, prev, saved_menus, menus);
    if (board_menus) last_element(app_node)->next = board_menus;

    Sexpr *saved_bar = find_child_list(app_node, "toolbar", &prev);
    if (!saved_bar || find_child_list(saved_bar, "modes", &unused) || !builtin_modes) return;
    // (toolbar (mode-switch) (separator) (modes :grow (mode analysis ...saved items...) ...other modes...) ...saved tail...)
    Sexpr *tpl = NULL;
    if (!sexpr_parse(arena, SV("(toolbar (mode-switch) (separator) (modes :grow (mode analysis :label toolbar.analysis :fallback \"Analysis\")))"), &tpl, &err)) {
        return;
    }
    Sexpr *new_bar = tpl->first, *new_modes = find_child_list(new_bar, "modes", &unused);
    Sexpr *analysis = find_child_list(new_modes, "mode", &unused);
    // Saved items: the head symbol, then items; split at the first (spacer).
    Sexpr *items = saved_bar->first ? saved_bar->first->next : NULL, *tail = NULL, *before_spacer = NULL;
    for (Sexpr *c = items; c; before_spacer = c, c = c->next) {
        if (sexpr_is_list(c, "spacer")) {
            tail = c->next;
            if (before_spacer) before_spacer->next = NULL;
            else items = NULL;
            break;
        }
    }
    last_element(analysis)->next = items;
    // The built-in modes other than analysis.
    Sexpr *after = analysis;
    for (Sexpr *m = builtin_modes->first; m; m = m->next) {
        if (!sexpr_is_list(m, "mode")) continue;
        const Sexpr *name = sexpr_next_arg(m, NULL);
        if (name && sv_eq(name->text, SV("analysis"))) continue;
        Sexpr *copy = arena_new(arena, Sexpr);
        *copy = *m;
        copy->next = NULL;
        after->next = copy;
        after = copy;
    }
    last_element(new_bar)->next = tail;
    replace_child(app_node, prev, saved_bar, new_bar);
}

bool layout_load(Ui *ui) {
    String path = layout_path(ui);
    String text = { 0 };
    bool ok = os_read_file(string_sv(&path), &text);
    Arena arena = { 0 };
    Sexpr *root = NULL;
    SexprError err = { 0 };
    if (ok && !sexpr_parse(&arena, string_sv(&text), &root, &err)) {
        log_error("%s:%d:%d: %s", string_cstr(&path), err.line, err.column, err.message);
        ok = false;
    }
    if (ok && !sexpr_is_list(root->first, "app")) {
        log_error("%s: the layout must be a single (app ...) form", string_cstr(&path));
        ok = false;
    }
    String builtin = path_join(string_sv(&ui->app->assets_dir), SV("data/layout.lisp"));
    if (ok && !sv_eq(string_sv(&path), string_sv(&builtin))) upgrade_saved_layout(ui, &arena, root->first);
    string_free(&builtin);
    if (ok) {   // swap in the new tree (keep the old one on errors)
        arena_free(&ui->layout_arena);
        ui->layout_arena = arena;
        ui->layout_root = root->first;
        StringView coords = sexpr_prop_text(ui->layout_root, "coordinates", SV(""));
        ui->layout_coordinates = sv_eq(coords, SV("on")) ? 1 : sv_eq(coords, SV("off")) ? 0 : -1;
        ui->board_menus[0] = ui->board_menus[1] = NULL;
        ui->board_menu = -1;
        for (const Sexpr *c = sexpr_next_child(ui->layout_root, NULL); c; c = sexpr_next_child(ui->layout_root, c)) {
            const Sexpr *which = sexpr_is_list(c, "board-menu") ? sexpr_next_arg(c, NULL) : NULL;
            if (which && sv_eq(which->text, SV("empty"))) ui->board_menus[0] = c;
            if (which && sv_eq(which->text, SV("stone"))) ui->board_menus[1] = c;
        }
        log_info("layout: %s", string_cstr(&path));
    } else {
        arena_free(&arena);
    }
    string_free(&ui->layout_file);
    ui->layout_file = path;
    ui->layout_mtime = os_file_mtime(string_sv(&ui->layout_file));
    string_free(&text);
    return ok;
}

void layout_write_user(Ui *ui, StringView text) {
    // While a preset is in use (the game layout), changes go to the user's copy of it.
    String path = ui->layout_preset.len ? preset_path(ui, string_sv(&ui->layout_preset), true)
                                        : path_join(string_sv(&ui->app->config_dir), SV("layout.lisp"));
    os_make_dirs(string_sv(&ui->app->config_dir));
    if (ui->layout_preset.len) {
        String dir = path_join(string_sv(&ui->app->config_dir), SV("layouts"));
        os_make_dirs(string_sv(&dir));
        string_free(&dir);
    }
    if (!os_write_file(string_sv(&path), text)) app_set_status(ui->app, "Could not write %s", string_cstr(&path));
    string_free(&path);
    layout_load(ui);
}

void layout_free(Ui *ui) {
    arena_free(&ui->layout_arena);
    ui->layout_root = NULL;
    string_free(&ui->layout_file);
    string_free(&ui->layout_preset);
}

void layout_build(Ui *ui) {
    ui->pointer_over_menu = false;
    if (ui->app->options.window.len) {   // a pop-up as a window of its own (app/window_link.h): that pop-up and nothing else
        ui_dialogs(ui);
        return;
    }
    // Hot reload: re-read the layout when its file changes (checked twice a second).
    if (os_time_seconds() - ui->layout_checked > 0.5) {
        ui->layout_checked = os_time_seconds();
        if (os_file_mtime(string_sv(&ui->layout_file)) != ui->layout_mtime) layout_load(ui);
    }
    layout_drag_update(ui);   // uses last frame's sidebar
    ui->sidebar_column = NULL;
    ui->sidebar_stack_count = ui->sidebar_tab_count = 0;
    ui->panel_stack_index = -1;
    LayoutCtx ctx = { 0 };
    if (ui->layout_root) render_node(ui, ui->layout_root, &ctx);
    board_context_menu(ui);
    layout_drag_overlay(ui);
    ui_dialogs(ui);
}

// Visits every node (depth-first) — used for validation.
void layout_visit(const Sexpr *node, void (*visit)(const Sexpr *node, void *user), void *user) {
    if (!node) return;
    visit(node, user);
    for (const Sexpr *c = sexpr_next_child(node, NULL); c; c = sexpr_next_child(node, c)) layout_visit(c, visit, user);
}
