#include "ui/ui.h"
#include "platform/os.h"

#include <stdarg.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

Clay_String ui_str(Ui *ui, StringView s) {
    StringView copy = arena_copy_sv(&ui->frame, s);
    return (Clay_String){ .isStaticallyAllocated = false, .length = (i32)copy.len, .chars = copy.data };
}

Clay_String ui_fmt(Ui *ui, const char *fmt, ...) {
    char buffer[1024];
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(buffer, sizeof(buffer), fmt, args);
    va_end(args);
    return ui_str(ui, sv_from_parts(buffer, CLAMP(n, 0, (int)sizeof(buffer) - 1)));
}

CustomElement *ui_custom(Ui *ui, CustomDrawFn draw, void *user) {
    CustomElement *e = arena_new(&ui->frame, CustomElement);
    e->draw = draw;
    e->user = user;
    return e;
}

Clay_TextElementConfig *ui_text_style(Ui *ui, FontRole role, f32 size, Color color) {
    return CLAY_TEXT_CONFIG({ .fontId = (u16)role, .fontSize = ui_u16(ui, size), .textColor = color_to_clay(color),
                              .wrapMode = CLAY_TEXT_WRAP_WORDS });
}

void ui_label(Ui *ui, StringView text, FontRole role, f32 size, Color color) {
    CLAY_TEXT(ui_str(ui, text), ui_text_style(ui, role, size, color));
}

static isize char_start(StringView s, isize i) {   // the start of the character that byte i is in
    while (i > 0 && i < s.len && ((u8)s.data[i] & 0xC0) == 0x80) i--;
    return i;
}

static isize char_after(StringView s, isize i) {   // the start of the character after the one at i
    if (i < s.len) i++;
    while (i < s.len && ((u8)s.data[i] & 0xC0) == 0x80) i++;
    return i;
}

static void label_rows(Ui *ui, StringView text, FontRole role, f32 px, f32 cell, Clay_TextElementConfig *style, f32 width) {
    while (text.len) {
        StringView line = sv_chop_char(&text, '\n');
        do {
            isize take = line.len;
            if (cell > 0) {
                take = char_start(line, MIN(line.len, MAX((isize)(width / cell), 1)));
            } else if (line.len > 1 && font_measure(ui->fonts, role, px, sv_take(line, MIN(line.len, 512))).x > width) {
                // From a first guess by the average width: back while it is too wide, on while one more fits.
                StringView head = sv_take(line, MIN(line.len, 512));
                take = char_start(line, MAX((isize)((f32)head.len * width / font_measure(ui->fonts, role, px, head).x), 1));
                while (take > 1 && font_measure(ui->fonts, role, px, sv_take(line, take)).x > width) take = char_start(line, take - 1);
                for (isize next = char_after(line, take); next <= head.len && next > take; next = char_after(line, take)) {
                    if (font_measure(ui->fonts, role, px, sv_take(line, next)).x > width) break;
                    take = next;
                }
            }
            if (take < 1) take = char_after(line, 0);
            if (take < line.len) {   // at a space, when the row has one in its second half
                isize space = take;
                while (space > take / 2 && line.data[space] != ' ') space--;
                if (space > 0 && line.data[space] == ' ') take = space;
            }
            CLAY_TEXT(ui_str(ui, sv_take(line, take)), style);
            line = sv_drop(line, take);
            if (line.len && line.data[0] == ' ') line = sv_drop(line, 1);
        } while (line.len);
    }
}

