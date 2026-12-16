#!/usr/bin/env bash
# Lazy library instance methods (sema/monomorph.h, LazyPlan; driver/lazy_cache):
# a build keeps which methods of library generic instances its program used, and
# the next build copies only those. Each edit below must build and run exactly as
# with every method copied (GRAV_LAZY=0), whether the checker asks for a method it
# now needs (a new call) or only the C names it (a `for` loop's iterator(), made
# by the compiler: the build starts over with every method).
set -u
KEEP="${KEEP:-}"
cd "$(dirname "$0")/.."
GRAV="${GRAVC:-build/gravc}"
case "$GRAV" in /*) ;; *) GRAV="$(pwd)/$GRAV" ;; esac
T="$(mktemp -d)"; [ -n "$KEEP" ] || trap 'rm -rf "$T"' EXIT; [ -n "$KEEP" ] && echo "$T"
export GRAV_CACHE="$T/cache" GRAV_STD="$(pwd)/lib"
fail() { echo "FAIL (lazy-methods) $1"; exit 1; }

write() {   # write BODY: main's body, using a few library instances
  cat > "$T/p.grav" <<GRAV
import "std"
fn main() {
    let xs = new Array<int>()
    xs.push(3)
    xs.push(1)
    xs.push(2)
    let m = new HashMap<string, int>()
    m.put("a", 1)
    $1
    println("size \${xs.size()} \${m.get("a")}")
}
GRAV
}
# build NAME: emit the C and build the binary; the C with every method copied too
# (the C first: a binary built before from the same C comes from the build cache)
build() {
  GRAV_TIMES=1 "$GRAV" -c "$T/p.grav" -o "$T/$1.c" 2>"$T/$1.err" || { cat "$T/$1.err"; fail "$1: emitting the C failed"; }
  "$GRAV" build "$T/p.grav" -o "$T/p" 2>"$T/$1.build.err" || { cat "$T/$1.build.err"; fail "$1: the build failed"; }
  GRAV_LAZY=0 GRAV_CACHE="$T/full" "$GRAV" -c "$T/p.grav" -o "$T/$1.full.c" 2>/dev/null || fail "$1: the full C failed"
  # (a lambda's closure type in a method left out is not declared: dead code either way)
  for f in "$T/$1.c" "$T/$1.full.c"; do grep -v '^#line' "$f" | grep -v 'GravEnv_' | grep -v '^ *$' | sed "s#$T/[a-z0-9.]*##g" > "$f.cmp"; done
  cmp -s "$T/$1.c.cmp" "$T/$1.full.c.cmp" || fail "$1: the C differs from the C with every method copied"
}

write ""
build cold
grep -q "no library instance method" "$T/cold.err" || fail "the first build already had a plan"
[ "$("$T/p")" = "size 3 1" ] || fail "cold: $("$T/p")"
write ""
build warm
grep -q "library instance method(s) from the last build" "$T/warm.err" && ! grep -q "no library instance" "$T/warm.err" || fail "the second build used no plan"
[ "$("$T/p")" = "size 3 1" ] || fail "warm: $("$T/p")"
write 'xs.sortBy(fn(a: int, b: int) -> int { return a - b }); println("sorted ${xs.join(",")}")'     # calls nothing used before
build call
[ "$("$T/p" | head -1)" = "sorted 1,2,3" ] || fail "after a new call: $("$T/p")"
write 'let t = 0; for (x in xs) { t = t * 10 + x }; println("loop ${t}")'   # iterator(), named by the compiler
build loop
[ "$("$T/p" | head -1)" = "loop 312" ] || fail "after a new loop: $("$T/p")"
write 'm.remove("a"); m.put("a", 5)'                    # and back to a plain edit
build edit
[ "$("$T/p")" = "size 3 5" ] || fail "after an edit: $("$T/p")"
echo "lazy-methods: ok"
