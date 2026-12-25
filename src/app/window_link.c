// window_link.c - see window_link.h: the main app's side and the window's side (the lines are window_lines.c).
#include "app/window_link.h"

#include "app/app.h"
#include "app/review_job.h"
#include "base/codec.h"
#include "base/console.h"
#include "base/log.h"
#include "core/sgf.h"
#include "platform/platform.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MARK "@gifu "   // the window's own lines on its stdout; anything else there is not for the app

// ---- The main app -------------------------------------------------------------------------------------

typedef struct WindowHost {
    struct WindowHost *next;
    const WindowKind *kind;
    LineChannel *channel;
    bool ready;              // the window reads: lines may be sent
    bool shown;              // its window is on the screen
    const GameTree *tree;    // what the window has: the game ...
    u32 generation;
    u64 revision;
    f64 game_time;
    const GameNode *current;   // ... the current move ...
    String config;             // ... the settings (empty: to be sent again) ...
    i64 seen;                  // ... with the window's changes up to this number in them ...
    f64 config_time;
    String keymap;             // ... the changed keys ...
    bool keymap_sent;
    String state;              // ... what the app is doing ...
    i64 console_seq;           // ... the console's lines up to this one ...
    String updates;            // ... the releases and an update's progress ...
    String ui;                 // ... and what the app's interface is doing
    bool ui_sent;
    String tell;               // a word for the pop-up, not sent yet
    u32 profile_sent;          // the profile's build it has, plus one (0: none)
    String building;           // ... and how a build goes
    f64 extra_time;
} WindowHost;

static WindowHost *host_find(const App *app, StringView name) {
    for (WindowHost *h = app->windows; h; h = h->next) {
        if (sv_eq(name, sv(h->kind->name))) return h;
    }
    return NULL;
}

static bool host_alive(const App *app, const WindowHost *host) {
    for (const WindowHost *h = app->windows; h; h = h->next) {
        if (h == host) return true;
    }
    return false;
}

static void host_free(App *app, WindowHost *host, StringView farewell) {
    for (WindowHost **at = &app->windows; *at; at = &(*at)->next) {
        if (*at != host) continue;
        *at = host->next;
        break;
    }
    if (host->kind->console) console_set_capture_analysis(false);   // (its Analysis lines filter asked for them)
    if (app->window_ui.closed) app->window_ui.closed(app->window_ui.ui, host->kind);
    line_channel_stop(host->channel, farewell);
    string_free(&host->config);
    string_free(&host->keymap);
    string_free(&host->state);
    string_free(&host->updates);
    string_free(&host->ui);
    string_free(&host->tell);
    string_free(&host->building);
    free(host);
}

bool app_window_open(const App *app, StringView name) { return host_find(app, name) != NULL; }

void app_window_close(App *app, StringView name) {
    WindowHost *h = host_find(app, name);
    if (h) host_free(app, h, SV("quit"));
}

void app_window_tell(App *app, StringView name, StringView text) {
    WindowHost *h = host_find(app, name);
    if (!h) return;
    string_clear(&h->tell);
    string_push(&h->tell, text);
}

void window_host_stop(App *app) {
    while (app->windows) host_free(app, app->windows, SV("quit"));
}

bool app_window_show(App *app, StringView name) {
    const WindowKind *kind = window_kind_find(name);
    if (!kind) return false;
    if (host_find(app, name)) return true;
    String exe = path_join(string_sv(&app->exe_dir), SV("gifu"));
    string_push_cstr(&exe, os_executable_suffix());
    // The same settings folder as the app; and, for the tests, a picture of the window (--window-screenshot).
    StringView args[8];
    i32 n = 0;
    args[n++] = SV("--window"), args[n++] = name;
    if (app->options.portable) args[n++] = SV("--portable");
    char delay[32];
    snprintf(delay, sizeof(delay), "%.1f", app->options.window_screenshot_delay);
    if (app->options.window_screenshot.len) {
        args[n++] = SV("--screenshot"), args[n++] = app->options.window_screenshot;
        args[n++] = SV("--delay"), args[n++] = sv(delay);
    }
    ProcessSpec spec = { string_sv(&exe), args, n, SV(""), NULL, 0 };
    String err = { 0 };
    LineChannel *channel = line_channel_start(&spec, &err);
    string_free(&exe);
    if (!channel) {
        app_set_status(app, "Cannot open a window of its own: %s", string_cstr(&err));
        string_free(&err);
        return false;
    }
    WindowHost *h = calloc(1, sizeof(WindowHost));
    if (!h) abort();
    h->kind = kind;
    h->channel = channel;
    h->next = app->windows;
    app->windows = h;
    log_info("window %s: started", kind->name);
    return true;
}

