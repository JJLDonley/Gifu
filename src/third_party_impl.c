// Single translation unit for header-only third-party libraries.
#define CLAY_IMPLEMENTATION
#include "clay.h"

// Raw-deflate decoder for zip extraction. raylib exports `sinflate` itself, so
// our copy is renamed to avoid duplicate symbols when both are linked.
#define sinflate gifu_sinflate
#define zsinflate gifu_zsinflate
#define SINFL_IMPLEMENTATION
#define SINFL_NO_SIMD
#include "sinfl.h"

// Raw-deflate encoder for the analysis kept in game files (base/codec.c gzip_compress). raylib
// exports `sdeflate` too: renamed as above. Its state is large (two 32k tables): on the heap.
#define sdeflate gifu_sdeflate_state
#define zsdeflate gifu_zsdeflate_state
#define sdefl_bound gifu_sdefl_bound
#define SDEFL_IMPLEMENTATION
#include "sdefl.h"
#include <stdlib.h>

int gifu_deflate_bound(int size) { return gifu_sdefl_bound(size); }

// Compresses `size` bytes into `out` (gifu_deflate_bound(size) bytes); the compressed size, or -1.
int gifu_deflate(void *out, const void *in, int size, int level) {
    struct sdefl *state = calloc(1, sizeof(struct sdefl));
    if (!state) return -1;
    int n = gifu_sdeflate_state(state, out, in, size, level);
    free(state);
    return n;
}

// Our own private copy of stb_truetype (raylib compiles its copy as static).
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"
