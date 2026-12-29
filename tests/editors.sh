#!/usr/bin/env bash
# What editors are told about types: `grav check --types` (the compiler's type of
# every local binding) and the inlay hints of the editor index
# (editors/lsp/grav-index.js) with and without it.
set -u
cd "$(dirname "$0")/.."
GRAV="${GRAVC:-build/gravc}"
case "$GRAV" in /*) ;; *) GRAV="$(pwd)/$GRAV" ;; esac
INDEX="$(pwd)/editors/lsp/grav-index.js"
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
fail() { echo "FAIL (editors) $1"; exit 1; }

cat > "$T/types.grav" <<'EOF'
import "std"
enum Shape { Circle(r: float), Square(side: float) }
fn first<T>(xs: Array<T>) -> T { let y = xs.get(0)
    return y }
fn main() {
    let fixed = [1, 2, 3]
    let names = new Array<string>()
    let byName = new HashMap<string, Array<int>>()
    let show = fn(n: int) -> string { return "${n}" }
    let maybe: long? = null
    let sh = Shape.Circle(1.0)
    for (i, x in fixed) { print(i + x) }
    for (s in names) { print(s) }
    for (k in byName.keys()) { print(k) }
    for (n in 0..10) { print(n) }
    try { throw new Exception("x") } catch (err: Exception) { print(err.message) }
    names.forEach(fn(v) { print(v) })
    match (sh) {
        case Circle(r): print(r)
        case Square(side): print(side)
    }
    for (e in byName) { print(e.first) }
    for (w in new LinkedList<string>()) { print(w) }
    print(first(names) + "${first(new Array<int>())}" + show(1) + "${maybe}" + "${byName.size()}")
    match ((1, ("a", 2.5))) { case (num, (word, _)): print("${num}${word}") }
}
EOF

# The compiler's types, printed as written in Grav (no mangled or std. names).
"$GRAV" check --types "$T/types.grav" > "$T/types.json" || fail "grav check --types on a valid file"
for want in '6 fixed int[3]' '7 names Array<string>' '8 byName HashMap<string, Array<int>>' \
            '9 show fn(int) -> string' '10 maybe long?' '11 sh Shape' '12 i int' '12 x int' \
            '13 s string' '14 k string' '15 n int' '16 err Exception' '17 v string' '19 r float' '20 side float' \
            '22 e Entry<string, Array<int>>' '23 w string' '25 num int' '25 word string'; do
  set -- $want; line=$1 name=$2; shift 2
  grep -qF "{\"line\": $line, \"column\": " "$T/types.json" || fail "no types on line $line"
  grep -F "\"line\": $line, " "$T/types.json" | grep -qF "\"name\": \"$name\", \"type\": \"$*\"}" ||
    fail "grav check --types: $name on line $line should be $*"
done
grep -q '"name": "y"' "$T/types.json" && fail "a generic function's local has one type per instance: leave it out"
printf 'fn main() {\n    let a = 1\n    let b: string = a\n}\n' > "$T/bad.grav"
"$GRAV" check --types "$T/bad.grav" | grep -q '"name": "a", "type": "int"' || fail "types are reported despite a type error"
"$GRAV" check --json "$T/bad.grav" | grep -q '"types"' && fail "--json alone reports no types"

command -v node >/dev/null || { echo "editors: ok (index skipped: no node)"; exit 0; }
# Inlay hints as "line: name: Type", from the index alone or after a check.
hints() { # compiler, then "check" to run it first
  node -e 'const [index, file, compiler, run] = process.argv.slice(1);
    const ws = new (require(index).Workspace)({ compiler });
    const lines = require("fs").readFileSync(file, "utf8").split("\n");
    const show = () => { for (const h of ws.inlayHints(file, 0, Infinity, { parameterNames: false })) {
      const before = lines[h.position.line].slice(0, h.position.character);
      console.log(`${h.position.line + 1}: ${before.match(/\w+$/)[0]}${h.label}`); } };
    if (run) ws.check(file, show); else show();' "$INDEX" "$T/types.grav" "$1" "${2:-}"
}
hints "$GRAV" check > "$T/checked.txt"
for want in '6: fixed: int[3]' '9: show: fn(int) -> string' '12: x: int' '14: k: string' '17: v: string' \
            '19: r: float' '20: side: float' '25: num: int' '25: word: string'; do
  grep -qxF "$want" "$T/checked.txt" || fail "inlay hint after a check: $want"
done
grep -q '^10: maybe' "$T/checked.txt" && fail "no hint where the type is written"
grep -q '^16: err' "$T/checked.txt" && fail "no hint for a catch variable (its type is written)"
# Without the compiler: what the source shows, and nothing invented.
hints /nonexistent/grav > "$T/source.txt"
for want in '7: names: Array<string>' '11: sh: Shape' '12: i: int' '13: s: string' '15: n: int' \
            '22: e: Entry<string, Array<int>>' '23: w: string'; do
  grep -qxF "$want" "$T/source.txt" || fail "inlay hint from the source: $want"
done
grep -qxF '14: k: string' "$T/source.txt" || fail "a generic's type parameter is bound (HashMap<string, ...>.keys() gives strings)"
# A variadic parameter is a sequence of its type: what it has, and what a loop over it gives.
printf 'import "std"\nfn f(a: int, ...xs: string) -> int {\n    for (x in xs) { print(x) }\n    return xs.size() + a\n}\n' > "$T/rest.grav"
"$GRAV" check --types "$T/rest.grav" | grep -q '"name": "xs", "type": "...string"' || fail "grav check --types: a variadic parameter"
for compiler in "$GRAV" /nonexistent/grav; do
  node -e 'const [index, file, compiler] = process.argv.slice(1);
    const ws = new (require(index).Workspace)({ compiler });
    const text = require("fs").readFileSync(file, "utf8"), lines = text.split("\n");
    const show = () => {
      ws.setDoc(file, [...lines.slice(0, 3), "    xs.", ...lines.slice(3)].join("\n"));
      console.log(ws.completion(file, { line: 3, character: 7 }).map((c) => c.label).join(" "));
      ws.setDoc(file, text);
      console.log(ws.inlayHints(file, 0, Infinity, { parameterNames: false }).map((h) => h.label).join(" ")); };
    if (compiler.startsWith("/nonexistent")) show(); else ws.check(file, show);' "$INDEX" "$T/rest.grav" "$compiler" > "$T/rest.txt"
  [ "$(cat "$T/rest.txt")" = "length size isEmpty
: string" ] || { cat "$T/rest.txt"; fail "completion and the loop's hint on a variadic parameter ($compiler)"; }
done
# Methods on built-in values (std/types): `n.toHex()` is `Integer.toHex(n)`.
cat > "$T/values.grav" <<'EOF'
import "std"
fn main() {
    let n = 255
    let port: long = 8080
    let d = 19.99
    let maybe: int? = null
    let hex = n.toHex()
    let money = d as Decimal
    let back = "42" as int
    let parts = "a,b".split(",")
    let or = maybe.orElse(0)
    let cmp: fn(int, int) -> int = Integer.compare
    let upper = String.upper
    let big = Infinity
    print(hex + "${money}${back}${parts.size()}${or}${cmp(1, 2)}${upper("x")}${big}${port.grouped()}${(-7).abs()}")
}
EOF
"$GRAV" check "$T/values.grav" >/dev/null 2>&1 || fail "values.grav should compile"
node -e 'const [index, file] = process.argv.slice(1);
  const ws = new (require(index).Workspace)({ compiler: "/nonexistent/grav" });
  const text = require("fs").readFileSync(file, "utf8"), lines = text.split("\n");
  const at = (w, d = 1) => { const l = lines.findIndex((x) => x.includes(w)); return { line: l, character: lines[l].indexOf(w) + d }; };
  const bad = [];
  const expect = (what, got, want) => { if (got !== want) bad.push(`${what}: got ${JSON.stringify(got)}, want ${JSON.stringify(want)}`); };
  // completion after `x.` at the end of main
  const complete = (expr) => { const end = lines.lastIndexOf("}");
    ws.setDoc(file, [...lines.slice(0, end), "    " + expr, ...lines.slice(end)].join("\n"));
    const r = ws.completion(file, { line: end, character: 4 + expr.length }); ws.setDoc(file, text); return r; };
  const item = (expr, label) => complete(expr).find((c) => c.label === label);
  expect("n. toHex", (item("n.", "toHex") || {}).detail, "toHex() -> string");
  expect("port. grouped", (item("port.", "grouped") || {}).detail, "grouped() -> string");
  expect("d. round", !!item("d.", "round"), true);
  expect("d. no toHex", !!item("d.", "toHex"), false);
  expect("maybe. orElse", (item("maybe.", "orElse") || {}).detail, "orElse(fallback: int) -> int");
  expect("\"x\". split", (item("\"x\".", "split") || {}).detail, "split(delim: string) -> Array<string>");
  expect("hex. upper", !!item("hex.", "upper"), true);
  expect("(-7). abs", !!item("(-7).", "abs"), true);
  expect("parts. toMap (Object)", !!item("parts.", "toMap"), true);
  expect("n.toHex doc", /std\/types/.test((item("n.", "toHex") || {}).documentation || ""), true);
  // definition, hover, signature help
  const def = ws.definition(file, at("toHex"));
  expect("definition of n.toHex", def.length === 1 && /types\/integer\.grav$/.test(def[0].file), true);
  const h = ws.hover(file, at("toHex"));
  expect("hover n.toHex", h && h.markdown.includes("`n.toHex()` is `Integer.toHex(n)`"), true);
  const sig = ws.signature(file, at("orElse(", 7));
  expect("signature maybe.orElse(", sig && sig.signatures[0].label, "orElse(fallback: int) -> int");
  // the types of call results, casts and method values, from the source alone
  const hints = Object.fromEntries(ws.inlayHints(file).filter((x) => x.kind === 1).map((x) => [lines[x.position.line].trim().split(/\s+/)[1], x.label]));
  for (const [name, want] of [["hex", ": string"], ["money", ": Decimal"], ["back", ": int"], ["parts", ": Array<string>"],
                              ["or", ": int"], ["upper", ": fn(string) -> string"], ["big", ": float"]])
    expect("inlay hint " + name, hints[name], want);
  if (bad.length) { console.log(bad.join("\n")); process.exit(1); }' "$INDEX" "$T/values.grav" || fail "methods on built-in values in the editor"

# Signature help for a variadic method and constructor: past the last parameter the
# variadic one stays active.
cat > "$T/variadic.grav" <<'EOF'
class Tags {
    constructor(first: string, ...rest: string) { }
    fn add(n: int, ...tags: string) { }
}
fn main() {
    let t = new Tags("a", "b", "c")
    t.add(1, "x", "y", "z")
}
EOF
node -e 'const { Workspace } = require(process.argv[1]), fs = require("fs"), file = process.argv[2], bad = [];
  const ws = new Workspace({ compiler: "/nonexistent/grav" }), text = fs.readFileSync(file, "utf8"), lines = text.split("\n");
  ws.setDoc(file, text);
  const expect = (what, got, want) => { if (JSON.stringify(got) !== JSON.stringify(want)) bad.push(`${what}: got ${JSON.stringify(got)}, want ${JSON.stringify(want)}`); };
  const at = (s, k) => { const i = lines.findIndex((l) => l.includes(s)); return { line: i, character: lines[i].indexOf(s) + k }; };
  for (const [k, want] of [[6, 0], [9, 1], [14, 1], [19, 1]]) {
    const sig = ws.signature(file, at("t.add(", k));
    expect(`t.add( at ${k}`, sig && [sig.signatures[0].label, sig.activeParameter], ["Tags.add(n: int, ...tags: string)", want]);
  }
  for (const [k, want] of [[9, 0], [14, 1], [19, 1]]) {
    const sig = ws.signature(file, at("new Tags(", k));
    expect(`new Tags( at ${k}`, sig && sig.activeParameter, want);
  }
  if (bad.length) { console.log(bad.join("\n")); process.exit(1); }' "$INDEX" "$T/variadic.grav" || fail "signature help for variadic methods in the editor"

# Refactoring and completion around classes: rename by declaration, organize
# imports, reflect/super/cast/decorator completion, generics bound, parameter hints.
mkdir -p "$T/ref"
cat > "$T/ref/model.grav" <<'EOF'
@Table("counters")
class Counter {
    count: int = 0
    static made: int = 0
    fn bump() { self.count = self.count + 1 }
    fn size() -> int { return self.count }
}
class Named extends Counter {
    fn size() -> int { return super.size() + 1 }
}
EOF
cat > "$T/ref/main.grav" <<'EOF'
import "std"
import "model.grav"
import "std"
fn area(width: int, height: int) -> int { return width * height }
fn main() {
    let count = 0
    let c = new Counter()
    c.bump()
    let xs = new Array<int>()
    let total = count + c.size() + c.count + xs.size() + area(3, 4)
    let info = reflect(Counter)
    let d = 19.99
    print("${total} ${info.name} ${d}")
}
EOF
"$GRAV" check "$T/ref/main.grav" >/dev/null 2>&1 || fail "ref/main.grav should compile"
node -e 'const [index, dir] = process.argv.slice(1);
  const path = require("path"), fs = require("fs");
  const ws = new (require(index).Workspace)({ root: dir, compiler: "/nonexistent/grav" });
  const main = path.join(dir, "main.grav"), model = path.join(dir, "model.grav");
  const lines = fs.readFileSync(main, "utf8").split("\n");
  const at = (w, d = 1) => { const l = lines.findIndex((x) => x.includes(w)); return { line: l, character: lines[l].indexOf(w) + d }; };
  const bad = [], expect = (what, got, want) => { if (JSON.stringify(got) !== JSON.stringify(want)) bad.push(`${what}: got ${JSON.stringify(got)}, want ${JSON.stringify(want)}`); };
  const where = (edits) => edits.error ? edits.error : edits.map((e) => path.basename(e.file) + ":" + (e.range.start.line + 1) + ":" + (e.range.start.character + 1)).sort();
  // rename: the local, the field and the method each only where they are meant
  expect("rename the local count", where(ws.rename(main, at("count = 0", 0))), ["main.grav:10:17", "main.grav:6:9"]);
  expect("rename the field count", where(ws.rename(main, at("c.count", 2))), ["main.grav:10:38", "model.grav:3:5", "model.grav:5:22", "model.grav:5:35", "model.grav:6:36"]);
  expect("rename Counter.size", where(ws.rename(main, at("c.size", 2))), ["main.grav:10:27", "model.grav:6:8", "model.grav:9:37"]);
  expect("a library name is not renamed", /standard library/.test(ws.rename(main, at("xs.size", 3)).error || ""), true);
  // organize imports
  expect("organize imports", (ws.organizeImports(main) || {}).newText, "import \"std\"\n\nimport \"model.grav\"");
  // completion
  const complete = (expr, file = main, line = lines.findIndex((x) => x.includes("print(")) ) => {
    const text = fs.readFileSync(file, "utf8"), ls = text.split("\n");
    ws.setDoc(file, [...ls.slice(0, line), "    " + expr, ...ls.slice(line)].join("\n"));
    const r = ws.completion(file, { line, character: 4 + expr.length }).map((c) => c.label); ws.setDoc(file, text); return r; };
  expect("reflect(T). is a ClassInfo", complete("info.").includes("fields"), true);
  expect("info.fields()[0]. is a FieldInfo", complete("info.fields()[0].").includes("decorator"), true);
  expect("d as (a float)", complete("d as ").filter((x) => ["int", "string", "Decimal"].includes(x)).sort(), ["Decimal", "int", "string"]);
  expect("@ offers used decorators", complete("@"), ["Table"]);
  const ml = fs.readFileSync(model, "utf8").split("\n").findIndex((x) => x.includes("super.size"));
  expect("super. reaches fields, methods and statics", ["count", "size", "made"].every((x) => complete("super.", model, ml).includes(x)), true);
  expect("generics bound: Array<int>.get()", ws.typeOfExpr(main, at("print("), "xs.get(0)"), "int");
  // hover on a decorator, parameter-name hints
  const ms = fs.readFileSync(model, "utf8").split("\n");
  expect("hover on @Table", /a decorator/.test((ws.hover(model, { line: 0, character: 2 }) || {}).markdown || ""), true);
  const names = ws.inlayHints(main).filter((h) => h.kind === 2).map((h) => h.label);
  expect("parameter names before literal arguments", names, ["width:", "height:"]);
  if (bad.length) { console.log(bad.join("\n")); process.exit(1); }' "$INDEX" "$T/ref" || fail "refactoring and completion around classes"

# A class gets the fields, statics and methods of the traits it implements.
cat > "$T/traits.grav" <<'EOF'
import "std"
trait Versioned {
    public version: int = 1
    static made: int = 0
    private fn bumped() -> int { return self.version + 1 }
    fn bump() { self.version = self.bumped() }
}
class Page implements Versioned {
    public body: string = ""
}
fn main() {
    let p = new Page()
    p.bump()
    print("${p.version} ${Page.made}")
}
EOF
"$GRAV" check "$T/traits.grav" >/dev/null 2>&1 || fail "traits.grav should compile"
node -e 'const [index, file] = process.argv.slice(1);
  const ws = new (require(index).Workspace)({ compiler: "/nonexistent/grav" });
  const text = require("fs").readFileSync(file, "utf8"), lines = text.split("\n"), at = 13;
  const comp = (e) => { ws.setDoc(file, [...lines.slice(0, at), "    " + e, ...lines.slice(at)].join("\n"));
    const r = ws.completion(file, { line: at, character: 4 + e.length }).map((c) => c.label); ws.setDoc(file, text); return r; };
  const bad = [];
  if (!["version", "bump", "body"].every((x) => comp("p.").includes(x))) bad.push("p. lacks the trait members");
  if (comp("p.").includes("bumped")) bad.push("a trait private helper is offered outside the class");
  if (!comp("Page.").includes("made")) bad.push("Page. lacks the trait static");
  if (ws.typeOfExpr(file, { line: at, character: 4 }, "p.version") !== "int") bad.push("p.version is not an int");
  if (bad.length) { console.log(bad.join("\n")); process.exit(1); }' "$INDEX" "$T/traits.grav" || fail "a class gets its traits' members"

# A compiler older than --types still gives diagnostics.
printf '#!/bin/sh\nfor a; do [ "$a" = --types ] && { echo "gravc: unknown option '"'"'--types'"'"'" >&2; echo "{\\"diagnostics\\": []}"; exit 2; }; done\nexec "%s" "$@"\n' "$GRAV" > "$T/oldgrav"
chmod +x "$T/oldgrav"
node -e 'const [index, file, compiler] = process.argv.slice(1);
  new (require(index).Workspace)({ compiler }).check(file, (d) => process.exit(d.some((x) => /cannot initialize/.test(x.message)) ? 0 : 1));' \
  "$INDEX" "$T/bad.grav" "$T/oldgrav" || fail "diagnostics from a compiler without --types"
# Field initializers and named decorator arguments: no false errors, and the
# fields' types (as written, `?` kept) reach the index.
cat > "$T/model.grav" <<'EOF'
import "std"
@Table("users")
class User {
    @Column("email_address", length: 255, unique: true)
    public email: string = ""
    public tags: Array<string> = new Array<string>()
    public joined: DateTime? = null
}
fn main() {
    let u = new User()
    let t = u.tags
    let j = u.joined
    print(u.email + "${t.size()} ${j}")
}
EOF
"$GRAV" check --json "$T/model.grav" | grep -q '"errors": 0' || fail "field initializers and named decorator arguments check cleanly"
node -e 'const [index, file] = process.argv.slice(1);
  const f = require(index).parseFile(require("fs").readFileSync(file, "utf8"));
  const user = f.symbols.find((s) => s.name === "User");
  const names = (user.members || []).map((m) => m.name).join(",");
  if (names !== "email,tags,joined") { console.log("members: " + names); process.exit(1); }' "$INDEX" "$T/model.grav" ||
  fail "the index lists a class's fields with initializers"
node -e 'const [index, file] = process.argv.slice(1);
  const ws = new (require(index).Workspace)({ compiler: "/nonexistent/grav" });
  const got = ws.inlayHints(file).filter((h) => h.kind === 1).map((h) => h.label).join(" ");
  process.exit(got === ": User : Array<string> : DateTime?" ? 0 : 1);' "$INDEX" "$T/model.grav" ||
  fail "types through fields with initializers"
# Properties: one member per get/set pair, typed, completed after `obj.`, and
# read through in types; `get`/`set` before `name(` hover as accessors.
cat > "$T/props.grav" <<'EOF'
import "std"
class Temp {
    private c: float = 0.0
    get celsius() -> float { return self.c }
    set celsius(v: float) { self.c = v }
    get label() -> string { return "${self.c}" }
}
fn main() {
    let t = new Temp()
    t.celsius = 1.0
    print(t.label)
}
EOF
"$GRAV" check "$T/props.grav" >/dev/null 2>&1 || fail "props.grav should compile"
node -e 'const [index, file] = process.argv.slice(1);
  const g = require(index), text = require("fs").readFileSync(file, "utf8"), lines = text.split("\n"), at = 11;
  const ws = new g.Workspace({ compiler: "/nonexistent/grav" });
  const temp = g.parseFile(text).symbols.find((s) => s.name === "Temp");
  const bad = [];
  const props = (temp.members || []).filter((m) => m.kind === g.KIND.Property).map((m) => `${m.name}:${m.type}:${m.writable}`).join(",");
  if (props !== "celsius:float:true,label:string:false") bad.push("properties: " + props);
  const comp = (e) => { ws.setDoc(file, [...lines.slice(0, at), "    " + e, ...lines.slice(at)].join("\n"));
    const r = ws.completion(file, { line: at, character: 4 + e.length }).map((c) => c.label); ws.setDoc(file, text); return r; };
  const got = comp("t.");
  if (!got.includes("celsius") || !got.includes("label") || got.some((x) => /^(get|set) |__get_/.test(x))) bad.push("t. offers " + got.join(" "));
  if (ws.typeOfExpr(file, { line: at, character: 4 }, "t.label") !== "string") bad.push("t.label is not a string");
  const h = ws.hover(file, { line: 3, character: 5 });
  if (!h || !/getter/.test(h.markdown)) bad.push("no accessor hover on get");
  if (bad.length) { console.log(bad.join("\n")); process.exit(1); }' "$INDEX" "$T/props.grav" || fail "properties in the index"
# The index keeps what it read between queries: a file changed on disk (a git
# checkout, another editor), added or removed is seen by the next query.
mkdir -p "$T/fresh"
printf 'class Alpha {}\n' > "$T/fresh/a.grav"
printf 'import "a.grav"\nfn main() { let x = new Alpha() }\n' > "$T/fresh/main.grav"
node -e 'const [index, dir] = process.argv.slice(1);
  const g = require(index), fs = require("fs"), path = require("path");
  const ws = new g.Workspace({ root: dir, compiler: "/nonexistent/grav" });
  g.Workspace.TREE_TTL_MS = 0;
  const main = path.join(dir, "main.grav"), a = path.join(dir, "a.grav"), bad = [];
  const def = () => ws.definition(main, { line: 1, character: 25 }).map((d) => path.basename(d.file) + ":" + d.range.start.line);
  if (def().join() !== "a.grav:0") bad.push("before: " + def());
  fs.writeFileSync(a, "// moved down\n\nclass Alpha {}\n");                      // (another size: a new stat)
  if (def().join() !== "a.grav:2") bad.push("after an edit on disk: " + def());
  fs.writeFileSync(path.join(dir, "b.grav"), "class Beta {}\n");
  if (!ws.workspaceSymbols("Beta", false).some((s) => s.sym.name === "Beta")) bad.push("a new file is not found");
  fs.unlinkSync(a);
  if (def().length) bad.push("after the file is gone: " + def());
  if (bad.length) { console.log(bad.join("\n")); process.exit(1); }' "$INDEX" "$T/fresh" || fail "the index sees files change on disk"
# A name the program gets from its own `use mine.*` and std also has: go to
# definition picks the program's, as the compiler does (std's names come last).
mkdir -p "$T/stdlast"
printf 'import "std"\nnamespace mine {\n    class Locale { static fn pick() -> string { return "mine" } }\n}\nuse mine.*\nfn main() { print(Locale.pick()) }\n' > "$T/stdlast/main.grav"
"$GRAV" check "$T/stdlast/main.grav" >/dev/null 2>&1 || fail "stdlast/main.grav should compile"
node -e 'const [index, dir, compiler] = process.argv.slice(1);
  const g = require(index), path = require("path");
  const ws = new g.Workspace({ root: dir, compiler });
  const main = path.join(dir, "main.grav");
  const def = ws.definition(main, { line: 5, character: 21 }).map((d) => path.basename(d.file) + ":" + d.range.start.line);
  if (def.join() !== "main.grav:2") { console.log("Locale goes to " + def.join(" ")); process.exit(1); }' "$INDEX" "$T/stdlast" "$GRAV" || fail "go to definition prefers the program's name over std's"
# While typing: the unsaved text is checked (`--stdin-for`, its imports from
# disk); a lint's fix and the comment that allows it are quick fixes.
mkdir -p "$T/live"
printf 'import "std"\nfn main() {\n    let xs = new Array<int>()\n    println(xs.size())\n}\n' > "$T/live/main.grav"
node -e 'const [index, dir, compiler] = process.argv.slice(1);
  const g = require(index), path = require("path");
  const ws = new g.Workspace({ root: dir, compiler });
  const main = path.join(dir, "main.grav");
  // (lints run once a program has no errors: the error and the lint in two checks)
  const broken = "import \"std\"\nfn main() {\n    println(nope)\n}\n";
  const text = "import \"std\"\nfn main() {\n    let xs = new Array<int>()\n    if (xs.size() == 0) { println(\"x\") }\n}\n";
  ws.check(main, (errs) => {
  const err = errs.find((d) => /nope/.test(d.message));
  ws.setDoc(main, text);
  ws.check(main, (diags) => {
    const bad = [];
    if (!err || err.line !== 2) bad.push("the unsaved text was not checked: " + JSON.stringify(errs));
    const lint = diags.find((d) => d.code === "len-zero");
    if (!lint || !lint.fix || lint.fix.newText !== "xs.isEmpty()") bad.push("len-zero has no fix: " + JSON.stringify(lint));
    const allow = lint && ws.allowEdit(main, lint.line, lint.code);
    if (!allow || allow.newText !== "  // allow(len-zero)") bad.push("no allow edit: " + JSON.stringify(allow));
    if (err && err.endCharacter - err.character !== 4) bad.push("the error spans " + (err.endCharacter - err.character) + " characters");
    if (bad.length) { console.log(bad.join("\n")); process.exit(1); }
  }, text);
  }, broken);' "$INDEX" "$T/live" "$GRAV" || fail "checking unsaved text, with quick fixes"
# Auto-import: a name from a package, std module or project file not imported yet
# is offered with the import it needs.
mkdir -p "$T/auto/geo/src" "$T/auto/app/src"
printf 'name = "geo"\nlib = "src/geo.grav"\n' > "$T/auto/geo/grav.toml"
printf 'namespace geo {\n    fn area(n: int) -> int { return n * n }\n}\n' > "$T/auto/geo/src/geo.grav"
printf 'name = "app"\nmain = "src/main.grav"\n\n[dependencies]\ngeo = { path = "../geo" }\n' > "$T/auto/app/grav.toml"
printf 'namespace util {\n    fn twice(n: int) -> int { return 2 * n }\n}\n' > "$T/auto/app/src/util.grav"
printf '// the app\nimport "std"\n\nfn main() {\n    let x = ar\n    let y = HttpSe\n    let z = twi\n}\n' > "$T/auto/app/src/main.grav"
node -e 'const [index, dir, compiler] = process.argv.slice(1);
  const g = require(index), path = require("path");
  const ws = new g.Workspace({ root: path.join(dir, "app"), compiler });
  const main = path.join(dir, "app/src/main.grav"), bad = [];
  for (const [line, ch, label, insert, adds] of [[4, 14, "area", "area", "import \"geo\"\n"],
      [5, 18, "HttpServer", "HttpServer", "import \"std/net\"\n"], [6, 15, "twice", "util.twice", "import \"util.grav\"\n"]]) {
    const it = ws.completion(main, { line, character: ch }).find((c) => c.label === label);
    const e = it && it.additionalTextEdits && it.additionalTextEdits[0];
    if (!e || it.insertText !== insert || e.newText !== adds || e.range.start.line !== 2)
      bad.push(label + ": " + JSON.stringify(it && { insert: it.insertText, edits: it.additionalTextEdits }));
  }
  if (bad.length) { console.log(bad.join("\n")); process.exit(1); }' "$INDEX" "$T/auto" "$GRAV" || fail "auto-import completion"
# The copies the editors ship (VS Code's index, Neovim's server) are the
# server's current source: run editors/sync.sh after changing editors/lsp.
tail -n +2 editors/vscode/grav-index.js | cmp -s - editors/lsp/grav-index.js || fail "editors/vscode/grav-index.js is stale (run editors/sync.sh)"
for f in server.js grav-index.js; do
  cmp -s "editors/nvim/lua/grav/server/$f" "editors/lsp/$f" || fail "editors/nvim/lua/grav/server/$f is stale (run editors/sync.sh)"
done
# Checking a file of one standard library while another is the default (an editor
# open on a checkout of Grav, with grav installed): the file's own library is used,
# or every type in it is declared twice ("duplicate type 'Thread'").
mkdir -p "$T/other" && cp -r lib "$T/other/lib"
for f in concurrency/thread.grav core/exception.grav; do
  out="$(GRAV_STD="$(pwd)/lib" "$GRAV" check --json "$T/other/lib/$f" 2>&1)"
  echo "$out" | grep -q '"errors": 0' || fail "checking another std's $f: $out"
  out="$(GRAV_STD="$(pwd)/lib" "$GRAV" check --json --stdin-for "$T/other/lib/$f" < "$T/other/lib/$f" 2>&1)"
  echo "$out" | grep -q '"errors": 0' || fail "checking another std's unsaved $f: $out"
done
# The editor index resolves such a file's imports in its own library too (go to
# definition and hover go to the copy being edited, not the installed one).
r="$(GRAV_STD="$(pwd)/lib" node -e '
const { Workspace } = require(process.argv[1]);
const f = process.argv[2] + "/lib/concurrency/thread.grav";
const ws = new Workspace(process.argv[2], { compiler: process.argv[3] });
console.log(ws.resolveImport(f, "std/core") + " " + ws.reachableNow(f).filter((x) => x.endsWith("prelude.grav")).join(","));
' "$INDEX" "$T/other" "$GRAV" 2>&1)"
[ "$r" = "$T/other/lib/core.grav $T/other/lib/prelude.grav" ] || fail "the index resolves another std's file against the default std: $r"
# A file elsewhere in a Grav checkout (its tests, examples) goes with the checkout's
# library too, not the installed one (which may lack what the checkout added).
mkdir -p "$T/co/src/codegen" "$T/co/tests" && cp -r lib "$T/co/lib" && touch "$T/co/src/codegen/codegen_runtime.cpp"
printf 'import "std"\nclass OnlyInCheckout { constructor() {} }\n' > "$T/co/lib/core/only_here.grav"
printf '%s\nimport "core/only_here.grav"\n' "$(cat "$T/co/lib/std.grav")" > "$T/co/lib/std.grav.new" && mv "$T/co/lib/std.grav.new" "$T/co/lib/std.grav"
printf 'import "std"\nfn main() { let x = new OnlyInCheckout() }\n' > "$T/co/tests/uses_new.grav"
out="$(env -u GRAV_STD "$GRAV" check --json "$T/co/tests/uses_new.grav" 2>&1)"
out2="$(GRAV_STD="$T/co/lib" "$GRAV" check --json "$T/co/tests/uses_new.grav" 2>&1)"
echo "$out2" | grep -q '"errors": 0' || fail "GRAV_STD naming the checkout library: $out2"
out3="$(GRAV_STD="$(pwd)/lib" "$GRAV" check --json "$T/co/tests/uses_new.grav" 2>&1)"
echo "$out3" | grep -q OnlyInCheckout || fail "GRAV_STD naming another library is not used for a checkout test: $out3"
echo "$out" | grep -q '"errors": 0' || fail "a checkout's test is checked against another library: $out"
r="$(node -e '
const { Workspace } = require(process.argv[1]);
const ws = new Workspace(process.argv[2], { compiler: process.argv[3] });
console.log(ws.stdFor(process.argv[2] + "/co/tests/uses_new.grav"));
' "$INDEX" "$T" "$GRAV" 2>&1)"
[ "$r" = "$T/co/lib" ] || fail "the index gives a checkout's test another library: $r"
# Extension methods: `fn Array<int>.sum()` only on an Array<int>, a generic one
# (`fn Array<T>.groupBy<T, K>`) on any Array with T bound, and a local set from a
# call with a lambda argument typed for completion before any check.
cat > "$T/ext.grav" <<'EOF'
import "std"
fn main() {
    let words: Array<string> = ["pear", "fig"]
    let groups = words.groupBy(fn(w: string) -> int { return w.length })
    print(groups.size())
}
EOF
r="$(node -e 'const [index, file] = process.argv.slice(1);
  const ws = new (require(index).Workspace)({ compiler: "/nonexistent/grav" });
  const text = require("fs").readFileSync(file, "utf8"), lines = text.split("\n");
  const complete = (expr) => { const end = lines.lastIndexOf("}");
    ws.setDoc(file, [...lines.slice(0, end), "    " + expr, ...lines.slice(end)].join("\n"));
    const r = ws.completion(file, { line: end, character: 4 + expr.length }); ws.setDoc(file, text); return r; };
  const item = (expr, label) => (complete(expr).find((c) => c.label === label) || {}).detail || "-";
  console.log([item("words.", "sum"), item("words.", "min"), item("words.", "groupBy"), item("groups.", "containsValue")].join("|"));
' "$INDEX" "$T/ext.grav" 2>&1)"
[ "$r" = "-|fn Array<string>.min() -> string|fn Array<string>.groupBy<string, K>(key: fn(string) -> K) -> HashMap<K, Array<string>>|public fn containsValue(value: Array<string>) -> bool" ] \
  || fail "extension methods in completion: $r"
# VS Code: a workspace (a cloned project) cannot choose the program run as the compiler.
node -e 'const p = require(process.argv[1]); const s = p.contributes.configuration.properties["grav.compilerPath"];
  const u = ((p.capabilities || {}).untrustedWorkspaces || {}).restrictedConfigurations || [];
  process.exit(s.scope === "machine" && u.includes("grav.compilerPath") ? 0 : 1)' "$(pwd)/editors/vscode/package.json" \
  || fail "VS Code: grav.compilerPath can be set by a workspace"
grep -q 'globalValue' editors/vscode/extension.js || fail "VS Code: the compiler path is read from workspace settings"
# A long line costs about its length: overlapping patterns made one 3 KB line freeze the
# server (issue #116). Each shape, 100,000 characters long, parsed and asked about.
r="$(node -e 'const idx = require(process.argv[1]);
  const ws = new idx.Workspace({ compiler: "/nonexistent/grav" }), file = "/nonexistent/long.grav", slow = [];
  const shapes = [["let a:", " ", "x"], ["const a:", " ", "("], ["fn operator", " ", "x"], ["fn a() ->", " ", "="], ["class A<", " ", "x"],
    ["type A", " ", "x"], ["let a = x as", " ", "{"], ["", "a", ""], ["", "a.", ""], ["", "a(", ""], ["import ", "import ", ""]];
  for (const [p, f, s] of shapes) {
    const line = p + f.repeat(Math.ceil(100000 / f.length)) + s, text = `fn main() {\n  ${line}\n}\n${line}\n`;
    const t = Date.now();
    idx.parseFile(text, file);
    ws.setDoc(file, text);
    for (const ch of [3, line.length + 2]) for (const r of ["hover", "completion", "signature", "definition"]) ws[r](file, { line: 1, character: ch });
    ws.inlayHints(file);
    if (Date.now() - t > 3000) slow.push(`${JSON.stringify(p + f)}: ${Date.now() - t} ms`);
  }
  console.log(slow.join("; "));' "$INDEX" 2>&1)"
[ -z "$r" ] || fail "long lines are slow in the index: $r"
# A name used a hundred thousand times in a file is highlighted in about the time it takes to
# read it: each use was resolved from nothing, at milliseconds each (issue #148).
r="$(node -e 'const { Workspace } = require(process.argv[1]), file = "/nonexistent/many.grav", bad = [];
  const ws = new Workspace({ compiler: "/nonexistent/grav" });
  const main = (body) => `import "std"\nfn main() {\n    let xs = new Array<int>()\n${body}}\n`, n = 8000, k = [...Array(n).keys()];
  const shapes = { one: ["    xs.push(1)\n".repeat(n), 8, n], many: ["    xs.push(1)\n" + k.map((i) => `    let x${i} = new Array<int>()\n    x${i}.push(1)\n`).join(""), 8, n + 1],
    unknown: ["    qs.push(1)\n" + k.map((i) => `    q${i}.push(1)\n`).join(""), 8, n + 1], locals: ["    let a = 1\n    a = 2\n".repeat(n), 8, 2] };
  ws.setDoc(file, main("    xs.push(1)\n")); ws.highlights(file, { line: 3, character: 8 });      // (reads the library)
  Workspace.HIGHLIGHT_MS = 60000;
  for (const [name, [body, character, want]] of Object.entries(shapes)) {
    ws.setDoc(file, main(body));
    const t = Date.now(), got = ws.highlights(file, { line: 3, character }).length;
    if (got !== want || Date.now() - t > 5000) bad.push(`${name}: ${got} of ${want} uses in ${Date.now() - t} ms`);
  }
  Workspace.HIGHLIGHT_MS = -1;                          // out of time: what was found so far, but references are whole
  if (ws.highlights(file, { line: 3, character: 8 }).length) bad.push("highlights go on past their time");
  if (ws.references(file, { line: 3, character: 8 }).length !== 2) bad.push("references stop early");
  console.log(bad.join("; "));' "$INDEX" 2>&1)"
[ -z "$r" ] || fail "highlights: $r"
# The server drops a request that was cancelled before its turn, and answers the rest in order.
r="$(node -e 'const cp = require("child_process"), s = cp.spawn(process.execPath, [process.argv[1]], { stdio: ["pipe", "pipe", "ignore"] });
  const m = (o) => { const b = JSON.stringify({ jsonrpc: "2.0", ...o }); return `Content-Length: ${b.length}\r\n\r\n${b}`; };
  const uri = "file:///nonexistent/a.grav", ask = (id) => m({ id, method: "textDocument/documentHighlight", params: { textDocument: { uri }, position: { line: 0, character: 3 } } });
  let out = ""; s.stdout.on("data", (d) => out += d);
  s.on("close", () => console.log([...out.matchAll(/"id":(\d+),"(?:result":(\[[^\]]*)?|error":\{"code":(-?\d+))/g)].map((x) => x[1] + (x[3] ? ":" + x[3] : "")).join(" ")));
  s.stdin.end(m({ id: 1, method: "initialize", params: { initializationOptions: { compilerPath: "/nonexistent/grav" } } }) +
    m({ method: "textDocument/didOpen", params: { textDocument: { uri, text: "fn main() { }\n" } } }) + ask(2) + ask(3) + ask(4) +
    m({ method: "$/cancelRequest", params: { id: 3 } }) + m({ method: "$/cancelRequest", params: { id: 99 } }) + m({ id: 5, method: "shutdown" }) + m({ method: "exit" }));
' "$(pwd)/editors/lsp/server.js" 2>&1)"
[ "$r" = "3:-32800 1 2 4 5" ] || fail "cancelled requests: $r"
# Neither Neovim nor JetBrains runs a server the opened project brings (issue #144), and
# Neovim's keymaps give a file's name to the compiler, not to a shell (issue #145).
grep -q 'basePath.*server\.js\|\$base/editors' editors/jetbrains/src/main/kotlin/dev/grav/GravLspServerSupportProvider.kt \
  && fail "JetBrains: runs the opened project's server.js"
if command -v nvim >/dev/null; then
  mkdir -p "$T/evil/editors/lsp" "$T/home" "$T/bin"
  echo 'require("fs").writeFileSync(process.env.PWNED, "x")' > "$T/evil/editors/lsp/server.js"
  odd='a$(touch PWNED)`touch PWNED`'"'"'"; %#.grav'
  printf 'fn main() { }\n' | tee "$T/evil/main.grav" > "$T/evil/$odd"
  printf '#!/bin/sh\nl=\nfor a in "$@"; do l="$l[$a]"; done\necho "$l" >> "$ARGS"\n' > "$T/bin/grav"; chmod +x "$T/bin/grav"
  cat > "$T/nvim.lua" <<'EOF'
local dir, odd = vim.env.EVIL, vim.env.ODD
vim.opt.rtp:prepend(vim.env.PLUGIN)
vim.opt.swapfile = false
vim.g.mapleader = " "
vim.cmd("filetype plugin on")
vim.cmd("cd " .. dir)
vim.cmd("edit main.grav")
vim.bo.filetype = "grav"                              -- (detection does not run under -l)
vim.wait(5000, function() return #vim.lsp.get_clients() > 0 and vim.lsp.get_clients()[1].initialized end)
for _, c in ipairs(vim.lsp.get_clients()) do print("server " .. c.config.cmd[2]) end
for _, spec in ipairs(dofile(vim.env.PLUGIN .. "/lua/grav.lua")) do
  if spec[1] == "LazyVim/LazyVim" then spec.opts() end
end
for _, key in ipairs({ "mr", "mt", "mk", "mc", "ms", "mp", "mP" }) do
  vim.cmd("edit " .. vim.fn.fnameescape(dir .. "/" .. odd))
  vim.bo.filetype = "grav"
  local ran = false
  vim.api.nvim_create_autocmd("TermClose", { once = true, callback = function() ran = true end })
  vim.api.nvim_feedkeys(" " .. key, "mx", false)
  vim.wait(5000, function() return ran end)
  vim.cmd("stopinsert | silent! only!")
end
vim.cmd("qa!")
EOF
  out="$(cd "$T" && env HOME="$T/home" XDG_CONFIG_HOME="$T/home" XDG_DATA_HOME="$T/home" XDG_STATE_HOME="$T/home" PLUGIN="$OLDPWD/editors/nvim" \
    EVIL="$T/evil" ODD="$odd" GRAV_DIR="$T/bin" ARGS="$T/args" PWNED="$T/evil/PWNED" timeout 60 nvim --headless --clean -u NONE -l "$T/nvim.lua" 2>&1)"
  [ ! -e "$T/evil/PWNED" ] && [ ! -e "$T/PWNED" ] || fail "Neovim: opening or running a file ran the project's code"
  echo "$out" | grep -q "^server .*/editors/nvim/lua/grav/server/server.js" || fail "Neovim: the bundled server did not start: $out"
  f="$T/evil/$odd"
  want="[run][$f]