void ui_label_rows(Ui *ui, StringView text, FontRole role, f32 size, Color color, f32 width) {
    f32 px = (f32)ui_u16(ui, size);
    Clay_TextElementConfig *style = CLAY_TEXT_CONFIG({ .fontId = (u16)role, .fontSize = ui_u16(ui, size), .textColor = color_to_clay(color),
                                                       .wrapMode = CLAY_TEXT_WRAP_NONE });
    // The fixed-width font needs no measuring (a console holds thousands of lines): a character is one cell wide,
    // or two for three bytes and more, so bytes are never fewer than cells.
    f32 cell = role == FONT_MONO ? font_measure(ui->fonts, role, px, SV("M")).x : 0.0f;
    width = fmaxf(width, px * 4.0f);
    bool one = sv_find_char(text, '\n') < 0 &&
               (cell > 0 ? (f32)text.len * cell <= width : text.len <= 512 && font_measure(ui->fonts, role, px, text).x <= width);
    if (one) {   // (the usual case: one element, as ui_label makes)
        CLAY_TEXT(ui_str(ui, text), style);
        return;
    }
    CLAY({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM } }) {   // the rows one below the other, whatever they are in
        label_rows(ui, text, role, px, cell, style, width);
    }
}

f32 ui_modal_inner(const Ui *ui) { return ui->modal_width - 2.0f * (f32)ui_u16(ui, 20); }

void ui_label_fit(Ui *ui, StringView text, FontRole role, f32 size, Color color, bool elide_left) {
    // A clipping box lets Clay give the text less than its full width; the renderer
    // then shortens what runs past the edge (clay_render.c).
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) } }, .clip = { .horizontal = true } }) {
        CLAY_TEXT(ui_str(ui, text), CLAY_TEXT_CONFIG({ .fontId = (u16)role, .fontSize = ui_u16(ui, size), .textColor = color_to_clay(color),
                                                       .wrapMode = CLAY_TEXT_WRAP_NONE, .userData = elide_left ? CLAY_TEXT_ELIDE_LEFT : NULL }));
    }
}

bool ui_clicked(Ui *ui, Clay_ElementId id, bool enabled) {
    bool over = Clay_PointerOver(id);
    if (over && ui->mouse_pressed && enabled) ui->active_id = id.id;
    bool click = over && ui->mouse_released && ui->active_id == id.id && enabled;
    if (ui->mouse_released && ui->active_id == id.id) ui->active_id = 0;
    return click;
}

bool ui_button(Ui *ui, Clay_ElementId id, StringView label, ButtonStyle style, bool checked, bool enabled) {
    const ThemeColors *c = &ui->theme->colors;
    bool over = Clay_PointerOver(id) && enabled;
    bool pressed = over && ui->mouse_down && ui->active_id == id.id;
    // Colours ease between rest / hover / checked states instead of snapping.
    bool filled = style == BUTTON_PRIMARY || checked;
    f32 fill = anim_towards(&ui->anim, id.id ^ 0x5EEDu, filled ? 1.0f : 0.0f, 14.0f, filled ? 1.0f : 0.0f);
    f32 hover = anim_towards(&ui->anim, id.id, over ? 1.0f : 0.0f, 16.0f, 0.0f);
    Color rest = style == BUTTON_NORMAL ? c->surface_alt : color_with_alpha(c->hover, 0.0f);
    Color rest_hover = style == BUTTON_NORMAL ? color_lerp(c->surface_alt, c->text, 0.06f) : c->hover;
    Color plain = color_lerp(rest, rest_hover, hover);
    Color accent = color_lerp(c->accent, c->surface, 0.15f * hover);
    Color bg = color_lerp(plain, accent, fill);
    Color fg = color_lerp(c->text, c->accent_text, fill);
    Color border = style == BUTTON_NORMAL ? color_with_alpha(c->border, (1.0f - fill) * c->border.a / 255.0f) : (Color){ 0, 0, 0, 0 };
    if (pressed) bg = color_lerp(bg, c->text, 0.12f);
    if (!enabled) {
        fg = color_with_alpha(c->text_muted, 0.55f);
        if (style == BUTTON_PRIMARY || checked) bg = c->surface_alt;
    }

    // "@icon text" labels: a vector icon, then optional text.
    i32 icon = -1;
    StringView text = label;
    if (sv_starts_with(label, SV("@"))) {
        StringView tail = label;
        icon = icon_find(sv_chop_char(&tail, ' '));
        text = sv_trim(tail);
    }
    bool icon_only = icon >= 0 && text.len == 0;
    bool small = style == BUTTON_SMALL;
    u16 pad_x = ui_u16(ui, small ? 4 : icon_only ? 6 : 10), pad_y = ui_u16(ui, small ? 2 : 6);
    f32 text_size = small ? 12.0f : 14.0f;
    // Never narrower than its content: a row that runs out of room clips or scrolls
    // (see bar() in layout.c) instead of squeezing the label out of the button.
    f32 min_w = 2.0f * pad_x;
    if (icon >= 0) min_w += ui_px(ui, 18);
    if (text.len) min_w += font_measure(ui->fonts, FONT_UI_BOLD, (f32)ui_u16(ui, text_size), text).x + (icon >= 0 ? ui_px(ui, 5) : 0);
    CLAY({ .id = id,
           .layout = { .sizing = { CLAY_SIZING_FIT(ceilf(min_w)), CLAY_SIZING_FIT(0) },
                       .padding = { pad_x, pad_x, pad_y, pad_y }, .childGap = ui_u16(ui, 5),
                       .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } },
           .backgroundColor = color_to_clay(bg),
           .cornerRadius = CLAY_CORNER_RADIUS(ui_px(ui, ui->theme->shape.radius * 0.6f)),
           .border = { .color = color_to_clay(border), .width = CLAY_BORDER_OUTSIDE(border.a ? 1 : 0) } }) {
        if (icon >= 0) ui_icon(ui, icon, 18, fg);
        if (text.len) {
            CLAY_TEXT(ui_str(ui, text), CLAY_TEXT_CONFIG({ .fontId = FONT_UI_BOLD, .fontSize = ui_u16(ui, text_size),
                                                           .textColor = color_to_clay(fg), .wrapMode = CLAY_TEXT_WRAP_NONE }));
        }
    }
    return ui_clicked(ui, id, enabled);
}

