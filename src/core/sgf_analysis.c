#include "core/sgf_analysis.h"

#include "base/codec.h"
#include "base/json.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static StringView next_token(StringView *rest) {
    StringView s = sv_trim_left(*rest);
    isize n = 0;
    while (n < s.len && s.data[n] != ' ' && s.data[n] != '\t' && s.data[n] != '\n' && s.data[n] != '\r') ++n;
    *rest = sv_drop(s, n);
    return sv_take(s, n);
}

// "500", "1.2k", "3m" -> visits.
static i32 parse_visits(StringView s) {
    f64 scale = 1;
    if (s.len && (s.data[s.len - 1] == 'k' || s.data[s.len - 1] == 'K')) scale = 1e3, s.len--;
    else if (s.len && (s.data[s.len - 1] == 'm' || s.data[s.len - 1] == 'M')) scale = 1e6, s.len--;
    f64 v = 0;
    return sv_parse_f64(s, &v) ? (i32)llround(v * scale) : 0;
}

bool lz_parse(StringView text, Stone to_play, i32 w, i32 h, NodeEval *out) {
    *out = (NodeEval){ 0 };
    isize nl = sv_find_char(text, '\n');
    StringView line1 = nl >= 0 ? sv_take(text, nl) : text, line2 = nl >= 0 ? sv_drop(text, nl + 1) : SV("");
    StringView rest = line1;
    next_token(&rest);   // engine name
    f64 mover = 0, score = 0;
    if (!sv_parse_f64(next_token(&rest), &mover)) return false;
    out->visits = parse_visits(next_token(&rest));
    StringView score_tok = next_token(&rest);
    bool has_score = score_tok.len && sv_parse_f64(score_tok, &score);
    f64 stm = 1.0 - mover / 100.0;   // side to move at this node
    out->black_winrate = (f32)(to_play == STONE_WHITE ? 1.0 - stm : stm);
    out->black_score = has_score ? (f32)(to_play == STONE_WHITE ? -score : score) : 0.0f;
    out->no_score = !has_score;   // Leela Zero data has no score
    // Best moves, in order: every "move X" token.
    rest = line2;
    bool have_move = false;
    for (StringView tok = next_token(&rest); tok.len; tok = next_token(&rest)) {
        if (sv_eq(tok, SV("move"))) {
            Point p;
            have_move = out->top_count < NODE_EVAL_TOP && point_from_gtp(next_token(&rest), w, h, &p);
            if (have_move) out->top[out->top_count++] = p;
        } else if (sv_eq(tok, SV("visits")) && have_move && out->visits > 0) {   // share of the search
            out->top_share[out->top_count - 1] = (f32)CLAMP((f64)parse_visits(next_token(&rest)) / out->visits, 0.0, 1.0);
        }
    }
    out->valid = out->visits > 0;
    return out->valid;
}

bool kt_parse(const StringView *values, i32 count, i32 w, i32 h, NodeEval *out) {
    *out = (NodeEval){ 0 };
    if (count < 3) return false;
    String b64 = { 0 }, raw = { 0 };
    bool ok = base64_decode(values[2], &b64) && gzip_decompress(string_sv(&b64), &raw);
    JsonDoc doc = { 0 };
    if (ok) ok = json_parse(string_sv(&raw), &doc, NULL);
    if (ok) {
        JsonValue root = json_get(json_root(&doc), "root");
        ok = json_is_object(root);
        if (ok) {
            out->black_winrate = (f32)json_number(json_get(root, "winrate"), 0.5);
            out->black_score = (f32)json_number(json_get(root, "scoreLead"), 0.0);
            out->visits = (i32)json_int(json_get(root, "visits"), 0);
            // Top moves by "order".
            JsonValue moves = json_get(json_root(&doc), "moves");
            for (i32 rank = 0; rank < NODE_EVAL_TOP; ++rank) {
                JsonObjectIter it;
                json_object_iter_init(moves, &it);
                StringView key;
                JsonValue m;
                while (json_object_iter_next(&it, &key, &m)) {
                    if (json_int(json_get(m, "order"), -1) != rank) continue;
                    Point p;
                    if (point_from_gtp(json_string(json_get(m, "move"), key), w, h, &p)) {
                        f64 visits = json_number(json_get(m, "visits"), 0);
                        out->top_share[out->top_count] = out->visits > 0 ? (f32)CLAMP(visits / out->visits, 0.0, 1.0) : 0.0f;
                        out->top[out->top_count++] = p;
                    }
                    break;
                }
            }
            out->valid = true;
        }
        json_free(&doc);
    }
    string_free(&b64);
    string_free(&raw);
    return ok && out->valid;
}
