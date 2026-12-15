#!/usr/bin/env bash
# A program of many files that repeat the same `use` lines (parser_core.cpp, parseUse):
# one entry does for them all. Kept once per file, they cost every name lookup a
# candidate each, and a large program gigabytes.
set -u
cd "$(dirname "$0")/.."
GRAV="${GRAVC:-build/gravc}"
case "$GRAV" in /*) ;; *) GRAV="$(pwd)/$GRAV" ;; esac
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
export GRAV_CACHE="$T/cache" GRAV_STD="$(pwd)/lib"
fail() { echo "FAIL (many-uses) $1"; exit 1; }

FILES=400
write() {   # write USES: FILES files with USES `use` lines each, and a main that calls them all
  rm -f "$T"/*.grav
  for n in $(seq "$1"); do echo "use area$n.*"; done > "$T/uses"
  for n in $(seq 20); do printf '%b\n' "namespace area$n { class Thing$n { public n: int\n constructor(n: int) { self.n = n; } } }"; done > "$T/areas.grav"
  for i in $(seq $FILES); do
    { echo 'import "std"'; echo 'import "areas.grav"'; cat "$T/uses"
      echo "namespace shop { class Part$i { fn made() -> Array<Thing1> { return [new Thing1($i)] } } }"; } > "$T/part$i.grav"
  done
  { echo 'import "std"'; for i in $(seq $FILES); do echo "import \"part$i.grav\""; done
    echo 'use shop.*'; echo 'fn main() {'; echo '    let sum = 0'
    for i in $(seq $FILES); do echo "    sum += new Part$i().made()[0].n"; done
    echo '    println(sum)'; echo '}'; } > "$T/main.grav"
}
held() {   # the most memory, in MB, held after a phase (0 where the system does not say)
  GRAV_TIMES=1 "$GRAV" check "$T/main.grav" > "$T/out" 2>&1 || { cat "$T/out" | tail -5 >&2; return 1; }
  sed -n 's/.* \([0-9]*\) MB held$/\1/p' "$T/out" | sort -n | tail -1
}

write 1;  one="$(held)"  || fail "one use a file does not compile"
write 20; many="$(held)" || fail "twenty uses a file do not compile"
[ "$many" -le $((one + one / 2 + 20)) ] || fail "twenty repeated uses a file hold $many MB, one holds $one MB"
echo "many uses: ok ($FILES files: $one MB with one use each, $many MB with twenty)"
