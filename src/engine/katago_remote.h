// katago_remote.h - KataGo on another machine, spoken to over a WebSocket.
//
// The server speaks KataGo's own analysis protocol (one JSON query a message,
// one JSON answer a message: what `katago analysis` reads and writes in lines).
// Gifu reaches it through a helper, `gifu --remote-katago`, which is this very
// program: it reads the address as its first input line, connects, and from then
// on is a `katago analysis` to whoever started it — every line it reads goes to
// the server as a message, every answer comes out as a line. The address may
// hold the user's key: it is never put on a command line or in a log.
//
// A position is sent, and the next one when that one is answered (RemotePacer): whoever started
// the helper may write as many queries as it likes, they wait here. That is what every server of
// the protocol can do; `open` > 1 keeps that many positions at the server at a time, for a server
// that takes them.
#pragma once

#include "base/str.h"
#include "base/vec.h"
#include "platform/os.h"

// The helper's main loop (never returns to the caller's program: its exit code).
// Says {"gifu":"connected"} on a line of its own once the server answered.
// `open`: the positions at the server at a time (--remote-katago [OPEN], 1 when not given).
int katago_remote_bridge_main(i32 open);

// ---- One position at a time (exposed for tests) ----
typedef struct RemoteQuery {
    String line;      // the query as it goes out (empty once sent)
    String id;
    i32 turn;         // the turn it analyses (for the answer given here when it is stopped before it went out)
    f64 heard;        // seconds: when it went out, or when its last answer came
    bool stopped;     // asked to stop
} RemoteQuery;
typedef Vec(RemoteQuery) RemoteQueryVec;
typedef struct RemotePacer {
    i32 limit;                // queries at the server at a time
    RemoteQueryVec waiting;   // not yet sent, oldest first
    RemoteQueryVec open;      // sent, not yet answered
} RemotePacer;
#define REMOTE_PACER_WAIT 300.0        // seconds without a word about a query before it is given up
#define REMOTE_PACER_STOP_WAIT 10.0    // the same once it was asked to stop
void remote_pacer_init(RemotePacer *p, i32 limit);
void remote_pacer_free(RemotePacer *p);
// A line from the program that speaks to KataGo. Appended to `send`: what goes to the server now. Appended
// to `print`: what is answered here, as KataGo answers it — a query stopped before it went out has
// "noResults". A stop request for a query that is not at the server is not sent on.
void remote_pacer_query(RemotePacer *p, StringView line, f64 now, StringVec *send, StringVec *print);
// A line from the server. Appended to `send`: the queries that can go now.
void remote_pacer_answer(RemotePacer *p, StringView line, f64 now, StringVec *send);
// Queries the server said nothing about for too long are given up: an answer for each in `print` (an
// error, or "noResults" for one that was asked to stop), and the next ones in `send`.
void remote_pacer_tick(RemotePacer *p, f64 now, StringVec *send, StringVec *print);

// The line the helper prints when the connection is open.
#define KATAGO_REMOTE_CONNECTED "{\"gifu\":\"connected\"}"

// ---- In the place of `katago analysis` ----
// A tool that starts KataGo itself (the game review's, app/review_job.h) is given this program as
// its KataGo: `gifu analysis ...` with KATAGO_REMOTE_ADDRESS_ENV set is the remote KataGo to it.
// The arguments of `katago analysis` are taken and not used (the server has its own networks and
// settings). The address comes in the environment of the tool's process, which only this user's
// programs can read: again never on a command line or in a log.
//
// A remote server answers one position per query, so a query for several turns (analyzeTurns)
// goes out as one query a turn and each answer comes back under the query's own id with its
// turnNumber, as KataGo gives them. Values are asked for from Black's side in every query. One
// position is at the server at a time (KATAGO_REMOTE_OPEN_ENV: more); the rest wait here. "ready
// to begin handling requests" is said on stderr once connected, as KataGo says it, and a mark for
// every answer is written to <logDir>/remote.log (logDir of -override-config), where the tool
// counts KataGo's answers.
#define KATAGO_REMOTE_ADDRESS_ENV "GIFU_REMOTE_KATAGO"
#define KATAGO_REMOTE_OPEN_ENV "GIFU_REMOTE_OPEN"
int katago_remote_stand_in_main(int argc, char **argv);

// One query line as the lines sent to the server, appended to `out`: a query with analyzeTurns
// as one a turn (id "<id>#t<turn>", the moves up to that turn), any other analysis query once;
// both with reportAnalysisWinratesAs BLACK. A line with an "action" goes unchanged. False: not a JSON object.
bool katago_remote_split_query(StringView query, StringVec *out);

typedef struct RemoteAnswer {
    bool answered;   // the final answer to one of the queries sent (not a report during the search, not a warning)
    bool search;     // with an ownership map: the search of a position
    bool profile;    // with a policy and no ownership: a human profile's answer
} RemoteAnswer;
// One answer line as KataGo would have given it for the unsplit query: the query's own id and the
// turn as turnNumber; fields the server adds for itself ("_...") are left out. False: not a JSON object.
bool katago_remote_join_answer(StringView answer, String *out, RemoteAnswer *info);
