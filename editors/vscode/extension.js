// Grav VS Code extension. Language features run in-process on the shared,
// dependency-free index (grav-index.js, a copy of editors/lsp/grav-index.js):
// it follows imports into the standard library, project paths and installed
// packages. Diagnostics, and the types inlay hints show, come from
// `grav check --json --types`; formatting from `grav fmt`. Apogee view templates
// (*.tpl.html) are checked by grav-template.js (a copy of editors/lsp/grav-template.js).
// Plain CommonJS: no build step and no npm dependencies.
"use strict";

const vscode = require("vscode");
const path = require("path");
const idx = require("./grav-index");
const tpl = require("./grav-template");

const SEL = { language: "grav" };
const TPL = { language: "grav-template" };
let ws = null;
let diagnostics = null;
let hintsChanged = null; // fired when a check brings new types for the inlay hints

function compilerPath() {
  // Your user settings only, never a workspace's (it may be a cloned project naming a
  // program of its own; VS Code before 1.56 did not apply the setting's "machine" scope).
  const c = vscode.workspace.getConfiguration("grav").inspect("compilerPath");
  const v = (c && c.globalValue) || "grav";
  return typeof v === "string" && v.trim() !== "" ? v : "grav";
}
function workspace() {
  if (!ws) {
    const folder = (vscode.workspace.workspaceFolders || [])[0];
    ws = new idx.Workspace({ root: folder ? folder.uri.fsPath : null, compiler: compilerPath() });
    for (const doc of vscode.workspace.textDocuments) if (doc.languageId === "grav") ws.setDoc(doc.fileName, doc.getText());
  }
  return ws;
}
const pos = (p) => ({ line: p.line, character: p.character });
const toRange = (r) => new vscode.Range(r.start.line, r.start.character, r.end.line, r.end.character);
const toLocation = (d) => new vscode.Location(vscode.Uri.file(d.file), toRange(d.range));
const SYMBOL_KIND = (k) => Math.max(0, k - 1); // LSP SymbolKind -> vscode.SymbolKind
const COMPLETION_KIND = (k) => Math.max(0, k - 1);

