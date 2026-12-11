#!/usr/bin/env bash
# The whole-build cache (driver/build_cache.cpp): a program built before, from the
# same sources with the same compiler and settings, is copied out of the cache.
# Where the binary goes is no part of the key; settings that change the C are;
# and a cached binary replaces one that is running (Linux refuses to write over a
# running executable: the build used to start over, a full C compile).
set -u
cd "$(dirname "$0")/.."
GRAV="${GRAVC:-build/gravc}"
case "$GRAV" in /*) ;; *) GRAV="$(pwd)/$GRAV" ;; esac
T="$(mktemp -d)"; P=""
trap '[ -n "$P" ] && kill "$P" 2>/dev/null; rm -rf "$T"' EXIT
export GRAV_CACHE="$T/cache" GRAV_STD="$(pwd)/lib"
fail() { echo "FAIL (build-cache) $1"; exit 1; }
cat > "$T/p.grav" <<'GRAV'
import "std"
fn main() {
    let args = Process.args()
    if (!args.isEmpty()) { Thread.sleepMs(Format.toInt(args[0])) }
    println("ready")
}
GRAV
reused() { grep -q 'reused the cached build' "$T/out"; }
( cd "$T" && "$GRAV" build -v p.grav -o a >"$T/out" 2>&1 ) || fail "the first build failed: $(cat "$T/out")"
( cd "$T" && "$GRAV" build -v p.grav -o b >"$T/out" 2>&1 ) && reused || fail "another output path did not reuse the build"
[ "$("$T/b")" = ready ] || fail "the reused binary does not run"
( cd "$T" && GRAV_BIASED=1 "$GRAV" build -v p.grav -o c >"$T/out" 2>&1 ) && ! reused || fail "GRAV_BIASED=1 reused a build made without it"
# A running program is replaced, not written over; it keeps running.
"$T/a" 3000 >"$T/running" & P=$!
sleep 0.3
( cd "$T" && "$GRAV" build -v p.grav -o a >"$T/out" 2>&1 ) && reused || fail "a running binary made the build start over: $(cat "$T/out")"
[ "$("$T/a")" = ready ] || fail "the replaced binary does not run"
wait "$P"; P=""
[ "$(cat "$T/running")" = ready ] || fail "the running program was disturbed"
ls -A "$T" | grep -q '^\.a\.grav' && fail "a temporary copy was left behind"
echo "build-cache: ok"
