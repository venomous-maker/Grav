#!/usr/bin/env bash
# The inference cache (driver/infer_cache.cpp): a build seeds the type arguments
# the last one inferred, so an unchanged program needs one checking pass. That
# holds inside generic instances too (an edit elsewhere keeps their seeds), whose body is their template's, and an
# edit to the template drops its seeds (the program builds as edited).
set -u
cd "$(dirname "$0")/.."
GRAV="${GRAVC:-build/gravc}"
case "$GRAV" in /*) ;; *) GRAV="$(pwd)/$GRAV" ;; esac
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
export GRAV_CACHE="$T/cache" GRAV_STD="$(pwd)/lib"
fail() { echo "FAIL (infer-cache) $1"; exit 1; }

write() {   # write VALUE [EXTRA]: a generic method whose body needs an inference; EXTRA goes in main
  cat > "$T/p.grav" <<GRAV
import "std"
class Shelf<T> {
    public items: Array<T> = new Array<T>()
    fn tagged(label: string) -> HashMap<string, any> {
        return mapOf(new Pair(label, $1 as any), new Pair("count", self.items.size() as any))
    }
}
fn main() {
    let s = new Shelf<string>()
    s.items.push("a")
    let m = s.tagged("first")
    println("\${m["first"]} \${m["count"]}")
    $2
}
GRAV
}
passes() { GRAV_TIMES=1 "$GRAV" build "$T/p.grav" -o "$T/p" 2>&1 | grep -c 'pass [0-9]* check'; }

write 7 ""
first="$(passes)"
[ "$("$T/p")" = "7 1" ] || fail "the program's output: $("$T/p")"
write 7 'println("more")'                       # (an edit outside the template)
second="$(passes)"
[ "$("$T/p" | head -1)" = "7 1" ] || fail "after an edit to main: $("$T/p")"
[ "$second" = 1 ] || fail "after an edit outside the template, $second checking passes (the first build took $first)"
write '"seven"' 'println("more")'               # the template itself
passes >/dev/null
[ "$("$T/p" | head -1)" = "seven 1" ] || fail "after the template changed: $("$T/p")"
echo "infer-cache: ok (passes: $first then $second)"