StringView ui_command_icon(const Ui *ui, StringView command_id) { return kv_get(&ui->app->icons, command_id, SV("")); }

bool ui_command_names_setting(const Ui *ui, StringView command_id) {
    StringView rest = kv_get(&ui->app->icons, SV("names_setting"), SV(""));
    for (StringView id = sv_chop_token(&rest); id.len; id = sv_chop_token(&rest)) {
        if (sv_eq(id, command_id)) return true;
    }
    return false;
}

void ui_command_button(Ui *ui, StringView command_id, StringView icon, ButtonStyle style, u32 index) {
    ui_command_button_ex(ui, command_id, icon, false, style, index);
}

void ui_command_button_ex(Ui *ui, StringView command_id, StringView icon, bool with_label, ButtonStyle style, u32 index) {
    App *app = ui->app;
    const CommandDef *cmd = command_find(&app->commands, command_id);
    if (!cmd) {
        ui_label(ui, command_id, FONT_UI, 12, ui->theme->colors.danger);
        return;
    }
    // A toggle shows its state: filled when on, plain when off, whatever its style.
    // (:style primary drew it filled always, so Analyze looked on while off.)
    if (cmd->checked && style == BUTTON_PRIMARY) style = BUTTON_NORMAL;
    char key[128];
    snprintf(key, sizeof(key), "command.%s", cmd->id);
    StringView label = icon.len ? icon : app_tr(app, key, cmd->label);
    if (icon.len && with_label) {
        StringView translated = app_tr(app, key, cmd->label);
        label = arena_format(&ui->frame, SV_FMT " " SV_FMT, SV_ARG(icon), SV_ARG(translated));
    }
    Clay_ElementId id = Clay_GetElementIdWithIndex(ui_str(ui, command_id), index);
    if (ui_button(ui, id, label, style, command_is_checked(&app->commands, cmd), command_is_enabled(&app->commands, cmd))) {
        command_execute(&app->commands, command_id);
    }
    // Tooltip: the command's name and its key (from the keymap, so a rebinding shows).
    StringView name = app_tr(app, key, cmd->label);
    char chord[48] = "";
    const KeyBinding *binding = keymap_find_command(&app->keymap, command_id);
    if (binding) key_chord_format(binding->chord, chord, sizeof(chord));
    ui_tooltip(ui, id, chord[0] ? arena_format(&ui->frame, SV_FMT "   %s", SV_ARG(name), chord) : name);
}