static void host_send(WindowHost *h, const char *word, StringView payload, bool encode) {
    String line = string_from(sv(word));
    string_push_char(&line, ' ');
    if (encode) base64_encode(payload, &line);
    else string_push(&line, payload);
    line_channel_send(h->channel, string_sv(&line));
    string_free(&line);
}

// The releases and an update's progress, as a line: PHASE DONE TOTAL CAN_INSTALL COUNT, the fields (the
// offered version, its notes, its page, the version being installed, the error), then each release (its
// version, notes, page, and 1 for a pre-release).
static void updates_write(const UpdaterStatus *s, String *out) {
    string_pushf(out, "%d %lld %lld %d %td", (i32)s->phase, (long long)s->done, (long long)s->total, s->can_install, s->releases.len);
    window_field_write(out, string_sv(&s->version));
    window_field_write(out, string_sv(&s->notes));
    window_field_write(out, string_sv(&s->page_url));
    window_field_write(out, string_sv(&s->installing));
    window_field_write(out, string_sv(&s->error));
    vec_foreach(ReleaseInfo, r, &s->releases) {
        window_field_write(out, string_sv(&r->version));
        window_field_write(out, string_sv(&r->notes));
        window_field_write(out, string_sv(&r->page_url));
        string_push(out, r->prerelease ? SV(" 1") : SV(" 0"));
    }
}

static bool updates_parse(StringView text, UpdaterStatus *out) {
    *out = (UpdaterStatus){ 0 };
    i64 phase = 0, done = 0, total = 0, can = 0, count = 0;
    bool ok = sv_parse_i64(sv_chop_token(&text), &phase) && sv_parse_i64(sv_chop_token(&text), &done) && sv_parse_i64(sv_chop_token(&text), &total) &&
              sv_parse_i64(sv_chop_token(&text), &can) && sv_parse_i64(sv_chop_token(&text), &count) && phase >= UPDATER_IDLE && phase <= UPDATER_FAILED &&
              count >= 0 && count < 1000;
    ok = ok && window_field_read(&text, &out->version) && window_field_read(&text, &out->notes) && window_field_read(&text, &out->page_url) &&
         window_field_read(&text, &out->installing) && window_field_read(&text, &out->error);
    for (i64 i = 0; ok && i < count; ++i) {
        ReleaseInfo r = { 0 };
        ok = window_field_read(&text, &r.version) && window_field_read(&text, &r.notes) && window_field_read(&text, &r.page_url);
        r.prerelease = sv_eq(sv_chop_token(&text), SV("1"));
        vec_push(&out->releases, r);
    }
    out->phase = (UpdaterPhase)phase, out->done = done, out->total = total, out->can_install = can != 0;
    if (!ok) updater_status_free(out);
    return ok;
}

