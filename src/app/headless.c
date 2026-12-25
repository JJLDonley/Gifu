// Headless batch analysis: gifu --analyze a.sgf b.sgf ... [--out DIR]
//
// Every game is submitted to the KataGo JSON analysis engine at once (it
// batches positions across games on the GPU); results are written back as
// CGE[] properties and each file is saved in place or into --out.
#include "app/headless.h"

#include "core/sgf_analysis.h"

#include "base/log.h"
#include "core/game_report.h"
#include "app/installer.h"
#include "engine/game_job.h"
#include "platform/screen_capture.h"
#include "base/image.h"
#include "core/board_reader.h"
#include "app/updater.h"
#include "base/version_info.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct HeadlessGame {
    StringView path;
    GameTree *tree;
    GameJob job;
    RankBatch *ranks;   // CGR[] from the same engine, when it has a human network
    bool submitted;
} HeadlessGame;

static void print_rank_line(const GameTree *tree, const RankProgress *p) {
    for (Stone c = STONE_BLACK; c <= STONE_WHITE; ++c) {
        const RankTally *t = &p->tally[c];
        f32 post[RANK_COUNT];
        rank_tally_posterior(t, post);
        i32 best = rank_tally_best(t);
        StringView name = game_tree_info(tree, c == STONE_BLACK ? SV("PB") : SV("PW"));
        printf("  %s %-20.*s ~%-8.*s (%.0f%%, %d moves)\n", c == STONE_BLACK ? "B" : "W", (int)name.len, name.data,
               SV_ARG(rank_estimate_label(best)), best >= 0 ? post[best] * 100.0f : 0.0f, t->moves);
    }
}

static const EngineProfile *pick_profile(const App *app) {
    StringView wanted = app->options.engine.len ? app->options.engine : string_sv(&app->config.engine);
    const EngineProfile *p = wanted.len ? engine_profiles_find(&app->engine_profiles, wanted) : NULL;
    if (p && engine_profile_available(p) && engine_profile_can_batch(p)) return p;
    vec_foreach(EngineProfile, it, &app->engine_profiles) {
        if (engine_profile_available(it) && engine_profile_can_batch(it)) return it;
    }
    return NULL;
}

static void print_summary(const HeadlessGame *g) {
    enum { MAX_LINE = 4096 };
    GameNode **line = malloc(sizeof(GameNode *) * MAX_LINE);
    if (!line) abort();
    isize n = MIN(game_tree_active_line(g->tree, line, MAX_LINE), (isize)MAX_LINE);
    GameReport r;
    game_report_compute(line, n, &r);
    const PlayerReport *b = &r.player[STONE_BLACK], *w = &r.player[STONE_WHITE];
    printf("  " SV_FMT ": Black best %.0f%% top3 %.0f%% loss %.1f%% blunders %d | White best %.0f%% top3 %.0f%% loss %.1f%% blunders %d\n",
           SV_ARG(path_basename(g->path)), player_accuracy(b) * 100.0f, b->moves ? 100.0f * (f32)b->top3 / (f32)b->moves : 0.0f,
           b->avg_winrate_loss * 100.0f, b->blunders, player_accuracy(w) * 100.0f,
           w->moves ? 100.0f * (f32)w->top3 / (f32)w->moves : 0.0f, w->avg_winrate_loss * 100.0f, w->blunders);
    free(line);
}

int headless_regrade(App *app) {
    const AppOptions *o = &app->options;
    int failures = 0;
    String error = { 0 };
    for (i32 i = 0; i < o->analyze_count; ++i) {
        StringView path = o->analyze_files[i];
        String out = o->output_dir.len ? path_join(o->output_dir, path_basename(path)) : string_from(path);
        if (o->output_dir.len) os_make_dirs(o->output_dir);
        if (app_review_regrade_file(app, path, string_sv(&out), &error)) {
            printf("  " SV_FMT " -> %s\n", SV_ARG(path_basename(path)), string_cstr(&out));
        } else {
            fprintf(stderr, SV_FMT ": %s\n", SV_ARG(path), string_cstr(&error));
            failures++;
        }
        string_free(&out);
    }
    string_free(&error);
    printf("%s: %d game(s), %d not graded\n", failures ? "DONE WITH ERRORS" : "DONE", o->analyze_count, failures);
    return failures ? 1 : 0;
}

