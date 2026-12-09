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
| `c83e13c` | Zero new heap objects with an inlined `malloc` + `memset` (`grav_obj_zalloc`) instead of `calloc`. Same bytes, same initialization order (fields the constructor never sets read as 0 / null, an early throw sees only zeroed fields), but the C compiler now sees the zeroing: it drops the zero stores the inlined constructor overwrites and folds reads of still-zero fields (the old value a field assignment releases). Stack-promoted objects already zeroed visibly (`= {0}`). | With gcc (the default `cc`) a linked-list build ~3% and a 12-field object with string fields ~5% less CPU; clang (which folds it back to `calloc`) unchanged; peak RSS unchanged on both. |
| `256d5b9` | Release-list traffic (to-do 1), via the release-free analysis rather than per-temporary pool removal. Profiled with callgrind: the release list was 4–16% of all instructions; the dominant source was holding a field for an `operator[]` call (`self.cells[i]`), because `Array.operator[]`'s bounds check throws and any `throw`/`new` disqualified a method. The analysis now accepts a `throw` (when the body has no `try`/`defer`, since `grav_throw` may run a destructor of the previous exception before unwinding), `new` of a destructor-free class whose constructor chain only sets its own fields, virtual calls on `self` resolved against the exact class being built/thrown, and `str()` of plain values; it now also inspects operator methods, `for` loops over objects/iterators and property getters, which it previously skipped. Operator sites (`[]`, `[]=`, binary operators) and statement hoists use it. Recursion results that rest on an in-progress assumption are kept only when the outermost question succeeds. Also fixes a pre-existing use-after-free (a string field passed to a method that reassigns it). | Grid simulation −26% instructions (release list 16% → 5.5%), object-chain workload −4.7%, JSON −0.5%, string workload unchanged; output identical; ASan/UBSan and TSan clean, plus adversarial tests in `tests/unit/release_free.grav`. |
| `200f741` | `arena { }` scoped allocation (to-do 5, signed off as an additive syntax change). Contextual keyword (only before `{`); objects `new` creates on the thread while the block runs are bump-allocated from 64 KiB chunks; each chunk counts live objects against a bias the block's end removes, so whichever comes last frees it (any thread), and escaping objects keep their memory. Closed on every exit through the unwind registry. Compiled in only when a program uses it (`GRAV_ARENAS`), so other programs are byte-for-byte the same code. | Allocation-heavy loop with a per-iteration arena ~19% less CPU than without; programs without arenas: identical instruction counts. Grammars, LSP, docs and `tests/unit/arena.grav` updated. |
| `ddbea7e` | Uniqueness, step 1 (to-do 4): `s += x` on a string appends in place when the slot holds the only reference. Decided at run time from the string's own count (no static uniqueness analysis): count 1 means no other holder exists — every holder is counted (locals, fields, parameters a function assigns, captures, collections, the release list), no interior pointer is ever handed out as a string, and borrowed field arguments are already excluded for methods that store strings into fields. Otherwise a new string in the size class for the new length, as before; classes grow geometrically, so a string built this way is copied O(log n) times and ends in the same class as before (same memory). Interpolations and `+` chains on the right are appended piece by piece (`grav_str_appendf`/`appendn`), skipping their temporary. The slot is still read after the value is evaluated. | 160,000 appends: 22.4 s → 0.04 s CPU, peak RSS unchanged; interpolation −0.6% instructions (shared formatting loop). Verified by `tests/unit/unique_strings.grav` (13 alias tests across every construct) and a differential run of all 101 tests/examples (80 unit tests, 21 examples) with `-DGRAV_STR_INPLACE=0` (passed through `CC`): identical output. Probing it found that struct / fixed-array parameters changed inside a function borrowed the caller's strings (a use-after-free on `main`, fixed first in its own commit). |
| *(pending commit)* | Uniqueness, step 2: `s = s + ...` and `s = "${s}..."` lower to the same append as `s += ...` when the target is a place that evaluates the same however often (a variable, or a chain of fields from a variable, `self` or a static) and the generated call's first piece is exactly that target. That second condition carries the evaluation order: when a later operand could change the target, it is already read into a temporary first (left to right), the call no longer starts with it, and the assignment stays as it was. | Both forms, 160,000 appends: 12.3 s / 12.6 s → 4 ms each; peak RSS unchanged. `tests/unit/unique_strings.grav` +3 tests (aliases, fields, statics, `s = s + s`, `%`, order with an operand that changes `s`); differential run of the 101 tests/examples identical. |
| `9108497` | Documented why array literals are deliberately *not* given that relaxation (they always lower to a heap collection whose construction can capture a reference through a closure not reachable from the literal's elements — relaxing is unsound). | Prevents a future use-after-free regression. |

Earlier escape-analysis / stack-promotion groundwork also landed on `main`
(`a31ade6`, `6d45508`, `ea9c407`, `24f6dff`, `1a1f82c`, docs in `59bc743`):
stack-promotion of non-escaping `new` locals and temporaries, string-field
defaults, single-base-class support, and borrowed-argument summaries.

## To-do (prioritized)

Safe, improve-both, regress-neither items first; riskier / constraint-touching
items last with their caveats called out.

1. ~~**Autorelease-list traffic in provably non-throwing scopes**~~ — *done* (see
   "Done": profiled, then attacked through the release-free analysis). What is
   left on the list is mostly call results that are genuinely needed until the
   statement ends. *Original note:* — *low priority, marginal.* The autorelease pool exists mainly for exception safety (one unwind
   handler drains all temporaries), so eliminating it per-temporary generally
   trades pool ops for *more* unwind bookkeeping. Only worthwhile for statements
   proven not to throw between a temporary's creation and its last use. Investigate
   only if a profile shows pool traffic dominating a hot path; stack promotion is
   the better lever for the same temporaries and is already applied where it helps.

2. ~~**Reduce zeroing on construction**~~ — *done for the safe part* (see
   `grav_obj_zalloc` above). Skipping the zeroing outright is still open and still
   needs a watertight initialization analysis; the visible-memset change already
   lets the C compiler remove the overwritten part. *Original note:* — *medium risk.* `new` zero-initializes the
   whole object; for objects whose constructor sets every field the zeroing is
   partly redundant. Needs care around partially-initialized state on an early
   throw and around string/reference field defaults. Only pursue with a watertight
   initialization analysis.

3. ~~**Immortal / skip-refcount constants**~~ — *investigated; nothing left to
   take safely* (see "Investigated and rejected"). *Original note:* — *medium risk, mixed.* Known-immortal
   objects (string literals, singletons) could skip retain/release entirely, saving
   refcount traffic on hot constants. The per-operation immortal check must not slow
   the common path; measure before committing.

4. **Uniqueness / copy-on-write** — *in progress, as a run-time check rather than
   a static analysis.* Arrays, maps and objects are shared references (never
   copied implicitly) and structs / fixed arrays are copied by definition, so the
   copies that cost are strings, where every change builds a new one. A string's
   reference count says at run time whether anything else can see it.
   - Step 1, in-place `+=`: *done* (see "Done").
   - Step 2, `s = s + ...` and `s = "${s}..."`: *done* (see "Done").
   - Step 3: `StringBuilder.toString()` hands over its block when it is already
     the right size class (copy-on-write: the builder copies before its next
     write only while that string is alive).
   - Step 4 (only if a profile shows it): `Str` functions reuse a temporary
     argument nothing else holds.
   *Original note:* — *high risk, correctness.* Biggest potential
   memory win, but a wrong uniqueness judgment silently corrupts data. Out of scope
   until there is a sound, well-tested uniqueness analysis.

5. ~~**User-facing `arena { }` scoped allocation**~~ — *done* (signed off as an
   additive syntax change; see "Done").

## Investigated and rejected

- **Uniform `__vt`/`__type` merge** (reach the vtable via `__type->vtable` for
  *all* objects): shrank every object but added a dependent load per virtual call
  (~15% dispatch regression). Replaced by the per-class approach in `cfc6425`,
  which regresses nothing.
- **Escape-analysis relaxation for array literals** (see `9108497`): unsound in
  this language because array literals always lower to a heap collection; the safe
  guard makes the change dead code. Do not retry.
- **Sub-16-byte header bit-packing**: rejected — reference-count overflow risk.
- **Immortal constants** (to-do 3): string literals are already immortal at no
  cost: codegen emits no retain when a literal is assigned or stored (across all
  examples only two cold runtime paths still retain a literal), and releasing one
  is the existing range check in `grav_shdr`. The only object candidate found is
  field-less data-enum variants (`Shape.Empty`), which allocate on every use;
  sharing one static instance would be observable — `==` without `operator==`,
  `Object.identical` and identity-keyed `HashMap`s compare identity, and
  `free`/`weak` on a shared instance would affect every use — so it breaks the
  behaviour-preserving rule. A per-release immortal check would then cost every
  `grav_release` with nothing to skip. Do not retry without an identity-free
  language guarantee.
