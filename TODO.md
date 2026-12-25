# Project to-do

Tracks work outside the performance effort (that lives in
[`PERFORMANCE_ROADMAP.md`](PERFORMANCE_ROADMAP.md), which is strictly
behaviour-preserving and changes no syntax). This file collects editor/tooling
work and candidate syntax changes.

## Editor & tooling

Current state: VS Code extension (`grav-lang` v1.18.0), JetBrains plugin,
Neovim config, and a shared LSP server (`editors/lsp/server.js`) that already
provides hover, completion, go-to-definition, references, rename, formatting,
signature help, document/workspace symbols, selection range, document
highlight, code actions, semantic/inlay hints, and diagnostics.

- [ ] **Add Zed support** — a Zed extension (`extension.toml`) wiring the Grav
      LSP and reusing the existing tree-sitter grammar in `editors/grammar/`.
- [ ] **Add Helix support** — `languages.toml` fragment pointing at the LSP and
      the tree-sitter grammar, plus install docs.
- [ ] **Add Emacs support** — a `grav-mode` (derived major mode) with
      `eglot`/`lsp-mode` registration for the LSP.
- [ ] **Add Sublime Text support** — a `.sublime-syntax` and an `LSP-grav`
      client config.
- [ ] **LSP: folding ranges** — `foldingRangeProvider` (blocks, functions,
      classes, comments). Currently absent.
- [ ] **LSP: code lens** — run/test/reference lenses above functions and tests.
      Currently absent.
- [ ] **LSP: call hierarchy & type hierarchy** — `callHierarchyProvider` and
      `typeHierarchyProvider`. Currently absent.
- [ ] **Keep the three highlight grammars in sync** — `editors/vscode/syntaxes/`,
      `editors/jetbrains/textmate/`, and `editors/nvim/syntax/grav.vim` are
      maintained separately; drive them from one source (or extend
      `tests/grammar.sh` to diff them) so new keywords land everywhere at once.
- [ ] **VS Code snippets** — the extension contributes no `snippets`; add common
      ones (class, fn, match, async, test).
- [ ] **Publishing** — publish the VS Code extension to the Marketplace *and*
      Open VSX (so Cursor/VSCodium/Zed can install it), the JetBrains plugin to
      the JetBrains Marketplace, and a Neovim plugin spec (e.g. lazy.nvim).
- [ ] **Editor docs** — expand `docs/tools/editors.md` as each editor lands.

## Syntax (candidates / proposals)

The core syntax is stable and treated as such; everything here is a **proposal
that needs a design decision before any work**, and each must be checked against
the current grammar (`docs/reference/syntax.md`) so we don't re-add something
that already exists. Already present and *not* to be re-proposed: `match`,
default parameter values, named arguments, `async`/`await`, `defer`, operator
overloading, `weak`, traits, generics, tuples, raw strings.

- [ ] **Document existing-but-undocumented syntax** (doc-only, do first) —
      `yield` and spread syntax appear in the grammar/learn guides but are
      missing from `docs/reference/syntax.md`; add them so the reference matches
      the implementation.
- [ ] **Pipeline operator `|>`** (proposal) — `x |> f |> g` for left-to-right
      call chaining. Needs precedence/placeholder design.
- [x] **Multiline / block string literals** — present: `"""…"""` (shared
      indentation removed) and raw `r"""…"""`, in `docs/reference/syntax.md`.
- [ ] **`match` ergonomics** (proposal) — guard clauses are present, and a
      `match` on an enum that misses a case is an error; confirm binding patterns
      and fill any gaps.
- [ ] **Destructuring in more positions** (proposal) — audit where tuple/struct
      destructuring is allowed (`let`, params, `for`, `match`) and close gaps.

> For any syntax change: it must not break existing programs, the three
> highlight grammars and the LSP must be updated together, and the docs plus the
> doc-snippet test corpus must be extended to cover it.