// What a button of a pop-up does (window_client_call in app.c names them).
static void host_call(App *app, StringView name, StringView args) {
    if (sv_eq(name, SV("apply_engine"))) {
        app_apply_engine_settings(app);
    } else if (sv_eq(name, SV("game_info_apply"))) {
        app_game_info_apply(app);
    } else if (sv_eq(name, SV("keymap_clear"))) {
        if (command_find(&app->commands, args)) app_keymap_clear(app, args);
    } else if (sv_eq(name, SV("keymap_bind"))) {   // COMMAND ADD CHORD
        StringView command = sv_chop_token(&args);
        bool add = sv_eq(sv_chop_token(&args), SV("1"));
        KeyChord chord;
        if (command_find(&app->commands, command) && key_chord_parse(sv_trim(args), &chord)) app_keymap_bind(app, command, chord, add);
    } else if (sv_eq(name, SV("update_channel"))) {
        app_updates_set_channel(app, sv_eq(args, SV("prerelease")) ? UPDATE_CHANNEL_ALPHA : UPDATE_CHANNEL_STABLE);
    } else if (sv_eq(name, SV("update_install"))) {
        app_updates_install(app, args);
    } else if (sv_eq(name, SV("update_page"))) {
        app_updates_open_page(app, args);
    } else if (sv_eq(name, SV("update_skip"))) {
        app_updates_skip(app);
    } else if (sv_eq(name, SV("update_restart"))) {
        app_updates_restart(app);
    } else if (sv_eq(name, SV("profile_build"))) {
        app_profile_build(app);
    } else if (sv_eq(name, SV("profile_cancel"))) {
        app_profile_cancel(app);
    } else if (sv_eq(name, SV("profile_open"))) {
        String path = { 0 };
        if (window_field_read(&args, &path)) app_profile_open_game(app, string_sv(&path));
        string_free(&path);
    } else if (sv_eq(name, SV("console_send"))) {
        if (!engine_send_command(app->main.engine, args)) app_set_status(app, "The engine does not take typed commands (or none is running)");
    } else if (sv_eq(name, SV("console_capture"))) {
        console_set_capture_analysis(sv_eq(args, SV("1")));
    } else if (sv_eq(name, SV("console_clear"))) {
        console_clear();
    } else if (!app->window_ui.call || !app->window_ui.call(app->window_ui.ui, name, args)) {   // (the interface's own)
        log_warn("window: no call '" SV_FMT "'", SV_ARG(name));
    }
}

static void host_receive(App *app, WindowHost *h, StringView text) {
    if (!sv_starts_with(text, SV(MARK))) return;
    text = sv_trim(sv_drop(text, (isize)strlen(MARK)));
    StringView word = sv_chop_token(&text);
    text = sv_trim(text);
    if (sv_eq(word, SV("ready"))) {
        h->ready = true;
    } else if (sv_eq(word, SV("shown"))) {
        h->shown = true;
    } else if (sv_eq(word, SV("goto"))) {
        GameNode *node = h->kind->game ? window_path_find(app->tree, text) : NULL;
        if (node) app_goto(app, node);
    } else if (sv_eq(word, SV("run"))) {
        if (window_command_allowed(text)) command_execute(&app->commands, text);
        else log_warn("window %s: '" SV_FMT "' is not a command a window may run", h->kind->name, SV_ARG(text));
    } else if (sv_eq(word, SV("set"))) {   // N KEY = VALUE
        i64 number = 0;
        if (!sv_parse_i64(sv_chop_token(&text), &number)) return;
        StringView rest = text;
        StringView key = sv_trim(sv_chop_char(&rest, '='));
        config_apply_text(&app->config, text);
        app_config_changed(app, key);
        app->window_changes++;        // the app's own window follows (ui.c)
        h->seen = number;
        string_clear(&h->config);     // sent back with that number, also when nothing came of the change
    } else if (sv_eq(word, SV("call"))) {
        // A pop-up's own calls carry its window's name in front ("setup_start"): no other window makes them.
        static const char *const OWN[][2] = { { "update", "update" }, { "setup", "setup" }, { "custom", "settings" }, { "profile", "profile" },
                                                { "theme", "theme_editor" }, { "layout", "layout_editor" } };   // the calls' first word, the window
        StringView name = sv_chop_token(&text);
        for (isize i = 0; i < countof(OWN); ++i) {
            StringView own = sv(OWN[i][0]);
            if (name.len > own.len && sv_starts_with(name, own) && name.data[own.len] == '_' && !sv_eq(sv(h->kind->name), sv(OWN[i][1]))) {
                log_warn("window %s: not its call '" SV_FMT "'", h->kind->name, SV_ARG(name));
                return;
            }
        }
        host_call(app, name, sv_trim(text));
    }
}

