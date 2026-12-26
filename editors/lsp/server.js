#!/usr/bin/env node
// server.js — a dependency-free Language Server for Grav.
//
// Speaks LSP over stdio (no npm packages). Built on grav-index.js, it follows
// imports into the standard library, project paths and installed packages, and
// provides:
//   • go to definition / declaration (also on import strings: opens the module)
//   • hover with signatures, doc comments and the declaring module
//   • completion: members after `.` (by inferred type), namespace members,
//     visible declarations, keywords, builtins, and import paths
//   • signature help for calls and constructors
//   • document outline (nested), workspace symbols (including the library)
//   • find references and rename, by declaration (a local in its function, a member
//     on its type); names from the standard library and package cache are refused
//   • document highlights, and organize imports (source.organizeImports)
//   • inlay hints: the types of bindings that do not write one (let, for-in,
//     lambda parameters, match bindings), from `grav check --types`
//   • formatting (`grav fmt -`)
//   • diagnostics from `grav check --json` on open and save
//
// Used by Neovim (built-in LSP), JetBrains (LSP API), and any LSP client. Set the
// compiler with GRAV_COMPILER or the `compilerPath` initialization option.

"use strict";

const fs = require("fs");
const path = require("path");
const idx = require("./grav-index");
const tpl = require("./grav-template");   // Apogee view templates (*.tpl.html)

// ---- transport ------------------------------------------------------------
let buffer = Buffer.alloc(0);
process.stdin.on("data", (chunk) => {
  buffer = Buffer.concat([buffer, chunk]);
  for (;;) {
    const headerEnd = buffer.indexOf("\r\n\r\n");
    if (headerEnd === -1) return;
    const header = buffer.slice(0, headerEnd).toString("ascii");
    const m = /Content-Length:\s*(\d+)/i.exec(header);
    if (!m) { buffer = buffer.slice(headerEnd + 4); continue; }
    const len = parseInt(m[1], 10);
    const start = headerEnd + 4;
    if (buffer.length < start + len) return;
    const body = buffer.slice(start, start + len).toString("utf8");
    buffer = buffer.slice(start + len);
    let msg;
    try { msg = JSON.parse(body); } catch (e) { log("parse error: " + e); continue; }
    if (msg.method === "$/cancelRequest") cancel(msg.params && msg.params.id);
    else if (waiting.push(msg) === 1) setImmediate(next);
  }
});

// Messages are handled in order, one a turn of the event loop, so that what has arrived
// meanwhile is read first: a request the client has given up on (a highlight for where
// the caret no longer is) is then dropped, not answered.
const waiting = [];
function next() {
  const msg = waiting[0];
  try { handle(msg); } catch (e) {
    log("error handling " + msg.method + ": " + (e && e.stack || e));
    if (msg.id !== undefined) send({ jsonrpc: "2.0", id: msg.id, error: { code: -32603, message: String(e) } });
  }
  waiting.shift();
  if (waiting.length) setImmediate(next);
}
function cancel(id) {
  const i = id === undefined || id === null ? -1 : waiting.findIndex((m) => m.method && m.id === id);
  if (i < 0) return;
  // (the first may have its turn set already: it stays, as a message with nothing to do)
  if (i === 0) waiting[0] = {}; else waiting.splice(i, 1);
  send({ jsonrpc: "2.0", id, error: { code: -32800, message: "cancelled" } });
}

function send(msg) {
  const payload = Buffer.from(JSON.stringify(msg), "utf8");
  process.stdout.write(`Content-Length: ${payload.length}\r\n\r\n`);
  process.stdout.write(payload);
}
function reply(id, result) { send({ jsonrpc: "2.0", id, result }); }
function notify(method, params) { send({ jsonrpc: "2.0", method, params }); }
function log(s) { process.stderr.write(`[grav-lsp] ${s}\n`); }

// ---- state ----------------------------------------------------------------
let ws = new idx.Workspace({ compiler: process.env.GRAV_COMPILER || "grav", log });
const published = new Map(); // uri -> true (files we sent diagnostics for)
const typing = new Map();    // uri -> the timer of its pending check while typing
let checkDelay = 400;        // ms after the last change before checking (-1: only on open and save)
let refreshHints = false;     // the client takes workspace/inlayHint/refresh
let parameterHints = true;    // initializationOptions.parameterNameHints: names before literal arguments
let nextRequest = 1;

