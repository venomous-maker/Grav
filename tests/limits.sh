#!/usr/bin/env bash
# The compiler on input built to exhaust it (issues #21, #63, #64, #83): deep
# nesting, long chains, exploding macros and deeply nested generics must end in a
# diagnostic, quickly and in bounded memory, never a crash or a hang; and code
# just inside each limit still compiles.
set -u
cd "$(dirname "$0")/.."
GRAV="${GRAVC:-build/gravc}"
case "$GRAV" in /*) ;; *) GRAV="$(pwd)/$GRAV" ;; esac
command -v python3 >/dev/null || { echo "limits: skipped (no python3)"; exit 0; }
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
n=0
fail() { echo "FAIL (limits) $1"; sed 's/^/    /' "$T/out" | head -5; exit 1; }
gen() { python3 -I -c "$2" > "$T/$1.grav"; }
# refused NAME TEXT: `check` fails within 20 s and 2 GB, saying TEXT.
refused() {
  ( ulimit -v 2000000; timeout 20 "$GRAV" check "$T/$1.grav" >"$T/out" 2>&1 ); local rc=$?
  [ $rc = 1 ] || fail "$1: exit $rc, not a diagnostic"
  grep -qF "$2" "$T/out" || fail "$1: no \"$2\""
  n=$((n+1))
}
# runs NAME OUTPUT: builds and prints OUTPUT.
runs() {
  ( ulimit -v 4000000; timeout 120 "$GRAV" build --quick "$T/$1.grav" -o "$T/$1" >"$T/out" 2>&1 ) || fail "$1: did not build"
  [ "$("$T/$1")" = "$2" ] || fail "$1: printed $("$T/$1")"
  n=$((n+1))
}
deep='nested too deeply for the compiler'
gen parens200 'print("fn main() { print(" + "("*200 + "1" + ")"*200 + ") }")'
runs parens200 1
gen parens200k 'print("fn main() { print(" + "("*200000 + "1" + ")"*200000 + ") }")'
refused parens200k "$deep"
gen sum20k 'print("fn main() { print(" + "+".join(["1"]*20000) + ") }")'
runs sum20k 20000
gen sum2m 'print("fn main() { let x = " + "+".join(["1"]*2000000) + "\n}")'
refused sum2m 'nests more than 50000 levels deep'
gen chain2m 'print("fn main() { let x = 1" + ".b"*2000000 + "\n}")'
refused chain2m 'nests more than 50000 levels deep'
gen neg1m 'print("fn main() { let x = " + "-"*1000000 + "1\n}")'
refused neg1m "$deep"
gen ifs900 'print("fn main() { let x = 1\n" + "if (x > 0) { "*900 + "print(x)" + " }"*900 + "\n}")'
runs ifs900 1
gen ifs40k 'print("fn main() { let x = 1\n" + "if (x > 0) { "*40000 + "print(x)" + " }"*40000 + "\n}")'
refused ifs40k 'blocks nested more than 1000 deep'
gen macro8 'print("#define M0 1\n" + "".join("#define M%d (M%d + M%d)\n" % (i, i-1, i-1) for i in range(1, 9)) + "fn main() { print(M8) }")'
runs macro8 256
gen macro40 'print("#define M0 1\n" + "".join("#define M%d (M%d + M%d)\n" % (i, i-1, i-1) for i in range(1, 41)) + "fn main() { print(M40) }")'
refused macro40 'expand to more than 4000000 tokens'
gen generic8 'print("import \"std\"\nfn main() { let a = new " + "Array<"*8 + "int" + ">"*8 + "()\n print(a.size()) }")'
runs generic8 0
gen generic600 'print("import \"std\"\nfn main() { let a = new " + "Array<"*600 + "int" + ">"*600 + "()\n print(a.size()) }")'
refused generic600 'levels deep (at most 32)'
# formats NAME: `grav fmt -` ends within 20 s and 2 GB (issue #142: nesting cost the
# square of the line, a minute for 96 KB). (Not that the result formats to itself:
# wrapping stops after 16 rounds, which such a line outlasts.)
formats() {
  ( ulimit -v 2000000; timeout 20 "$GRAV" fmt - <"$T/$1.grav" >"$T/$1.out" 2>"$T/out" ) || fail "$1: grav fmt did not finish"
  n=$((n+1))
}
gen fmtcalls 'print("fn main() {\n    let x = " + "f("*32000 + "1" + ")"*32000 + "\n}")'
formats fmtcalls
gen fmtbraces 'print("fn main() {\n    let x = " + "{"*32000 + "}"*32000 + "\n}")'
formats fmtbraces
gen fmtlambdas 'print("fn main() {\n    let x = " + "fn() { a; "*32000 + "}"*32000 + "\n}")'
formats fmtlambdas
gen fmtgenerics 'print("fn main() {\n    let x = " + "a<"*32000 + "b" + ">"*32000 + "\n}")'
formats fmtgenerics
echo "limits: $n ok"