void ui_tooltip(Ui *ui, Clay_ElementId id, StringView text) {
    if (!text.len || !Clay_PointerOver(id)) return;
    ui->tip_seen = true;
    f64 now = os_time_seconds();
    if (ui->tip_id != id.id || ui->mouse_down) ui->tip_id = id.id, ui->tip_since = now;   // a click hides it until the mouse rests again
    if (now - ui->tip_since < 0.5) return;
    const ThemeColors *c = &ui->theme->colors;
    Clay_ElementData at = Clay_GetElementData(id);
    if (!at.found) return;
    // Below the element (above it in the lower half of the window); kept inside the
    // window at the left and right edges.
    bool up = at.boundingBox.y > (f32)GetScreenHeight() * 0.5f;
    f32 mid = at.boundingBox.x + at.boundingBox.width * 0.5f, w = (f32)GetScreenWidth();
    Clay_FloatingAttachPointType x_el = mid < w * 0.15f ? CLAY_ATTACH_POINT_LEFT_TOP : mid > w * 0.85f ? CLAY_ATTACH_POINT_RIGHT_TOP : CLAY_ATTACH_POINT_CENTER_TOP;
    Clay_FloatingAttachPointType el = up ? (Clay_FloatingAttachPointType)(x_el + 2) : x_el;          // *_TOP -> *_BOTTOM
    Clay_FloatingAttachPointType parent = up ? x_el : (Clay_FloatingAttachPointType)(x_el + 2);
    CLAY({ .floating = { .attachTo = CLAY_ATTACH_TO_ELEMENT_WITH_ID, .parentId = id.id, .zIndex = 300,
                         .offset = { 0, up ? -ui_px(ui, 6) : ui_px(ui, 6) },
                         .attachPoints = { .element = el, .parent = parent },
                         .pointerCaptureMode = CLAY_POINTER_CAPTURE_MODE_PASSTHROUGH },
           .layout = { .padding = { ui_u16(ui, 8), ui_u16(ui, 8), ui_u16(ui, 4), ui_u16(ui, 4) } },
           .backgroundColor = color_to_clay(color_with_alpha(c->surface, 1.0f)),
           .cornerRadius = CLAY_CORNER_RADIUS(ui_px(ui, 4)),
           .border = { .color = color_to_clay(c->border), .width = CLAY_BORDER_OUTSIDE(1) } }) {
        CLAY_TEXT(ui_str(ui, text), CLAY_TEXT_CONFIG({ .fontId = FONT_UI, .fontSize = ui_u16(ui, 12),
                                                       .textColor = color_to_clay(c->text), .wrapMode = CLAY_TEXT_WRAP_NONE }));
    }
}

Clay_ElementDeclaration ui_card(Ui *ui, Clay_ElementId id) {
    const Theme *t = ui->theme;
    return (Clay_ElementDeclaration){
        .id = id,
        .layout = { .sizing = { CLAY_SIZING_GROW(0), ui->in_tab ? CLAY_SIZING_GROW(0) : CLAY_SIZING_FIT(0) },
                    .padding = CLAY_PADDING_ALL(ui_u16(ui, t->shape.padding)),
                    .childGap = ui_u16(ui, 8),
                    .layoutDirection = CLAY_TOP_TO_BOTTOM },
        .backgroundColor = color_to_clay(t->colors.surface),
        .cornerRadius = CLAY_CORNER_RADIUS(ui_px(ui, t->shape.radius)),
        .border = { .color = color_to_clay(t->colors.border), .width = CLAY_BORDER_OUTSIDE((u16)t->shape.border_width) },
    };
}

Clay_ElementDeclaration ui_scroll_area(Ui *ui, Clay_ElementId id, f32 height) {
    Clay_SizingAxis h = ui->in_tab ? CLAY_SIZING_GROW(0) : height > 0 ? CLAY_SIZING_FIXED(ui_px(ui, height)) : CLAY_SIZING_FIT(0);
    return (Clay_ElementDeclaration){
        .id = id,
        .layout = { .sizing = { CLAY_SIZING_GROW(0), h }, .layoutDirection = CLAY_TOP_TO_BOTTOM },
        .clip = { .vertical = true, .childOffset = Clay_GetScrollOffset() },
    };
}

