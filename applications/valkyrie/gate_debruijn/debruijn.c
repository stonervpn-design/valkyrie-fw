#include "debruijn.h"

#include <limits.h>

/* Context for the recursive FKM generator. */
typedef struct {
    uint8_t* out; /* output symbol buffer */
    size_t pos; /* next write index */
    size_t cap; /* capacity of out */
    uint8_t a[DEBRUIJN_MAX_N + 1]; /* working register, indices 1..n */
    uint8_t k;
    uint8_t n;
    bool overflow; /* set if we ever tried to write past cap */
} DebruijnCtx;

static bool debruijn_params_ok(uint8_t k, uint8_t n) {
    return (k >= DEBRUIJN_MIN_K) && (k <= DEBRUIJN_MAX_K) && (n >= DEBRUIJN_MIN_N) &&
           (n <= DEBRUIJN_MAX_N);
}

size_t debruijn_core_len(uint8_t k, uint8_t n) {
    if(!debruijn_params_ok(k, n)) return 0;
    size_t len = 1;
    for(uint8_t i = 0; i < n; i++) {
        /* overflow-safe len *= k */
        if(len > (SIZE_MAX / k)) return 0;
        len *= k;
    }
    return len;
}

size_t debruijn_unrolled_len(uint8_t k, uint8_t n) {
    size_t core = debruijn_core_len(k, n);
    if(core == 0) return 0;
    if(core > (SIZE_MAX - (size_t)(n - 1))) return 0;
    return core + (size_t)(n - 1);
}

static void debruijn_emit(DebruijnCtx* ctx, uint8_t symbol) {
    if(ctx->pos >= ctx->cap) {
        ctx->overflow = true;
        return;
    }
    ctx->out[ctx->pos++] = symbol;
}

/* Fredricksen–Kessler–Maiorana: concatenate Lyndon words whose length divides n,
 * in lexicographic order, to form B(k, n). Recursion depth is n. */
static void debruijn_db(DebruijnCtx* ctx, uint8_t t, uint8_t p) {
    if(t > ctx->n) {
        if(ctx->n % p == 0) {
            for(uint8_t i = 1; i <= p; i++) debruijn_emit(ctx, ctx->a[i]);
        }
        return;
    }
    ctx->a[t] = ctx->a[t - p];
    debruijn_db(ctx, (uint8_t)(t + 1), p);
    for(uint8_t j = (uint8_t)(ctx->a[t - p] + 1); j < ctx->k; j++) {
        ctx->a[t] = j;
        debruijn_db(ctx, (uint8_t)(t + 1), t);
    }
}

size_t debruijn_generate(uint8_t k, uint8_t n, bool unroll, uint8_t* out, size_t out_cap) {
    if(!debruijn_params_ok(k, n) || out == NULL) return 0;

    size_t need = unroll ? debruijn_unrolled_len(k, n) : debruijn_core_len(k, n);
    if(need == 0 || out_cap < need) return 0;

    DebruijnCtx ctx = {
        .out = out,
        .pos = 0,
        .cap = out_cap,
        .k = k,
        .n = n,
        .overflow = false,
    };
    for(uint8_t i = 0; i <= n; i++) ctx.a[i] = 0;

    debruijn_db(&ctx, 1, 1);

    /* Core sequence now in out[0..pos). It should equal k^n. */
    size_t core = ctx.pos;

    if(unroll) {
        /* Append the first (n-1) symbols to present every cyclic window when
         * transmitted linearly. */
        for(uint8_t i = 0; i < (uint8_t)(n - 1); i++) {
            debruijn_emit(&ctx, out[i]);
        }
    }

    if(ctx.overflow) return 0;
    (void)core;
    return ctx.pos;
}
