// SPDX-License-Identifier: BSD-2-Clause-Patent
// Gate C real shared-source host unit test for unixnu-corefp-helper Bionic->Darwin ABI shim
// (specifically locking x18-safe qsort required by Android Apple Music 7.1.0+ libFPDIFor3P.so).

#undef NDEBUG
#include "bionic_shim.h"
#include "x18_trampoline.h"

#include <assert.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    void *qsort_tramp;
    void *base;
    size_t nmemb;
    size_t size;
    void *compar;
    uint64_t guest_x18_before;
    uint64_t guest_x18_after;
} guest_qsort_ctx_t;

// Globals accessed from pure-assembly guest comparator stubs (no ASan instrumentation while x18 is guest-owned).
uint64_t g_corefp_test_compar_calls = 0;
uint64_t g_corefp_test_expected_darwin_x18 = 0;
uint64_t g_corefp_test_nested_x18_mismatches = 0;
uint64_t g_corefp_test_guest_x18_mismatches = 0;
void *g_corefp_test_observe_tramp = NULL;

// Pure Linux-AArch64-style assembly stubs (no Darwin C / ASan code executes while x18 is clobbered):
//   1. guest_invoke_qsort_entry(uint64_t ctx_addr, uint64_t unused):
//      Treats x18 strictly as caller-saved scratch (NEVER restores Darwin's x18 itself so outer
//      corefp_x18_call8 restoration is genuinely tested), sets x18 = ctx->guest_x18_before, calls
//      ctx->qsort_tramp(base, nmemb, size, compar), records post-call x18 into ctx->guest_x18_after,
//      and returns with x18 still clobbered.
//   2. guest_int32_compar_asm(const void *a, const void *b):
//      Increments g_corefp_test_compar_calls, clobbers x18 = 0xbadc0ffee0ddf00d, calls nested
//      Bionic shim g_corefp_test_observe_tramp(), verifies x0 == g_corefp_test_expected_darwin_x18
//      AND x18 == 0xbadc0ffee0ddf00d on every comparison (counting any mismatch), clobbers
//      x18 = 0xcafebabefeedface, and deliberately pollutes upper 32 bits x0[63:32] with the
//      OPPOSITE sign bit of w0 (0xdead000000000000 when w0 >= 0; 0x7fff000000000000 when w0 < 0)
//      to test AAPCS64 32-bit int return truncation in corefp_sift_down.
//   3. guest_unaligned_513_compar_asm(const void *a, const void *b):
//      Clobbers x18 = 0x1122334455667788 and compares big-endian 16-bit prefix at bytes [0..1].
__asm__(
    ".text\n"
    ".p2align 2\n"
    "_guest_invoke_qsort_entry:\n"
    "    stp x29, x30, [sp, #-32]!\n"
    "    str x19, [sp, #16]\n"
    "    mov x29, sp\n"
    "    mov x19, x0\n"
    "    ldr x18, [x19, #40]\n"
    "    ldr x8,  [x19, #0]\n"
    "    ldr x0,  [x19, #8]\n"
    "    ldr x1,  [x19, #16]\n"
    "    ldr x2,  [x19, #24]\n"
    "    ldr x3,  [x19, #32]\n"
    "    blr x8\n"
    "    str x18, [x19, #48]\n"
    "    movz x18, #0xbeef\n"
    "    movk x18, #0xdead, lsl #16\n"
    "    mov x0, #0\n"
    "    ldr x19, [sp, #16]\n"
    "    ldp x29, x30, [sp], #32\n"
    "    ret\n"
    "\n"
    ".p2align 2\n"
    "_guest_int32_compar_asm:\n"
    "    stp x29, x30, [sp, #-48]!\n"
    "    stp x19, x20, [sp, #16]\n"
    "    str x21, [sp, #32]\n"
    "    mov x29, sp\n"
    "    ldr w19, [x0]\n"
    "    ldr w20, [x1]\n"
    "    adrp x9, _g_corefp_test_compar_calls@PAGE\n"
    "    ldr  x10, [x9, _g_corefp_test_compar_calls@PAGEOFF]\n"
    "    add  x10, x10, #1\n"
    "    str  x10, [x9, _g_corefp_test_compar_calls@PAGEOFF]\n"
    "    movz x21, #0xf00d\n"
    "    movk x21, #0xe0dd, lsl #16\n"
    "    movk x21, #0xc0ff, lsl #32\n"
    "    movk x21, #0xbadc, lsl #48\n"
    "    mov  x18, x21\n"
    "    adrp x9, _g_corefp_test_observe_tramp@PAGE\n"
    "    ldr  x8, [x9, _g_corefp_test_observe_tramp@PAGEOFF]\n"
    "    cbz  x8, 2f\n"
    "    blr  x8\n"
    "    adrp x9, _g_corefp_test_expected_darwin_x18@PAGE\n"
    "    ldr  x10, [x9, _g_corefp_test_expected_darwin_x18@PAGEOFF]\n"
    "    cmp  x0, x10\n"
    "    b.eq 1f\n"
    "    adrp x9, _g_corefp_test_nested_x18_mismatches@PAGE\n"
    "    ldr  x11, [x9, _g_corefp_test_nested_x18_mismatches@PAGEOFF]\n"
    "    add  x11, x11, #1\n"
    "    str  x11, [x9, _g_corefp_test_nested_x18_mismatches@PAGEOFF]\n"
    "1:\n"
    "    cmp  x18, x21\n"
    "    b.eq 2f\n"
    "    adrp x9, _g_corefp_test_guest_x18_mismatches@PAGE\n"
    "    ldr  x11, [x9, _g_corefp_test_guest_x18_mismatches@PAGEOFF]\n"
    "    add  x11, x11, #1\n"
    "    str  x11, [x9, _g_corefp_test_guest_x18_mismatches@PAGEOFF]\n"
    "2:\n"
    "    movz x18, #0xface\n"
    "    movk x18, #0xfeed, lsl #16\n"
    "    movk x18, #0xbabe, lsl #32\n"
    "    movk x18, #0xcafe, lsl #48\n"
    "    cmp  w19, w20\n"
    "    cset w0, gt\n"
    "    cset w1, lt\n"
    "    sub  w0, w0, w1\n"
    "    and  x0, x0, #0xffffffff\n"
    "    tbnz w0, #31, 3f\n"
    "    movk x0, #0xdead, lsl #48\n"
    "    b    4f\n"
    "3:\n"
    "    movk x0, #0x7fff, lsl #48\n"
    "4:\n"
    "    ldr x21, [sp, #32]\n"
    "    ldp x19, x20, [sp, #16]\n"
    "    ldp x29, x30, [sp], #48\n"
    "    ret\n"
    "\n"
    ".p2align 2\n"
    "_guest_unaligned_513_compar_asm:\n"
    "    movz x18, #0x7788\n"
    "    movk x18, #0x5566, lsl #16\n"
    "    movk x18, #0x3344, lsl #32\n"
    "    movk x18, #0x1122, lsl #48\n"
    "    ldrb w2, [x0, #0]\n"
    "    ldrb w3, [x0, #1]\n"
    "    orr  w2, w3, w2, lsl #8\n"
    "    ldrb w4, [x1, #0]\n"
    "    ldrb w5, [x1, #1]\n"
    "    orr  w4, w5, w4, lsl #8\n"
    "    cmp  w2, w4\n"
    "    cset w0, hi\n"
    "    cset w1, lo\n"
    "    sub  w0, w0, w1\n"
    "    ret\n"
);