function uriToPath(uri) { return decodeURIComponent(uri.replace(/^file:\/\//, "")); }
function pathToUri(p) { return "file://" + path.resolve(p).split(path.sep).map(encodeURIComponent).join("/").replace(/%2F/g, "/"); }
const loc = (d) => ({ uri: pathToUri(d.file), range: d.range });

// ---- dispatch -------------------------------------------------------------
// ---- Apogee view templates (*.tpl.html): checked here, as they change ------------
const templates = new Map(); // path -> text of the open templates
function templateRequest(id, method, params) {
  const file = params && params.textDocument ? uriToPath(params.textDocument.uri) : "";
  if (!tpl.isTemplate(file)) return false;
  const uri = params.textDocument.uri;
  const text = () => templates.get(file) || (fs.existsSync(file) ? fs.readFileSync(file, "utf8") : "");
  const publish = () => {
    const src = text();
    notify("textDocument/publishDiagnostics", { uri, diagnostics: tpl.check(src).errors.map((e) => ({
      range: tpl.range(src, e.start, e.end), severity: 1, source: "apogee-view", message: e.message })) });
  };
  const offset = (src, p) => {
    let line = 0, i = 0;
    while (line < p.line && i < src.length) { if (src.charCodeAt(i) === 10) line++; i++; }
    return i + p.character;
  };
  switch (method) {
    case "textDocument/didOpen": templates.set(file, params.textDocument.text); publish(); return true;
    case "textDocument/didChange": {
      const change = params.contentChanges[params.contentChanges.length - 1];
      if (change) templates.set(file, change.text);
      publish();
      return true;
    }
    case "textDocument/didSave": publish(); return true;
    case "textDocument/didClose":
      templates.delete(file);
      notify("textDocument/publishDiagnostics", { uri, diagnostics: [] });
      return true;
    case "textDocument/definition":
    case "textDocument/declaration": {
      const src = text();
      const l = tpl.linkAt(file, src, offset(src, params.position));
      reply(id, l && l.file ? [{ uri: pathToUri(l.file), range: { start: { line: 0, character: 0 }, end: { line: 0, character: 0 } } }] : []);
      return true;
    }
    case "textDocument/documentLink": {
      const src = text();
      reply(id, tpl.check(src).links.map((l) => ({ l, file: tpl.findView(file, l.view) })).filter((x) => x.file)
        .map(({ l, file: f }) => ({ range: tpl.range(src, l.start, l.end), target: pathToUri(f), tooltip: "Open " + l.view })));
      return true;
    }
    case "textDocument/documentSymbol": {
      const src = text();
      reply(id, tpl.check(src).symbols.map((s) => {
        const r = tpl.range(src, s.start, s.end);
        return { name: s.name, detail: s.detail, kind: s.kind, range: r, selectionRange: r };
      }));
      return true;
    }
    default:
      if (id !== undefined) reply(id, null);   // (nothing else applies to a template)
      return true;
  }
}

function handle(msg) {
  const { id, method, params } = msg;
  if (!method) return; // a response to one of our requests
  if (method.startsWith("textDocument/") && templateRequest(id, method, params)) return;
  switch (method) {
    case "initialize": return onInitialize(id, params);
    case "initialized": return warm();
    case "shutdown": return reply(id, null);
    case "exit": return process.exit(0);
    case "textDocument/didOpen": ws.setDoc(uriToPath(params.textDocument.uri), params.textDocument.text); return diagnose(params.textDocument.uri);
    case "textDocument/didChange": {
      const change = params.contentChanges[params.contentChanges.length - 1];
      if (change) ws.setDoc(uriToPath(params.textDocument.uri), change.text);
      // while typing: a check of the unsaved text once the keys stop for a moment
      if (checkDelay >= 0) {
        const uri = params.textDocument.uri;
        clearTimeout(typing.get(uri));
        typing.set(uri, setTimeout(() => { typing.delete(uri); diagnose(uri, true); }, checkDelay));
      }
      return;
    }
    case "textDocument/didSave": return diagnose(params.textDocument.uri);
    case "textDocument/didClose": return ws.closeDoc(uriToPath(params.textDocument.uri));
    case "textDocument/definition":
    case "textDocument/declaration":
      return reply(id, ws.definition(uriToPath(params.textDocument.uri), params.position).map(loc));
    case "textDocument/references":
      return reply(id, ws.references(uriToPath(params.textDocument.uri), params.position, false).map(loc));
    case "textDocument/documentSymbol": return reply(id, ws.outline(uriToPath(params.textDocument.uri)));
    case "workspace/symbol":
      return reply(id, ws.workspaceSymbols(params.query || "", true).map(({ file, sym }) => ({
        name: sym.name, kind: sym.kind, containerName: sym.container || sym.namespace || "",
        location: { uri: pathToUri(file), range: sym.range },
      })));
    case "textDocument/hover": {
      const h = ws.hover(uriToPath(params.textDocument.uri), params.position);
      return reply(id, h ? { contents: { kind: "markdown", value: h.markdown }, range: h.range } : null);
    }
    case "textDocument/completion": {
      const items = ws.completion(uriToPath(params.textDocument.uri), params.position).map((c) => ({
        label: c.label, kind: c.kind, detail: c.detail,
        documentation: c.documentation ? { kind: "markdown", value: c.documentation } : undefined,
        insertText: c.insertText, filterText: c.filterText, sortText: c.sortText,
        ...(c.additionalTextEdits ? { additionalTextEdits: c.additionalTextEdits } : {}),
        insertTextFormat: c.snippet ? 2 : 1,   // 2: snippet syntax ($1, ${2:name})
      }));
      return reply(id, { isIncomplete: false, items });
    }
    case "textDocument/signatureHelp": {
      const sh = ws.signature(uriToPath(params.textDocument.uri), params.position);
      return reply(id, sh ? { signatures: sh.signatures, activeSignature: sh.activeSignature || 0, activeParameter: sh.activeParameter } : null);
    }
    case "textDocument/prepareRename": {
      const r = ws.prepareRename(uriToPath(params.textDocument.uri), params.position);
      if (r.error) return send({ jsonrpc: "2.0", id, error: { code: -32803, message: r.error } });
      return reply(id, { range: r.range, placeholder: r.placeholder });
    }
    case "textDocument/rename": {
      const edits = ws.rename(uriToPath(params.textDocument.uri), params.position);
      if (edits.error) return send({ jsonrpc: "2.0", id, error: { code: -32803, message: edits.error } });
      if (!/^[A-Za-z_][A-Za-z0-9_]*$/.test(params.newName) || idx.KEYWORDS.includes(params.newName))
        return send({ jsonrpc: "2.0", id, error: { code: -32602, message: `'${params.newName}' is not a name Grav allows` } });
      const changes = {};
      for (const r of edits) {
        const u = pathToUri(r.file);
        (changes[u] = changes[u] || []).push({ range: r.range, newText: params.newName });
      }
      return reply(id, { changes });
    }
    case "textDocument/documentHighlight": {
      const file = uriToPath(params.textDocument.uri);
      return reply(id, ws.highlights(file, params.position).map((range) => ({ range, kind: 1 })));
    }
    case "textDocument/codeAction": {
      const only = params.context && params.context.only;
      const wants = (kind) => !only || only.some((k) => kind.startsWith(k));
      const uri = params.textDocument.uri, file = uriToPath(uri), actions = [];
      // quick fixes: a lint's own fix, and a comment that allows it on the line
      if (wants("quickfix")) {
        for (const d of (params.context && params.context.diagnostics) || []) {
          const data = d.data || {};
          if (data.fix) actions.push({ title: "Fix: " + (data.title || d.message.split("\n")[0]), kind: "quickfix", diagnostics: [d],
            isPreferred: true, edit: { changes: { [uri]: [data.fix] } } });
          const allow = d.code && ws.allowEdit(file, d.range.start.line, d.code);
          if (allow) actions.push({ title: `Allow ${d.code} on this line`, kind: "quickfix", diagnostics: [d],
            edit: { changes: { [uri]: [allow] } } });
        }
      }
      if (wants("source.organizeImports")) {
        const edit = ws.organizeImports(file);
        if (edit) actions.push({ title: "Organize imports", kind: "source.organizeImports",
          edit: { changes: { [uri]: [{ range: edit.range, newText: edit.newText }] } } });
      }
      return reply(id, actions);
    }
    case "textDocument/inlayHint": {
      const r = params.range;
      return reply(id, ws.inlayHints(uriToPath(params.textDocument.uri), r.start.line, r.end.line, { parameterNames: parameterHints })
        .map((h) => ({ position: h.position, label: h.label, kind: h.kind, paddingLeft: false, paddingRight: h.kind === 2 })));
    }
    case "textDocument/formatting": {
      const file = uriToPath(params.textDocument.uri);
      const text = ws.text(file) || "";
      // (in the background: other requests are answered while it runs)
      return ws.format(text, (out) => {
        if (out == null || out === text) return reply(id, []);
        const lines = idx.splitLines(text);
        reply(id, [{ range: { start: { line: 0, character: 0 }, end: { line: lines.length, character: 0 } }, newText: out }]);
      });
    }
    default: if (id !== undefined) reply(id, null);
  }
}

function onInitialize(id, params) {
  const root = params.rootPath ||
    (params.rootUri ? uriToPath(params.rootUri) :
      (params.workspaceFolders && params.workspaceFolders[0] ? uriToPath(params.workspaceFolders[0].uri) : null));
  const opts = params.initializationOptions || {};
  const caps = params.capabilities || {};
  if (opts.parameterNameHints === false) parameterHints = false;
  // `checkWhileTyping: false` checks on open and save only; `checkDelay` is the pause (ms)
  if (opts.checkWhileTyping === false) checkDelay = -1;
  else if (Number.isFinite(opts.checkDelay)) checkDelay = Math.max(0, opts.checkDelay);
  refreshHints = !!(caps.workspace && caps.workspace.inlayHint && caps.workspace.inlayHint.refreshSupport);
  ws = new idx.Workspace({ root, compiler: opts.compilerPath || process.env.GRAV_COMPILER || "grav", log });
  reply(id, {
    capabilities: {
      textDocumentSync: { openClose: true, change: 1, save: { includeText: false } },
      definitionProvider: true,
      documentLinkProvider: { resolveProvider: false },
      declarationProvider: true,
      referencesProvider: true,
      documentSymbolProvider: true,
      workspaceSymbolProvider: true,
      hoverProvider: true,
      completionProvider: { triggerCharacters: [".", "\"", "/"] },
      signatureHelpProvider: { triggerCharacters: ["(", ","] },
      renameProvider: { prepareProvider: true },
      documentHighlightProvider: true,
      codeActionProvider: { codeActionKinds: ["quickfix", "source.organizeImports"] },
      documentFormattingProvider: true,
      inlayHintProvider: true,
    },
    serverInfo: { name: "grav-lsp", version: "1.6.0" },
  });
}

// ---- warming the index ----------------------------------------------------
// Parses the workspace, its packages and the standard library a few files at a time, between
// requests, so the first go-to-definition does not parse them all while the
// editor waits (it gives up after a few seconds).
function warm() {
  const std = ws.env().std;
  const packages = [...ws.chosenPackages().values()].flatMap((dir) => ws.libraryFiles(dir));
  const files = [...ws.workspaceFiles(), ...packages, ...(std ? ws.libraryFiles(std) : [])];
  const t0 = Date.now(), w = ws;
  let i = 0;
  const step = () => {
    if (w !== ws) return;                 // a new initialize replaced the workspace
    for (const end = Math.min(i + 16, files.length); i < end; i++) ws.info(files[i]);
    if (i < files.length) setImmediate(step);
    else log(`indexed ${files.length} files in ${Date.now() - t0}ms`);
  };
  setImmediate(step);
}

// ---- diagnostics (grav check --json) ---------------------------------------
function diagnose(uri, live) {
  const file = uriToPath(uri);
  if (!file.endsWith(".grav") || !fs.existsSync(file)) return;
  if (!live) { clearTimeout(typing.get(uri)); typing.delete(uri); }
  ws.check(file, (diags) => {
    const byFile = new Map([[path.resolve(file), []]]);
    for (const d of diags) {
      const f = path.resolve(d.file);
      if (!byFile.has(f)) byFile.set(f, []);
      byFile.get(f).push({
        range: { start: { line: d.line, character: d.character }, end: { line: d.line, character: d.endCharacter } },
        severity: d.severity === "error" ? 1 : 2, source: "grav", message: d.message,
        ...(d.code ? { code: d.code } : {}),
        ...(d.fix && path.resolve(d.file) === f ? { data: { fix: d.fix, title: (d.message.split("\n")[1] || "").replace(/^write /, "write ") } } : {}),
      });
    }
    // Clear files that had diagnostics from this file's last check but none now.
    for (const [u] of published) if (!byFile.has(uriToPath(u)) && u.startsWith("file://")) {
      notify("textDocument/publishDiagnostics", { uri: u, diagnostics: [] });
      published.delete(u);
    }
    for (const [f, list] of byFile) {
      const u = pathToUri(f);
      notify("textDocument/publishDiagnostics", { uri: u, diagnostics: list });
      if (list.length) published.set(u, true); else published.delete(u);
    }
    // the check also brought the compiler's types of the file's bindings
    if (refreshHints) send({ jsonrpc: "2.0", id: "grav-" + nextRequest++, method: "workspace/inlayHint/refresh" });
  }, live ? ws.docs.get(path.resolve(file)) : undefined);
}

log("started");
