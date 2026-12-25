#include "app/review_job.h"

#include "engine/katago_remote.h"
#include "platform/line_channel.h"
#include "platform/os.h"

#include <stdio.h>
#include <stdlib.h>

struct ReviewJob {
    LineChannel *channel;
    ReviewStage stage;
    bool done_line;   // the tool printed "done <file>"
    i32 positions;    // "progress N H": positions searched,
    i32 profiled;     // human SL answers
    f64 started;
    String error;
};

ReviewJob *review_job_start(const ReviewJobSpec *s, String *error) {
    String visits = string_format("%d", s->visits);
    StringView args[16] = { s->out_dir, s->sgf, SV("--visits"), string_sv(&visits) };
    isize argc = 4;
    const struct { const char *option; StringView value; } given[] = {
        { "--katago", s->katago }, { "--model", s->model }, { "--human-model", s->human_model }, { "--config", s->config },
        { "--raw", s->raw },       { "--overrides", s->overrides },
    };
    for (isize i = 0; i < countof(given); ++i) {   // an empty one is not given: a regrade needs no KataGo, a remote one no files
        if (!given[i].value.len) continue;
        args[argc++] = sv(given[i].option);
        args[argc++] = given[i].value;
    }
    // The tool's process inherits these; they are taken out of ours again at once.
    if (s->remote_address.len) {
        char open[16];
        snprintf(open, sizeof(open), "%d", MAX(s->remote_open, 1));
        os_set_env(KATAGO_REMOTE_ADDRESS_ENV, s->remote_address);
        os_set_env(KATAGO_REMOTE_OPEN_ENV, sv(open));
        os_set_env("GORANK_MODEL", s->network);   // the tool names the network by this when no --model is given
    }
    ProcessSpec spec = { s->program, args, argc, SV(""), NULL, 0 };
    LineChannel *channel = line_channel_start(&spec, error);
    if (s->remote_address.len) {
        os_set_env(KATAGO_REMOTE_ADDRESS_ENV, SV(""));
        os_set_env(KATAGO_REMOTE_OPEN_ENV, SV(""));
        os_set_env("GORANK_MODEL", SV(""));
    }
    string_free(&visits);
    if (!channel) return NULL;
    ReviewJob *job = calloc(1, sizeof(ReviewJob));
    if (!job) abort();
    job->channel = channel;
    job->stage = REVIEW_STAGE_ANALYSE;
    job->started = os_time_seconds();
    return job;
}

ReviewStage review_job_poll(ReviewJob *job, void (*log)(void *user, StringView line), void *user) {
    Line line;
    while (job->stage != REVIEW_STAGE_DONE && job->stage != REVIEW_STAGE_FAILED && line_channel_poll(job->channel, &line)) {
        StringView text = sv_trim(string_sv(&line.text));
        if (line.kind == LINE_STDOUT) {   // "stage NAME" as each step starts, "progress N H" while KataGo works, "done FILE" at the end
            if (sv_starts_with(text, SV("progress "))) {
                StringView rest = sv_drop(text, 9);
                i64 n = 0, h = 0;
                if (sv_parse_i64(sv_chop_token(&rest), &n) && n >= 0) job->positions = (i32)n;
                if (sv_parse_i64(sv_chop_token(&rest), &h) && h >= 0) job->profiled = (i32)h;
            } else if (sv_starts_with(text, SV("stage "))) {
                StringView name = sv_trim(sv_drop(text, 6));
                job->stage = sv_eq(name, SV("tables")) ? REVIEW_STAGE_TABLES : sv_eq(name, SV("grade")) ? REVIEW_STAGE_GRADE
                             : sv_eq(name, SV("page")) ? REVIEW_STAGE_PAGE : REVIEW_STAGE_ANALYSE;
            } else if (sv_starts_with(text, SV("done "))) {
                job->done_line = true;
            }
        } else if (line.kind == LINE_STDERR) {
            if (text.len) {
                string_free(&job->error);
                job->error = string_from(text);
                if (log) log(user, text);
            }
        } else {   // the tool ended
            job->stage = job->done_line ? REVIEW_STAGE_DONE : REVIEW_STAGE_FAILED;
        }
        line_free(&line);
    }
    return job->stage;
}

ReviewStage review_job_stage(const ReviewJob *job) { return job->stage; }

i32 review_job_positions(const ReviewJob *job) { return job->positions; }
i32 review_job_profiled(const ReviewJob *job) { return job->profiled; }

f64 review_job_seconds(const ReviewJob *job) { return os_time_seconds() - job->started; }

StringView review_job_error(const ReviewJob *job) { return string_sv(&job->error); }

void review_job_destroy(ReviewJob *job) {
    if (!job) return;
    line_channel_stop(job->channel, SV(""));
    string_free(&job->error);
    free(job);
}