extern uint64_t guest_invoke_qsort_entry(uint64_t ctx_addr, uint64_t unused);
extern int guest_int32_compar_asm(const void *a, const void *b);
extern int guest_unaligned_513_compar_asm(const void *a, const void *b);

typedef struct {
    uint8_t key_hi;
    uint8_t key_lo;
    uint8_t payload[511]; // total 513 bytes (unaligned, > 256 B)
} unaligned_513_t;

_Static_assert(sizeof(guest_qsort_ctx_t) == 56, "guest_qsort_ctx_t size mismatch with asm offsets");

static void run_guest_qsort(void *qsort_tramp, void *base, size_t nmemb, size_t size, void *compar) {
    const uint64_t darwin_sentinel = 0x18181818a5a55a5aULL;
    const uint64_t guest_sentinel = 0x7766554433221100ULL;
    g_corefp_test_expected_darwin_x18 = darwin_sentinel;
    uint64_t darwin_after = 0;
    guest_qsort_ctx_t ctx = {
        .qsort_tramp = qsort_tramp,
        .base = base,
        .nmemb = nmemb,
        .size = size,
        .compar = compar,
        .guest_x18_before = guest_sentinel,
        .guest_x18_after = 0,
    };
    (void)corefp_x18_call_with_sentinel(
        (void *)(uintptr_t)guest_invoke_qsort_entry,
        (uint64_t)(uintptr_t)&ctx,
        0,
        darwin_sentinel,
        &darwin_after
    );
    assert(darwin_after == darwin_sentinel);
    assert(ctx.guest_x18_after == guest_sentinel);
}

