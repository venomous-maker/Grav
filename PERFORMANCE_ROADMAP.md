# Performance roadmap

Goal: make Grav fast and manage memory aggressively — the target is to hold less
resident memory than an equivalent Rust program while staying competitive on speed.

All work here is **behaviour-preserving internal optimization** in the `gravc`
compiler and its generated-C runtime. Two hard constraints:

- **Do not change the language syntax.**
- **Do not remove features.**

Every change must improve memory *or* speed and regress *neither*. A change that
helps one axis at the cost of the other is not shipped.

## Working method

- One optimization per commit on `main`, each independently validated.
- Per item: targeted codegen checks, `--sanitize` (ASan/UBSan) runs, and a
  broad sweep over `examples/`.
- Full gate before considering an item done: `JOBS=$(nproc) tests/run.sh`
  (currently **255 tests + 300 documentation snippets**), plus `--race` (TSan)
  on a threaded program when the change touches the concurrent paths.

## Done

| Commit | Change | Effect |
|--------|--------|--------|
| `806ed25` | Biased reference counting: owner-thread fast path + per-owner cross-thread merge queues drained at safepoints. | Owner-thread refcount updates avoid atomics. |
| `1ce72b9` | Cut per-allocation overhead from biased RC (inlined thread-id fast path; stopped stamping stack objects). | Lower cost on every `new`. |
| `bb244e3` | Use biased RC only when a program can actually start a thread; single-threaded programs keep the lean 24-byte header. | Single-threaded programs recovered to the pre-biased baseline on both speed and RSS. |
| `cfc6425` | Drop the per-object method-table pointer from classes that are never polymorphically dispatched (standalone classes keep only what they use; dispatched / inheritance-tree classes keep it). | Standalone objects 8 bytes smaller; a memory-bound workload ~25% less peak RSS; virtual-dispatch speed unchanged. |
| `4c72ffb` | Escape analysis: a field read such as `self.x` inside a `new T(...)` argument no longer counts as letting the reference escape. Short-lived `new` objects used as method-chain receivers now stack-allocate when they do not escape. | A chain-heavy loop ~2.7x faster (removes a heap allocation, a refcount pair and an autorelease-list entry per occurrence); peak RSS unchanged. |
| `c999045` | Same relaxation for `T { ... }` struct literals. | Methods returning a struct built from `self`'s fields no longer pin their receiver to the heap. |
| `9108497` | Documented why array literals are deliberately *not* given that relaxation (they always lower to a heap collection whose construction can capture a reference through a closure not reachable from the literal's elements — relaxing is unsound). | Prevents a future use-after-free regression. |

Earlier escape-analysis / stack-promotion groundwork also landed on `main`
(`a31ade6`, `6d45508`, `ea9c407`, `24f6dff`, `1a1f82c`, docs in `59bc743`):
stack-promotion of non-escaping `new` locals and temporaries, string-field
defaults, single-base-class support, and borrowed-argument summaries.

## To-do (prioritized)

Safe, improve-both, regress-neither items first; riskier / constraint-touching
items last with their caveats called out.

1. **Autorelease-list traffic in provably non-throwing scopes** — *low priority,
   marginal.* The autorelease pool exists mainly for exception safety (one unwind
   handler drains all temporaries), so eliminating it per-temporary generally
   trades pool ops for *more* unwind bookkeeping. Only worthwhile for statements
   proven not to throw between a temporary's creation and its last use. Investigate
   only if a profile shows pool traffic dominating a hot path; stack promotion is
   the better lever for the same temporaries and is already applied where it helps.

2. **Reduce zeroing on construction** — *medium risk.* `new` zero-initializes the
   whole object; for objects whose constructor sets every field the zeroing is
   partly redundant. Needs care around partially-initialized state on an early
   throw and around string/reference field defaults. Only pursue with a watertight
   initialization analysis.

3. **Immortal / skip-refcount constants** — *medium risk, mixed.* Known-immortal
   objects (string literals, singletons) could skip retain/release entirely, saving
   refcount traffic on hot constants. The per-operation immortal check must not slow
   the common path; measure before committing.

4. **Uniqueness / copy-on-write** — *high risk, correctness.* Biggest potential
   memory win, but a wrong uniqueness judgment silently corrupts data. Out of scope
   until there is a sound, well-tested uniqueness analysis.

5. **User-facing `arena { }` scoped allocation** — *blocked: syntax addition.*
   Would conflict with the no-syntax-change constraint. Needs explicit sign-off
   before any work.

## Investigated and rejected

- **Uniform `__vt`/`__type` merge** (reach the vtable via `__type->vtable` for
  *all* objects): shrank every object but added a dependent load per virtual call
  (~15% dispatch regression). Replaced by the per-class approach in `cfc6425`,
  which regresses nothing.
- **Escape-analysis relaxation for array literals** (see `9108497`): unsound in
  this language because array literals always lower to a heap collection; the safe
  guard makes the change dead code. Do not retry.
- **Sub-16-byte header bit-packing**: rejected — reference-count overflow risk.
