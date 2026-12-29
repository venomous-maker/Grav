#!/usr/bin/env bash
# Builds and runs every example, comparing its output with the golden file in
# tests/expected/<name>.out (stdout + stderr). Examples without a golden file
# only need to build and exit cleanly.
#
#   tests/run.sh            run everything
#   tests/run.sh --update   rewrite the golden files from the current output
#   O2=all tests/run.sh     every unit test also built with -O2 (by default, some)
#   JOBS=4 tests/run.sh     at most 4 builds at a time (default: one per CPU)
#
# Builds run in parallel; each test's result is printed in the usual order once
# all are done. Test files that time themselves (Time.monotonicMs() - ...) run
# after the rest, one at a time, so other builds do not slow them down.
set -u
cd "$(dirname "$0")/.."
GRAV="${GRAVC:-./build/gravc}"
[ -x "$GRAV" ] || GRAV="$HOME/.local/bin/grav"
UPDATE=0; [ "${1:-}" = "--update" ] && UPDATE=1
JOBS="${JOBS:-$(nproc 2>/dev/null || echo 4)}"
TMP="$(mktemp -d)"; trap 'rm -rf "$TMP"' EXIT
mkdir -p tests/expected "$TMP/jobs"

# ── jobs ────────────────────────────────────────────────────────────────────
# Each job writes what it prints to jobs/N.out and its outcome to jobs/N.res
# ("pass", "fail" or "none"), in its own scratch directory jobs/N.d.
n=0
running=0
spawn() { # job function and its arguments
  local id; id=$(printf '%05d' "$n"); n=$((n+1))
  mkdir -p "$TMP/jobs/$id.d"
  ( J="$TMP/jobs/$id.d"; "$@" >"$TMP/jobs/$id.out" 2>&1; ) &
  running=$((running+1))
  if [ "$running" -ge "$JOBS" ]; then wait -n; running=$((running-1)); fi
}
note() { # a line printed in order among the results, counting for nothing
  local id; id=$(printf '%05d' "$n"); n=$((n+1))
  printf '%s\n' "$1" >"$TMP/jobs/$id.out"; echo none >"$TMP/jobs/$id.res"
}
settle() { wait; running=0; }
res() { echo "$1" >"${J%.d}.res"; }