int headless_analyze(App *app) {
    const AppOptions *o = &app->options;
    const EngineProfile *profile = pick_profile(app);
    if (!profile) {
        fprintf(stderr, "no engine profile with a usable analysis_config (see assets/data/engines.kv)\n");
        return 2;
    }
    i32 visits = app->config.analysis_game_visits;
    bool ranks = profile->human_model.len > 0;
    printf("Analyzing %d game(s) with %s, %d visits per position%s\n", o->analyze_count, string_cstr(&profile->name), visits,
           ranks ? ", with rank estimates" : "");

    String err = { 0 };
    KataGoTuning tuning = app_katago_tuning(app);
    BatchAnalyzer *analyzer = batch_analyzer_create(profile, &tuning, &err);
    if (!analyzer) {
        fprintf(stderr, "cannot start analysis engine: %s\n", string_cstr(&err));
        string_free(&err);
        return 2;
    }

    HeadlessGame *games = calloc((usize)o->analyze_count, sizeof(HeadlessGame));
    if (!games) abort();
    i32 failures = 0, total_turns = 0;
    for (i32 i = 0; i < o->analyze_count; ++i) {
        HeadlessGame *g = &games[i];
        g->path = o->analyze_files[i];
        SgfError sgf_err;
        g->tree = sgf_load_file(g->path, &sgf_err);
        if (!g->tree) {
            fprintf(stderr, SV_FMT ": %s (line %d)\n", SV_ARG(g->path), sgf_err.message, sgf_err.line);
            failures++;
            continue;
        }
        game_tree_to_end(g->tree);   // main line
        char id[32];
        snprintf(id, sizeof(id), "game%d", i);
        game_job_build(&g->job, g->tree, g->tree->current, sv(id), string_sv(&app->config.rules));
        AnalysisJob request = game_job_request(&g->job, visits);
        g->submitted = batch_analyzer_submit(analyzer, &request);
        total_turns += g->job.turns;
        if (ranks && g->submitted) {
            g->ranks = rank_batch_create(g->job.spec, sv(id));
            rank_batch_submit(g->ranks, analyzer);
        }
    }

    // Collect results.
    i32 received = 0;
    f64 last_print = 0;
    for (;;) {
        bool all_done = true;
        for (i32 i = 0; i < o->analyze_count; ++i) {
            all_done &= !games[i].submitted || game_job_done(&games[i].job);
            all_done &= !games[i].ranks || rank_batch_progress(games[i].ranks)->finished;
        }
        if (all_done || !batch_analyzer_alive(analyzer)) break;
        TurnResult r;
        bool any = false;
        while (batch_analyzer_poll(analyzer, &r)) {
            any = true;
            for (i32 i = 0; i < o->analyze_count; ++i) {
                if (games[i].submitted && game_job_apply(&games[i].job, &r)) break;
                if (games[i].ranks && rank_batch_apply(games[i].ranks, &r)) break;
            }
            if (!r.ok && r.job_id.len == 0) fprintf(stderr, "analysis engine: %s\n", string_cstr(&r.error));
            turn_result_free(&r);
        }
        received = 0;
        for (i32 i = 0; i < o->analyze_count; ++i) received += games[i].job.received;
        if (os_time_seconds() - last_print > 2.0) {
            printf("  %d / %d positions\n", received, total_turns);
            fflush(stdout);
            last_print = os_time_seconds();
        }
        if (!any) os_sleep_ms(20);
    }
    batch_analyzer_destroy(analyzer);

    // Save.
    for (i32 i = 0; i < o->analyze_count; ++i) {
        HeadlessGame *g = &games[i];
        if (!g->tree) continue;
        if (!g->submitted || g->job.failed || g->job.received < g->job.turns) {
            fprintf(stderr, SV_FMT ": analysis incomplete%s%s\n", SV_ARG(g->path), g->job.error.len ? ": " : "", string_cstr(&g->job.error));
            failures++;
        } else {
            game_tree_store_evals(g->tree);
            const RankProgress *rp = g->ranks ? rank_batch_progress(g->ranks) : NULL;
            if (rp && rp->failed) fprintf(stderr, SV_FMT ": rank estimate failed: %s\n", SV_ARG(g->path), string_cstr(&rp->error));
            else if (rp) rank_progress_store(rp, g->tree, g->tree->current);
            String out = o->output_dir.len ? path_join(o->output_dir, path_basename(g->path)) : string_from(g->path);
            if (o->output_dir.len) os_make_dirs(o->output_dir);
            if (sgf_save_file(g->tree, string_sv(&out))) {
                print_summary(g);
                if (rp && !rp->failed && rp->done) print_rank_line(g->tree, rp);
                printf("  -> %s\n", string_cstr(&out));
            } else {
                fprintf(stderr, "cannot write %s\n", string_cstr(&out));
                failures++;
            }
            string_free(&out);
        }
        game_job_free(&g->job);
        rank_batch_destroy(g->ranks);
        game_tree_free(g->tree);
    }
    free(games);
    printf("%s: %d game(s), %d failure(s)\n", failures ? "DONE WITH ERRORS" : "DONE", o->analyze_count, failures);
    return failures ? 1 : 0;
}

