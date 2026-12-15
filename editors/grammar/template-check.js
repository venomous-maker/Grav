#!/usr/bin/env node
// Checks editors/lsp/grav-template.js (what editors say about Apogee view templates)
// against the cases in editors/grammar/tests/template-errors.txt: each template's
// first error, or "ok", as apogee-view's own parser decides it.
//
//   node editors/grammar/template-check.js
"use strict";
const fs = require("fs");
const path = require("path");
const tpl = require(path.join(__dirname, "..", "lsp", "grav-template.js"));

const text = fs.readFileSync(path.join(__dirname, "tests", "template-errors.txt"), "utf8");
const cases = text.split(/^=== /m).slice(1).map((c) => {
  const name = c.slice(0, c.indexOf("\n"));
  const body = c.slice(name.length + 1);
  const at = body.lastIndexOf("\n--- ");
  return { name, src: body.slice(0, at), want: body.slice(at + 5).split("\n")[0] };
});
let fails = 0;
for (const c of cases) {
  const r = tpl.check(c.src);
  const got = r.errors.length ? r.errors[0].message : "ok";
  if (got !== c.want) { fails++; console.log(`FAIL ${c.name}: says '${got}', should say '${c.want}'`); }
}
console.log(`templates: ${cases.length - fails} of ${cases.length} cases agree`);
process.exit(fails ? 1 : 0);
