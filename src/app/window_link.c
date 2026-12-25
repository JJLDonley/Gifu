// window_link.c - see window_link.h: the main app's side and the window's side (the lines are window_lines.c).
#include "app/window_link.h"

#include "app/app.h"
#include "app/review_job.h"
#include "base/codec.h"
#include "base/log.h"
#include "core/sgf.h"
#include "platform/platform.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MARK "@gifu "   // the window's own lines on its stdout; anything else there is not for the app

// ---- The main app -------------------------------------------------------------------------------------

typedef struct WindowHost {
    LineChannel *channel;
    bool ready;              // the window reads: lines may be sent
    const GameTree *tree;    // what the window has: the game ...
    u32 generation;
    u64 revision;
    f64 game_time;
    const GameNode *current;   // ... the current move ...
    String config;             // ... the settings ...
    f64 config_time;
    String state;              // ... and what the app is doing
} WindowHost;

static void host_free(App *app, StringView farewell) {
    WindowHost *h = app->report_window;
    if (!h) return;
    line_channel_stop(h->channel, farewell);
    string_free(&h->config);
    string_free(&h->state);
    free(h);
    app->report_window = NULL;
}

bool app_report_window_open(const App *app) { return app->report_window != NULL; }

void window_host_stop(App *app) { host_free(app, SV("quit")); }

void app_report_window_toggle(App *app) {
    if (app->report_window) {
        window_host_stop(app);
        return;
    }
    String exe = path_join(string_sv(&app->exe_dir), SV("gifu"));
    string_push_cstr(&exe, os_executable_suffix());
    StringView args[] = { SV("--window"), SV("report"), SV("--portable") };   // the same settings folder as the app
    ProcessSpec spec = { string_sv(&exe), args, app->options.portable ? countof(args) : countof(args) - 1, SV(""), NULL, 0 };
    String err = { 0 };
    LineChannel *channel = line_channel_start(&spec, &err);
    string_free(&exe);
    if (!channel) {
        app_set_status(app, "Cannot open the window: %s", string_cstr(&err));
        string_free(&err);
        return;
    }
    WindowHost *h = calloc(1, sizeof(WindowHost));
    if (!h) abort();
    h->channel = channel;
    app->report_window = h;
    log_info("report window: started");
}

static void host_send(WindowHost *h, const char *word, StringView payload, bool encode) {
    String line = string_from(sv(word));
    string_push_char(&line, ' ');
    if (encode) base64_encode(payload, &line);
    else string_push(&line, payload);
    line_channel_send(h->channel, string_sv(&line));
    string_free(&line);
}

static void host_receive(App *app, StringView text) {
    if (!sv_starts_with(text, SV(MARK))) return;
    text = sv_trim(sv_drop(text, (isize)strlen(MARK)));
    StringView word = sv_chop_token(&text);
    text = sv_trim(text);
    WindowHost *h = app->report_window;
    if (sv_eq(word, SV("ready"))) {
        h->ready = true;
    } else if (sv_eq(word, SV("goto"))) {
        GameNode *node = window_path_find(app->tree, text);
        if (node) app_goto(app, node);
    } else if (sv_eq(word, SV("run"))) {
        if (window_command_allowed(text)) command_execute(&app->commands, text);
        else log_warn("report window: '" SV_FMT "' is not a command a window may run", SV_ARG(text));
    } else if (sv_eq(word, SV("set"))) {
        StringView rest = text;
        StringView key = sv_trim(sv_chop_char(&rest, '='));
        if (window_setting_allowed(key)) {
            config_apply_text(&app->config, text);
            app_apply_loss_limits(app);
        } else {
            log_warn("report window: '" SV_FMT "' is not a setting a window may change", SV_ARG(key));
        }
    }
}