void window_host_update(App *app) {
    if (!app->windows) return;
    f64 now = os_time_seconds();
    String config = { 0 }, keymap = { 0 }, state = { 0 }, sgf = { 0 };
    for (WindowHost *h = app->windows, *next = NULL; h; h = next) {
        next = h->next;
        Line line;
        bool closed = false;
        while (!closed && line_channel_poll(h->channel, &line)) {
            closed = line.kind == LINE_EXITED;
            if (line.kind == LINE_STDOUT) {
                host_receive(app, h, string_sv(&line.text));
                if (!host_alive(app, h)) {   // what it asked for closed it
                    line_free(&line);
                    goto done;   // (the list changed under the loop: the rest next frame)
                }
            } else if (line.kind == LINE_STDERR) {   // the window's log: its warnings and errors are the app's too
                StringView text = string_sv(&line.text);
                if (sv_starts_with(text, SV("[warn]")) || sv_starts_with(text, SV("[error]"))) log_warn("window %s: " SV_FMT, h->kind->name, SV_ARG(text));
                else log_debug("window %s: " SV_FMT, h->kind->name, SV_ARG(text));
            }
            line_free(&line);
        }
        if (closed) {   // the window was closed (or its process ended)
            log_info("window %s: closed", h->kind->name);
            if (!h->shown) {   // it never came up (no second window on this system): the pop-up opens inside the app's window
                app_set_status(app, "Cannot open a window of its own: the pop-up opens here");
                snprintf(app->window_failed, sizeof(app->window_failed), "%s", h->kind->name);
            }
            host_free(app, h, SV(""));
            continue;
        }
        if (!h->ready) continue;
        if (h->tell.len) {
            host_send(h, "tell", string_sv(&h->tell), false);
            string_clear(&h->tell);
        }
        // The settings and the changed keys: when they changed (looked at twice a second), and at once after a
        // change the window made.
        if (!h->config.len || now - h->config_time > 0.5) {
            h->config_time = now;
            if (!config.len) config_write_all(&app->config, &config);
            if (!sv_eq(string_sv(&config), string_sv(&h->config))) {
                String line_text = string_format("%lld ", (long long)h->seen);
                base64_encode(string_sv(&config), &line_text);
                host_send(h, "config", string_sv(&line_text), false);
                string_free(&line_text);
                string_clear(&h->config);
                string_push(&h->config, string_sv(&config));
            }
            if (!keymap.data) keymap = keymap_diff_kv(&app->keymap, &app->keymap_defaults);
            if (!h->keymap_sent || !sv_eq(string_sv(&keymap), string_sv(&h->keymap))) {
                host_send(h, "keymap", string_sv(&keymap), true);
                string_clear(&h->keymap);
                string_push(&h->keymap, string_sv(&keymap));
                h->keymap_sent = true;
            }
        }
        // The game: another game at once; a changed one (moves, analysis) at most once a second, since the
        // analysis of the position on the board changes it many times a second.
        if (h->kind->game) {
            bool other_game = h->tree != app->tree || h->generation != app->tree_generation;
            if (other_game || (h->revision != app->tree->revision && now - h->game_time >= 1.0)) {
                u64 revision = app->tree->revision;
                if (!sgf.data) {
                    game_tree_store_evals(app->tree);   // the analysis as SGF properties, as a saved game has it
                    app->tree->revision = revision;     // ... which is no change to the game
                    sgf = sgf_write(app->tree);
                }
                host_send(h, "game", string_sv(&sgf), true);
                h->tree = app->tree, h->generation = app->tree_generation, h->revision = revision, h->game_time = now;
                h->current = NULL;
            }
            if (h->current != app->tree->current) {
                String path = { 0 };
                window_path_write(app->tree->current, &path);
                host_send(h, "at", string_sv(&path), false);
                string_free(&path);
                h->current = app->tree->current;
            }
        }
        // What the app is doing.
        if (!state.len) {
            WindowState s = { 0 };
            isize done = 0, total = 0;
            s.analysing = app_game_analysis_running(app);
            app_game_analysis_progress(app, &done, &total);
            s.done = done, s.total = total;
            ReviewStage stage = REVIEW_STAGE_NONE;
            s.reviewing = app_review_progress(app, &stage, &s.review_seconds);
            s.review_stage = (i32)stage;
            s.review_profiling = app_review_profiling(app);
            s.ranking = app_rank_progress(app, &s.rank_done, &s.rank_total);
            const CommandDef *analyze = command_find(&app->commands, SV("analysis.game"));
            s.can_analyze = command_is_enabled(&app->commands, analyze);
            s.engine_pending = app_engine_settings_pending(app);
            window_state_write(&s, &state);
        }
        if (!sv_eq(string_sv(&state), string_sv(&h->state))) {
            host_send(h, "state", string_sv(&state), false);
            string_clear(&h->state);
            string_push(&h->state, string_sv(&state));
        }
        // The releases and an update's progress, and what the interface is doing: when they changed (looked at
        // four times a second).
        if ((h->kind->updates || h->kind->ui || h->kind->profile) && now - h->extra_time >= 0.25) {
            h->extra_time = now;
            String text = { 0 };
            if (h->kind->profile) {   // the profile when it was built anew, then whether there is one and how a build goes
                if (app->profile_ready && h->profile_sent != app->profile_revision + 1) {
                    window_profile_write(&app->profile, &text);
                    host_send(h, "profile", string_sv(&text), false);
                    h->profile_sent = app->profile_revision + 1;
                    string_clear(&text);
                }
                ProfileStatus st = app_profile_status(app);
                string_pushf(&text, "%d %d %d %d", app->profile_ready, (i32)st.phase, st.done, st.total);
                window_field_write(&text, sv(st.current));
                window_field_write(&text, sv(st.error));
                if (!sv_eq(string_sv(&text), string_sv(&h->building))) {
                    host_send(h, "building", string_sv(&text), false);
                    string_clear(&h->building);
                    string_push(&h->building, string_sv(&text));
                }
            } else if (h->kind->updates) {
                updates_write(&app->update, &text);
                if (!sv_eq(string_sv(&text), string_sv(&h->updates))) {
                    host_send(h, "updates", string_sv(&text), false);
                    string_clear(&h->updates);
                    string_push(&h->updates, string_sv(&text));
                }
            } else if (app->window_ui.state) {
                app->window_ui.state(app->window_ui.ui, h->kind, &text);
                if (!h->ui_sent || !sv_eq(string_sv(&text), string_sv(&h->ui))) {
                    host_send(h, "ui", string_sv(&text), false);
                    string_clear(&h->ui);
                    string_push(&h->ui, string_sv(&text));
                    h->ui_sent = true;
                }
            }
            string_free(&text);
        }
        // The console's lines: those the window does not have yet (a part of them a frame, after a long run).
        if (h->kind->console) {
            i64 first = console_first_seq(), last = console_last_seq();
            if (h->console_seq < first - 1) h->console_seq = first - 1;
            for (i32 n = 0; n < 400 && h->console_seq < last; ++n) {
                ConsoleLine l;
                if (!console_get(++h->console_seq, &l)) continue;   // cleared
                String text = string_format("%d %.3f ", (i32)l.kind, l.time);
                base64_encode(sv(l.source[0] ? l.source : "-"), &text);
                string_push_char(&text, ' ');
                base64_encode(string_sv(&l.text), &text);
                host_send(h, "line", string_sv(&text), false);
                string_free(&text);
                string_free(&l.text);
            }
        }
    }
done:
    string_free(&config);
    string_free(&keymap);
    string_free(&state);
    string_free(&sgf);
}

