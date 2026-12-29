// NOTE: copy of editors/lsp/grav-template.js, bundled so the packaged .vsix is self-contained (editors/sync.sh).
// Apogee view templates (*.tpl.html) for editors: the mistakes apogee-view's
// parser would stop at, an outline (sections, stacks, components) and the views
// a template names (@extends, @include..., @each, <x-name>), for go to definition.
//
// It follows apogee-view's own parser (src/template.grav and src/expr.grav):
// what it reports is what rendering the template would throw, with a range on
// the line that causes it. Keep the two in step when the template syntax changes.
"use strict";
const fs = require("fs");
const path = require("path");

const EXTENSION = ".tpl.html";

const DIRECTIVES = new Set(("if,elseif,else,endif,unless,endunless,isset,endisset,empty,endempty,foreach,endforeach,forelse,endforelse," +
  "switch,case,default,break,endswitch,include,includeIf,includeWhen,includeFirst,each,extends,section,endsection,show,yield," +
  "parent,push,endpush,prepend,endprepend,stack,once,endonce,csrf,method,error,enderror,json,auth,endauth,guest,endguest,env,endenv," +
  "checked,selected,disabled,readonly,required,class,set,verbatim,production,endproduction,stop,overwrite,append").split(","));
// After a word, only these (and end...) are directives: me@example.com stays text.
const CLOSING = new Set("else,elseif,empty,break,show,stop,case,default,parent".split(","));
const INLINE = new Set("csrf,method,json,checked,selected,disabled,readonly,required,class,yield,stack,include,includeIf,includeWhen,includeFirst,each".split(","));

const isWord = (c) => /[A-Za-z0-9_]/.test(c);

class TemplateError extends Error {
  constructor(message, start, end) { super(message); this.start = start; this.end = end; }
}

// ---- expressions (ExprParser) ---------------------------------------------
class Expr {
  constructor(src) { this.src = src; this.pos = 0; }
  fail(why) { throw new Error(why); }
  skip() { while (this.pos < this.src.length && this.src.charCodeAt(this.pos) <= 32) this.pos++; }
  peekIs(s) { this.skip(); return this.src.startsWith(s, this.pos); }
  eat(s) { if (this.peekIs(s)) { this.pos += s.length; return true; } return false; }
  word() {
    this.skip();
    const start = this.pos;
    while (this.pos < this.src.length) {
      const c = this.src[this.pos];
      if (/[A-Za-z_]/.test(c) || (this.pos > start && /[0-9]/.test(c))) this.pos++; else break;
    }
    return this.src.slice(start, this.pos);
  }
  eatWord(w) { this.skip(); const save = this.pos; if (this.word() === w) return true; this.pos = save; return false; }
  rest() { return this.src.slice(this.pos); }