int headless_install(App *app) {
    const AppOptions *o = &app->options;
    StringView what = o->install;
    bool engine = sv_find(what, SV("engine")) >= 0, network = sv_find(what, SV("network")) >= 0, human = sv_find(what, SV("human")) >= 0;
    bool libraries = sv_find(what, SV("nvidia")) >= 0;   // NVIDIA's libraries for the CUDA build
    if (sv_eq(what, SV("all"))) engine = network = human = libraries = true;
    // A network family by name (e.g. --install b28c512nbt,human) downloads that size.
    u32 networks = network ? katago_default_families() : 0;
    for (isize i = 0; i < katago_family_count(); ++i) {
        if (sv_find(what, sv(katago_family_at(i)->id)) >= 0) networks |= 1u << i;
    }
    const KataGoBackend *backend = katago_backend_find(o->install_backend.len ? o->install_backend : SV("opencl"));
    if (!backend) {
        fprintf(stderr, "unknown backend; choose one of:");
        for (isize i = 0; i < katago_backend_count(); ++i) fprintf(stderr, " %s", katago_backend_at(i)->id);
        fprintf(stderr, "\n");
        return 2;
    }
    String dir = o->install_dir.len ? string_from(o->install_dir) : app_katago_dir(app);
    printf("Installing into %s (%s%s%s) with backend %s\n", string_cstr(&dir), engine ? "engine " : "", networks ? "networks " : "",
           human ? "human-network" : "", backend->id);
    Installer *in = calloc(1, sizeof(Installer));
    if (!in) abort();
    libraries = libraries && katago_library_count(backend, sv(os_platform_name())) > 0;
    installer_start(in, string_sv(&dir), backend, engine, libraries, networks, human);
    char last_label[192] = "";
    f64 last_print = 0;
    for (;;) {
        InstallState s = installer_state(in);
        if (strcmp(s.label, last_label) != 0 || os_time_seconds() - last_print > 5.0) {
            if (s.total > 0) printf("  %s  %.1f / %.1f MB\n", s.label, (f64)s.done / 1048576.0, (f64)s.total / 1048576.0);
            else printf("  %s\n", s.label);
            fflush(stdout);
            snprintf(last_label, sizeof(last_label), "%s", s.label);
            last_print = os_time_seconds();
        }
        if (s.finished) break;
        os_sleep_ms(100);
    }
    InstallState s = installer_state(in);
    installer_finish(in);
    free(in);
    InstallStatus st = installer_detect(string_sv(&dir), backend);
    printf("%s: engine=%d libraries=%d network=%d human=%d%s%s\n", s.failed ? "FAILED" : "DONE", st.engine, st.libraries, st.network, st.human,
           s.failed ? " - " : "", s.failed ? s.error : "");
    string_free(&dir);
    return s.failed ? 1 : 0;
}

// Starts the engine and waits until it answers (KataGo loads its networks first).
static Engine *start_ready_engine(const EngineProfile *profile, StringView human_profile, const KataGoTuning *tuning) {
    String err = { 0 };
    Engine *engine = engine_create(profile, human_profile, tuning, &err);
    if (!engine) {
        fprintf(stderr, "cannot start %s: %s\n", string_cstr(&profile->name), string_cstr(&err));
        string_free(&err);
        return NULL;
    }
    for (f64 until = os_time_seconds() + 300.0; os_time_seconds() < until;) {
        EngineEvent ev;
        while (engine_poll(engine, &ev)) {
            if (ev.kind == ENGINE_EVENT_STATUS && ev.status == ENGINE_STATUS_READY) return engine;
            if (ev.kind == ENGINE_EVENT_STATUS && ev.status == ENGINE_STATUS_FAILED) {
                fprintf(stderr, "%s exited during startup\n", string_cstr(&profile->name));
                engine_destroy(engine);
                return NULL;
            }
        }
        os_sleep_ms(20);
    }
    fprintf(stderr, "%s did not become ready\n", string_cstr(&profile->name));
    engine_destroy(engine);
    return NULL;
}

