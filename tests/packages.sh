#!/usr/bin/env bash
# The package manager against local git repositories and directories (no network
# needed): add (with a transitive dependency), import, update, install from
# grav.lock, remove, and packages used in place from a local directory. With
# node, the editor index (editors/lsp/grav-index.js) must resolve the same imports.
set -u
cd "$(dirname "$0")/.."
REPO="$(pwd)" INDEX="$(pwd)/editors/lsp/grav-index.js"
GRAV="${GRAVC:-build/gravc}"
case "$GRAV" in /*) ;; *) GRAV="$(pwd)/$GRAV" ;; esac
command -v git >/dev/null || { echo "packages: skipped (no git)"; exit 0; }
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
export GRAV_PACKAGES="$T/cache" GIT_CONFIG_NOSYSTEM=1 HOME="$T"
git config --global user.email t@t; git config --global user.name t; git config --global init.defaultBranch main
fail() { echo "FAIL (packages) $1"; exit 1; }
# Where the editor's go to definition goes from the first `word` in a file (on an
# import string: the module it opens); "-" without node.
edef() {
  command -v node >/dev/null || { echo -; return; }
  node -e 'const [index, compiler, file, word] = process.argv.slice(1);
    const idx = require(index), lines = require("fs").readFileSync(file, "utf8").split("\n");
    const line = lines.findIndex((l) => l.includes(word));
    const ws = new idx.Workspace({ root: require("path").dirname(file), compiler });
    console.log(ws.definition(file, { line, character: lines[line].indexOf(word) + 1 }).map((d) => d.file).join(" "));' \
    "$INDEX" "$GRAV" "$1" "$2"
}

mkdir "$T/colors" && cd "$T/colors" && git init -q &&
  printf 'fn red(s: string) -> string { return "<" + s + ">" }\n' > lib.grav && git add -A && git commit -qm c && git tag v0.1.0
mkdir "$T/greet" && cd "$T/greet" && git init -q &&
  printf 'name = "greet"\nlib = "src/greet.grav"\n\n[dependencies]\ncolors = "%s/colors"\n' "$T" > grav.toml &&
  mkdir src && printf 'import "colors"\nfn greet(n: string) -> string { return red("hello " + n) }\n' > src/greet.grav &&
  git add -A && git commit -qm one && git tag v1.0.0 &&
  sed -i 's/hello /hi /' src/greet.grav && git commit -qam two && git tag v1.1.0

cd "$T" && "$GRAV" new app >/dev/null 2>&1 && cd app || fail "grav new"
"$GRAV" add "$T/greet@v1.0.0" >/dev/null 2>&1 || fail "grav add"
printf 'import "greet"\nfn main() { print(greet("grav")) }\n' > src/main.grav
[ "$("$GRAV" run 2>/dev/null)" = "<hello grav>" ] || fail "import of an added package"
grep -q 'colors = ' grav.lock || fail "transitive dependency in grav.lock"
"$GRAV" update greet >/dev/null 2>&1 || fail "grav update"
[ "$("$GRAV" run 2>/dev/null)" = "<hi grav>" ] || fail "update to the newest tag"
rm -rf "$GRAV_PACKAGES"
"$GRAV" run >/dev/null 2>&1 && fail "a missing package should be an error"
"$GRAV" install >/dev/null 2>&1 || fail "grav install"
[ "$("$GRAV" run 2>/dev/null)" = "<hi grav>" ] || fail "install from grav.lock"
# grav.toml edited by hand to another version than grav.lock holds: the lock's
# commit is the old version's, so install fetches the one asked for (an older
# grav checked out the lock's commit and filed it under the new version's name).
sed -i 's/greet@v1.1.0/greet@v1.0.0/' grav.toml
"$GRAV" install >/dev/null 2>&1 || fail "install after editing the version"
[ "$("$GRAV" run 2>/dev/null)" = "<hello grav>" ] || fail "install of a hand-edited version"
sed -i 's/greet@v1.0.0/greet@v1.1.0/' grav.toml
"$GRAV" install >/dev/null 2>&1 || fail "install after editing the version back"
[ "$("$GRAV" run 2>/dev/null)" = "<hi grav>" ] || fail "install of the version edited back"
case "$(edef src/main.grav '"greet"')" in -|"$GRAV_PACKAGES"/*/greet@v1.1.0/src/greet.grav) ;; *) fail "editor: import of a git package";; esac
case "$(edef src/main.grav 'greet(')" in -|"$GRAV_PACKAGES"/*/greet@v1.1.0/src/greet.grav) ;; *) fail "editor: definition in a git package";; esac
case "$(edef "$(find "$GRAV_PACKAGES" -path '*/greet@v1.1.0/src/greet.grav')" 'red(')" in -|"$GRAV_PACKAGES"/*/colors@*/lib.grav) ;; *) fail "editor: a package's own dependency";; esac
"$GRAV" remove greet >/dev/null 2>&1 || fail "grav remove"
grep -q greet grav.toml && fail "remove left the dependency in grav.toml"

# A package in a local directory: used in place (no clone, edits show at once),
# its own dependencies installed, its namespace's names usable without a prefix.
mkdir -p "$T/shapes/src" && cd "$T/shapes" &&
  printf 'name = "shapes"\nlib = "src/shapes.grav"\n\n[dependencies]\ncolors = "%s/colors"\n' "$T" > grav.toml &&
  printf 'import "colors"\nnamespace shapes {\n    fn square(n: int) -> string { return red("${n * n}") }\n}\n' > src/shapes.grav
cd "$T" && "$GRAV" new app2 >/dev/null 2>&1 && cd app2 || fail "grav new app2"
grep -q 'name = "app2"' grav.toml || fail "grav new names the project after its directory"
"$GRAV" add ../shapes >/dev/null 2>&1 || fail "grav add of a local directory"
grep -q 'shapes = { path = "../shapes" }' grav.toml || fail "a local directory is recorded as { path = ... }"
printf 'import "shapes"\nfn main() { print(square(4)) }\n' > src/main.grav
[ "$("$GRAV" run 2>/dev/null)" = "<16>" ] || fail "import of a local package (and its git dependency)"
case "$(edef src/main.grav '"shapes"')" in -|"$T/shapes/src/shapes.grav") ;; *) fail "editor: import of a local package";; esac
case "$(edef src/main.grav 'square(')" in -|"$T/shapes/src/shapes.grav") ;; *) fail "editor: definition in a local package";; esac
# The MCP server's grav_check: inline code compiled in a project sees its packages.
mcp_check() { GRAVC="$GRAV" GRAV_DIR="$T/bin" python3 -c 'import sys; sys.path.insert(0, sys.argv[1]); import server
print(server.grav_check(source="import \"shapes\"\nfn main() { print(square(2)) }\n", project=sys.argv[2] or None))' \
  "$REPO/mcp_server" "$1" 2>&1; }
if command -v python3 >/dev/null; then
  mcp_check "$T/app2" | grep -q "^ok: no errors" || fail "mcp: inline source checked in a project"
  ls -A "$T/app2" | grep -q grav-mcp && fail "mcp: the inline source file was left in the project"
  mcp_check "" | grep -q "pass \`project\`" || fail "mcp: inline source outside a project hints at project"
fi
sed -i 's/n \* n/n + n/' "$T/shapes/src/shapes.grav"
[ "$("$GRAV" run 2>/dev/null)" = "<8>" ] || fail "an edit to a local package shows without reinstalling"
"$GRAV" packages 2>/dev/null | grep -q "shapes  path ../shapes  (local)" || fail "grav packages lists the local package"
# The program's own declaration of a package wins over a package's: a local
# checkout of colors replaces the git one shapes asks for (one copy for all).
mkdir -p "$T/colors-dev" && printf 'fn red(s: string) -> string { return "[" + s + "]" }\n' > "$T/colors-dev/lib.grav"
cp grav.toml grav.toml.bak && printf 'colors = { path = "%s/colors-dev" }\n' "$T" >> grav.toml
"$GRAV" install >/dev/null 2>&1 || fail "install with a local override"
[ "$("$GRAV" run 2>/dev/null)" = "[8]" ] || fail "the project's own package replaces a dependency's"
mv grav.toml.bak grav.toml
# Two dependencies declaring the same package, one as a local path and one from
# git: the program gets one copy (the local one), not two.
mkdir -p "$T/paint/src" && printf 'name = "paint"\nlib = "src/paint.grav"\n\n[dependencies]\ncolors = { path = "%s/colors-dev" }\n' "$T" > "$T/paint/grav.toml" &&
  printf 'import "colors"\nfn paint(s: string) -> string { return red(s) }\n' > "$T/paint/src/paint.grav"
cp grav.toml grav.toml.bak && printf 'paint = { path = "%s/paint" }\n' "$T" >> grav.toml
printf 'import "shapes"\nimport "paint"\nfn main() { print(square(3) + paint("x")) }\n' > src/main.grav
[ "$("$GRAV" run 2>/dev/null)" = "[6][x]" ] || fail "a package declared twice in the graph is loaded once (the local copy)"
mv grav.toml.bak grav.toml
printf 'import "shapes"\nfn main() { print(square(4)) }\n' > src/main.grav
mv "$T/shapes" "$T/shapes-moved"
"$GRAV" run 2>&1 | grep -q "local package 'shapes': no directory" || fail "a missing local package is named"

# explicit-imports: a package's library code that takes another package's names
# through its import alone gets a warning, and `grav lint --fix` names them; a
# program (no `lib`) imports packages whole without one.
mkdir -p "$T/geo/src" "$T/frame/src" "$T/app3/src" &&
  printf 'name = "geo"\nlib = "src/geo.grav"\n' > "$T/geo/grav.toml" &&
  printf 'namespace geo {\n    fn area(n: int) -> int { return n * n }\n    fn perimeter(n: int) -> int { return 4 * n }\n    fn unusedHere() -> int { return 0 }\n}\n' > "$T/geo/src/geo.grav" &&
  printf 'name = "frame"\nlib = "src/frame.grav"\n\n[dependencies]\ngeo = { path = "../geo" }\n' > "$T/frame/grav.toml" &&
  printf 'import "geo"\nnamespace frame {\n    fn describe(n: int) -> string { return "${area(n)}/${perimeter(n)}" }\n}\n' > "$T/frame/src/frame.grav" &&
  printf 'name = "app3"\nmain = "src/main.grav"\n\n[dependencies]\ngeo = { path = "../geo" }\n' > "$T/app3/grav.toml" &&
  printf 'import "geo"\nfn main() { print(area(3)) }\n' > "$T/app3/src/main.grav"
cd "$T/frame" && "$GRAV" check src/frame.grav 2>&1 | grep -q 'import { area, perimeter } from "geo".*' || fail "explicit-imports: package code importing a package whole"
"$GRAV" lint --fix src/frame.grav >/dev/null 2>&1
grep -q '^import { area, perimeter } from "geo"$' src/frame.grav || fail "explicit-imports: lint --fix names the imports"
"$GRAV" check src/frame.grav 2>&1 | grep -q 'explicit-imports' && fail "explicit-imports: still reported after the fix"
"$GRAV" check src/frame.grav >/dev/null 2>&1 || fail "explicit-imports: the fixed package compiles"
cd "$T/app3" && [ "$("$GRAV" run 2>/dev/null)" = "9" ] || fail "explicit-imports: a program importing a package whole"
"$GRAV" check src/main.grav 2>&1 | grep -q 'explicit-imports' && fail "explicit-imports: reported for a program (it is for packages)"
# A dependency's `import { Limiter } from "lima"` holds in its own namespace:
# it does not outrank, for the program, the `Limiter` its `use limb.*` brings.
mkdir -p "$T/lima/src" "$T/limb/src" "$T/limq/src" "$T/limapp/src" &&
  printf 'name = "lima"\nlib = "src/lima.grav"\n' > "$T/lima/grav.toml" &&
  printf 'namespace lima {\n    class Limiter {\n        constructor(store: string) {}\n        fn kind() -> string { return "a" }\n    }\n}\n' > "$T/lima/src/lima.grav" &&
  printf 'name = "limb"\nlib = "src/limb.grav"\n' > "$T/limb/grav.toml" &&
  printf 'namespace limb {\n    class Limiter {\n        fn kind() -> string { return "b" }\n    }\n}\n' > "$T/limb/src/limb.grav" &&
  printf 'name = "limq"\nlib = "src/limq.grav"\n\n[dependencies]\nlima = { path = "../lima" }\n' > "$T/limq/grav.toml" &&
  printf 'import { Limiter } from "lima"\nnamespace limq {\n    fn which() -> string { return new Limiter("s").kind() }\n}\n' > "$T/limq/src/limq.grav" &&
  printf 'name = "limapp"\nmain = "src/main.grav"\n\n[dependencies]\nlimb = { path = "../limb" }\nlimq = { path = "../limq" }\n' > "$T/limapp/grav.toml" &&
  printf 'import "limb"\nimport "limq"\nfn main() { print(new Limiter().kind() + limq.which()) }\n' > "$T/limapp/src/main.grav"
cd "$T/limapp" && [ "$("$GRAV" run 2>/dev/null)" = "ba" ] || fail "a dependency's named import stays in its namespace"
cd "$T/app3"
# An unused import: `lint --fix` removes its line, unless the line allows it.
printf 'namespace util {\n    fn one() -> int { return 1 }\n}\n' > src/util.grav
printf 'namespace spare {\n    fn two() -> int { return 2 }\n}\n' > src/spare.grav
printf 'import "geo"\nimport "util.grav"\nimport "spare.grav"\nfn main() { print(area(3)) }\n' > src/main.grav
"$GRAV" lint --fix src/main.grav >/dev/null 2>&1
[ "$(cat src/main.grav)" = "$(printf 'import "geo"\nfn main() { print(area(3)) }')" ] || fail "lint --fix removes unused imports"
printf 'import "geo"\nimport "util.grav"  // allow(unused-import)\nfn main() { print(area(3)) }\n' > src/main.grav
"$GRAV" check src/main.grav 2>&1 | grep -q 'unused import' && fail "allow(unused-import) keeps an import quiet"

# `grav = "..."` in grav.toml: the compiler versions a project or package builds with.
have="$("$GRAV" env | awk '/^GRAV_VERSION/ {print $2}')"
IFS=. read -r maj min pat <<<"$have"
mkdir -p "$T/vers/src" && cd "$T/vers" && printf 'fn main() { print("ok") }\n' > src/main.grav
need() { printf 'name = "vers"\nmain = "src/main.grav"\ngrav = "%s"\n' "$1" > grav.toml; }
for req in ">=$have" "$have" "=$have" "^$maj" "~$maj.$min" "<99" ">=1.0, <99" ">$maj.$((min - 1))"; do
  need "$req"; [ "$("$GRAV" run 2>/dev/null)" = "ok" ] || fail "grav = \"$req\" should build with grav $have"
done
for req in ">$have" "<$have" "^$((maj + 1))" "~$maj.$((min + 1))" ">=1.0, <$maj" "=$maj.$min.$((pat + 1))"; do
  need "$req"; "$GRAV" run >/dev/null 2>&1 && fail "grav = \"$req\" should not build with grav $have"
done
need ">=99.0"
"$GRAV" run 2>&1 | grep -q "vers needs grav >=99.0, and this is grav $have (update it with: grav self-update)" ||
  fail "an unmet requirement of the project names both versions"
mkdir -p "$T/future" && printf 'name = "future"\nlib = "lib.grav"\ngrav = "^99"\n' > "$T/future/grav.toml" &&
  printf 'fn soon() -> string { return "soon" }\n' > "$T/future/lib.grav"
need ">=$have"
"$GRAV" add ../future 2>&1 | grep -q "future needs grav ^99" || fail "adding a package this grav cannot build is an error"
need ">=$have" && printf '\n[dependencies]\nfuture = { path = "../future" }\n' >> grav.toml
printf 'import "future"\nfn main() { print(soon()) }\n' > src/main.grav
"$GRAV" run 2>&1 | grep -q "future needs grav ^99" || fail "building with a package this grav cannot build is an error"
sed -i "s/\\^99/>=$have/" "$T/future/grav.toml"
[ "$("$GRAV" run 2>/dev/null)" = "soon" ] || fail "a package whose requirement is met builds"
# Two dependencies pinning different versions of a third: grav.lock keeps the
# newest of the pins, and the whole program uses it (not whichever dependent
# the loader happens to read first).
mkdir "$T/base" && cd "$T/base" && git init -q &&
  printf 'fn baseVersion() -> string { return "one" }\n' > lib.grav && git add -A && git commit -qm one && git tag v1.0.0 &&
  sed -i 's/one/two/' lib.grav && git commit -qam two && git tag v2.0.0
for pin in "top v2.0.0" "mid v1.0.0"; do
  set -- $pin
  mkdir "$T/$1" && cd "$T/$1" && git init -q &&
    printf 'name = "%s"\nlib = "lib.grav"\n\n[dependencies]\nbase = "%s/base@%s"\n' "$1" "$T" "$2" > grav.toml &&
    printf 'import "base"\nfn %sSays() -> string { return baseVersion() }\n' "$1" > lib.grav && git add -A && git commit -qm c && git tag v1.0.0
done
cd "$T" && "$GRAV" new pins >/dev/null 2>&1 && cd pins || fail "grav new (pins)"
"$GRAV" add "$T/top@v1.0.0" >/dev/null 2>&1 && "$GRAV" add "$T/mid@v1.0.0" >/dev/null 2>&1 || fail "grav add (pins)"
grep -q 'base = .*version = "v2.0.0"' grav.lock || fail "adding a package keeps the newest pin of a shared dependency"
printf 'import "top"\nimport "mid"\nfn main() { print(topSays() + " " + midSays()) }\n' > src/main.grav
[ "$("$GRAV" run 2>/dev/null)" = "two two" ] || fail "a shared dependency is the version the program's grav.lock holds"
# From nothing, with the older pin declared first: still the newest.
awk '/^top = /{t=$0; next} {print} /^mid = /{print t}' grav.toml > grav.toml.new && mv grav.toml.new grav.toml
rm -rf grav.lock "$GRAV_PACKAGES"
"$GRAV" install >/dev/null 2>&1 || fail "grav install (pins)"
grep -q 'base = .*version = "v2.0.0"' grav.lock || fail "install keeps the newest pin of a shared dependency"
[ "$("$GRAV" run 2>/dev/null)" = "two two" ] || fail "a shared dependency is the newest pin, whatever the order"

# The cache is trusted only as grav.lock pins it, and nothing it names leaves it.
cd "$T/app" && "$GRAV" add "$T/greet@v1.1.0" >/dev/null 2>&1 || fail "grav add (cache checks)"
pin="$(sed -n 's/^greet = .*commit = "\([0-9a-f]*\)".*/\1/p' grav.lock)"
dir="$(find "$GRAV_PACKAGES" -type d -name 'greet@v1.1.0' | head -1)"
[ -n "$pin" ] && [ -n "$dir" ] || fail "the pinned commit and the cached folder of greet"
"$GRAV" check src/main.grav >/dev/null 2>&1 || fail "check with the pinned copy"
echo 0000000000000000000000000000000000000000 > "$dir/.git/HEAD"
"$GRAV" check src/main.grav 2>&1 | grep -q "is not installed" || fail "a cached copy at another commit than grav.lock's is used"
"$GRAV" install >/dev/null 2>&1 && [ "$(cat "$dir/.git/HEAD")" = "$pin" ] || fail "grav install fetches the pinned commit again"
chmod o+w "$dir"
"$GRAV" check src/main.grav 2>&1 | grep -q "is not installed" || fail "a cached copy every account can write to is used"
chmod o-w "$dir"
cp grav.lock grav.lock.good
sed -i '/^greet = /s/version = "[^"]*"/version = "..\/..\/..\/..\/escaped"/' grav.lock
sed -i 's|^greet = .*|greet = "'"$T"'/greet"|' grav.toml
"$GRAV" install 2>&1 | grep -q "cannot be a folder of the package cache" || fail "a grav.lock version with .. is refused"
[ -z "$(find "$T" -maxdepth 4 -name '*escaped*' 2>/dev/null)" ] || fail "a grav.lock version with .. writes outside the cache"
mv grav.lock.good grav.lock
(unset GRAV_PACKAGES; env -u HOME "$GRAV" env --json 2>/dev/null) | grep -q '"packages": *"/tmp/' && fail "with no HOME, the cache is under /tmp"

echo "packages: ok"
