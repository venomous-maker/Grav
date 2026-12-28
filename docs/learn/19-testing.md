# 19. Testing

A test is a small program that checks that another piece of code does what it
should. Tests catch mistakes when you write code, and much more importantly, when
you change it months later. Grav has testing built in: no framework to install.

In this chapter you will learn:

- how to write `test` blocks with `assert` and `assertEq`,
- how to run them with `grav test`, and run just some of them,
- what happens when a test fails, throws or panics,
- how to write tests that are worth having.

## Writing tests

A `test "name" { ... }` block at the top level of a file is a test. It can sit
right next to the code it checks:

```grav
import "std"

fn slugify(s: string) -> string {
    return Str.join(Str.split(Str.lower(Str.trim(s)), " "), "-")
}

fn main() {
    print(slugify("  Hello Grav World "))
}

test "lower-cases and joins words" {
    assertEq(slugify("Hello World"), "hello-world")
}

test "trims the ends" {
    assertEq(slugify("  padded  "), "padded")
}

test "assert with a message" {
    let xs = new Array<int>()
    xs.push(1)
    assert(xs.size() == 1, "push adds one element")
}
```

Output:

```text
hello-grav-world
```

Building or running the file normally (`grav run`, `grav build`) leaves the
tests out completely. `grav test` does the opposite: it compiles the tests and
whatever they use, and runs each one:

```bash
grav test slug.grav
```

```text
running 3 tests
  ok    lower-cases and joins words
  ok    trims the ends
  ok    assert with a message
result: 3 passed, 0 failed
```

## Assertions

| Assertion | Fails when |
|-----------|------------|
| `assert(condition)` | `condition` is false |
| `assert(condition, "message")` | the same, and shows the message |
| `assertEq(actual, expected)` | the values differ (compared with `==`) |
| `assertEq(actual, expected, "message")` | the same, with a message |

`assertEq` shows both values when it fails, which usually tells you what went
wrong without any debugging:

```text
  FAIL  totals
        invoice total: expected 120 but got 110 (shop.grav:42)
```

Put the value you computed first and the value you expect second. Strings,
structs and arrays are compared by value.

## When a test fails

A test fails when an assertion fails, when it calls `panic`, or when an exception
escapes from it. Each failure is reported with its message and location, and the
runner goes on with the next test, so one broken test does not hide the others:

```text
  FAIL  checks out a cart
        uncaught exception: StateError: cart is empty
```

`grav test` exits with status 1 when any test failed, and 0 when all passed, so
it can be used as is in continuous integration.

To check that code *does* throw, catch the exception in the test:

```grav
import "std"

fn withdraw(balance: int, amount: int) -> int {
    if (amount > balance) { throw new ValueError("insufficient funds") }
    return balance - amount
}

test "refuses to overdraw" {
    let msg = ""
    try {
        withdraw(10, 50)
    } catch (e: ValueError) {
        msg = e.message()
    }
    assertEq(msg, "insufficient funds")
}

fn main() {
    print(withdraw(100, 30))
}
```

Output:

```text
70
```

## Running some of the tests

`--filter` runs only the tests whose name contains the given text:

```bash
grav test shop.grav --filter totals
```

In a project with a `grav.toml`, plain `grav test` tests the project's `main`
file and everything it imports. Test files can also live in a `tests/` folder and
import the code they test.

Tests run one after another on the main thread. A test may start `async` tasks
and `await` them.

## Testing in other builds

`grav test` builds with `-Og`: quick to compile, with stack traces. A bug can
hide in that build and show in another, so run the same tests in these too:

```bash
grav test shop.grav              # the everyday build
grav test shop.grav -O2          # optimized, as `grav build` makes programs
grav test shop.grav --sanitize   # AddressSanitizer and UBSan
grav test shop.grav --race       # ThreadSanitizer
grav test shop.grav --quick      # compiled by TinyCC (if installed)
```

