# Formatting and line length

`grav fmt` lays out Grav code one way, so a diff shows what changed rather than
how someone likes their spaces. It changes only whitespace, line breaks and
some `;`s: never a name, a string, a comment or a bracket. It checks that on
every file: it lexes its result again, and if any other token differs (a bug in
`grav fmt`), it leaves the file as it is and says so, exiting with 2. Formatting its
result again changes nothing.

```text
grav fmt                     every .grav file of the project
grav fmt src/app.grav lib/   these files and folders
grav fmt --check             lists unformatted files, exits with 1 (for CI)
grav fmt --width 120         breaks lines past 120 columns (0: never)
grav fmt -                   formats standard input to standard output
```

In a folder, it formats the `.grav` files and never follows a symbolic link: in
a tree someone else made (a clone, an archive), `x.grav` may be a link to
`~/.bashrc`. A link named on the command line is refused; give the file it points
to. A file is written as a new file renamed into place, with the old one's
permission bits, so nothing is written through a hard link either. Its time grows
in step with the file's size, whatever the nesting (a megabyte of `f(f(f(...)))`
takes some seconds), and indentation stops growing past 64 levels.

Editors format through it too: VS Code's *Format Document*, and Neovim's
`vim.lsp.buf.format()` and JetBrains' *Reformat Code* through the Grav language
server, all run `grav fmt -`, in the background: the editor and the server's other
answers don't wait for it.

## Within a line

- One space around binary operators, `=`, `->`, `=>` and `??`, after `,` and
  `:`, between `if`/`for`/`while`/`match`/`catch` and their `(`, and inside a
  `{ ... }` kept on one line.
- No space inside `( )` and `[ ]`, around `.`, `?.`, `..` and `::`, before a
  call's `(` or an index's `[`, or after a prefix operator (`-x`, `!ok`), unless
  the two would read as another token: `- -x` (two negations) keeps its space,
  since `--x` is a decrement.
- Kept as written: type arguments (`Array<Map<string, int>>`), an operator
  method's name (`operator[]=`), the spacing inside map literals, and gaps of two
  spaces or more (lining things up on purpose).

## Blocks

A `{ a; b }` written on one line becomes one statement per line. A declared
function's body on one line, `fn f() -> int { return 1 }`, becomes a block. An
empty `{}`, a lambda's body and an `if`'s `{ return x }` stay on their line.

## Indentation

Four spaces per level. A line that continues the one before it goes one level
further in:

| The line before ends with, or this line starts with | Example |
|---|---|
| an operator at the end: `+`, `&&`, `==`, `??`, `=` ... | `let total = price +` |
| a `.` at the start: the next call of a chain | `    .setAmount(100)` |
| a `?` or `:` at the start: the parts of a `?:` | `    ? "big"` |
| an open bracket | `assertEq(` |

Two refinements keep the structure visible:

- **A chain's links** go one level in from the line the chain starts on, even
  when that line is itself a continuation (an argument on a line of its own),
  and their arguments one level further:

  ```grav
  Reports.add(declarations,
      Report.of(key: "sales-by-day", portal: "vendor", title: "Sales by day")
          .about("Orders and goods sold each day.")
          .money("sales", "Goods sold"))
  ```

  A link's arguments wrapped over several lines don't move the next link: it lines
  up with the others, not with the last line of those arguments.

- **A wrapped condition** of an `if`, `while`, `for`, `switch` or `match` goes
  two levels in, so its last line cannot be mistaken for the body's first:

  ```grav
  if (request.isAuthenticated() && request.user().hasRole("admin") ||
          request.header("X-Debug-Token") == debugToken) {
      return allow()
  }
  ```