// Saves a game with its per-move CGR[] into --out. Returns false on a write error.
static bool rank_save(const App *app, StringView path, GameTree *tree, const RankProgress *p) {
    rank_progress_store(p, tree, tree->current);
    String out = path_join(app->options.output_dir, path_basename(path));
    os_make_dirs(app->options.output_dir);
    bool ok = sgf_save_file(tree, string_sv(&out));
    if (ok) printf("  -> %s\n", string_cstr(&out));
    else fprintf(stderr, "cannot write %s\n", string_cstr(&out));
    string_free(&out);
    return ok;
}

static GameTree *load_main_line(StringView path) {
    SgfError sgf_err;
    GameTree *tree = sgf_load_file(path, &sgf_err);
    if (!tree) {
        fprintf(stderr, SV_FMT ": %s (line %d)\n", SV_ARG(path), sgf_err.message, sgf_err.line);
        return NULL;
    }
    game_tree_to_end(tree);
    return tree;
}

// Called once per estimated game. Returns false on failure (counted).
typedef bool (*RankDoneFn)(App *app, void *ctx, StringView path, GameTree *tree, const RankProgress *p, f64 seconds);

// One kind of per-game job on the JSON analyzer (rank estimates). `job_ctx` is passed to create.
typedef struct BatchJobOps {
    void *(*create)(void *job_ctx, const PositionSpec *game, StringView id);
    bool (*submit)(void *job, BatchAnalyzer *analyzer);
    bool (*apply)(void *job, const TurnResult *result);
    bool (*finished)(const void *job, StringView *error);   // error set (non-empty) when it failed
    // The game is done: report it. Returns false on failure (counted).
    bool (*done)(App *app, void *ctx, StringView path, GameTree *tree, void *job, f64 seconds);
    void (*destroy)(void *job);
    void *job_ctx;
} BatchJobOps;

// Games go to the analyzer a few at a time: every queued game holds its positions and
// pending queries in RAM (ours and KataGo's), and the GPU gains nothing from more than
// a handful of games in flight.
enum { RANK_GAMES_IN_FLIGHT = 8 };

