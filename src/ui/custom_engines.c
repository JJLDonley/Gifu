// Analysis -> Custom engines...: engines of the user's own, each a name and the command that starts it
// (app/custom_engines.h). Before an engine is saved its command is started once and asked what it is
// (engine/engine_probe.h), so a command that does not work is found here and not later.
#include "ui/ui.h"

#include <stdarg.h>
#include <stdio.h>

static StringView tr(Ui *ui, const char *key, const char *fallback) { return app_tr(ui->app, key, fallback); }

static String list_path(Ui *ui) { return path_join(string_sv(&ui->app->config_dir), SV(CUSTOM_ENGINES_FILE)); }

static void set_message(Ui *ui, bool bad, const char *fmt, ...) PRINTF_LIKE(3, 4);
static void set_message(Ui *ui, bool bad, const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    vsnprintf(ui->custom.message, sizeof(ui->custom.message), fmt, args);
    va_end(args);
    ui->custom.message_bad = bad;
}

static bool checking(const Ui *ui) { return ui->custom.probe || ui->custom.analysis_probe; }

static void stop_check(Ui *ui) {
    engine_probe_stop(ui->custom.probe);
    engine_probe_stop(ui->custom.analysis_probe);
    ui->custom.probe = ui->custom.analysis_probe = NULL;
}

static void open_form(Ui *ui, const CustomEngine *e) {
    ui->custom.editing = true;
    string_clear(&ui->custom.editing_id);
    if (e) string_push(&ui->custom.editing_id, string_sv(&e->id));
    text_edit_set(&ui->custom.name, e ? string_sv(&e->name) : SV(""));
    text_edit_set(&ui->custom.command, e ? string_sv(&e->command) : SV(""));
    text_edit_set(&ui->custom.analysis, e ? string_sv(&e->analysis_command) : SV(""));
    ui->custom.message[0] = '\0';
    ui->focus_id = 0;
}

// The list to its file, and the engine lists everywhere follow it (the engines start again).
static bool store(Ui *ui) {
    String path = list_path(ui);
    bool ok = custom_engines_save(string_sv(&path), &ui->custom.list);
    if (!ok) set_message(ui, true, SV_FMT " %s", SV_ARG(tr(ui, "custom.cannot_write", "Cannot write")), string_cstr(&path));
    string_free(&path);
    if (ok) app_reload_engines(ui->app);
    return ok;
}

// What the engine said it is, as a sentence part: "KataGo 1.16.0: analyses positions with a score".
static StringView describe(Ui *ui, const EngineProbeResult *r) {
    StringView does = r->kata_analyze ? tr(ui, "custom.kind_katago", "analyses positions with a score")
                      : r->lz_analyze ? tr(ui, "custom.kind_lz", "analyses positions, without a score")
                                      : tr(ui, "custom.kind_plain", "plays and scores; it does not analyse positions");
    return arena_format(&ui->frame, "%s%s%s: " SV_FMT, r->name[0] ? r->name : "GTP", r->version[0] ? " " : "", r->version, SV_ARG(does));
}

static void save_checked(Ui *ui) {
    const EngineProbeResult *r = &ui->custom.found;
    StringView name = sv_trim(string_sv(&ui->custom.name.text));
    if (name.len == 0) name = r->name[0] ? sv(r->name) : SV("GTP engine");   // the engine's own name
    StringView analysis = sv_trim(string_sv(&ui->custom.analysis.text));
    custom_engines_put(&ui->custom.list, string_sv(&ui->custom.editing_id), name, sv(engine_probe_profile_kind(r)),
                       string_sv(&ui->custom.command.text), analysis);
    StringView what = describe(ui, r);
    if (!store(ui)) return;
    bool unused = analysis.len && !r->kata_analyze;
    set_message(ui, false, SV_FMT " " SV_FMT ".%s" SV_FMT, SV_ARG(tr(ui, "custom.saved", "Saved.")), SV_ARG(what), unused ? " " : "",
                SV_ARG(unused ? tr(ui, "custom.analysis_unused", "The whole-game command is used only with an engine that is KataGo.") : SV("")));
    ui->custom.editing = false;
}