A continuation line you set further in, lined up under an open bracket, stays
where you put it, as long as `grav fmt` keeps that line break (see
[Code wrapped before](#code-wrapped-before)).

## Line length

Lines longer than 100 columns (`--width N` to change) are broken. A break can
only go where the statement carries on to the next line: after an operator,
before a chain's `.` or a `?:`'s `?` and `:`, or inside brackets. So `grav fmt`
never needs to add brackets. It picks the place that keeps the most structure on
one line, in this order:

1. **Statements written on one line**, `a; b`, go on lines of their own.
2. **A block written on the line**, `if (c) { ... }`, `try { ... }`, a lambda's
   body, is opened out after its `{`.
3. **The outermost bracket depth** that has a place, and there:
   - **inside brackets, after a `,`**: arguments, list and map items (also on a
     line that is itself inside an earlier line's bracket);
   - **the loosest operator**: a `?:` (before its `?` and its `:`), then `??`,
     `||`, `&&`, `|`, `^`, `==` `!=` `<=` `>=`, `+` `-`, `/` `%`. Breaking at
     the loosest one keeps each line a whole sub-expression:
     `a && b || c && d` breaks at the `||`, never inside an `a && b`. An
     operator break that would leave the first part too long, or only a scrap
     such as `0) {` on the next line, gives way to a chain or a map literal
     further in;
   - **a call chain**, before the `.` of each call after the first, all of them
     at once, so each link has a line:

     ```grav
     let m: Mpesa = new Mpesa(consumerKey: "key", consumerSecret: "secret")
         .setStoreFile("tests/tokens/")
         .clearTokenCache()
         .setBusinessCode("174379")
     ```

     The first call stays with its receiver (`m.stk()`, `users.filter(...)`),
     and a chain that fits on its line is left alone;
   - **a map literal**, opened out with an entry per line and its `}` on a line
     of its own:

     ```grav
     KpiTarget.create({
         "kpi": k as any,
         "month": DateTime.now().format("%Y-%m"),
         "target": aims.get(k)
     })
     ```
4. **After an opening bracket**, when nothing inside fits, unless the first
   argument could not fit on the next line either: breaking there would only move
   the overflow down a line. Never between a `(` and the `[` or map literal it
   holds: `create({` opens out the literal instead.

Of several places of one kind, the last that keeps the first part within the
width wins. Each new line is checked again, so a long argument that is itself a
chain gets its own breaks. `*` and `&` are not break points: at a line's end
they would read as a pointer type (`int*`); nor are `<` and `>`, which type
arguments share.

### Code wrapped before

Code wrapped earlier, by hand, by an older `grav fmt`, or by an edit that made a
line shorter, is laid out afresh. Before wrapping, `grav fmt` takes out the line
breaks that only wrap a statement:

- inside `( )`, `[ ]` and map literals;
- after an operator it breaks at (`+`, `&&`, `??`, ...);
- before a chain's `.`, and before a `?`, `:`, `&&`, `||` or `??` that carries the
  statement on.

The statement is then wrapped as if written on one line. Breaks don't pile up
into a staircase, and a statement that fits again goes back on one line. The
result is the same however the code was wrapped before.

These keep their lines:

- **A list or call set out open**, its closing `)` or `]` on a line of its own:
  the breaks after its commas stay, so a table keeps its rows. A map literal set
  out that way gets one entry per line.
- **A chain written one call per line**, each call after the first on its own line.
- **Comments, blank lines and preprocessor lines**, and the breaks next to them.
- **Statements**, and the lines of blocks and lambda bodies.

```grav
let rows = [
    "html", "text/html",
    "css", "text/css",
]
let m = Mpesa.collect()
    .setAmount(100)
    .push()
```

### What is never broken

- **Strings**, interpolated ones included: breaking one would change the program.
  A line holding a 120-character string stays long.
- Type arguments (`Result.Err::<int, string>`), imports and `use`, inline C,
  and preprocessor lines.
- **A line ending in a comment**: the comment is about that line (a doc, an
  `// allow(...)` for a lint, why a `catch` is empty), and a break would part
  them.

When a line stays long, the fix is yours to make, and `grav fmt` keeps it:

```grav
// a long message: split the string, or keep text in a """ block
let help = "usage: tool [--verbose] [--width N] " +
    "[--check] files..."
// a long comment at a line's end: put it on the line above
// (the timeout counts from the first byte, not the connection)
client.setTimeoutMs(30000)
// many arguments: name the parts
let range = DateRange.of(start, end)
report.render(range, Format.compact, locale)
```

## Writing code that formats well

- **Chain on one value.** Builders and fluent APIs read best one link per line,
  which `grav fmt` does for you once the line is long.
- **Name intermediate values** rather than nesting calls three deep: a name says
  what the value is, and each line stays short.
- **Put the operator at the end of the line** when you break by hand: `a +` then
  `b`, not `a` then `+ b`. A line starting with `+`, `-` or `*` may read as a new
  statement. (A `.`, `?` or `:` at the start is fine: nothing else starts with
  them.)
- **Keep comments on their own line** above the code, so the line they describe
  can still be broken.

## In CI

```bash
grav fmt --check
```

It prints each file that would change and exits with 1, changing nothing. Run
`grav fmt` and commit the result to fix them.

See also: [`grav lint`](../reference/cli.md#warnings-and-lints) for the
warnings and fixes that go beyond layout, and
[the command reference](../reference/cli.md#fmt).
