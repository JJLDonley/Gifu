// The remote KataGo: the WebSocket's address, handshake and frames, the queries of the
// engine that speaks KataGo's analysis protocol, and its answers.
#include "test.h"

#include "engine/batch_analyzer.h"
#include "engine/katago_json_engine.h"
#include "engine/katago_remote.h"
#include "platform/websocket.h"
#include "ui/text_edit.h"

#include <stdlib.h>
#include <string.h>

static void test_ws_url(void) {
    WsUrl u;
    CHECK(ws_url_parse(SV("wss://example.org/ws/katago/abc123"), &u));
    CHECK(u.secure && u.port == 443);
    CHECK_SV(string_sv(&u.host), SV("example.org"));
    CHECK_SV(string_sv(&u.path), SV("/ws/katago/abc123"));
    ws_url_free(&u);
    CHECK(ws_url_parse(SV("  ws://127.0.0.1:8765  "), &u));
    CHECK(!u.secure && u.port == 8765);
    CHECK_SV(string_sv(&u.host), SV("127.0.0.1"));
    CHECK_SV(string_sv(&u.path), SV("/"));
    ws_url_free(&u);
    CHECK(ws_url_parse(SV("ws://host?key=1"), &u));
    CHECK_SV(string_sv(&u.host), SV("host"));
    CHECK_SV(string_sv(&u.path), SV("/?key=1"));
    CHECK_EQ(u.port, 80);
    ws_url_free(&u);
    CHECK(ws_url_parse(SV("wss://[::1]:9000/a"), &u));
    CHECK_SV(string_sv(&u.host), SV("::1"));
    CHECK_EQ(u.port, 9000);
    ws_url_free(&u);
    // not an address of ours: other schemes, no host, a bad port, spaces, a password in it
    CHECK(!ws_url_parse(SV("https://example.org/ws"), &u));
    CHECK(!ws_url_parse(SV("wss:///path"), &u));
    CHECK(!ws_url_parse(SV("ws://host:0/"), &u));
    CHECK(!ws_url_parse(SV("ws://host:99999/"), &u));
    CHECK(!ws_url_parse(SV("ws://host/a b"), &u));
    CHECK(!ws_url_parse(SV("ws://user:pw@host/"), &u));
    CHECK(!ws_url_parse(SV(""), &u));
}

