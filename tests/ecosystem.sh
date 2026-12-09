#!/usr/bin/env bash
# The packages built on Grav, tested with this checkout's compiler: every
# package (a folder with grav.toml) under the given folders gets its
# dependencies installed, then each of its tests/*.grav runs with `grav test`.
# A change to the compiler or std that breaks a package shows up here before a
# release does (1.14.0's std.text.Locale and std.concurrency.Pool hid the
# packages' own Locale and Pool).
#
#   tests/ecosystem.sh                       ../modules and ../frameworks/* next to this checkout
#   tests/ecosystem.sh DIR...                the packages under these folders
#   tests/ecosystem.sh -j 4 --filter apogee- only packages whose name contains the text
#
# GRAVC picks the compiler (default build/gravc). Tests that need a server read
# its address from the environment (REDIS_URL, GRAV_DB_MYSQL, GRAV_DB_POSTGRES,
# ORBIT_DB) and skip without it, as each package's README says. Not part of
# tests/run.sh: it needs the packages checked out, and the network the first
# time to fetch their dependencies.
set -u
cd "$(dirname "$0")/.."
GRAV="${GRAVC:-build/gravc}"
case "$GRAV" in /*) ;; *) GRAV="$(pwd)/$GRAV" ;; esac
[ -x "$GRAV" ] || { echo "ecosystem: no compiler at $GRAV (build it first)"; exit 2; }
JOBS="$(nproc 2>/dev/null || echo 2)" FILTER="" TIMEOUT=600 DIRS=()
while [ $# -gt 0 ]; do
    case "$1" in
        -j) JOBS="$2"; shift ;;
        --filter) FILTER="$2"; shift ;;
        --timeout) TIMEOUT="$2"; shift ;;
        -h|--help) sed -n '2,18p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) DIRS+=("$1") ;;
    esac
    shift
done
if [ ${#DIRS[@]} -eq 0 ]; then
    for d in ../modules ../frameworks/*; do [ -d "$d" ] && DIRS+=("$d"); done
fi
[ ${#DIRS[@]} -gt 0 ] || { echo "ecosystem: skipped (no package folders next to this checkout; pass them as arguments)"; exit 0; }

# The packages: folders with a grav.toml, one level down (or the folder itself).
PKGS=()
for d in "${DIRS[@]}"; do
    d="$(cd "$d" && pwd)" || continue
    if [ -f "$d/grav.toml" ]; then PKGS+=("$d"); continue; fi
    for p in "$d"/*/; do [ -f "$p/grav.toml" ] && PKGS+=("${p%/}"); done
done
[ -z "$FILTER" ] || { f=(); for p in "${PKGS[@]}"; do [[ "$(basename "$p")" == *"$FILTER"* ]] && f+=("$p"); done; PKGS=("${f[@]+"${f[@]}"}"); }
[ ${#PKGS[@]} -gt 0 ] || { echo "ecosystem: no packages found"; exit 0; }

T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
echo "ecosystem: ${#PKGS[@]} packages, $GRAV"

# Dependencies first, one package at a time (they share the package cache).
# Only for a package that has some: `grav install` writes a grav.lock, and one
# with nothing in it would be a new file in a package that never had one.
for p in "${PKGS[@]}"; do
    if awk '/^\[dependencies\]/{d=1;next} /^\[/{d=0} d && /=/{f=1} END{exit !f}' "$p/grav.toml"; then
        (cd "$p" && "$GRAV" install >"$T/install.log" 2>&1) || {
            echo "FAIL (install) $(basename "$p")"; sed 's/^/    /' "$T/install.log" | tail -5; }
    fi
done

# Then every test file, JOBS at a time. One line each: name, result, seconds.
run_one() {
    local p="$1" t="$2" name start rc res
    name="$(basename "$p")/$(basename "$t")"
    start=$(date +%s)
    (cd "$p" && timeout "$TIMEOUT" "$GRAV" test "tests/$(basename "$t")") >"$T/$(basename "$p")-$(basename "$t").log" 2>&1
    rc=$?
    res="$(grep -E '^result:' "$T/$(basename "$p")-$(basename "$t").log" | tail -1)"
    if [ $rc = 0 ]; then printf 'ok   %-50s %4ss  %s\n' "$name" "$(($(date +%s) - start))" "${res#result: }"
    else
        [ $rc = 124 ] && res="timed out after ${TIMEOUT}s"; [ -n "$res" ] || res="did not compile"
        printf 'FAIL %-50s %4ss  %s\n' "$name" "$(($(date +%s) - start))" "${res#result: }"
    fi
}
export -f run_one
export GRAV T TIMEOUT
for p in "${PKGS[@]}"; do
    for t in "$p"/tests/*.grav; do [ -f "$t" ] && printf '%s\0%s\0' "$p" "$t"; done
done | xargs -0 -n 2 -P "$JOBS" bash -c 'run_one "$0" "$1"' > "$T/report"

sort -k2 "$T/report" | while IFS= read -r line; do
    echo "$line"
    case "$line" in FAIL*)   # what went wrong, from its log
        n="$(awk '{print $2}' <<<"$line")"
        grep -E 'error:|^ *FAIL|panic|uncaught' "$T/${n%%/*}-${n#*/}.log" | grep -v 'warning:' | head -5 | sed 's/^/    /' ;;
    esac
done
passed=$(grep -c '^ok ' "$T/report") failed=$(grep -c '^FAIL ' "$T/report")
echo "ecosystem: $passed test files passed, $failed failed"
[ "$failed" = 0 ]