static void check_failed(Ui *ui, const EngineProbeResult *r) {
    set_message(ui, true, SV_FMT " %s%s%s", SV_ARG(tr(ui, "custom.failed", "Not saved:")), r->error, r->log[0] ? ". " : "", r->log);
}

static void start_analysis_check(Ui *ui) {
    String err = { 0 };
    ui->custom.analysis_probe = engine_probe_start(ENGINE_PROBE_ANALYSIS, string_sv(&ui->custom.analysis.text), &err);
    if (!ui->custom.analysis_probe) {
        set_message(ui, true, SV_FMT " (" SV_FMT ") %s", SV_ARG(tr(ui, "custom.cannot_start", "Cannot start it:")),
                    SV_ARG(tr(ui, "custom.analysis", "Whole-game command (optional)")), string_cstr(&err));
    }
    string_free(&err);
}

static void start_check(Ui *ui) {
    if (sv_trim(string_sv(&ui->custom.command.text)).len == 0) {
        set_message(ui, true, SV_FMT, SV_ARG(tr(ui, "custom.need_command", "Type the command that starts the engine.")));
        return;
    }
    String err = { 0 };
    ui->custom.probe = engine_probe_start(ENGINE_PROBE_GTP, string_sv(&ui->custom.command.text), &err);
    if (!ui->custom.probe) set_message(ui, true, SV_FMT " %s", SV_ARG(tr(ui, "custom.cannot_start", "Cannot start it:")), string_cstr(&err));
    else ui->custom.message[0] = '\0';
    ui->custom.check_started = GetTime();
    ui->custom.log[0] = '\0';
    ui->focus_id = 0;
    string_free(&err);
}

// Every frame: the check goes on (the engine, then the whole-game command, one at a time: both may need
// the GPU), and ends when the window is closed.
void custom_engines_poll(Ui *ui) {
    if (!checking(ui)) return;
    if (ui->dialog != UI_DIALOG_CUSTOM_ENGINES) {
        stop_check(ui);
        return;
    }
    if (ui->custom.probe) {
        EngineProbeResult r = engine_probe_poll(ui->custom.probe);
        snprintf(ui->custom.log, sizeof(ui->custom.log), "%s", r.log);
        if (r.state == ENGINE_PROBE_RUNNING) return;
        stop_check(ui);
        if (r.state == ENGINE_PROBE_FAILED) {
            check_failed(ui, &r);
            return;
        }
        ui->custom.found = r;
        if (sv_trim(string_sv(&ui->custom.analysis.text)).len) {
            ui->custom.log[0] = '\0';
            start_analysis_check(ui);
        } else {
            save_checked(ui);
        }
        return;
    }
    EngineProbeResult r = engine_probe_poll(ui->custom.analysis_probe);
    snprintf(ui->custom.log, sizeof(ui->custom.log), "%s", r.log);
    if (r.state == ENGINE_PROBE_RUNNING) return;
    stop_check(ui);
    if (r.state == ENGINE_PROBE_FAILED) check_failed(ui, &r);
    else save_checked(ui);
}

static void field(Ui *ui, u32 index, StringView label, TextEdit *edit, StringView placeholder, StringView hint) {
    const ThemeColors *c = &ui->theme->colors;
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = ui_u16(ui, 4) } }) {
        ui_label(ui, label, FONT_UI, 13, c->text);
        if (checking(ui)) ui_label_rows(ui, string_sv(&edit->text), FONT_MONO, 12, c->text_muted, ui_modal_inner(ui));   // being checked: as it was sent
        else ui_text_input(ui, CLAY_IDI("CustomField", index), edit, 13, 1, placeholder);
        if (hint.len) ui_label(ui, hint, FONT_UI, 11, c->text_muted);
    }
}