// ---- The window's process -----------------------------------------------------------------------------

static struct {
    Mutex mutex;
    Vec(String) lines;   // read, not yet applied
    bool ended;          // the app's end of the link is closed
    Thread thread;
    WindowState state;
    ProfileStatus profile_status;   // how the app's profile build goes
    bool profile_have;              // the profile itself has come
    App *app;
    const WindowKind *kind;
    String config;       // the settings as last sent or received: a difference is the window's own change
    i64 sent;            // the number of the window's last change
} g_client;

static i32 client_reader(void *arg) {
    UNUSED(arg);
    static char buffer[65536];
    String line = { 0 };
    while (fgets(buffer, sizeof(buffer), stdin)) {
        isize n = (isize)strlen(buffer);
        bool whole = n > 0 && buffer[n - 1] == '\n';
        string_push(&line, sv_from_parts(buffer, whole ? n - 1 : n));
        if (!whole) continue;
        if (line.len && line.data[line.len - 1] == '\r') line.data[--line.len] = '\0';
        mutex_lock(&g_client.mutex);
        vec_push(&g_client.lines, line);
        mutex_unlock(&g_client.mutex);
        line = (String){ 0 };
    }
    string_free(&line);
    mutex_lock(&g_client.mutex);
    g_client.ended = true;
    mutex_unlock(&g_client.mutex);
    return 0;
}

