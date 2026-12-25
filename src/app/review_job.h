// review_job.h - runs the GoRanks review tool on one game.
//
// <root>/goranks/bin/game_review analyses the game with KataGo (the b18 network and the
// human SL network, analysis.game_visits a move), makes the tables its game pages are
// built from, grades it (MS7-S-0QP) and writes the review (review.json) and KataGo's
// analysis (raw.jsonl.gz) in its working folder; the caller puts both in the game
// (core/game_review.h). Given an analysis made earlier (`raw`) it only grades.
// The tool is a child process spoken to in lines; nothing blocks: poll it every frame.
#pragma once

#include "base/str.h"

typedef enum ReviewStage {
    REVIEW_STAGE_NONE,
    REVIEW_STAGE_ANALYSE,   // KataGo searches every position (nearly all of the time), then asks the human SL network
    REVIEW_STAGE_TABLES,
    REVIEW_STAGE_GRADE,
    REVIEW_STAGE_PAGE,
    REVIEW_STAGE_DONE,      // review.json is written
    REVIEW_STAGE_FAILED,
} ReviewStage;

typedef struct ReviewJobSpec {
    StringView program;       // goranks/bin/game_review
    StringView out_dir;       // the tool's working folder: review.json and raw.jsonl.gz are written there
    StringView raw;           // an analysis made earlier (raw.jsonl.gz): KataGo does not run. Empty: analyse
    StringView sgf;           // the game, written by the caller
    StringView katago;        // KataGo and what it runs with
    StringView model;         // the b18 network
    StringView human_model;
    StringView config;        // analysis config
    StringView overrides;     // "key=value,key=value" or empty
    i32 visits;
    // A remote KataGo: `katago` is this program (engine/katago_remote.h: it stands in for
    // `katago analysis`), model, human_model and config are empty, and the address reaches the
    // tool's process in its environment. `network` is what the review says it was made with.
    StringView remote_address;
    i32 remote_open;   // positions at the remote KataGo at a time
    StringView network;
} ReviewJobSpec;

typedef struct ReviewJob ReviewJob;

ReviewJob *review_job_start(const ReviewJobSpec *spec, String *error);
// Reads what the tool printed since the last call and returns where it is. `log`
// (may be NULL) gets its error lines.
ReviewStage review_job_poll(ReviewJob *job, void (*log)(void *user, StringView line), void *user);
ReviewStage review_job_stage(const ReviewJob *job);   // as of the last poll
i32 review_job_positions(const ReviewJob *job);       // positions KataGo has searched (the game's moves + 1 in all), as of the last poll
i32 review_job_profiled(const ReviewJob *job);        // human SL answers so far (KataGo may give them all before the first search)
f64 review_job_seconds(const ReviewJob *job);   // since it started
StringView review_job_error(const ReviewJob *job);   // the last error line (when FAILED)
void review_job_destroy(ReviewJob *job);   // ends the tool (and its KataGo) if still running