static void engine_row(Ui *ui, u32 index, CustomEngine *e, i32 *remove, i32 *edit, i32 *use) {
    const ThemeColors *c = &ui->theme->colors;
    bool in_use = sv_eq(string_sv(&ui->app->config.engine), string_sv(&e->id));
    bool katago = sv_eq(string_sv(&e->kind), SV("katago-gtp"));
    StringView type = katago ? tr(ui, "custom.type_katago", "KataGo: analyses with a score") : tr(ui, "custom.type_gtp", "GTP engine");
    if (katago && e->analysis_command.len) {
        type = arena_format(&ui->frame, SV_FMT " · " SV_FMT, SV_ARG(type), SV_ARG(tr(ui, "custom.with_analysis", "with a whole-game command")));
    }
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .childGap = ui_u16(ui, 8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM } }) {
            ui_label(ui, string_sv(&e->name), FONT_UI_BOLD, 14, c->text);
            ui_label(ui, type, FONT_UI, 12, c->text_muted);
            ui_label_fit(ui, string_sv(&e->command), FONT_MONO, 11, c->text_muted, false);
        }
        bool idle = !checking(ui);
        if (ui_button(ui, CLAY_IDI("CustomUse", index), in_use ? tr(ui, "custom.in_use", "In use") : tr(ui, "custom.use", "Use"), BUTTON_NORMAL, in_use,
                      idle && !in_use))
            *use = (i32)index;
        if (ui_button(ui, CLAY_IDI("CustomEdit", index), tr(ui, "custom.edit", "Edit"), BUTTON_NORMAL, false, idle)) *edit = (i32)index;
        if (ui_button(ui, CLAY_IDI("CustomRemove", index), tr(ui, "custom.remove", "Remove"), BUTTON_NORMAL, false, idle)) *remove = (i32)index;
    }
}