void ui_card_title(Ui *ui, StringView title) {
    if (ui->in_tab) return;   // the tab bar already names the panel
    CLAY_TEXT(ui_str(ui, title), CLAY_TEXT_CONFIG({ .fontId = FONT_UI_BOLD, .fontSize = ui_u16(ui, 12),
                                                    .textColor = color_to_clay(ui->theme->colors.text_muted),
                                                    .letterSpacing = 1, .wrapMode = CLAY_TEXT_WRAP_NONE }));
}

// ---- Help popovers ----

void ui_help_button(Ui *ui, StringView topic) {
    const ThemeColors *c = &ui->theme->colors;
    bool open = sv_eq(sv(ui->help_topic), topic);
    Clay_ElementId id = Clay_GetElementIdWithIndex(CLAY_STRING("HelpButton"), (u32)(topic.len ? (u8)topic.data[0] * 131u + (u32)topic.len * 7u + (u8)topic.data[topic.len - 1] : 0));
    bool over = Clay_PointerOver(id);
    if (over) ui->help_button_hovered = true;
    f32 size = ui_px(ui, 18);
    CLAY({ .id = id, .layout = { .sizing = { CLAY_SIZING_FIXED(size), CLAY_SIZING_FIXED(size) } } }) {
        ui_icon(ui, icon_find(SV("help")), 18, open || over ? c->accent : c->text_muted);
        if (open) {
            // Popover below the button, right-aligned with it.
            f32 width = ui_px(ui, 300);
            char key[64];
            snprintf(key, sizeof(key), "help." SV_FMT ".title", SV_ARG(topic));
            StringView title = app_tr(ui->app, key, "");
            snprintf(key, sizeof(key), "help." SV_FMT ".text", SV_ARG(topic));
            StringView text = app_tr(ui->app, key, "");
            // "{rank}" stands for the rank the Deep report compares with.
            for (isize at = sv_find(text, SV("{rank}")); at >= 0; at = sv_find(text, SV("{rank}"))) {
                StringView label = rank_label(CLAMP(ui->app->config.report_compare_rank, 0, RANK_COUNT - 1));
                text = arena_format(&ui->frame, SV_FMT SV_FMT SV_FMT, SV_ARG(sv_take(text, at)), SV_ARG(label), SV_ARG(sv_drop(text, at + 6)));
            }
            // Opens upwards when the button is in the lower half of the window.
            Clay_ElementData button = Clay_GetElementData(id);
            bool up = button.found && button.boundingBox.y > (f32)GetScreenHeight() * 0.5f;
            // As tall as the room above / below the button allows; longer texts scroll.
            f32 room = button.found ? (up ? button.boundingBox.y : (f32)GetScreenHeight() - button.boundingBox.y - button.boundingBox.height)
                                    : (f32)GetScreenHeight() * 0.5f;
            f32 max_h = fmaxf(room - ui_px(ui, 16), ui_px(ui, 80));
            Clay_FloatingAttachPoints attach = up ? (Clay_FloatingAttachPoints){ .element = CLAY_ATTACH_POINT_RIGHT_BOTTOM, .parent = CLAY_ATTACH_POINT_RIGHT_TOP }
                                                  : (Clay_FloatingAttachPoints){ .element = CLAY_ATTACH_POINT_RIGHT_TOP, .parent = CLAY_ATTACH_POINT_RIGHT_BOTTOM };
            CLAY({ .id = CLAY_ID("HelpPopover"),
                   .floating = { .attachTo = CLAY_ATTACH_TO_PARENT, .zIndex = 250, .offset = { 0, up ? -ui_px(ui, 6) : ui_px(ui, 6) },   // above dialogs (200) and their scrollbars
                                 .attachPoints = attach },
                   .layout = { .sizing = { CLAY_SIZING_FIXED(width), CLAY_SIZING_FIT(0, max_h) }, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                               .padding = CLAY_PADDING_ALL(ui_u16(ui, 12)) },
                   .backgroundColor = color_to_clay(color_with_alpha(c->surface, 1.0f)),   // opaque: themes may have translucent surfaces
                   .cornerRadius = CLAY_CORNER_RADIUS(ui_px(ui, 6)),
                   .border = { .color = color_to_clay(c->accent), .width = CLAY_BORDER_OUTSIDE(1) } }) {
                Clay_ElementId scroll = CLAY_ID("HelpPopoverScroll");
                CLAY({ .id = scroll,
                       .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0, max_h - ui_px(ui, 24)) }, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                                   .padding = { 0, ui_u16(ui, 10), 0, 0 }, .childGap = ui_u16(ui, 6) },
                       .clip = { .vertical = true, .childOffset = Clay_GetScrollOffset() } }) {
                    if (title.len) ui_label(ui, title, FONT_UI_BOLD, 13, c->text);
                    // Paragraphs separated by blank lines ("\n\n" in the l10n file); Clay wraps them.
                    StringView rest = text;
                    while (rest.len > 0) {
                        isize gap = sv_find(rest, SV("\n\n"));
                        StringView para = gap >= 0 ? sv_take(rest, gap) : rest;
                        rest = gap >= 0 ? sv_drop(rest, gap + 2) : SV("");
                        CLAY_TEXT(ui_str(ui, para), CLAY_TEXT_CONFIG({ .fontId = FONT_UI, .fontSize = ui_u16(ui, 12),
                                                                       .textColor = color_to_clay(c->text), .lineHeight = ui_u16(ui, 17) }));
                    }
                    ui_scrollbar(ui, scroll, 250);
                }
            }
        }
    }
    if (over && ui->mouse_pressed) {
        if (open) {
            ui->help_topic[0] = '\0';
        } else {
            snprintf(ui->help_topic, sizeof(ui->help_topic), SV_FMT, SV_ARG(topic));
        }
    }
}