run_example() { # file, stdin, args...
  local f="$1"; shift
  local stdin="$1"; shift
  local name; name="$(echo "${f#examples/}" | sed 's|^tests/||; s|/|_|g; s|\.grav$||')"
  local bin="$J/$name" out="$J/$name.out" gold="tests/expected/$name.out"
  if ! "$GRAV" "$f" --emit bin -o "$bin" >"$J/err" 2>&1; then
    echo "FAIL (compile) $f"; sed 's/^/    /' "$J/err"; res fail; return
  fi
  if ! printf '%b' "$stdin" | "$bin" "$@" >"$out" 2>&1; then
    echo "FAIL (exit)    $f"; sed 's/^/    /' "$out" | tail -20; res fail; return
  fi
  if [ $UPDATE = 1 ]; then cp "$out" "$gold"; echo "updated $gold"; res pass; return; fi
  if [ -f "$gold" ] && ! diff -q "$gold" "$out" >/dev/null; then
    echo "FAIL (output)  $f"; diff "$gold" "$out" | sed 's/^/    /' | head -30; res fail; return
  fi
  echo "ok   $f"; res pass
}
# `grav test` files: the runner's report is golden-checked (it may exit 1 on
# purpose, since some of these tests are meant to fail).
run_unit() {
  local f="$1" name; name="unit_$(basename "$f" .grav)"; local gold="tests/expected/$name.out"
  "$GRAV" test "$f" >"$J/$name.out" 2>&1
  if [ $UPDATE = 1 ]; then cp "$J/$name.out" "$gold"; echo "updated $gold"; res pass; return; fi
  if [ ! -f "$gold" ] || ! diff -q "$gold" "$J/$name.out" >/dev/null; then
    echo "FAIL (test)    $f"; diff "$gold" "$J/$name.out" 2>&1 | sed 's/^/    /' | head -30; res fail
  else echo "ok   $f (grav test)"; res pass; fi
}
# The same tests optimized, as programs are built: the C compiler then relies on rules
# of C that -Og does not (1.21.0 passed every test, and crashed real programs).
run_unit_o2() {
  local f="$1" name; name="unit_$(basename "$f" .grav)"; local gold="tests/expected/$name.out"
  "$GRAV" test -O2 "$f" >"$J/$name.o2" 2>&1
  if ! diff -q "$gold" "$J/$name.o2" >/dev/null; then
    echo "FAIL (test -O2) $f"; diff "$gold" "$J/$name.o2" 2>&1 | sed 's/^/    /' | head -30; res fail
  else echo "ok   $f (grav test -O2)"; res pass; fi
}
# Every standard-library module type-checks on its own (as an editor checks it).
run_lib() {
  if ! "$GRAV" check "$1" >"$J/err" 2>&1; then
    echo "FAIL (lib)     $1"; grep -v '^ ' "$J/err" | head -5 | sed 's/^/    /'; res fail
  else res pass; fi
}
# Programs that must not compile: `grav check`'s diagnostics are golden-checked.
run_error() {
  local f="$1" name; name="errors_$(basename "$f" .grav)"; local gold="tests/expected/$name.out"
  "$GRAV" check "$f" >"$J/$name.out" 2>&1 && echo "    (compiled, but should not)" >>"$J/$name.out"
  if [ $UPDATE = 1 ]; then cp "$J/$name.out" "$gold"; echo "updated $gold"; res pass; return; fi
  if [ ! -f "$gold" ] || ! diff -q "$gold" "$J/$name.out" >/dev/null; then
    echo "FAIL (errors)  $f"; diff "$gold" "$J/$name.out" 2>&1 | sed 's/^/    /' | head -30; res fail
  else echo "ok   $f (errors)"; res pass; fi
}
# Programs that compile with warnings: `grav check`'s report is golden-checked.
run_warn() {
  local f="$1" name; name="warnings_$(basename "$f" .grav)"; local gold="tests/expected/$name.out"
  "$GRAV" check "$f" >"$J/$name.out" 2>&1 || echo "    (did not compile)" >>"$J/$name.out"
  if [ $UPDATE = 1 ]; then cp "$J/$name.out" "$gold"; echo "updated $gold"; res pass; return; fi
  if [ ! -f "$gold" ] || ! diff -q "$gold" "$J/$name.out" >/dev/null; then
    echo "FAIL (warnings) $f"; diff "$gold" "$J/$name.out" 2>&1 | sed 's/^/    /' | head -30; res fail
  else echo "ok   $f (warnings)"; res pass; fi
}
# `grav bench`: the bench blocks run (and the tests do not); timings vary, so only the shape is checked.
run_bench() {
  local f="$1" out="$J/bench_$(basename "$1" .grav).out"
  if "$GRAV" bench "$f" >"$out" 2>&1 && grep -q "running 2 benches" "$out" && [ "$(grep -c '/op' "$out")" = 2 ] && ! grep -q FAIL "$out"; then
    echo "ok   $f (bench)"; res pass
  else echo "FAIL (bench)   $f"; sed 's/^/    /' "$out" | head -10; res fail; fi
}
# A test program kept with --emit bin takes `--filter` itself, as `grav test` does.
run_kept_filter() {
  printf 'test "alpha" { assert(true) }\ntest "beta" { assert(true) }\n' >"$J/kept.grav"
  local one="running 2 tests
  ok    beta
result: 1 passed, 0 failed, 1 filtered out"
  if "$GRAV" test "$J/kept.grav" --emit bin -o "$J/kept" >"$J/err" 2>&1 &&
     [ "$("$J/kept" --filter bet 2>&1)" = "$one" ] && [ "$("$J/kept" --filter=bet 2>&1)" = "$one" ] &&
     [ "$(GRAV_TEST_FILTER=alpha "$J/kept" --filter bet 2>&1)" = "$one" ] &&
     "$J/kept" | grep -q "2 passed" && ! "$J/kept" --filter >/dev/null 2>&1; then
    echo "ok   --filter on a kept test program"; res pass
  else echo "FAIL (filter)  a kept test program ignores --filter"; sed 's/^/    /' "$J/err"; res fail; fi
}
# `grav fmt` on tests/fmt/*.in: golden-checked, and formatting its result changes nothing.
run_fmt() {
  local f="$1" name; name="fmt_$(basename "$f" .in)"; local gold="tests/expected/$name.out"
  "$GRAV" fmt - <"$f" >"$J/$name.out" 2>&1
  if [ $UPDATE = 1 ]; then cp "$J/$name.out" "$gold"; echo "updated $gold"; res pass; return; fi
  if [ ! -f "$gold" ] || ! diff -q "$gold" "$J/$name.out" >/dev/null; then
    echo "FAIL (fmt)     $f"; diff "$gold" "$J/$name.out" 2>&1 | sed 's/^/    /' | head -30; res fail
  elif ! "$GRAV" fmt - <"$J/$name.out" | diff -q "$J/$name.out" - >/dev/null; then
    echo "FAIL (fmt)     $f: formatting the result again changes it"; res fail
  else echo "ok   $f (fmt)"; res pass; fi
}
# `grav lint --fix`: the fixed file is golden-checked, still compiles, and a second run changes nothing.
run_lintfix() {
  local f="$1" name; name="lintfix_$(basename "$f" .in)"; local gold="tests/expected/$name.out"
  local work="$J/$name.grav"
  cp "$f" "$work"
  "$GRAV" lint --fix "$work" >"$J/$name.log" 2>&1
  if [ $UPDATE = 1 ]; then cp "$work" "$gold"; echo "updated $gold"; res pass; return; fi
  cp "$work" "$J/$name.again.grav"
  "$GRAV" lint --fix "$J/$name.again.grav" >/dev/null 2>&1
  if [ ! -f "$gold" ] || ! diff -q "$gold" "$work" >/dev/null; then
    echo "FAIL (lint --fix) $f"; diff "$gold" "$work" 2>&1 | sed 's/^/    /' | head -30; sed 's/^/    /' "$J/$name.log" | tail -5; res fail
  elif ! diff -q "$work" "$J/$name.again.grav" >/dev/null; then
    echo "FAIL (lint --fix) $f: a second run changes it again"; res fail
  elif ! "$GRAV" check "$work" >/dev/null 2>&1; then
    echo "FAIL (lint --fix) $f: the fixed file does not compile"; res fail
  else echo "ok   $f (lint --fix)"; res pass; fi
}
# Project test suites run with `grav test` from the project directory.
run_project() {
  local p="$1" name; name="project_$(basename "$p")"; local gold="tests/expected/$name.out"
  local G; G="$(cd "$(dirname "$GRAV")" && pwd)/$(basename "$GRAV")"
  (cd "$p" && "$G" test tests/*.grav) >"$J/$name.out" 2>&1
  if [ $UPDATE = 1 ]; then cp "$J/$name.out" "$gold"; echo "updated $gold"; res pass; return; fi
  if [ ! -f "$gold" ] || ! diff -q "$gold" "$J/$name.out" >/dev/null; then
    echo "FAIL (test)    $p"; diff "$gold" "$J/$name.out" 2>&1 | sed 's/^/    /' | head -30; res fail
  else echo "ok   $p (grav test)"; res pass; fi
}
# Every example must also build in release mode (no tracing, -O3).
run_release() {
  if ! "$GRAV" "$1" --release --emit bin -o "$J/rel" >"$J/err" 2>&1; then
    echo "FAIL (release) $1"; sed 's/^/    /' "$J/err"; res fail
  else res none; fi
}
# The documentation's snippets must compile and print what the docs claim
# (tests/docs.sh runs its own builds in parallel).
# The entry point: `fn main(args: Array<string>)` gets the command-line arguments
# (not the program's name), and `fn main() -> int` sets the exit status.
run_entry() {
  local d="$J/entry" out st
  mkdir -p "$d"
  printf 'import "std"\nfn main(args: Array<string>) -> int {\n    for (a in args) { print("[${a}]") }\n    args.push("own")\n    print("${args.size()} ${argc()}")\n    return args.size() == 0 ? 9 : 3\n}\n' > "$d/args.grav"
  printf 'import "std"\nfn main(args: Array<string>) { print("none: ${args.size()}") }\n' > "$d/none.grav"
  printf 'import "std"\nfn main() -> int { print("ok"); return 0 }\n' > "$d/zero.grav"
  for p in args none zero; do
    if ! "$GRAV" "$d/$p.grav" --emit bin -o "$d/$p" >"$J/err" 2>&1; then
      echo "FAIL (compile) entry point $p"; sed 's/^/    /' "$J/err"; res fail; return
    fi
  done
  out="$("$d/args" one 'two words' '' 2>&1)"; st=$?
  if [ "$out" != "$(printf '[one]\n[two words]\n[]\n4 4')" ] || [ $st != 3 ]; then
    echo "FAIL (entry)   main(args) -> int (exit $st)"; echo "$out" | sed 's/^/    /'; res fail; return
  fi
  out="$("$d/none" 2>&1)"; st=$?
  if [ "$out" != "none: 0" ] || [ $st != 0 ]; then echo "FAIL (entry)   main(args) with none"; res fail; return; fi
  out="$("$d/zero" 2>&1)"; st=$?
  if [ "$out" != "ok" ] || [ $st != 0 ]; then echo "FAIL (entry)   main() -> int returning 0"; res fail; return; fi
  echo "ok   entry point: main(args), main() -> int"; res pass
}
# Names and arguments reach no shell (a `$(...)` in either runs nothing), and an import
# reads only Grav source (a diagnostic would quote any other file's lines).
run_safety() {
  local d="$J/safe" g out
  g="$(cd "$(dirname "$GRAV")" && pwd)/$(basename "$GRAV")"
  mkdir -p "$d"
  printf 'import "std"\nfn main() { for (i in 1..argc()) { print("[${argv(i)}]") } }\n' > "$d/args.grav"
  cp "$d/args.grav" "$d/"'a$(touch PWNED)"`touch PWNED`.grav'
  out="$(cd "$d" && "$g" run args.grav -- '$(touch PWNED)' 'a"b' "it's" '' 2>/dev/null)"
  if [ "$out" != "$(printf '[$(touch PWNED)]\n[a"b]\n[it'"'"'s]\n[]')" ]; then
    echo "FAIL (safety)  grav run passes its arguments as they are"; echo "$out" | sed 's/^/    /'; res fail; return
  fi
  (cd "$d" && "$g" build 'a$(touch PWNED)"`touch PWNED`.grav' -o 'o$(touch PWNED)' >/dev/null 2>&1)
  if [ -e "$d/PWNED" ] || [ ! -x "$d/"'o$(touch PWNED)' ]; then
    echo "FAIL (safety)  a file or output name ran a command, or did not build"; res fail; return
  fi
  printf 'TOKEN=not-for-diagnostics\n' > "$d/.env"
  printf 'import "./.env"\nfn main() {}\n' > "$d/imp.grav"
  out="$("$g" check "$d/imp.grav" 2>&1)"
  if grep -q "not-for-diagnostics" <<<"$out" || ! grep -q "not a .grav file" <<<"$out"; then
    echo "FAIL (safety)  an import of a file that is not Grav source"; echo "$out" | head -5 | sed 's/^/    /'; res fail; return
  fi
  # a diagnostic and an uncaught exception show control characters escaped (issue #108)
  printf 'fn main() {\n  let x: int = "a\033[2J\302\233K\342\200\256"\n}\n' > "$d/ctl.grav"
  printf 'fn main() { throw new ValueError("b\033[2J\302\205c") }\n' > "$d/thr.grav"
  out="$("$g" check "$d/ctl.grav" 2>&1; (cd "$d" && "$g" run thr.grav 2>&1))"
  if LC_ALL=C grep -q $'\033\|\302\233\|\302\205\|\342\200\256' <<<"$out" || ! grep -qF 'a\x1b[2J\u{009b}K\u{202e}' <<<"$out" || ! grep -qF 'b\x1b[2J\u{0085}c' <<<"$out"; then
    echo "FAIL (safety)  control characters reach the terminal raw"; echo "$out" | cat -v | head -8 | sed 's/^/    /'; res fail; return
  fi
  echo "ok   no shell for names and arguments; imports read only .grav files; output escaped"; res pass
}
# `grav cache` reports a fresh cache's parts and `grav cache clean` empties them.
run_cache() {
  local c="$J/cache"
  GRAV_CACHE="$c" "$GRAV" build tests/unit/generic_fold.grav -o "$J/cached" >"$J/err" 2>&1 \
    && GRAV_CACHE="$c" "$GRAV" cache >"$J/info" 2>&1 \
    && grep -q "binaries .*(2 built programs" "$J/info" \
    && GRAV_CACHE="$c" "$GRAV" cache clean >"$J/clean" 2>&1 \
    && GRAV_CACHE="$c" "$GRAV" cache | grep -q "total     0 B" \
    && ! GRAV_CACHE="$c" "$GRAV" cache clean nonsense >/dev/null 2>&1
  if [ $? -ne 0 ]; then
    echo "FAIL (cache)   grav cache"; cat "$J/err" "$J/info" "$J/clean" 2>/dev/null | sed 's/^/    /'; res fail
  else echo "ok   grav cache (info, clean)"; res pass; fi
}
# `--quick` without TinyCC says so and builds with cc; with TinyCC (on PATH here, if
# installed) the program builds with it and runs the same.
run_quick() {
  local out
  # (a tcc in /usr/bin would be found: then only the check with TinyCC runs)
  out="$(PATH=/usr/bin:/bin GRAV_CACHE="$J/qcache" "$GRAV" test --quick tests/unit/decimal.grav 2>&1)"
  if [ ! -x /usr/bin/tcc ] && { ! grep -q "quick needs TinyCC" <<<"$out" || ! grep -q "passed, 0 failed" <<<"$out"; }; then
    echo "FAIL (quick)   --quick without TinyCC"; echo "$out" | tail -5 | sed 's/^/    /'; res fail; return
  fi
  # TinyCC on PATH, else the one install.sh --with-tcc put beside an installed grav
  # (the compiler under test is not installed, so it would not find that one itself).
  local tccdir=""
  if command -v tcc >/dev/null 2>&1; then tccdir="$(dirname "$(command -v tcc)")"
  elif command -v grav >/dev/null 2>&1 && [ -x "$(dirname "$(command -v grav)")/../share/grav/tcc/bin/tcc" ]; then
    tccdir="$(dirname "$(command -v grav)")/../share/grav/tcc/bin"; fi
  if [ -n "$tccdir" ]; then
    # Programs that use the std's 128-bit arithmetic, checked arithmetic and NaN: TinyCC
    # has none of them, and must build them all (no "building with cc").
    local t
    for t in decimal sys_math types; do
      out="$(PATH="$tccdir:$PATH" GRAV_CACHE="$J/qcache2" "$GRAV" test --quick tests/unit/$t.grav 2>&1)"
      if grep -q "building with cc" <<<"$out" || ! grep -q "passed, 0 failed" <<<"$out"; then
        echo "FAIL (quick)   --quick with TinyCC: tests/unit/$t.grav"; echo "$out" | tail -5 | sed 's/^/    /'; res fail; return
      fi
    done
    echo "ok   --quick (TinyCC, and the fallback to cc)"
  else echo "ok   --quick (the fallback to cc; no TinyCC found)"; fi
  res pass
}
run_docs() {
  if bash tests/docs.sh >"$J/docs.out" 2>&1; then tail -1 "$J/docs.out"; res none
  else cat "$J/docs.out"; res fail; fi
}
times_itself() { grep -q 'Time\.monotonicMs() -' "$1"; }

# ── the tests ───────────────────────────────────────────────────────────────
# The snippets of the documentation first: they run alongside everything else,
# with their own pool of builds.
docs_id=""
if [ $UPDATE = 0 ] && [ -x tests/docs.sh ]; then docs_id=$(printf '%05d' "$n"); spawn run_docs; fi
for f in examples/*.grav examples/apps/*.grav; do
  case "$(basename "$f")" in
    14_input_args.grav) spawn run_example "$f" 'Ada\n7\n3.5\nyes\nextra1\nextra2\n' alpha beta ;;
    *)                  spawn run_example "$f" '' ;;
  esac
done
spawn run_example examples/project/main.grav ''
# The bank_server project: its self-test (a scripted API session) and its unit tests.
spawn run_example examples/apps/bank_server/src/main.grav ''
# Library tests: every standard-library module, golden-checked like the examples.
for f in tests/lib/*.grav; do spawn run_example "$f" ''; done
timed=()
for f in tests/unit/*.grav; do
  if times_itself "$f"; then timed+=("$f"); note "@timed $f"; else spawn run_unit "$f"; fi
done
# (those that lean on the runtime and on generic types; all of them with O2=all, as a release does)
if [ $UPDATE = 0 ]; then
  for f in tests/unit/*.grav; do
    times_itself "$f" && continue
    case "${O2:-} $(basename "$f" .grav)" in
      all\ *|*\ arc|*\ arena|*\ classes|*\ closures|*\ collections_more|*\ generic*|*\ hostile_input|*\ json*|*\ mem|*\ panics|*\ traits|*\ types|*\ unique_strings) spawn run_unit_o2 "$f" ;;
    esac
  done
fi
for f in lib/*/*.grav; do spawn run_lib "$f"; done
note "ok   lib/*/*.grav (each checks on its own)"
for f in tests/errors/*.grav; do spawn run_error "$f"; done
for f in tests/warnings/*.grav; do spawn run_warn "$f"; done
for f in tests/bench/*.grav; do spawn run_bench "$f"; done
for f in tests/fmt/*.in; do spawn run_fmt "$f"; done
for f in tests/lintfix/*.in; do spawn run_lintfix "$f"; done
for p in examples/apps/bank_server; do spawn run_project "$p"; done
spawn run_cache
spawn run_kept_filter
spawn run_safety
spawn run_entry
spawn run_quick
for f in examples/*.grav examples/apps/*.grav examples/project/main.grav examples/apps/bank_server/src/main.grav; do
  spawn run_release "$f"
done
settle
# Tests that time themselves, alone.
for f in "${timed[@]}"; do
  id=$(grep -lx "@timed $f" "$TMP"/jobs/*.out | head -1); id=$(basename "$id" .out)
  ( J="$TMP/jobs/$id.d"; mkdir -p "$J"; run_unit "$f" >"$TMP/jobs/$id.out" 2>&1 )
done

# ── the report, in order ────────────────────────────────────────────────────
pass=0; fail=0
for out in "$TMP"/jobs/*.out; do
  id=$(basename "$out" .out)
  [ "$id" = "$docs_id" ] && continue              # (printed with the other checks below)
  cat "$out"
  case "$(cat "$TMP/jobs/$id.res" 2>/dev/null || echo fail)" in
    pass) pass=$((pass+1)) ;;
    fail) fail=$((fail+1)) ;;
  esac
done

echo "------------------------------------"
echo "passed: $pass   failed: $fail"

# The package manager, against local git repositories.
if [ $UPDATE = 0 ] && [ -x tests/packages.sh ]; then
  if bash tests/packages.sh >"$TMP/pkg.out" 2>&1; then tail -1 "$TMP/pkg.out"
  else cat "$TMP/pkg.out"; fail=$((fail+1)); fi
fi

# The compiler on input built to exhaust it: a diagnostic, never a crash or a hang.
if [ $UPDATE = 0 ] && [ -x tests/fmt_files.sh ]; then
  if bash tests/fmt_files.sh >"$TMP/fmtfiles.out" 2>&1; then tail -1 "$TMP/fmtfiles.out"
  else cat "$TMP/fmtfiles.out"; fail=$((fail+1)); fi
fi
if [ $UPDATE = 0 ] && [ -x tests/limits.sh ]; then
  if bash tests/limits.sh >"$TMP/limits.out" 2>&1; then tail -1 "$TMP/limits.out"
  else cat "$TMP/limits.out"; fail=$((fail+1)); fi
fi

# The inference cache: one checking pass after an edit, generic instances too.
if [ $UPDATE = 0 ] && [ -x tests/infer_cache.sh ]; then
  if bash tests/infer_cache.sh >"$TMP/infer.out" 2>&1; then tail -1 "$TMP/infer.out"
  else cat "$TMP/infer.out"; fail=$((fail+1)); fi
fi

# Lazy library instance methods: edits build as with every method copied.
if [ $UPDATE = 0 ] && [ -x tests/lazy_methods.sh ]; then
  if bash tests/lazy_methods.sh >"$TMP/lazy.out" 2>&1; then tail -1 "$TMP/lazy.out"
  else cat "$TMP/lazy.out"; fail=$((fail+1)); fi
fi

# A program of many files that repeat their `use` lines: what the front end holds.
if [ $UPDATE = 0 ] && [ -x tests/many_uses.sh ]; then
  if bash tests/many_uses.sh >"$TMP/uses.out" 2>&1; then tail -1 "$TMP/uses.out"
  else cat "$TMP/uses.out"; fail=$((fail+1)); fi
fi

# The whole-build cache: its key, and replacing a running binary.
if [ $UPDATE = 0 ] && [ -x tests/build_cache.sh ]; then
  if bash tests/build_cache.sh >"$TMP/bcache.out" 2>&1; then tail -1 "$TMP/bcache.out"
  else cat "$TMP/bcache.out"; fail=$((fail+1)); fi
fi

# What editors are told about types (grav check --types, inlay hints).
if [ $UPDATE = 0 ] && [ -x tests/editors.sh ]; then
  if bash tests/editors.sh >"$TMP/editors.out" 2>&1; then tail -1 "$TMP/editors.out"
  else cat "$TMP/editors.out"; fail=$((fail+1)); fi
fi

# Syntax coloring (TextMate grammar and Neovim syntax), when their tools are installed.
if [ $UPDATE = 0 ] && [ -x tests/grammar.sh ]; then
  if bash tests/grammar.sh >"$TMP/grammar.out" 2>&1; then tail -1 "$TMP/grammar.out"
  else cat "$TMP/grammar.out"; fail=$((fail+1)); fi
fi

# The standard-library pages' API sections must match the library source.
if command -v node >/dev/null; then
  if node docs/std/gen-api.js --check >"$TMP/api.out" 2>&1; then echo "ok   docs/std API sections"; pass=$((pass+1))
  else echo "FAIL (docs)    docs/std API sections are stale: run node docs/std/gen-api.js"; sed 's/^/    /' "$TMP/api.out"; fail=$((fail+1)); fi
fi

if [ -n "$docs_id" ]; then
  cat "$TMP/jobs/$docs_id.out"
  [ "$(cat "$TMP/jobs/$docs_id.res" 2>/dev/null || echo fail)" = fail ] && fail=$((fail+1))
fi
exit $((fail > 0))