static void custom_body(Ui *ui, void *user) {
    UNUSED(user);
    const ThemeColors *c = &ui->theme->colors;
    if (!ui->custom.loaded) {
        String path = list_path(ui);
        custom_engines_free(&ui->custom.list);
        custom_engines_load(string_sv(&path), &ui->custom.list);
        string_free(&path);
        ui->custom.loaded = true;
    }
    ui_label(ui, tr(ui, "custom.intro", "Add any engine that speaks GTP by the command that starts it. Gifu runs the command exactly as written and adds "
                                        "nothing to it, so the KataGo settings in Settings do not apply to these engines."),
             FONT_UI, 13, c->text_muted);

    ui_card_title(ui, tr(ui, "custom.list", "Your engines"));
    i32 remove = -1, edit = -1, use = -1;
    for (isize i = 0; i < ui->custom.list.len; ++i) engine_row(ui, (u32)i, &ui->custom.list.items[i], &remove, &edit, &use);
    if (ui->custom.list.len == 0) ui_label(ui, tr(ui, "custom.none", "None yet."), FONT_UI, 13, c->text_muted);
    if (use >= 0) {
        config_set_string(&ui->app->config, config_field(SV("engine")), string_sv(&ui->custom.list.items[use].id));
        app_config_changed(ui->app, SV("engine"));
        app_apply_engine_settings(ui->app);   // now: the engine in use ends and this one starts
    }
    if (edit >= 0) open_form(ui, &ui->custom.list.items[edit]);
    if (remove >= 0) {
        if (ui->custom.editing && sv_eq(string_sv(&ui->custom.editing_id), string_sv(&ui->custom.list.items[remove].id))) ui->custom.editing = false;
        custom_engines_remove(&ui->custom.list, remove);
        ui->custom.message[0] = '\0';
        store(ui);
    }

    if (ui->custom.editing) {
        bool windows = sv_eq(sv(os_platform_name()), SV("windows"));
        ui_card_title(ui, ui->custom.editing_id.len ? tr(ui, "custom.edit_title", "Edit engine") : tr(ui, "custom.new_title", "New engine"));
        field(ui, 0, tr(ui, "custom.name", "Name"), &ui->custom.name, tr(ui, "custom.name_hint", "Empty: the engine's own name"), SV(""));
        field(ui, 1, tr(ui, "custom.command", "Command"), &ui->custom.command,
              windows ? SV("D:\\KataGo\\katago.exe gtp -model D:\\KataGo\\model.bin.gz -config D:\\KataGo\\gtp.cfg")
                      : SV("/home/me/katago/katago gtp -model /home/me/katago/model.bin.gz -config /home/me/katago/gtp.cfg"),
              tr(ui, "custom.command_hint", "As typed in a terminal, with full paths. Put quotes around a path that has spaces."));
        field(ui, 2, tr(ui, "custom.analysis", "Whole-game command (optional)"), &ui->custom.analysis,
              windows ? SV("D:\\KataGo\\katago.exe analysis -model D:\\KataGo\\model.bin.gz -config D:\\KataGo\\analysis.cfg")
                      : SV("/home/me/katago/katago analysis -model /home/me/katago/model.bin.gz -config /home/me/katago/analysis.cfg"),
              tr(ui, "custom.analysis_hint", "KataGo only: the command that starts its analysis engine. Analyse game uses it while this engine is the one in use."));
    }
    if (checking(ui)) {
        StringView doing = ui->custom.probe ? tr(ui, "custom.checking", "Starting the engine and asking what it is")
                                            : tr(ui, "custom.checking_analysis", "Starting the whole-game command");
        ui_label(ui, arena_format(&ui->frame, SV_FMT " (%.0f s)", SV_ARG(doing), GetTime() - ui->custom.check_started), FONT_UI_BOLD, 13, c->text);
        if (ui->custom.log[0]) ui_label_fit(ui, sv(ui->custom.log), FONT_MONO, 11, c->text_muted, false);
    } else if (ui->custom.message[0]) {
        ui_label_rows(ui, sv(ui->custom.message), FONT_UI_BOLD, 13, ui->custom.message_bad ? c->danger : c->text, ui_modal_inner(ui));
    }
}

static void custom_footer(Ui *ui, void *user) {
    UNUSED(user);
    if (checking(ui)) {
        if (ui_button(ui, CLAY_ID("CustomStop"), tr(ui, "custom.stop", "Stop"), BUTTON_NORMAL, false, true)) stop_check(ui);
        return;
    }
    if (ui_button(ui, CLAY_ID("CustomClose"), tr(ui, "setup.close", "Close"), BUTTON_NORMAL, false, true)) ui_close_dialog(ui);
    if (ui->custom.editing) {
        if (ui_button(ui, CLAY_ID("CustomCancel"), tr(ui, "label.cancel", "Cancel"), BUTTON_NORMAL, false, true)) ui->custom.editing = false;
        if (ui_button(ui, CLAY_ID("CustomSave"), tr(ui, "custom.check_save", "Check and save"), BUTTON_PRIMARY, false, true)) start_check(ui);
    } else if (ui_button(ui, CLAY_ID("CustomAdd"), tr(ui, "custom.add", "Add an engine"), BUTTON_PRIMARY, false, true)) {
        open_form(ui, NULL);
    }
}

void custom_engines_dialog(Ui *ui) {
    ui_modal_shell(ui, tr(ui, "custom.title", "Custom engines"), 680, custom_body, custom_footer, NULL);
}

void custom_engines_shutdown(Ui *ui) {
    stop_check(ui);
    custom_engines_free(&ui->custom.list);
    string_free(&ui->custom.editing_id);
    text_edit_free(&ui->custom.name);
    text_edit_free(&ui->custom.command);
    text_edit_free(&ui->custom.analysis);
}