void ui_card_title_help(Ui *ui, StringView title, StringView topic) {
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) } } }) { ui_card_title(ui, title); }
        ui_help_button(ui, topic);
    }
}

static bool is_cjk(u32 cp) {
    return (cp >= 0x2E80 && cp <= 0x9FFF) || (cp >= 0xAC00 && cp <= 0xD7AF) || (cp >= 0xF900 && cp <= 0xFAFF) ||
           (cp >= 0xFF00 && cp <= 0xFFEF) || (cp >= 0x20000 && cp <= 0x2FFFF);
}

StringView ui_wrap_text(Ui *ui, StringView text, FontRole role, f32 size, f32 max_width) {
    f32 px = ui_px(ui, size);
    String out = { 0 };
    string_reserve(&out, text.len + 32);
    f32 line_width = 0;
    isize last_break_out = -1;      // index in `out` where a break may be inserted
    f32 width_at_break = 0;
    StringView rest = text;
    while (rest.len > 0) {
        StringView before = rest;
        u32 cp = utf8_next(&rest);
        StringView ch = sv_take(before, before.len - rest.len);
        if (cp == '\n') {
            string_push_char(&out, '\n');
            line_width = 0;
            last_break_out = -1;
            continue;
        }
        f32 w = font_measure(ui->fonts, role, px, ch).x;
        if (line_width + w > max_width && line_width > 0) {
            if (cp == ' ') {   // break at this space, drop it
                string_push_char(&out, '\n');
                line_width = 0;
                last_break_out = -1;
                continue;
            }
            if (is_cjk(cp) || last_break_out < 0) {
                string_push_char(&out, '\n');
                line_width = 0;
            } else {
                out.data[last_break_out] = '\n';   // turn the last space into a newline
                line_width -= width_at_break;
            }
            last_break_out = -1;
        }
        if (cp == ' ') {
            last_break_out = out.len;
            width_at_break = line_width + w;
        } else if (is_cjk(cp)) {
            last_break_out = -1;
        }
        string_push(&out, ch);
        line_width += w;
    }
    StringView result = arena_copy_sv(&ui->frame, string_sv(&out));
    string_free(&out);
    return result;
}