static void test_qsort_resolution_and_x18_safety(void) {
    corefp_bionic_init();

    void *qsort_tramp = corefp_bionic_resolve_symbol("qsort", NULL);
    if (!qsort_tramp) {
        fprintf(stderr, "FAIL: corefp_bionic_resolve_symbol(\"qsort\") returned NULL\n");
        exit(1);
    }
    g_corefp_test_observe_tramp = corefp_bionic_resolve_symbol("unixnu_test_observe_x18", NULL);
    assert(g_corefp_test_observe_tramp != NULL);

    // 1. Boundary & negative/overflow guards (must never dereference or invoke comparator)
    int32_t dummy[2] = { 9, 1 };
    g_corefp_test_compar_calls = 0;
    g_corefp_test_nested_x18_mismatches = 0;
    g_corefp_test_guest_x18_mismatches = 0;
    run_guest_qsort(qsort_tramp, NULL, 4, sizeof(int32_t), (void *)(uintptr_t)guest_int32_compar_asm);
    run_guest_qsort(qsort_tramp, dummy, 4, sizeof(int32_t), NULL);
    run_guest_qsort(qsort_tramp, dummy, 0, sizeof(int32_t), (void *)(uintptr_t)guest_int32_compar_asm);
    run_guest_qsort(qsort_tramp, dummy, 1, sizeof(int32_t), (void *)(uintptr_t)guest_int32_compar_asm);
    run_guest_qsort(qsort_tramp, dummy, 2, 0, (void *)(uintptr_t)guest_int32_compar_asm);
    run_guest_qsort(qsort_tramp, dummy, (SIZE_MAX / 8u) + 2u, 8u, (void *)(uintptr_t)guest_int32_compar_asm);
    assert(g_corefp_test_compar_calls == 0);
    assert(dummy[0] == 9 && dummy[1] == 1);

    // 1b. Minimal sortable boundary nmemb = 2 (unsorted, already-sorted, equal)
    run_guest_qsort(qsort_tramp, dummy, 2, sizeof(int32_t), (void *)(uintptr_t)guest_int32_compar_asm);
    assert(dummy[0] == 1 && dummy[1] == 9);
    run_guest_qsort(qsort_tramp, dummy, 2, sizeof(int32_t), (void *)(uintptr_t)guest_int32_compar_asm);
    assert(dummy[0] == 1 && dummy[1] == 9);
    int32_t pair_eq[2] = { 5, 5 };
    run_guest_qsort(qsort_tramp, pair_eq, 2, sizeof(int32_t), (void *)(uintptr_t)guest_int32_compar_asm);
    assert(pair_eq[0] == 5 && pair_eq[1] == 5);
    assert(g_corefp_test_nested_x18_mismatches == 0);
    assert(g_corefp_test_guest_x18_mismatches == 0);

    // 2. Pseudo-random N=257 int32_t array with duplicates, signed extremes, dirty x0[63:32], & nested x18 checks
    enum { kCount = 257 };
    int32_t arr[kCount];
    uint64_t sum_before = 0;
    uint64_t xor_before = 0;
    uint32_t lcg = 0x2515c0deu;
    for (size_t i = 0; i < kCount; ++i) {
        lcg = lcg * 1664525u + 1013904223u;
        if (i == 0) arr[i] = INT32_MAX;
        else if (i == 1) arr[i] = INT32_MIN;
        else if (i % 7 == 0) arr[i] = -42;
        else arr[i] = (int32_t)(lcg >> 16) - 16384;
        sum_before += (uint64_t)(uint32_t)arr[i];
        xor_before ^= (uint64_t)(uint32_t)arr[i];
    }

    g_corefp_test_compar_calls = 0;
    g_corefp_test_nested_x18_mismatches = 0;
    g_corefp_test_guest_x18_mismatches = 0;
    run_guest_qsort(qsort_tramp, arr, kCount, sizeof(int32_t), (void *)(uintptr_t)guest_int32_compar_asm);
    assert(g_corefp_test_compar_calls > 0);
    assert(g_corefp_test_nested_x18_mismatches == 0);
    assert(g_corefp_test_guest_x18_mismatches == 0);

    uint64_t sum_after = 0;
    uint64_t xor_after = 0;
    for (size_t i = 0; i < kCount; ++i) {
        if (i > 0) assert(arr[i - 1] <= arr[i]);
        sum_after += (uint64_t)(uint32_t)arr[i];
        xor_after ^= (uint64_t)(uint32_t)arr[i];
    }
    assert(arr[0] == INT32_MIN);
    assert(arr[kCount - 1] == INT32_MAX);
    assert(sum_before == sum_after && xor_before == xor_after);

    // 3. Already-sorted & all-equal idempotence
    run_guest_qsort(qsort_tramp, arr, kCount, sizeof(int32_t), (void *)(uintptr_t)guest_int32_compar_asm);
    for (size_t i = 1; i < kCount; ++i) {
        assert(arr[i - 1] <= arr[i]);
    }
    int32_t same[19];
    for (size_t i = 0; i < 19; ++i) same[i] = 777;
    run_guest_qsort(qsort_tramp, same, 19, sizeof(int32_t), (void *)(uintptr_t)guest_int32_compar_asm);
    for (size_t i = 0; i < 19; ++i) assert(same[i] == 777);
    assert(g_corefp_test_nested_x18_mismatches == 0);
    assert(g_corefp_test_guest_x18_mismatches == 0);

    // 4. Unaligned large element size (513 bytes) verifying full payload integrity
    enum { kBigCount = 37 };
    unaligned_513_t big[kBigCount];
    for (size_t i = 0; i < kBigCount; ++i) {
        uint16_t key = (uint16_t)((kBigCount - 1u - i) * 3u);
        big[i].key_hi = (uint8_t)(key >> 8);
        big[i].key_lo = (uint8_t)(key & 0xffu);
        memset(big[i].payload, (int)(0xa0u ^ (key & 0x7fu)), sizeof(big[i].payload));
    }
    run_guest_qsort(qsort_tramp, big, kBigCount, sizeof(unaligned_513_t), (void *)(uintptr_t)guest_unaligned_513_compar_asm);
    for (size_t i = 0; i < kBigCount; ++i) {
        uint16_t expect_key = (uint16_t)(i * 3u);
        uint16_t got_key = ((uint16_t)big[i].key_hi << 8) | big[i].key_lo;
        assert(got_key == expect_key);
        uint8_t expect_fill = (uint8_t)(0xa0u ^ (expect_key & 0x7fu));
        for (size_t b = 0; b < sizeof(big[i].payload); ++b) {
            assert(big[i].payload[b] == expect_fill);
        }
    }
}

int main(void) {
    test_qsort_resolution_and_x18_safety();
    printf("PASS: corefp_shim_host_test (qsort Bionic->Darwin x18 safety, nested callbacks, overflow & 513B payload OK)\n");
    return 0;
}