  ternary() {
    this.coalesce();
    if (this.peekIs("??")) return;
    if (this.eat("?")) {
      this.ternary();
      if (!this.eat(":")) this.fail("expected ':' in a ? b : c");
      this.ternary();
    }
  }
  coalesce() { this.orExpr(); while (this.eat("??")) this.orExpr(); }
  orExpr() { this.andExpr(); while (this.eat("||") || this.eatWord("or")) this.andExpr(); }
  andExpr() { this.compare(); while (this.eat("&&") || this.eatWord("and")) this.compare(); }
  compare() {
    this.additive();
    for (;;) {
      if (this.eat("==") || this.eat("!=") || this.eat("<=") || this.eat(">=") || this.eat("<") || this.eat(">") || this.eatWord("in")) this.additive();
      else if (this.peekIs("not") && this.notIn()) this.additive();
      else return;
    }
  }
  notIn() { const save = this.pos; if (this.eatWord("not") && this.eatWord("in")) return true; this.pos = save; return false; }
  additive() {
    this.multiplicative();
    while (this.peekIs("+") || this.peekIs("-") || this.peekIs("~")) { this.pos++; this.multiplicative(); }
  }
  multiplicative() {
    this.filtered();
    while (this.peekIs("*") || this.peekIs("/") || this.peekIs("%")) { this.pos++; this.filtered(); }
  }
  filtered() {
    this.unary();
    while (this.peekIs("|") && !this.peekIs("||")) {
      this.pos++;
      if (this.word() === "") this.fail("expected a filter name after '|'");
      if (this.eat("(")) this.args();
    }
  }
  unary() {
    if (this.eat("!") || this.eatWord("not")) return this.unary();
    if (this.peekIs("-")) { this.pos++; return this.unary(); }
    this.postfix();
  }
  postfix() {
    this.primary();
    for (;;) {
      if (this.eat(".")) {
        if (this.word() === "") this.fail("expected a name after '.'");
        if (this.eat("(")) this.args();
      } else if (this.peekIs("[")) {
        this.pos++;
        this.ternary();
        if (!this.eat("]")) this.fail("expected ']'");
      } else return;
    }
  }
  args() {
    if (this.eat(")")) return;
    this.ternary();
    while (this.eat(",")) this.ternary();
    if (!this.eat(")")) this.fail("expected ')'");
  }
  primary() {
    this.skip();
    if (this.pos >= this.src.length) this.fail("expected a value");
    const c = this.src[this.pos];
    if (c === "(") { this.pos++; this.ternary(); if (!this.eat(")")) this.fail("expected ')'"); return; }
    if (c === '"' || c === "'") return this.string(c);
    if (/[0-9]/.test(c)) return this.number();
    if (c === "[") {
      this.pos++;
      if (!this.eat("]")) {
        this.ternary();
        while (this.eat(",")) { if (this.peekIs("]")) break; this.ternary(); }
        if (!this.eat("]")) this.fail("expected ']'");
      }
      return;
    }
    if (c === "{") {
      this.pos++;
      if (!this.eat("}")) {
        for (;;) {
          this.skip();
          const q = this.src[this.pos];
          const key = q === '"' || q === "'" ? (this.string(q), "k") : this.word();
          if (key === "" || !this.eat(":")) this.fail('expected "key": value in a map');
          this.ternary();
          if (!this.eat(",")) break;
          if (this.peekIs("}")) break;
        }
        if (!this.eat("}")) this.fail("expected '}'");
      }
      return;
    }
    if (this.word() === "") this.fail("unexpected '" + this.src.slice(this.pos, this.pos + 1) + "'");
    if (this.eat("(")) this.args();
  }
  number() {
    let dot = false;
    while (this.pos < this.src.length) {
      const c = this.src[this.pos];
      if (/[0-9]/.test(c)) this.pos++;
      else if (c === "." && !dot && /[0-9]/.test(this.src[this.pos + 1] || "")) { dot = true; this.pos++; }
      else break;
    }
  }
  string(q) {
    this.pos++;
    while (this.pos < this.src.length) {
      const c = this.src[this.pos];
      if (c === q) { this.pos++; return; }
      this.pos += c === "\\" && this.pos + 1 < this.src.length ? 2 : 1;
    }
    this.fail("unterminated string");
  }
}

// The error in one expression (ExprParser.parse), or "".
function exprError(src, list) {
  const p = new Expr(src);
  try {
    if (list) {
      p.skip();
      if (p.pos >= src.length) return "";
      p.ternary();
      while (p.eat(",")) p.ternary();
    } else p.ternary();
    p.skip();
    if (p.pos < src.length) p.fail("unexpected '" + p.rest() + "'");
    return "";
  } catch (e) { return e.message; }
}