// ---- commands -------------------------------------------------------------
function terminal() {
  const t = vscode.window.terminals.find((x) => x.name === "Grav") || vscode.window.createTerminal("Grav");
  t.show(true);
  return t;
}
function quote(s) { return "'" + s.replace(/'/g, "'\\''") + "'"; }
async function withFile(run) {
  const editor = vscode.window.activeTextEditor;
  if (!editor || editor.document.languageId !== "grav") {
    vscode.window.showWarningMessage("Grav: open a .grav file first.");
    return;
  }
  if (editor.document.isDirty) await editor.document.save();
  run(editor.document.fileName);
}
function inProject(cmd) {
  const folder = (vscode.workspace.workspaceFolders || [])[0];
  const t = terminal();
  if (folder) t.sendText(`cd ${quote(folder.uri.fsPath)}`);
  t.sendText(`${quote(compilerPath())} ${cmd}`);
}

const COMMANDS = {
  "grav.run": () => withFile((f) => terminal().sendText(`${quote(compilerPath())} run ${quote(f)}`)),
  "grav.build": () => withFile((f) => terminal().sendText(`${quote(compilerPath())} build ${quote(f)}`)),
  "grav.emitC": () => withFile((f) => terminal().sendText(`${quote(compilerPath())} ${quote(f)} --emit c`)),
  "grav.test": () => withFile((f) => terminal().sendText(`${quote(compilerPath())} test ${quote(f)}`)),
  "grav.check": () => withFile((f) => checkFile(f, true)),
  "grav.fmt": () => vscode.commands.executeCommand("editor.action.formatDocument"),
  "grav.runProject": () => inProject("run"),
  "grav.testProject": () => inProject("test"),
  "grav.newProject": async () => {
    const name = await vscode.window.showInputBox({ prompt: "Project name (a new folder)", placeHolder: "my-app" });
    if (name) inProject(`new ${quote(name)}`);
  },
  "grav.addPackage": async () => {
    const src = await vscode.window.showInputBox({
      prompt: "Package source: a git repository, optionally @version",
      placeHolder: "github.com/owner/repo@v1.0.0",
    });
    if (src) inProject(`add ${quote(src)}`);
  },
  "grav.installPackages": () => inProject("install"),
};

// ---- diagnostics ----------------------------------------------------------
// The fix each lint's diagnostic carries, for the quick fixes (see quickFixes).
const fixes = new WeakMap(); // vscode.Diagnostic -> { range, newText }
const typing = new Map();    // file -> the timer of its pending check while typing
function checkFile(file, announce, text) {
  workspace().check(file, (diags) => {
    const byFile = new Map([[path.resolve(file), []]]);
    for (const d of diags) {
      const f = path.resolve(d.file);
      if (!byFile.has(f)) byFile.set(f, []);
      const r = new vscode.Range(d.line, d.character, d.line, d.endCharacter);
      const item = new vscode.Diagnostic(r, d.message,
        d.severity === "error" ? vscode.DiagnosticSeverity.Error : vscode.DiagnosticSeverity.Warning);
      item.source = "grav";
      if (d.code) item.code = d.code;
      if (d.fix) fixes.set(item, d.fix);
      byFile.get(f).push(item);
    }
    for (const [f, list] of byFile) diagnostics.set(vscode.Uri.file(f), list);
    hintsChanged.fire();
    if (announce) {
      const errors = diags.filter((d) => d.severity === "error").length;
      vscode.window.setStatusBarMessage(errors ? `Grav: ${errors} error(s)` : "Grav: no errors", 4000);
    }
  }, text);
}

// ---- providers ------------------------------------------------------------
const providers = {
  definition: {
    provideDefinition(doc, p) { return workspace().definition(doc.fileName, pos(p)).map(toLocation); },
  },
  references: {
    provideReferences(doc, p) { return workspace().references(doc.fileName, pos(p), false).map(toLocation); },
  },
  rename: {
    prepareRename(doc, p) {
      const r = workspace().prepareRename(doc.fileName, pos(p));
      if (r.error) throw new Error(r.error);
      return { range: toRange(r.range), placeholder: r.placeholder };
    },
    provideRenameEdits(doc, p, newName) {
      if (!/^[A-Za-z_][A-Za-z0-9_]*$/.test(newName) || idx.KEYWORDS.includes(newName))
        throw new Error(`'${newName}' is not a name Grav allows.`);
      const edits = workspace().rename(doc.fileName, pos(p));
      if (edits.error) throw new Error(edits.error);
      const edit = new vscode.WorkspaceEdit();
      for (const r of edits) edit.replace(vscode.Uri.file(r.file), toRange(r.range), newName);
      return edit;
    },
  },
  highlights: {
    provideDocumentHighlights(doc, p) {
      return workspace().references(doc.fileName, pos(p), false)
        .filter((r) => path.resolve(r.file) === path.resolve(doc.fileName))
        .map((r) => new vscode.DocumentHighlight(toRange(r.range), vscode.DocumentHighlightKind.Text));
    },
  },
  // A lint's own fix, and a comment that allows the lint on its line.
  quickFixes: {
    provideCodeActions(doc, range, ctx) {
      const out = [];
      for (const d of ctx.diagnostics) {
        if (d.source !== "grav") continue;
        const fix = fixes.get(d);
        if (fix) {
          const a = new vscode.CodeAction("Fix: " + (d.message.split("\n")[1] || d.message.split("\n")[0]), vscode.CodeActionKind.QuickFix);
          a.edit = new vscode.WorkspaceEdit();
          a.edit.replace(doc.uri, toRange(fix.range), fix.newText);
          a.diagnostics = [d];
          a.isPreferred = true;
          out.push(a);
        }
        const allow = d.code && workspace().allowEdit(doc.fileName, d.range.start.line, String(d.code));
        if (allow) {
          const a = new vscode.CodeAction(`Allow ${d.code} on this line`, vscode.CodeActionKind.QuickFix);
          a.edit = new vscode.WorkspaceEdit();
          a.edit.replace(doc.uri, toRange(allow.range), allow.newText);
          a.diagnostics = [d];
          out.push(a);
        }
      }
      return out;
    },
  },
  organizeImports: {
    provideCodeActions(doc) {
      const e = workspace().organizeImports(doc.fileName);
      if (!e) return [];
      const action = new vscode.CodeAction("Organize imports", vscode.CodeActionKind.SourceOrganizeImports);
      action.edit = new vscode.WorkspaceEdit();
      action.edit.replace(doc.uri, toRange(e.range), e.newText);
      return [action];
    },
  },
  symbols: {
    provideDocumentSymbols(doc) {
      const conv = (n) => {
        const s = new vscode.DocumentSymbol(n.name, n.detail || "", SYMBOL_KIND(n.kind), toRange(n.range), toRange(n.selectionRange));
        s.children = (n.children || []).map(conv);
        return s;
      };
      return workspace().outline(doc.fileName).map(conv);
    },
  },
  workspaceSymbols: {
    provideWorkspaceSymbols(query) {
      return workspace().workspaceSymbols(query, true).map(({ file, sym }) =>
        new vscode.SymbolInformation(sym.name, SYMBOL_KIND(sym.kind), sym.container || sym.namespace || "",
          new vscode.Location(vscode.Uri.file(file), toRange(sym.range))));
    },
  },
  hover: {
    provideHover(doc, p) {
      const h = workspace().hover(doc.fileName, pos(p));
      return h ? new vscode.Hover(new vscode.MarkdownString(h.markdown), toRange(h.range)) : null;
    },
  },
  completion: {
    provideCompletionItems(doc, p) {
      return workspace().completion(doc.fileName, pos(p)).map((c) => {
        const item = new vscode.CompletionItem(c.label, COMPLETION_KIND(c.kind));
        item.detail = c.detail;
        if (c.documentation) item.documentation = new vscode.MarkdownString(c.documentation);
        if (c.insertText) item.insertText = c.snippet ? new vscode.SnippetString(c.insertText) : c.insertText;
        if (c.sortText) item.sortText = c.sortText;
        if (c.filterText) item.filterText = c.filterText;
        if (c.additionalTextEdits) item.additionalTextEdits = c.additionalTextEdits.map((e) => vscode.TextEdit.replace(toRange(e.range), e.newText));
        return item;
      });
    },
  },
  signature: {
    provideSignatureHelp(doc, p) {
      const sh = workspace().signature(doc.fileName, pos(p));
      if (!sh) return null;
      const help = new vscode.SignatureHelp();
      help.signatures = sh.signatures.map((s) => {
        const info = new vscode.SignatureInformation(s.label, s.documentation || undefined);
        info.parameters = s.parameters.map((x) => new vscode.ParameterInformation(x.label));
        return info;
      });
      help.activeSignature = sh.activeSignature || 0;
      help.activeParameter = sh.activeParameter;
      return help;
    },
  },
  inlayHints: {
    provideInlayHints(doc, range) {
      const parameterNames = vscode.workspace.getConfiguration("grav").get("inlayHints.parameterNames", true);
      return workspace().inlayHints(doc.fileName, range.start.line, range.end.line, { parameterNames }).map((h) => {
        const hint = new vscode.InlayHint(new vscode.Position(h.position.line, h.position.character), h.label,
          h.kind === 2 ? vscode.InlayHintKind.Parameter : vscode.InlayHintKind.Type);
        hint.paddingLeft = false;
        hint.paddingRight = h.kind === 2;
        return hint;
      });
    },
  },
  formatting: {
    provideDocumentFormattingEdits(doc) {
      const text = doc.getText();
      // (in the background, so the extension host isn't held up by a large file)
      return new Promise((resolve) => workspace().format(text, (out) => {
        if (out == null) {
          vscode.window.showWarningMessage(`Grav: formatting needs the compiler (${compilerPath()} fmt).`);
          return resolve([]);
        }
        if (out === text) return resolve([]);
        resolve([vscode.TextEdit.replace(new vscode.Range(0, 0, doc.lineCount, 0), out)]);
      }));
    },
  },
};

// ---- Apogee view templates ---------------------------------------------------
let tplDiagnostics = null;
const tplTyping = new Map();
const tplRange = (text, start, end) => toRange(tpl.range(text, start, end));
function checkTemplate(doc) {
  if (doc.languageId !== "grav-template") return;
  if (!vscode.workspace.getConfiguration("grav").get("templates.check", true)) { tplDiagnostics.delete(doc.uri); return; }
  const text = doc.getText();
  tplDiagnostics.set(doc.uri, tpl.check(text).errors.map((e) => {
    const d = new vscode.Diagnostic(tplRange(text, e.start, e.end), e.message, vscode.DiagnosticSeverity.Error);
    d.source = "apogee-view";
    return d;
  }));
}
const templateProviders = {
  symbols: {
    provideDocumentSymbols(doc) {
      const text = doc.getText();
      return tpl.check(text).symbols.map((s) => {
        const r = tplRange(text, s.start, s.end);
        return new vscode.DocumentSymbol(s.name, s.detail, Math.max(0, s.kind - 1), r, r);   // (LSP kinds count from 1)
      });
    },
  },
  links: {
    provideDocumentLinks(doc) {
      const text = doc.getText();
      const out = [];
      for (const l of tpl.check(text).links) {
        const file = tpl.findView(doc.fileName, l.view);
        if (!file) continue;
        const link = new vscode.DocumentLink(tplRange(text, l.start, l.end), vscode.Uri.file(file));
        link.tooltip = "Open " + l.view;
        out.push(link);
      }
      return out;
    },
  },
  definition: {
    provideDefinition(doc, position) {
      const l = tpl.linkAt(doc.fileName, doc.getText(), doc.offsetAt(position));
      return l && l.file ? new vscode.Location(vscode.Uri.file(l.file), new vscode.Position(0, 0)) : null;
    },
  },
};

function activate(context) {
  diagnostics = vscode.languages.createDiagnosticCollection("grav");
  hintsChanged = new vscode.EventEmitter();
  providers.inlayHints.onDidChangeInlayHints = hintsChanged.event;
  const subs = context.subscriptions;
  tplDiagnostics = vscode.languages.createDiagnosticCollection("grav-template");
  subs.push(diagnostics, hintsChanged, tplDiagnostics);
  subs.push(
    vscode.languages.registerDocumentSymbolProvider(TPL, templateProviders.symbols),
    vscode.languages.registerDocumentLinkProvider(TPL, templateProviders.links),
    vscode.languages.registerDefinitionProvider(TPL, templateProviders.definition),
    vscode.workspace.onDidOpenTextDocument(checkTemplate),
    vscode.workspace.onDidSaveTextDocument(checkTemplate),
    vscode.workspace.onDidChangeTextDocument((e) => {
      if (e.document.languageId !== "grav-template") return;
      clearTimeout(tplTyping.get(e.document.uri.toString()));
      tplTyping.set(e.document.uri.toString(), setTimeout(() => { tplTyping.delete(e.document.uri.toString()); checkTemplate(e.document); }, 150));
    }),
    vscode.workspace.onDidCloseTextDocument((d) => { if (d.languageId === "grav-template") tplDiagnostics.delete(d.uri); }),
  );
  for (const d of vscode.workspace.textDocuments) checkTemplate(d);
  for (const [name, fn] of Object.entries(COMMANDS)) subs.push(vscode.commands.registerCommand(name, fn));
  subs.push(
    vscode.languages.registerDefinitionProvider(SEL, providers.definition),
    vscode.languages.registerReferenceProvider(SEL, providers.references),
    vscode.languages.registerRenameProvider(SEL, providers.rename),
    vscode.languages.registerDocumentHighlightProvider(SEL, providers.highlights),
    vscode.languages.registerCodeActionsProvider(SEL, providers.quickFixes,
      { providedCodeActionKinds: [vscode.CodeActionKind.QuickFix] }),
    vscode.languages.registerCodeActionsProvider(SEL, providers.organizeImports,
      { providedCodeActionKinds: [vscode.CodeActionKind.SourceOrganizeImports] }),
    vscode.languages.registerDocumentSymbolProvider(SEL, providers.symbols),
    vscode.languages.registerWorkspaceSymbolProvider(providers.workspaceSymbols),
    vscode.languages.registerHoverProvider(SEL, providers.hover),
    vscode.languages.registerCompletionItemProvider(SEL, providers.completion, ".", "\"", "/"),
    vscode.languages.registerSignatureHelpProvider(SEL, providers.signature, "(", ","),
    vscode.languages.registerDocumentFormattingEditProvider(SEL, providers.formatting),
    vscode.languages.registerInlayHintsProvider(SEL, providers.inlayHints),
    vscode.workspace.onDidOpenTextDocument((d) => {
      if (d.languageId !== "grav") return;
      workspace().setDoc(d.fileName, d.getText());
      if (vscode.workspace.getConfiguration("grav").get("checkOnSave", true)) checkFile(d.fileName, false);
    }),
    vscode.workspace.onDidChangeTextDocument((e) => {
      if (e.document.languageId !== "grav") return;
      workspace().setDoc(e.document.fileName, e.document.getText());
      // while typing: a check of the unsaved text once the keys stop for a moment
      const cfg = vscode.workspace.getConfiguration("grav");
      if (!cfg.get("checkWhileTyping", true) || e.contentChanges.length === 0) return;
      const file = e.document.fileName;
      clearTimeout(typing.get(file));
      typing.set(file, setTimeout(() => { typing.delete(file); checkFile(file, false, e.document.getText()); },
        Math.max(0, cfg.get("checkDelay", 400))));
    }),
    vscode.workspace.onDidSaveTextDocument((d) => {
      if (d.languageId === "grav" && vscode.workspace.getConfiguration("grav").get("checkOnSave", true)) checkFile(d.fileName, false);
    }),
    vscode.workspace.onDidCloseTextDocument((d) => { if (d.languageId === "grav") workspace().closeDoc(d.fileName); }),
    vscode.workspace.onDidChangeConfiguration((e) => {
      if (!e.affectsConfiguration("grav")) return;
      ws = null;
      for (const d of vscode.workspace.textDocuments) checkTemplate(d);
    }),
  );
  for (const d of vscode.workspace.textDocuments) if (d.languageId === "grav") checkFile(d.fileName, false);
}

function deactivate() {}

module.exports = { activate, deactivate };
