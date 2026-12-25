// console_dialog.c - View -> Console (F8, or a click on the engine status): what Gifu sends its engines, their
// replies, their log (KataGo's start-up: backend, OpenCL tuning, network loading, errors) and Gifu's own log, newest
// at the bottom. A command typed below goes to the main engine as is.
#include "base/console.h"
#include "ui/ui.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

enum { SHOWN_MAX = 800 };   // the newest matching lines laid out (Clay lays out every element each frame)

static StringView kind_name(Ui *ui, ConsoleKind k) {
    switch (k) {
        case CONSOLE_SENT: return app_tr(ui->app, "console.sent", "Commands");
        case CONSOLE_REPLY: return app_tr(ui->app, "console.replies", "Replies");
        case CONSOLE_ENGINE_LOG: return app_tr(ui->app, "console.engine_log", "Engine log");
        case CONSOLE_ANALYSIS: return app_tr(ui->app, "console.analysis", "Analysis lines");
        case CONSOLE_APP: return app_tr(ui->app, "console.app_log", "Gifu log");
        default: return SV("");
    }
}

// KataGo also echoes every command and reply into its log ("...: Controller: 3 kata-analyze", "...: =3"): those
// repeat the Commands / Replies lines and are left out.
static bool engine_echo(const ConsoleLine *l) {
    if (l->kind != CONSOLE_ENGINE_LOG) return false;
    StringView t = string_sv(&l->text);
    isize colon = sv_find(t, SV(": "));
    if (colon < 0 || colon > 30) return false;
    StringView rest = sv_drop(t, colon + 2);
    return sv_starts_with(rest, SV("Controller: ")) || (rest.len > 0 && (rest.data[0] == '=' || rest.data[0] == '?') &&
                                                        rest.len > 1 && rest.data[1] >= '0' && rest.data[1] <= '9');
}

static Color kind_color(Ui *ui, ConsoleKind k) {
    const ThemeColors *c = &ui->theme->colors;
    switch (k) {
        case CONSOLE_SENT: return c->accent;
        case CONSOLE_REPLY: return c->text;
        case CONSOLE_ENGINE_LOG: return c->text_muted;
        case CONSOLE_ANALYSIS: return color_with_alpha(c->text_muted, 0.7f);
        default: return color_with_alpha(c->text, 0.8f);
    }
}

// The width ui_button gives a text button (widgets.c).
static f32 button_width(Ui *ui, StringView label) {
    return 2.0f * (f32)ui_u16(ui, 10) + ceilf(font_measure(ui->fonts, FONT_UI_BOLD, (f32)ui_u16(ui, 14), label).x);
}

static void copy_lines(Ui *ui, u8 show) {
    String all = { 0 };
    for (i64 s = console_first_seq(); s <= console_last_seq(); ++s) {
        ConsoleLine l;
        if (!console_get(s, &l)) continue;
        if (((show >> l.kind) & 1u) && !engine_echo(&l)) string_pushf(&all, "%8.2f  %-8s %s\n", l.time, l.source, string_cstr(&l.text));
        string_free(&l.text);
    }
    SetClipboardText(string_cstr(&all));
    string_free(&all);
    app_set_status(ui->app, "Console copied");
}