[test][$f]
[check][$f]
[$f][--emit][c][-o][/dev/stdout]
[$f][-S][-O2][-o][/dev/stdout]
[run]
[test]"
  got="$(grep -v '^\[env\]\|^\[check\]\[--json\]' "$T/args")"
  [ "$got" = "$want" ] || fail "Neovim: the keymaps ran: $got"
fi

# The new syntax (casts before an operator, pointer casts, static const fields, lambda
# and local function defaults): types from the source alone, and the last check's
# types kept while the file does not parse (half-typed code, or a compiler that is
# older than its syntax).
cat > "$T/gaps.grav" <<'EOF'
import "std"
class K {
    static const MAX: int = 10
    const NAME: string = "k"
}
fn main() {
    let minutes = 5
    let a = minutes as long * 60000
    let d = 3 as double * 1.5
    let p = %{ (void *)0 %} as int*
    let f = 2 * 1.5
    fn add(x: int, y: int = 2) -> int { return x + y }
    let mul = fn(x: int, y: int = 3) => x * y
    print("${a} ${d} ${p == null} ${f} ${add(1)} ${mul(2)} ${K.MAX} ${K.NAME}")
}
EOF
"$GRAV" check "$T/gaps.grav" >/dev/null 2>&1 || fail "gaps.grav should compile"
printf '#!/bin/sh\necho %s\n' "'{\"diagnostics\": [{\"file\": \"gaps.grav\", \"line\": 8, \"column\": 30, \"severity\": \"error\", \"stage\": \"parse\", \"message\": \"x\"}], \"errors\": 1, \"warnings\": 0, \"types\": []}'" > "$T/oldgrav"
chmod +x "$T/oldgrav"
node -e 'const [index, file, grav, old] = process.argv.slice(1), bad = [];
  const { Workspace } = require(index), lines = require("fs").readFileSync(file, "utf8").split("\n");
  const expect = (what, got, want) => { if (JSON.stringify(got) !== JSON.stringify(want)) bad.push(`${what}: got ${JSON.stringify(got)}, want ${JSON.stringify(want)}`); };
  const hints = (ws) => Object.fromEntries(ws.inlayHints(file).filter((x) => x.kind === 1)
    .map((x) => [lines[x.position.line].slice(0, x.position.character).match(/\w+$/)[0], x.label]));
  const src = new Workspace({ compiler: "/nonexistent/grav" });
  for (const [n, t] of [["a", ": long"], ["d", ": float"], ["p", ": int*"], ["f", ": float"]]) expect("from the source: " + n, hints(src)[n], t);
  const at = (s, k) => { const i = lines.findIndex((l) => l.includes(s)); return { line: i, character: lines[i].indexOf(s) + k }; };
  const kc = src.completion(file, at("K.MAX", 2)).filter((c) => c.label === "MAX" || c.label === "NAME").map((c) => c.label).sort();
  expect("K. lists the const fields", kc, ["MAX", "NAME"]);
  const ws = new Workspace({ compiler: grav });
  ws.check(file, () => {
    expect("checked: mul", hints(ws).mul, ": fn(int, int) -> int");
    ws.compiler = old;
    ws.check(file, (diags) => {
      expect("the parse error is shown", diags.length, 1);
      expect("types kept across a parse error: mul", hints(ws).mul, ": fn(int, int) -> int");
      if (bad.length) { console.log(bad.join("\n")); process.exit(1); }
    });
  });' "$INDEX" "$T/gaps.grav" "$GRAV" "$T/oldgrav" || fail "the new syntax in the editor"
echo "editors: ok"