bool ui_toggle(Ui *ui, Clay_ElementId id, bool on) {
    const ThemeColors *c = &ui->theme->colors;
    f32 w = ui_px(ui, 38), h = ui_px(ui, 22), knob = h - ui_px(ui, 6);
    bool over = Clay_PointerOver(id);
    f32 t = anim_towards(&ui->anim, id.id, on ? 1.0f : 0.0f, 16.0f, on ? 1.0f : 0.0f);   // knob slides
    f32 hover = anim_towards(&ui->anim, id.id ^ 0xB0B0u, over ? 1.0f : 0.0f, 16.0f, 0.0f);
    Color track = color_lerp(color_lerp(c->surface_alt, c->text, 0.18f), c->accent, t);
    track = color_lerp(track, c->text, 0.08f * hover);
    f32 pad = ui_px(ui, 3);
    u16 left = (u16)(pad + t * (w - knob - 2 * pad) + 0.5f);
    CLAY({ .id = id,
           .layout = { .sizing = { CLAY_SIZING_FIXED(w), CLAY_SIZING_FIXED(h) },
                       .padding = { left, 0, (u16)pad, (u16)pad },
                       .childAlignment = { CLAY_ALIGN_X_LEFT, CLAY_ALIGN_Y_CENTER } },
           .backgroundColor = color_to_clay(track),
           .cornerRadius = CLAY_CORNER_RADIUS(h * 0.5f) }) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(knob), CLAY_SIZING_FIXED(knob) } },
               .backgroundColor = color_to_clay(color_lerp(c->surface, c->accent_text, t)),
               .cornerRadius = CLAY_CORNER_RADIUS(knob * 0.5f) }) {}
    }
    return over && ui->mouse_pressed;
}

void ui_scrollbar(Ui *ui, Clay_ElementId id, i16 z_index) {
    Clay_ScrollContainerData data = Clay_GetScrollContainerData(id);
    if (!data.found || !data.scrollPosition) return;
    f32 view = data.scrollContainerDimensions.height, content = data.contentDimensions.height;
    if (content <= view + 1.0f) return;
    const ThemeColors *c = &ui->theme->colors;
    f32 track = view - ui_px(ui, 8), thumb = fmaxf(ui_px(ui, 28), track * view / content);
    f32 range = content - view, t = range > 0 ? CLAMP(-data.scrollPosition->y / range, 0.0f, 1.0f) : 0;
    Clay_ElementId bar = CLAY_IDI("Scrollbar", id.id);
    bool dragging = ui->scrollbar_drag == bar.id;
    bool over = Clay_PointerOver(bar);
    f32 w = ui_px(ui, over || dragging ? 8 : 5);
    CLAY({ .id = bar,
           .layout = { .sizing = { CLAY_SIZING_FIXED(w), CLAY_SIZING_FIXED(thumb) } },
           .backgroundColor = color_to_clay(color_with_alpha(c->text_muted, over || dragging ? 0.6f : 0.35f)),
           .cornerRadius = CLAY_CORNER_RADIUS(w * 0.5f),
           .floating = { .attachTo = CLAY_ATTACH_TO_PARENT,
                         .attachPoints = { .element = CLAY_ATTACH_POINT_RIGHT_TOP, .parent = CLAY_ATTACH_POINT_RIGHT_TOP },
                         .offset = { -ui_px(ui, 2), ui_px(ui, 4) + (track - thumb) * t },
                         .zIndex = (i16)(z_index + 1) } }) {}
    if (over && ui->mouse_pressed) {
        ui->scrollbar_drag = bar.id;
        ui->scrollbar_grab = ui->mouse.y - (track - thumb) * t;
    }
    if (dragging) {
        if (!ui->mouse_down) {
            ui->scrollbar_drag = 0;
        } else if (track > thumb) {
            f32 nt = CLAMP((ui->mouse.y - ui->scrollbar_grab) / (track - thumb), 0.0f, 1.0f);
            data.scrollPosition->y = -nt * range;
        }
    }
}