// Every game on the JSON analyzer, batched on the GPU. A sliding window: a slot is refilled
// as soon as its game finishes, so the GPU is not left idle while the slowest game of a
// fixed group catches up (2.6x faster than fixed groups: reports/Rank benchmark log.md).
static i32 run_batched(App *app, BatchAnalyzer *analyzer, const StringView *paths, i32 count, const BatchJobOps *ops,
                       void *ctx) {
    typedef struct Slot {
        i32 index;   // into paths, -1 = free
        GameTree *tree;
        void *job;
        f64 started;
    } Slot;
    Slot slots[RANK_GAMES_IN_FLIGHT];
    for (i32 i = 0; i < RANK_GAMES_IN_FLIGHT; ++i) slots[i] = (Slot){ .index = -1 };
    i32 failures = 0, next = 0, finished = 0;
    PositionSpec *spec = malloc(sizeof(PositionSpec));
    if (!spec) abort();
    f64 last_print = os_time_seconds();
    for (;;) {
        for (i32 s = 0; s < RANK_GAMES_IN_FLIGHT && next < count; ++s) {
            if (slots[s].index >= 0) continue;
            i32 i = next++;
            GameTree *tree = load_main_line(paths[i]);
            if (!tree) {
                failures++, finished++;
                continue;
            }
            position_spec_from_node(tree, tree->current, string_sv(&app->config.rules), spec);
            char id[32];
            snprintf(id, sizeof(id), "g%d", i);
            slots[s] = (Slot){ .index = i, .tree = tree, .job = ops->create(ops->job_ctx, spec, sv(id)),
                               .started = os_time_seconds() };
            ops->submit(slots[s].job, analyzer);
        }
        bool busy = false;
        for (i32 s = 0; s < RANK_GAMES_IN_FLIGHT; ++s) busy |= slots[s].index >= 0;
        if (!busy || !batch_analyzer_alive(analyzer)) break;
        TurnResult r;
        bool any = false;
        while (batch_analyzer_poll(analyzer, &r)) {
            any = true;
            for (i32 s = 0; s < RANK_GAMES_IN_FLIGHT; ++s) {
                if (slots[s].index >= 0 && ops->apply(slots[s].job, &r)) break;
            }
            if (!r.ok && r.job_id.len == 0) fprintf(stderr, "analysis engine: %s\n", string_cstr(&r.error));
            turn_result_free(&r);
        }
        for (i32 s = 0; s < RANK_GAMES_IN_FLIGHT; ++s) {
            Slot *sl = &slots[s];
            StringView error = SV_NULL;
            if (sl->index < 0 || !ops->finished(sl->job, &error)) continue;
            if (error.len) {
                fprintf(stderr, SV_FMT ": failed: " SV_FMT "\n", SV_ARG(paths[sl->index]), SV_ARG(error));
                failures++;
            } else if (!ops->done(app, ctx, paths[sl->index], sl->tree, sl->job, os_time_seconds() - sl->started)) {
                failures++;
            }
            ops->destroy(sl->job);
            game_tree_free(sl->tree);
            *sl = (Slot){ .index = -1 };
            finished++;
        }
        if (os_time_seconds() - last_print > 10.0) {
            printf("  %d / %d games done\n", finished, count);
            fflush(stdout);
            last_print = os_time_seconds();
        }
        if (!any) os_sleep_ms(10);
    }
    for (i32 s = 0; s < RANK_GAMES_IN_FLIGHT; ++s) {   // the engine died: what is in flight is incomplete
        if (slots[s].index < 0) continue;
        fprintf(stderr, SV_FMT ": incomplete\n", SV_ARG(paths[slots[s].index]));
        failures++;
        ops->destroy(slots[s].job);
        game_tree_free(slots[s].tree);
    }
    failures += count - next;   // never started
    free(spec);
    if (!batch_analyzer_alive(analyzer)) fprintf(stderr, "analysis engine exited\n");
    return failures;
}

// ---- Rank estimates (RankBatch) as a batched job ----
static void *rank_job_create(void *job_ctx, const PositionSpec *game, StringView id) {
    (void)job_ctx;
    return rank_batch_create(game, id);
}
static bool rank_job_submit(void *job, BatchAnalyzer *a) { return rank_batch_submit(job, a); }
static bool rank_job_apply(void *job, const TurnResult *r) { return rank_batch_apply(job, r); }
static bool rank_job_finished(const void *job, StringView *error) {
    const RankProgress *p = rank_batch_progress(job);
    if (p->failed) *error = p->error.len ? string_sv(&p->error) : SV("rank estimate failed");
    return p->finished;
}
static void rank_job_destroy(void *job) { rank_batch_destroy(job); }
// RankDoneFn as the ops' done (the callback is the ctx's first field).
typedef struct RankRunCtx {
    RankDoneFn done;
    void *ctx;
} RankRunCtx;
static bool rank_job_done(App *app, void *ctx, StringView path, GameTree *tree, void *job, f64 seconds) {
    RankRunCtx *rc = ctx;
    return rc->done(app, rc->ctx, path, tree, rank_batch_progress(job), seconds);
}

static i32 rank_games_batched(App *app, BatchAnalyzer *analyzer, const StringView *paths, i32 count, RankDoneFn done,
                              void *ctx) {
    static const BatchJobOps OPS = { rank_job_create, rank_job_submit, rank_job_apply, rank_job_finished,
                                     rank_job_done, rank_job_destroy, NULL };
    RankRunCtx rc = { done, ctx };
    return run_batched(app, analyzer, paths, count, &OPS, &rc);
}

