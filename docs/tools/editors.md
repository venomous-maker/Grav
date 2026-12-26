# Editors

Grav has editor support for VS Code, Neovim and JetBrains IDEs (CLion, IntelliJ
and the rest). All of them use one index and language server written without
dependencies, so they offer the same features.

## Features

- **Highlighting** of the whole language: declarations, generics, function types,
  every import form, `use`, namespaces, `test` blocks, number literals, string
  interpolation and format specs, raw and multi-line strings, character literals,
  `T?` and `x!`, labels, named arguments, and inline C with the C grammar; casts
  (`x as Array<int>`), lambdas and their parameters, enum variants, fields,
  decorators with named arguments, `NaN`/`Infinity`, and built-ins such as
  `reflect`, `sizeof(int)` and `long(x)`. VS Code, JetBrains and Neovim color the
  same constructs alike (`tests/grammar.sh` checks it).
- **Go to definition**, following imports into the standard library, project
  paths and the `grav.toml` dependencies of the open file's project: git packages
  from the cache at their `grav.lock` commit, local `{ path = ... }` ones in their
  folder. On an import string, it opens the module. A name declared in more
  than one place goes where the compiler resolves it: the file's own and its
  `use`d namespaces first, the standard library's last.
- **Hover**: a declaration's signature, its doc comment (the `//` lines above it),
  and where it lives; for a keyword, type or built-in function, what it means and
  an example. On a local variable, its type, even where none is written:
  `let xs: Array<int>`, a `for (row in rows)` loop variable (`row: Row`), a
  `catch (e: IoError)` variable, a lambda parameter, a `case Some(x):` binding.
- **Inlay hints** show the parameter's name before each literal argument
  (`area(width: 3, height: 4)`; off with `grav.inlayHints.parameterNames`), and
  the types after each binding that does not write one
  (`let names = new Array<string>()` shows `names: Array<string>`). The types
  come from the compiler (`grav check --types`, run on open and save) and are
  printed the way they are written in Grav: `HashMap<string, any>`,
  `fn(int) -> string`, `long?`, `int[3]`. Before the first check, and for code
  the compiler cannot check, they are read from the source where it shows them.