static void client_send(const char *word, StringView text) {
    printf(MARK "%s " SV_FMT "\n", word, SV_ARG(text));
    fflush(stdout);
}

void window_client_shown(void) { client_send("shown", SV("")); }

void window_client_begin(void) {
    os_stdio_plain();
    console_set_mirror(true);   // its console is the app's (the lines the app sends), not this process's own log
    mutex_init(&g_client.mutex);
    if (!thread_start(&g_client.thread, client_reader, NULL)) {
        g_client.ended = true;
        return;
    }
    thread_detach(&g_client.thread);   // it ends with the process: a read of stdin cannot be interrupted
    client_send("ready", SV(""));
}

// The changes made in the window go to the app, which keeps the settings: each with its number, and before
// anything else the window asks for, so that the app acts on the settings as the window shows them.
static void client_send_settings(App *app) {
    String text = { 0 };
    config_write_all(&app->config, &text);
    if (!sv_eq(string_sv(&text), string_sv(&g_client.config))) {
        String changed = { 0 };
        window_settings_changed(string_sv(&g_client.config), string_sv(&text), &changed);
        StringView lines = string_sv(&changed);
        while (lines.len) {
            StringView line = sv_chop_line(&lines);
            if (!line.len) continue;
            printf(MARK "set %lld " SV_FMT "\n", (long long)++g_client.sent, SV_ARG(line));
        }
        fflush(stdout);
        string_free(&changed);
        string_free(&g_client.config);
        g_client.config = text;
    } else {
        string_free(&text);
    }
}

// A command in the window: asked of the app when a window may, run here when it only changes how this window
// looks, dropped otherwise (the window changes nothing itself).
static bool client_intercept(void *context, StringView id) {
    UNUSED(context);
    if (sv_starts_with(id, SV("view.zoom_"))) return false;
    // (Moving through the game is for the pop-ups that show it.)
    bool of_game = sv_starts_with(id, SV("nav.")) || sv_eq(id, SV("analysis.game"));
    if (window_command_allowed(id) && (!of_game || (g_client.kind && g_client.kind->game))) {
        if (g_client.app) client_send_settings(g_client.app);
        client_send("run", id);
    }
    return true;
}

void window_client_attach(App *app) {
    g_client.app = app;
    g_client.kind = window_kind_find(app->options.window);
    app->commands.intercept = client_intercept;
    app->window_state = &g_client.state;
    config_write_all(&app->config, &g_client.config);
}

void window_client_goto(App *app, const GameNode *node) {
    UNUSED(app);
    String path = { 0 };
    window_path_write(node, &path);
    client_send("goto", string_sv(&path));
    string_free(&path);
}

ProfileStatus window_client_profile_status(void) { return g_client.profile_status; }

bool window_client_call(App *app, const char *name, StringView args) {
    if (!app->options.window.len) return false;
    client_send_settings(app);
    String text = string_format("%s " SV_FMT, name, SV_ARG(args));
    client_send("call", string_sv(&text));
    string_free(&text);
    return true;
}