// No analysis config: replay each game over GTP.
static i32 rank_games_gtp(App *app, Engine *engine, const StringView *paths, i32 count, RankDoneFn done, void *ctx) {
    i32 failures = 0;
    PositionSpec *spec = malloc(sizeof(PositionSpec));
    if (!spec) abort();
    for (i32 i = 0; i < count; ++i) {
        GameTree *tree = load_main_line(paths[i]);
        if (!tree) {
            failures++;
            continue;
        }
        position_spec_from_node(tree, tree->current, string_sv(&app->config.rules), spec);
        RankEstimator *job = rank_estimator_start(engine, spec, app_human_profile(app));
        f64 started = os_time_seconds(), last_print = 0;
        const RankProgress *p = rank_estimator_progress(job);
        while (!p->finished) {
            rank_estimator_update(job);
            if (os_time_seconds() - last_print > 5.0) {
                printf("  game %d of %d: %d / %d moves\n", i + 1, count, p->done, p->total);
                fflush(stdout);
                last_print = os_time_seconds();
            }
            os_sleep_ms(5);
        }
        if (p->failed) {
            fprintf(stderr, SV_FMT ": %s\n", SV_ARG(paths[i]), string_cstr(&p->error));
            failures++;
        } else if (!done(app, ctx, paths[i], tree, p, os_time_seconds() - started)) {
            failures++;
        }
        rank_estimator_destroy(job);
        game_tree_free(tree);
    }
    free(spec);
    return failures;
}

// Runs the estimator over `paths` on the configured human-network engine (one process).
// Returns the failure count, or -1 when no engine could be started.
static i32 rank_games(App *app, const StringView *paths, i32 count, RankDoneFn done, void *ctx) {
    const AppOptions *o = &app->options;
    StringView wanted = o->engine.len ? o->engine : string_sv(&app->config.engine);
    const EngineProfile *profile = engine_profiles_find_human(&app->engine_profiles, wanted);
    if (!profile) {
        fprintf(stderr, "no engine profile with a human network (gifu --install human)\n");
        return -1;
    }
    // A play-only profile (e.g. "KataGo · Human") has no analysis config: prefer one that batches,
    // on the same device first, since replaying over GTP is far slower.
    for (i32 pass = 0; pass < 2 && !engine_profile_can_batch(profile); ++pass) {
        vec_foreach(EngineProfile, it, &app->engine_profiles) {
            if (!it->human_model.len || !engine_profile_available(it) || !engine_profile_can_batch(it)) continue;
            if (pass == 0 && it->cpu != profile->cpu) continue;
            profile = it;
            break;
        }
    }
    KataGoTuning tuning = app_katago_tuning(app);
    if (engine_profile_can_batch(profile)) {
        String err = { 0 };
        BatchAnalyzer *analyzer = batch_analyzer_create(profile, &tuning, &err);
        if (!analyzer) {
            fprintf(stderr, "cannot start analysis engine: %s\n", string_cstr(&err));
            string_free(&err);
            return -1;
        }
        printf("Estimating ranks with %s (analysis engine)\n", string_cstr(&profile->name));
        i32 failures = rank_games_batched(app, analyzer, paths, count, done, ctx);
        batch_analyzer_destroy(analyzer);
        return failures;
    }
    Engine *engine = start_ready_engine(profile, app_human_profile(app), &tuning);
    if (!engine) return -1;
    printf("Estimating ranks with %s\n", string_cstr(&profile->name));
    i32 failures = rank_games_gtp(app, engine, paths, count, done, ctx);
    engine_destroy(engine);
    return failures;
}

// Prints a game's estimate and, with --out, saves its per-move CGR[].
static bool rank_report(App *app, void *ctx, StringView path, GameTree *tree, const RankProgress *p, f64 seconds) {
    (void)ctx;
    printf(SV_FMT " (%.1f s):\n", SV_ARG(path_basename(path)), seconds);
    print_rank_line(tree, p);
    return !app->options.output_dir.len || rank_save(app, path, tree, p);
}

int headless_rank(App *app) {
    const AppOptions *o = &app->options;
    i32 failures = rank_games(app, o->analyze_files, o->analyze_count, rank_report, NULL);
    return failures < 0 ? 2 : failures ? 1 : 0;
}

static bool parse_area(StringView text, ScreenRect *out) {
    i64 v[4];
    for (i32 i = 0; i < 4; ++i) {
        if (!sv_parse_i64(sv_trim(sv_chop_char(&text, ',')), &v[i])) return false;
    }
    *out = (ScreenRect){ (i32)v[0], (i32)v[1], (i32)v[2], (i32)v[3] };
    return true;
}