void window_host_update(App *app) {
    WindowHost *h = app->report_window;
    if (!h) return;
    Line line;
    while (line_channel_poll(h->channel, &line)) {
        bool closed = line.kind == LINE_EXITED;
        if (line.kind == LINE_STDOUT) host_receive(app, string_sv(&line.text));
        else if (line.kind == LINE_STDERR) {   // the window's log: its warnings and errors are the app's too
            StringView text = string_sv(&line.text);
            if (sv_starts_with(text, SV("[warn]")) || sv_starts_with(text, SV("[error]"))) log_warn("report window: " SV_FMT, SV_ARG(text));
            else log_debug("report window: " SV_FMT, SV_ARG(text));
        }
        line_free(&line);
        if (closed) {   // the window was closed (or its process ended)
            log_info("report window: closed");
            host_free(app, SV(""));
            return;
        }
    }
    if (!h->ready) return;
    f64 now = os_time_seconds();
    // The settings: when they changed (looked at twice a second).
    if (!h->config.len || now - h->config_time > 0.5) {
        h->config_time = now;
        String text = { 0 };
        config_write_text(&app->config, &text);
        if (!sv_eq(string_sv(&text), string_sv(&h->config))) {
            host_send(h, "config", string_sv(&text), true);
            string_free(&h->config);
            h->config = text;
        } else {
            string_free(&text);
        }
    }
    // The game: another game at once; a changed one (moves, analysis) at most once a second, since the analysis
    // of the position on the board changes it many times a second.
    bool other_game = h->tree != app->tree || h->generation != app->tree_generation;
    if (other_game || (h->revision != app->tree->revision && now - h->game_time >= 1.0)) {
        u64 revision = app->tree->revision;
        game_tree_store_evals(app->tree);   // the analysis as SGF properties, as a saved game has it
        app->tree->revision = revision;     // ... which is no change to the game
        String sgf = sgf_write(app->tree);
        host_send(h, "game", string_sv(&sgf), true);
        string_free(&sgf);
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
    // What the app is doing.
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
    String state = { 0 };
    window_state_write(&s, &state);
    if (!sv_eq(string_sv(&state), string_sv(&h->state))) {
        host_send(h, "state", string_sv(&state), false);
        string_free(&h->state);
        h->state = state;
    } else {
        string_free(&state);
    }
}

// ---- The window's process -----------------------------------------------------------------------------

static struct {
    Mutex mutex;
    Vec(String) lines;   // read, not yet applied
    bool ended;          // the app's end of the link is closed
    Thread thread;
    WindowState state;
    String config;       // the settings as last sent or received: a difference is the window's own change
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

void window_client_begin(void) {
    os_stdio_plain();
    mutex_init(&g_client.mutex);
    if (!thread_start(&g_client.thread, client_reader, NULL)) {
        g_client.ended = true;
        return;
    }
    thread_detach(&g_client.thread);   // it ends with the process: a read of stdin cannot be interrupted
    client_send("ready", SV(""));
}

// A command in the window: asked of the app when a window may, run here when it only changes how this window
// looks, dropped otherwise (the window changes nothing itself).
static bool client_intercept(void *context, StringView id) {
    UNUSED(context);
    if (sv_starts_with(id, SV("view.zoom_"))) return false;
    if (window_command_allowed(id)) client_send("run", id);
    return true;
}

void window_client_attach(App *app) {
    app->commands.intercept = client_intercept;
    app->window_state = &g_client.state;
    config_write_text(&app->config, &g_client.config);
}

void window_client_goto(App *app, const GameNode *node) {
    UNUSED(app);
    String path = { 0 };
    window_path_write(node, &path);
    client_send("goto", string_sv(&path));
    string_free(&path);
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
    } else if (sv_eq(word, SV("config")) || sv_eq(word, SV("game"))) {
        String bytes = { 0 };
        if (!base64_decode(text, &bytes)) {
            log_warn("window: unreadable %s line", sv_eq(word, SV("game")) ? "game" : "config");
        } else if (sv_eq(word, SV("config"))) {
            String language = string_from(string_sv(&app->config.language));
            config_apply_text(&app->config, string_sv(&bytes));
            if (!sv_eq(string_sv(&language), string_sv(&app->config.language))) app_reload_language(app);
            app_apply_loss_limits(app);
            string_free(&language);
            string_clear(&g_client.config);
            config_write_text(&app->config, &g_client.config);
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

// The window's own changes to the settings it may change go to the app, which keeps the settings.
static void client_send_settings(App *app) {
    String text = { 0 };
    config_write_text(&app->config, &text);
    if (!sv_eq(string_sv(&text), string_sv(&g_client.config))) {
        String changed = { 0 };
        window_settings_changed(string_sv(&g_client.config), string_sv(&text), &changed);
        StringView lines = string_sv(&changed);
        while (lines.len) client_send("set", sv_chop_line(&lines));
        string_free(&changed);
        string_free(&g_client.config);
        g_client.config = text;
    } else {
        string_free(&text);
    }
}

void window_client_update(App *app) {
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
    client_send_settings(app);
}
