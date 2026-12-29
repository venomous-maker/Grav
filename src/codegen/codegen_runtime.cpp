// The runtime prelude: a small, dependency-light block of C emitted at the top of
// every generated program (string helpers, RTTI, call-stack tracing, exceptions).
#include "codegen/codegen.h"

namespace grav {

void CodeGen::emitPrelude() {
    typedefs_ += "/* Generated from Grav source by gravc. Do not edit. */\n";
    // Release builds compile the call-stack tracing away entirely.
    if (!trace_) typedefs_ += "#define GRAV_NO_TRACE 1\n";
    typedefs_ += R"C(#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <errno.h>
#include <math.h>
#include <setjmp.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/mman.h>

#ifdef __TINYC__
/* TinyCC (`grav build --cc tcc`, for quick debug builds) has GCC's __atomic
   built-ins in its <stdatomic.h>, all but the exchange of a value. */
#include <stdatomic.h>
#ifndef __atomic_exchange_n
#define __atomic_exchange_n(p, v, o) atomic_exchange_explicit((_Atomic __typeof__(*(p)) *)(p), (v), (o))
#endif
/* Nor GCC's checked arithmetic, which the std's inline C uses for signed 32- and
   64-bit operands: the same answers, computed in 64 bits with the limits checked. */
#define GRAV_TCC_LL_MAX 0x7fffffffffffffffLL
#define GRAV_TCC_LL_MIN (-GRAV_TCC_LL_MAX - 1)
static int grav_tcc_overflow(int op, long long a, long long b, void *r, int size) {
    long long v; int o = 0;
    if (op == 0) { o = b > 0 ? a > GRAV_TCC_LL_MAX - b : a < GRAV_TCC_LL_MIN - b; v = (long long)((unsigned long long)a + (unsigned long long)b); }
    else if (op == 1) { o = b < 0 ? a > GRAV_TCC_LL_MAX + b : a < GRAV_TCC_LL_MIN + b; v = (long long)((unsigned long long)a - (unsigned long long)b); }
    else {
        if (a > 0) o = b > 0 ? a > GRAV_TCC_LL_MAX / b : b < GRAV_TCC_LL_MIN / a;
        else if (a < 0) o = b > 0 ? a < GRAV_TCC_LL_MIN / b : b != 0 && b < GRAV_TCC_LL_MAX / a;
        v = (long long)((unsigned long long)a * (unsigned long long)b);
    }
    if (size == 4) { *(int *)r = (int)v; return o || v != (int)v; }
    *(long long *)r = v; return o;
}
#define __builtin_add_overflow(a, b, r) grav_tcc_overflow(0, (a), (b), (r), (int)sizeof(*(r)))
#define __builtin_sub_overflow(a, b, r) grav_tcc_overflow(1, (a), (b), (r), (int)sizeof(*(r)))
#define __builtin_mul_overflow(a, b, r) grav_tcc_overflow(2, (a), (b), (r), (int)sizeof(*(r)))
#define __builtin_nan(s) (0.0 / 0.0)
#endif
#if defined(__GNUC__) && !defined(__clang__)
/* Locals at real risk across setjmp/longjmp are declared volatile by the
   compiler; GCC's remaining -Wclobbered reports (loop counters around a `try`
   that re-runs setjmp every iteration) are false positives. */
#pragma GCC diagnostic ignored "-Wclobbered"
/* GCC misreads the reference-count header in front of a string as an
   out-of-bounds write when it inlines retains of string literals. */
#pragma GCC diagnostic ignored "-Wstringop-overflow"
#endif
#if defined(__GNUC__) || defined(__clang__)
#define GRAV_LIKELY(x) __builtin_expect(!!(x), 1)
#define GRAV_UNLIKELY(x) __builtin_expect(!!(x), 0)
#define GRAV_NORETURN __attribute__((noreturn))
#define GRAV_COLD __attribute__((cold, noinline))
#define GRAV_UNUSED __attribute__((unused))
#define GRAV_INLINE inline __attribute__((always_inline))
#else
#define GRAV_UNUSED
#define GRAV_LIKELY(x) (x)
#define GRAV_UNLIKELY(x) (x)
#define GRAV_NORETURN
#define GRAV_COLD
#define GRAV_INLINE inline
#endif

/* Grav has no garbage collector, so objects alive at exit are expected: keep
   AddressSanitizer (`--sanitize`) focused on real memory errors. */
#if defined(__SANITIZE_ADDRESS__)
#define GRAV_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define GRAV_ASAN 1
#endif
#endif
/* The runtime's own fault handler turns a null reference into a panic (a
   language rule), and hands every other fault back to ASan for its report. */
#ifdef GRAV_ASAN
const char* __asan_default_options(void) { return "detect_leaks=0:allow_user_segv_handler=1"; }
#endif
#if defined(__SANITIZE_THREAD__)
#define GRAV_TSAN 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define GRAV_TSAN 1
#endif
#endif
#ifdef GRAV_TSAN
const char* __tsan_default_options(void) { return "allow_user_segv_handler=1"; }
#endif
/* The owner's own count of a biased object (`__local`): changed by the owner alone,
   with plain loads and stores, while other threads only read it as a hint
   (grav_strong_guess). Under ThreadSanitizer the owner's accesses are relaxed
   atomics as well, so that hint is not reported as a race; elsewhere they are the
   plain accesses they always were (the same code). */
#ifdef GRAV_TSAN
#define GRAV_LOCAL_GET(g)    __atomic_load_n(&(g)->__local, __ATOMIC_RELAXED)
#define GRAV_LOCAL_SET(g, v) __atomic_store_n(&(g)->__local, (v), __ATOMIC_RELAXED)
#else
#define GRAV_LOCAL_GET(g)    ((g)->__local)
#define GRAV_LOCAL_SET(g, v) ((g)->__local = (v))
#endif
#if defined(GRAV_ASAN) || defined(GRAV_TSAN)
#define GRAV_SANITIZED 1
#define GRAV_SANITIZED_BUILD 1
#else
#define GRAV_SANITIZED_BUILD 0
#endif

/* Unwinding: an owned reference local registers its address and a release
   function for as long as it is in scope. An exception jumps (longjmp) past the
   code that would release it, so before jumping the runtime releases every
   local registered after the handler was set up (their frames are still on the
   stack then). Per thread, like the handlers. */
typedef struct GravUnwind { void* addr; void (*rel)(void*); } GravUnwind;
static _Thread_local GravUnwind* grav_uw = 0;
static _Thread_local int grav_uw_top = 0;
static _Thread_local int grav_uw_cap = 0;
static GRAV_COLD void grav_uw_grow(void) {
    int cap = grav_uw_cap ? grav_uw_cap * 2 : 256;
    GravUnwind* n = (GravUnwind*)realloc(grav_uw, (size_t)cap * sizeof(GravUnwind));
    if (!n) { fprintf(stderr, "out of memory\n"); abort(); }
    grav_uw = n;
    grav_uw_cap = cap;
}
static inline void grav_uw_push(void* addr, void (*rel)(void*)) {
    if (GRAV_UNLIKELY(grav_uw_top == grav_uw_cap)) grav_uw_grow();
    grav_uw[grav_uw_top].addr = addr;
    grav_uw[grav_uw_top].rel = rel;
    grav_uw_top++;
}
/* Releases the locals registered above height `to`, newest first. Each entry is
   removed before its release runs, so a destructor that throws cannot release
   it twice. */
static void grav_uw_unwind(int to) {
    while (grav_uw_top > to) {
        GravUnwind e = grav_uw[--grav_uw_top];
        e.rel(e.addr);
    }
}

/* `grav test`: failures inside a test jump back to the runner instead of exiting. */
static _Thread_local int grav_testing = 0; /* runner thread only */
static jmp_buf grav_test_jmp;
static int grav_test_uw; /* unwind height when the running test started */
static char grav_test_msg[2048];
static GRAV_COLD GRAV_NORETURN void grav_test_fail(const char* m) {
    snprintf(grav_test_msg, sizeof grav_test_msg, "%s", m);
    grav_uw_unwind(grav_test_uw);
    longjmp(grav_test_jmp, 1);
}
/* The length of the well-formed UTF-8 sequence at p, with n bytes left, or 0 when
   it is not one (RFC 3629: the shortest form, no surrogates, at most U+10FFFF). */
static inline int grav_utf8_seq(const unsigned char* p, long long n) {
    unsigned char c = p[0];
    if (c < 0x80) return 1;
    if (c < 0xC2 || c > 0xF4) return 0;
    if (c < 0xE0) return n >= 2 && (p[1] & 0xC0) == 0x80 ? 2 : 0;
    if (c < 0xF0) {
        if (n < 3 || (p[1] & 0xC0) != 0x80 || (p[2] & 0xC0) != 0x80) return 0;
        if ((c == 0xE0 && p[1] < 0xA0) || (c == 0xED && p[1] >= 0xA0)) return 0;
        return 3;
    }
    if (n < 4 || (p[1] & 0xC0) != 0x80 || (p[2] & 0xC0) != 0x80 || (p[3] & 0xC0) != 0x80) return 0;
    if ((c == 0xF0 && p[1] < 0x90) || (c == 0xF4 && p[1] >= 0x90)) return 0;
    return 4;
}
/* The index of the first byte of s[0..n) that is not well-formed UTF-8, or -1. */
static inline long long grav_utf8_bad(const char* s, long long n) {
    const unsigned char* p = (const unsigned char*)s;
    for (long long i = 0; i < n;) {
        if (p[i] < 0x80) { i++; continue; }
        int k = grav_utf8_seq(p + i, n - i);
        if (!k) return i;
        i += k;
    }
    return -1;
}
/* The length of a sequence at p (a NUL-terminated string) that a log line or a
   terminal must not get raw, or 0: a C0 control or DEL (1); a C1 control such as
   CSI (U+009B) or NEL (U+0085) (2); a line or paragraph separator or a bidirectional
   control, U+2028 to U+202E and U+2066 to U+2069 (3); a byte that is not UTF-8 (1). */
static inline int grav_ctl_len(const unsigned char* p) {
    unsigned char c = p[0];
    if (c < 0x80) return c < 0x20 || c == 0x7F ? 1 : 0;
    int k = grav_utf8_seq(p, 4);
    if (!k) return 1;
    if (k == 2 && c == 0xC2 && p[1] < 0xA0) return 2;
    if (k == 3 && c == 0xE2 && ((p[1] == 0x80 && p[2] >= 0xA8 && p[2] <= 0xAE) || (p[1] == 0x81 && p[2] >= 0xA6 && p[2] <= 0xA9))) return 3;
    return 0;
}
/* The visible escape for such a sequence of k bytes (\n, \r, \t, \xNN or \u{XXXX});
   its length (at most 9). */
static inline int grav_ctl_esc(const unsigned char* p, int k, char* out) {
    static const char hx[] = "0123456789abcdef";
    if (k == 1) {
        if (p[0] == '\n') { out[0] = '\\'; out[1] = 'n'; return 2; }
        if (p[0] == '\r') { out[0] = '\\'; out[1] = 'r'; return 2; }
        if (p[0] == '\t') { out[0] = '\\'; out[1] = 't'; return 2; }
        out[0] = '\\'; out[1] = 'x'; out[2] = hx[p[0] >> 4]; out[3] = hx[p[0] & 15]; return 4;
    }
    unsigned cp = k == 2 ? ((p[0] & 0x1Fu) << 6 | (p[1] & 0x3Fu)) : ((p[0] & 0x0Fu) << 12 | (p[1] & 0x3Fu) << 6 | (p[2] & 0x3Fu));
    return snprintf(out, 10, "\\u{%04x}", cp);
}
/* s with every such sequence escaped (a malloc'd C string). */
static __attribute__((unused)) char* grav_ctl_escape(const char* s) {
    const unsigned char* p = (const unsigned char*)s;
    size_t n = 0;
    for (size_t i = 0; p[i];) { int k = grav_ctl_len(p + i); n += k ? 9 : 1; i += k ? (size_t)k : 1; }
    char* o = (char*)malloc(n + 1);
    if (!o) return 0;
    size_t j = 0;
    for (size_t i = 0; p[i];) {
        int k = grav_ctl_len(p + i);
        if (!k) { int m = grav_utf8_seq(p + i, 4); while (m-- > 0) o[j++] = (char)p[i++]; continue; }
        j += (size_t)grav_ctl_esc(p + i, k, o + j);
        i += (size_t)k;
    }
    o[j] = 0;
    return o;
}
/* Writes s to f with every such sequence escaped, so text from outside can neither
   start a forged line nor drive the terminal of whoever reads it. */
static __attribute__((unused)) void grav_fputs_safe(const char* s, FILE* f) {
    const unsigned char* p = (const unsigned char*)s;
    char e[12];
    for (size_t i = 0; p[i];) {
        int k = grav_ctl_len(p + i);
        if (!k) { int m = grav_utf8_seq(p + i, 4); while (m-- > 0) putc(p[i++], f); continue; }
        fwrite(e, 1, (size_t)grav_ctl_esc(p + i, k, e), f);
        i += (size_t)k;
    }
}
/* Panic recovery (see the "Panic recovery" section below). */
static int grav_recovery_active(void);
static GRAV_NORETURN void grav_panic_unwind(const char* m);
static GRAV_COLD GRAV_NORETURN void grav_panic(const char* m) {
    if (grav_recovery_active()) grav_panic_unwind(m);
    if (grav_testing) {
        char b[2048]; snprintf(b, sizeof b, "panic: %s", m); grav_test_fail(b);
    }
    fflush(stdout); fputs("panic: ", stderr); grav_fputs_safe(m ? m : "", stderr); fputc('\n', stderr); exit(1);
}
static inline void grav_assert(bool c, const char* m) {
    if (GRAV_UNLIKELY(!c)) {
        if (grav_testing) grav_test_fail(m);
        fflush(stdout); fprintf(stderr, "assertion failed: %s\n", m); exit(1);
    }
}
static GRAV_COLD GRAV_NORETURN void grav_assert_fail_at(const char* m, const char* loc) {
    char b[2048]; snprintf(b, sizeof b, "%s (%s)", m, loc);
    if (grav_testing) grav_test_fail(b);
    fflush(stdout); fprintf(stderr, "assertion failed: %s\n", b); exit(1);
}
static inline void grav_assert_at(bool c, const char* m, const char* loc) {
    if (GRAV_UNLIKELY(!c)) grav_assert_fail_at(m, loc);
}
static void* grav_alloc(size_t n) {
    void* p = malloc(n ? n : 1);
    if (GRAV_UNLIKELY(!p)) grav_panic("out of memory");
    return p;
}
#if GRAV_BIASED
static void grav_brc_drain(void);   /* biased-RC safe point: merge our queued objects */
#endif
static void* grav_zalloc(size_t n) {
    void* p = calloc(1, n ? n : 1);
    if (GRAV_UNLIKELY(!p)) grav_panic("out of memory");
    return p;
}
/* ---- Arenas (`arena { ... }`) ----------------------------------------------
   While an arena block runs on a thread, the objects `new` creates there are
   carved, zeroed, from 64 KiB chunks owned by the block (bigger objects still
   come from malloc). Nothing else changes: counts, destructors and weak
   references work as for any object. A chunk is given back when its block has
   ended and every object carved from it has died: each chunk counts its live
   objects against a large bias that the block's end removes, so whichever comes
   last -- the end of the block or the last object's death, on any thread --
   frees it, and an object that outlives the block keeps its memory. GRAV_ARENAS
   (set by gravc when a program has an arena block) compiles this in; without it
   allocation and freeing are exactly as before. */
#ifndef GRAV_ARENAS
#define GRAV_ARENAS 0
#endif
#if GRAV_ARENAS
#define GRAV_ARENA_CHUNK ((size_t)64 * 1024)
#define GRAV_ARENA_BIG (GRAV_ARENA_CHUNK / 8)       /* larger objects use malloc */
#define GRAV_ARENA_BIAS (1LL << 40)                 /* the open block's hold on a chunk */
typedef struct GravArenaChunk {
    long long refs;                 /* bias + live objects - deaths (atomic) */
    long long allocs;               /* objects carved (the owning thread only) */
    struct GravArenaChunk* next;
    long long pad;                  /* keeps objects 16-byte aligned */
} GravArenaChunk;
typedef struct GravArena { struct GravArena* prev; GravArenaChunk* chunks; char* bump; char* end; } GravArena;
static _Thread_local GravArena* grav_arena_cur = 0;   /* innermost open block on this thread */
static _Thread_local GravArena* grav_arena_spare = 0; /* a block record kept for reuse */
static _Thread_local int grav_arena_hit = 0;          /* the last object allocation came from it */
/* Emptied chunks this thread keeps for its next blocks (a loop's arena reuses
   the same memory instead of asking the allocator each time). */
#define GRAV_ARENA_KEEP 4
static _Thread_local GravArenaChunk* grav_arena_free = 0;
static _Thread_local int grav_arena_nfree = 0;
static void grav_arena_chunk_done(GravArenaChunk* c) {
    if (grav_arena_nfree < GRAV_ARENA_KEEP) { c->next = grav_arena_free; grav_arena_free = c; grav_arena_nfree++; }
    else free(c);
}
static GRAV_COLD void grav_arena_grow(GravArena* a) {
    GravArenaChunk* c = grav_arena_free;
    if (c) { grav_arena_free = c->next; grav_arena_nfree--; }
    else if (GRAV_UNLIKELY(!(c = (GravArenaChunk*)aligned_alloc(GRAV_ARENA_CHUNK, GRAV_ARENA_CHUNK))))
        grav_panic("out of memory");
    c->refs = GRAV_ARENA_BIAS; c->allocs = 0; c->next = a->chunks;
    a->chunks = c;
    a->bump = (char*)(c + 1);
    a->end = (char*)c + GRAV_ARENA_CHUNK;
}
static void* grav_arena_zalloc(size_t n) {
    size_t need = n ? (n + 15) & ~(size_t)15 : 16;
    if (GRAV_UNLIKELY(need > GRAV_ARENA_BIG)) {
        grav_arena_hit = 0;
        void* p = grav_alloc(n);
        memset(p, 0, n ? n : 1);
        return p;
    }
    GravArena* a = grav_arena_cur;
    if (GRAV_UNLIKELY((size_t)(a->end - a->bump) < need)) grav_arena_grow(a);
    void* p = a->bump;
    a->bump += need;
    a->chunks->allocs++;
    grav_arena_hit = 1;
    return memset(p, 0, need);
}
static GravArena* grav_arena_enter(void) {
    GravArena* a = grav_arena_spare;
    if (a) grav_arena_spare = 0;
    else if (GRAV_UNLIKELY(!(a = (GravArena*)malloc(sizeof *a)))) grav_panic("out of memory");
    a->chunks = 0; a->bump = a->end = 0;
    a->prev = grav_arena_cur;
    grav_arena_cur = a;
    return a;
}
#endif
/* A new object's memory, zeroed. The same bytes as grav_zalloc, but the zeroing
   is a memset the C compiler can see once this is inlined into a constructor:
   it then drops the zero stores the constructor body overwrites and folds reads
   of still-zero fields (the old value an assignment releases), which it cannot do
   through calloc. */
static inline void* grav_obj_zalloc(size_t n) {
#if GRAV_ARENAS
    if (GRAV_UNLIKELY(grav_arena_cur != 0)) return grav_arena_zalloc(n);
#endif
    void* p = grav_alloc(n);
    memset(p, 0, n ? n : 1);
    return p;
}
static const char* grav_env(const char* n) { const char* v = getenv(n); return v ? v : ""; }
static const char* grav_cwd(void) {
    static _Thread_local char b[4096]; return getcwd(b, sizeof b) ? b : "";
}

typedef struct GravTypeInfo {
    const char* name;
    const struct GravTypeInfo* base;            /* primary base */
    const struct GravTypeInfo* const* extra;    /* secondary bases (MI) */
    int nextra;
    void (*drop)(void*);                        /* destructor chain, or 0 */
    const char* (*str)(void*);                  /* toString(), or 0 */
    bool (*eq)(void*, void*);                   /* operator==(other), or 0 */
    void (*fields)(void*);                      /* release the object's reference fields, or 0 */
    void (*visit)(void*);                       /* report each object it refers to (cycle collector), or 0 */
    const struct GravItab* itabs;               /* every interface the class implements */
    int nitabs;
    const struct GravClassMeta* meta;           /* reflection (fields, methods, decorators), or 0 */
    long long (*bytes)(void*);                  /* the memory the object owns (Mem.sizeOf), or 0: its block */
    void (*cleared)(void*);                     /* after the destructor of an object others still hold: zero its
                                                   raw pointers (a container: every field), or 0 */
    int reusable;                               /* `cleared` makes it a usable empty one (a container's __emptied) */
} GravTypeInfo;
/* An interface a class implements: the interface's marker and the class's table for it. */
typedef struct GravItab { const char* iface; const void* tbl; } GravItab;

/* The generated functions. Without optimization (-O0, -g) the C compiler would
   compile every one, used or not; an unused static inline one it skips. With
   optimization it drops unused static functions itself (and `inline` would only
   change its inlining choices). */
#ifdef __OPTIMIZE__
#define GRAV_FN static
#else
#define GRAV_FN static inline
#endif

/* GRAV_BIASED selects the reference-counting scheme for the whole program. gravc
   sets it (see the driver): 1 when the program can start a thread (biased RC with
   a split strong count, heavier header), 0 otherwise (plain adaptive RC with the
   lean 24-byte header). Both are correct for any number of threads; the choice is
   purely a performance one, so an imprecise guess only costs speed, never safety.
   The fallback keeps extracted C compilable on its own. */
#ifndef GRAV_BIASED
#define GRAV_BIASED 0
#endif

/* Common object header: runtime type descriptor and reference count. A class that
   is polymorphically dispatched also carries a method-table pointer (__vt) right
   after this common prefix; a class that is never dispatched omits it and its
   objects are smaller. Closure environments share the header (their type info
   releases the captures). Every counted struct begins with GRAV_OBJ_HDR so its
   common prefix matches GravObject; the runtime always reaches the counts and type
   through a GravObject* cast (never __vt, whose presence varies by class). */
#if GRAV_BIASED
/* Biased reference counting (after Choi et al., PACT'18; see also PEP 703).
   The strong count is split so the owning thread can update it without atomics:
   `__local` is the owning thread's count (updated non-atomically by the owner),
   `__shared` is every other thread's count (atomic, signed: cross-thread increfs
   and decrefs need not balance, so it can be temporarily negative). The true
   strong count is `__local + (__shared >> GRAV_SH_SHIFT)`. `__shared`'s low two
   bits hold a state (see below). `__owner` is the owning thread's id (0 = none).
   `__rc` keeps the weak count and the cycle collector's flags, as before. */
#define GRAV_OBJ_HDR const GravTypeInfo* __type; \
    long long __rc; unsigned int __owner; unsigned int __local; long long __shared;
/* Initialize a freshly allocated object's counts. OWNED: the creating thread owns
   the biased count. UNOWNED: a class a `weak` reference can target stays off the
   owner fast path (owner 0 => all-atomic shared count). STACK: scope-managed, so
   its owner/shared fields are never read. These set every count field explicitly
   so they work for both zeroed (zalloc) and unzeroed (closure env) allocations. */
#define GRAV_INIT_OWNED(p)   do { (p)->__rc = 0; (p)->__owner = grav_my_tid(); (p)->__local = 1; (p)->__shared = 0; } while (0)
#define GRAV_INIT_UNOWNED(p) do { (p)->__rc = 0; (p)->__owner = 0; (p)->__local = 1; (p)->__shared = 0; } while (0)
#define GRAV_INIT_STACK(s)   do { (s).__local = 1; } while (0)
#else
/* Adaptive reference counting: the strong count lives in the low bits of __rc
   (non-atomic on a single thread, atomic once any thread has started). */
#define GRAV_OBJ_HDR const GravTypeInfo* __type; long long __rc;
#define GRAV_INIT_OWNED(p)   do { (p)->__rc = 1; } while (0)
#define GRAV_INIT_UNOWNED(p) do { (p)->__rc = 1; } while (0)
#define GRAV_INIT_STACK(s)   do { (s).__rc = 1; } while (0)
#endif
struct GravObject { GRAV_OBJ_HDR };

/* A function value: code pointer + captured environment (0 when nothing is
   captured). Called as ((R (*)(void*, A...))f.fn)(f.env, a...). */
typedef struct GravFn { void (*fn)(void); void* env; } GravFn;
static inline bool grav_fn_eq(GravFn a, GravFn b) { return a.fn == b.fn && a.env == b.env; }

/* An interface value: the object plus its per-class method table. */
struct GravIface { void* obj; const void* itab; };

static inline bool grav_iface_eq(struct GravIface a, struct GravIface b) { return a.obj == b.obj; }

/* ---- Automatic reference counting ------------------------------------------
   Every object starts with one reference (its creator's). Owning places --
   locals, fields, globals, closure environments, container slots -- hold one
   each; when the count reaches zero the destructor chain runs, the object's
   reference fields are released, and the memory is freed. Counts change
   atomically, so objects may be shared between threads.
   `free(obj)` disposes early: the destructor runs and the fields are released
   now, but the memory stays until the last reference is gone (no dangling
   pointers). GRAV_RC_DEAD marks a disposed object. */
/* The 64-bit count: strong references in bits 0-31, weak references in bits
   32-55, the cycle collector's color in 56-57 and BUFFERED (a cycle candidate) at
   58, DEAD (disposed: destructor and fields done) at 60, GONE (no strong
   references left; the memory waits for the last weak one, or the collector) at 61. */
#define GRAV_RC_DEAD (1LL << 60)
#define GRAV_RC_GONE (1LL << 61)
#define GRAV_RC_BUFFERED (1LL << 58)
/* Garbage the cycle collector found while other threads were stopped: its
   destructors run after they resume, and a weak reference no longer revives it. */
#define GRAV_RC_DOOMED (1LL << 62)
#define GRAV_RC_ARENA (1LL << 59)    /* the object's memory belongs to an arena chunk */
/* Right after a constructor's allocation: mark an object carved from an arena. */
#if GRAV_ARENAS
#define GRAV_ARENA_MARK(p) do { if (GRAV_UNLIKELY(grav_arena_cur != 0) && grav_arena_hit) \
                                    ((struct GravObject*)(p))->__rc |= GRAV_RC_ARENA; } while (0)
#else
#define GRAV_ARENA_MARK(p) ((void)0)
#endif
#define GRAV_RC_WEAK1 (1LL << 32)
#define GRAV_RC_COUNT(v) ((v) & (GRAV_RC_WEAK1 - 1))
#define GRAV_RC_WEAKS(v) (((v) >> 32) & ((1LL << 24) - 1))
#define GRAV_RC_COLOR(v) ((int)(((v) >> 56) & 3))
enum { GRAV_BLACK = 0, GRAV_GRAY = 1, GRAV_WHITE = 2, GRAV_PURPLE = 3 };
#if GRAV_BIASED
/* __shared layout: strong count in the high bits, a 2-bit state in bits 0-1.
   States progress upward and an object is freed only from DEFAULT or MERGED. */
#define GRAV_SH_SHIFT 2
#define GRAV_SH_ONE (1LL << GRAV_SH_SHIFT)
#define GRAV_SH_STATE(s) ((int)((s) & 3))
#define GRAV_SH_COUNT(s) ((s) >> GRAV_SH_SHIFT) /* arithmetic (signed) shift */
enum { GRAV_SH_DEFAULT = 0, GRAV_SH_WEAKREFS = 1, GRAV_SH_QUEUED = 2, GRAV_SH_MERGED = 3 };
/* The true strong count: owner-local plus the shared count. Reading __local from
   another thread is safe only when the owner cannot be modifying it (single
   thread, or the quiescent cycle collector); the shared count is always atomic. */
static inline long long grav_strong(void* o) {
    return (long long)((struct GravObject*)o)->__local +
           GRAV_SH_COUNT(((struct GravObject*)o)->__shared);
}
/* Dense per-thread ids for biasing. The owning thread records its id in an
   object's header at allocation; 0 means "not yet assigned / main before use". */
static unsigned grav_tid_next = 1;
static _Thread_local unsigned grav_tid_ = 0;
/* Per-thread biased-reference-counting state. When a non-owning thread releases
   a reference that is counted in the owner's biased (`__local`) count, it cannot
   touch `__local`, so it leaves the object in the QUEUED state and enqueues it
   here for the owner to merge at its next safe point. Every thread that owns
   objects is registered in `grav_brc_reg` so another thread can find its queue
   by thread id. (This is the queue from Choi et al. / PEP 703.) */
typedef struct GravBrc {
    unsigned tid;
    pthread_mutex_t mu;        /* guards the queue */
    void** q; size_t qn, qcap; /* objects waiting to be merged by this thread */
    int needs;                 /* set by enqueuers; checked lock-free at safe points */
    int gone;                  /* this thread has exited: enqueuers merge directly */
    struct GravBrc* rnext;     /* registry chain */
    /* For the cycle collector, which stops every thread but itself (see grav_stw_begin):
       RUNNING (it may touch objects), BLOCKED (waiting in a call that touches none:
       a lock, a condition, accept, epoll, sleep) or PARKED (stopped at a safe point). */
    int state;
    void*** gc_roots; size_t* gc_nroots; size_t* gc_threshold; size_t* gc_collect_at;   /* its cycle candidates */
} GravBrc;
static void grav_gc_bind(GravBrc* b);   /* points b at this thread's candidates */
static void grav_stw_park(void);
static int grav_stw_req = 0;            /* a collector wants the other threads stopped */
static _Thread_local GravBrc* grav_brc = 0;
static GravBrc* grav_brc_reg = 0;
static pthread_mutex_t grav_brc_reglock = PTHREAD_MUTEX_INITIALIZER;
static void grav_brc_register(unsigned tid) {
    GravBrc* b = (GravBrc*)calloc(1, sizeof *b);
    if (!b) abort();
    b->tid = tid;
    pthread_mutex_init(&b->mu, 0);
    grav_gc_bind(b);
    grav_brc = b;
    pthread_mutex_lock(&grav_brc_reglock);
    b->rnext = grav_brc_reg;
    grav_brc_reg = b;
    pthread_mutex_unlock(&grav_brc_reglock);
    /* A collector that looked at the registry before this thread joined it is
       not waiting for it: stop here, before touching any object. */
    if (__atomic_load_n(&grav_stw_req, __ATOMIC_SEQ_CST)) grav_stw_park();
}
static unsigned grav_my_tid_init(void) {              /* slow path: first call per thread */
    grav_tid_ = __atomic_add_fetch(&grav_tid_next, 1, __ATOMIC_RELAXED);
    grav_brc_register(grav_tid_); /* register before any object names us as owner */
    return grav_tid_;
}
static inline unsigned grav_my_tid(void) {            /* hot: once assigned, just a TLS read */
    unsigned t = grav_tid_;
    return GRAV_LIKELY(t != 0) ? t : grav_my_tid_init();
}
#endif /* GRAV_BIASED */
static int grav_mt = 0;
/* Gives back a dead object's memory: to its arena chunk, or to malloc. Without
   arenas it is free() itself, so the C compiler sees exactly what it did before. */
#if !GRAV_ARENAS
#define grav_obj_mem_free(o) free(o)
#else
static inline void grav_obj_mem_free(void* o) {
    if (GRAV_UNLIKELY(__atomic_load_n(&((struct GravObject*)o)->__rc, __ATOMIC_RELAXED) & GRAV_RC_ARENA)) {
        GravArenaChunk* c = (GravArenaChunk*)((uintptr_t)o & ~(uintptr_t)(GRAV_ARENA_CHUNK - 1));
        long long r = GRAV_LIKELY(!grav_mt) ? --c->refs : __atomic_sub_fetch(&c->refs, 1, __ATOMIC_ACQ_REL);
        if (r == 0) grav_arena_chunk_done(c);
        return;
    }
    free(o);
}
/* The end of an arena block (on any way out): it is unlinked from this thread's
   open blocks (the innermost, unless a generator interleaved them), and each of
   its chunks loses the block's hold -- freed now when nothing carved from it is
   alive, else by its last object's death. */
static void grav_arena_exit(GravArena* a) {
    if (grav_arena_cur == a) grav_arena_cur = a->prev;
    else for (GravArena* x = grav_arena_cur; x; x = x->prev)
        if (x->prev == a) { x->prev = a->prev; break; }
    for (GravArenaChunk* c = a->chunks; c;) {
        GravArenaChunk* next = c->next;
        long long d = c->allocs - GRAV_ARENA_BIAS;
        long long r = GRAV_LIKELY(!grav_mt) ? (c->refs += d) : __atomic_add_fetch(&c->refs, d, __ATOMIC_ACQ_REL);
        if (r == 0) grav_arena_chunk_done(c);
        c = next;
    }
    if (!grav_arena_spare) grav_arena_spare = a;
    else free(a);
}
static GRAV_UNUSED void grav_uw_arena(void* p) { grav_arena_exit((GravArena*)p); }
#endif
static void grav_obj_teardown(void* o) {
    const GravTypeInfo* t = ((struct GravObject*)o)->__type;
    if (t && t->drop) t->drop(o);
    if (t && t->fields) t->fields(o);
}
/* Destruction is iterative: an object whose count reaches zero while another is
   being torn down is queued, so freeing a long chain (a million-node linked
   list) uses constant stack instead of recursing once per node. */
static int grav_gc_unlist(void* o);   /* (below: an object dying soon after it was listed) */
static _Thread_local void** grav_dead = 0;
static _Thread_local size_t grav_dead_n = 0, grav_dead_cap = 0;
static _Thread_local int grav_destroying = 0;
static void grav_obj_destroy(void* o) {
    if (grav_destroying) {
        if (grav_dead_n == grav_dead_cap) {
            grav_dead_cap = grav_dead_cap ? grav_dead_cap * 2 : 64;
            grav_dead = (void**)realloc(grav_dead, grav_dead_cap * sizeof(void*));
            if (!grav_dead) abort();
        }
        grav_dead[grav_dead_n++] = o;
        return;
    }
    grav_destroying = 1;
    for (;;) {
        long long v = __atomic_load_n(&((struct GravObject*)o)->__rc, __ATOMIC_ACQUIRE);
        if (!(v & GRAV_RC_DEAD)) {
            const GravTypeInfo* t = ((struct GravObject*)o)->__type;
            if (t && t->drop) {
                /* A destructor may store or capture `self` (a pool, a registry, a
                   thread): the object is then alive again, with its fields gone.
                   It is marked disposed first, so its destructor never runs twice,
                   and after it its count is read again: held, it keeps its memory,
                   its fields zeroed, and is freed when that last reference goes. */
                struct GravObject* g = (struct GravObject*)o;
                long long held;
                if (GRAV_LIKELY(!grav_mt)) {   /* one thread: nobody else can see it */
                    g->__rc |= GRAV_RC_DEAD;
                    grav_obj_teardown(o);
#if GRAV_BIASED
                    held = (long long)g->__local + GRAV_SH_COUNT(g->__shared);
#else
                    held = GRAV_RC_COUNT(g->__rc);
#endif
                } else {
                    __atomic_fetch_or(&g->__rc, GRAV_RC_DEAD, __ATOMIC_ACQ_REL);
                    grav_obj_teardown(o);
#if GRAV_BIASED
                    held = (long long)__atomic_load_n(&g->__local, __ATOMIC_ACQUIRE) +
                           GRAV_SH_COUNT(__atomic_load_n(&g->__shared, __ATOMIC_ACQUIRE));
#else
                    held = GRAV_RC_COUNT(__atomic_load_n(&g->__rc, __ATOMIC_ACQUIRE));
#endif
                }
                if (GRAV_UNLIKELY(held > 0)) {
                    if (t->cleared) t->cleared(o);
                    if (grav_dead_n == 0) break;
                    o = grav_dead[--grav_dead_n];
                    continue;
                }
            } else grav_obj_teardown(o);
        }
        /* Without weak references (none can appear now: a new one is only ever
           copied from another) and outside the collector's list, the memory goes
           at once, with no atomic update. Most candidates die soon after they
           were listed: those are taken off this thread's list again. */
        v = __atomic_load_n(&((struct GravObject*)o)->__rc, __ATOMIC_ACQUIRE);
        if (GRAV_UNLIKELY(v & GRAV_RC_BUFFERED) && grav_gc_unlist(o))
            v = __atomic_load_n(&((struct GravObject*)o)->__rc, __ATOMIC_ACQUIRE);
        if (GRAV_RC_WEAKS(v) == 0 && !(v & GRAV_RC_BUFFERED)) grav_obj_mem_free(o);
        else {
            /* weak references keep the memory (not the object) until they go */
            long long old = __atomic_fetch_or(&((struct GravObject*)o)->__rc, GRAV_RC_GONE | GRAV_RC_DEAD, __ATOMIC_ACQ_REL);
            /* a cycle candidate stays until the collector drops it from its list */
            if (GRAV_RC_WEAKS(old) == 0 && !(old & GRAV_RC_BUFFERED)) grav_obj_mem_free(o);
        }
        if (grav_dead_n == 0) break;
        o = grav_dead[--grav_dead_n];
    }
    grav_destroying = 0;
}
/* Counts need atomic updates only once a second thread exists. Until the first
   thread starts (grav_mt_on, called before pthread_create) they are plain
   increments and decrements; afterwards they are atomic for good. */
/* Written once, while only one thread exists; read-only afterwards. */
static void grav_mt_on(void) { if (!grav_mt) __atomic_store_n(&grav_mt, 1, __ATOMIC_SEQ_CST); }
#if GRAV_BIASED
/* Another thread may clear `__owner` (when the owner merges its count) while this
   one reads it: a relaxed atomic load (a plain load on x86 and ARM), not a race. */
#define GRAV_OWNER(g) __atomic_load_n(&(g)->__owner, __ATOMIC_RELAXED)
#endif
static inline void* grav_retain(void* o) {
    if (o) {
        struct GravObject* g = (struct GravObject*)o;
#if GRAV_BIASED
        if (GRAV_LIKELY(!grav_mt)) g->__local++;        /* one thread: always biased */
        else if (GRAV_OWNER(g) == grav_tid_) GRAV_LOCAL_SET(g, GRAV_LOCAL_GET(g) + 1); /* the owner: non-atomic fast path */
        else __atomic_add_fetch(&g->__shared, GRAV_SH_ONE, __ATOMIC_RELAXED);
#else
        if (GRAV_LIKELY(!grav_mt)) g->__rc++;
        else __atomic_add_fetch(&g->__rc, 1, __ATOMIC_RELAXED);
#endif
    }
    return o;
}
/* Cycle candidates: objects whose count dropped but not to zero. With threads
   possible (biased RC), each thread keeps its own list; the collector stops the
   others and takes them all (see grav_gc_collect). Otherwise there is one list,
   kept only while this is the sole thread touching objects. */
#if GRAV_BIASED
#define GRAV_GC_TLS _Thread_local
#else
#define GRAV_GC_TLS
#endif
static int grav_gc_others = 0;          /* other threads and async tasks running */
static GRAV_GC_TLS int grav_gc_running = 0;   /* walking the graph: list nothing, change no colors */
static GRAV_GC_TLS int grav_gc_inside = 0;    /* in a collection (it does not start another) */
static GRAV_GC_TLS void** grav_gc_roots = 0;
/* grav_gc_threshold is where this thread next looks at its list (checked after
   every statement); grav_gc_collect_at, where a collection is due. Between them,
   the list is only compacted: candidates that died meanwhile (their memory waits
   for the list) are dropped and freed, which needs no other thread to stop. */
#define GRAV_GC_COMPACT_EVERY 4096
static GRAV_GC_TLS size_t grav_gc_nroots = 0, grav_gc_cap = 0, grav_gc_threshold = GRAV_GC_COMPACT_EVERY;
static GRAV_GC_TLS size_t grav_gc_collect_at = 10000;
static int grav_gc_room(void) {
    if (grav_gc_nroots < grav_gc_cap) return 1;
    size_t cap = grav_gc_cap ? grav_gc_cap * 2 : 1024;
    void** n = (void**)realloc(grav_gc_roots, cap * sizeof(void*));
    if (!n) return 0;                   /* no room: just not a candidate */
    grav_gc_roots = n; grav_gc_cap = cap;
    return 1;
}
static void grav_gc_candidate(void* o) {
    long long* rc = &((struct GravObject*)o)->__rc;
    if (GRAV_LIKELY(!grav_mt)) {
        if (*rc & (GRAV_RC_BUFFERED | GRAV_RC_DOOMED)) return;
        *rc = (*rc & ~(3LL << 56)) | ((long long)GRAV_PURPLE << 56);
        if (!grav_gc_room()) return;
        *rc |= GRAV_RC_BUFFERED;
        grav_gc_roots[grav_gc_nroots++] = o;
        return;
    }
    /* Other threads change the weak count in the same word, and two threads may
       offer the same object: only the one that sets BUFFERED lists it. */
    if (__atomic_load_n(rc, __ATOMIC_RELAXED) & (GRAV_RC_BUFFERED | GRAV_RC_DOOMED)) return;   /* (doomed: garbage being disposed of) */
    if (!grav_gc_room()) return;
    if (__atomic_fetch_or(rc, GRAV_RC_BUFFERED, __ATOMIC_ACQ_REL) & GRAV_RC_BUFFERED) return;
    grav_gc_roots[grav_gc_nroots++] = o;
}
/* Takes an object off this thread's candidates when it is among the last few
   listed (a collector is not walking them: it takes the lists first). */
static int grav_gc_unlist(void* o) {
    if (grav_gc_running) return 0;
    size_t lo = grav_gc_nroots > 16 ? grav_gc_nroots - 16 : 0;
    for (size_t i = grav_gc_nroots; i > lo; i--) {
        if (grav_gc_roots[i - 1] != o) continue;
        grav_gc_roots[i - 1] = grav_gc_roots[--grav_gc_nroots];
        if (GRAV_LIKELY(!grav_mt)) ((struct GravObject*)o)->__rc &= ~GRAV_RC_BUFFERED;
        else __atomic_fetch_and(&((struct GravObject*)o)->__rc, ~GRAV_RC_BUFFERED, __ATOMIC_ACQ_REL);
        return 1;
    }
    return 0;
}
/* Drops this thread's candidates that died since they were listed, and frees
   them (the list was all that kept their memory). Only this thread changes its
   list (a collector takes it only while this thread is stopped), and a dead
   object's flags no longer change but for its weak count. */
static void grav_gc_compact(void) {
    size_t k = 0;
    for (size_t i = 0; i < grav_gc_nroots; i++) {
        void* o = grav_gc_roots[i];
        long long* rc = &((struct GravObject*)o)->__rc;
        long long v = __atomic_load_n(rc, __ATOMIC_ACQUIRE);
        if (!(v & GRAV_RC_GONE)) { grav_gc_roots[k++] = o; continue; }
        long long old = GRAV_LIKELY(!grav_mt) ? (*rc &= ~GRAV_RC_BUFFERED, v)
                                              : __atomic_fetch_and(rc, ~GRAV_RC_BUFFERED, __ATOMIC_ACQ_REL);
        if (GRAV_RC_WEAKS(old) == 0) grav_obj_mem_free(o);   /* (else the last weak reference frees it) */
    }
    grav_gc_nroots = k;
}
#if GRAV_BIASED
static void grav_gc_bind(GravBrc* b) {
    b->gc_roots = &grav_gc_roots; b->gc_nroots = &grav_gc_nroots; b->gc_threshold = &grav_gc_threshold;
    b->gc_collect_at = &grav_gc_collect_at;
}
#endif
#if GRAV_BIASED
/* --- Biased reference counting: merging and the owner's merge queue --- */
static int grav_dec_shared_dead(void* o);  /* forward: used by the queue */
/* Fold the owner-local count into the shared count and mark the object MERGED,
   so it is thereafter managed purely by the (atomic) shared count. `extra` is
   added to the total (-1 when a queue entry's stolen reference is being
   accounted for). Returns the resulting strong count. Only ever called when the
   owner is not concurrently touching __local: by the owner itself, or for a
   thread already known to have exited. */
static long long grav_explicit_merge(void* o, long long extra) {
    struct GravObject* g = (struct GravObject*)o;
    long long local = (long long)GRAV_LOCAL_GET(g);
    GRAV_LOCAL_SET(g, 0);
    __atomic_store_n(&g->__owner, 0u, __ATOMIC_RELEASE);    /* (who sees 0 sees the count above) */
    long long shared = __atomic_load_n(&g->__shared, __ATOMIC_RELAXED);
    long long refcnt, nw;
    do {
        refcnt = GRAV_SH_COUNT(shared) + local + extra;
        nw = (refcnt << GRAV_SH_SHIFT) | GRAV_SH_MERGED;
    } while (!__atomic_compare_exchange_n(&g->__shared, &shared, nw, 1,
                                          __ATOMIC_ACQ_REL, __ATOMIC_RELAXED));
    return refcnt;
}
/* The owner's biased count just hit zero. If no other thread holds a reference,
   free now; otherwise give up ownership and mark the object MERGED so the last
   shared release frees it. */
static void grav_merge_zero_local(void* o) {
    struct GravObject* g = (struct GravObject*)o;
    long long shared = __atomic_load_n(&g->__shared, __ATOMIC_ACQUIRE);
    if (shared == 0) { grav_obj_destroy(o); return; }   /* no shared refs, no flags */
    /* From here until the exchange below the object has no owner and is not marked
       merged: another thread's release leaves it to this one (see grav_release). */
    __atomic_store_n(&g->__owner, 0u, __ATOMIC_RELEASE);
    long long nw;
    do { nw = (shared & ~3LL) | GRAV_SH_MERGED; }
    while (!__atomic_compare_exchange_n(&g->__shared, &shared, nw, 1,
                                        __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE));
    if (nw == GRAV_SH_MERGED) grav_obj_destroy(o);      /* shared count was zero */
}
static GravBrc* grav_brc_find(unsigned tid) {           /* caller holds reglock */
    for (GravBrc* b = grav_brc_reg; b; b = b->rnext) if (b->tid == tid) return b;
    return 0;
}
/* A non-owner found the shared count already at zero while releasing a migrated
   reference (one counted in the owner's biased count). Hand the object to its
   owner to merge. This "steals" the pending release: the queue entry stands in
   for it until the owner reconciles with `grav_explicit_merge(o, -1)`. */
static void grav_brc_enqueue(void* o) {
    struct GravObject* g = (struct GravObject*)o;
    unsigned tid = __atomic_load_n(&g->__owner, __ATOMIC_ACQUIRE);
    if (tid == 0) {                                     /* owner merged meanwhile */
        if (grav_dec_shared_dead(o)) grav_obj_destroy(o);
        return;
    }
    pthread_mutex_lock(&grav_brc_reglock);
    GravBrc* b = grav_brc_find(tid);
    if (!b || b->gone) {                                /* owner has exited */
        pthread_mutex_unlock(&grav_brc_reglock);
        if (grav_explicit_merge(o, -1) == 0) grav_obj_destroy(o);
        return;
    }
    pthread_mutex_lock(&b->mu);
    pthread_mutex_unlock(&grav_brc_reglock);
    if (b->qn == b->qcap) {
        size_t cap = b->qcap ? b->qcap * 2 : 64;
        void** n = (void**)realloc(b->q, cap * sizeof(void*));
        if (!n) {                                       /* no room: merge under the world lock */
            pthread_mutex_unlock(&b->mu);
            if (grav_explicit_merge(o, -1) == 0) grav_obj_destroy(o);
            return;
        }
        b->q = n; b->qcap = cap;
    }
    b->q[b->qn++] = o;
    __atomic_store_n(&b->needs, 1, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&b->mu);
}
static int grav_dec_shared_dead(void* o) {
    struct GravObject* g = (struct GravObject*)o;
    long long shared = __atomic_load_n(&g->__shared, __ATOMIC_RELAXED);
    long long nw; int queue;
    do {
        queue = (shared == 0 || shared == GRAV_SH_WEAKREFS);   /* count 0, not queued/merged */
        nw = queue ? GRAV_SH_QUEUED : (shared - GRAV_SH_ONE);  /* queue holds the reference */
    } while (!__atomic_compare_exchange_n(&g->__shared, &shared, nw, 1,
                                          __ATOMIC_ACQ_REL, __ATOMIC_RELAXED));
    if (queue) { grav_brc_enqueue(o); return 0; }
    return nw == GRAV_SH_MERGED;                                /* merged and count hit 0 */
}
/* A safe point on the owning thread: merge every object other threads queued for
   us. Stealing the whole queue under the lock keeps destructors (which may run
   here) from holding it. */
static void grav_brc_drain(void) {
    GravBrc* b = grav_brc;
    if (!b || !__atomic_load_n(&b->needs, __ATOMIC_ACQUIRE)) return;
    pthread_mutex_lock(&b->mu);
    void** q = b->q; size_t n = b->qn;
    b->q = 0; b->qn = 0; b->qcap = 0;
    __atomic_store_n(&b->needs, 0, __ATOMIC_RELAXED);
    pthread_mutex_unlock(&b->mu);
    for (size_t i = 0; i < n; i++) {
        struct GravObject* g = (struct GravObject*)q[i];
        /* Others let go of it: it may be left in a cycle. List it while the
           queue's reference still keeps it alive (after the merge, another
           thread may free it). */
        if (!grav_gc_running && g->__type && g->__type->visit) grav_gc_candidate(q[i]);
        if (grav_explicit_merge(q[i], -1) == 0) grav_obj_destroy(q[i]);
    }
    free(q);
}
/* Another thread's view of the strong count: the owner may be changing __local
   meanwhile, so only a hint (whether this is plainly the last reference). */
static inline long long grav_strong_guess(struct GravObject* g) {
    return (long long)__atomic_load_n(&g->__local, __ATOMIC_RELAXED) +
           GRAV_SH_COUNT(__atomic_load_n(&g->__shared, __ATOMIC_RELAXED));
}
static inline void grav_maybe_candidate(struct GravObject* g, void* o) {
    /* A surviving object that can hold references may be part of a cycle. Each
       thread lists its own (only the owner calls this: its biased count keeps the
       object alive meanwhile, so no other thread can free it under us). */
    if (!grav_gc_running && g->__type && g->__type->visit)
        grav_gc_candidate(o);
}
#endif /* GRAV_BIASED */
#if GRAV_BIASED
/* ---- Stopping the other threads for the cycle collector ---------------------
   Trial deletion reads and changes the counts of objects other threads own, so
   it runs only while none of them can touch objects. A collector sets
   grav_stw_req; each other thread either stops at its next safe point (PARKED)
   or is waiting in a call that touches no objects (BLOCKED: it stops there if it
   comes back before the collector is done). Threads that do neither within
   GRAV_STW_WAIT_MS (a long computation, a database call) make the collector give
   up and let everyone go, so it never deadlocks; it tries again later. The
   state stores and the request flag are sequentially consistent, so a thread
   either sees the request or is seen running (Dekker's handshake). */
enum { GRAV_MUT_RUNNING = 0, GRAV_MUT_BLOCKED = 1, GRAV_MUT_PARKED = 2 };
#define GRAV_STW_WAIT_MS 50
static pthread_mutex_t grav_stw_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t grav_stw_cv = PTHREAD_COND_INITIALIZER;       /* a thread stopped */
static pthread_cond_t grav_stw_resume = PTHREAD_COND_INITIALIZER;   /* the collector is done */
static _Thread_local int grav_stw_mine = 0;   /* this thread stopped the others (it never stops for itself:
                                                 walking an object's children runs safe points too) */
static void grav_stw_park(void) {
    GravBrc* b = grav_brc;
    if (!b || grav_stw_mine) return;
    pthread_mutex_lock(&grav_stw_mu);
    if (__atomic_load_n(&grav_stw_req, __ATOMIC_SEQ_CST)) {
        __atomic_store_n(&b->state, GRAV_MUT_PARKED, __ATOMIC_SEQ_CST);
        pthread_cond_broadcast(&grav_stw_cv);
        while (__atomic_load_n(&grav_stw_req, __ATOMIC_SEQ_CST)) pthread_cond_wait(&grav_stw_resume, &grav_stw_mu);
    }
    __atomic_store_n(&b->state, GRAV_MUT_RUNNING, __ATOMIC_SEQ_CST);
    pthread_mutex_unlock(&grav_stw_mu);
}
/* Around a call that waits and touches no objects. Nothing between enter and
   leave may read or change an object, a count or a reference field. */
static GRAV_UNUSED void grav_blocking_enter(void) {
    GravBrc* b = grav_brc;
    if (!b) return;
    __atomic_store_n(&b->state, GRAV_MUT_BLOCKED, __ATOMIC_SEQ_CST);
    if (GRAV_UNLIKELY(__atomic_load_n(&grav_stw_req, __ATOMIC_SEQ_CST))) {
        pthread_mutex_lock(&grav_stw_mu);
        pthread_cond_broadcast(&grav_stw_cv);
        pthread_mutex_unlock(&grav_stw_mu);
    }
}
static GRAV_UNUSED void grav_blocking_leave(void) {
    GravBrc* b = grav_brc;
    if (!b) return;
    __atomic_store_n(&b->state, GRAV_MUT_RUNNING, __ATOMIC_SEQ_CST);
    if (GRAV_UNLIKELY(__atomic_load_n(&grav_stw_req, __ATOMIC_SEQ_CST))) grav_stw_park();
}
/* Stops every other registered thread; 0 (and nothing stopped) when another
   collector is at work (this thread then stops for it) or when some thread does
   not stop in time. */
static int grav_stw_begin(void) {
    pthread_mutex_lock(&grav_stw_mu);
    if (__atomic_load_n(&grav_stw_req, __ATOMIC_SEQ_CST)) {
        pthread_mutex_unlock(&grav_stw_mu);
        grav_stw_park();
        return 0;
    }
    __atomic_store_n(&grav_stw_req, 1, __ATOMIC_SEQ_CST);
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_nsec += GRAV_STW_WAIT_MS * 1000000L;
    if (until.tv_nsec >= 1000000000L) { until.tv_sec++; until.tv_nsec -= 1000000000L; }
    for (;;) {
        int running = 0;
        pthread_mutex_lock(&grav_brc_reglock);
        for (GravBrc* b = grav_brc_reg; b; b = b->rnext)
            if (b != grav_brc && __atomic_load_n(&b->state, __ATOMIC_SEQ_CST) == GRAV_MUT_RUNNING) { running = 1; break; }
        pthread_mutex_unlock(&grav_brc_reglock);
        if (!running) break;
        struct timespec now, slice;
        clock_gettime(CLOCK_REALTIME, &now);
        if (now.tv_sec > until.tv_sec || (now.tv_sec == until.tv_sec && now.tv_nsec >= until.tv_nsec)) {
            __atomic_store_n(&grav_stw_req, 0, __ATOMIC_SEQ_CST);      /* give up: let them go */
            pthread_cond_broadcast(&grav_stw_resume);
            pthread_mutex_unlock(&grav_stw_mu);
            return 0;
        }
        slice = now;
        slice.tv_nsec += 1000000L;                                     /* look again in 1 ms at most */
        if (slice.tv_nsec >= 1000000000L) { slice.tv_sec++; slice.tv_nsec -= 1000000000L; }
        pthread_cond_timedwait(&grav_stw_cv, &grav_stw_mu, &slice);
    }
    grav_stw_mine = 1;
    pthread_mutex_unlock(&grav_stw_mu);
    return 1;
}
static void grav_stw_end(void) {
    grav_stw_mine = 0;
    pthread_mutex_lock(&grav_stw_mu);
    __atomic_store_n(&grav_stw_req, 0, __ATOMIC_SEQ_CST);
    pthread_cond_broadcast(&grav_stw_resume);
    pthread_mutex_unlock(&grav_stw_mu);
}
/* Candidates of threads that ended before a collector took them (under reglock). */
static void** grav_gc_orphans = 0;
static size_t grav_gc_norphans = 0, grav_gc_corphans = 0;
/* A thread's own signal stack and stack bounds (codegen_faults.cpp). */
static GRAV_UNUSED void grav_thread_faults(void);
static GRAV_UNUSED void grav_thread_faults_end(void);
/* A thread starting to run Grav code: registered before it touches any object,
   so a collector stops it too. */
static GRAV_UNUSED void grav_mutator_begin(void) { (void)grav_my_tid(); grav_thread_faults(); }
#else
static GRAV_UNUSED void grav_blocking_enter(void) {}
static GRAV_UNUSED void grav_blocking_leave(void) {}
static GRAV_UNUSED void grav_thread_faults(void);
static GRAV_UNUSED void grav_thread_faults_end(void);
static GRAV_UNUSED void grav_mutator_begin(void) { grav_thread_faults(); }
#endif /* GRAV_BIASED */
/* A contended lock or a condition wait, as a blocking region (above). */
static GRAV_UNUSED void grav_mutex_lock(pthread_mutex_t* m) {
    if (pthread_mutex_trylock(m) == 0) return;
    grav_blocking_enter();
    pthread_mutex_lock(m);
    grav_blocking_leave();
}
static GRAV_UNUSED void grav_cond_wait(pthread_cond_t* c, pthread_mutex_t* m) {
    grav_blocking_enter();
    pthread_cond_wait(c, m);
    grav_blocking_leave();
}
static GRAV_UNUSED int grav_cond_timedwait(pthread_cond_t* c, pthread_mutex_t* m, const struct timespec* t) {
    grav_blocking_enter();
    int r = pthread_cond_timedwait(c, m, t);
    grav_blocking_leave();
    return r;
}
/* A safe point for a long-running thread (an event loop, a worker between jobs,
   a sleep): merges the objects other threads released and queued for this one to
   own (biased RC), and stops here if a cycle collector is waiting for it.
   Without one, a thread that never ends, runs a task or awaits keeps every such
   object, however many requests release them. */
static GRAV_UNUSED void grav_safepoint(void) {
#if GRAV_BIASED
    grav_brc_drain();
    if (GRAV_UNLIKELY(__atomic_load_n(&grav_stw_req, __ATOMIC_RELAXED))) grav_stw_park();
#endif
}
static inline void grav_release(void* o) {
    if (!o) return;
    struct GravObject* g = (struct GravObject*)o;
#if GRAV_BIASED
    if (GRAV_LIKELY(!grav_mt)) {                        /* one thread: count in __local */
        long long strong = (long long)(--g->__local) + GRAV_SH_COUNT(g->__shared);
        if (GRAV_UNLIKELY(strong == 0)) grav_obj_destroy(o);
        else grav_maybe_candidate(g, o);
        return;
    }
    if (GRAV_OWNER(g) == grav_tid_) {                   /* the owner: non-atomic */
        /* Its last reference while other threads hold some: listed before letting
           go (after it, they may free it), as any release that leaves it alive. */
        if (GRAV_LOCAL_GET(g) == 1 && GRAV_SH_COUNT(__atomic_load_n(&g->__shared, __ATOMIC_RELAXED)) > 0)
            grav_maybe_candidate(g, o);
        unsigned int left = GRAV_LOCAL_GET(g) - 1;      /* (read again: listing it may have retained it) */
        GRAV_LOCAL_SET(g, left);
        if (left == 0) grav_merge_zero_local(o);
        else grav_maybe_candidate(g, o);
        return;
    }
    if (__atomic_load_n(&g->__owner, __ATOMIC_ACQUIRE) != 0) {   /* non-owner of a biased object */
        /* dec_shared_dead may hand the object to the owner's merge queue and even
           free it (when the owner has exited), so `o` must not be touched again
           here when it returns 0: it is listed as a cycle candidate before, while
           our reference keeps it alive, unless that is plainly the last one. */
        if (grav_strong_guess(g) > 1) grav_maybe_candidate(g, o);
        if (grav_dec_shared_dead(o)) grav_obj_destroy(o);
        return;
    }
    /* Unbiased object (owner 0): its count lives in __shared and __local is
       frozen, so the total decides as it did before biasing was introduced. It is
       listed as a candidate before the decrement, while our reference still keeps
       it alive (after it, another thread may free it), when others hold it too;
       __local is read before it for the same reason. A count of 0 with __local 0 and
       no MERGED mark is an object its owner is merging at this moment: the owner's
       exchange finds the count at 0 and destroys it, so doing it here as well would
       free it twice. (An object that never had an owner keeps __local above 0.) */
    if (grav_strong_guess(g) > 1) grav_maybe_candidate(g, o);
    long long local = (long long)GRAV_LOCAL_GET(g);
    long long s = __atomic_sub_fetch(&g->__shared, GRAV_SH_ONE, __ATOMIC_ACQ_REL);
    if (GRAV_UNLIKELY(local + GRAV_SH_COUNT(s) == 0) &&
        GRAV_LIKELY(local != 0 || GRAV_SH_STATE(s) == GRAV_SH_MERGED)) grav_obj_destroy(o);
#else
    long long v;
    if (GRAV_LIKELY(!grav_mt)) v = --g->__rc;
    else v = __atomic_sub_fetch(&g->__rc, 1, __ATOMIC_ACQ_REL);
    if (GRAV_UNLIKELY(GRAV_RC_COUNT(v) == 0)) grav_obj_destroy(o);
    else if (!__atomic_load_n(&grav_gc_others, __ATOMIC_ACQUIRE) && !grav_gc_running &&
             g->__type && g->__type->visit)
        grav_gc_candidate(o);
#endif
}
/* `free(obj)`: run the destructor and release the fields now (once). */
static void grav_free_obj(void* o) {
    if (!o) return;
    long long before = __atomic_fetch_or(&((struct GravObject*)o)->__rc, GRAV_RC_DEAD, __ATOMIC_ACQ_REL);
    if (before & GRAV_RC_DEAD) return;
    grav_obj_teardown(o);
}
/* `free(obj)` in a program: as grav_free_obj, but other references may remain, and
   they must see an emptied object, not one whose raw buffer pointers and lengths
   (Array, Bytes, HashMap...) still name memory its destructor gave back. Its
   reference fields are null by now; its raw pointers are zeroed too. A class with
   an __emptied hook (the library's containers) has every field zeroed and becomes
   a new empty one, alive again: what is added to it later is released by its
   destructor at its real end. */
static GRAV_UNUSED void grav_free_user(void* o) {
    if (!o) return;
    struct GravObject* g = (struct GravObject*)o;
    if (GRAV_LIKELY(!grav_mt)) {
        if (g->__rc & GRAV_RC_DEAD) return;
        g->__rc |= GRAV_RC_DEAD;
    } else if (__atomic_fetch_or(&g->__rc, GRAV_RC_DEAD, __ATOMIC_ACQ_REL) & GRAV_RC_DEAD) return;
    grav_obj_teardown(o);
    const GravTypeInfo* t = g->__type;
    if (!t || !t->cleared) return;
    t->cleared(o);
    if (t->reusable) {
        if (GRAV_LIKELY(!grav_mt)) g->__rc &= ~GRAV_RC_DEAD;
        else __atomic_fetch_and(&g->__rc, ~GRAV_RC_DEAD, __ATOMIC_ACQ_REL);
    }
}
/* Unwinding out of a constructor: its object loses the creator's reference. When
   nobody else took one, its fields are released but its destructor never runs
   (the object was never fully built). */
static GRAV_UNUSED void grav_uw_unbuilt(void* p) {
    void* o = *(void**)p;
    long long v = __atomic_load_n(&((struct GravObject*)o)->__rc, __ATOMIC_ACQUIRE);
#if GRAV_BIASED
    if (grav_strong(o) == 1 && !(v & GRAV_RC_DEAD)) {
#else
    if (GRAV_RC_COUNT(v) == 1 && !(v & GRAV_RC_DEAD)) {
#endif
        __atomic_fetch_or(&((struct GravObject*)o)->__rc, GRAV_RC_DEAD, __ATOMIC_ACQ_REL);
        const GravTypeInfo* t = ((struct GravObject*)o)->__type;
        if (t && t->fields) t->fields(o);
    }
    grav_release(o);
}
/* Weak references (`weak` fields). */
static inline void grav_weak_retain(void* o) {
    if (!o) return;
    if (GRAV_LIKELY(!grav_mt)) ((struct GravObject*)o)->__rc += GRAV_RC_WEAK1;
    else __atomic_add_fetch(&((struct GravObject*)o)->__rc, GRAV_RC_WEAK1, __ATOMIC_RELAXED);
}
static inline void grav_weak_release(void* o) {
    if (!o) return;
    long long v;
    if (GRAV_LIKELY(!grav_mt)) v = (((struct GravObject*)o)->__rc -= GRAV_RC_WEAK1);
    else v = __atomic_sub_fetch(&((struct GravObject*)o)->__rc, GRAV_RC_WEAK1, __ATOMIC_ACQ_REL);
    if ((v & GRAV_RC_GONE) && GRAV_RC_WEAKS(v) == 0 && !(v & GRAV_RC_BUFFERED)) grav_obj_mem_free(o);
}
static void* grav_autorelease(void* o);
/* Read a weak reference: the object, held until the statement ends, or null
   once it is gone or disposed. Never revives an object that is being freed. */
static void* grav_weak_load(void* o) {
    if (!o) return 0;
#if GRAV_BIASED
    struct GravObject* g = (struct GravObject*)o;
    if (GRAV_LIKELY(!grav_mt)) {
        if ((g->__rc & (GRAV_RC_DEAD | GRAV_RC_GONE | GRAV_RC_DOOMED)) || grav_strong(o) <= 0) return 0;
        g->__local++;
        return grav_autorelease(o);
    }
    /* Revive atomically on the shared count; the object is alive while not
       disposed and the strong count (frozen owner-local plus shared) is positive. */
    long long s = __atomic_load_n(&g->__shared, __ATOMIC_ACQUIRE);
    for (;;) {
        long long rcv = __atomic_load_n(&g->__rc, __ATOMIC_ACQUIRE);
        if ((rcv & (GRAV_RC_DEAD | GRAV_RC_GONE | GRAV_RC_DOOMED)) ||
            (long long)g->__local + GRAV_SH_COUNT(s) <= 0)
            return 0;
        if (__atomic_compare_exchange_n(&g->__shared, &s, s + GRAV_SH_ONE, 1,
                                        __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            return grav_autorelease(o);
    }
#else
    long long* rc = &((struct GravObject*)o)->__rc;
    if (GRAV_LIKELY(!grav_mt)) {
        if ((*rc & (GRAV_RC_DEAD | GRAV_RC_GONE)) || GRAV_RC_COUNT(*rc) == 0) return 0;
        ++*rc;
        return grav_autorelease(o);
    }
    long long v = __atomic_load_n(rc, __ATOMIC_ACQUIRE);
    for (;;) {
        if ((v & (GRAV_RC_DEAD | GRAV_RC_GONE)) || GRAV_RC_COUNT(v) == 0) return 0;
        if (__atomic_compare_exchange_n(rc, &v, v + 1, 1, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            return grav_autorelease(o);
    }
#endif
}
static inline GravFn grav_fn_retain(GravFn f) { grav_retain(f.env); return f; }
/* A call through a function value that can be replaced while it runs holds its
   environment (see emitFnCall). Letting go puts the count back as it was, so it
   skips grav_release's cycle-candidate bookkeeping unless it is the last. */
static inline void grav_fn_unhold(void* o) {
    struct GravObject* g = (struct GravObject*)o;
#if GRAV_BIASED
    if (GRAV_LIKELY(!grav_mt) && (long long)g->__local + GRAV_SH_COUNT(g->__shared) > 1) { g->__local--; return; }
#else
    if (GRAV_LIKELY(!grav_mt) && GRAV_RC_COUNT(g->__rc) > 1) { g->__rc--; return; }
#endif
    grav_release(o);
}
static inline void grav_fn_release(GravFn f) { grav_release(f.env); }
static inline struct GravIface grav_iface_retain(struct GravIface i) { grav_retain(i.obj); return i; }
static inline void grav_iface_release(struct GravIface i) { grav_release(i.obj); }
/* Unwind release functions (see grav_uw_push), by the local's C type. */
static GRAV_UNUSED void grav_uw_obj(void* p) { grav_release(*(void**)p); }
/* A stack-promoted object (see escape analysis): dispose it (destructor + field
   release, once) without freeing — its storage is the C frame's, not the heap's. */
static GRAV_UNUSED void grav_uw_stack(void* p) { grav_free_obj(*(void**)p); }
/* A stack-promoted object whose constructor threw: release the fields it managed
   to set (destructor skipped — never fully built), no free, once. */
static GRAV_UNUSED void grav_uw_stack_unbuilt(void* p) {
    void* o = *(void**)p;
    long long v = __atomic_load_n(&((struct GravObject*)o)->__rc, __ATOMIC_ACQUIRE);
    if (!(v & GRAV_RC_DEAD)) {
        __atomic_fetch_or(&((struct GravObject*)o)->__rc, GRAV_RC_DEAD, __ATOMIC_ACQ_REL);
        const GravTypeInfo* t = ((struct GravObject*)o)->__type;
        if (t && t->fields) t->fields(o);
    }
}
static GRAV_UNUSED void grav_uw_fn(void* p) { grav_fn_release(*(GravFn*)p); }
static GRAV_UNUSED void grav_uw_iface(void* p) { grav_iface_release(*(struct GravIface*)p); }

/* ---- Heap strings -----------------------------------------------------------
   Strings are `const char*`. Literals, strings from C (getenv, strerror, static
   buffers) and Grav-built strings look alike, so Grav builds its strings in a
   reserved address range, each behind a 16-byte header: a reference count and a
   check word tying the header to its address. A pointer is a counted string only
   if it lies in the range AND its header checks out; anything else (a literal, a
   C string, a pointer into the middle of a string) is permanent: retain and
   release do nothing, so an unrecognized string can leak but never be freed.
   Blocks come in size classes; freed blocks go to a per-thread cache (no lock),
   which spills to a shared list when it grows large. */
/* len caches strlen (-1 until first asked, or past 2 GiB): strings never change once
   Grav code holds them, so `s.length` and `s[i]` cost O(1) instead of a scan. */
/* hash caches the string's hash for hash maps (high bit set once computed). */
typedef struct GravStrHdr { int rc; int len; unsigned int meta; unsigned int hash; } GravStrHdr;
#define GRAV_SCLASSES 34
static size_t grav_ssize[GRAV_SCLASSES];
static char* grav_sbase = 0;            /* reserved range [grav_sbase, grav_slimit) */
static char* grav_slimit = 0;
static char* grav_sbump = 0;            /* next unused byte */
static char* grav_scommit = 0;          /* end of the committed (readable) part */
static unsigned long long grav_skey = 0;
static pthread_mutex_t grav_slock = PTHREAD_MUTEX_INITIALIZER;
static void* grav_sshared[GRAV_SCLASSES];       /* shared free lists (under grav_slock) */
static _Thread_local void* grav_scache[GRAV_SCLASSES];
static _Thread_local int grav_scache_n[GRAV_SCLASSES];
static int grav_sinit_done = 0;
static long long grav_str_nlive = 0;     /* counted strings alive (diagnostics) */
static GRAV_UNUSED long long grav_str_live(void) { return __atomic_load_n(&grav_str_nlive, __ATOMIC_RELAXED); }
static void grav_sinit(void) {
    pthread_mutex_lock(&grav_slock);
    if (!grav_sinit_done) {
        static const size_t small[] = {32, 48, 64, 96, 128, 192, 256, 384, 512, 768, 1024, 1536,
                                       2048, 3072, 4096, 8192, 16384, 32768, 65536, 131072};
        int k = 0;
        for (; k < 20; k++) grav_ssize[k] = small[k];
        for (size_t z = 262144; k < GRAV_SCLASSES; k++, z *= 2) grav_ssize[k] = z;
        for (int shift = 38; shift >= 30 && !grav_sbase; shift--) {   /* 256 GiB .. 1 GiB of address space */
            void* p = mmap(0, (size_t)1 << shift, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
            if (p != MAP_FAILED) { grav_slimit = (char*)p + ((size_t)1 << shift); __atomic_store_n(&grav_sbase, (char*)p, __ATOMIC_RELEASE); }
        }
        grav_scommit = grav_sbase;
        __atomic_store_n(&grav_sbump, grav_sbase, __ATOMIC_RELEASE);
        grav_skey = ((unsigned long long)(uintptr_t)&grav_skey * 0x9E3779B97F4A7C15ULL) ^ (unsigned long long)getpid() ^ 0x5bd1e995ULL;
        __atomic_store_n(&grav_sinit_done, 1, __ATOMIC_RELEASE);
    }
    pthread_mutex_unlock(&grav_slock);
}
/* The check word: 24 bits derived from the header's address and a per-process
   key, then the size class. */
static inline unsigned int grav_smeta(const GravStrHdr* h, int cls) {
    unsigned long long x = (((unsigned long long)(uintptr_t)h) ^ grav_skey) * 0x9E3779B97F4A7C15ULL;
    return ((unsigned int)(x >> 40) << 8) | (unsigned int)cls;
}
static inline GravStrHdr* grav_shdr(const char* s) {
    /* The range only grows (under grav_slock); a string reaching this thread came
       through synchronization, so even a relaxed read covers it. */
    char* base = __atomic_load_n(&grav_sbase, __ATOMIC_RELAXED);
    uintptr_t off = (uintptr_t)s - (uintptr_t)base;          /* the header must lie inside the used range */
    if (off < sizeof(GravStrHdr) || off >= (uintptr_t)(__atomic_load_n(&grav_sbump, __ATOMIC_RELAXED) - base) || ((uintptr_t)s & 15)) return 0;
    GravStrHdr* h = (GravStrHdr*)(s - sizeof(GravStrHdr));
    int cls = (int)(h->meta & 0xff);
    if (cls >= GRAV_SCLASSES || h->meta != grav_smeta(h, cls)) return 0;
    return h;
}
/* Fills this thread's empty cache for `cls` with a batch of blocks under one
   lock: up to 32 from the shared free list, else a run of fresh blocks carved
   from the range (small classes; one block for large ones). */
static void grav_srefill(int cls) {
    int want = cls < 8 ? 32 : cls < 14 ? 8 : 1;
    pthread_mutex_lock(&grav_slock);
    for (int k = 0; k < want && grav_sshared[cls]; k++) {
        void* h = grav_sshared[cls];
        grav_sshared[cls] = *(void**)((GravStrHdr*)h + 1);
        *(void**)((GravStrHdr*)h + 1) = grav_scache[cls];
        grav_scache[cls] = h;
        grav_scache_n[cls]++;
    }
    if (!grav_scache[cls]) {
        size_t size = grav_ssize[cls];
        size_t room = (size_t)(grav_slimit - grav_sbump) / size;
        int n = (size_t)want < room ? want : (int)room;
        if (n > 0) {
            char* end = grav_sbump + (size_t)n * size;
            if (end > grav_scommit) {          /* commit in 4 MiB steps (or the whole run) */
                size_t step = (size_t)(end - grav_scommit);
                if (step < ((size_t)4 << 20)) step = (size_t)4 << 20;
                step = (step + 4095) & ~(size_t)4095;     /* whole pages: mprotect needs an aligned start next time */
                if ((size_t)(grav_slimit - grav_scommit) < step) step = (size_t)(grav_slimit - grav_scommit);
                if (mprotect(grav_scommit, step, PROT_READ | PROT_WRITE) == 0) grav_scommit += step;
            }
            if (end > grav_scommit) n = (int)((size_t)(grav_scommit - grav_sbump) / size);
            char* first = grav_sbump;
            if (n > 0) __atomic_store_n(&grav_sbump, first + (size_t)n * size, __ATOMIC_RELEASE);
            for (int k = n - 1; k >= 0; k--) {     /* in address order once popped */
                GravStrHdr* h = (GravStrHdr*)(first + (size_t)k * size);
                h->meta = 0;                       /* not a string until handed out */
                *(void**)(h + 1) = grav_scache[cls];
                grav_scache[cls] = h;
                grav_scache_n[cls]++;
            }
        }
    }
    pthread_mutex_unlock(&grav_slock);
}
/* A fresh counted string with room for n bytes plus a terminator (count 1). Falls
   back to malloc (a permanent string) if the reserved range is unavailable. */
static char* grav_str_new(size_t n) {
    if (GRAV_UNLIKELY(!__atomic_load_n(&grav_sinit_done, __ATOMIC_ACQUIRE))) grav_sinit();
    size_t need = n + 1 + sizeof(GravStrHdr);
    int cls = 0;
    while (cls < GRAV_SCLASSES && grav_ssize[cls] < need) cls++;
    GravStrHdr* h = 0;
    if (cls < GRAV_SCLASSES && grav_sbase) {
        if (!grav_scache[cls]) grav_srefill(cls);
        if (grav_scache[cls]) {
            h = (GravStrHdr*)grav_scache[cls];
            grav_scache[cls] = *(void**)(h + 1);
            grav_scache_n[cls]--;
        }
    }
    if (!h) {
        char* m = (char*)malloc(n + 1);           /* permanent: never counted, never freed */
        if (GRAV_UNLIKELY(!m)) grav_panic("out of memory");
        return m;
    }
    h->rc = 1;
    h->len = -1;
    h->meta = grav_smeta(h, cls);
    h->hash = 0;
    if (GRAV_LIKELY(!grav_mt)) grav_str_nlive++;
    else __atomic_add_fetch(&grav_str_nlive, 1, __ATOMIC_RELAXED);
    char* s = (char*)(h + 1);
    s[0] = 0;
    return s;
}
#if defined(__SANITIZE_ADDRESS__)
#define GRAV_STR_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define GRAV_STR_ASAN 1
#endif
#endif
#ifdef GRAV_STR_ASAN
void __asan_poison_memory_region(void const volatile* addr, size_t size);
#endif
static void grav_sblock_free(GravStrHdr* h) {
    int cls = (int)(h->meta & 0xff);
    if (GRAV_LIKELY(!grav_mt)) grav_str_nlive--;
    else __atomic_sub_fetch(&grav_str_nlive, 1, __ATOMIC_RELAXED);
    h->meta = 0;                                  /* no longer a valid string */
#ifdef GRAV_STR_ASAN
    /* --sanitize: never reuse a freed string, and make any later access an error */
    __asan_poison_memory_region(h, grav_ssize[cls]);
    return;
#endif
    if (cls >= 20) madvise((char*)h + 4096, grav_ssize[cls] - 4096, MADV_DONTNEED); /* give large blocks' pages back */
    if (grav_scache_n[cls] < 256 || cls >= 20) {
        if (cls >= 20) {                          /* large blocks: always shared */
            pthread_mutex_lock(&grav_slock);
            *(void**)(h + 1) = grav_sshared[cls];
            grav_sshared[cls] = h;
            pthread_mutex_unlock(&grav_slock);
            return;
        }
        *(void**)(h + 1) = grav_scache[cls];
        grav_scache[cls] = h;
        grav_scache_n[cls]++;
        return;
    }
    /* The cache is full: hand it and half its blocks to the shared list in one lock. */
    *(void**)(h + 1) = grav_scache[cls];
    grav_scache[cls] = h;
    grav_scache_n[cls]++;
    void* first = grav_scache[cls];
    void* last = first;
    int moved = 1;
    while (moved < 128 && *(void**)((GravStrHdr*)last + 1)) { last = *(void**)((GravStrHdr*)last + 1); moved++; }
    grav_scache[cls] = *(void**)((GravStrHdr*)last + 1);
    grav_scache_n[cls] -= moved;
    pthread_mutex_lock(&grav_slock);
    *(void**)((GravStrHdr*)last + 1) = grav_sshared[cls];
    grav_sshared[cls] = first;
    pthread_mutex_unlock(&grav_slock);
}
/* For C helpers in libraries: a buffer of `bytes` bytes (terminator included)
   that becomes a counted string, and growing one. */
static char* grav_str_alloc(size_t bytes) { return grav_str_new(bytes ? bytes - 1 : 0); }
static char* grav_str_realloc(char* s, size_t n);
static char* grav_str_grow(char* s, size_t bytes) { return grav_str_realloc(s, bytes ? bytes - 1 : 0); }
/* Free a counted string outright (an unshared buffer a C helper is discarding). */
static void grav_str_free(const char* s) {
    GravStrHdr* h = s ? grav_shdr(s) : 0;
    if (h) grav_sblock_free(h);
}
/* Grow a string buffer a C helper is filling (only it holds the string). */
static char* grav_str_realloc(char* s, size_t n) {
    if (!s) return grav_str_new(n);
    GravStrHdr* h = grav_shdr(s);
    if (h && grav_ssize[h->meta & 0xff] >= n + 1 + sizeof(GravStrHdr)) { h->len = -1; h->hash = 0; return s; }
    char* r = grav_str_new(n);
    size_t old = h ? grav_ssize[h->meta & 0xff] - sizeof(GravStrHdr) : strlen(s) + 1;
    memcpy(r, s, old < n + 1 ? old : n + 1);
    if (h) grav_sblock_free(h);
    return r;
}
/* A string's hash for hash maps (FNV-1a, 31 bits): cached in a counted string's
   header after the first call, so a key is hashed once however often it is looked
   up or rehashed. */
static inline long long grav_str_hash(const char* s) {
    GravStrHdr* h = grav_shdr(s);
    if (h) {
        unsigned int c = __atomic_load_n(&h->hash, __ATOMIC_RELAXED);
        if (c & 0x80000000u) return (long long)(c & 0x7fffffffu);
    }
    unsigned long long v = 1469598103934665603ULL;
    for (const unsigned char* p = (const unsigned char*)s; *p; p++) { v ^= *p; v *= 1099511628211ULL; }
    unsigned int r = (unsigned int)(v & 0x7fffffffu);
    if (h) __atomic_store_n(&h->hash, r | 0x80000000u, __ATOMIC_RELAXED);
    return (long long)r;
}
/* The length of a string in bytes: cached in a counted string's header after the
   first call; a scan for literals and C strings. */
static inline long long grav_str_len(const char* s) {
    GravStrHdr* h = grav_shdr(s);
    if (!h) return (long long)strlen(s);
    int n = __atomic_load_n(&h->len, __ATOMIC_RELAXED);
    if (n >= 0) return n;
    size_t m = strlen(s);
    if (m < 0x7fffffff) __atomic_store_n(&h->len, (int)m, __ATOMIC_RELAXED);
    return (long long)m;
}
/* A counted copy of a malloc'd buffer the caller owns (the buffer is freed). */
static const char* grav_str_take(char* m) {
    if (!m) return "";
    size_t n = strlen(m);
    char* r = grav_str_new(n);
    memcpy(r, m, n + 1);
    free(m);
    return r;
}
static inline const char* grav_str_retain(const char* s) {
    GravStrHdr* h = s ? grav_shdr(s) : 0;
    if (h) {
        if (GRAV_LIKELY(!grav_mt)) h->rc++;
        else __atomic_add_fetch(&h->rc, 1, __ATOMIC_RELAXED);
    }
    return s;
}
static inline void grav_str_release(const char* s) {
    GravStrHdr* h = s ? grav_shdr(s) : 0;
    if (!h) return;
    long long v;
    if (GRAV_LIKELY(!grav_mt)) v = --h->rc;
    else v = __atomic_sub_fetch(&h->rc, 1, __ATOMIC_ACQ_REL);
    if (v == 0) grav_sblock_free(h);
}
static GRAV_UNUSED void grav_uw_str(void* p) { grav_str_release(*(const char**)p); }

/* The release list: results of calls and constructors used inside an expression
   are borrowed until the statement ends, then released together. Per thread; a
   statement records the depth before it runs and releases back to it after, so
   an exception's skipped releases are made by whoever handles it. */
static _Thread_local void** grav_pool = 0;
static _Thread_local size_t grav_pool_top = 0;
static _Thread_local size_t grav_pool_cap = 0;
static void grav_pool_grow(void) {
    grav_pool_cap = grav_pool_cap ? grav_pool_cap * 2 : 64;
    grav_pool = (void**)realloc(grav_pool, grav_pool_cap * sizeof(void*));
    if (!grav_pool) abort();
}
static inline void* grav_autorelease(void* o) {
    if (!o) return o;
    if (GRAV_UNLIKELY(grav_pool_top == grav_pool_cap)) grav_pool_grow();
    grav_pool[grav_pool_top++] = o;
    return o;
}
/* Releases a string whose header was validated when it was put on the list. */
static inline void grav_str_release_hdr(GravStrHdr* h) {
    long long v;
    if (GRAV_LIKELY(!grav_mt)) v = --h->rc;
    else v = __atomic_sub_fetch(&h->rc, 1, __ATOMIC_ACQ_REL);
    if (v == 0) grav_sblock_free(h);
}
/* Release-list entries: an object, a string's header (tag 1), or a boxed copy of
   a value struct with references (tag 2: its release function and bytes). */
typedef struct GravBox { void (*rel)(void*); long long data[]; } GravBox;
static size_t grav_gc_collect(void);
static void grav_gc_check(void);
static void grav_task_release_p(void* t);   /* (an async task record: tag 3) */
static void grav_pool_drain_slow(size_t mark) {
#if GRAV_BIASED
    if (GRAV_UNLIKELY(__atomic_load_n(&grav_stw_req, __ATOMIC_RELAXED))) grav_stw_park();   /* (a safe point) */
#endif
    if (GRAV_UNLIKELY(grav_gc_nroots >= grav_gc_threshold)) grav_gc_check();
    while (grav_pool_top > mark) {
        void* p = grav_pool[--grav_pool_top];
        uintptr_t tag = (uintptr_t)p & 3;
        if (tag == 1) grav_str_release_hdr((GravStrHdr*)((uintptr_t)p & ~(uintptr_t)3));
        else if (tag == 2) {
            GravBox* b = (GravBox*)((uintptr_t)p & ~(uintptr_t)3);
            b->rel(b->data);
            free(b);
        } else if (tag == 3) grav_task_release_p((void*)((uintptr_t)p & ~(uintptr_t)3));
        else grav_release(p);
    }
}
/* After each statement: usually there is nothing to release. */
static inline void grav_pool_drain(size_t mark) {
    if (grav_pool_top > mark || GRAV_UNLIKELY(grav_gc_nroots >= grav_gc_threshold)) grav_pool_drain_slow(mark);
}
/* ---- Cycle collector (trial deletion, after Bacon & Rajan) -------------------
   Reference counting alone never frees objects that refer to each other. From
   the candidates, subtract every reference that comes from inside the candidate
   graph (gray); what still has references is reachable from outside and gets them
   back (black); what drops to zero is garbage (white). White objects get their
   real counts back, are held, disposed (destructors run, fields released) and then
   released, so ordinary reference counting frees them. It runs only while this is
   the only thread touching objects; with other threads or async tasks running,
   candidates are not even recorded. */
static __thread void (*grav_gc_cb)(void*) = 0;   /* (per thread: Mem walks with it too) */
static void** grav_gc_stack = 0;
static size_t grav_gc_sn = 0, grav_gc_scap = 0;
static void grav_gc_push(void* o) {
    if (grav_gc_sn == grav_gc_scap) {
        grav_gc_scap = grav_gc_scap ? grav_gc_scap * 2 : 1024;
        grav_gc_stack = (void**)realloc(grav_gc_stack, grav_gc_scap * sizeof(void*));
        if (!grav_gc_stack) abort();
    }
    grav_gc_stack[grav_gc_sn++] = o;
}
static GRAV_UNUSED void grav_gc_visit(void* o) { if (o) grav_gc_cb(o); }
static inline long long* grav_gc_rc(void* o) { return &((struct GravObject*)o)->__rc; }
static inline int grav_gc_color(void* o) { return GRAV_RC_COLOR(*grav_gc_rc(o)); }
static inline void grav_gc_paint(void* o, int c) { long long* rc = grav_gc_rc(o); *rc = (*rc & ~(3LL << 56)) | ((long long)c << 56); }
/* The collector works on the full strong count. It runs only while quiescent
   (no other threads touch objects), so it folds each object's shared count into
   the owner-local count once (idempotent: a folded shared count is zero) and
   then does trial deletion on __local. Survivors keep the folded count; new
   cross-thread references accumulate in __shared again afterwards. */
#if GRAV_BIASED
static inline void grav_gc_fold(void* o) {
    struct GravObject* g = (struct GravObject*)o;
    long long c = GRAV_SH_COUNT(g->__shared);
    if (c) { g->__local = (unsigned)((long long)g->__local + c); g->__shared &= 3; }
}
/* Trial deletion works on the biased owner-local count (the shared count has been
   folded in). When not biased, it works on the strong count in __rc directly. */
#define GRAV_GC_STRONG(t)     ((long long)((struct GravObject*)(t))->__local)
#define GRAV_GC_STRONG_INC(t) (++((struct GravObject*)(t))->__local)
#define GRAV_GC_STRONG_DEC(t) (--((struct GravObject*)(t))->__local)
#else
static inline void grav_gc_fold(void* o) { (void)o; }   /* no shared count to fold */
#define GRAV_GC_STRONG(t)     (GRAV_RC_COUNT(*grav_gc_rc(t)))
#define GRAV_GC_STRONG_INC(t) (++*grav_gc_rc(t))
#define GRAV_GC_STRONG_DEC(t) (--*grav_gc_rc(t))
#endif
static void grav_gc_children(void* o, void (*cb)(void*)) {
    const GravTypeInfo* t = ((struct GravObject*)o)->__type;
    if (!t || !t->visit || (*grav_gc_rc(o) & GRAV_RC_DEAD)) return; /* disposed: holds nothing */
    grav_gc_fold(o);
    grav_gc_cb = cb;
    t->visit(o);
}
static size_t grav_gc_work = 0;           /* objects the last pass traversed */
static void grav_gc_gray_child(void* t) { grav_gc_fold(t); GRAV_GC_STRONG_DEC(t); if (grav_gc_color(t) != GRAV_GRAY) { grav_gc_paint(t, GRAV_GRAY); grav_gc_push(t); grav_gc_work++; } }
static void grav_gc_black_child(void* t) { grav_gc_fold(t); GRAV_GC_STRONG_INC(t); if (grav_gc_color(t) != GRAV_BLACK) { grav_gc_paint(t, GRAV_BLACK); grav_gc_push(t); } }
static void grav_gc_scan_child(void* t) { grav_gc_push(t); }
static void grav_gc_white_child(void* t) { if (grav_gc_color(t) == GRAV_WHITE) { grav_gc_paint(t, GRAV_BLACK); grav_gc_push(t); } }
static void grav_gc_restore_child(void* t) { grav_gc_fold(t); GRAV_GC_STRONG_INC(t); }
static void grav_gc_scan_black(void* o) {
    size_t base = grav_gc_sn;
    grav_gc_paint(o, GRAV_BLACK);
    grav_gc_push(o);
    while (grav_gc_sn > base) grav_gc_children(grav_gc_stack[--grav_gc_sn], grav_gc_black_child);
}
/* Disposal order: an object before what it holds. A depth-first walk of the
   references among the garbage lists each object after everything it reaches
   (post-order); disposing in the reverse runs a destructor while the objects it
   refers to are still whole, as plain reference counting would (a connection's
   destructor walking its statement cache must not find the cache torn down).
   Only inside a true cycle can an object meet one already disposed. */
static void grav_gc_order_child(void* t) { if (grav_gc_color(t) == GRAV_PURPLE) grav_gc_push(t); }
static void grav_gc_order(void** white, size_t nw) {
    if (nw < 2) return;
    for (size_t i = 0; i < nw; i++) grav_gc_paint(white[i], GRAV_PURPLE);      /* garbage, not yet walked */
    void** post = (void**)malloc(nw * sizeof(void*));
    if (!post) abort();
    size_t np = 0;
    for (size_t i = 0; i < nw; i++) {
        if (grav_gc_color(white[i]) != GRAV_PURPLE) continue;
        grav_gc_push(white[i]);
        while (grav_gc_sn) {
            void* o = grav_gc_stack[grav_gc_sn - 1];
            int c = grav_gc_color(o);
            if (c == GRAV_PURPLE) { grav_gc_paint(o, GRAV_GRAY); grav_gc_children(o, grav_gc_order_child); }
            else {
                grav_gc_sn--;
                if (c == GRAV_GRAY) { grav_gc_paint(o, GRAV_BLACK); post[np++] = o; }   /* (a second copy: already done) */
            }
        }
    }
    for (size_t i = 0; i < np; i++) white[i] = post[np - 1 - i];
    free(post);
}
#if GRAV_BIASED
/* With other threads stopped: their candidates (and ended threads') join ours. */
static void grav_gc_take(void** from, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (!grav_gc_room()) {                          /* no room: forget it as a candidate */
            long long* rc = &((struct GravObject*)from[i])->__rc;
            *rc &= ~GRAV_RC_BUFFERED;
            if ((*rc & GRAV_RC_GONE) && GRAV_RC_WEAKS(*rc) == 0) grav_obj_mem_free(from[i]);
            continue;
        }
        grav_gc_roots[grav_gc_nroots++] = from[i];
    }
}
static void grav_gc_gather(void) {
    pthread_mutex_lock(&grav_brc_reglock);
    for (GravBrc* b = grav_brc_reg; b; b = b->rnext) {
        if (b == grav_brc || !b->gc_roots) continue;
        grav_gc_take(*b->gc_roots, *b->gc_nroots);
        *b->gc_nroots = 0;
    }
    grav_gc_take(grav_gc_orphans, grav_gc_norphans);
    grav_gc_norphans = 0;
    pthread_mutex_unlock(&grav_brc_reglock);
}
/* Every thread's next threshold: the pass's waste shared out, so that the
   candidates of all of them together, not of each, pay for the next pass. */
static void grav_gc_set_threshold(size_t wasted) {
    pthread_mutex_lock(&grav_brc_reglock);
    size_t n = 0;
    for (GravBrc* b = grav_brc_reg; b; b = b->rnext) n++;
    size_t t = n ? wasted * 2 / n : wasted * 2;
    if (t < 10000) t = 10000;
    for (GravBrc* b = grav_brc_reg; b; b = b->rnext) if (b->gc_collect_at) { *b->gc_collect_at = t; *b->gc_threshold = GRAV_GC_COMPACT_EVERY; }
    pthread_mutex_unlock(&grav_brc_reglock);
    grav_gc_collect_at = t; grav_gc_threshold = GRAV_GC_COMPACT_EVERY;
}
#endif
/* After a statement, when this thread's list reached its threshold: compact it,
   and collect when enough live candidates remain. */
static void grav_gc_check(void) {
    if (grav_gc_inside || grav_destroying) return;
    grav_gc_compact();
    if (grav_gc_nroots < grav_gc_collect_at) {
        size_t next = grav_gc_nroots + GRAV_GC_COMPACT_EVERY;
        grav_gc_threshold = grav_gc_collect_at < next ? grav_gc_collect_at : next;
        return;
    }
    grav_gc_collect();
}
static size_t grav_gc_collect(void) {
#if GRAV_BIASED
    if (grav_gc_inside || grav_destroying) return 0;
    /* With other threads: stop them first (they may be at work on these objects). */
    int world = __atomic_load_n(&grav_mt, __ATOMIC_ACQUIRE);
    if (world) {
        (void)grav_my_tid();                            /* (registered, so not waited for) */
        if (!grav_stw_begin()) {
            /* Not now: try again after as many more candidates. */
            if (grav_gc_nroots >= grav_gc_collect_at) grav_gc_collect_at = grav_gc_nroots * 2;
            grav_gc_threshold = grav_gc_nroots + GRAV_GC_COMPACT_EVERY;
            return 0;
        }
        grav_gc_gather();
    }
#else
    if (grav_gc_inside || __atomic_load_n(&grav_gc_others, __ATOMIC_ACQUIRE) || grav_destroying) return 0;
#endif
    grav_gc_inside = 1;
    grav_gc_running = 1;
    size_t k = 0;
    /* 1. Keep the live candidates; forget the rest (freeing the ones that died meanwhile). */
    for (size_t i = 0; i < grav_gc_nroots; i++) {
        void* o = grav_gc_roots[i];
        long long* rc = grav_gc_rc(o);
        *rc &= ~GRAV_RC_BUFFERED;
        if (*rc & GRAV_RC_GONE) { if (GRAV_RC_WEAKS(*rc) == 0) grav_obj_mem_free(o); continue; }
        grav_gc_fold(o);
        if (GRAV_GC_STRONG(o) == 0 || (*rc & GRAV_RC_DEAD)) { grav_gc_paint(o, GRAV_BLACK); continue; }
        grav_gc_roots[k++] = o;
    }
    grav_gc_nroots = k;
    grav_gc_work = k;
    /* 2. Gray: take away the references from inside the graph. */
    for (size_t i = 0; i < k; i++) {
        void* o = grav_gc_roots[i];
        if (grav_gc_color(o) == GRAV_GRAY) continue;
        grav_gc_paint(o, GRAV_GRAY);
        grav_gc_push(o);
        while (grav_gc_sn) grav_gc_children(grav_gc_stack[--grav_gc_sn], grav_gc_gray_child);
    }
    /* 3. Scan: still referenced -> black (references given back), else white. */
    for (size_t i = 0; i < k; i++) {
        grav_gc_push(grav_gc_roots[i]);
        while (grav_gc_sn) {
            void* o = grav_gc_stack[--grav_gc_sn];
            if (grav_gc_color(o) != GRAV_GRAY) continue;
            if (GRAV_GC_STRONG(o) > 0) { grav_gc_scan_black(o); continue; }
            grav_gc_paint(o, GRAV_WHITE);
            grav_gc_children(o, grav_gc_scan_child);
        }
    }
    /* 4. Gather the white objects (painted black as they are taken). */
    void** white = 0; size_t nw = 0, cw = 0;
    for (size_t i = 0; i < k; i++) {
        void* r = grav_gc_roots[i];
        if (grav_gc_color(r) != GRAV_WHITE) { grav_gc_paint(r, GRAV_BLACK); continue; }
        grav_gc_paint(r, GRAV_BLACK);
        grav_gc_push(r);
        while (grav_gc_sn) {
            void* o = grav_gc_stack[--grav_gc_sn];
            if (nw == cw) { cw = cw ? cw * 2 : 256; white = (void**)realloc(white, cw * sizeof(void*)); if (!white) abort(); }
            white[nw++] = o;
            grav_gc_children(o, grav_gc_white_child);
        }
    }
    grav_gc_nroots = 0;
    grav_gc_order(white, nw);
    /* 5. Give the garbage its real counts back, hold it, dispose of it (holders
       first), let go. */
    for (size_t i = 0; i < nw; i++) grav_gc_children(white[i], grav_gc_restore_child);
    for (size_t i = 0; i < nw; i++) GRAV_GC_STRONG_INC(white[i]);
    size_t wasted = grav_gc_work > nw ? grav_gc_work - nw : 0;   /* traversed but still alive */
    /* Nothing outside the garbage refers to it, but a weak reference could still
       revive it once other threads run again: mark it first (disposing of it
       does not list it as a candidate either). */
    for (size_t i = 0; i < nw; i++) *grav_gc_rc(white[i]) |= GRAV_RC_DOOMED;
#if GRAV_BIASED
    if (world) {
        /* Destructors run after the others resume (one may wait for a lock a
           stopped thread holds). */
        grav_gc_set_threshold(wasted);
        grav_stw_end();
    }
#endif
    /* The walk is over: what disposing of the garbage lets go of is listed again
       (a live object it held may now be held only by another unlisted cycle). */
    grav_gc_running = 0;
    for (size_t i = 0; i < nw; i++) grav_free_obj(white[i]);
    for (size_t i = 0; i < nw; i++) grav_release(white[i]);
    free(white);
    /* The next pass waits for twice as many candidates as this one traversed, so
       collecting costs at most a constant per candidate (walking a long list
       that is still in use does not make every pass re-walk it). What a pass
       frees does not count against it: productive passes keep the pace. */
#if GRAV_BIASED
    if (!world)
#endif
    { grav_gc_collect_at = wasted * 2 > 10000 ? wasted * 2 : 10000; grav_gc_threshold = GRAV_GC_COMPACT_EVERY; }
    grav_gc_inside = 0;
    return nw;
}
static void grav_autorelease_box(void (*rel)(void*), const void* v, size_t n) {
    GravBox* b = (GravBox*)grav_alloc(sizeof(GravBox) + n);
    b->rel = rel;
    memcpy(b->data, v, n);
    grav_autorelease((void*)((uintptr_t)b | 2));
}
/* `f(a, b, ...xs)` where f collects them all: the collected arguments side by side.
   `small` holds the ones before xs and has room for `cap`; more get a block of their own
   on the release list, so it is freed with the statement's temporaries. */
static void grav_spread_done(void* p) { (void)p; }
static GRAV_UNUSED void* grav_spread_room(void* small, int cap, int before, int n, size_t size) {
    if (n <= cap - before) return small;
    GravBox* b = (GravBox*)grav_alloc(sizeof(GravBox) + ((size_t)before + (size_t)n) * size);
    b->rel = grav_spread_done;
    memcpy(b->data, small, (size_t)before * size);
    grav_autorelease((void*)((uintptr_t)b | 2));
    return b->data;
}
static GRAV_UNUSED void* grav_spread(void* small, int cap, int before, const void* xs, int n, size_t size) {
    char* out = (char*)grav_spread_room(small, cap, before, n, size);
    if (n > 0) memcpy(out + (size_t)before * size, xs, (size_t)n * size);
    return out;
}
/* A thread is ending: release what it still holds and give back its per-thread
   buffers (release list, destruction queue, cached string blocks), so threads
   that come and go (one per HTTP connection) leave nothing behind. */
static void grav_thread_end(void) {
#if GRAV_BIASED
    /* Biased RC: merge anything other threads queued for us, then leave the
       registry so a later enqueuer merges our objects directly instead of
       looking for a thread that is gone. Loop in case more arrives mid-exit. */
    /* What it still holds goes first, while a collector can still stop it:
       after it leaves the registry it touches no object. */
    grav_pool_drain(0);
    GravBrc* b = grav_brc;
    if (b) {
        for (;;) {
            grav_brc_drain();
            pthread_mutex_lock(&grav_brc_reglock);
            pthread_mutex_lock(&b->mu);
            if (b->qn == 0) {
                b->gone = 1;
                GravBrc** pp = &grav_brc_reg;
                while (*pp && *pp != b) pp = &(*pp)->rnext;
                if (*pp) *pp = b->rnext;
                /* Its cycle candidates wait for the next collection. */
                if (grav_gc_nroots) {
                    size_t need = grav_gc_norphans + grav_gc_nroots;
                    if (need > grav_gc_corphans) {
                        size_t cap = grav_gc_corphans ? grav_gc_corphans : 1024;
                        while (cap < need) cap *= 2;
                        void** n = (void**)realloc(grav_gc_orphans, cap * sizeof(void*));
                        if (n) { grav_gc_orphans = n; grav_gc_corphans = cap; }
                    }
                    if (need <= grav_gc_corphans) {
                        memcpy(grav_gc_orphans + grav_gc_norphans, grav_gc_roots, grav_gc_nroots * sizeof(void*));
                        grav_gc_norphans = need;
                    } else {                            /* no room: they stop being candidates */
                        for (size_t i = 0; i < grav_gc_nroots; i++) {
                            long long old = __atomic_fetch_and(grav_gc_rc(grav_gc_roots[i]), ~GRAV_RC_BUFFERED, __ATOMIC_ACQ_REL);
                            if ((old & GRAV_RC_GONE) && GRAV_RC_WEAKS(old) == 0) grav_obj_mem_free(grav_gc_roots[i]);
                        }
                    }
                    grav_gc_nroots = 0;
                }
                pthread_mutex_unlock(&b->mu);
                pthread_mutex_unlock(&grav_brc_reglock);
                break;
            }
            pthread_mutex_unlock(&b->mu);
            pthread_mutex_unlock(&grav_brc_reglock);
        }
        pthread_mutex_destroy(&b->mu);
        free(b->q);
        free(b);
        grav_brc = 0;
    }
    free(grav_gc_roots); grav_gc_roots = 0; grav_gc_cap = 0; grav_gc_nroots = 0;
#else
    grav_pool_drain(0);
#endif /* GRAV_BIASED */
    grav_thread_faults_end();
    __atomic_sub_fetch(&grav_gc_others, 1, __ATOMIC_SEQ_CST);  /* counted in Thread.start */
    free(grav_pool); grav_pool = 0; grav_pool_cap = 0;
    free(grav_dead); grav_dead = 0; grav_dead_cap = 0; grav_dead_n = 0;
    free(grav_uw); grav_uw = 0; grav_uw_cap = 0; grav_uw_top = 0;
    pthread_mutex_lock(&grav_slock);
    for (int c = 0; c < GRAV_SCLASSES; c++) {
        while (grav_scache[c]) {
            void* h = grav_scache[c];
            grav_scache[c] = *(void**)((GravStrHdr*)h + 1);
            *(void**)((GravStrHdr*)h + 1) = grav_sshared[c];
            grav_sshared[c] = h;
        }
        grav_scache_n[c] = 0;
    }
    pthread_mutex_unlock(&grav_slock);
}
static inline const char* grav_str_autorelease(const char* s) {
    GravStrHdr* h = s ? grav_shdr(s) : 0;
    if (h) grav_autorelease((void*)((uintptr_t)h | 1));
    return s;
}
static inline GravFn grav_fn_autorelease(GravFn f) { grav_autorelease(f.env); return f; }
static inline struct GravIface grav_iface_autorelease(struct GravIface i) { grav_autorelease(i.obj); return i; }

/* A binary blob: byte buffer + length (may contain embedded NULs). */
typedef struct GravBytes { unsigned char* data; long long len; } GravBytes;
static GravBytes grav_bytes_from_str(const char* s) {
    long long n = (long long)strlen(s);
    unsigned char* d = (unsigned char*)grav_alloc((size_t)n + 1);
    memcpy(d, s, (size_t)n + 1); GravBytes b; b.data = d; b.len = n; return b;
}
static inline bool grav_bytes_eq(GravBytes a, GravBytes b) {
    return a.len == b.len && (a.len == 0 || memcmp(a.data, b.data, (size_t)a.len) == 0);
}
static const char* grav_bytes_to_str(GravBytes b) {
    char* r = grav_str_new((size_t)b.len);
    if (b.data) memcpy(r, b.data, (size_t)b.len);
    r[b.len] = 0; return r;
}

/* Strings. `+` chains are fused at compile time into one grav_concatn/grav_fmt
   call, so `a + b + c` costs a single allocation instead of one per `+`. */
static inline bool grav_streq(const char* a, const char* b) {
    return a == b || strcmp(a, b) == 0;
}
static inline GRAV_UNUSED bool grav_streq_opt(const char* a, const char* b) { /* either may be NULL */
    return a == b || (a && b && strcmp(a, b) == 0);
}
static const char* grav_strdup(const char* s) {
    size_t n = strlen(s);
    char* r = grav_str_new(n);
    memcpy(r, s, n + 1);
    return r;
}
static const char* grav_str_concat(const char* a, const char* b) {
    size_t la = strlen(a), lb = strlen(b);
    char* r = grav_str_new(la + lb);
    memcpy(r, a, la);
    memcpy(r + la, b, lb + 1);
    return r;
}
static const char* grav_concatn(int n, ...) {
    size_t lens[16], total = 0; va_list ap;
    va_start(ap, n);
    for (int i = 0; i < n; i++) {
        size_t l = strlen(va_arg(ap, const char*));
        if (i < 16) lens[i] = l;
        total += l;
    }
    va_end(ap);
    char* r = grav_str_new(total); char* w = r;
    va_start(ap, n);
    for (int i = 0; i < n; i++) {
        const char* s = va_arg(ap, const char*);
        size_t l = i < 16 ? lens[i] : strlen(s);
        memcpy(w, s, l); w += l;
    }
    va_end(ap);
    *w = 0; return r;
}
/* printf-style formatting into a fresh heap string (one pass when it fits 256B). */
/* Records the length of a string just built (so `.length` needs no scan). */
static inline void grav_str_set_len(char* s, size_t n) {
    GravStrHdr* h = grav_shdr(s);
    if (h && n < 0x7fffffff) h->len = (int)n;
}
/* Decimal digits of v, written backwards ending at `end`; returns the first. */
static inline char* grav_udigits(unsigned long long v, char* end) {
    do { *--end = (char)('0' + v % 10); v /= 10; } while (v);
    return end;
}
/* Interpolation: a format of literal text with %s, %lld and %llu (and %% for a
   percent sign), which is all the compiler emits. Built directly, without the
   printf machinery; anything else falls back to vsnprintf. */
/* The text of an interpolation format (see grav_fmt) into `stack`, or a malloc'd
   buffer when it outgrows it: 1 with *pbuf and *plen set, or 0 for a format only
   printf handles (nothing left allocated). */
static GRAV_INLINE int grav_fmt_collect(char* stack, size_t cap, char** pbuf, size_t* plen,
                                       const char* fmt, va_list ap) {
    char* buf = stack;
    size_t len = 0;
    for (const char* f = fmt; *f;) {
        const char* piece;
        size_t n;
        char num[24];
        if (*f != '%') {
            const char* q = f;
            while (*q && *q != '%') q++;
            piece = f; n = (size_t)(q - f); f = q;
        } else if (f[1] == '%') {
            piece = "%"; n = 1; f += 2;
        } else if (f[1] == 's') {
            piece = va_arg(ap, const char*);
            n = (size_t)grav_str_len(piece); f += 2;
        } else if (f[1] == 'l' && f[2] == 'l' && f[3] == 'd') {
            long long v = va_arg(ap, long long);
            char* d = grav_udigits(v < 0 ? 0ULL - (unsigned long long)v : (unsigned long long)v, num + sizeof num);
            if (v < 0) *--d = '-';
            piece = d; n = (size_t)(num + sizeof num - d); f += 4;
        } else if (f[1] == 'l' && f[2] == 'l' && f[3] == 'u') {
            char* d = grav_udigits(va_arg(ap, unsigned long long), num + sizeof num);
            piece = d; n = (size_t)(num + sizeof num - d); f += 4;
        } else {                                       /* not one of ours: the caller lets printf do it */
            if (buf != stack) free(buf);
            return 0;
        }
        if (len + n + 1 > cap) {
            size_t nc = cap * 2;
            while (nc < len + n + 1) nc *= 2;
            char* nb = (char*)malloc(nc);
            if (!nb) abort();
            memcpy(nb, buf, len);
            if (buf != stack) free(buf);
            buf = nb; cap = nc;
        }
        if (n <= 16) { for (size_t k = 0; k < n; k++) buf[len + k] = piece[k]; }   /* short pieces: no libc call */
        else memcpy(buf + len, piece, n);
        len += n;
    }
    *pbuf = buf; *plen = len;
    return 1;
}
/* A format grav_fmt_collect left to printf, as a new counted string. */
static GRAV_COLD const char* grav_vfmt_printf(const char* fmt, va_list ap) {
    va_list ap2; va_copy(ap2, ap);
    int m = vsnprintf(0, 0, fmt, ap);
    char* r = grav_str_new((size_t)(m < 0 ? 0 : m));
    if (m > 0) vsnprintf(r, (size_t)m + 1, fmt, ap2);
    va_end(ap2);
    return r;
}
static const char* grav_fmt(const char* fmt, ...) {
    char stack[512];
    char* buf;
    size_t len;
    va_list ap;
    va_start(ap, fmt);
    int ok = grav_fmt_collect(stack, sizeof stack, &buf, &len, fmt, ap);
    va_end(ap);
    if (GRAV_UNLIKELY(!ok)) {
        va_start(ap, fmt);
        const char* r = grav_vfmt_printf(fmt, ap);
        va_end(ap);
        return r;
    }
    char* r = grav_str_new(len);
    if (len <= 32) { for (size_t k = 0; k < len; k++) r[k] = buf[k]; }
    else memcpy(r, buf, len);
    r[len] = 0;
    if (buf != stack) free(buf);
    grav_str_set_len(r, len);
    return r;
}
/* ---- Appending to a string in place ------------------------------------------
   `s += x` builds a new string from the old one and x, and releases the old one.
   When the old string is a counted one whose count is 1, the variable or field
   being assigned holds the only reference to it anywhere: nothing else can see
   the old text, so writing x after it in its own block (when it fits) changes
   nothing the program can observe, and a loop of `+=` no longer copies the whole
   string on every round. (Every holder of a string is counted: locals, fields,
   parameters a function assigns, captures, collections, the release list. A
   pointer into the middle of a string is never handed out as a string, and C
   code that keeps a Grav string must retain or copy it.) Otherwise the new
   string goes in a fresh block of the size class for its length, as before;
   since classes grow geometrically, a string built this way is copied only when
   it outgrows its class. GRAV_STR_INPLACE=0 turns the in-place path off (for
   comparing outputs). */
#ifndef GRAV_STR_INPLACE
#define GRAV_STR_INPLACE 1
#endif
/* The block of a counted string that only its slot holds, with room for `more`
   bytes after its `len` (0 otherwise). */
static inline GravStrHdr* grav_str_unique_room(const char* s, size_t len, size_t more) {
#if GRAV_STR_INPLACE
    GravStrHdr* h = grav_shdr(s);
    if (!h) return 0;
    /* (acquire: another thread's reads of the text happen before its release) */
    int rc = GRAV_LIKELY(!grav_mt) ? h->rc : __atomic_load_n(&h->rc, __ATOMIC_ACQUIRE);
    if (rc != 1) return 0;
    if (len + more + 1 + sizeof(GravStrHdr) > grav_ssize[h->meta & 0xff]) return 0;
    return h;
#else
    (void)s; (void)len; (void)more;
    return 0;
#endif
}
/* After the text of a string grew in place to `n` bytes: its cached length and hash. */
static inline void grav_str_grew(GravStrHdr* h, size_t n) {
    h->len = n < 0x7fffffff ? (int)n : -1;
    h->hash = 0;
}
/* *slot = *slot + the n bytes at b (b may be *slot itself, or lie inside it). */
static void grav_str_append_n(const char** slot, const char* b, size_t n) {
    const char* a = *slot;
    size_t la = (size_t)grav_str_len(a);
    GravStrHdr* h = grav_str_unique_room(a, la, n);
    if (h) {
        char* w = (char*)a;
        memmove(w + la, b, n);
        w[la + n] = 0;
        grav_str_grew(h, la + n);
        return;
    }
    char* r = grav_str_new(la + n);
    memcpy(r, a, la);
    memcpy(r + la, b, n);
    r[la + n] = 0;
    grav_str_set_len(r, la + n);
    *slot = r;
    grav_str_release(a);
}
/* `s += x` for a string x. */
static void grav_str_append(const char** slot, const char* b) {
    grav_str_append_n(slot, b, (size_t)grav_str_len(b));
}
/* `s += "...${v}..."`: the interpolation's text, appended without building it as
   a string of its own first. */
static void grav_str_appendf(const char** slot, const char* fmt, ...) {
    char stack[512];
    char* buf;
    size_t len;
    va_list ap;
    va_start(ap, fmt);
    int ok = grav_fmt_collect(stack, sizeof stack, &buf, &len, fmt, ap);
    va_end(ap);
    if (GRAV_UNLIKELY(!ok)) {
        va_start(ap, fmt);
        const char* t = grav_vfmt_printf(fmt, ap);
        va_end(ap);
        grav_str_append(slot, t);
        grav_str_release(t);
        return;
    }
    grav_str_append_n(slot, buf, len);
    if (buf != stack) free(buf);
}
/* `s += a + b + ...`: the n strings appended in order, in one step. */
static void grav_str_appendn(const char** slot, int n, ...) {
    size_t lens[16], total = 0;
    va_list ap;
    va_start(ap, n);
    for (int i = 0; i < n; i++) {
        size_t l = (size_t)grav_str_len(va_arg(ap, const char*));
        if (i < 16) lens[i] = l;
        total += l;
    }
    va_end(ap);
    const char* a = *slot;
    size_t la = (size_t)grav_str_len(a);
    GravStrHdr* h = grav_str_unique_room(a, la, total);
    char* r = h ? (char*)a : grav_str_new(la + total);
    if (!h) memcpy(r, a, la);
    /* (in place, the old text [0, la) is never written, so a piece that is the old
       string itself, or lies inside it, is still whole when it is copied) */
    char* w = r + la;
    va_start(ap, n);
    for (int i = 0; i < n; i++) {
        const char* p = va_arg(ap, const char*);
        size_t l = i < 16 ? lens[i] : (size_t)grav_str_len(p);
        memmove(w, p, l); w += l;
    }
    va_end(ap);
    *w = 0;
    if (h) { grav_str_grew(h, la + total); return; }
    grav_str_set_len(r, la + total);
    *slot = r;
    grav_str_release(a);
}
/* Integer power by squaring (`a ** b` on ints; negative exponents yield 0). */
static inline long long grav_ipow(long long b, long long e) {
    if (e < 0) return b == 1 ? 1 : (b == -1 ? ((e & 1) ? -1 : 1) : 0);
    long long r = 1;
    while (e) { if (e & 1) r *= b; b *= b; e >>= 1; }
    return r;
}

static const char* grav_typename(const void* obj) {
    return ((const struct GravObject*)obj)->__type->name;
}

static bool grav_type_is(const GravTypeInfo* t, const GravTypeInfo* want) {
    while (t) {
        if (t == want) return true;
        for (int i = 0; i < t->nextra; i++)
            if (grav_type_is(t->extra[i], want)) return true;
        t = t->base;
    }
    return false;
}
static bool grav_is_instance(const void* obj, const GravTypeInfo* want) {
    return obj && grav_type_is(((const struct GravObject*)obj)->__type, want);
}

/* Value-to-string helpers (used by str()). */
static const char* grav_int_to_str(long long v) {
    char num[24];
    char* d = grav_udigits(v < 0 ? 0ULL - (unsigned long long)v : (unsigned long long)v, num + sizeof num);
    if (v < 0) *--d = '-';
    size_t n = (size_t)(num + sizeof num - d);
    char* b = grav_str_new(n); memcpy(b, d, n); b[n] = 0; return b;
}
static const char* grav_uint_to_str(unsigned long long v) {
    char num[24];
    char* d = grav_udigits(v, num + sizeof num);
    size_t n = (size_t)(num + sizeof num - d);
    char* b = grav_str_new(n); memcpy(b, d, n); b[n] = 0; return b;
}
static inline unsigned long long grav_mul128(unsigned long long a, unsigned long long b, unsigned long long* lo) {
#if defined(__SIZEOF_INT128__) && !defined(GRAV_NO_INT128)
    unsigned __int128 p = (unsigned __int128)a * b;
    *lo = (unsigned long long)p;
    return (unsigned long long)(p >> 64);
#else
    unsigned long long a0 = a & 0xffffffffULL, a1 = a >> 32, b0 = b & 0xffffffffULL, b1 = b >> 32;
    unsigned long long p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0;
    unsigned long long mid = (p00 >> 32) + (p01 & 0xffffffffULL) + (p10 & 0xffffffffULL);
    *lo = (p00 & 0xffffffffULL) | (mid << 32);
    return a1 * b1 + (p01 >> 32) + (p10 >> 32) + (mid >> 32);
#endif
}
/* The digits of the fewest places, pmin to 17 (or 9, for a float32), that read back as v
   (finite, not 0; its sign is ignored), correctly rounded as printf rounds them: how many
   (0 when it cannot tell: the caller asks printf), the digits in *digits and the decimal
   exponent of the first in *exp10.
   v * 10^k, with 17 digits before the point, comes from 128 bits of 10^k: its error is
   below 2^-63, and wherever that could decide a rounding or a comparison it gives up.
   A decimal reads back as v when it is nearer to it than half the gap to the next one. */
static int grav_shortest(double v, int f32, unsigned long long* digits, int* exp10) {
    static const unsigned long long big[24][2] = {   /* the top 128 bits of 10^(27 q), q = -11 .. 12 */
        { 0xa76c582338ed2621ULL, 0xaf2af2b80af6f24eULL }, { 0x873e4f75e2224e68ULL, 0x5a7744a6e804a291ULL },
        { 0xda7f5bf590966848ULL, 0xaf39a475506a899eULL }, { 0xb080392cc4349decULL, 0xbd8d794d96aacfb3ULL },
        { 0x8e938662882af53eULL, 0x547eb47b7282ee9cULL }, { 0xe65829b3046b0afaULL, 0x0cb4a5a3112a5112ULL },
        { 0xba121a4650e4ddebULL, 0x92f34d62616ce413ULL }, { 0x964e858c91ba2655ULL, 0x3a6a07f8d510f86fULL },
        { 0xf2d56790ab41c2a2ULL, 0xfae27299423fb9c3ULL }, { 0xc428d05aa4751e4cULL, 0xaa97e14c3c26b886ULL },
        { 0x9e74d1b791e07e48ULL, 0x775ea264cf55347dULL }, { 0x8000000000000000ULL, 0x0000000000000000ULL },
        { 0xcecb8f27f4200f3aULL, 0x0000000000000000ULL }, { 0xa70c3c40a64e6c51ULL, 0x999090b65f67d924ULL },
        { 0x86f0ac99b4e8dafdULL, 0x69a028bb3ded71a3ULL }, { 0xda01ee641a708de9ULL, 0xe80e6f4820cc9495ULL },
        { 0xb01ae745b101e9e4ULL, 0x5ec05dcff72e7f8fULL }, { 0x8e41ade9fbebc27dULL, 0x14588f13be847307ULL },
        { 0xe5d3ef282a242e81ULL, 0x8f1668c8a86da5faULL }, { 0xb9a74a0637ce2ee1ULL, 0x6d953e2bd7173692ULL },
        { 0x95f83d0a1fb69cd9ULL, 0x4abdaf101564f98eULL }, { 0xf24a01a73cf2dccfULL, 0xbc633b39673c8cecULL },
        { 0xc3b8358109e84f07ULL, 0x0a862f80ec4700c8ULL }, { 0x9e19db92b4e31ba9ULL, 0x6c07a2c26a8346d1ULL },
    };
    static const unsigned long long five[27] = {         /* 5^r, its top bit moved to bit 63 */
        0x8000000000000000ULL, 0xa000000000000000ULL, 0xc800000000000000ULL, 0xfa00000000000000ULL, 0x9c40000000000000ULL,
        0xc350000000000000ULL, 0xf424000000000000ULL, 0x9896800000000000ULL, 0xbebc200000000000ULL, 0xee6b280000000000ULL,
        0x9502f90000000000ULL, 0xba43b74000000000ULL, 0xe8d4a51000000000ULL, 0x9184e72a00000000ULL, 0xb5e620f480000000ULL,
        0xe35fa931a0000000ULL, 0x8e1bc9bf04000000ULL, 0xb1a2bc2ec5000000ULL, 0xde0b6b3a76400000ULL, 0x8ac7230489e80000ULL,
        0xad78ebc5ac620000ULL, 0xd8d726b7177a8000ULL, 0x878678326eac9000ULL, 0xa968163f0a57b400ULL, 0xd3c21bcecceda100ULL,
        0x84595161401484a0ULL, 0xa56fa5b99019a5c8ULL,
    };
    static const unsigned long long ten[12] = { 1ULL, 10ULL, 100ULL, 1000ULL, 10000ULL, 100000ULL, 1000000ULL, 10000000ULL,
        100000000ULL, 1000000000ULL, 10000000000ULL, 100000000000ULL };
    unsigned long long bits;
    memcpy(&bits, &v, 8);
    int be = (int)(bits >> 52 & 0x7ff);
    if (be == 0 || be == 0x7ff || (f32 && be < 897)) return 0;    /* (subnormal: fewer bits than the rest) */
    unsigned long long frac = bits & 0xfffffffffffffULL, m = (frac | 0x10000000000000ULL) << 11;
    int e = be - 1086, est = ((be - 1023) * 78913) >> 18;        /* v = m * 2^e; est is floor(log10(v)), or one less */
    unsigned long long ghi, n, f, low;
    int k = 16 - est, s;
    for (;; k--) {
        int q = (k + 297) / 27 - 11, r = k - 27 * q;
        unsigned long long hi, mid, lo, a, b, c;
        ghi = grav_mul128(big[q + 11][0], five[r], &mid);
        a = grav_mul128(big[q + 11][1], five[r], &lo);
        mid += a; ghi += mid < a;
        if (!(ghi >> 63)) { ghi = ghi << 1 | mid >> 63; mid = mid << 1 | lo >> 63; }
        hi = grav_mul128(m, ghi, &b);                          /* m * (ghi, mid), the top 128 bits and the rest */
        c = grav_mul128(m, mid, &low);
        b += c; hi += b < c;
        s = -(e + ((k * 217706) >> 16) - 127) - 128;           /* the point is s bits up in hi */
        n = hi >> s;
        if (n >= 100000000000000000ULL) continue;              /* (18 digits: est was one less) */
        f = hi << (64 - s) | b >> s;                           /* what follows the point, in 2^-64 */
        low |= b << (64 - s);
        break;
    }
    int pmax = f32 ? 9 : 17, p = f32 ? 6 : 15;
    *exp10 = 16 - k;
    int exact = k >= 0 && k <= 55 && !f && !low;               /* (10^k has no error there: 2.5, 1000.125) */
    if (f + 4 < 8 && !exact) return 0;
    /* half the gap to the next double (or float32), and the distances, in 2^-56 (2^-26) */
    unsigned long long half = f32 ? ghi >> (s - 1) : ghi >> (s - 2);
    int sh = f32 ? 26 : 56;
    for (;; p++) {
        unsigned long long w = ten[17 - p], d = n / w, r = n - d * w, dist;
        int up = w > 1 ? r >= w / 2 : (int)(f >> 63);
        if (exact && w > 1 && r == w / 2) up = (int)(d & 1);   /* (half way: to the even digit) */
        if (w == 1 && f - 0x7ffffffffffffffcULL < 8) return 0;
        if (p < pmax) {
            dist = (r << sh) + (f >> (64 - sh));
            if (up) dist = (w << sh) - dist;
            unsigned long long lim = !up && !frac ? half >> 1 : half;   /* (below a power of two they are nearer) */
            if (exact && k <= 23) {                            /* (half has no error either; half way reads as the even one) */
                if (dist > lim || (dist == lim && (bits >> (f32 ? 29 : 0) & 1))) continue;
            } else {
                if (dist - lim + 4 < 9) return 0;
                if (dist > lim) continue;
            }
        }
        d += (unsigned)up;
        if (d == 10 * (100000000000000000ULL / w / 10)) { d /= 10; ++*exp10; }  /* (rounded up to one more digit) */
        *digits = d;
        return p;
    }
}
/* What printf's %.<p>g writes for the p digits `d` (or fewer, zeros left out), the first worth 10^x. */
static char* grav_put_digits(char* b, int neg, unsigned long long d, int x, int p) {
    char num[24], *o = b, *t = num + sizeof num, *from;
    while (d % 10 == 0) d /= 10;
    from = grav_udigits(d, t);
    int n = (int)(t - from), i;
    if (neg) *o++ = '-';
    if (x < -4 || x >= p) {
        *o++ = *from++;
        if (n > 1) { *o++ = '.'; while (from < t) *o++ = *from++; }
        *o++ = 'e'; *o++ = x < 0 ? '-' : '+';
        if (x < 0) x = -x;
        if (x >= 100) { *o++ = (char)('0' + x / 100); x %= 100; }
        *o++ = (char)('0' + x / 10); *o++ = (char)('0' + x % 10);
    } else if (x < 0) {
        *o++ = '0'; *o++ = '.';
        for (i = -1; i > x; i--) *o++ = '0';
        while (from < t) *o++ = *from++;
    } else {
        for (i = 0; i <= x; i++) *o++ = from < t ? *from++ : '0';
        if (from < t) { *o++ = '.'; while (from < t) *o++ = *from++; }
    }
    *o = 0;
    return b;
}
/* Floats print in the shortest form that reads back as the same value: 2.5 is
   2.5, 0.1 + 0.2 is 0.30000000000000004, 1e21 is 1e+21; NaN and the infinities
   as NaN, Infinity and -Infinity. `b` holds 32 bytes. */
static char* grav_dtoa(double v, char* b) {
    if (v != v) { strcpy(b, "NaN"); return b; }
    if (v > 1.7976931348623157e308 || v < -1.7976931348623157e308) { strcpy(b, v > 0 ? "Infinity" : "-Infinity"); return b; }
    unsigned long long d;
    int x, p;
    if (v > -1e15 && v < 1e15 && v == (double)(long long)v) {    /* a whole number (0 and -0 too) */
        char num[24], *t = num + sizeof num, *o = b;
        char* from = grav_udigits((unsigned long long)(v < 0 ? -v : v), t);
        if (v < 0 || (v == 0 && 1 / v < 0)) *o++ = '-';
        memcpy(o, from, (size_t)(t - from));
        o[t - from] = 0;
        return b;
    }
    if ((p = grav_shortest(v, 0, &d, &x))) return grav_put_digits(b, v < 0, d, x, p);
    for (p = 15; p <= 17; p++) {
        snprintf(b, 32, "%.*g", p, v);
        if (p == 17 || strtod(b, 0) == v) break;
    }
    return b;
}
static char* grav_ftoa(float v, char* b) { /* float32: shortest that reads back as the float */
    if (v != v || v == 0 || v > 3.4028235e38f || v < -3.4028235e38f) return grav_dtoa((double)v, b);
    unsigned long long d;
    int x, p = grav_shortest((double)v, 1, &d, &x);
    if (p) return grav_put_digits(b, v < 0, d, x, p);
    for (p = 6; p <= 9; p++) {
        snprintf(b, 32, "%.*g", p, (double)v);
        if (p == 9 || strtof(b, 0) == v) break;
    }
    return b;
}
static const char* grav_float_to_str(double v) { char b[32]; return grav_strdup(grav_dtoa(v, b)); }
static const char* grav_float32_to_str(float v) { char b[32]; return grav_strdup(grav_ftoa(v, b)); }

/* Command-line arguments and stdin. */
static int grav_argc = 0;
static char** grav_argv = 0;
static const char* grav_argv_at(int i) {
    return (i >= 0 && i < grav_argc) ? grav_argv[i] : "";
}
static const char* grav_input(void) {
    size_t cap = 128, n = 0; char* b = (char*)grav_alloc(cap); int c;
    while ((c = getchar()) != EOF && c != '\n') {
        if (n + 1 >= cap) {
            cap *= 2;
            char* nb = (char*)realloc(b, cap);
            if (!nb) grav_panic("out of memory");
            b = nb;
        }
        b[n++] = (char)c;
    }
    if (c == EOF && n == 0) { free(b); return ""; }
    if (n > 0 && b[n - 1] == '\r') n--; /* tolerate CRLF input */
    b[n] = 0; return grav_str_take(b);
}

/* `any`: a tagged box for a value of any boxable type. */
enum { GRAV_ANY_NULL, GRAV_ANY_INT, GRAV_ANY_UINT, GRAV_ANY_FLOAT, GRAV_ANY_BOOL, GRAV_ANY_STR,
       GRAV_ANY_OBJ, GRAV_ANY_ENUM, GRAV_ANY_FN };
typedef struct GravAny {
    int tag;
    const char* tname;                  /* enum / function type name */
    const char* (*ename)(long long);    /* enum member names */
    union { long long i; unsigned long long u; double f; bool b; const char* s; void* p; GravFn fn; } v;
} GravAny;
static inline GravAny grav_any_null(void) { GravAny a; memset(&a, 0, sizeof a); return a; }
static inline GravAny grav_any_int(long long x) { GravAny a = grav_any_null(); a.tag = GRAV_ANY_INT; a.v.i = x; return a; }
static inline GravAny grav_any_uint(unsigned long long x) { GravAny a = grav_any_null(); a.tag = GRAV_ANY_UINT; a.v.u = x; return a; }
static inline GravAny grav_any_float(double x) { GravAny a = grav_any_null(); a.tag = GRAV_ANY_FLOAT; a.v.f = x; return a; }
static inline GravAny grav_any_bool(bool x) { GravAny a = grav_any_null(); a.tag = GRAV_ANY_BOOL; a.v.b = x; return a; }
static inline GravAny grav_any_str(const char* x) { GravAny a = grav_any_null(); a.tag = GRAV_ANY_STR; a.v.s = x; return a; }
static inline GravAny grav_any_obj(void* x) {
    GravAny a = grav_any_null();
    if (x) { a.tag = GRAV_ANY_OBJ; a.v.p = x; }
    return a;
}
static inline GravAny grav_any_enum(long long x, const char* tname, const char* (*names)(long long)) {
    GravAny a = grav_any_null(); a.tag = GRAV_ANY_ENUM; a.v.i = x; a.tname = tname; a.ename = names; return a;
}
static inline GravAny grav_any_fn(GravFn f, const char* sig) {
    GravAny a = grav_any_null();
    if (f.fn) { a.tag = GRAV_ANY_FN; a.v.fn = f; a.tname = sig; }
    return a;
}
/* An `any` holding an object or a closure owns a reference to it like any other
   owning place; the other kinds are plain values. */
static inline GravAny grav_any_retain(GravAny a) {
    if (a.tag == GRAV_ANY_OBJ) grav_retain(a.v.p);
    else if (a.tag == GRAV_ANY_FN) grav_retain(a.v.fn.env);
    else if (a.tag == GRAV_ANY_STR) grav_str_retain(a.v.s);
    return a;
}
static inline void grav_any_release(GravAny a) {
    if (a.tag == GRAV_ANY_OBJ) grav_release(a.v.p);
    else if (a.tag == GRAV_ANY_FN) grav_release(a.v.fn.env);
    else if (a.tag == GRAV_ANY_STR) grav_str_release(a.v.s);
}
static GRAV_UNUSED void grav_uw_any(void* p) { grav_any_release(*(GravAny*)p); }

/* Reflection (std.core.ClassInfo): what the compiler records about a class whose
   hierarchy has decorators or is named by reflect(...). A field's reader boxes its
   value (borrowed); its writer stores an `any` when it fits (1) or refuses (0).
   Either is 0 for a type that cannot go through an `any`. A method's or
   constructor's caller converts its arguments the same way and gives back its
   result (owned): 0 done, 1 `self` is not of the class, 2 the wrong number of
   arguments, 3 + i argument i does not fit. */
typedef struct GravDecoMeta { const char* name; int nargs; const GravAny* args; const char* const* keys; } GravDecoMeta;   /* keys: each argument's name, "" when positional (0: none named) */
enum { GRAV_RM_READONLY = 1, GRAV_RM_PRIVATE = 2, GRAV_RM_PROTECTED = 4, GRAV_RM_WEAK = 8, GRAV_RM_STATIC = 16, GRAV_RM_NULLABLE = 32, GRAV_RM_ENUM = 64, GRAV_RM_OBJECT = 128 };
typedef struct GravFieldMeta {
    const char* name; const char* type; int flags;
    int ndecos; const GravDecoMeta* decos;
    GravAny (*get)(void* obj);
    int (*set)(void* obj, GravAny v);
} GravFieldMeta;
typedef struct GravMethodMeta {
    const char* name; int flags; int ndecos; const GravDecoMeta* decos;
    int nparams; const char* params;          /* its parameter types, "string, int" */
    int (*call)(GravAny self, const GravAny* args, int n, GravAny* out);   /* 0 when it cannot be called by reflection */
    const char* result;                       /* its result type, "" for none */
} GravMethodMeta;
typedef struct GravCtorMeta {
    int nparams; const char* params;
    int (*make)(const GravAny* args, int n, GravAny* out);
} GravCtorMeta;
typedef struct GravClassMeta {
    int nfields; const GravFieldMeta* fields;
    int nmethods; const GravMethodMeta* methods;
    int ndecos; const GravDecoMeta* decos;
    int nctors; const GravCtorMeta* ctors;    /* none for an abstract class */
    void* info;                               /* its ClassInfo once made (set once, atomically) */
} GravClassMeta;
/* Every class with reflection (generated after the descriptors), null-terminated. */
static GRAV_UNUSED const GravTypeInfo* const* grav_rf_all_types(void);
/* A list or string-keyed map's items as an Array<any> / HashMap<string, any> in
   *out (owned): 1 a list, 2 a map, 0 neither (ClassInfo.listItems, mapEntries). */
static GRAV_UNUSED int grav_rf_items(GravAny v, GravAny* out);
/* The reflected class named `name`: its fully-qualified name, or its bare name
   when exactly one reflected class has it; 0 when none (or the bare name is
   ambiguous: *ambiguous is set). */
static GRAV_UNUSED const GravTypeInfo* grav_rf_type_named(const char* name, int* ambiguous) {
    const GravTypeInfo* const* all = grav_rf_all_types();
    const GravTypeInfo* bare = 0;
    int nbare = 0;
    *ambiguous = 0;
    for (int i = 0; all[i]; i++) {
        const char* n = all[i]->name;
        if (strcmp(n, name) == 0) return all[i];
        const char* dot = strrchr(n, '.');
        if (dot && strcmp(dot + 1, name) == 0) { bare = all[i]; nbare++; }
    }
    if (nbare > 1) { *ambiguous = 1; return 0; }
    return bare;
}
/* Reflection's conversions of an `any` to a field's or parameter's type: 1 with
   the value in *out when it fits, else 0. An integer type `bits` wide (signed
   or not) takes whole numbers in its range: integers, bools, floats without a
   fraction, and strings holding one ("42", as databases give DECIMAL and BIGINT).
   A float takes numbers and numeric strings; a bool takes bools, 0 and 1, and
   "true"/"false", "t"/"f", "yes"/"no", "1"/"0". */
static GRAV_UNUSED int grav_rf_int(GravAny v, int bits, int uns, long long* out) {
    long long x = 0;
    unsigned long long u = 0;
    int big = 0;                              /* (u holds a value above LLONG_MAX) */
    switch (v.tag) {
        case GRAV_ANY_INT: case GRAV_ANY_ENUM: x = v.v.i; break;
        case GRAV_ANY_UINT: if (v.v.u > 9223372036854775807ULL) { u = v.v.u; big = 1; } else x = (long long)v.v.u; break;
        case GRAV_ANY_BOOL: x = v.v.b ? 1 : 0; break;
        case GRAV_ANY_FLOAT: {
            double d = v.v.f;
            if (!(d >= -9223372036854775808.0 && d < 9223372036854775808.0) || d != (double)(long long)d) return 0;
            x = (long long)d;
            break;
        }
        case GRAV_ANY_STR: {
            const char* s = v.v.s;
            char* end = 0;
            if (!s || !*s) return 0;
            while (*s == ' ') s++;
            errno = 0;
            if (*s == '-') x = strtoll(s, &end, 10);
            else { u = strtoull(s, &end, 10); if (u > 9223372036854775807ULL) big = 1; else x = (long long)u; }
            if (end == s || *end || errno) return 0;
            break;
        }
        default: return 0;
    }
    if (big) { if (!uns || bits < 64) return 0; *out = (long long)u; return 1; }
    if (uns) { if (x < 0 || (bits < 64 && ((unsigned long long)x >> bits) != 0)) return 0; }
    else if (bits < 64) { long long lim = 1LL << (bits - 1); if (x < -lim || x >= lim) return 0; }
    *out = x;
    return 1;
}
static GRAV_UNUSED int grav_rf_float(GravAny v, double* out) {
    switch (v.tag) {
        case GRAV_ANY_FLOAT: *out = v.v.f; return 1;
        case GRAV_ANY_INT: case GRAV_ANY_ENUM: *out = (double)v.v.i; return 1;
        case GRAV_ANY_UINT: *out = (double)v.v.u; return 1;
        case GRAV_ANY_STR: {
            char* end = 0;
            if (!v.v.s || !*v.v.s) return 0;
            double d = strtod(v.v.s, &end);
            if (*end) return 0;
            *out = d;
            return 1;
        }
        default: return 0;
    }
}
static GRAV_UNUSED int grav_rf_bool(GravAny v, int* out) {
    switch (v.tag) {
        case GRAV_ANY_BOOL: *out = v.v.b ? 1 : 0; return 1;
        case GRAV_ANY_INT: case GRAV_ANY_UINT: if (v.v.u > 1) return 0; *out = (int)v.v.u; return 1;
        case GRAV_ANY_STR: {
            static const char* const yes[] = { "true", "t", "yes", "y", "1", 0 }, * const no[] = { "false", "f", "no", "n", "0", 0 };
            for (int i = 0; yes[i]; i++) if (!strcasecmp(v.v.s, yes[i])) { *out = 1; return 1; }
            for (int i = 0; no[i]; i++) if (!strcasecmp(v.v.s, no[i])) { *out = 0; return 1; }
            return 0;
        }
        default: return 0;
    }
}
static inline GravAny grav_any_autorelease(GravAny a) {
    if (a.tag == GRAV_ANY_OBJ) grav_autorelease(a.v.p);
    else if (a.tag == GRAV_ANY_FN) grav_autorelease(a.v.fn.env);
    else if (a.tag == GRAV_ANY_STR) grav_str_autorelease(a.v.s);
    return a;
}
/* ── memory sizes (std's Mem) ─────────────────────────────────────────────────
   An object's size is its allocation as the C library made it, plus the
   counted strings its fields hold, plus what its class owns besides (a
   container's buffers: its __bytesExtra method). A deep size walks what the
   object refers to (through the cycle collector's visit functions), counting
   each object and string once. Literal strings are not counted: no object owns
   them. */
#if defined(__APPLE__)
extern size_t malloc_size(const void*);
#define GRAV_MEM_USABLE(p) malloc_size(p)
#else
extern size_t malloc_usable_size(void*);
#define GRAV_MEM_USABLE(p) malloc_usable_size((void*)(p))
#endif
static GRAV_UNUSED long long grav_mem_block(const void* p) { return p ? (long long)GRAV_MEM_USABLE(p) : 0; }
/* An object's own block: `size` rounded as an arena carves it, else malloc's size. */
#if GRAV_ARENAS
static GRAV_UNUSED long long grav_mem_objblock(const void* o, size_t size) {
    if (__atomic_load_n(&((const struct GravObject*)o)->__rc, __ATOMIC_RELAXED) & GRAV_RC_ARENA)
        return (long long)((size + 15) & ~(size_t)15);
    return grav_mem_block(o);
}
#else
#define grav_mem_objblock(o, size) grav_mem_block(o)
#endif
/* What a deep walk has counted already (open addressing; 0 when not walking). */
static __thread const void** grav_mem_seen = 0;
static __thread size_t grav_mem_seen_cap = 0, grav_mem_seen_n = 0;
static int grav_mem_mark(const void* p) {
    if (!grav_mem_seen) return 1;
    if ((grav_mem_seen_n + 1) * 2 > grav_mem_seen_cap) {
        size_t nc = grav_mem_seen_cap ? grav_mem_seen_cap * 2 : 1024;
        const void** ns = (const void**)calloc(nc, sizeof(void*));
        if (!ns) abort();
        for (size_t i = 0; i < grav_mem_seen_cap; i++) {
            const void* q = grav_mem_seen[i];
            if (!q) continue;
            size_t h = ((uintptr_t)q >> 4) * 11400714819323198485ull & (nc - 1);
            while (ns[h]) h = (h + 1) & (nc - 1);
            ns[h] = q;
        }
        free((void*)grav_mem_seen); grav_mem_seen = ns; grav_mem_seen_cap = nc;
    }
    size_t h = ((uintptr_t)p >> 4) * 11400714819323198485ull & (grav_mem_seen_cap - 1);
    while (grav_mem_seen[h]) { if (grav_mem_seen[h] == p) return 0; h = (h + 1) & (grav_mem_seen_cap - 1); }
    grav_mem_seen[h] = p; grav_mem_seen_n++;
    return 1;
}
/* A counted string's allocation (its size class), or 0 for a literal or one counted already. */
static GRAV_UNUSED long long grav_mem_str(const char* s) {
    if (!s || !grav_sbase || s < grav_sbase + sizeof(GravStrHdr) || s >= grav_slimit) return 0;
    if (!grav_mem_mark(s)) return 0;
    size_t need = strlen(s) + 1 + sizeof(GravStrHdr);
    int cls = 0;
    while (cls < GRAV_SCLASSES && grav_ssize[cls] < need) cls++;
    return cls < GRAV_SCLASSES ? (long long)grav_ssize[cls] : (long long)need;
}
static GRAV_UNUSED long long grav_mem_any(GravAny a) { return a.tag == GRAV_ANY_STR ? grav_mem_str(a.v.s) : 0; }
static long long grav_mem_obj(void* o) {
    const GravTypeInfo* t = ((struct GravObject*)o)->__type;
    return t && t->bytes ? t->bytes(o) : grav_mem_block(o);
}
static __thread void** grav_mem_stack = 0;
static __thread size_t grav_mem_sn = 0, grav_mem_scap = 0;
static void grav_mem_child(void* c) {
    if (!c || !grav_mem_mark(c)) return;
    if (grav_mem_sn == grav_mem_scap) {
        grav_mem_scap = grav_mem_scap ? grav_mem_scap * 2 : 256;
        grav_mem_stack = (void**)realloc(grav_mem_stack, grav_mem_scap * sizeof(void*));
        if (!grav_mem_stack) abort();
    }
    grav_mem_stack[grav_mem_sn++] = c;
}
/* Everything reachable from `root` (an object, or 0 for a lone string `s`): bytes,
   and the objects in *objects. */
static GRAV_UNUSED long long grav_mem_deep(void* root, const char* s, long long* objects) {
    grav_mem_seen_n = 0; grav_mem_seen_cap = 1024;
    grav_mem_seen = (const void**)calloc(grav_mem_seen_cap, sizeof(void*));
    if (!grav_mem_seen) abort();
    long long total = 0, n = 0;
    if (s) total += grav_mem_str(s);
    grav_mem_sn = 0;
    if (root) grav_mem_child(root);
    while (grav_mem_sn > 0) {
        void* o = grav_mem_stack[--grav_mem_sn];
        n++;
        total += grav_mem_obj(o);
        const GravTypeInfo* t = ((struct GravObject*)o)->__type;
        if (t && t->visit && !(((struct GravObject*)o)->__rc & GRAV_RC_DEAD)) {
            void (*prev)(void*) = grav_gc_cb;
            grav_gc_cb = grav_mem_child;
            t->visit(o);
            grav_gc_cb = prev;
        }
    }
    free((void*)grav_mem_seen); grav_mem_seen = 0; grav_mem_seen_cap = grav_mem_seen_n = 0;
    *objects = n;
    return total;
}
static GRAV_UNUSED void grav_gc_visit_any(GravAny a) {
    if (a.tag == GRAV_ANY_OBJ) grav_gc_visit(a.v.p);
    else if (a.tag == GRAV_ANY_FN) grav_gc_visit(a.v.fn.env);
}
static const char* grav_any_typename(GravAny a) {
    switch (a.tag) {
        case GRAV_ANY_INT: return "int";
        case GRAV_ANY_UINT: return "uint";
        case GRAV_ANY_FLOAT: return "float";
        case GRAV_ANY_BOOL: return "bool";
        case GRAV_ANY_STR: return "string";
        case GRAV_ANY_OBJ: return ((const struct GravObject*)a.v.p)->__type->name;
        case GRAV_ANY_ENUM: case GRAV_ANY_FN: return a.tname;
        default: return "null";
    }
}
static GRAV_COLD GRAV_NORETURN void grav_any_bad(GravAny a, const char* want) {
    char msg[256];
    snprintf(msg, sizeof msg, "an 'any' holding %s cannot be used as %s (check with `is` first)",
             grav_any_typename(a), want);
    grav_panic(msg);
}
static long long grav_any_to_int(GravAny a) {
    if (a.tag == GRAV_ANY_INT) return a.v.i;
    if (a.tag == GRAV_ANY_UINT) return (long long)a.v.u;
    grav_any_bad(a, "an integer");
}
static unsigned long long grav_any_to_uint(GravAny a) {
    if (a.tag == GRAV_ANY_UINT) return a.v.u;
    if (a.tag == GRAV_ANY_INT) return (unsigned long long)a.v.i;
    grav_any_bad(a, "an integer");
}
static double grav_any_to_float(GravAny a) {
    if (a.tag == GRAV_ANY_FLOAT) return a.v.f;
    if (a.tag == GRAV_ANY_INT) return (double)a.v.i;
    if (a.tag == GRAV_ANY_UINT) return (double)a.v.u;
    grav_any_bad(a, "a float");
}
static bool grav_any_to_bool(GravAny a) { if (a.tag == GRAV_ANY_BOOL) return a.v.b; grav_any_bad(a, "a bool"); }
static const char* grav_any_to_str(GravAny a) { if (a.tag == GRAV_ANY_STR) return a.v.s; grav_any_bad(a, "a string"); }
static long long grav_any_to_enum(GravAny a, const char* name) {
    if (a.tag == GRAV_ANY_ENUM && strcmp(a.tname, name) == 0) return a.v.i;
    grav_any_bad(a, name);
}
static void* grav_any_to_obj(GravAny a, const GravTypeInfo* want) {
    if (a.tag == GRAV_ANY_NULL) return 0;
    /* want == 0: any object (an interface cast checks it next). */
    if (a.tag == GRAV_ANY_OBJ && (!want || grav_type_is(((const struct GravObject*)a.v.p)->__type, want))) return a.v.p;
    grav_any_bad(a, want ? want->name : "an object");
}
static GravFn grav_any_to_fn(GravAny a, const char* sig) {
    if (a.tag == GRAV_ANY_NULL) { GravFn z = {0, 0}; return z; }
    if (a.tag == GRAV_ANY_FN && strcmp(a.tname, sig) == 0) return a.v.fn;
    grav_any_bad(a, sig);
}
static inline bool grav_any_is_int(GravAny a) { return a.tag == GRAV_ANY_INT || a.tag == GRAV_ANY_UINT; }
static inline bool grav_any_is_float(GravAny a) { return a.tag == GRAV_ANY_FLOAT; }
static inline bool grav_any_is_bool(GravAny a) { return a.tag == GRAV_ANY_BOOL; }
static inline bool grav_any_is_str(GravAny a) { return a.tag == GRAV_ANY_STR; }
static inline bool grav_any_is_enum(GravAny a, const char* n) { return a.tag == GRAV_ANY_ENUM && strcmp(a.tname, n) == 0; }
static inline bool grav_any_is_fn(GravAny a, const char* s) { return a.tag == GRAV_ANY_FN && strcmp(a.tname, s) == 0; }
static inline bool grav_any_is_obj(GravAny a, const GravTypeInfo* want) {
    return a.tag == GRAV_ANY_OBJ && grav_type_is(((const struct GravObject*)a.v.p)->__type, want);
}
static const char* grav_any_to_string(GravAny a) {
    switch (a.tag) {
        case GRAV_ANY_INT: return grav_int_to_str(a.v.i);
        case GRAV_ANY_UINT: return grav_uint_to_str(a.v.u);
        case GRAV_ANY_FLOAT: return grav_float_to_str(a.v.f);
        case GRAV_ANY_BOOL: return a.v.b ? "true" : "false";
        case GRAV_ANY_STR: return grav_str_retain(a.v.s);   /* results are the caller's */
        case GRAV_ANY_OBJ: {
            const GravTypeInfo* t = ((const struct GravObject*)a.v.p)->__type;
            return t->str ? t->str(a.v.p) : t->name;   /* the dynamic class's toString() */
        }
        case GRAV_ANY_ENUM: return a.ename ? a.ename(a.v.i) : a.tname;
        case GRAV_ANY_FN: return a.tname;
        default: return "null";
    }
}
static void grav_assert_eq(GravAny actual, GravAny expected, const char* msg, const char* loc);
static bool grav_any_eq(GravAny a, GravAny b) {
    bool an = a.tag == GRAV_ANY_INT || a.tag == GRAV_ANY_UINT || a.tag == GRAV_ANY_FLOAT;
    bool bn = b.tag == GRAV_ANY_INT || b.tag == GRAV_ANY_UINT || b.tag == GRAV_ANY_FLOAT;
    if (an && bn) {
        if (a.tag == GRAV_ANY_FLOAT || b.tag == GRAV_ANY_FLOAT)
            return grav_any_to_float(a) == grav_any_to_float(b);
        return a.v.i == b.v.i;
    }
    if (a.tag != b.tag) return false;
    switch (a.tag) {
        case GRAV_ANY_NULL: return true;
        case GRAV_ANY_BOOL: return a.v.b == b.v.b;
        case GRAV_ANY_STR: return grav_streq(a.v.s, b.v.s);
        case GRAV_ANY_OBJ: { /* the class's operator== when it has one */
            if (a.v.p == b.v.p) return true;
            const GravTypeInfo* t = ((const struct GravObject*)a.v.p)->__type;
            return t->eq ? t->eq(a.v.p, b.v.p) : false;
        }
        case GRAV_ANY_ENUM: return strcmp(a.tname, b.tname) == 0 && a.v.i == b.v.i;
        case GRAV_ANY_FN: return grav_fn_eq(a.v.fn, b.v.fn);
        default: return false;
    }
}

/* Call stack for diagnostics: a frame per active function (name+file+line).
   A line mark is a single store. The frames and the innermost one's index are only ever
   named, never pointed at (no `&grav_frames[i]`, no memcpy of them): so the C compiler
   knows that the mark changes nothing else, and keeps an array's fields in registers. */
typedef struct GravFrame { const char* fn; const char* file; int line; } GravFrame;
#define GRAV_MAXFRAMES 512
/* Per thread: every thread (main and async workers) has its own call stack. */
static _Thread_local GravFrame grav_frames[GRAV_MAXFRAMES + 1]; /* last slot absorbs overflow */
static _Thread_local int grav_nframes = 0;
static _Thread_local int grav_cur = GRAV_MAXFRAMES; /* the innermost frame */
/* Stack headroom: a call that finds the stack nearly used up panics here, in
   Grav code, before the overflow itself can strike inside the C library (in
   malloc, holding its lock, which unwinding from there would wait on forever).
   Set per thread by the fault support (0: unknown, no check). */
static _Thread_local char* grav_stack_floor = 0;
static _Thread_local int grav_stack_panicking = 0;
static GRAV_COLD void grav_stack_low(void) {
    if (grav_stack_panicking) return;          /* (the panic itself may call in: let it) */
    grav_stack_panicking = 1;
    grav_panic("stack overflow (is a recursion missing its base case?)");
}
static inline void grav_stack_check(void) {
    char* grav_sp;
#if defined(__x86_64__)
    __asm__("mov %%rsp, %0" : "=r"(grav_sp));
#elif defined(__aarch64__)
    __asm__("mov %0, sp" : "=r"(grav_sp));
#else
    grav_sp = (char*)__builtin_frame_address(0);
#endif
    if (GRAV_UNLIKELY(grav_sp < grav_stack_floor)) grav_stack_low();
}
#ifdef GRAV_NO_TRACE
#define grav_enter(fn, file) ((void)0)
#define grav_leave() ((void)0)
#define GRAV_LINE(n) ((void)0)
#define grav_frames_restore(n) ((void)(n), (void)(grav_stack_panicking = 0))
#else
static inline void grav_enter(const char* fn, const char* file) {
    /* Only past GRAV_MAXFRAMES levels, every 8th: a shallow call pays nothing
       (a stack used up sooner, by huge frames, still faults as before). */
    int i = grav_nframes < GRAV_MAXFRAMES ? grav_nframes : GRAV_MAXFRAMES;
    grav_frames[i].fn = fn; grav_frames[i].file = file; grav_frames[i].line = 0;
    grav_cur = i;
    grav_nframes++;
}
static inline void grav_frames_set(int n) {
    grav_nframes = n;
    grav_cur = n == 0 ? GRAV_MAXFRAMES : (n <= GRAV_MAXFRAMES ? n - 1 : GRAV_MAXFRAMES);
}
/* (after a panic or throw was caught: the headroom check is armed again) */
static inline void grav_frames_restore(int n) { grav_stack_panicking = 0; grav_frames_set(n); }
static inline void grav_leave(void) { if (grav_nframes > 0) grav_frames_set(grav_nframes - 1); }
#define GRAV_LINE(n) (grav_frames[grav_cur].line = (n))
#endif

/* Exceptions: a jmp_buf stack, the in-flight exception, and a captured trace. */
typedef struct GravExc {
    void* value; const GravTypeInfo* type; const char* message;
    GravFrame trace[GRAV_MAXFRAMES]; int ntrace;
} GravExc;
#define GRAV_MAXTRY 256
/* Per thread: handlers and the in-flight exception never leak across threads. */
static _Thread_local jmp_buf grav_jmp_stack[GRAV_MAXTRY];
static _Thread_local int grav_jmp_top = 0;
static _Thread_local int grav_jmp_uw[GRAV_MAXTRY]; /* unwind height when each handler was set */
static _Thread_local GravExc grav_current_exc;
/* Where the `throw` being run is (file:line), set just before grav_throw by the code
   for a `throw`; 0 for one the runtime raises. Kept in release builds, where it is
   what an uncaught exception reports in place of a stack trace. */
static _Thread_local const char* grav_throw_site = 0;
static _Thread_local const char* grav_exc_site = 0;
/* Panic recovery points (Panic.recover, servers, threads): each remembers the try
   depth and call depth where it was set. An exception that would leave the region
   stops there, and so does a panic while recovery is enabled for this thread. */
#define GRAV_MAXRECOVER 64
static _Thread_local jmp_buf grav_recover_stack[GRAV_MAXRECOVER];
static _Thread_local int grav_recover_try[GRAV_MAXRECOVER];
static _Thread_local int grav_recover_nf[GRAV_MAXRECOVER];
static _Thread_local int grav_recover_uw[GRAV_MAXRECOVER];
static _Thread_local int grav_recover_top = 0;
static _Thread_local char grav_recover_msg[2048];
/* A recovered panic unwinds as an exception of this type: no `catch` matches it
   (there is no object), so `finally` blocks run and it reaches the recovery point. */
static const GravTypeInfo grav_panic_typeinfo = { "panic", 0, 0, 0, 0, 0, 0, 0, 0 };
/* The try depth below which handlers belong outside the innermost recovery region. */
static inline int grav_try_floor(void) {
    return grav_recover_top > 0 ? grav_recover_try[grav_recover_top - 1] : 0;
}
static GRAV_NORETURN void grav_recover_land(const char* what, const char* msg, const GravTypeInfo* t) {
    snprintf(grav_recover_msg, sizeof grav_recover_msg, "%s: %s", what,
             (msg && msg[0]) ? msg : (t ? t->name : "?"));
    int k = grav_recover_top - 1;
    if (k < 0 || k >= GRAV_MAXRECOVER) abort(); /* only called inside a recovery region */
    grav_uw_unwind(grav_recover_uw[k]);
    longjmp(grav_recover_stack[k], 1);
}
static inline int grav_try_push(void) {
    if (GRAV_UNLIKELY(grav_jmp_top >= GRAV_MAXTRY)) grav_panic("try blocks nested too deeply");
    grav_jmp_uw[grav_jmp_top] = grav_uw_top;
    return grav_jmp_top++;
}
static void grav_print_trace(const GravFrame* fr, int n) {
    if (n <= 0) return;
    fprintf(stderr, "  stack trace (most recent call last):\n");
    if (n > GRAV_MAXFRAMES) n = GRAV_MAXFRAMES;
    for (int i = 0; i < n; i++)
        fprintf(stderr, "    at %s (%s:%d)\n",
                fr[i].fn ? fr[i].fn : "?", fr[i].file ? fr[i].file : "?", fr[i].line);
}
/* The in-flight exception owns one reference to its object and its message.
   A `catch` moves the object out (grav_exc_take); a `finally` on the way out
   saves and restores it (grav_exc_save/grav_exc_restore). */
static void grav_exc_clear(void) {
    void* v = grav_current_exc.value; const char* m = grav_current_exc.message;
    grav_current_exc.value = 0; grav_current_exc.message = 0;
    grav_release(v);
    grav_str_release(m);
}
static void* grav_exc_take(void) {
    void* v = grav_current_exc.value;
    grav_current_exc.value = 0;
    grav_str_release(grav_current_exc.message);
    grav_current_exc.message = 0;
    return v;
}
static void grav_exc_save(GravExc* out) {
    memcpy(out, &grav_current_exc, sizeof(GravExc));
    grav_current_exc.value = 0; grav_current_exc.message = 0;
}
static void grav_exc_restore(const GravExc* in) {
    grav_exc_clear();
    memcpy(&grav_current_exc, in, sizeof(GravExc));
}
static GRAV_NORETURN void grav_throw(void* v, const GravTypeInfo* t, const char* msg) {
    if (grav_current_exc.value != v) grav_exc_clear();
    else grav_str_release(grav_current_exc.message);
    grav_current_exc.value = v; grav_current_exc.type = t; grav_current_exc.message = msg;
    grav_exc_site = grav_throw_site; grav_throw_site = 0;
#ifndef GRAV_NO_TRACE
    /* Snapshot the live call stack at the throw site (before any unwinding). */
    {
        int n = grav_nframes > GRAV_MAXFRAMES ? GRAV_MAXFRAMES : grav_nframes;
        for (int i = 0; i < n; i++) grav_current_exc.trace[i] = grav_frames[i];
        grav_current_exc.ntrace = n;
    }
#endif
    if (grav_jmp_top > grav_try_floor()) {
        grav_uw_unwind(grav_jmp_uw[grav_jmp_top - 1]);
        longjmp(grav_jmp_stack[grav_jmp_top - 1], 1);
    }
    if (grav_recover_top > 0) grav_recover_land(t == &grav_panic_typeinfo ? "panic" : "uncaught exception", msg, t);
    if (grav_testing) {
        char b[2048];
        snprintf(b, sizeof b, "uncaught exception: %s", (msg && msg[0]) ? msg : (t ? t->name : "?"));
        grav_test_fail(b);
    }
    fflush(stdout);
    fputs("grav: uncaught exception: ", stderr);
    grav_fputs_safe((msg && msg[0]) ? msg : (t ? t->name : "?"), stderr);
    fputc('\n', stderr);
#ifdef GRAV_NO_TRACE
    if (grav_exc_site) fprintf(stderr, "  thrown at %s\n", grav_exc_site);
#endif
    grav_print_trace(grav_current_exc.trace, grav_current_exc.ntrace);
    exit(1);
}
/* Re-raise the in-flight exception, keeping the trace from its original throw. */
static GRAV_NORETURN void grav_rethrow(void) {
    if (grav_jmp_top > grav_try_floor()) {
        grav_uw_unwind(grav_jmp_uw[grav_jmp_top - 1]);
        longjmp(grav_jmp_stack[grav_jmp_top - 1], 1);
    }
    if (grav_recover_top > 0)
        grav_recover_land(grav_current_exc.type == &grav_panic_typeinfo ? "panic" : "uncaught exception",
                          grav_current_exc.message, grav_current_exc.type);
    if (grav_testing) {
        char b[2048];
        snprintf(b, sizeof b, "uncaught exception: %s", (grav_current_exc.message && grav_current_exc.message[0])
                 ? grav_current_exc.message : (grav_current_exc.type ? grav_current_exc.type->name : "?"));
        grav_test_fail(b);
    }
    fflush(stdout);
    fputs("grav: uncaught exception: ", stderr);
    grav_fputs_safe((grav_current_exc.message && grav_current_exc.message[0])
                        ? grav_current_exc.message
                        : (grav_current_exc.type ? grav_current_exc.type->name : "?"), stderr);
    fputc('\n', stderr);
#ifdef GRAV_NO_TRACE
    if (grav_exc_site) fprintf(stderr, "  thrown at %s\n", grav_exc_site);
#endif
    grav_print_trace(grav_current_exc.trace, grav_current_exc.ntrace);
    exit(1);
}

/* ---- Panic recovery ------------------------------------------------------
   Effective setting = this thread's override if it has one, else the global
   setting (default on; GRAV_PANIC_RECOVERY=off|0|false turns it off at start). */
static int grav_recovery_global = -1;               /* -1: not read from the environment yet */
static _Thread_local int grav_recovery_thread = -1; /* -1: follow the global setting */
static int grav_recovery_enabled(void) {
    if (grav_recovery_thread >= 0) return grav_recovery_thread;
    int g = __atomic_load_n(&grav_recovery_global, __ATOMIC_SEQ_CST);
    if (g < 0) {
        const char* e = getenv("GRAV_PANIC_RECOVERY");
        g = (e && (strcmp(e, "off") == 0 || strcmp(e, "0") == 0 || strcmp(e, "false") == 0)) ? 0 : 1;
        __atomic_store_n(&grav_recovery_global, g, __ATOMIC_SEQ_CST);
    }
    return g;
}
static void grav_set_recovery_global(int on) { __atomic_store_n(&grav_recovery_global, on ? 1 : 0, __ATOMIC_SEQ_CST); }
static void grav_set_recovery_thread(int mode) { grav_recovery_thread = mode < 0 ? -1 : (mode ? 1 : 0); }
static int grav_recovery_active(void) { return grav_recover_top > 0 && grav_recovery_enabled(); }
/* A panic in a recovery region: unwind like an exception nobody can catch. */
static GRAV_NORETURN void grav_panic_unwind(const char* m) {
    static _Thread_local char msg[1024];
    snprintf(msg, sizeof msg, "%s", m ? m : "");
    grav_throw(0, &grav_panic_typeinfo, msg);
}
/* Run the closure `f` as a recovery point. Returns "" when it finished, else
   "panic: <message>" or "uncaught exception: <message>" (a fresh string). */
static const char* grav_recover_call(GravFn f) {
    if (grav_recover_top >= GRAV_MAXRECOVER) grav_panic("Panic.recover nested too deeply");
    int k = grav_recover_top;
    grav_recover_try[k] = grav_jmp_top;
    grav_recover_nf[k] = grav_nframes;
    grav_recover_uw[k] = grav_uw_top;
    grav_recover_top = k + 1;
    if (setjmp(grav_recover_stack[k]) == 0) {
        if (f.fn) ((void (*)(void*))f.fn)(f.env);
        grav_recover_top = k;
        return "";
    }
    grav_recover_top = k;
    grav_jmp_top = grav_recover_try[k];
    grav_frames_restore(grav_recover_nf[k]);
    grav_exc_clear(); /* recovered: its message is in grav_recover_msg */
    size_t n = strlen(grav_recover_msg);
    char* out = grav_str_new(n);
    memcpy(out, grav_recover_msg, n + 1);
    return out;
}

/* ---- async tasks: a worker pool of GRAV_MAXPROCS threads ------------------
   An async call becomes a task queued for the pool; `await` waits for it. A task
   that is awaited before any worker picked it up runs on the awaiting thread,
   so a bounded pool can never deadlock on tasks waiting for tasks. An exception
   escaping a task is stored and re-thrown by `await`. */
typedef struct GravTask {
    void (*run)(struct GravTask*);   /* executes the body, storing the result */
    void (*drop)(struct GravTask*);  /* releases the arguments it kept (0: none) */
    void (*fin)(struct GravTask*);   /* releases the result it holds (0: none) */
    pthread_mutex_t mu;
    pthread_cond_t cv;
    int state;                       /* 0 queued, 1 running, 2 done */
    int failed, awaited;
    GravExc* exc;                    /* heap copy of the escaped exception */
    void* result;                    /* the result slot inside the task record */
    long long rc;                    /* its futures, plus the pool's until a worker is done with it */
    struct GravTask *next, *prev;    /* run-queue links (guarded by grav_pool_mu) */
    int queued;                      /* in the run queue, which holds the pool's reference */
    struct GravTask *failNext, *failPrev; /* failed tasks, for the report at exit */
} GravTask;

static pthread_mutex_t grav_pool_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t grav_pool_cv = PTHREAD_COND_INITIALIZER;
static GravTask *grav_q_head = 0, *grav_q_tail = 0;
/* Tasks not finished yet (the join at exit waits for none), and the failed
   tasks (reported at exit when nobody awaited them). A task that succeeds
   touches neither lock. */
static long long grav_tasks_open = 0;
static pthread_mutex_t grav_tasks_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t grav_tasks_cv = PTHREAD_COND_INITIALIZER;
static int grav_tasks_joining = 0;
static GravTask* grav_failed_tasks = 0;
static int grav_workers = 0, grav_maxprocs = 0;

/* Worker count: GRAV_MAXPROCS from the environment, else the CPU count. */
static int grav_max_procs(void) {
    pthread_mutex_lock(&grav_pool_mu);
    if (grav_maxprocs <= 0) {
        const char* e = getenv("GRAV_MAXPROCS");
        int n = e ? atoi(e) : 0;
        if (n <= 0) n = (int)sysconf(_SC_NPROCESSORS_ONLN);
        grav_maxprocs = n > 0 ? n : 1;
    }
    int n = grav_maxprocs;
    pthread_mutex_unlock(&grav_pool_mu);
    return n;
}
/* Change the limit; the pool grows lazily up to it (it never shrinks). */
static void grav_set_max_procs(int n) {
    pthread_mutex_lock(&grav_pool_mu);
    grav_maxprocs = n > 0 ? n : 1;
    pthread_mutex_unlock(&grav_pool_mu);
}

static void grav_task_exec(GravTask* t) {
    grav_mutex_lock(&t->mu);
    if (t->state != 0) { pthread_mutex_unlock(&t->mu); return; }   /* someone else has it */
    __atomic_store_n(&t->state, 1, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&t->mu);
#if GRAV_BIASED
    grav_safepoint();   /* merge anything queued for this thread; stop for a collector */
#endif
    /* Run under a handler of our own so an escaping exception is captured into
       the task instead of unwinding whatever this thread was doing. */
    int nf = grav_nframes;
    int slot = grav_try_push();
    if (setjmp(grav_jmp_stack[slot]) == 0) {
        t->run(t);
        grav_jmp_top = slot;
    } else {
        grav_jmp_top = slot;
        grav_frames_restore(nf);
        GravExc* copy = (GravExc*)grav_alloc(sizeof(GravExc));
        grav_exc_save(copy);              /* the task record now owns the exception */
        t->exc = copy;
        t->failed = 1;
        grav_mutex_lock(&grav_tasks_mu);
        t->failPrev = 0;
        t->failNext = grav_failed_tasks;
        if (grav_failed_tasks) grav_failed_tasks->failPrev = t;
        grav_failed_tasks = t;
        pthread_mutex_unlock(&grav_tasks_mu);
    }
    if (t->drop) { t->drop(t); t->drop = 0; }   /* the arguments, kept alive for the body */
    __atomic_sub_fetch(&grav_gc_others, 1, __ATOMIC_SEQ_CST);
    grav_mutex_lock(&t->mu);
    /* (counted out before it is seen as done: its awaiter may ask for the count.
       seq_cst on both sides: the joiner sets the flag, then reads the count) */
    int last = __atomic_sub_fetch(&grav_tasks_open, 1, __ATOMIC_SEQ_CST) == 0;
    __atomic_store_n(&t->state, 2, __ATOMIC_RELEASE);
    pthread_cond_broadcast(&t->cv);
    pthread_mutex_unlock(&t->mu);
    if (last &&
        __atomic_load_n(&grav_tasks_joining, __ATOMIC_SEQ_CST)) {
        grav_mutex_lock(&grav_tasks_mu);
        pthread_cond_broadcast(&grav_tasks_cv);
        pthread_mutex_unlock(&grav_tasks_mu);
    }
}

/* A task record is counted: each Future value holds a reference, and the pool
   holds one until a worker has popped it. The last release frees the record and
   the result in it, except for a task that failed and was never awaited: it
   stays listed, to be reported at exit like an uncaught exception. */
static void grav_task_dispose(GravTask* t) {
    if (t->failed) {
        grav_mutex_lock(&grav_tasks_mu);
        if (!t->awaited) { pthread_mutex_unlock(&grav_tasks_mu); return; }
        if (t->failPrev) t->failPrev->failNext = t->failNext; else grav_failed_tasks = t->failNext;
        if (t->failNext) t->failNext->failPrev = t->failPrev;
        pthread_mutex_unlock(&grav_tasks_mu);
    }
    pthread_mutex_destroy(&t->mu);
    pthread_cond_destroy(&t->cv);
    if (t->fin) t->fin(t);
    if (t->exc) { grav_release(t->exc->value); grav_str_release(t->exc->message); free(t->exc); }
    free(t); /* the task is the first member of its record */
}
static inline GravTask* grav_task_retain(GravTask* t) {
    if (t) __atomic_add_fetch(&t->rc, 1, __ATOMIC_RELAXED);
    return t;
}
static inline void grav_task_release(GravTask* t) {
    if (t && __atomic_sub_fetch(&t->rc, 1, __ATOMIC_ACQ_REL) == 0) grav_task_dispose(t);
}
static void grav_task_release_p(void* t) { grav_task_release((GravTask*)t); }
static GRAV_UNUSED void grav_uw_task(void* p) { grav_task_release(*(GravTask**)p); }
static inline GravTask* grav_task_autorelease(GravTask* t) {
    if (t) grav_autorelease((void*)((uintptr_t)t | 3));
    return t;
}

/* Runs a task that is still queued on this thread (an awaiter that got there
   before a worker): it comes off the queue, so the pool's reference goes now
   rather than when a worker would have popped it. Taken by a worker already:
   nothing to do here (wait for it). */
static void grav_task_run_here(GravTask* t) {
    if (__atomic_load_n(&t->state, __ATOMIC_ACQUIRE) != 0) return;
    grav_mutex_lock(&grav_pool_mu);
    int mine = t->queued;
    if (mine) {
        if (t->prev) t->prev->next = t->next; else grav_q_head = t->next;
        if (t->next) t->next->prev = t->prev; else grav_q_tail = t->prev;
        t->queued = 0;
    }
    pthread_mutex_unlock(&grav_pool_mu);
    if (!mine) return;
    grav_task_exec(t);
    grav_task_release(t);   /* the pool's (the caller holds a future: not the last) */
}

static void* grav_worker(void* arg) {
    (void)arg;
    grav_mutator_begin();   /* (tasks touch objects: a cycle collector must stop this thread too) */
    for (;;) {
        grav_mutex_lock(&grav_pool_mu);
        while (!grav_q_head) {
            /* Idle: wake now and then to free what awaiters let go of that this
               worker made (their results), which only this thread can do. */
            struct timespec until;
            clock_gettime(CLOCK_REALTIME, &until);
            until.tv_nsec += 100 * 1000000L;
            if (until.tv_nsec >= 1000000000L) { until.tv_sec++; until.tv_nsec -= 1000000000L; }
            grav_cond_timedwait(&grav_pool_cv, &grav_pool_mu, &until);
#if GRAV_BIASED
            if (!grav_q_head && grav_brc && __atomic_load_n(&grav_brc->needs, __ATOMIC_ACQUIRE)) {
                pthread_mutex_unlock(&grav_pool_mu);
                grav_safepoint();
                grav_mutex_lock(&grav_pool_mu);
            }
#endif
        }
        GravTask* t = grav_q_head;
        grav_q_head = t->next;
        if (grav_q_head) grav_q_head->prev = 0; else grav_q_tail = 0;
        t->queued = 0;
        pthread_mutex_unlock(&grav_pool_mu);
        grav_task_exec(t);       /* (returns at once if its awaiter ran it) */
        grav_task_release(t);    /* the pool's reference */
        /* Free what other threads let go of that this worker made (results
           the awaiters are done with): nothing else would. */
        grav_safepoint();
    }
    return 0;
}

static GravTask* grav_spawn(GravTask* t, void (*run)(GravTask*), void* result) {
    __atomic_add_fetch(&grav_gc_others, 1, __ATOMIC_SEQ_CST); /* until the task finishes */
    t->run = run;
    t->result = result;
    pthread_mutex_init(&t->mu, 0);
    pthread_cond_init(&t->cv, 0);
    t->rc = 2;   /* the future returned, and the pool's */
    __atomic_add_fetch(&grav_tasks_open, 1, __ATOMIC_ACQ_REL);
    int limit = grav_max_procs();
    grav_mutex_lock(&grav_pool_mu);
    t->next = 0;
    t->prev = grav_q_tail;
    if (grav_q_tail) grav_q_tail->next = t; else grav_q_head = t;
    grav_q_tail = t;
    t->queued = 1;
    /* Start another worker while under the limit (lazily, one per spawn). */
    if (grav_workers < limit) {
        pthread_t th;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        grav_mt_on();
        if (pthread_create(&th, &attr, grav_worker, 0) == 0) grav_workers++;
        pthread_attr_destroy(&attr);
    }
    int none = grav_workers == 0;
    pthread_cond_signal(&grav_pool_cv);
    pthread_mutex_unlock(&grav_pool_mu);
    if (none) grav_task_run_here(t);   /* no thread could be started */
    return t;
}

/* `await t`: wait for completion (running it here if still queued), re-throw a
   captured exception, and return a pointer to the result slot. */
static void* grav_await(GravTask* t) {
    if (!t) grav_panic("await on a null future");
    grav_task_run_here(t);
    grav_mutex_lock(&t->mu);
    while (t->state != 2) grav_cond_wait(&t->cv, &t->mu);
    t->awaited = 1;
    pthread_mutex_unlock(&t->mu);
#if GRAV_BIASED
    grav_safepoint();   /* merge objects a worker queued for us; stop for a collector */
#endif
    if (t->failed) {
        grav_exc_restore(t->exc);
        grav_retain(grav_current_exc.value);  /* the task keeps its copy too */
        grav_str_retain(grav_current_exc.message);
        grav_rethrow();
    }
    return t->result;
}

/* `free(future)`: waits for the task. (Its record is freed with its last
   future, so there is nothing else to do; the name stays for old programs.) */
static void grav_task_wait(GravTask* t) {
    if (!t) return;
    grav_task_run_here(t);
    grav_mutex_lock(&t->mu);
    while (t->state != 2) grav_cond_wait(&t->cv, &t->mu);
    pthread_mutex_unlock(&t->mu);
}

static int grav_pending_tasks(void) {
    return (int)__atomic_load_n(&grav_tasks_open, __ATOMIC_ACQUIRE);
}

/* At exit: finish every task (even ones never awaited) and report failures
   nobody observed, like an uncaught exception. */
static void grav_join_all(void) {
    grav_mutex_lock(&grav_tasks_mu);
    __atomic_store_n(&grav_tasks_joining, 1, __ATOMIC_SEQ_CST);
    while (__atomic_load_n(&grav_tasks_open, __ATOMIC_SEQ_CST) > 0)
        grav_cond_wait(&grav_tasks_cv, &grav_tasks_mu);
    GravTask* lost = 0;
    for (GravTask* t = grav_failed_tasks; t && !lost; t = t->failNext)
        if (!t->awaited) lost = t;
    pthread_mutex_unlock(&grav_tasks_mu);
    if (lost) {
        fflush(stdout);
        fputs("grav: uncaught exception in an async task: ", stderr);
        grav_fputs_safe((lost->exc->message && lost->exc->message[0]) ? lost->exc->message
                        : (lost->exc->type ? lost->exc->type->name : "?"), stderr);
        fputc('\n', stderr);
        grav_print_trace(lost->exc->trace, lost->exc->ntrace);
        exit(1);
    }
}

/* ---- assertEq and the test runner ---------------------------------------- */
static void grav_assert_eq(GravAny actual, GravAny expected, const char* msg, const char* loc) {
    if (grav_any_eq(actual, expected)) return;
    /* Strings are quoted so leading/trailing whitespace differences show. */
    const char* eq = expected.tag == GRAV_ANY_STR ? "\"" : "";
    const char* aq = actual.tag == GRAV_ANY_STR ? "\"" : "";
    char b[1024];
    snprintf(b, sizeof b, "%s%sexpected %s%s%s but got %s%s%s", msg, (msg && msg[0]) ? ": " : "",
             eq, grav_any_to_string(expected), eq, aq, grav_any_to_string(actual), aq);
    grav_assert_fail_at(b, loc);
}
/* `grav bench`: each bench body is run once to warm up, then in batches sized
   to take about 50 ms, five times; the median and the fastest batch give the
   time per run. A failure in a bench stops it (and fails the run). */
static long long grav_bench_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (long long)t.tv_sec * 1000000000LL + t.tv_nsec; }
static void grav_bench_time(char* out, size_t n, double ns) {
    if (ns < 1e3) snprintf(out, n, "%.1f ns", ns);
    else if (ns < 1e6) snprintf(out, n, "%.2f us", ns / 1e3);
    else if (ns < 1e9) snprintf(out, n, "%.2f ms", ns / 1e6);
    else snprintf(out, n, "%.2f s", ns / 1e9);
}
/* The text given to `--filter`, by `grav test` (in the environment) or on this program's
   own command line, when it was kept with --emit bin; 0 when there is none. */
static const char* grav_test_filter(void) {
    const char* filter = getenv("GRAV_TEST_FILTER");
    for (int i = 1; i < grav_argc; i++) {
        if (strncmp(grav_argv[i], "--filter=", 9) == 0) filter = grav_argv[i] + 9;
        else if (strcmp(grav_argv[i], "--filter") == 0) {
            if (i + 1 >= grav_argc) { fputs("--filter expects a value\n", stderr); exit(2); }
            filter = grav_argv[++i];
        }
    }
    return filter;
}
static int grav_run_benches(const char* const* names, void (*const* fns)(void), int n) {
    const char* filter = grav_test_filter();
    int failed = 0;
    printf("running %d bench%s\n", n, n == 1 ? "" : "es");
    fflush(stdout);
    grav_testing = 1;
    for (int i = 0; i < n; i++) {
        if (filter && filter[0] && !strstr(names[i], filter)) continue;
        grav_jmp_top = 0;
        grav_frames_restore(0);
        grav_test_uw = grav_uw_top;
        if (setjmp(grav_test_jmp) != 0) {
            printf("  FAIL  %s\n        %s\n", names[i], grav_test_msg);
            failed++;
            fflush(stdout);
            continue;
        }
        fns[i]();                                          /* warm up */
        long long iters = 1, spent = 0;
        for (;;) {                                         /* a batch of about 50 ms */
            long long t0 = grav_bench_now();
            for (long long k = 0; k < iters; k++) fns[i]();
            spent = grav_bench_now() - t0;
            if (spent >= 50000000LL || iters >= (1LL << 40)) break;
            long long next = spent > 0 ? iters * 60000000LL / spent : iters * 100;
            iters = next > iters * 100 ? iters * 100 : (next <= iters ? iters * 2 : next);
        }
        double samples[5];
        for (int s = 0; s < 5; s++) {
            long long t0 = grav_bench_now();
            for (long long k = 0; k < iters; k++) fns[i]();
            samples[s] = (double)(grav_bench_now() - t0) / (double)iters;
        }
        for (int a = 0; a < 5; a++) for (int b = a + 1; b < 5; b++) if (samples[b] < samples[a]) { double t = samples[a]; samples[a] = samples[b]; samples[b] = t; }
        char med[32], best[32];
        grav_bench_time(med, sizeof med, samples[2]);
        grav_bench_time(best, sizeof best, samples[0]);
        double perSec = samples[2] > 0 ? 1e9 / samples[2] : 0;
        printf("  %-40s %12s/op  (fastest %s, %.0f ops/s, %lld runs per sample)\n", names[i], med, best, perSec, iters);
        fflush(stdout);
    }
    grav_testing = 0;
    return failed ? 1 : 0;
}
static int grav_run_tests(const char* const* names, void (*const* fns)(void), int n) {
    const char* filter = grav_test_filter();
    volatile int passed = 0, failed = 0, skipped = 0;
    printf("running %d test%s\n", n, n == 1 ? "" : "s");
    fflush(stdout);
    grav_testing = 1;
    for (int i = 0; i < n; i++) {
        if (filter && filter[0] && !strstr(names[i], filter)) { skipped++; continue; }
        grav_jmp_top = 0;
        grav_frames_restore(0);
        grav_test_uw = grav_uw_top;
        if (setjmp(grav_test_jmp) == 0) {
            fns[i]();
            printf("  ok    %s\n", names[i]);
            passed++;
        } else {
            printf("  FAIL  %s\n        %s\n", names[i], grav_test_msg);
            failed++;
        }
        fflush(stdout);
    }
    grav_testing = 0;
    printf("result: %d passed, %d failed", passed, failed);
    if (skipped) printf(", %d filtered out", skipped);
    printf("\n");
    return failed ? 1 : 0;
}

)C";
}

} // namespace grav