int headless_capture(App *app) {
    const AppOptions *o = &app->options;
    ScreenRect area = { 0 }, *rect = NULL;
    if (o->capture_area.len) {
        if (!parse_area(o->capture_area, &area)) {
            fprintf(stderr, "--capture-area: expected X,Y,W,H\n");
            return 2;
        }
        rect = &area;
    }
    String err = { 0 };
    ScreenCapture *capture = screen_capture_open(string_sv(&app->config.sync_capture), string_sv(&app->config.sync_capture_command), &err);
    if (!capture) {
        fprintf(stderr, "screen capture: %s\n", string_cstr(&err));
        string_free(&err);
        return 2;
    }
    RgbaImage image;
    f64 started = os_time_seconds();
    bool ok = screen_capture_grab(capture, rect, &image, &err);
    f64 took = os_time_seconds() - started;
    if (ok) {
        String png = { 0 };
        png_encode(&image, &png);
        ok = os_write_file(o->capture, string_sv(&png));
        printf(SV_FMT ": %dx%d in %.0f ms -> " SV_FMT "\n", SV_ARG(screen_capture_name(capture)), image.width, image.height, took * 1000.0, SV_ARG(o->capture));
        string_free(&png);
        rgba_image_free(&image);
    } else {
        fprintf(stderr, "screen capture (" SV_FMT "): %s\n", SV_ARG(screen_capture_name(capture)), string_cstr(&err));
    }
    string_free(&err);
    screen_capture_close(capture);
    return ok ? 0 : 1;
}

int headless_read_board(App *app) {
    const AppOptions *o = &app->options;
    RgbaImage image = { 0 };
    String err = { 0 };
    if (sv_eq(o->read_board, SV("screen"))) {
        ScreenRect area;
        if (!parse_area(o->capture_area, &area)) {
            fprintf(stderr, "--read-board screen needs --capture-area X,Y,W,H\n");
            return 2;
        }
        ScreenCapture *capture = screen_capture_open(string_sv(&app->config.sync_capture), string_sv(&app->config.sync_capture_command), &err);
        bool ok = capture && screen_capture_grab(capture, &area, &image, &err);
        screen_capture_close(capture);
        if (!ok) {
            fprintf(stderr, "screen capture: %s\n", string_cstr(&err));
            string_free(&err);
            return 1;
        }
    } else {
        String bytes = { 0 };
        const char *why = "cannot read the file";
        bool ok = os_read_file(o->read_board, &bytes) && png_decode(string_sv(&bytes), &image, &why);
        string_free(&bytes);
        if (!ok) {
            fprintf(stderr, SV_FMT ": %s\n", SV_ARG(o->read_board), why);
            return 1;
        }
    }
    BoardGrid grid;
    f64 started = os_time_seconds();
    bool found = board_grid_detect(&image, o->window_width, &grid);   // --size N (width) picks the board size
    if (!found) {
        fprintf(stderr, "no board grid found in the %dx%d picture\n", image.width, image.height);
        rgba_image_free(&image);
        return 1;
    }
    BoardReading reading;
    board_read_stones(&image, &grid, &reading);
    printf("%dx%d picture: %dx%d grid at (%.1f, %.1f), step %.2f x %.2f, score %.2f, %d uncertain, %.0f ms\n", image.width, image.height,
           grid.size, grid.size, grid.x0, grid.y0, grid.step_x, grid.step_y, grid.score, reading.uncertain, (os_time_seconds() - started) * 1000.0);
    for (i32 y = 0; y < grid.size; ++y) {
        for (i32 x = 0; x < grid.size; ++x) printf(" %c", ".XO"[reading.cells[y * grid.size + x]]);
        printf("\n");
    }
    rgba_image_free(&image);
    return 0;
}