static void client_apply(App *app, StringView text) {
    StringView word = sv_chop_token(&text);
    text = sv_trim(text);
    if (sv_eq(word, SV("quit"))) {
        app->quit_requested = true;
    } else if (sv_eq(word, SV("at"))) {
        GameNode *node = window_path_find(app->tree, text);
        if (node) game_tree_goto(app->tree, node);
    } else if (sv_eq(word, SV("state"))) {
        WindowState s;
        if (window_state_parse(text, &s)) g_client.state = s;
    } else if (sv_eq(word, SV("profile"))) {
        ProfileData data;
        if (window_profile_parse(text, &data)) {
            profile_data_free(&app->profile);
            app->profile = data;
            g_client.profile_have = true;
        }
    } else if (sv_eq(word, SV("building"))) {   // READY PHASE DONE TOTAL, the game being worked on, the error
        i64 ready = 0, phase = 0, done = 0, total = 0;
        String current = { 0 }, error = { 0 };
        if (sv_parse_i64(sv_chop_token(&text), &ready) && sv_parse_i64(sv_chop_token(&text), &phase) && sv_parse_i64(sv_chop_token(&text), &done) &&
            sv_parse_i64(sv_chop_token(&text), &total) && window_field_read(&text, &current) && window_field_read(&text, &error) &&
            phase >= PROFILE_IDLE && phase <= PROFILE_FAILED) {
            ProfileStatus st = { .phase = (ProfilePhase)phase, .done = (i32)done, .total = (i32)total };
            snprintf(st.current, sizeof(st.current), "%s", string_cstr(&current));
            snprintf(st.error, sizeof(st.error), "%s", string_cstr(&error));
            g_client.profile_status = st;
            app->profile_ready = ready != 0 && g_client.profile_have;
        }
        string_free(&current);
        string_free(&error);
    } else if (sv_eq(word, SV("updates"))) {
        UpdaterStatus s;
        if (updates_parse(text, &s)) {
            updater_status_free(&app->update);
            app->update = s;
        }
    } else if (sv_eq(word, SV("ui"))) {
        if (app->window_ui.apply) app->window_ui.apply(app->window_ui.ui, text);
    } else if (sv_eq(word, SV("tell"))) {
        if (app->window_ui.tell) app->window_ui.tell(app->window_ui.ui, text);
    } else if (sv_eq(word, SV("line"))) {   // KIND TIME SOURCE TEXT
        i64 kind = 0;
        f64 time = 0;
        String source = { 0 }, line = { 0 };
        if (sv_parse_i64(sv_chop_token(&text), &kind) && sv_parse_f64(sv_chop_token(&text), &time) && base64_decode(sv_chop_token(&text), &source) &&
            base64_decode(sv_trim(text), &line)) {
            console_put((ConsoleKind)kind, string_sv(&source), string_sv(&line), time);
        }
        string_free(&source);
        string_free(&line);
    } else if (sv_eq(word, SV("config")) || sv_eq(word, SV("game")) || sv_eq(word, SV("keymap"))) {
        i64 number = 0;
        if (sv_eq(word, SV("config"))) {
            if (!sv_parse_i64(sv_chop_token(&text), &number)) return;
            if (number != g_client.sent) return;   // from before a change made here: the settings with it follow
            text = sv_trim(text);
        }
        String bytes = { 0 };
        if (!base64_decode(text, &bytes)) {
            log_warn("window: unreadable " SV_FMT " line", SV_ARG(word));
        } else if (sv_eq(word, SV("config"))) {
            String language = string_from(string_sv(&app->config.language));
            config_apply_text(&app->config, string_sv(&bytes));
            if (!sv_eq(string_sv(&language), string_sv(&app->config.language))) app_reload_language(app);
            app_apply_loss_limits(app);
            string_free(&language);
            string_clear(&g_client.config);
            config_write_all(&app->config, &g_client.config);
        } else if (sv_eq(word, SV("keymap"))) {
            window_client_keymap(app, string_sv(&bytes));
        } else {
            SgfError err;
            GameTree *tree = sgf_parse(string_sv(&bytes), &err);
            if (tree) app_view_set_game(app, tree);
            else log_warn("window: unreadable game: %s", err.message);
            if (tree) log_debug("window: game received (%td bytes)", bytes.len);
        }
        string_free(&bytes);
    }
}

void window_client_update(App *app) {
    client_send_settings(app);   // first: settings the app sent before it has them are then known to be old
    for (;;) {
        String line = { 0 };
        bool have = false, ended = false;
        mutex_lock(&g_client.mutex);
        if (g_client.lines.len) {
            line = g_client.lines.items[0];
            memmove(g_client.lines.items, g_client.lines.items + 1, sizeof(String) * (usize)(g_client.lines.len - 1));
            g_client.lines.len--;
            have = true;
        } else {
            ended = g_client.ended;
        }
        mutex_unlock(&g_client.mutex);
        if (!have) {
            if (ended) app->quit_requested = true;   // the app is gone: so is its window
            break;
        }
        client_apply(app, string_sv(&line));
        string_free(&line);
    }
}