// ---- tokens (TemplateParser.tokenize) ----------------------------------------
// kind: 0 text, 1 {{ }}, 2 {!! !!}, 3 @directive, 4 <x-...>, 5 </x-...>, 6 <x-... />
function tokenize(s) {
  const toks = [];
  const n = s.length;
  let i = 0, directiveEnd = -1;
  const find = (sub, from) => s.indexOf(sub, from);
  while (i < n) {
    const c = s[i];
    if (c === "{" && s[i + 1] === "{") {
      if (s[i + 2] === "-" && s[i + 3] === "-") {
        const end = find("--}}", i + 4);
        if (end < 0) throw new TemplateError("unclosed {{-- comment", i, i + 4);
        i = end + 4;
        continue;
      }
      const end = find("}}", i + 2);
      if (end < 0) throw new TemplateError("unclosed {{", i, i + 2);
      toks.push({ kind: 1, text: s.slice(i + 2, end).trim(), start: i, end: end + 2 });
      i = end + 2;
      continue;
    }
    if (c === "{" && s[i + 1] === "!" && s[i + 2] === "!") {
      const end = find("!!}", i + 3);
      if (end < 0) throw new TemplateError("unclosed {!!", i, i + 3);
      toks.push({ kind: 2, text: s.slice(i + 3, end).trim(), start: i, end: end + 3 });
      i = end + 3;
      continue;
    }
    if (c === "@") {
      if (s[i + 1] === "@") { i += 2; continue; }
      if (s[i + 1] === "{" && s[i + 2] === "{") { i += 3; continue; }
      const prev = i > 0 ? s[i - 1] : " ";
      const wordBefore = /[A-Za-z0-9.]/.test(prev);
      let j = i + 1;
      while (j < n && isWord(s[j])) j++;
      const word = s.slice(i + 1, j);
      const closing = word.startsWith("end") || CLOSING.has(word);
      if ((!wordBefore || closing || i === directiveEnd) && word !== "" && DIRECTIVES.has(word)) {
        if (word === "verbatim") {
          const end = find("@endverbatim", j);
          if (end < 0) throw new TemplateError("@verbatim without @endverbatim", i, j);
          i = end + 12;
          continue;
        }
        const tok = { kind: 3, text: word, start: i, end: j, args: "", argsStart: j, hasArgs: false };
        let k = j;
        while (k < n && s[k] === " ") k++;
        if (s[k] === "(") {
          const close = matchParen(s, k);
          if (close < 0) throw new TemplateError("@" + word + "( is not closed", i, k + 1);
          tok.args = s.slice(k + 1, close);
          tok.argsStart = k + 1;
          tok.hasArgs = true;
          j = close + 1;
          tok.end = j;
        }
        toks.push(tok);
        i = j;
        directiveEnd = i;
        if (s[i] === "\n" && !INLINE.has(word)) i++;
        continue;
      }
    }
    if (c === "<" && (s[i + 1] === "x" || (s[i + 1] === "/" && s[i + 2] === "x"))) {
      const close = s[i + 1] === "/";
      const start = close ? i + 2 : i + 1;
      if (s[start + 1] === "-") {
        const end = tagEnd(s, start);
        if (end > 0) {
          let inner = s.slice(start + 2, end);
          const selfClosing = !close && inner.trim().endsWith("/");
          if (selfClosing) inner = inner.trim().slice(0, -1);
          toks.push({ kind: close ? 5 : selfClosing ? 6 : 4, text: inner.trim(), start: i, end: end + 1, innerStart: start + 2 });
          i = end + 1;
          continue;
        }
      }
    }
    i++;
  }
  return toks;
}

function matchParen(s, open) {
  let depth = 0, q = "";
  for (let i = open; i < s.length; i++) {
    const c = s[i];
    if (q) { if (c === "\\") i++; else if (c === q) q = ""; continue; }     // (\" does not end a string)
    if (c === '"' || c === "'") q = c;
    else if (c === "(") depth++;
    else if (c === ")") { depth--; if (depth === 0) return i; }
  }
  return -1;
}

function tagEnd(s, start) {
  let q = "";
  for (let i = start; i < s.length; i++) {
    const c = s[i];
    if (q) { if (c === q) q = ""; continue; }
    if (c === '"' || c === "'") q = c;
    else if (c === ">") return i;
    else if (c === "\n" && i - start > 2000) return -1;
  }
  return -1;
}