| Build | Finds | Cost |
|-------|-------|------|
| `-O2` | code that relies on something C leaves undefined, which the optimizer then breaks: an uninitialized value, an overflow of a signed number in inline C | builds slower |
| `--sanitize` | memory errors: reading or writing past an array or a buffer, use after free, undefined behaviour such as a misaligned pointer, mostly in inline C | runs 2 to 3 times slower and uses more memory |
| `--race` | data races: two threads touching the same variable at once, one of them writing, without a lock | runs 5 to 15 times slower; only programs with threads or `async` need it |
| `--quick` | inline C that only GCC or Clang accepts (a builtin, `__int128`), and a program's TinyCC build behaving like its `cc` one | about a second of C compiling, an unoptimized binary |

A test that passes in every build is worth much more than one that passes in
one. A problem found under `--sanitize` or `--race` prints a report with the
stack of each access involved, even when every `assert` held and the result
line says the tests passed: read the output, not only the last line. (Leaks are
not reported: memory still held at exit is left to the system.)

Two things to know:

- **Timing changes.** The sanitized builds are slower, so a test with a time
  limit (`assert(ms < 50)`) may fail there for no real reason. Give such
  limits room, or leave them to `-O2`.
- **Some reports are not yours.** A race report from inside a C library (such
  as OpenSSL tidying up its threads at exit) can appear in a program that is
  correct. Check whether a program using only the standard library gives the
  same report before you change your own code.

## Benchmarks

A `bench` block times a piece of code. `grav bench file.grav` builds the file
with optimization (`-O2`) and runs each bench: once to warm up, then in batches
sized to take about 50 ms, five times over. It reports the median time per run,
the fastest, and runs per second. `grav test` skips bench blocks and `grav bench`
skips tests, so both can live in one file, and `--filter` picks benches by name.

```grav
// file: bench_example.grav
import "std"

class Data { static words: Array<string> = Str.split(Str.repeat("alpha beta gamma ", 200), " ") }

bench "join 600 words" { Str.join(Data.words, ",") }
bench "join with a StringBuilder" {
    let b = new StringBuilder()
    for (w in Data.words) { b.append(w).append(",") }
}
```

```text
$ grav bench bench_example.grav
running 2 benches
  join 600 words                                8.21 us/op  (fastest 8.02 us, 121803 ops/s, 6089 runs per sample)
  join with a StringBuilder                     11.40 us/op  (fastest 11.1 us, 87719 ops/s, 4386 runs per sample)
```

Keep a bench to one operation, and keep its setup out: put shared data in a
class's statics, as `Data.words` is here, so the bench times the work and not
the preparation.

## Writing good tests

- **Test behaviour, not implementation.** Check what a function returns or
  changes, not how it does it, so tests survive refactoring.
- **One idea per test**, with a name that says what should happen:
  `"refuses to overdraw"` tells you what broke when it fails.
- **Cover the edges:** empty input, one element, the largest value, invalid
  input. Bugs live at boundaries.
- **Keep tests fast and independent.** A test should not depend on another
  test having run first, or on files left over from a previous run.
- **When you fix a bug, add a test** that would have caught it.

## Summary

- `test "name" { ... }` declares a test; normal builds ignore tests.
- `assert(cond[, msg])` and `assertEq(actual, expected[, msg])` check results.
- `grav test file.grav [--filter text]` runs them; failures, exceptions and panics
  are reported per test, and the exit status tells CI the outcome.
- Run the same tests with `-O2`, `--sanitize`, `--race` (programs with threads)
  and `--quick`: each build finds bugs the others miss.

## Exercises

1. Write `fn isPalindrome(s: string) -> bool` and tests for `""`, `"a"`,
   `"abba"`, `"abc"` and `"Abba"` (decide what that last one should be first).
2. Write a test that checks that `Array.pop()` on an empty array throws a
   `StateError`.
3. Take a function from an earlier exercise and write tests for its edge cases.
   Did you find a bug?
4. Write a failing test on purpose and read the report. Then run with
   `--filter` so that only the passing tests run.

Next: [How Grav compiles →](20-how-it-compiles.md)
