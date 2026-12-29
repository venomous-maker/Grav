# The test suite

How Grav's own tests are laid out and run. For writing tests in a Grav program,
see [Testing](../docs/learn/19-testing.md).

## Running it

```bash
cmake --build build -j 4
GRAVC=$PWD/build/gravc GRAV_STD=$PWD/lib O2=all bash tests/run.sh
```

- `GRAVC` is the compiler to test (default `build/gravc`, else `~/.local/bin/grav`).
- `GRAV_STD` is the standard library it uses. Set it to this checkout's `lib`:
  otherwise a compiler can pick up an installed library of another version.
- `O2=all` builds every unit test with `-O2` too, as a release does. Without it,
  only the tests that lean most on the runtime and on generics get the second
  build.
- `JOBS=N` runs at most N builds at once (default: one per CPU). On a shared
  machine, `JOBS=2 nice bash tests/run.sh`.
- `TMPDIR` is where builds and their outputs go.

The last lines say how it went: `passed: N   failed: 0`, then the summary line of
each extra check (documentation snippets, packages, editors, and so on). A
failure prints `FAIL (<kind>) <file>` with a diff against what was expected.

`bash tests/run.sh --update` rewrites the expected outputs from what the
programs print now. Use it only when an output was meant to change, and read
`git diff tests/expected` before committing.

A whole run takes several minutes. To check one change quickly, run the tests
that touch it (below), then the whole suite before committing.

## What it runs

| Folder or script | What | Checked against |
|------------------|------|-----------------|
| `examples/*.grav`, `examples/apps/`, `examples/project/` | every example is built, run, and built again in release mode | `tests/expected/<name>.out` (stdout and stderr), if present; otherwise it must exit cleanly |
| `tests/unit/*.grav` | `test` blocks, run with `grav test` (and `-O2`) | `tests/expected/unit_<name>.out`: the runner's whole report |
| `tests/lib/*.grav` | programs that use whole standard-library modules | `tests/expected/lib_<name>.out` |
| `lib/*/*.grav` | each standard-library file must check on its own | no errors |
| `tests/errors/*.grav` | programs that must **not** compile | `tests/expected/errors_<name>.out`: `grav check`'s diagnostics |
| `tests/warnings/*.grav` | programs that compile with warnings | `tests/expected/warnings_<name>.out` |
| `tests/fmt/*.in` | `grav fmt` | `tests/expected/fmt_<name>.out`, and formatting the result again changes nothing |
| `tests/lintfix/*.in` | `grav lint --fix` | `tests/expected/lintfix_<name>.out` (the fixed file); it still compiles, and a second run changes nothing |
| `tests/bench/*.grav` | `grav bench` | the shape of the report (timings vary) |
| built-in checks | the entry point (`main(args)`, `main() -> int`), `grav cache`, `--quick` with and without TinyCC, `--filter` on a kept test program, and safety (names and arguments reach no shell; an import reads only Grav source) | written in `run.sh` |

Unit tests that time themselves (`Time.monotonicMs() - ...`) run after the rest,
one at a time, so other builds do not slow them down.

`run.sh` then runs these scripts, each also usable on its own:

| Script | Checks |
|--------|--------|
| `tests/docs.sh [name]` | every complete ```` ```grav ```` block in `docs/**/*.md` (one with `fn main` and no `// file:` header) compiles and runs; when an `Output:` line and a ```` ```text ```` block follow, its stdout must match exactly. `tests/docs.sh 19` checks only files whose name contains `19`. |
| `tests/packages.sh` | the package manager, against local git repositories (no network) |
| `tests/fmt_files.sh` | `grav fmt` on a tree someone else wrote: links are not followed or written through |
| `tests/limits.sh` | input built to exhaust the compiler ends in a diagnostic, never a crash or a hang |
| `tests/infer_cache.sh` | the inference cache: an unchanged program needs one checking pass |
| `tests/lazy_methods.sh` | lazy library instance methods: edits build as with every method copied |
| `tests/many_uses.sh` | many files repeating the same `use` lines cost the front end once |
| `tests/build_cache.sh` | the whole-build cache: its key, and replacing a running binary |
| `tests/editors.sh` | what editors are told about types (`grav check --types`, inlay hints, completion), with and without a compiler |
| `tests/grammar.sh` | syntax colouring: the TextMate grammars and the Neovim syntax, when their tools are installed |

The standard library's API pages must match its source as well:
`node docs/std/gen-api.js --check` (and without `--check` to regenerate them).

Not part of `run.sh`:

- `tests/ecosystem.sh [DIR...] [-j N] [--filter text]` tests the packages built
  on Grav (`../modules`, `../frameworks/*`) with this checkout's compiler. It
  needs the packages checked out, and the network the first time.
- `tests/stress/http_stress.grav`: throughput and memory of the HTTP server and
  client over TCP and TLS (`grav tests/stress/http_stress.grav --run`).

## Running one test

```bash
export GRAV_STD=$PWD/lib
build/gravc test tests/unit/closures.grav                     # its report
build/gravc test tests/unit/closures.grav | diff tests/expected/unit_closures.out -
build/gravc test tests/unit/closures.grav --filter counters   # some of its tests
build/gravc check tests/errors/variadic_lambda.grav           # an error test
```

Run a test you change in every build, as a release is:

```bash
for m in "" -O2 --sanitize --race --quick; do build/gravc test tests/unit/closures.grav $m | tail -1; done
```

(`--quick` needs TinyCC beside the compiler: an installed `grav` built with
`install.sh --with-tcc` has it, `build/gravc` falls back to `cc` and says so.)

## Adding a test

- **A language or library feature:** a `test "..."` in the `tests/unit` file for
  its area, or a new `tests/unit/<area>.grav`. Write the expected output with
  `build/gravc test tests/unit/<area>.grav > tests/expected/unit_<area>.out`
  and read it. A test should fail on the code before your change.
- **An error message:** a small program in `tests/errors/<what>.grav`, its
  expected output from `build/gravc check tests/errors/<what>.grav >
  tests/expected/errors_<what>.out 2>&1`. Several type errors may share one
  file; a parse error stops at the first, so give each its own.
- **A warning:** the same in `tests/warnings/`.
- **A documentation example:** a ```` ```grav ```` block with `fn main`,
  followed by `Output:` and a ```` ```text ```` block; `tests/docs.sh` checks it.
- **Formatting:** `tests/fmt/<what>.in` and its expected output.

Expected outputs hold paths as the runner prints them (`tests/unit/x.grav:3:5`),
so run commands from the checkout's root.
