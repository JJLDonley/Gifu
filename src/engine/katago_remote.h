// katago_remote.h - KataGo on another machine, spoken to over a WebSocket.
//
// The server speaks KataGo's own analysis protocol (one JSON query a message,
// one JSON answer a message: what `katago analysis` reads and writes in lines).
// Gifu reaches it through a helper, `gifu --remote-katago`, which is this very
// program: it reads the address as its first input line, connects, and from then
// on is a `katago analysis` to whoever started it — every line it reads goes to
// the server as a message, every answer comes out as a line. The address may
// hold the user's key: it is never put on a command line or in a log.
#pragma once

#include "base/str.h"

// The helper's main loop (never returns to the caller's program: its exit code).
// Says {"gifu":"connected"} on a line of its own once the server answered.
int katago_remote_bridge_main(void);

// The line the helper prints when the connection is open.
#define KATAGO_REMOTE_CONNECTED "{\"gifu\":\"connected\"}"