static void console_body(Ui *ui, void *user) {
    UNUSED(user);
    const ThemeColors *c = &ui->theme->colors;
    u8 *show = &ui->console_show;
    app_console_capture(ui->app, (*show & (1u << CONSOLE_ANALYSIS)) != 0);
    // Filters and actions: the five kinds, then Copy and Clear at the right. In as many rows as the dialog's
    // width needs (a small window, or large text), so that no button hangs outside it.
    enum { BUTTONS = CONSOLE_KIND_COUNT + 2 };
    StringView labels[BUTTONS];
    i32 row_of[BUTTONS];
    for (i32 k = 0; k < CONSOLE_KIND_COUNT; ++k) labels[k] = kind_name(ui, (ConsoleKind)k);
    labels[CONSOLE_KIND_COUNT] = app_tr(ui->app, "console.copy", "Copy");
    labels[CONSOLE_KIND_COUNT + 1] = app_tr(ui->app, "console.clear", "Clear");
    f32 avail = ui_modal_inner(ui), gap = (f32)ui_u16(ui, 6), used = 0;
    i32 rows = 1;
    for (i32 b = 0; b < BUTTONS; ++b) {
        f32 w = button_width(ui, labels[b]);
        if (b == CONSOLE_KIND_COUNT) w += gap + button_width(ui, labels[b + 1]);   // Copy and Clear stay together
        if (used > 0 && used + gap + w > avail && b != CONSOLE_KIND_COUNT + 1) rows++, used = 0;
        used += (used > 0 ? gap : 0) + (b == CONSOLE_KIND_COUNT + 1 ? 0 : w);
        row_of[b] = rows - 1;
    }
    for (i32 r = 0; r < rows; ++r) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .childGap = ui_u16(ui, 6),
                           .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            for (i32 b = 0; b < BUTTONS; ++b) {
                if (row_of[b] != r) continue;
                if (b < CONSOLE_KIND_COUNT) {
                    bool on = (*show >> b) & 1u;
                    if (ui_button(ui, CLAY_IDI("ConsoleKind", (u32)b), labels[b], BUTTON_NORMAL, on, true)) *show ^= (u8)(1u << b);
                } else if (b == CONSOLE_KIND_COUNT) {
                    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) } } }) {}   // Copy and Clear at the right
                    if (ui_button(ui, CLAY_ID("ConsoleCopy"), labels[b], BUTTON_NORMAL, false, true)) copy_lines(ui, *show);
                } else if (ui_button(ui, CLAY_ID("ConsoleClear"), labels[b], BUTTON_NORMAL, false, true)) {
                    app_console_clear(ui->app);
                }
            }
        }
    }
    // The lines: the newest SHOWN_MAX that pass the filters, oldest first; follows the end unless scrolled up.
    i64 last = console_last_seq(), first = console_first_seq();
    i64 picked[SHOWN_MAX];
    i32 n = 0;
    for (i64 s = last; s >= first && n < SHOWN_MAX; --s) {
        ConsoleLine l;
        if (!console_get(s, &l)) continue;
        if (((*show >> l.kind) & 1u) && !engine_echo(&l)) picked[n++] = s;
        string_free(&l.text);
    }
    Clay_ElementId list = CLAY_ID("ConsoleLines");
    f32 row_width = avail - 2.0f * (f32)ui_u16(ui, 8) - ui_px(ui, 14);   // the list less its padding and its scrollbar
    // As tall as leaves the rest of the dialog inside the window (the dialog is at most 0.88 of its height): the
    // header, the button rows, the command line and the note below it, with their gaps, at the text scale.
    f32 rest = ui_px(ui, 58 + 32 + 42 * (f32)rows + 46 + 46 + 56);
    f32 h = CLAMP((f32)GetScreenHeight() * 0.88f - rest, ui_px(ui, 90), (f32)GetScreenHeight() * 0.55f);
    if (ui->app->options.window.len) {   // a window of its own (no header): the list takes what the rest leaves of it
        h = fmaxf((f32)GetScreenHeight() - ui_px(ui, 116 + 42 * (f32)rows), ui_px(ui, 90));
    }
    CLAY({ .id = list,
           .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(h) }, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                       .padding = CLAY_PADDING_ALL(ui_u16(ui, 8)), .childGap = ui_u16(ui, 1) },
           .backgroundColor = color_to_clay(c->surface_alt),
           .cornerRadius = CLAY_CORNER_RADIUS(ui_px(ui, 6)),
           .clip = { .vertical = true, .childOffset = Clay_GetScrollOffset() } }) {
        if (n == 0) ui_label(ui, app_tr(ui->app, "console.empty", "Nothing yet. Engine output appears here as it starts."), FONT_UI, 13, c->text_muted);
        for (i32 i = n - 1; i >= 0; --i) {
            ConsoleLine l;
            if (!console_get(picked[i], &l)) continue;
            // In rows that fit the list (ui_label_rows): a long file path or engine line has no space to break at.
            StringView text = arena_format(&ui->frame, "%7.2f  %-7s %s", l.time, l.source, string_cstr(&l.text));
            ui_label_rows(ui, text, FONT_MONO, 12, kind_color(ui, l.kind), row_width);
            string_free(&l.text);
        }
        ui_scrollbar(ui, list, 210);
    }
    // Follow the newest line while the view is at the bottom (scrolling up stops it, back down resumes it).
    Clay_ScrollContainerData sc = Clay_GetScrollContainerData(list);
    if (sc.found && sc.scrollPosition) {
        f32 bottom = -(sc.contentDimensions.height - sc.scrollContainerDimensions.height);
        if (ui->wheel > 0 && Clay_PointerOver(list)) ui->console_follow = false;          // scrolled up: stay there
        else if (sc.scrollPosition->y <= bottom + 4.0f) ui->console_follow = true;        // back at the bottom: follow
        if (ui->console_follow && bottom < 0) {
            sc.scrollPosition->y = bottom;
            if (ui->scroll_id == list.id) ui->scroll_target = bottom;   // smooth_scroll's target, if it is this list
        }
        ui->console_last_seen = last;
    }
    // A command for the main engine.
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .childGap = ui_u16(ui, 6),
                       .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        Clay_ElementId input = CLAY_ID("ConsoleInput");
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) } } }) {
            ui_text_input(ui, input, &ui->console_input, 13, 1,
                          app_tr(ui->app, "console.input", "GTP command for the engine, e.g. kata-get-param numSearchThreads"));
        }
        bool enter = ui->focus_id == input.id && (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_KP_ENTER));
        bool send = ui_button(ui, CLAY_ID("ConsoleSend"), app_tr(ui->app, "console.send", "Send"), BUTTON_NORMAL, false,
                              ui->console_input.text.len > 0) || enter;
        StringView cmd = sv_trim(string_sv(&ui->console_input.text));
        if (send && cmd.len) {
            if (app_console_send(ui->app, cmd)) text_edit_set(&ui->console_input, SV(""));
        }
    }
    ui_label(ui, app_tr(ui->app, "console.hint", "Commands that change the board (play, undo, clear_board) put the engine out of step with Gifu until the next move."),
             FONT_UI, 11, c->text_muted);
}

void console_dialog(Ui *ui) {
    ui_modal_shell(ui, app_tr(ui->app, "console.title", "Console"), 1000, console_body, NULL, NULL);
}