int headless_update(App *app) {
    const AppOptions *o = &app->options;
    StringView setting = o->update_channel.len ? o->update_channel : string_sv(&app->config.updates_releases);
    UpdateChannel channel = update_channel_from(setting, SV(GIFU_VERSION));
    const char *appimage = getenv("APPIMAGE");
    Updater *u = updater_create(string_sv(&app->exe_dir), sv(appimage ? appimage : ""), string_sv(&app->config.updates_url));
    printf("Gifu %s, %s channel: checking %s\n", GIFU_VERSION, channel == UPDATE_CHANNEL_ALPHA ? "pre-release" : "stable",
           string_cstr(&app->config.updates_url));
    updater_check(u, channel);
    UpdaterStatus st = { 0 };
    UpdaterPhase last = UPDATER_IDLE;
    i32 code = 0;
    for (;;) {
        updater_status_free(&st);
        updater_status(u, &st);
        if (st.phase == UPDATER_AVAILABLE && last != UPDATER_AVAILABLE) {
            printf("Gifu %s is available%s\n", string_cstr(&st.version), st.can_install ? "" : " (this is not a packaged install: nothing is replaced)");
            if (!st.can_install) break;
            updater_install(u, string_sv(&st.version));
        } else if (st.phase == UPDATER_UP_TO_DATE) {
            printf("Gifu %s is the newest version\n", GIFU_VERSION);
            break;
        } else if (st.phase == UPDATER_FAILED) {
            fprintf(stderr, "update failed: %s\n", string_cstr(&st.error));
            code = 1;
            break;
        } else if (st.phase == UPDATER_READY) {
            String err = { 0 };
            // From the command line the new version is installed, not started.
            StringView args[] = { SV("--version") };
            if (updater_apply(u, args, countof(args), &err)) {
                printf("installed Gifu %s in %s\n", string_cstr(&st.installing), string_cstr(&app->exe_dir));
            } else {
                fprintf(stderr, "update failed: %s\n", string_cstr(&err));
                code = 1;
            }
            string_free(&err);
            break;
        }
        if (st.phase == UPDATER_DOWNLOADING && st.total > 0) {
            printf("\r  %.1f / %.1f MB", (f64)st.done / 1048576.0, (f64)st.total / 1048576.0);
            fflush(stdout);
        }
        last = st.phase;
        os_sleep_ms(200);
    }
    printf("\n");
    updater_status_free(&st);
    updater_destroy(u);
    return code;
}

static void print_profile_side(const char *label, const PlayerReport *p, i32 games, i32 wins, i32 losses) {
    printf("  %-9s %3d games (%d won, %d lost)  accuracy %.1f  best move %.0f%%  top 3 %.0f%%  avg loss %.2f pts  mistakes/blunders %d/%d\n", label,
           games, wins, losses, p->accuracy, player_accuracy(p) * 100.0f, p->moves ? 100.0f * (f32)p->top3 / (f32)p->moves : 0.0f,
           p->avg_score_loss, p->mistakes, p->blunders);
}

int headless_profile(App *app) {
    app_profile_build(app);
    if (!app->profile_builder) return 2;
    i32 last_done = -1;
    for (;;) {
        ProfileStatus st = profile_builder_status(app->profile_builder);
        if (st.phase == PROFILE_ANALYSING && st.done != last_done) {   // one line per analysis run
            printf("  analysing %d / %d: %s...\n", st.done, st.total, st.current);
            last_done = st.done;
        }
        if (st.phase == PROFILE_DONE || st.phase == PROFILE_FAILED) break;
        os_sleep_ms(200);
    }
    printf("\n");
    ProfileStatus st = profile_builder_status(app->profile_builder);
    app_update_profile_now(app);
    if (st.phase == PROFILE_FAILED) {
        fprintf(stderr, "profile: %s\n", st.error);
        return 1;
    }
    const ProfileTotals *t = &app->profile.totals;
    printf("Profile of %s (%td games, %d skipped)\n", string_cstr(&app->config.profile_names), app->profile.games.len, app->profile.skipped);
    print_profile_side("as Black", &t->report.player[STONE_BLACK], t->games[STONE_BLACK], t->wins[STONE_BLACK], t->losses[STONE_BLACK]);
    print_profile_side("as White", &t->report.player[STONE_WHITE], t->games[STONE_WHITE], t->wins[STONE_WHITE], t->losses[STONE_WHITE]);
    for (Stone c = STONE_BLACK; c <= STONE_WHITE; ++c) {
        const StyleCounts *sc = &t->style[c];
        if (sc->moves) {
            printf("  style as %s: %.0f%% high (influence), %.0f%% contact, %.0f%% tenuki\n", c == STONE_BLACK ? "Black" : "White",
                   style_height(sc) * 100.0f, style_contact(sc) * 100.0f, style_tenuki(sc) * 100.0f);
        }
    }
    vec_foreach(ProfileGame, g, &app->profile.games) {
        printf("    %-12s %s vs %-16s %s  accuracy %.1f\n", string_cstr(&g->date), g->color == STONE_BLACK ? "B" : "W", string_cstr(&g->opponent),
               g->result == PROFILE_RESULT_WIN ? "won " : g->result == PROFILE_RESULT_LOSS ? "lost" : "  ? ", g->accuracy);
    }
    return 0;
}