- **Completion** of members (from the variable's type, including loop and
  lambda variables, with a generic class's type bound: `Array<int>.get()` is an
  `int`, an Orbit `User.where(...)` a `Query<User>`), static members, namespace
  members, import paths, keywords and built-ins, plus snippets for common
  constructs (`fn`, `class`, `match`, `test`, `ifnull`, ...). Also:
  - after `reflect(User).` the `ClassInfo` members (and `FieldInfo`,
    `MethodInfo` through them: `info.fields()[0].`);
  - after `super.` the base class's fields, methods and statics;
  - after `x as ` the types the value converts to (numeric casts, `"42" as int`,
    `d as Decimal` through `Decimal.from`, a class's `toFloat()`, base classes);
  - after `@` the decorators the project uses; hovering one explains how to read
    it through reflection.
  - a class's properties (`get name() -> T` / `set name(v: T)`) as one member
    each, with its type (and "read-only" without a setter); `obj.name` has
    that type in hovers, inlay hints and further completion, and hovering
    `get` or `set` explains the accessor. The `prop` snippet writes a pair.
- **Methods on built-in values** ([std/types](../std/types/integer.md)): after
  `n.`, `port.`, `"text".`, `maybe.` or `x.`, completion lists the std/types
  methods the value takes (`n.toHex()` is `Integer.toHex(n)`), without the value's
  own parameter and with their doc comments; a class instance also gets
  `Object`'s for names it lacks (`u.toMap()`). Hover, signature help and go to
  definition work on these calls, and the types of their results, of conversion
  casts (`d as Decimal`, `"42" as int`) and of method values (`Integer.compare`:
  `fn(int, int) -> int`) show in hovers and inlay hints.
- **Signature help** inside calls, opening on the overload that takes the
  arguments written so far.
- **Outline** and workspace symbols (including the standard library).
- **Find references and rename** by declaration: a local is renamed only in its
  function, a field or method only on its class (and where the receiver's type
  is known to be it), across files and local packages. Names from the standard
  library and installed packages are not renamed. **Highlights** mark a name's
  uses in the file (in a very large one, those found within 1.5 s), and **Organize Imports** sorts the imports (the standard
  library, then packages, then relative paths) and removes duplicates.
- **Diagnostics while you type**: the unsaved text is checked (`grav check
  --json --stdin-for FILE`, its imports read from disk) a moment after you stop
  typing (`grav.checkDelay`, 400 ms; off with `grav.checkWhileTyping`), and on
  open and save. Lints are included (`ambiguous-use`, `explicit-imports`,
  `len-zero` and the rest, with their suggestions); they show once the file has
  no errors.
- **Quick fixes** (the light bulb, `Ctrl+.`): a lint that has a fix applies it
  (`xs.size() == 0` to `xs.isEmpty()`, a whole import list for
  `explicit-imports`, removing an unused import), and every lint offers
  "Allow it on this line" (`// allow(name)`).
- **Auto-import**: completion offers names that are not imported yet: a
  standard-library module's (`HttpServer` adds `import "std/net"`), a `grav.toml`
  dependency's (`import "geo"`) and the project's own files' (`util.twice`, adding
  `import "util.grav"`). Picking one writes the import below the others. In a
  file with a selective import (`import { A } from "x"`), the names it does not
  list are left out.
  (A compiler older than `--types` still gives diagnostics, without the
  compiler's types.)
- **Formatting** with `grav fmt`: indentation, spacing, and lines over 100
  columns broken, call chains one link per line (see
  [Formatting and line length](formatting.md)).

## Apogee view templates

[apogee-view](https://github.com/venomous-maker/apogee-view) templates
(`resources/views/users/show.tpl.html`) are HTML with `{{ }}`, `{!! !!}`,
`{{-- --}}`, `@directives` and `<x-components>`. VS Code, Neovim and the
JetBrains plugin give them:

- **Highlighting** of the template's syntax over HTML's own, inside tags,
  attribute values, `<script>` and `<style>` too. It follows apogee-view's parser:
  only its directives count, so CSS's `@media` and Alpine's `@click` stay as they
  are; after a letter, digit or `.` only the closing ones do, so
  `me@example.com` stays text; and `@@`, `@{{` and `@verbatim` are escapes.
- **The errors rendering would stop at,** as you type, on the line that causes
  them: an unclosed `{{`, `{!!` or `{{--`, a block without its `@end…` (naming
  the `@if` that is still open when an outer `@endsection` comes first), a stray
  `@endif`, `@foreach` without `as`, a component closed by another, and every
  expression that would not parse (`{{ user. }}`, `{{ x | }}`, `:count="n +"`).
  The checker (`editors/lsp/grav-template.js`) follows apogee-view's tokenizer,
  block parser and expression parser.
- **Go to the views a template names:** `@extends`, `@include` and its variants,
  `@each` and `<x-alert>` (`components/alert.tpl.html`) open with go to
  definition, or with a click in VS Code. A view is looked up under the folders
  above the template, and their `resources/views` and `views`.
- **An outline:** the layout extended, sections, stacks, pushes and components.
- **Comments** (`{{-- --}}`), and folding and indentation by block (VS Code).

## VS Code

Install the extension from `editors/vscode/` (it is packaged as a `.vsix`):

```bash
code --install-extension editors/vscode/grav-lang-1.20.0.vsix
```

Commands (Ctrl+Shift+P, then "Grav"): Run (Ctrl+Alt+R), Build, Run Tests
(Ctrl+Alt+T), Check, Format, Show Generated C, Run/Test Project, New Project, Add
Package, Install Packages. Settings: `grav.compilerPath` (user settings only: a
workspace cannot set it), `grav.checkOnSave`,
`grav.checkWhileTyping`, `grav.checkDelay`, `grav.inlayHints.parameterNames`,
`grav.templates.check` (check templates as you type). Emmet works in templates.
Other LSP clients pass `checkWhileTyping` and `checkDelay` as initialisation
options.

## Neovim

Add `editors/nvim` to the runtime path. `.grav` files get highlighting,
indentation and the language server automatically (Node.js must be on `PATH`).
`*.tpl.html` files are `gravtemplate`: HTML's highlighting and indentation with
the template's on top, and the same server, so `gd` goes to a named view and
`gO` lists the outline.
Inlay hints are on in Neovim 0.10 and later; set `vim.g.grav_inlay_hints = false`
to turn them off, or toggle them with `vim.lsp.inlay_hint.enable(false)`.
The server is the one the plugin carries, never a file of the opened project; to
use another, set `g:grav_lsp_server` in your configuration or `$GRAV_LSP_SERVER`.
See [`editors/nvim/README.md`](../../editors/nvim/README.md).

## JetBrains IDEs

`editors/jetbrains/` builds a plugin that adds the TextMate grammar and starts
the language server through the IDE's LSP support (available in the paid IDEs),
for `.grav` files and Apogee view templates. The TextMate bundle in
`editors/jetbrains/textmate/` also colors templates. It runs only the server it
carries, or the one `GRAV_LSP_SERVER` names in the IDE's environment, never a file of
the opened project.
See [`editors/jetbrains/README.md`](../../editors/jetbrains/README.md).

## Other editors

Any editor with LSP support can run the server directly; it speaks LSP over
standard input and output:

```bash
node editors/lsp/server.js
```

The compiler is found through the `GRAV_COMPILER` environment variable or the
`compilerPath` initialisation option (default: `grav`). It also answers for
Apogee view templates (`*.tpl.html`): diagnostics, document symbols, document
links and go to definition. The TextMate grammars in `editors/vscode/syntaxes/`
(`grav.tmLanguage.json`, and `grav-template.tmLanguage.json` with the scope
`text.html.grav-template`) work in editors that read TextMate grammars.

## Writing documentation comments

Editors show the `//` comment lines directly above a declaration when you hover
over it, or a comment at the end of the declaration's own line:

```grav
import "std"

// The price after tax, rounded to cents.
fn withTax(price: float) -> float {
    return Math.roundTo(price * 1.16, 2)
}

let retries: int = 3      // how many times to try before giving up

fn main() {
    print(retries)
}
```