static void test_ws_handshake(void) {
    // RFC 6455, section 1.3
    String accept = ws_accept_key(SV("dGhlIHNhbXBsZSBub25jZQ=="));
    CHECK_SV(string_sv(&accept), SV("s3pPLMBiTxaQ9kYGzzhZRbK+xOo="));
    string_free(&accept);
    WsUrl u;
    CHECK(ws_url_parse(SV("ws://example.org:8080/ws/katago/k"), &u));
    String request = ws_handshake_request(&u, SV("dGhlIHNhbXBsZSBub25jZQ=="));
    CHECK_SV(string_sv(&request), SV("GET /ws/katago/k HTTP/1.1\r\nHost: example.org:8080\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                                     "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\nUser-Agent: Gifu\r\n\r\n"));
    string_free(&request);
    ws_url_free(&u);
    String error = { 0 };
    CHECK(ws_handshake_check(SV("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                                "sec-websocket-accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n"),
                             SV("dGhlIHNhbXBsZSBub25jZQ=="), &error));
    CHECK(!ws_handshake_check(SV("HTTP/1.1 101 Switching Protocols\r\nSec-WebSocket-Accept: AAAA\r\n"), SV("dGhlIHNhbXBsZSBub25jZQ=="), &error));
    CHECK(!ws_handshake_check(SV("HTTP/1.1 403 Forbidden\r\n"), SV("dGhlIHNhbXBsZSBub25jZQ=="), &error));
    CHECK(sv_find(string_sv(&error), SV("403")) > 0);
    string_free(&error);
}

static void test_ws_frames(void) {
    // RFC 6455, section 5.7: "Hello", masked by a client and plain from a server
    const u8 mask[4] = { 0x37, 0xfa, 0x21, 0x3d };
    String frame = { 0 };
    ws_frame_encode(WS_OP_TEXT, SV("Hello"), mask, &frame);
    const u8 masked[] = { 0x81, 0x85, 0x37, 0xfa, 0x21, 0x3d, 0x7f, 0x9f, 0x4d, 0x51, 0x58 };
    CHECK(frame.len == (isize)sizeof(masked) && memcmp(frame.data, masked, sizeof(masked)) == 0);
    bool fin = false;
    u8 opcode = 0;
    StringView payload = { 0 };
    CHECK_EQ(ws_frame_decode(string_sv(&frame), &fin, &opcode, &payload), -1);   // a server never masks
    const char plain[] = { (char)0x81, 0x05, 'H', 'e', 'l', 'l', 'o', (char)0x89, 0x00 };
    CHECK_EQ(ws_frame_decode(sv_from_parts(plain, 7), &fin, &opcode, &payload), 7);
    CHECK(fin && opcode == WS_OP_TEXT);
    CHECK_SV(payload, SV("Hello"));
    CHECK_EQ(ws_frame_decode(sv_from_parts(plain, 6), &fin, &opcode, &payload), 0);   // one byte short
    CHECK_EQ(ws_frame_decode(sv_from_parts(plain, 1), &fin, &opcode, &payload), 0);
    CHECK_EQ(ws_frame_decode(sv_from_parts(plain + 7, 2), &fin, &opcode, &payload), 2);   // an empty ping
    CHECK(fin && opcode == WS_OP_PING && payload.len == 0);
    // a first fragment, and lengths past 125 and past 65535 in both directions
    const char first[] = { 0x01, 0x03, 'H', 'e', 'l' };
    CHECK_EQ(ws_frame_decode(sv_from_parts(first, 5), &fin, &opcode, &payload), 5);
    CHECK(!fin && opcode == WS_OP_TEXT);
    for (isize size = 126; size <= 70000; size += 69874) {
        String body = { 0 }, big = { 0 }, server = { 0 };
        for (isize i = 0; i < size; ++i) string_push_char(&body, (char)('a' + i % 26));
        ws_frame_encode(WS_OP_BINARY, string_sv(&body), mask, &big);
        isize header = size == 126 ? 4 : 10;
        CHECK_EQ(big.len, header + 4 + size);
        CHECK((u8)big.data[1] == (size == 126 ? (0x80 | 126) : (0x80 | 127)));
        // the same frame as a server writes it: the mask bit off, no mask, the bytes plain
        string_push(&server, sv_take(string_sv(&big), header));
        server.data[1] = (char)(server.data[1] & 0x7f);
        string_push(&server, string_sv(&body));
        CHECK_EQ(ws_frame_decode(string_sv(&server), &fin, &opcode, &payload), header + size);
        CHECK(fin && opcode == WS_OP_BINARY && payload.len == size && memcmp(payload.data, body.data, (size_t)size) == 0);
        CHECK((u8)big.data[header + 4] == ((u8)'a' ^ mask[0]) && (u8)big.data[header + 5] == ((u8)'b' ^ mask[1]));
        string_free(&body);
        string_free(&big);
        string_free(&server);
    }
    string_free(&frame);
}

static void test_json_engine_query(void) {
    PositionSpec *p = calloc(1, sizeof(PositionSpec));
    CHECK(p != NULL);
    if (!p) return;
    p->width = p->height = 19;
    p->komi = 6.5f;
    p->rules = SV("japanese");
    p->to_play = STONE_BLACK;
    p->moves[p->move_count++] = (Move){ STONE_BLACK, { 15, 3 } };
    p->moves[p->move_count++] = (Move){ STONE_WHITE, { 3, 15 } };
    KataGoJsonQuery query = { .id = SV("a1"), .max_visits = 2500, .report_every = 0.1, .ownership = true };
    String q = katago_json_query(p, &query);
    CHECK_SV(string_sv(&q), SV("{\"id\":\"a1\",\"moves\":[[\"B\",\"Q16\"],[\"W\",\"D4\"]],\"initialStones\":[],\"rules\":\"japanese\","
                               "\"komi\":6.5,\"boardXSize\":19,\"boardYSize\":19,\"initialPlayer\":\"B\",\"analyzeTurns\":[2],\"maxVisits\":2500,"
                               "\"reportDuringSearchEvery\":0.10,\"includeOwnership\":true,"
                               "\"overrideSettings\":{\"reportAnalysisWinratesAs\":\"BLACK\"}}"));
    string_free(&q);
    // handicap stones, White to move first, a time limit, a region
    p->move_count = 0;
    p->setup[p->setup_count++] = (Move){ STONE_BLACK, { 3, 3 } };
    p->setup[p->setup_count++] = (Move){ STONE_BLACK, { 15, 15 } };
    p->handicap = true;
    p->to_play = STONE_WHITE;
    p->rules = SV("");
    query = (KataGoJsonQuery){ .id = SV("m2"), .max_visits = 500, .max_time = 5.0f, .region = { true, 0, 0, 1, 0 } };
    q = katago_json_query(p, &query);
    CHECK_SV(string_sv(&q), SV("{\"id\":\"m2\",\"moves\":[],\"initialStones\":[[\"B\",\"D16\"],[\"B\",\"Q4\"]],\"rules\":\"chinese\","
                               "\"komi\":6.5,\"boardXSize\":19,\"boardYSize\":19,\"initialPlayer\":\"W\",\"analyzeTurns\":[0],\"maxVisits\":500,"
                               "\"allowMoves\":[{\"player\":\"B\",\"moves\":[\"A19\",\"B19\",\"pass\"],\"untilDepth\":60},"
                               "{\"player\":\"W\",\"moves\":[\"A19\",\"B19\",\"pass\"],\"untilDepth\":60}],"
                               "\"overrideSettings\":{\"reportAnalysisWinratesAs\":\"BLACK\",\"maxTime\":5.00}}"));
    string_free(&q);
    free(p);
}

static void test_json_engine_answer(void) {
    AnalysisSnapshot *a = calloc(1, sizeof(AnalysisSnapshot));
    CHECK(a != NULL);
    if (!a) return;
    // 3x3, White to move: the answer is from Black's side, the snapshot from the side to move's
    StringView line = SV("{\"id\":\"a1\",\"isDuringSearch\":true,\"turnNumber\":2,"
                         "\"moveInfos\":[{\"move\":\"B2\",\"order\":1,\"visits\":40,\"winrate\":0.70,\"scoreLead\":3.5,\"scoreStdev\":8.0,"
                         "\"prior\":0.2,\"lcb\":0.66,\"pv\":[\"B2\",\"A1\"]},"
                         "{\"move\":\"A3\",\"order\":0,\"visits\":60,\"winrate\":0.60,\"scoreLead\":2.0,\"scoreStdev\":7.0,"
                         "\"prior\":0.5,\"lcb\":0.58,\"pv\":[\"A3\",\"pass\",\"C1\"]}],"
                         "\"rootInfo\":{\"visits\":101,\"winrate\":0.62,\"scoreLead\":2.4,\"currentPlayer\":\"W\"},"
                         "\"ownership\":[1,0.5,0,-0.5,-1,0,0.25,0,0]}");
    bool during = false;
    CHECK(katago_json_parse(line, 3, 3, STONE_WHITE, 0, a, &during));
    CHECK(during && a->candidate_count == 2 && a->total_visits == 101 && a->width == 3 && !a->no_score);
    const Candidate *best = &a->candidates[0];
    CHECK(best->order == 0 && best->visits == 60 && best->move.x == 0 && best->move.y == 0 && best->pv_len == 3);
    CHECK(point_is_pass(best->pv[1]) && best->pv[2].x == 2 && best->pv[2].y == 2);
    CHECK_NEAR(best->winrate, 0.40f, 1e-5f);       // White's
    CHECK_NEAR(best->lcb, 0.42f, 1e-5f);
    CHECK_NEAR(best->score_lead, -2.0f, 1e-5f);
    CHECK_NEAR(best->prior, 0.5f, 1e-5f);
    CHECK_NEAR(a->candidates[1].winrate, 0.30f, 1e-5f);
    CHECK(a->has_ownership);
    CHECK_NEAR(a->ownership[0], -1.0f, 1e-5f);     // Black's corner: not the side to move's
    CHECK_NEAR(a->ownership[4], 1.0f, 1e-5f);
    // the same answer for Black to move, one candidate kept
    CHECK(katago_json_parse(line, 3, 3, STONE_BLACK, 1, a, &during));
    CHECK(a->candidate_count == 1);
    CHECK_NEAR(a->candidates[0].winrate, 0.60f, 1e-5f);
    CHECK_NEAR(a->ownership[0], 1.0f, 1e-5f);
    // the last answer of a search; lines that are no search answer
    CHECK(katago_json_parse(SV("{\"id\":\"a1\",\"isDuringSearch\":false,\"turnNumber\":2,\"moveInfos\":[{\"move\":\"pass\",\"order\":0,"
                               "\"visits\":5,\"winrate\":0.5,\"scoreLead\":0}],\"rootInfo\":{\"visits\":5}}"),
                            3, 3, STONE_BLACK, 0, a, &during));
    CHECK(!during && a->candidate_count == 1 && point_is_pass(a->candidates[0].move) && !a->has_ownership);
    CHECK(!katago_json_parse(SV("{\"id\":\"a1\",\"action\":\"terminate\",\"terminateId\":\"a0\"}"), 3, 3, STONE_BLACK, 0, a, &during));
    CHECK(!katago_json_parse(SV("{\"id\":\"a1\",\"error\":\"bad query\"}"), 3, 3, STONE_BLACK, 0, a, &during));
    CHECK(!katago_json_parse(SV("{\"gifu\":\"connected\"}"), 3, 3, STONE_BLACK, 0, a, &during));
    CHECK(!katago_json_parse(SV("not json"), 3, 3, STONE_BLACK, 0, a, &during));
    free(a);
}

static void test_remote_game_query(void) {
    Move moves[] = { { STONE_BLACK, { 15, 3 } } };
    AnalysisJob job = { SV("g1"), 19, 19, 7.5f, SV("chinese"), NULL, 0, moves, 1, STONE_BLACK, 5000 };
    // One position per query: the moves up to the turn, the server's visit limit, Black's view asked for in the query.
    String q = katago_analysis_query_remote(&job, 2500, 1);
    CHECK_SV(string_sv(&q), SV("{\"id\":\"g1#t1\",\"moves\":[[\"B\",\"Q16\"]],\"initialStones\":[],\"rules\":\"chinese\",\"komi\":7.5,"
                               "\"boardXSize\":19,\"boardYSize\":19,\"maxVisits\":2500,\"initialPlayer\":\"B\",\"analyzeTurns\":[1],"
                               "\"overrideSettings\":{\"reportAnalysisWinratesAs\":\"BLACK\"}}"));
    string_free(&q);
    q = katago_analysis_query_remote(&job, 2500, 0);
    CHECK(sv_find(string_sv(&q), SV("{\"id\":\"g1#t0\",\"moves\":[],")) == 0);
    CHECK(sv_find(string_sv(&q), SV("\"analyzeTurns\":[0],")) > 0);
    string_free(&q);
    CHECK_SV(katago_remote_job_id(SV("g1#t12")), SV("g1"));
    CHECK_SV(katago_remote_job_id(SV("a#t3#t0")), SV("a#t3"));   // a job id may hold the mark itself
    CHECK_SV(katago_remote_job_id(SV("g1")), SV("g1"));
    CHECK_SV(katago_remote_job_id(SV("g1#tx")), SV("g1#tx"));
    CHECK_SV(katago_remote_job_id(SV("g1#t")), SV("g1#t"));
    job.max_visits = 300;
    job.human_profile = SV("rank_5k");
    q = katago_analysis_query_remote(&job, 2500, 1);
    CHECK(sv_find(string_sv(&q), SV("\"maxVisits\":300,")) > 0);
    CHECK(sv_find(string_sv(&q), SV("\"overrideSettings\":{\"reportAnalysisWinratesAs\":\"BLACK\",\"ignorePreRootHistory\":false,"
                                    "\"humanSLProfile\":\"rank_5k\"}}")) > 0);
    string_free(&q);
    q = katago_analysis_query(&job);   // a KataGo of ours: as before
    CHECK(sv_find(string_sv(&q), SV("\"overrideSettings\":{\"ignorePreRootHistory\":false,\"humanSLProfile\":\"rank_5k\"}}")) > 0);
    CHECK(sv_find(string_sv(&q), SV("reportAnalysisWinratesAs")) < 0);
    string_free(&q);
}

static void lines_free(StringVec *v) {
    vec_foreach(String, s, v) string_free(s);
    vec_clear(v);
}

// The helper sends one position and waits for its answer before the next one goes.
static void test_remote_pacer(void) {
    RemotePacer p;
    remote_pacer_init(&p, 1);
    StringVec send = { 0 }, print = { 0 };
    // Three queries written at once: the first goes, two wait.
    remote_pacer_query(&p, SV("{\"id\":\"g#t0\",\"moves\":[],\"analyzeTurns\":[0]}"), 10.0, &send, &print);
    remote_pacer_query(&p, SV("{\"id\":\"g#t1\",\"moves\":[[\"B\",\"Q16\"]],\"analyzeTurns\":[1]}"), 10.0, &send, &print);
    remote_pacer_query(&p, SV("{\"id\":\"g#t2\",\"moves\":[[\"B\",\"Q16\"],[\"W\",\"D4\"]]}"), 10.0, &send, &print);
    CHECK(send.len == 1 && print.len == 0 && p.open.len == 1 && p.waiting.len == 2);
    CHECK(sv_find(string_sv(&send.items[0]), SV("\"g#t0\"")) > 0);
    lines_free(&send);
    // A report during the search, a warning and an answer for some other id send nothing.
    remote_pacer_answer(&p, SV("{\"id\":\"g#t0\",\"isDuringSearch\":true,\"moveInfos\":[]}"), 11.0, &send);
    remote_pacer_answer(&p, SV("{\"id\":\"g#t0\",\"warning\":\"unused field\"}"), 11.0, &send);
    remote_pacer_answer(&p, SV("{\"id\":\"other\",\"isDuringSearch\":false}"), 11.0, &send);
    remote_pacer_answer(&p, SV("not json"), 11.0, &send);
    CHECK(send.len == 0 && p.open.len == 1);
    // Its answer: the next one goes.
    remote_pacer_answer(&p, SV("{\"id\":\"g#t0\",\"isDuringSearch\":false,\"moveInfos\":[]}"), 12.0, &send);
    CHECK(send.len == 1 && p.open.len == 1 && p.waiting.len == 1);
    CHECK(sv_find(string_sv(&send.items[0]), SV("\"g#t1\"")) > 0);
    lines_free(&send);
    // A query stopped before it went out is answered here as KataGo answers it, with its turn (here: its moves), and nothing is sent.
    remote_pacer_query(&p, SV("{\"id\":\"stop\",\"action\":\"terminate\",\"terminateId\":\"g#t2\"}"), 12.5, &send, &print);
    CHECK(send.len == 0 && print.len == 1 && p.waiting.len == 0);
    CHECK_SV(string_sv(&print.items[0]), SV("{\"id\":\"g#t2\",\"isDuringSearch\":false,\"noResults\":true,\"turnNumber\":2}"));
    lines_free(&print);
    // A stop for the one at the server goes on; a stop for one that is nowhere does not.
    remote_pacer_query(&p, SV("{\"id\":\"stop\",\"action\":\"terminate\",\"terminateId\":\"g#t1\"}"), 13.0, &send, &print);
    CHECK(send.len == 1 && print.len == 0 && p.open.len == 1 && p.open.items[0].stopped);
    lines_free(&send);
    remote_pacer_query(&p, SV("{\"id\":\"stop\",\"action\":\"terminate\",\"terminateId\":\"g#t0\"}"), 13.0, &send, &print);
    CHECK(send.len == 0 && print.len == 0);
    // An error is an answer too. A question (the version) goes at once, whatever is open.
    remote_pacer_query(&p, SV("{\"id\":\"n1\",\"moves\":[]}"), 13.5, &send, &print);
    remote_pacer_query(&p, SV("{\"id\":\"v\",\"action\":\"query_version\"}"), 13.5, &send, &print);
    CHECK(send.len == 1 && sv_find(string_sv(&send.items[0]), SV("query_version")) > 0);
    lines_free(&send);
    remote_pacer_answer(&p, SV("{\"id\":\"g#t1\",\"error\":\"bad query\"}"), 14.0, &send);
    CHECK(send.len == 1 && sv_find(string_sv(&send.items[0]), SV("\"n1\"")) > 0 && p.open.len == 1);
    lines_free(&send);

    // A server that never answers: the query is given up with an error, and the next goes.
    remote_pacer_query(&p, SV("{\"id\":\"n2\",\"moves\":[]}"), 15.0, &send, &print);
    remote_pacer_tick(&p, 14.0 + REMOTE_PACER_WAIT - 1.0, &send, &print);
    CHECK(send.len == 0 && print.len == 0);
    remote_pacer_tick(&p, 14.0 + REMOTE_PACER_WAIT + 1.0, &send, &print);
    CHECK(print.len == 1 && send.len == 1 && p.open.len == 1 && p.waiting.len == 0);
    CHECK_SV(string_sv(&print.items[0]), SV("{\"id\":\"n1\",\"error\":\"the remote KataGo did not answer\"}"));
    lines_free(&send), lines_free(&print);
    // One that was asked to stop and is not heard of: ten seconds, then "noResults" (reports during its search do not hold it).
    f64 t = 14.0 + REMOTE_PACER_WAIT + 1.0;
    remote_pacer_query(&p, SV("{\"id\":\"x\",\"action\":\"terminate_all\"}"), t + 5.0, &send, &print);
    CHECK(send.len == 1 && p.open.items[0].stopped);
    lines_free(&send);
    remote_pacer_answer(&p, SV("{\"id\":\"n2\",\"isDuringSearch\":true}"), t + 9.0, &send);
    remote_pacer_tick(&p, t + 5.0 + REMOTE_PACER_STOP_WAIT - 0.5, &send, &print);
    CHECK(print.len == 0 && p.open.len == 1);
    remote_pacer_tick(&p, t + 5.0 + REMOTE_PACER_STOP_WAIT + 0.5, &send, &print);
    CHECK(print.len == 1 && p.open.len == 0 && send.len == 0);
    CHECK_SV(string_sv(&print.items[0]), SV("{\"id\":\"n2\",\"isDuringSearch\":false,\"noResults\":true,\"turnNumber\":0}"));
    lines_free(&print);
    remote_pacer_free(&p);

    // Three at a time, for a server that takes them.
    remote_pacer_init(&p, 3);
    for (i32 i = 0; i < 5; ++i) {
        String q = string_format("{\"id\":\"q%d\",\"moves\":[]}", i);
        remote_pacer_query(&p, string_sv(&q), 1.0, &send, &print);
        string_free(&q);
    }
    CHECK(send.len == 3 && p.open.len == 3 && p.waiting.len == 2);
    lines_free(&send);
    remote_pacer_answer(&p, SV("{\"id\":\"q1\",\"isDuringSearch\":false}"), 2.0, &send);   // (answers come in any order)
    CHECK(send.len == 1 && sv_find(string_sv(&send.items[0]), SV("\"q3\"")) > 0 && p.open.len == 3);
    lines_free(&send);
    remote_pacer_free(&p);
    remote_pacer_init(&p, 0);
    CHECK(p.limit == 1);
    remote_pacer_free(&p);
    vec_free(&send);
    vec_free(&print);
}

// In the place of `katago analysis`: a query for a whole game goes out as one a turn, and the answers come back as KataGo's.
static void test_remote_split_join(void) {
    StringVec out = { 0 };
    CHECK(katago_remote_split_query(SV("{\"id\":\"g1.e\",\"moves\":[[\"B\",\"Q16\"],[\"W\",\"D4\"]],\"rules\":\"chinese\",\"komi\":7.5,"
                                       "\"boardXSize\":19,\"boardYSize\":19,\"analyzeTurns\":[0,2,1],\"maxVisits\":100,\"includeOwnership\":true,"
                                       "\"overrideSettings\":{\"ignorePreRootHistory\":false,\"reportAnalysisWinratesAs\":\"SIDETOMOVE\"}}"), &out));
    CHECK(out.len == 3);
    if (out.len == 3) {
        CHECK_SV(string_sv(&out.items[0]), SV("{\"id\":\"g1.e#t0\",\"moves\":[],\"rules\":\"chinese\",\"komi\":7.5,\"boardXSize\":19,\"boardYSize\":19,"
                                              "\"maxVisits\":100,\"includeOwnership\":true,"
                                              "\"overrideSettings\":{\"reportAnalysisWinratesAs\":\"BLACK\",\"ignorePreRootHistory\":false}}"));
        CHECK(sv_find(string_sv(&out.items[1]), SV("{\"id\":\"g1.e#t2\",\"moves\":[[\"B\",\"Q16\"],[\"W\",\"D4\"]],")) == 0);
        CHECK(sv_find(string_sv(&out.items[2]), SV("{\"id\":\"g1.e#t1\",\"moves\":[[\"B\",\"Q16\"]],")) == 0);
        CHECK(sv_find(string_sv(&out.items[2]), SV("analyzeTurns")) < 0);
    }
    lines_free(&out);
    // No turns named: the query once, with Black's view. A request to stop: as it is. Not an object: refused.
    CHECK(katago_remote_split_query(SV("{\"id\":\"one\",\"moves\":[],\"maxVisits\":1}"), &out) && out.len == 1);
    if (out.len == 1) CHECK_SV(string_sv(&out.items[0]), SV("{\"id\":\"one\",\"moves\":[],\"maxVisits\":1,\"overrideSettings\":{\"reportAnalysisWinratesAs\":\"BLACK\"}}"));
    lines_free(&out);
    CHECK(katago_remote_split_query(SV("{\"id\":\"s\",\"action\":\"terminate\",\"terminateId\":\"g1.e\"}"), &out) && out.len == 1);
    if (out.len == 1) CHECK_SV(string_sv(&out.items[0]), SV("{\"id\":\"s\",\"action\":\"terminate\",\"terminateId\":\"g1.e\"}"));
    lines_free(&out);
    CHECK(!katago_remote_split_query(SV("[1,2]"), &out) && !katago_remote_split_query(SV("nonsense"), &out) && out.len == 0);
    vec_free(&out);

    String line = { 0 };
    RemoteAnswer info;
    // The search of a position: the query's own id and the turn; the server's own fields are left out.
    CHECK(katago_remote_join_answer(SV("{\"id\":\"g1.e#t2\",\"isDuringSearch\":false,\"turnNumber\":2,\"moveInfos\":[],\"ownership\":[0.5],\"_elapsed_ms\":41}"), &line, &info));
    CHECK_SV(string_sv(&line), SV("{\"id\":\"g1.e\",\"turnNumber\":2,\"isDuringSearch\":false,\"moveInfos\":[],\"ownership\":[0.5]}"));
    CHECK(info.answered && info.search && !info.profile);
    // A human profile's answer; a report during a search is not the answer.
    CHECK(katago_remote_join_answer(SV("{\"id\":\"g1.h3#t7\",\"isDuringSearch\":false,\"turnNumber\":0,\"policy\":[0.1],\"humanPolicy\":[0.2]}"), &line, &info));
    CHECK_SV(string_sv(&line), SV("{\"id\":\"g1.h3\",\"turnNumber\":7,\"isDuringSearch\":false,\"policy\":[0.1],\"humanPolicy\":[0.2]}"));
    CHECK(info.answered && !info.search && info.profile);
    CHECK(katago_remote_join_answer(SV("{\"id\":\"g1.e#t2\",\"isDuringSearch\":true,\"turnNumber\":2,\"moveInfos\":[]}"), &line, &info) && !info.answered);
    // The answer given here for a query that was stopped before it went out.
    CHECK(katago_remote_join_answer(SV("{\"id\":\"g1.e#t5\",\"isDuringSearch\":false,\"noResults\":true,\"turnNumber\":5}"), &line, &info));
    CHECK_SV(string_sv(&line), SV("{\"id\":\"g1.e\",\"turnNumber\":5,\"isDuringSearch\":false,\"noResults\":true}"));
    // An id without the mark is left alone.
    CHECK(katago_remote_join_answer(SV("{\"id\":\"one\",\"isDuringSearch\":false,\"turnNumber\":0}"), &line, &info));
    CHECK_SV(string_sv(&line), SV("{\"id\":\"one\",\"isDuringSearch\":false,\"turnNumber\":0}"));
    CHECK(!katago_remote_join_answer(SV("nonsense"), &line, &info));
    string_free(&line);
}

// A secret field's text never reaches the clipboard.
typedef struct Clip {
    String text;
    i32 sets;
} Clip;
static isize clip_vertical(void *user, const TextEdit *e, i32 direction) {
    UNUSED(user), UNUSED(direction);
    return e->caret;
}
static void clip_bounds(void *user, const TextEdit *e, isize caret, isize *start, isize *end) {
    UNUSED(user), UNUSED(caret);
    *start = 0, *end = e->text.len;
}
static void clip_set(void *user, StringView text) {
    Clip *c = user;
    string_free(&c->text);
    c->text = string_from(text);
    c->sets++;
}
static StringView clip_get(void *user) { return string_sv(&((Clip *)user)->text); }

// One query out at a time: the next goes out when the one before is answered, the newest wins, a move
// goes before a score before the analysis, and a query nobody answers is given up.
static void test_one_at_a_time(void) {
    KataGoJsonWire w = { 0 };
    CHECK(katago_json_wire_next(&w) == KATAGO_JSON_NONE);   // nothing wanted
    w.want[KATAGO_JSON_ANALYSIS] = true;
    CHECK(katago_json_wire_next(&w) == KATAGO_JSON_ANALYSIS);
    katago_json_wire_sent(&w, KATAGO_JSON_ANALYSIS, 100.0);
    CHECK(sv_eq(sv(w.id), SV("a1")) && w.out == KATAGO_JSON_ANALYSIS && !w.want[KATAGO_JSON_ANALYSIS] && !w.stale);
    // The user walks on three times while it is out: nothing is sent, the search is asked to stop once.
    w.want[KATAGO_JSON_ANALYSIS] = true;
    CHECK(katago_json_wire_next(&w) == KATAGO_JSON_NONE);
    CHECK(katago_json_wire_drop(&w, 101.0));
    CHECK(!katago_json_wire_drop(&w, 102.0) && !katago_json_wire_drop(&w, 103.0));
    CHECK(w.stale && katago_json_wire_next(&w) == KATAGO_JSON_NONE);
    // An answer during the search does not free it; the last one does, and one query (the newest position) follows.
    katago_json_wire_answered(&w, false, 103.5);
    CHECK(w.out == KATAGO_JSON_ANALYSIS && katago_json_wire_next(&w) == KATAGO_JSON_NONE);
    katago_json_wire_answered(&w, true, 104.0);
    CHECK(w.out == KATAGO_JSON_NONE && !w.stale && !w.id[0]);
    CHECK(katago_json_wire_next(&w) == KATAGO_JSON_ANALYSIS);
    katago_json_wire_sent(&w, KATAGO_JSON_ANALYSIS, 104.0);
    CHECK(sv_eq(sv(w.id), SV("a2")) && katago_json_wire_next(&w) == KATAGO_JSON_NONE);
    katago_json_wire_answered(&w, true, 105.0);
    CHECK(katago_json_wire_next(&w) == KATAGO_JSON_NONE);   // answered, and nothing else was asked for

    // A move before a score before the analysis.
    w.want[KATAGO_JSON_ANALYSIS] = w.want[KATAGO_JSON_SCORE] = w.want[KATAGO_JSON_MOVE] = true;
    CHECK(katago_json_wire_next(&w) == KATAGO_JSON_MOVE);
    katago_json_wire_sent(&w, KATAGO_JSON_MOVE, 110.0);
    CHECK(sv_eq(sv(w.id), SV("m3")));
    katago_json_wire_answered(&w, true, 111.0);
    CHECK(katago_json_wire_next(&w) == KATAGO_JSON_SCORE);
    katago_json_wire_sent(&w, KATAGO_JSON_SCORE, 111.0);
    CHECK(sv_eq(sv(w.id), SV("s4")));
    katago_json_wire_answered(&w, true, 112.0);
    CHECK(katago_json_wire_next(&w) == KATAGO_JSON_ANALYSIS);

    // No answer: a wanted query is waited for 330 s, a dropped one 15 s from when it was dropped.
    katago_json_wire_sent(&w, KATAGO_JSON_ANALYSIS, 200.0);
    CHECK(!katago_json_wire_overdue(&w, 529.0) && katago_json_wire_overdue(&w, 531.0));
    CHECK(katago_json_wire_drop(&w, 250.0));
    CHECK(!katago_json_wire_overdue(&w, 264.0) && katago_json_wire_overdue(&w, 266.0));
    katago_json_wire_answered(&w, true, 266.0);
    CHECK(!katago_json_wire_overdue(&w, 999.0));   // nothing is out
    CHECK(!katago_json_wire_drop(&w, 999.0));
}

static void test_masked_edit(void) {
    Clip clip = { 0 };
    TextEditHost host = { &clip, clip_vertical, clip_bounds, clip_set, clip_get };
    TextEdit e = { .masked = true };
    text_edit_set(&e, SV("wss://example.org/ws/katago/key"));
    TextKeys k = { .select_all = true, .ctrl = true, .copy = true };
    text_edit_apply_keys(&e, &k, &host);
    CHECK(text_edit_has_selection(&e) && clip.sets == 0);
    k = (TextKeys){ .ctrl = true, .cut = true };
    CHECK_EQ(text_edit_apply_keys(&e, &k, &host), TEXT_INPUT_NONE);
    CHECK(clip.sets == 0 && e.text.len == 31);
    // pasting into it works, and so does copying once it is revealed
    clip_set(&clip, SV("wss://other/k2"));
    k = (TextKeys){ .ctrl = true, .paste = true };
    CHECK_EQ(text_edit_apply_keys(&e, &k, &host), TEXT_INPUT_CHANGED);
    CHECK_SV(string_sv(&e.text), SV("wss://other/k2"));
    e.masked = false;
    k = (TextKeys){ .select_all = true, .ctrl = true, .copy = true };
    text_edit_apply_keys(&e, &k, &host);
    CHECK(clip.sets == 2);
    text_edit_free(&e);
    string_free(&clip.text);
}

void register_remote_tests(void) {
    test_register("remote/ws_url", test_ws_url);
    test_register("remote/ws_handshake", test_ws_handshake);
    test_register("remote/ws_frames", test_ws_frames);
    test_register("remote/engine_query", test_json_engine_query);
    test_register("remote/engine_answer", test_json_engine_answer);
    test_register("remote/game_query", test_remote_game_query);
    test_register("remote/one_at_a_time", test_one_at_a_time);
    test_register("remote/pacer", test_remote_pacer);
    test_register("remote/split_join", test_remote_split_join);
    test_register("remote/masked_edit", test_masked_edit);
}