// ---- the tree (TemplateParser.block and the rest) ------------------------------
class Checker {
  constructor(src) {
    this.src = src;
    this.toks = tokenize(src);
    this.pos = 0;
    this.open = [];         // the blocks open around the current token: { tok, end }
    this.exprErrors = [];   // every expression that would not parse (the runtime stops at the first)
    this.symbols = [];
    this.links = [];
  }
  fail(tok, why) { throw new TemplateError(why, tok ? tok.start : 0, tok ? tok.end : 0); }
  expr(tok, src, list) {
    const why = exprError(src, list);
    if (why) this.exprErrors.push(new TemplateError(why + (tok.kind === 3 ? " in @" + tok.text + "(" + src + ")" : " in {{ " + src + " }}"), tok.start, tok.end));
  }
  // The string literals among a directive's arguments, with where they sit: the views it names.
  names(tok) {
    const out = [];
    const re = /(["'])((?:\\.|(?!\1).)*)\1/g;
    let m;
    while ((m = re.exec(tok.args))) out.push({ name: m[2], start: tok.argsStart + m.index, end: tok.argsStart + m.index + m[0].length });
    return out;
  }
  block(ends) {
    while (this.pos < this.toks.length) {
      const tok = this.toks[this.pos];
      if (tok.kind === 3 && ends.includes(tok.text)) return;
      if (tok.kind === 5) return;
      this.pos++;
      if (tok.kind === 1 || tok.kind === 2) this.expr(tok, tok.text, false);
      else if (tok.kind === 4 || tok.kind === 6) this.component(tok);
      else if (tok.kind === 3) this.directive(tok);
    }
  }
  // A block that must end with one of `ends`: a missing end is reported at `opener`.
  body(opener, ends) {
    const end = "@" + (ends.find((e) => e.startsWith("end")) || ends[ends.length - 1]);
    this.open.push({ tok: opener, end });
    try { this.block(ends); } finally { this.open.pop(); }
    if (this.pos >= this.toks.length) this.fail(opener, "@" + opener.text + " is not closed: missing " + end);
    if (this.toks[this.pos].kind === 5) {
      const t = this.toks[this.pos];
      this.fail(t, "</x-" + t.text + "> inside @" + opener.text + ", which is not closed (missing " + end + ")");
    }
  }
  next() { return this.toks[this.pos].text; }
  expect(opener, end) {
    if (this.pos >= this.toks.length || this.toks[this.pos].text !== end) this.fail(this.toks[this.pos] || opener, "expected @" + end + " (for the @" + opener.text + " on line " + this.lineOf(opener.start) + ")");
    this.pos++;
  }
  lineOf(off) { let l = 1; for (let i = 0; i < off; i++) if (this.src[i] === "\n") l++; return l; }
  symbol(name, kind, tok, detail) { this.symbols.push({ name, kind, detail: detail || "", start: tok.start, end: tok.end }); }
  directive(tok) {
    const w = tok.text;
    switch (w) {
      case "if": case "unless": case "isset": case "empty": case "auth": case "guest": case "env": case "production": case "error":
        return this.conditional(tok);
      case "foreach": case "forelse": {
        const asAt = tok.args.lastIndexOf(" as ");
        if (asAt < 0) this.fail(tok, "@" + w + " needs (items as item) or (items as key => item)");
        this.expr(tok, tok.args.slice(0, asAt), false);
        if (w === "forelse") {
          this.body(tok, ["empty", "endforelse"]);
          if (this.next() === "empty") { this.pos++; this.body(tok, ["endforelse"]); }
          this.expect(tok, "endforelse");
        } else {
          this.body(tok, ["endforeach"]);
          this.expect(tok, "endforeach");
        }
        return;
      }
      case "switch": {
        this.expr(tok, tok.args, false);
        this.body(tok, ["case", "default", "endswitch"]);
        while (this.pos < this.toks.length && this.next() !== "endswitch") {
          const c = this.toks[this.pos];
          this.pos++;
          if (c.text === "case") this.expr(c, c.args, false);
          this.body(tok, ["case", "default", "break", "endswitch"]);
          if (this.next() === "break") { this.pos++; this.body(tok, ["case", "default", "endswitch"]); }
        }
        this.expect(tok, "endswitch");
        return;
      }
      case "include": case "includeIf": case "includeWhen": case "includeFirst": case "each": {
        this.expr(tok, tok.args, true);
        let views = this.names(tok);
        if (w === "includeWhen") views = views.slice(0, 1);          // (cond, 'view', data)
        else if (w === "each") views = [views[0], views[3]].filter(Boolean);   // ('view', items, 'item', 'empty view')
        else if (w !== "includeFirst") views = views.slice(0, 1);
        for (const v of views) this.links.push({ view: v.name, start: v.start, end: v.end });
        return;
      }
      case "extends": {
        this.expr(tok, tok.args, false);
        const v = this.names(tok)[0];
        if (v) { this.links.push({ view: v.name, start: v.start, end: v.end }); this.symbol("extends " + v.name, 2, tok); }
        return;
      }
      case "section": {
        this.expr(tok, tok.args, true);
        const name = (this.names(tok)[0] || { name: tok.args.trim() }).name;
        this.symbol(name, 3, tok, "section");
        if (topLevelCommas(tok.args) > 0) return;                           // @section('title', 'Home')
        this.body(tok, ["endsection", "show", "stop", "overwrite", "append"]);
        this.pos++;
        return;
      }
      case "yield": case "stack": {
        this.expr(tok, tok.args, w === "yield");
        const v = this.names(tok)[0];
        if (v) this.symbol(v.name, 20, tok, w);
        return;
      }
      case "parent": case "csrf": return;
      case "push": case "prepend": {
        this.expr(tok, tok.args, false);
        const v = this.names(tok)[0];
        if (v) this.symbol(v.name, 24, tok, w);
        this.body(tok, [w === "push" ? "endpush" : "endprepend"]);
        this.pos++;
        return;
      }
      case "once": this.body(tok, ["endonce"]); this.pos++; return;
      case "method": case "json": case "class": this.expr(tok, tok.args, false); return;
      case "checked": case "selected": case "disabled": case "readonly": case "required":
        if (tok.hasArgs) this.expr(tok, tok.args, false);
        return;
      case "set": {
        const eq = tok.args.indexOf("=");
        if (eq < 1) this.fail(tok, "@set needs (name = value)");
        this.expr(tok, tok.args.slice(eq + 1), false);
        return;
      }
      default: {
        // (the runtime says only this; an unclosed block around it is the usual cause)
        const inner = this.open[this.open.length - 1];
        if (inner) this.fail(tok, "@" + w + " without its opening directive: the @" + inner.tok.text + " on line " + this.lineOf(inner.tok.start) + " is not closed (missing " + inner.end + ")");
        this.fail(tok, "@" + w + " without its opening directive");
      }
    }
  }
  conditional(tok) {
    const w = tok.text;
    const endName = w === "production" ? "endproduction" : "end" + w;
    if (w === "error" || w === "auth" || w === "guest" || w === "env" || w === "production") {
      if (tok.hasArgs) this.expr(tok, tok.args, true);
      this.body(tok, ["else", endName]);
      if (this.next() === "else") { this.pos++; this.body(tok, [endName]); }
      this.pos++;
      return;
    }
    this.expr(tok, tok.args, false);
    this.body(tok, ["elseif", "else", endName]);
    while (this.next() === "elseif") {
      const c = this.toks[this.pos];
      this.pos++;
      this.expr(c, c.args, false);
      this.body(tok, ["elseif", "else", endName]);
    }
    if (this.next() === "else") { this.pos++; this.body(tok, [endName]); }
    this.expect(tok, endName);
  }
  component(tok) {
    const sp = tok.text.search(/\s/);
    const name = sp < 0 ? tok.text : tok.text.slice(0, sp);
    this.attributes(tok, sp < 0 ? "" : tok.text.slice(sp));
    if (!name.startsWith("slot")) {
      const at = this.src.indexOf(name, tok.start);
      this.links.push({ view: "components." + name, start: at, end: at + name.length });
      this.symbol("<x-" + name + ">", 5, tok, "component");
    }
    if (tok.kind === 6) return;
    for (;;) {
      this.block([]);
      if (this.pos >= this.toks.length) this.fail(tok, "<x-" + name + "> is not closed");
      const close = this.toks[this.pos];
      this.pos++;
      if (close.text === name) return;
      if (close.kind === 5 && close.text.startsWith("slot")) continue;
      this.fail(close, "</x-" + close.text + "> closes <x-" + name + ">");
    }
  }
  attributes(tok, s) {
    let i = 0;
    while (i < s.length) {
      while (i < s.length && s.charCodeAt(i) <= 32) i++;
      if (i >= s.length) break;
      const start = i;
      while (i < s.length && s.charCodeAt(i) > 32 && s[i] !== "=") i++;
      const bound = s[start] === ":";
      if (s[i] === "=") {
        i++;
        const q = s[i];
        const end = s.indexOf(q === "'" ? "'" : '"', i + 1);
        if (end < 0) this.fail(tok, "unclosed attribute value in <x-" + tok.text.split(/\s/)[0] + ">");
        if (bound) this.expr({ ...tok, kind: 4 }, s.slice(i + 1, end), false);
        i = end + 1;
      }
    }
  }
}

function topLevelCommas(a) {
  let depth = 0, q = "", n = 0;
  for (let i = 0; i < a.length; i++) {
    const c = a[i];
    if (q) { if (c === "\\") { i++; continue; } if (c === q) q = ""; continue; }
    if (c === '"' || c === "'") q = c;
    else if ("([{".includes(c)) depth++;
    else if (")]}".includes(c)) depth--;
    else if (c === "," && depth === 0) n++;
  }
  return n;
}

// Checks a template's text. Offsets are into `text`.
//   errors:  [{ message, start, end }]: the structural error the parser stops at
//            (at most one), then every expression that would not parse
//   symbols: [{ name, kind (LSP SymbolKind), detail, start, end }]
//   links:   [{ view ("layouts.app", "components.alert"), start, end }]
function check(text) {
  let c;
  const errors = [];
  try {
    c = new Checker(text);
    c.block([]);
    if (c.pos < c.toks.length) c.fail(c.toks[c.pos], "unexpected @" + c.toks[c.pos].text);
  } catch (e) {
    if (!(e instanceof TemplateError)) throw e;
    errors.push({ message: e.message, start: e.start, end: e.end });
  }
  if (c) for (const e of c.exprErrors) errors.push({ message: e.message, start: e.start, end: e.end });
  return { errors, symbols: c ? c.symbols : [], links: c ? c.links : [] };
}

// Line and character of an offset (UTF-16, as LSP and VS Code count).
function position(text, offset) {
  let line = 0, last = -1;
  for (let i = 0; i < offset && i < text.length; i++) if (text.charCodeAt(i) === 10) { line++; last = i; }
  return { line, character: offset - last - 1 };
}
function range(text, start, end) { return { start: position(text, start), end: position(text, Math.max(start, end)) }; }

// The file of a view named in `file`: users.show is users/show.tpl.html under one
// of the folders above it (the factory's view paths, as resources/views).
function findView(file, view) {
  if (!view || view.includes("::")) return null;
  const rel = view.split(".").join(path.sep) + EXTENSION;
  let dir = path.dirname(path.resolve(file));
  for (;;) {
    const p = path.join(dir, rel);
    if (fs.existsSync(p)) return p;
    for (const sub of ["resources/views", "views"]) {
      const q = path.join(dir, sub, rel);
      if (fs.existsSync(q)) return q;
    }
    const up = path.dirname(dir);
    if (up === dir || fs.existsSync(path.join(dir, "grav.toml"))) return null;
    dir = up;
  }
}

// The view link at an offset, with its file, or null.
function linkAt(file, text, offset) {
  const { links } = check(text);
  const l = links.find((x) => offset >= x.start && offset <= x.end);
  if (!l) return null;
  return { ...l, file: findView(file, l.view) };
}

const isTemplate = (file) => typeof file === "string" && file.endsWith(EXTENSION);

module.exports = { check, position, range, findView, linkAt, isTemplate, EXTENSION, DIRECTIVES: [...DIRECTIVES] };
