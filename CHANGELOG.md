# Changelog

Every release of the Grav compiler and its standard library. Versions follow
[semantic versioning](https://semver.org/): a minor release adds language
features or library APIs, a patch release fixes bugs, and a major release may
break working programs. Each release is a `vX.Y.Z` tag with a GitHub release
carrying its section of this file.

Packages state the compiler versions they need in `grav.toml`
(`grav = ">=1.7.0"`); see [Installing Grav](docs/tools/install.md) and
[Releasing](docs/tools/releasing.md).

## Unreleased

## 1.25.1 (2026-12-29)

### Changed

- `grav fmt` lays out wrapped code afresh. It takes out the line breaks that only wrap
  a statement (inside brackets, after an operator, before a chain's `.` or a `?:`) and
  wraps it again. Code wrapped by hand or by an older `grav fmt` no longer piles up
  into staircases, and the result is the same however it was wrapped before. A list
  or call whose closing bracket is on a line of its own, a chain written one call per
  line, comments and blank lines keep their lines. See
  [Formatting](docs/tools/formatting.md#code-wrapped-before).
- `grav fmt` breaks long lines in better places:
  - a long map literal gets one entry per line;
  - nothing breaks between a `(` and the `[` or map literal it holds;
  - commas inside a bracket opened on an earlier line are break points too;
  - an operator break that leaves the line too long, or a scrap like `0) {`, gives
    way to a chain or a map literal.

- `grav fmt` is faster: 8% fewer instructions than 1.25.0's on a formatted file
  (`lib/net/http.grav`), 23% fewer on one that needs formatting, 40% fewer on deeply
  nested code. Its tokens are views into the source, not copies. Keywords and operators
  are compared by length and bytes, with no `strlen` or tree lookup. Standard input is
  read in blocks, not a byte at a time. A wrap round that would only meet long lines
  with no place to break is skipped. Its output is unchanged.

### Fixed

- `grav fmt` spaced the type arguments of an extension method on a generic receiver
  as comparisons: `fn Array<T>.groupBy<T, K>(key: ...)` became `groupBy<T, K > (key:`,
  and the code after it went wrong too.
- `grav fmt` indented a chain's next `.` line from the last line of the previous
  link's wrapped arguments. Each step of a long chain went further right.

## 1.25.0 (2026-12-29)

### Added

- **An overload for one value beside one for many.** `fn del(key: string)` and
  `fn del(...keys: string)` can stand side by side, as functions, methods and constructors,
  and so can `m(a, x: T = v)` and `m(a, ...xs: T)`. They were refused as duplicates. The one
  without the variadic parameter is called when both fit. Of two variadic ones, the one with
  more parameters of its own is.
- Arguments before a spread: `f(a, b, ...rest)` where `f` is `f(...xs)`. And a spread is
  converted as single arguments are: an `Array<string>` or `Array<int>` goes into
  `...args: any`, an `Array<Square>` into `...shapes: Shape`. The arguments are then copied for
  the call, on the stack up to 16 elements; a spread that needs neither is still read in place.
- `size()` and `isEmpty()` on a variadic parameter, as on an `Array`.
- An interface or trait can have several methods with one name, with or without bodies.
- Generic functions and methods can be overloaded: `names<T>(xs: Array<string>)` beside
  `names<T>(...xs: string)`. Only one of them was found.
- The lint `defer-on-throw`: a `defer` of an `unlock`, `release`, `close` or `stop` that an
  exception would skip, where something after it can throw.
- A warning when a lone `null` fits both a list and the variadic overload beside it (it is the
  list): `null as Array<any>` or `null as any` says which.
- A test program kept with `--emit bin` takes `--filter text` when run by itself.

- `CryptoKey.encrypt(data, padding)` and `decrypt(data, padding)`: RSA with OAEP (SHA-256 or
  SHA-1) or PKCS #1 v1.5, and `maxEncryptSize(padding)`. `CryptoKey.fromCertificate(pem)`, or
  its DER bytes: the public key of a certificate. See [Crypto](docs/std/data/crypto.md).

- `TcpStream.readByte()`: the next byte, or -1 at the end of input.

- `TcpStream.connect(host, port, timeoutMs, ctx)`: a timeout and a context together.

- `DateTime.tryParse(text, pattern)`: `null` instead of an exception for text that does not fit
  the pattern.

- `GravDynTable.start` (inline C): a function called once after a library loads, before any
  thread uses it, for libraries that want to be started. See
  [DynLib](docs/std/sys/dynlib.md).

- `Json.write(sb, value)` appends a string, number, boolean, `null` or `JsonValue` to a
  `StringBuilder` as JSON, with no string made on the way, and `JsonValue.writeTo(sb)` does it
  for a value. See [JSON](docs/std/data/json.md).
- `Decimal.tryFromFloat(x)`: as `fromFloat`, but `null` for NaN, an infinity, or a float of
  more than 38 digits.

### Changed

- With `f(x: int, y: int = 0)` and `f(x: int, ...ys: int)`, `f(1)` calls the first, with its
  default. It called the variadic one with nothing to collect.
- `setOf<int>()` says to write `setOf::<int>()`; the error was about a cast.
- A variable that is a fixed-length array (`let v = [1]`) given where an `Array` is wanted: the error says to give
  the variable the type.

- `FileLock.acquire` waits in the kernel instead of looking every 25 ms: one of those waiting
  has the lock as soon as it is let go. It is the same kind of lock as before, so programs built with
  earlier versions, and the `flock` command, still take turns with it. (Linux: the wait's end
  uses the signal `SIGRTMAX - 3`; elsewhere `SIGURG`.)

- Cancelling a `Context` interrupts `TcpStream.connect(host, port, ctx)` and an `HttpClient`
  request while they are still connecting or looking the name up, with a `CancelledError`.
  Only a deadline did, and it did not cover the lookup.

- Calls on a `readonly` field (`self.items.push(x)`), and the field passed to a call, no
  longer count a reference: half the instructions of a small call, and between threads that
  share the object over 20 times as fast. The count stays where something may take the value
  away during the call (see [Memory](docs/learn/15-memory.md#reference-counting)).
- `for ((k, v) in map)` is as fast as `map.forEach(...)`: about 3 times as fast as before for a
  `HashMap`, and 2.5 for a `Map`. The names a destructuring binds (`let (a, b) = pair` too)
  borrow what they read.
- The text of a float (`str`, `print`, interpolation, `StringBuilder.appendFloat`, JSON) is
  worked out in integers: 6 to 10 times as fast, with the same result for every value.
- `DateTime.tryParse` and `parse` without a zone are 5 times as fast, and `toString`, `iso`,
  `isoUtc`, `isoLocal`, `date` and `time` 4 to 7 times: the local zone's offset is remembered.
  `OS.setEnv("TZ", ...)` now takes effect at once; before, only what ran first counted.
- SHA-256, HMAC-SHA256 and PBKDF2 in `Hash` use the processor's SHA instructions on x86-64: 3
  times as fast for a short text, 6 for a long one. `Crypto.sha256` and `Crypto.hmac("sha256")`
  of up to 2 KB use them too: 2 to 3 times as fast.
- `Decimal.fromFloat` is 7 times as fast, and `Json.quote` 1.5 times for text with nothing to
  escape.
- `Array.distinct` takes time in proportion to the length for numbers, text, bool and enums (it
  compared every pair). Objects and `any`, whose `==` may be their own, are still compared so.

### Fixed

- Among overloads, a `[...]` literal was taken for any class with a method named `add` or `push`,
  so `Money.least([a, b])` found no overload when `Money` has `add`. Only a class a literal can
  build counts now, and `c ? [1] : [2]` works there too. When several overloads can take the
  literal, an `Array` goes before a class built from it (`sets([1, 2])` with `Array<int>` and
  `HashSet<int>`), then the elements decide; if two still fit, the call is reported as ambiguous.
- Among overloads, a list literal or a lambda chooses only between those that take the call's
  other arguments: `apply(fn(x) => x + 1, 1)` beside an overload for strings needs no type.
- A default value that is a list literal did not fit its own parameter once the method had
  overloads.
- A secondary base class with several methods of one name gave its subclass only the first.

- **An object could be freed twice** when the thread that made it and another one let go of
  its last two references within a few instructions of each other. A program with threads that
  hand objects around could crash or corrupt memory, rarely.

- `Tracer.setExporter` raced with the export thread, which could use an exporter that was
  being freed. It may be called at any time now, as may `setSampleRatio`.

- `HttpServer.port()` may be polled while another thread is in `listen()`: it was a data race.
  It is 0 again once the server has stopped (it was -1).

- `Process.signalReceived()` could lose a signal that came while it was being asked.

- `TcpStream.connect` with a timeout took a connection for made when a signal interrupted the
  wait for it; the next read or write then failed.

- Editors reported `@directive(...)` as not closed in an Apogee view when a string in its
  arguments held an escaped quote.

- The right side of an operator method (`a == self.b`) is held for the call, as its left side
  and other arguments are: the method could release it while using it.

## 1.24.0 (2026-12-29)

### Added

- **`DynLib`** (`std/sys`): C libraries loaded at run time. `DynLib.open(names...)` takes the
  first name that loads, `symbol(name)` finds a function, `available()` and `error()` say
  what is missing. For inline C, a `GravDynTable` fills a struct of function pointers in one
  call, once per process, with needed, renamed and optional symbols. The standard library's
  own bindings (OpenSSL, zlib, Brotli, zstd, libturbojpeg) use it. See
  [DynLib](docs/std/sys/dynlib.md).

- `Format.isFloat`, `isLong`, `isUInt`, `isByte` and `isBool`: whether the text is one, without
  an exception. `Format.toDoubleOr`, `toUIntOr`, `toByteOr` and `toBoolOr`: with a fallback.

- `fn main(args: Array<string>)`: the command-line arguments, without the program's name, and
  `fn main() -> int`: its result is the exit status (it was ignored). Every other `main` is an
  error at check time: other parameters, another result type, an `async` main with a result, a
  generic one, or a second `main`.

- `Crypto.pbkdf2(algorithm, password, salt, iterations, length)`: PBKDF2 over `Bytes` with SHA-1,
  SHA-256, SHA-384 or SHA-512 through OpenSSL, for protocols such as SCRAM (MongoDB, PostgreSQL,
  SASL): about 7 times as fast as a loop over `Crypto.hmac`, and 3 times `Hash.pbkdf2Sha256`.

- **Variadic parameters on methods and constructors.** `...name: T` may be the last
  parameter of a static, instance, abstract, interface, trait or generic method and of a
  constructor, and `...xs` spreads into `obj.m(...)`, `new C(...)` and `super(...)`. The
  arguments are passed as for functions: on the stack, with no allocation. Inherited
  constructors and `uses` forward them. An override, or a class's version of an interface
  method, must be variadic exactly when the original is. Lambdas, `async` methods,
  operators and properties still refuse them, each with its own message, and a variadic
  method cannot be used as a value.

- `HttpResponse.fromFile(path)`, `HttpResponse.fileBody`, `bodySize()` and `loadFile()`, the
  class `FileBody` (a file sent in 64 KB pieces), and `HttpServer.maxStaticCompressBytes`
  (8 MiB) (see Security, #174).

- `Process.run(cmd, maxOutputBytes)` and `Process.execOutput(cmd, maxOutputBytes)`, and
  `ProcessResult.outputTruncated`: 16 MB by default (see Security, #175).

- `Command.maxOutputBytes(n)` and `CommandResult.outputTruncated`: at most 16 MB of a
  program's stdout, and of its stderr, by default (see Security, #170).

- `HttpRequest.cookieAll(name)`: every value of a cookie sent more than once (see
  Security, #160). `Jwt.canonical(token)` gives one text for both forms of an ECDSA
  token, and `JwtOptions.requireLowS` refuses the high-S form (#159). `JwtKey.namedCurve`,
  `ProtoSchema.maxDepth` (100 by default, #157) and `GrpcAnswer`. `Sort.floatOrder`: the
  order float sorts use, NaN last (#169).

- `File.readIfOwned()`: the contents of a regular file of this user, checked and read
  on one open file, or `null` (see Security).
- `HttpServer.allowEncodedSlashes(true)`: a path may hold `%2F`/`%5C`, as data inside
  its segment (see Security). `HttpRequest.hasEncodedSlash()` says whether it did.

- **Pre-releases.** `tools/release.sh 1.24.0-beta.1` (or `-rc.N`) cuts a pre-release:
  tagged, marked a pre-release on GitHub, with the Unreleased section as notes and
  left in place for the release. `install.sh --ref beta` and
  `grav self-update --ref beta` follow pre-releases as well as releases; see
  [Versions and releases](docs/tools/releasing.md#pre-releases-betas).
- `Url.isSameOrigin(ref)`: whether a link or a `?next=` stays on this URL's scheme,
  host and port, read as a browser reads it (see Security).
- `DnsResolver.cacheLimits(entries, bytes)` and `cacheSize()`: the cache keeps at
  most 1024 names and 4 MB of answers by default (see Security).
- `UnixSocket.listen(path, mode)`: the socket file's permission bits, such as `0o660`
  to let the group connect; `listen(path)` makes it `0o600` (see Security).
- `Csv.quoteRaw`, `Csv.formatRowRaw`, `Csv.formatRaw` and `Csv.isFormula`: fields
  written exactly, for CSV that no spreadsheet will open (see Security).
- `HttpClient.maxIdleTotal` (64) and `HttpClient.idleTimeoutMs` (30 s) for its pool;
  `WebSocket.idleTimeoutMs` and `writeTimeoutMs` (60 s and 10 s on a server's side);
  `HttpServer.maxUpgrades` (1024), `maxUpgradesPerAddress` (off) and
  `activeUpgrades()`; `GrpcServer.idleTimeoutMs` (60 s), `sendTimeoutMs` (10 s),
  `maxStalledPerConnection` (2) and `maxConnectionsPerAddress` (off) (see Security).
- `SlidingWindow` and `TokenBuckets` take `forgottenBytes` (last argument, 512 KB by
  default, 0 for none): the table that remembers what forgotten keys had used,
  taken only once a key with a count is forgotten (see Security).
- `HttpServer.allowDotfiles(true)`: `serveDir` serves names starting with `.`
  (see Security).
- `HttpServer.allowLinksInto(dir)`: `serveDir` follows symbolic links into `dir` too,
  for Laravel's layout: `serveDir("/", "public").allowLinksInto("storage/app/public")`
  serves `public/storage`, the link `storage:link` makes.
- `Path.symlink(target, link)` and `Path.readLink(path)` make and read symbolic links,
  and `OS.umask(mask)` sets the umask and returns the old one, so neither needs
  inline C.
- Chained assignment: `a = b = c = 0` evaluates the value once and assigns it to each target,
  right to left. Only `=` chains, as a statement. A target in a chain cannot call a function or
  use `++`/`--`, because it would run after the value; such a chain is an error.
- Default values in lambdas and local functions: `let pad = fn(s: string, width: int = 8) => ...`
  and `fn pad(s: string, width: int = 8)` inside a block. Calls by that name may leave the
  argument out or name it (`pad("x", width: 4)`). The defaults belong to the name, not the
  function type: passed on, the lambda takes every argument. Such a name cannot be assigned
  again, and a default cannot use the block's variables.
- `static const NAME: T = value` in a class, and `const NAME: T = value` in a class body: the same
  as `static readonly`.

- Variadic forms beside the array ones: `Path.join("usr", "local", "bin")`,
  `Cors.allowOrigins("https://a.example", "https://b.example")`,
  `Process.trapSignals(Process.SIGTERM(), Process.SIGINT())` and `HashSet.addAll("c", "d")`;
  `setOf("a", "b")` builds a `HashSet` as `mapOf` builds a `HashMap`.

### Changed

- `Path.join` builds its result in one allocation (about 3× as fast for 7 parts), and
  `Path.combine` no longer makes a temporary array (4× as fast for 2 parts, 6× for 3). The
  results are the same.

- **`Random` gives each thread numbers of its own.** Every thread started from the same fixed
  seed, so all of them drew the same numbers, and `Random.seed` reached only the thread that
  called it. A `Thread`'s numbers now depend on the seed in force when it is started and on
  how many were started since that seed was set: `Random.seed(n)` before the threads makes
  the numbers of all of them repeatable, if they are started in the same order. What the main
  thread draws, and any thread after its own `Random.seed(n)`, has not changed. See
  [Random](docs/std/core/random.md#threads-and-reproducible-runs) for what is and is not
  repeatable (`async` tasks are not).

- After a TLS handshake the connection's socket no longer blocks: TLS reads and writes wait
  in `poll` (one more system call for a read that has to wait), so the session's lock is
  not held while waiting. `readAvailable` on a TLS connection no longer changes the
  socket's flags.

- An overload without a variadic parameter is preferred to one with it when both fit a call
  equally well (`f(a: int, b: int)` beside `f(...xs: int)`); such a call was ambiguous.
- Assigning to an element of a variadic parameter is an error when the element is or holds a
  string, object or function: the assignment released a value the caller still used.
- `...xs` in a call to something without a variadic parameter is always an error. Methods,
  constructors, function values and built-ins ignored the `...`.

- `serveDir` streams files of any size in 64 KB pieces, and answers HEAD, 304 and Range
  without reading more than it sends; `HttpResponse.file` does the same for files over 1 MiB,
  whose `bodyBytes` is then empty (an `after` hook blanks one with `withBody("")`). With
  `compress(true)`, files over `maxStaticCompressBytes` (8 MiB) go out uncompressed. A file
  cut short or rewritten while it is sent closes the connection before its Content-Length.
  Ranges past 2 GB work. Small files are up to 25% faster (#174).
- `Process.run` and `execOutput` stop a command that prints more than 16 MB (`run` sets
  `outputTruncated`, `execOutput` throws `IOError`); pass `-1` for no limit. They read in
  64 KB pieces instead of a byte at a time: large output is about 3.5 times faster (#175).
- A `Child` dropped without `wait()` runs on in the background with its output read and
  discarded, and is reaped when it exits (#176).

- HTTP/2 and gRPC: a malformed request is reset (PROTOCOL_ERROR) where it used to run: a
  header value with NUL, CR or LF, a bad header name, a repeated, unknown or misplaced
  pseudo-header, or request trailers with a pseudo-header or without END_STREAM. Request
  trailers are checked and dropped; handlers never see them (#172, #173). A malformed
  answer is a `NetError` for that request (`UNAVAILABLE` from `GrpcClient`), and
  `Http2Client` throws `ValueError` for a request header name that is empty, non-ASCII or
  holds a `:`. A handler's trailer HTTP/2 cannot carry makes the answer `INTERNAL`.
  The public field `Http2Stream.headerBlock` is gone.

- `Command`: a program that prints more than 16 MB (to stdout or to stderr) is killed and
  `output()` throws; raise it with `maxOutputBytes(n)`, `-1` for no limit (#170). With
  `timeoutMs` the program runs in its own process group, and the timeout, `kill()` and
  `signal()` reach the whole group; what it left running there ends when it exits (#171).

- `File.copyTo` onto the same file (also through a link or `a/../a`) leaves it alone
  and returns `false`; it used to empty it and return `true` (#153).
- `Semver`: a number above 2^63-1 is a parse error (`tryParse` gives null), not 0, and
  `nextMajor/Minor/Patch` at the top throw `ArithmeticError` (#156).
- `HttpRequest.cookie()` and `cookies()` give the first of duplicate cookies, not the
  last (#160).
- `String.format` replaces only the template's own placeholders, never ones inside the
  values it inserts (#150).
- `Array<float>.sort()` and `sortDescending()` put NaNs last, in both directions (#169).
- After `free(x)`, the standard containers (`Array`, `Bytes`, `StringBuilder`, `Deque`,
  `HashMap`, `HashSet`, `BitSet`, `BloomFilter`, `BigInt`) are empty ones that still work
  through other references; other classes' raw pointers read `null` (#165).
- A destructor that stores or captures `self` keeps the object's memory (its fields
  released) instead of leaving a dangling pointer; the object is freed when that
  reference goes (#166).
- The Neovim and JetBrains plugins no longer start a project's own
  `editors/lsp/server.js`: only the bundled server, or one named with
  `g:grav_lsp_server` / `$GRAV_LSP_SERVER` (#144).
- `GrpcServer.answer` is private and `GrpcConn.heardAt` is now `activeAt` (counting
  calls only). A WebSocket client that only listens may be the one closed when
  `maxUpgrades` is reached (#151, #152).

- `WebSocket.receive()` returns `null` (`closeCode` 1006) when the connection breaks
  off inside a message; it threw `NetError` there. `WebSocket.close()` waits at most
  about a second for a peer that goes on sending.
- `GrpcClient` reconnects when a call comes a second or more after the last and the
  server has closed the connection meanwhile (as idle servers now do), instead of
  failing the call UNAVAILABLE.
- `examples/20_networking.grav`: the chat room's `broadcast` sends outside its lock
  and drops members whose send fails.
- `latest` (install.sh, `grav self-update`) and a package dependency without a
  version pick the newest `vX.Y.Z` tag only, never a pre-release, which a plain
  version sort had put after its release.
- `grav fmt` breaks long lines more cleanly: a call chain one link per line
  (`.setAmount(100)` under its receiver), at the loosest operator first (a `?:`
  before its `?` and `:`, `a && b || c` at the `||`), at any binary operator but
  `*`, `&`, `<`, `>`, and never after a bracket whose first argument would not fit
  on the next line anyway. A chain's links are indented from the line the chain
  starts on, a wrapped `if`/`while`/`for` condition two levels, and a map literal
  starting a continuation line keeps its spacing. Only whitespace changes, as
  before. A new page, [Formatting and line length](docs/tools/formatting.md),
  gives the rules with examples.
- The HTTP server answers 400 to a method that is not all capital letters (`get`,
  `Delete`, `M-SEARCH`), and to a path with `%2F` or `%5C` unless
  `allowEncodedSlashes(true)`. `req.method` is the method as sent.
- While `Array.sortBy` (and `List.sortBy`, `sorted`) sorts, the array looks empty to
  the comparator, as in CPython. A comparator that adds to it gets `StateError`: what it
  added is dropped and the elements stay. A comparator that throws leaves the array as
  it was.
- `Array.removeWhere` asks `pred` about every element before removing any, and throws
  `StateError` if `pred` changed the array.
- `Str.indent` builds its result in one allocation (about 7× faster) and throws
  `ValueError` past 256 MB.
- `Locale.of` keeps at most 256 tags; spellings of one tag (`en_us`, `EN-US`) share it.
- `Channel` capacity is at most 2^30. A capacity whose memory cannot be had throws
  `ValueError` (`Array`, `reserve`, `Deque`, `Channel`) instead of ending the process.
- `serveDir` answers 404 for hidden files and folders and for links that point
  out of its folder; `QrCode.svg` throws `ValueError` for a colour that is not CSS.
- `Cron.parse` throws `ValueError` for an expression that can never fire, where
  `next` threw `StateError`. In local time, `previous` and `next` no longer stick
  or go backwards around the clocks going back, and times before 1970 work.
- Rate limiters: `maxKeys` below 1 is a `ValueError`; below 1024 keys it is exact;
  `remaining`, `retryAfterMs`, `available` and `waitMs` no longer store the key they
  are asked about; the internal class `WindowCount` is gone. A key that is not held
  may start with part of its limit used (from `forgottenBytes`' table): after a
  flood of 33,000 counted keys about 16% of new clients start a little lower, none
  refused; the table can only over-count, and nobody outside can aim it at a chosen
  user. `reset` of such a key keeps it held, with nothing used.
- `BloomFilter.toBytes` is 16 bytes longer, and an older Grav cannot read it; two
  filters with the same items have different bytes.

### Fixed

- `x as long * 60000` was read as a cast to `long*` ("cannot cast int to a pointer type"). After
  `as T` or `is T`, a `*` followed on the same line by an operand (a name, a literal, `(`, `-`,
  `!`, `~`, `new`, `self`) is now multiplication; `p as int*` still makes a pointer type.
- A call that names an argument was "ambiguous" when overloads differ only in a type
  (`put(key: string, ttl: int = 0)` and `put(key: Bytes, ttl: int = 0)`, called as
  `put("k", ttl: 5)`). The given arguments' types now decide, as for positional calls, for
  functions, methods and constructors; when no overload takes those types, the error says so.
- `Tls.unavailableReason()` and the `NetError` of a TLS call without OpenSSL ended in
  `could not be loaded: (null)`; they now give the system's reason, naming the library.
- **`grav build --quick` builds with TinyCC again.** Every program that used the std fell
  back to `cc` ("TinyCC could not compile this program ... `__int128`"), so `--quick`
  saved no time. The std's `Math` (`isPrime`, `primeFactors`, `isqrt`) has a plain C
  version without `__int128`. Under TinyCC the runtime supplies GCC's
  `__builtin_add_overflow`, `__builtin_sub_overflow`, `__builtin_mul_overflow` and
  `__builtin_nan`, which `addExact`, `Integer.pow` and sorting floats use. GCC and Clang
  build the same code as before. The suite now finds the TinyCC that `install.sh
  --with-tcc` installs, which it missed.

- **TLS from several threads.** A TLS connection read on one thread while another wrote
  to it (a `wss://` WebSocket's `receive()` and `send()`, a `TcpStream` from `Tls.connect` or
  `HttpServer.startTls`) called OpenSSL on one session from two threads at once, which
  OpenSSL forbids: records came out corrupted, connections were reset, and a writer could
  wait for ever behind a reader. Each session now has a lock, and a read that waits for
  input lets go of it, so a waiting reader never holds up a write. Reads and writes are
  still bounded by `setTimeoutMs` and a `Context`'s deadline and cancel.

- **`close()` from another thread** now wakes a thread waiting to read or write on the
  connection with a `NetError` ("... ended: the connection was closed"), plain or TLS. A
  plain reader used to wait until its timeout, and a TLS one could use the freed session.
  Closing from two threads at once closes once.

- `fn main(args: Array<string>)`, or a `main` with any parameter, passed `grav check` and then
  failed to build in the C compiler ("too few arguments to function 'vf_main'").

- `--race` reported data races in the runtime's reference counting (`grav_strong_guess`,
  `grav_retain`, `grav_release`) for any object handed between threads, such as one kept in a
  pool, burying the program's own races. The owning thread's count is now read and written
  with relaxed atomics in race builds. Other builds are unchanged: their binaries are byte
  for byte the same.

- **Editors:** the types of bindings, without the compiler's, were guessed wrong for a cast
  before an operator (`let d = 3 as double * 1.5` showed `int`), and not at all for a pointer cast
  (`as int*`) or float arithmetic (`2 * 1.5`). A file that stopped parsing (half-typed code, or
  syntax newer than the installed compiler) also lost every type the last check had found; they
  are now kept until a check succeeds. `static const` fields are coloured as constant fields and
  offered after `K.`.
- **Editors:** a variadic parameter (`...tags: string`), a spread argument (`f(...xs)`) and the
  end of a range (`0..n`) were coloured as fields, after their dots; signature help kept moving
  past a variadic parameter instead of staying on it.
- A call with a spread inside another call's arguments (`f(1, g(...xs))`) was taken as a
  spread into the outer one.
- Spreading into a generic function without type arguments (`first(...xs)`) infers them
  from the array's elements, not from the array.
- `f(g(), ...xs)` reads `xs` after `g()` ran: when `g` added to `xs`, the call could read
  freed memory.
- Using a variadic parameter in a lambda, a `yield` body or a `match` value is reported by the
  compiler (it failed in the C compiler).

- **A variable that hides another one of the same name** (`let x` in an inner block, `catch (x)`,
  `for (x in ...)`, a `case`'s) no longer corrupts memory when the block is left early. A `return`,
  `throw`, `break` or `continue` there released the inner variable twice and the outer one never; when
  their types differ the program did not compile, or a `finally` block read the inner one. Every
  such variable has a C name of its own now.

- `Http2Client` returned an answer empty when its HEADERS ended the stream but went on
  in a CONTINUATION frame, and for a stream already reset decoded only the last
  fragment, putting the header table out of step for the connection. It also took the
  server's `SETTINGS_HEADER_TABLE_SIZE` (which limits what the client sends) as its own
  decoder's size, and both decoders accepted table size updates of up to 64 KB, past
  the 4096 bytes they advertise.

- Neovim: reloading a buffer (Go to Definition into another file, `:edit!`,
  `:checktime`) failed with "invalid client ID"; built-in completion is now enabled with
  the client's id, and left off when blink.cmp is installed, which already shows the
  server's completions.

### Security

Fixes to reports by @Steiner-254:

- **Static files.** `serveDir` read a whole file into memory before looking at the
  request, so HEAD, 304 or a one-byte Range on a 300 MB file each took 580 MB to 1 GB, a few
  parallel requests killed the server, and a file over 2 GB was answered 500. Every one of
  them now peaks at about 17 MB (#174).

- **Processes.** `Process.run` and `execOutput` kept a command's whole output, and
  grew their buffer to about 2.5 times it, so a 6 MB upload a decompressor expanded to
  1.5 GB killed the service; they now stop at 16 MB, as `Command` does (#175). A `Child`
  dropped without `wait()` kept three descriptors and left a zombie, so a hook that
  starts background jobs ran out of descriptors after about 330 calls; it now closes
  them and is reaped (#176).

- **HTTP/2 headers.** The HPACK decoder returned a request's headers as one text
  separated by bytes 0x01 and 0x02, which a header value may hold, so one value
  (`x-note: hi\x02x-user-id\x01root`) forged a whole header past an edge that strips it.
  It now gives a list of name/value pairs, and values with NUL, CR or LF reset the
  stream (#173). The gRPC server merged a request's trailers into its headers, so a
  client replaced `:path` and identity headers that a gateway had authorised: the path,
  method and metadata now come only from the first block (#172). Header-heavy gRPC and
  HTTP/2 requests are about 9-12% faster.

- **Commands.** `Command.run()` and `output()` buffered a program's output without
  limit, so a converter fed a hostile upload filled the service's memory in a second;
  output now stops at `maxOutputBytes` (16 MB) and the program is killed, and running out
  of memory there is no longer an abort (#170). `timeoutMs` killed only the program, so
  what it started (`sh -c "x & y"`, a renderer's helpers) ran on: the timeout now ends
  its whole process group, and so does its exit (#171).

- **Memory safety.** `free()` on an `Array`, `Bytes`, `StringBuilder`, `Deque` or
  `HashMap` left its buffer pointer and length behind, so a later append through
  another reference wrote into freed memory (#165). A destructor that stored or
  captured `self` had its object freed anyway, so a pool or registry kept a dangling
  pointer, and a pooled task could run another class's code (#166, #167); classes
  whose destructor publishes `self` are no longer put on the stack either. A closure
  that replaced itself in the field it was called through freed what it captured while
  still running (#168): a closure that captures references and may release one now
  holds its environment until it returns (closures that only compute cost nothing).
  `Http.printable` returned a string it did not hold, freed twice on the path that logs
  handler panics (found while fixing #158).
- **Stalls and hangs.** A stack overflow inside malloc (a runaway recursion that
  allocates) deadlocked the unwinding; recursive functions that allocate now check the
  stack's headroom and panic in Grav code first, and an overflow inside the C library
  otherwise ends the program instead of hanging. Nested protobuf messages stop at
  `maxDepth`; 8 requests of 394 KB took an `HttpServer` offline (#157). `Dir.glob` was
  exponential in consecutive `**` and in `**/../` (#147); `BigInt.parse` (and `toHex`)
  quadratic in the power-of-two bases (#162); a run of backticks in Markdown quadratic
  (#163); `\s`, `\w`, `\b` and similar regexes skipped the linear matcher (#164).
  `BigInt.shiftLeft(-2147483648)` recursed until the stack overflowed (#161).
  `Dir.removeAll` failed on trees deeper than the descriptor limit (#155).
- **Network.** gRPC connections stayed open on PINGs alone, past the 10 s, 60 s and
  eviction limits of #130 (#151); WebSocket eviction closed the connections that chat
  most (#152). A panic in a gRPC handler killed its worker for good: the call now gets
  INTERNAL and the worker goes on (#158). `serveDir` served `.env` and `.git/config`
  through a link with an ordinary name (#154). Duplicate cookies gave the last, an
  attacker's in cookie tossing (#160). ES256/384/512 tokens had a second valid form
  (negated `s`): `Jwt.sign` writes low S and `Jwt.canonical` gives both one text (#159).
  The OTLP exporter wrote NaN and Infinity as bare JSON, losing the whole batch (#146).
- **Data.** `File.copyTo` emptied a file copied onto itself (#153); `Semver` read a
  component above 2^63 as 0, so a client version walked around a blocked range (#156);
  `String.format` substituted inside earlier arguments (#150); float sorts returned
  unsorted data around a NaN (#169).
- **Tools.** The Neovim and JetBrains plugins ran `editors/lsp/server.js` from the
  opened repository, so opening a cloned project ran its code (#144), and the Neovim
  keymaps passed file names through a shell (#145). The language server's highlights,
  references and rename took milliseconds per use (#148): now per-file lookups, and
  `$/cancelRequest` is honoured. A generic struct literal of a name that is no generic
  struct crashed the compiler (#149).

- `grav fmt` followed symbolic links named `x.grav` out of the tree and rewrote
  their targets, so formatting a cloned repository could rewrite `~/.bashrc` or
  `authorized_keys`. Folders are now walked without following links, a link named
  on the command line is refused, files are opened with `O_NOFOLLOW`, and each is
  written as a new file renamed into place with the old one's bits (and owner where
  allowed), so a hard link is not written through either (#141).
- `grav fmt` cost the square of a line's nesting: 54 s for 96 KB of `f(f(...))`.
  Every pass is now linear (a bracket's first part, a block's spread, the line
  breaks between tokens, the code before a `}`, a generic's close at most 2,000
  tokens on), the lexer no longer builds a string per punctuation it tries, and
  indentation stops at 64 levels (32,000 nested blocks were gigabytes of spaces):
  96 KB takes 0.6 s, a megabyte 7 s; on ordinary code it is about a third faster.
  The language servers and VS Code run it in the background (#142).
- `grav fmt` joined `- -x` into `--x`, a negation into a decrement, so formatting
  changed what a program computes. A space now stays wherever two tokens would
  otherwise read as one, and every result is lexed again: if any token other than
  a `;` differs, the file is left as it is, with an error (#143).
- The HTTP server upper-cased the method, so `delete /account/7` ran the `DELETE`
  handler past an edge that denies `DELETE` by name (methods are case-sensitive,
  RFC 9110). A method that is not all capital letters is now refused with 400 (#118).
- The request path was decoded before it was split, so `/admin%2fsecret` and
  `/pub/..%2fadmin%2fsecret` routed to `/admin/secret` past an edge that keeps `%2F`
  opaque. A path with an encoded slash or backslash is now refused with 400, as Tomcat
  and Spring do; with `allowEncodedSlashes(true)` it is split first and each segment
  decoded after, so `%2F` is data in its segment and never part of `..` removal, and
  `serveDir` answers 404 for it (#119).
- A capacity taken from a request (`new Array<int>(n)`, `reserve`, `Channel(n)`) whose
  byte count passed the int range wrapped to a small block that writes then ran past:
  2^30 + 4 four-byte elements got 16 bytes. Sizes are now computed in 64 bits, in
  `Array`, `Deque`, `Channel` and `StringBuilder` (#121).
- `forEach`, `map`, `filter`, `any`, `maxBy`, `partition`, `join` and the other `Array`
  helpers (and so `List` and `Set`), and `Deque.forEach`, read the length again at each
  step and hold the element while the callback runs, as `for (x in a)` does: a callback
  that emptied or shrank the array made the loop use freed elements, ending a server
  from one request (#122).
- `Array.sortBy` takes the array's buffer for the sort, so a comparator cannot reach
  it: one that grew or cleared the array made the sorter use freed memory (#124). No
  copy is made, so a sort costs the same time and memory as before.
- `Str.indent` cost lines × prefix length with a copy per line: a 48 KB request with a
  long prefix made 576 MB. It is now one pass and one allocation, refused past 256 MB
  (#120).
- `Locale.of` kept every distinct tag forever, so a new `Accept-Language` per request
  filled memory. It keeps at most 256 (#123).
- `File.isOwned()` is a check on a path, and a file read after it could be swapped in a
  shared folder without the sticky bit. The new `File.readIfOwned()` opens the file once
  (never through a link, never waiting on a pipe), checks that open file and reads it;
  the docs' example uses it (#117).
- `DnsResolver` (and `Dns.*`) kept every answer until the process ended, so names a
  client picked under a domain whose name server it runs (a 60 KB TXT record each)
  filled memory. The cache now keeps at most 1024 names and 4 MB, the oldest going
  first, and never keeps an answer over a sixteenth of that (#125).
- `Url.resolve` kept `/\evil.example` and `/<TAB>/evil.example` on the page's host,
  where every browser leaves it, so a same-host check on a login `next=` was an open
  redirect. It now reads a reference as a browser does: spaces at the ends and every
  tab, CR and LF dropped, `\` as `/` before the query on http(s) and ws(s) pages, and
  another control character refused with `ValueError`. `Url.isSameOrigin(ref)` makes
  the check (#127).
- `Csv.quote` and `Csv.format` left a field such as `=HYPERLINK(...)` as it was, so a
  value one user submitted ran as a formula in the spreadsheet another opened. A
  field starting with `=`, `+`, `-`, `@`, a tab or a CR now gets a leading `'`, unless
  it is a plain number such as `-12` (CWE-1236). The `...Raw` variants write fields
  exactly (#131).
- `UnixSocket.listen` left the socket file's permissions to the umask, so under umask
  `002` the group, and under `000` (root, many containers) every account, could
  connect. The file is now `0o600` before anyone can connect; `listen(path, mode)`
  chooses others (#132).
- `Dir.removeAll` checked for a link by path and then opened the directory by path,
  so a directory swapped for a link in between (`renameat2(RENAME_EXCHANGE)`) was
  followed and the files it pointed to deleted: about 30% of runs in a race test. It
  now opens each directory from its parent's descriptor without following links
  (`openat` with `O_NOFOLLOW`, `unlinkat`), as `rm -r` does: no run of 4,360 lost a
  file (#134).
- `HttpClient` kept up to 8 idle connections for every server it had ever reached and
  never closed them, so a shared client sending webhooks to many ports ran out of file
  descriptors. Its pool now keeps 64 in all, closes ones idle for 30 s, and the oldest
  go first (#126).
- A server's WebSocket had no write timeout, so one client that stopped reading
  stopped a broadcast to every other member. A send it takes nothing of for 10 s
  now throws `TimeoutError` and closes that connection (#128).
- Every upgraded connection kept a thread with no idle limit and no cap, so 2,500
  silent WebSockets held 2,500 threads and 320 MB. A WebSocket with no frame for 30 s
  is pinged and closed after 60 s. At `maxUpgrades` (1024) the WebSocket silent for
  longest (2 s at least) is closed to make room for a new one, so silent connections
  cannot keep clients out; with none, an upgrade gets 503 before a thread is
  started. `maxUpgradesPerAddress` limits one address (off by default, as a reverse
  proxy gives every client its address) (#129).
- `GrpcServer` waited for frames for ever after the HTTP/2 preface, so 1,030 silent
  connections used up its connection limit. A connection must start a call within
  10 s, one with no call running and no frame for 60 s gets GOAWAY and is closed,
  and at `maxConnections` the one quiet for longest (no call, no frame for 2 s) is
  closed to make room for a new one, so silent connections cannot keep clients out
  (#130).
- `GrpcServer` waited for ever for room in a client's flow-control windows, so a
  client advertising a zero window held a worker per call until none were left. The
  answer now waits until the call's deadline and at most 10 s for each 16 KB, then
  the call is reset and its worker freed. At most 2 answers of one connection wait
  at once, and half the workers in all: more are reset at once, and a connection
  with 8 answers reset this way is closed, so the other half always serve (#133).
- `File.copyTo` made the copy with the umask's bits, so a copy of a 0600 key was
  0644. The copy now gets the source's permission bits (setuid, setgid and sticky
  dropped) before any data goes in, also over an existing file, and is copied in
  128 KB pieces rather than read whole (#135).
- `QrCode.svg` wrote its colours into attributes unescaped, so a colour a user chose
  could add markup and script. A colour may now hold only CSS colour characters
  (letters, digits, `#(),.%/-+` and spaces, at most 64); others throw `ValueError` (#138).
- `serveDir` served hidden files (`.env`, `.git/config`) and followed symbolic links
  out of its folder. A name starting with `.` now gets 404 unless
  `allowDotfiles(true)` (`/.well-known/` is served), and a link is followed only when
  its target is inside the folder or one given to `allowLinksInto` (#139).
- `SlidingWindow` and `TokenBuckets` kept keys in an LRU that a flood of new keys
  emptied, so an attacker reset another user's limit (a login limit of 5 a minute
  became about 200), and they picked shards with the unkeyed `hashOf`. Shards now
  come from `keyedHashOf`; a key that is limited is never forgotten before it has
  room again; when full, a new key takes the place of one no longer counted, else
  of the one that has used least of its limit; when every key held is limited, new
  keys are refused as limited. A thread that waited for the lock across a window's
  end could also wipe a key's count. A flood of 200,000 keys costs 474 ns a hit
  instead of 757, and a million keys 127 MB instead of 157. A key still under its
  limit can be forgotten when the limiter is full, but what it had used is kept in
  a count-min sketch of fixed size picked with the secret hash, and a key that
  comes back starts from that: at the default size, 1,000 victims one short of a
  limit of 100 got a fresh quota from a flood of 210,000 keys before, and none do
  now (#136).
- `Cron.parse` accepted expressions that never fire (`0 0 30 2 *`), and `next` then
  spent 1.4 s of CPU, under the C library's time-zone lock, before saying so.
  `parse` and `isValid` now reject a day of month no selected month has (unless the
  day of week is restricted too, which fires on its own), and the search works on
  calendar fields a month at a time: the slowest case left, a time the clocks skip
  every year, takes 4 ms; ordinary expressions are 5 to 100 times faster (#137).
- `BloomFilter` hashed with fixed functions, so seven crafted items made a chosen
  value test as seen. Each filter now has a random 128-bit secret and hashes with
  SipHash-1-3 under it; `toBytes` keeps the secret (keep the bytes private), and
  bytes saved before load as a filter without one (#140).
- `LruCache` and `ConcurrentMap` picked shards from the keys' plain hash, so keys
  aimed at one shard evicted a cache's entries 16 times sooner (200 such keys left
  64 of them in a cache of 1,024) or queued every thread on one lock. Shards now mix
  in the per-process secret; puts and gets cost the same.

## 1.23.0 (2026-12-24)

### Added

- `TlsContext.allowUncleanClose(true)` takes an end without TLS's close_notify as a
  clean end, for old peers that close so (see Security).

### Changed

- `TcpStream.shutdownWrite()` over TLS sends close_notify before half-closing, so
  the peer sees a clean end.

### Security

Fixes to two reports by @Steiner-254:

- TLS no longer takes a connection that ends without close_notify as a clean end
  (OpenSSL's `SSL_OP_IGNORE_UNEXPECTED_EOF` was set on every context). Reading then
  throws `NetError`, so an attacker on the path who cuts an https response that ends
  at the close (`Connection: close`, no length) or a raw TLS stream read to its end
  cannot hand over a shortened document as a whole one (#115). Responses framed by
  a length, chunks or HTTP/2 are read to their end as before, and a server is not
  bothered by clients that drop the connection between requests.
- The editor tooling (the language server, the VS Code extension and the Neovim
  bundle) handles a long line in time about its length: overlapping patterns made a
  3 KB `let a: …` line cost seconds and a 6 KB one minutes, freezing the server and
  VS Code's extension host for a project that held one (#116). Every pattern the
  index runs on a line was checked with lines of 100,000 characters of many shapes
  (declarations, `fn operator`, return types, casts, member chains, nested calls),
  and `tests/editors.sh` keeps those under a time limit.

## 1.22.0 (2026-12-24)

### Added

- `HttpClient.publicOnly(true)` connects only to public addresses: the address each
  connection reached (redirects included) must pass `IpAddress.isPublic`, checked on
  the socket before anything is sent, so a user-chosen URL cannot reach internal
  services, whatever its host resolves to. `TcpStream.remoteIp()` gives that address.
- `Str.levenshtein(a, b, maxDistance)` (and `String.levenshtein`): the edit distance
  when it is at most `maxDistance`, else `maxDistance + 1`, filling only a band.
- `Totp` takes `minKeyBytes` (16 by default, 10 at the least), as do `Hotp.code`
  and `Hotp.verify`.

### Security

Fixes to six reports by @Steiner-254, where a value got past a check or cost far
more than its size:

- IPv4 spellings that `IpAddress.parse` refuses but the C resolver reads as an
  address (`127.1`, `2130706433`, `0x7f.1`, `0177.1`, `127.000.000.001`) are refused
  by `TcpStream`, `TcpListener`, `UdpSocket`, `Net.resolve` and so `HttpClient`, and
  `JsonFormats.hostname` refuses a last label that is a number. A guard that took
  them for names let requests reach loopback and metadata addresses (#109).
- `Markdown.toHtml` looks at most 10 bytes past an `&` for its `;`: a 1 MB run of
  `&` took 26 seconds, now 50 ms (#110).
- `Str.levenshtein` runs in C on what is left after the shared start and end, and
  throws `ValueError` past two 8 KB strings; two 64 KB strings took minutes (#111).
- `Decimal.pow` squares its way up: `1.pow(2147483647)` took three minutes (#112).
  A product with more than 38 places whose exact value passes 128 bits is now
  rounded to 38 places instead of throwing, so `pow` gives what repeated
  multiplication gave (to the last place, rounded once).
- `Totp`, `Hotp.code` and `Hotp.verify` refuse a key under 16 bytes, so a user whose
  stored secret is still `""` is no longer verified by codes anyone can compute
  (#113). `Totp.generateSecret` refuses fewer than 16 bytes.
- `Hash.pbkdf2Sha256` throws `ValueError` for fewer than 1 iteration or a length
  outside 1 to 256, and `Hash.randomToken` for n outside 1 to 256; they were raised
  or cut without a word, so 0 iterations was one round and `randomToken(0)` was ""
  (#114).

## 1.21.8 (2026-12-24)

### Security

Fixes to six reports by @Steiner-254, where text from outside reached a log, a
terminal or a check in a form it did not expect:

- `Logger` and `Http.printable` escape the C1 controls (CSI U+009B could still move
  the cursor and erase lines; NEL U+0085 starts a line in some viewers), U+2028,
  U+2029 and the bidirectional controls, and write bytes that are not UTF-8 as
  `\xNN`; they escaped only ASCII controls before (#103, #107). One escaper in the
  runtime serves both.
- `Format.toFloat`, `toDouble`, `isNumber` and `toFloatOr` read only finite decimal
  numbers: `"nan"` (which every comparison lets through), `"inf"` and hex floats were
  read by `strtod`, and `"1e999"` became infinity (#104). `Float.parse` still reads
  `nan` and `inf`. TOML, YAML and command-line arguments use the strict form.
- `JsonSchema` checks `dependentSchemas`, `unevaluatedProperties` and
  `unevaluatedItems` (annotations from `$ref`, `allOf`, matching `anyOf`/`oneOf`
  branches, `if`/`then`/`else` and `dependentSchemas` included), and refuses
  `$dynamicRef`, `$dynamicAnchor`, `$recursiveRef` and `$recursiveAnchor` when it
  compiles a schema. They were skipped, so a closed schema let any extra property
  through (#105).
- `HttpClient`'s cookie jar follows RFC 6265bis: plain http can neither replace nor
  delete a `Secure` cookie, a `__Secure-` cookie needs `Secure` from https, and a
  `__Host-` cookie also `Path=/` and no `Domain` (#106). A network attacker could
  replace a session cookie over http before.
- gravc and programs it builds escape control characters in what they print to the
  terminal: a source line or path in a diagnostic, a dependency's source in
  `grav install`, the message of an uncaught exception or panic (#108). A string in
  a source file or someone else's `grav.toml` could clear the screen or forge
  "built" lines. Such characters in a string literal go into the C source as octal,
  so the C compiler no longer warns about them either.

## 1.21.7 (2026-12-24)

### Added

- `File.replace(data, mode)` replaces a file whole: a new file beside it (never one
  that was there, never through a link, with its permission bits from the start) is
  renamed over it, so a reader sees the old contents or the new, never part of either.
  `File.isOwned()` says whether a path is a regular file of this user, before trusting
  one in a shared folder. `FileLock.tryAcquire` and `acquire(path, waitMs)` hold an
  exclusive lock across processes (flock), released by `release()` or when the lock
  is dropped.

### Security

Fixes to eighteen reports by @Steiner-254, where a value at the edge of its type, a
second spelling of the same text, or a parser disagreement got past a check:

- Range loops never step past their end: `for (i in 0..=n)` with `n` the largest `int`,
  or a step that would pass the type's limit, used to wrap around and run forever, so
  a request-chosen bound or page size could pin every worker (#87). The loops count
  their iterations in unsigned arithmetic; `lo..hi` by 1 keeps the plain C loop, and
  speed is unchanged. A step of 0 is now a `ValueError` (it looped forever).
- `Math.isPrime` (now a deterministic Miller-Rabin test), `primeFactors` (Pollard's
  rho), `isqrt` and `nextPowerOfTwo` no longer hang or answer wrongly near 2^63
  (#91, #92, #93); `nextPowerOfTwo` throws `ArithmeticError` past 2^62. `Math.abs` and
  `Integer.abs` of the smallest `int` or `long` throw `ArithmeticError` instead of
  returning it negative, which let `abs(x) > limit` guards through (#94).
- `Decimal.div` rounds once (it rounded the dividend first, so `0.6 / 2` to 0 places
  was 1), and rounding a 38-place amount no longer overflows to 0 (#89, #90).
- `Jwt` reads each part as canonical URL-safe Base64 (no padding, spaces or spare
  bits), so one token has one spelling and a deny list keyed by the token string
  holds (#88); the new `Base64.decodeBytesUrlStrict` is the decoder.
- `Headers.param` reads quoted values as RFC 9110 says (`;` inside quotes is text,
  backslash escapes are removed), so multipart file names and boundaries agree with
  other parsers (#85).
- `Cors` with origins listed by name says `Vary: Origin` on every response, refused
  and Origin-less ones too, so a shared cache cannot serve a response without CORS
  headers to an allowed site (#86).
- `IpAddress.parse` and `isValid` take the whole text as the address: no spaces, no
  zone or brackets on IPv4, and a zone on IPv6 only of letters, digits, `.`, `-`
  and `_`, so `8.8.8.8%25@127.0.0.1` no longer passes an "is public" check (#95).
- `Url.parse` and `Url.resolve` find a scheme only at the start, so
  `//evil.example/?x=http://good.example` is on evil.example (#96), and `HttpClient`
  follows a relative redirect whose query holds a URL (#97).
- UTF-8 is strict everywhere it is decoded (`Utf8`, `Unicode.nfc` and the other
  forms): overlong forms, surrogates and values past U+10FFFF are invalid or U+FFFD,
  so `C0 AF` can no longer pass a check and turn into `/` when normalized (#98).
- The XML writer turns characters XML 1.0 forbids into U+FFFD and escapes carriage
  returns, and element and attribute names must be XML names (`ValueError`
  otherwise; new `Xml.isName` and `Xml.checkName`); the parser refuses forbidden
  characters and character references too (#99, #100).
- `Json.parse` refuses ill-formed UTF-8 in strings, and `toJson` writes it as U+FFFD,
  so Grav always writes JSON that strict readers accept (#101).
- `Yaml.stringify` quotes control characters, DEL, U+0085, U+2028, U+2029 and `<<`
  (with `\x`, `\N`, `\L` and `\P` escapes, which `Yaml.parse` now reads too), which
  YAML 1.1 readers took for line breaks or rejected (#102).

## 1.21.6 (2026-12-23)

### Security

Fixes to twenty-six reports by @Steiner-254, where text a client, a peer or a document
chose could pass a check, reach another program or land in a log as something else:

- `HttpServer`: the request path is normalized (`//`, `.` and `..` resolved) before
  middleware sees it, so a gate on `/api/` is the path the router matches (#30). A
  request with more than one `Host` header, or one that is not a host and port, gets 400
  (#35). The error log writes control characters as `\n`, `\r`, `\t` or `\xNN` (new
  `Http.printable`), as does the OTLP exporter (#57).
- `WebSocket.route` lets a browser connect only from an origin the server's `Cors` policy
  allows, or from its own origin when it has none (403 otherwise); a new overload takes
  the rule, and `WebSocket.request` gives the handler the upgrade request (#31). Frames
  must follow RFC 6455: masked from clients, no reserved bits or unknown opcodes, whole
  control frames of at most 125 bytes, no new message inside a fragmented one (1002), and
  UTF-8 text (1007) (#44).
- `GrpcServer` answers an unexpected handler exception with `INTERNAL: internal error`
  and writes the details to standard error; `showErrors` restores the old reply (#43).
- `SmtpClient` (and any `Tls.startClient`) refuses a connection that sent bytes in the
  clear after the `220` to STARTTLS, which would have been read as the server's answers
  inside TLS (#46).
- `DnsResolver` connects its UDP socket, so only the server's address and port can
  answer, checks that the answer repeats the question, and keeps only records for the
  name asked or its aliases (#51).
- `Cookie.toHeader` throws `ValueError` for a name that is not a token, or a value, path or
  domain with `;`, `,`, a quote, a backslash, white space or a control character (#52).
  The `HttpClient` cookie jar sends a cookie only under its `Path`, a `Secure` one only
  over https, and drops it on its `Expires`, or a `Max-Age` of 0 or less; it keeps at
  most 180 a host (#70, #74).
- `IpAddress.isPublic()` leaves out 0/8, 192.0.0/24, 198.18/15, 240/4, broadcast,
  6to4, NAT64, Teredo, site-local and every IPv6 address outside 2000::/3 (#53).
- `EventStream` splits data on `\r\n`, `\r` and `\n`, writes each line of a comment as a
  comment, and throws for an event name or id with a line break (#68).
- `Url.parse` refuses a backslash, space or control character in the authority (#36);
  `Url.decode` leaves `%00` as it is (#65).
- `Html.sanitize` drops tags opened past 128 levels deep instead of leaving them open
  (#48); `Markdown.escape` escapes `'` as documented (#69).
- JSON: `asInt` and `asLong` throw for a number out of range and `getInt` returns the
  fallback; `JsonMap` refuses one for an `int` field (#56). `JsonMap` no longer reads or
  writes `protected` fields, and does not read `readonly` ones (#60, #67), which
  `JsonSchema.forClass` marks `readOnly`. JSON, YAML and TOML refuse a string escape
  that decodes to NUL (#65).
- `JsonFormats`: `date` needs digits in each part, and `ipv6` at most one `::` and no
  other empty group (#37).
- `DateTime.parse` (and the strptime and HTTP date forms) refuses a day the month does
  not have, a second of 60 and a zone offset past 23:59 (#58). `Duration.parse` and
  `ofSeconds` to `ofDays` throw for a duration too long for 64-bit milliseconds (#59).
- `Logger` writes control characters in messages and fields as escapes, so one entry is
  one line (#34).
- Files: `File.write(data, mode)`, `File.writeBinary(data, mode)`, `Dir.create(path,
  mode)`, `Logger.toFile(path, mode)` create files with the permissions given;
  `File.mode()`, `File.setMode(mode)` and `Process.setUmask(mask)` read and change them
  (#72). Every file, socket and pipe the library opens is close-on-exec, and `Command`
  closes every other descriptor in the child (#73).

Programs that relied on the old behavior: a JSON number out of the `int` range, a
`protected` field in JSON, a cookie value with `;` or spaces (encode it), a WebSocket
from another site (pass an `allowOrigin` rule), or a date such as 30 February now fail.

### Fixed

- `Command`: a program started without standard input (or output) open gave its child
  a closed one, so `stdin(text)` reached no one (`cat` failed with "Bad file
  descriptor"). The pipes are now moved past 0, 1 and 2 before they are put there.

### Added

- Octal literals: `0o755` (for file permissions).
- `File.write(data, mode)`, `File.writeBinary(data, mode)`, `File.mode()`,
  `File.setMode(mode)`, `Dir.create(path, mode)`, `Logger.toFile(path, mode)`,
  `Process.setUmask(mask)`, `Http.printable(text)`, `HttpRequest.normalPath(path)`,
  `Cookie.expires`, `WebSocket.request`, `WebSocket.route(server, path, handler,
  allowOrigin)`, `HttpServer.corsPolicyOrNull()` and `GrpcServer.showErrors`.

## 1.21.5 (2026-12-23)

### Security

Fixes to eighteen reports by @Steiner-254. Small inputs could take seconds to minutes of
CPU, or gigabytes of memory, to read:

- `Markdown`: a line such as `#p` no longer loops forever (#27); link brackets, `<` and
  autolinks are scanned within a budget in proportion to the text (#28), and quotes and
  lists nest at most 32 deep (#38).
- `Regex` searches in linear time: for a pattern on which the C library's matcher takes
  time with the square of the text (`[ ]+$` over 64000 spaces took 19 seconds), an
  automaton finds where the match starts in one pass, and the C library reads only the
  match (#49).
- `Unicode.nfc`/`nfd` sort a long run of combining marks by counting, not by insertion
  (32000 marks took 11 seconds; 13 ms now) (#75).
- `Diff` gives up on finding the shortest edit past a bound that grows with the texts,
  so two unrelated texts no longer take quadratic time; ordinary diffs are unchanged (#25).
- `JsonSchema` checks `uniqueItems` by hashing (#33), and the XML parser checks an
  element's attributes for duplicates with a set past 16 of them (#32).
- `BigInt.parse` and `tryParse` take at most 10000 digits in a base that is not a power
  of two; `parse(text, base, maxDigits)` allows more (#24).
- `Compress.gunzip`, `inflate`, `inflateRaw` and the Brotli and Zstd `decompress`
  defaults stop at 64 MiB, down from 1 GiB; pass `maxBytes` or use the streaming readers
  for more (#23). `HttpClient` decodes a compressed response to at most `maxDecodedBytes`
  (64 MiB) (#50).
- `Image.decode` and `Image.read` refuse a file that declares more than 67108864 pixels
  before allocating; new overloads take `maxPixels` (#22).
- `ZipReader.extractTo` writes at most `maxTotalBytes` (1 GiB) and `maxEntries` (10000),
  and refuses entries that share their data (#71).
- `HttpResponse.file` reads with the new `File.readBytes`, whose buffer is freed:
  serving a file used to keep every copy it read (#39).
- `HttpServer` resumes reading a chunked body where it stopped instead of from the
  start of the request, so a body dripped in tiny chunks costs linear time, and takes at
  most 64 trailer lines (as the client does) (#81).
- `HttpClient` takes at most 16 informational (1xx) answers before the real one (#80).
- `Http2Client` has a `maxResponseBytes` (512 MiB) and cancels a stream past it with a
  `ResponseTooLargeError`; `GrpcClient` sets it from `maxMessageBytes` and reports
  `RESOURCE_EXHAUSTED` without dropping the connection (#78).
- `SmtpClient` refuses a reply of more than 100 lines (#79).

### Fixed

- `Regex`: a pattern that repeats something able to match nothing, with groups (such as
  `(((([a-c]{0,})|([^a])*){0,})+)`), could hang inside glibc's `regexec`, which never
  finished filling in the groups. For such patterns glibc now finds the whole match only,
  and Grav's own matcher, in time linear in the match, fills in the groups by glibc's
  rules. On a few contrived patterns a group can differ from what glibc gave; the match
  itself and every other pattern's groups are unchanged.

Programs that decompress more than 64 MiB in one call, or parse decimal numbers of more
than 10000 digits, now need to say so (`maxBytes`, `maxDigits`).

### Added

- `File.readBytes()` and `Bytes.adopt(pointer, size)`.
- `HttpClient.maxDecodedBytes`, `Http2Client.maxResponseBytes`, `ResponseTooLargeError`,
  `ZipReader.maxTotalBytes` and `maxEntries`, `Image.decode(data, maxPixels)`,
  `Image.read(path, maxPixels)` and `BigInt.parse(text, base, maxDigits)`.

## 1.21.4 (2026-12-22)

### Security

Fixes to thirteen reports by @Steiner-254. Input a program read, or code the compiler
was given, could end the whole process (a crash, an abort, a hang or gigabytes of memory)
instead of being refused:

- `Str.substring`, `Str.remove` and their kind no longer add a start and a length that
  can pass 2^31, which made a huge length read memory before the string (#29).
- `Bytes`: growth, `append*` and the `*Uint*` readers and writers check sizes without
  overflow; an integer width outside 1 to 8 and a negative `dropFront` are a `ValueError`
  or nothing, never a write past the buffer (#40, #41, #42).
- A JPEG's EXIF offset is checked against its segment, so a crafted orientation tag
  cannot read before or past the file (#55).
- An `Image` (made, read or resized) has at most 268435456 pixels: a width a request
  chose is a `ValueError`, not a 40 GB allocation; a failed allocation throws (#47).
- Fonts for PDF: every table the reader uses must be as long as the counts and offsets in
  it say (character maps, metrics, names), so a crafted TrueType file is refused (#84).
- `TarReader`: an extended header (`x`, `g`, `L`, `K`) is at most 1 MB and must be
  complete, so a 2^31-byte size no longer reads forever (#54).
- `GrpcServer` keeps serving when it runs out of file descriptors, holds at most
  `maxConnections` connections (1024 by default) and gives a client 10 seconds to send
  its preface (#82).
- The compiler runs on a 512 MB stack and checks its depth as it parses, checks and
  generates C: deep nesting or a long chain (`1+1+...`) is a diagnostic, not a crash
  (#21, #64). An expression nests at most 50000 levels and blocks 1000.
- Macros expand to at most 4000000 tokens and nest 200 deep (#63).
- Generic type arguments nest at most 32 deep (`Array<Array<...>>`), which bounds the
  instances and their names (#83).

### Performance

- Lints and C generation work out what they ask of each expression once: checking a
  40000-term sum took 43 seconds and now takes under a tenth of one.
- `Bytes` appends test for room before anything else: writing a buffer a byte or an
  integer at a time runs about twice as fast.

## 1.21.3 (2026-12-22)

### Security

Fixes to seven reports by @Steiner-254. Building, checking or opening a project you
cloned could run commands its author chose:

- `grav run -- <args>` starts the program without a shell, so an argument holding
  `$(...)`, a backtick or a quote reaches it as it is and runs nothing (#61).
- `grav build` quotes the file and output names it gives the C compiler: a file named
  `` a$(cmd)`cmd`.grav `` (or a `main` in `grav.toml`) runs no command (#62).
- A build uses a cached package only at the commit `grav.lock` pins, and only from a
  cache that is the account's own and not writable by all; with `HOME` unset the cache
  is in the account's home from the password database, never under `/tmp` (#76).
- A source or version in `grav.lock` that would name a folder outside the package cache
  (a part that is `..`, `.`, empty or starts with `-`) is refused (#26).
- `grav lint --fix` keeps its backups in a new private folder (`mkdtemp`) and creates each
  file in it without following links (#77).
- `import` reads only `.grav` files: a diagnostic quotes the imported file's lines, so an
  import of a key, a `.env` or `/etc/passwd` showed what is in it (#66).
- VS Code: `grav.compilerPath` is read from your user settings only, never from a
  workspace's `.vscode/settings.json`, and is limited in untrusted workspaces (#45).

## 1.21.2 (2026-12-19)

### Fixed

- `Async.pending()` right after an `await` could still count the task that had just
  ended.

### Performance

- The loops over arrays that 1.21.1 made up to 13% slower run as fast as in 1.20.0 again,
  and some faster: the C compiler can tell that marking the current line for stack traces
  changes nothing else.

## 1.21.1 (2026-12-19)

### Fixed

- **Programs crashed or lost data in optimized builds with 1.21.0**, most often large
  ones with several maps: a growing `HashMap` wrote past its old table. The C compiler was
  allowed to assume that a method shared by several generic types, or inherited, does not
  change the object its caller holds; it is now told not to (`-fno-strict-aliasing`). The
  hazard was there before 1.21.0, and could give wrong values in other programs too.
  Rebuild what you built with 1.21.0. If you compile the emitted C yourself, pass
  `-fno-strict-aliasing`. Loops over numeric arrays can be some 10% slower.

## 1.21.0 (2026-12-18)

### Fixed

- `HttpClient`: a redirect to another server no longer carries the headers the
  application set (`X-Api-Key`, `Cookie`, `Proxy-Authorization`... on `headers` or
  for one request); only `Authorization` was dropped before. `Accept`,
  `Accept-Language`, `User-Agent`, `Range`, `If-Range` and the body's
  `Content-Type`, `Content-Encoding` and `Content-Language` still go along
  ([#15](https://github.com/venomous-maker/Grav/issues/15), fixed by @Ranjeet2063).

### Security

Reported by @Steiner-254.

- `HttpServer` answers 400 to requests that a proxy in front might read another way
  (request smuggling): more than one `Content-Length`
  ([#9](https://github.com/venomous-maker/Grav/issues/9)), white space before a
  header's colon ([#10](https://github.com/venomous-maker/Grav/issues/10)),
  `Content-Length` with `Transfer-Encoding`
  ([#11](https://github.com/venomous-maker/Grav/issues/11)), lines that end in a bare
  LF ([#12](https://github.com/venomous-maker/Grav/issues/12)), transfer codings other
  than `chunked`, and chunks longer than their size.
- `HttpServer`: a handler's exception or panic no longer reaches the client, which
  gets "internal error"; the message goes to the error output. `showErrors = true`
  puts it back, for development ([#19](https://github.com/venomous-maker/Grav/issues/19)).
- `Cors`: `"*"` with `allowCredentials(true)` no longer allows credentials from every
  site; only origins listed by name get them
  ([#18](https://github.com/venomous-maker/Grav/issues/18)).
- `HttpClient`, `WebSocket` and `Http2Client` refuse a path or method with a control
  character, which could end the request line and start a request of its own; spaces in
  a path are sent as `%20` ([#8](https://github.com/venomous-maker/Grav/issues/8)).
- HTTP/2 and `GrpcServer`: a decoded header list is at most 256 KB
  ([#4](https://github.com/venomous-maker/Grav/issues/4)), a header block at most
  256 KB in 64 frames ([#5](https://github.com/venomous-maker/Grav/issues/5)), and a
  connection has at most `maxConcurrentCalls` (100) calls open
  ([#6](https://github.com/venomous-maker/Grav/issues/6)). A client that hung up at the
  wrong moment could block the server's workers; calls reset before they start are not
  run.
- `HashMap` and `Json.parse`: keys chosen to collide no longer make a map slow. A map
  whose keys pile up switches to a keyed hash; others work, and are ordered, as before
  ([#7](https://github.com/venomous-maker/Grav/issues/7)).
- `Yaml.parse`: aliases may stand for at most 16 MB of text
  ([#13](https://github.com/venomous-maker/Grav/issues/13)).
- `EmailMessage.attach` and `FormData` refuse or escape line breaks and quotes in file
  names and content types; mail names beyond ASCII are sent as `filename*`
  ([#14](https://github.com/venomous-maker/Grav/issues/14)).
- `Markdown.toHtml(source, true)`: no `data:` links, and no SVG as a `data:` image
  ([#16](https://github.com/venomous-maker/Grav/issues/16)).
- `FormData.parse` refuses a boundary longer than 70 characters, which made the search
  slow ([#20](https://github.com/venomous-maker/Grav/issues/20)).

## 1.20.0 (2026-12-16)

### Standard library

- `HashMap`, `Map` and `SortedMap`: `set(key, value)` (the same as `put`),
  `containsValue`, `putIfAbsent`, `update(key, fallback, f)`, `mapValues`, `any`,
  `all` and `countWhere`; `Map` and `SortedMap` also get `filter` and
  `removeWhere`, and `SortedMap` gets `getOrPut`, `putAll`, `floorKey`,
  `ceilingKey`, `lowerKey`, `higherKey`, `pollFirst` and `pollLast`.
- `HashSet` and `Set`: `filter`, `map`, `any`, `all`, `removeWhere`,
  `isSupersetOf`, `isDisjoint` and `symmetricDifference`.
- `Array`: `findLast`, `findLastIndex`, `chunked` and `windowed`; and, as extension
  methods ([array_more](docs/std/collections/array_more.md)), `groupBy`,
  `associateBy`, `associate`, `distinctBy` and `shuffle` for any array, and `sum`,
  `min`, `max`, `sort()`, `sortDescending()` and `binarySearch` for arrays of
  numbers and strings.
- `List`, `LinkedList` and `Deque`: `map`, `mapTo`, `fold`, `findFirst`, `none` and
  `sumBy`; `LinkedList` and `Deque` also `filter`, `any`, `all`, `countWhere` and
  `join`, and `List` `findIndex` and `join`.
- `Str.chars` (the UTF-8 characters of a string) and `Str.endsWithIgnoreCase`.

### Editors

- Completion and hover offer an extension method only for receivers it fits:
  `fn Array<int>.sum()` on an `Array<int>`, not an `Array<string>`; a generic one
  (`fn Array<T>.groupBy<T, K>`) on any `Array`, with `T` filled in. A local set
  from a call with a lambda argument (`let g = words.groupBy(fn(w) { ... })`) is
  typed for completion before the first `grav check`.

### Language

- Extension methods can be generic: `fn Array<T>.second<T>() -> T` adds a method to
  every `Array`, with `T` inferred from the receiver.

### Compiler

- A rebuild copies, checks and generates only the methods of library generic
  instances (`Array<User>`, `HashMap<string, Order>`, a package's `Query<Post>`)
  that the last build of the program used; the others keep their signatures. A new
  call to one adds it on another checking pass, and code that needs one any other
  way rebuilds with every method copied, so programs build and run as before. Your
  own generic classes, instances new since the last build, and first builds are
  copied whole, so errors and warnings are unchanged. Rebuilding the CRM web app's
  C: 1.45 GB to 0.79 GB peak, 11 s to 8 s. `GRAV_LAZY=0` turns it off.

## 1.19.3 (2026-12-16)

### Security

- Markdown safe mode (`Markdown.toHtml(text, true)`) kept a link such as
  `[x](\u{1}javascript:...)`: browsers skip the control character and run the
  script. Safe mode now keeps a link or image address only when it is relative or
  uses `http:`, `https:` or `mailto:` (or is a `data:image/`), reading the scheme
  as browsers do. ([#1](https://github.com/venomous-maker/Grav/issues/1))
- `Xml.parse`, `Yaml.parse` and `Toml.parse` refuse nesting deeper than 512 levels
  with a `ValueError`, as `Json.parse` does: a small deeply nested body ran the
  stack out. A stack overflow on any thread other than the main one (an
  `HttpServer` request, a `Thread`, an async worker) now panics that thread, which
  its recovery point catches as it always did on the main thread, instead of
  killing the process with SIGSEGV. ([#2](https://github.com/venomous-maker/Grav/issues/2))
- `EmailMessage.from`, `to`, `cc` and `bcc`, and `SmtpClient.send`, throw
  `ValueError` for an address holding a control character (CR or LF wrote SMTP
  commands of their own: extra recipients, a whole message), text after
  `Name <addr>`, or a space, `<` or `>` in the address.
  ([#3](https://github.com/venomous-maker/Grav/issues/3))

### Compiler

- A build lets go of the syntax tree, the checker and the generated C before the C
  compiler runs, instead of holding them until it ends: the CRM web app's build
  peaked at 4.4 GB across `grav` and `cc` and now peaks at 3.2 GB (`grav` holds
  57 MB while `cc` runs, from 1.3 GB). The C is the same.

## 1.19.2 (2026-12-15)

- `grav self-update` and `install.sh` no longer stop, saying nothing, when the update
  has more than 15 commits to list.

## 1.19.1 (2026-12-15)

- Compiling a program of many files takes a fraction of the memory and time. Every
  file's `use` lines were kept, repeats too, and each name lookup tried all of
  them: a web app of 740 files held 11 GB and spent 27 s in a checking pass. It
  now holds 1.6 GB and spends 4 s. The C it compiles to is the same.
- `GRAV_TIMES=1` also prints the memory held after each phase (on Linux).

## 1.19.0 (2026-12-15)

### Editors

- Apogee view templates (`*.tpl.html`) in VS Code, Neovim and JetBrains IDEs:
  - **Highlighting:** the template's syntax over HTML's, also in tags, attribute
    values, `<script>` and `<style>`. It follows apogee-view's parser, so CSS's
    `@media`, Alpine's `@click` and `me@example.com` stay as they are.
  - **Errors as you type:** what rendering would stop at, on the line that
    causes it. An `@endsection` that meets an unclosed `@if` names the `@if`.
  - **Go to definition** on the views a template names (`@extends`,
    `@include`, `@each`, `<x-alert>`), clickable in VS Code, and an outline.
  - The checker agrees with apogee-view on 31 cases of good and broken
    templates (`editors/grammar/tests/template-errors.txt`), which
    `tests/grammar.sh` runs.
  - The VS Code extension is 1.20.0.
- The JetBrains plugin (0.14.0) colors `.grav` files with the TextMate grammar
  VS Code uses, which it now carries and registers itself. It replaces a simpler
  lexer that had no `${…}`, raw or `"""` strings, `%{ }%`, or function and type
  names, showed `'a'` as an error, and lost track inside multi-line comments and
  strings while you edited them.
- `tests/grammar.sh` now runs the TextMate tests wherever VS Code is installed:
  it reads the engine from VS Code's `node_modules.asar`. Before, these tests
  were skipped there.

### Fixes

- `HttpClient` could send a request up to three times: when a kept connection
  failed before an answer, it tried again on another, and a timeout counted as
  such a failure. A slow payment API was then paid twice. Now a POST or PATCH is
  sent once, and a timeout is never tried again. GET, HEAD, OPTIONS, TRACE, PUT
  and DELETE are still repeated when the server had closed the connection.
- `HttpClient` looks whether a kept connection is still open before using it, so a
  server that closes idle ones does not make the next POST fail.
- `HttpClient.timeoutMs`, changed between requests, holds for kept connections
  too. They had kept the timeout they were opened with.

### Standard library

- `TcpStream.isIdle()`: whether a connection is open with nothing to read.

## 1.18.1 (2026-12-15)

### Performance

- A new `HashMap` (and so `HashSet`, JSON objects, map literals) allocates no
  table until its first `put`: it reads from a shared, empty, read-only one.
  The first table has 8 slots (not 16). An empty `HashMap<string, any>` takes
  75 bytes instead of 987, an empty `HashSet<long>` 107 instead of 411, and maps
  of 1 to 6 entries about 40% less (613 instead of 1,029 bytes for one);
  larger ones are unchanged. Making and dropping empty maps is 2.2 times as
  fast; putting, getting and removing in a big map, small maps, and JSON
  parsing take the same time as in 1.18.0 (within 1%). In an app keeping 200k
  notifications with a small map each, RSS falls from 325 MB to 225 MB.

### Fixes

- `HashMap.get` (and `map[key]`) of a missing key could return a value that had
  been removed, when its probe landed on the slot that value had held
  (`missing int=1`), and after `clear()` it could return an object already
  released. Emptied slots are now zeroed, so a missing key always reads as the
  zero value.

- Reflection can set a field typed as an interface (`public sink: Sink`):
  `FieldInfo.set` takes an object whose class implements it, or null, and
  refuses anything else with a ValueError. Before, such a field had no setter,
  so a job or a queued event that held one came back from the queue with it
  null, and code had to type it `any` instead.

## 1.18.0 (2026-12-14)

### Features

- `grav build --quick` (also `run` and `test`, or `GRAV_QUICK=1`) compiles the
  generated C with TinyCC: no optimizing, so the C of a framework app with its
  packages (58 MB) compiles in about a second instead of 40 to 70. After an edit,
  the Doitrix CRM rebuilds in 34 s instead of 69 to 75; the rest is grav's own
  front end. The binary is unoptimized (about a third of the speed). Without
  TinyCC, or when it cannot compile a program, grav says so and uses `cc`.
- `install.sh --with-tcc` builds TinyCC (a pinned commit) into
  `PREFIX/share/grav/tcc`, where `--quick` finds it; `grav self-update` keeps it.
  On Windows, `install.ps1 -WithTcc` does the same inside WSL, and `grav.cmd`
  passes `GRAV_QUICK` from Windows into WSL.

### Fixes

- `Decimal` builds with C compilers that have no `__int128` (TinyCC): its 128-bit
  arithmetic falls back to two 64-bit words. With GCC and Clang it is unchanged.

## 1.17.1 (2026-12-11)

### Fixes

- `std/sys/trace` and `std/net/grpc` import what they use, so each checks on its
  own, as an editor checks a library file: they had leaned on an import of all
  of `std` that is gone.

### Performance

- Dates no longer serialize threads on the C library's time-zone lock.
  - `isoUtc()`, `formatUtc()`, `ofUtc()` and parsing a time with a zone work in
    UTC by arithmetic instead of `gmtime_r` and `timegm`, which take glibc's
    process-wide lock.
  - Local dates (`of()`, `parse()` without a zone, and so every `DATETIME` a
    database returns) no longer call `mktime`, which checks `/etc/localtime`
    with a `stat` on every call while holding that lock. They use the fields as
    UTC less the zone's offset then, found with `localtime_r`. The results
    match `mktime` for every time that exists once; for a time a daylight-saving
    change skips or repeats, both answers are valid.
  - In a CRM listing 25 contacts a page on 8 threads, date work went from about
    a quarter of each request (mostly waiting on the lock) to a few percent.

## 1.17.0 (2026-12-11)

- **`Context`: cancellation and deadlines that end waits** (`std/concurrency`).
  `Context.withTimeout(ms)`, `withDeadline(atMs)`, `withCancel()` and
  `background()`, with children that end with their parent. Channel `receive`
  and `send`, `WaitGroup`, `CountDownLatch` and `Semaphore` waits, futures
  (`awaitWithin`), sockets (`TcpStream.connect(host, port, ctx)`,
  `setContext`) and `HttpClient` (`get(url, ctx)`, `request(..., ctx)`,
  `send(..., ctx)`) take one and end with `CancelledError` or `TimeoutError`;
  other work calls `check()`. `Pool.acquire(ctx)`, `Retry.callWithin` /
  `runWithin`, and HTTP servers: `req.context()` (made only when a handler
  asks) ends at `server.requestTimeoutMs`, or when `stopAndWait` cancels the
  requests still running after its grace period. A context is about 150 bytes; a wait that does
  not block costs nothing more with one, and plain reads and writes are as fast
  as before.
- **Tracing** (`std/sys/trace`, with `std/net/otlp`). `Tracer`, `Span`
  (attributes, events, status) and a current span per thread, so spans nest.
  W3C `traceparent` propagation (`SpanContext.parse`), sampling by trace id
  that children follow, and a bounded queue exported in batches by a
  background thread (spans are dropped, never waited on). Exporters: memory,
  log and `OtlpExporter` (OTLP/HTTP JSON to an OpenTelemetry collector,
  configured by the `OTEL_*` variables). `server.trace(tracer)` records a span
  per request, named by its route, continuing the caller's trace; `HttpClient`
  makes a client span and sends `traceparent` inside a span of
  `Tracer.global()`. With no exporter a span costs about 6 ns; a server
  tracing every request answered about 8% fewer requests in an `ab -k` test.
- **Brotli and Zstandard** (`std/data`): `Brotli.compress` / `decompress` and
  `Zstd.compress` / `decompress` (several frames too), using the system's
  libbrotli and libzstd, loaded the first time they are used. Decompression
  keeps a size limit. HTTP servers with `compress(true)` answer with the
  first coding in `server.encodings` (`zstd`, `br`, `gzip`) the client
  accepts; `HttpClient` asks for and decodes all of them. Serving a 10 KB JSON
  response to clients that accept zstd: 2.9 times the requests per second of
  gzip, and 13% fewer bytes. Responses that could be compressed now always
  carry `Vary: Accept-Encoding`.
- **gRPC** (`std/net/grpc`). `GrpcServer` (h2c) and `GrpcClient` (h2c or TLS)
  make unary calls as protobuf bytes, or as JSON through a `.proto` schema with
  no code generation. Statuses arrive as `GrpcError`. Deadlines travel as
  `grpc-timeout` and become the call's context. Metadata goes both ways, with
  trailers. Calls run on a shared worker pool, answers keep to HTTP/2 flow
  control, `stop()` cancels running calls and closes connections, and calls
  are traced when the server or client is. About 43,000 calls a second with
  eight clients, and flat memory.
- **Fix: every `async` call leaked its task record.** A `Future` was a bare
  pointer, so the record and its result (about 185 bytes, plus whatever the
  result held) stayed unless the program called `free(future)`, which a call
  whose future is dropped could never do. Records are now counted: they go with
  the last `Future` and the pool's hold. Awaiters that run a queued task
  themselves take it off the queue, and idle workers free results that were
  handed back to them. 500,000 awaited calls grew memory by 1 MB, not 275 MB,
  and ran about 20% faster. `free(future)` now only waits.
- **Fix: an `async` call leaked its arguments.** The task kept a reference to
  each object, string or closure it was given and never let go of it, awaited
  or not. It now releases them once the body has run.
- **Fix: `Http2Client` waited for delayed ACKs.** Its connections now set
  `TCP_NODELAY`, because a request's HEADERS and DATA frames are separate small
  writes. A request–answer round trip on a local gRPC call went from about
  45 ms to about 0.2 ms.
- **Editors: files in a Grav checkout use the checkout's library.** Its tests
  and examples were checked against the installed library, so anything the
  checkout added (such as `Context`) showed as unknown in VS Code, Neovim and
  JetBrains. The compiler now does the same.
- **Fix: `"${x}"` on its own, for a float `x`, returned freed memory** when a
  function returned it, so the caller saw another value.

## 1.16.2 (2026-12-11)

- **Editors no longer report "duplicate type" in the standard library's own
  files.** Opening a checkout of Grav in VS Code (with grav installed) checked
  `lib/concurrency/thread.grav` against the installed library, which declares
  `Thread`, `Exception` and the rest again (and with its own copy changed,
  reported names as missing). A file inside a standard library is now compiled
  with that library, and the editor index (VS Code, and the language server
  Neovim and JetBrains IDEs start) resolves its imports there too: go to
  definition and hover land in the copy being edited, not the installed one.

## 1.16.1 (2026-12-11)

- **Rebuilding a program that is running reuses the cached build.** Linux
  will not write over a running executable, so copying the cached binary out
  failed and the build started over with a full C compile (20 s for a small
  server, minutes for a large one, every time the server was left running). The
  copy is now renamed into place; the running program keeps its old file.
- The whole-build cache key leaves out `-o`'s value (building the same program
  to another path skips the front end too) and takes in `GRAV_BIASED`,
  `GRAV_PRUNE` and `GRAV_FOLD`, which change the C (with them, a build could be
  handed a binary made without them).

- **Cycles are collected in programs with threads.** The cycle collector ran
  only while a program had one thread, so a server kept every reference cycle a
  request left behind (two objects that refer to each other: about 750 bytes a
  request in a test, 600 MB after 800,000). It now stops the other threads for
  a moment, each at its next safe point (a turn of an HTTP loop, a wait for a
  lock, a connection, a channel or a sleep, the end of a statement), collects,
  and runs the garbage's destructors after they resume. A thread that does not
  stop within 50 ms (a long call into C) makes it let them go and try later.
  The test server stays at 61 MB; a route without cycles is as fast as before.
- The collector also lists what freeing a cycle lets go of: a live object held
  by that cycle and by another one was never collected afterwards.
- Each thread compacts its list of candidates every 4,096 entries, freeing the
  ones that died since: a collection, which stops every thread, comes only when
  enough live candidates remain (with Apogee Telescope on, the CRM stays at
  77 MB, where it grew past 137 MB).

- An HTTP server no longer keeps about 5 KB of every connection it closed (an
  Apogee app behind a proxy that opens one per request: 450 MB per 90,000).
  The thread accepting connections owns them, and it waits in `accept()`,
  where nothing it owned and others let go of was freed. Accepting a
  connection and receiving from a `Channel` are now safe points, as sleeping is.

## 1.16.0 (2026-12-10)

- A server's memory no longer grows with every request. An object one thread
  made and another let go of (a field another thread replaced, say) waits for
  its owner to free it at a safe point, and an HTTP event loop never reached
  one: an Apogee app kept about 80 bytes a request (180 MB after 2 million).
  The loop now passes a safe point on every turn, and so does every sleep.
  `Thread.safePoint()` gives one to other threads that never end or await.
- Faster builds of large programs. The CRM backend (56 MB of C) took 45 s from
  Grav to C on every build, 14 s now (22 s the first time):
  - C generation checked every class against every other to find overridden
    methods: 27 s, 2.7 s now (the same C).
  - Inferences made inside generic instances are kept between builds, so an
    edit needs one checking pass, not two.
  - `GRAV_TIMES=1` also times reading the imports, the lints, C generation
    and writing the C.
- `install.sh` installs a release's **prebuilt grav** (Linux x86_64 and arm64,
  checked against its SHA-256) in seconds, instead of building it, when run
  outside a checkout; `--from-source` builds anyway, `--binary` insists, and
  `GRAV_RELEASES_URL` names a mirror. `grav self-update` updates a prebuilt
  install by downloading the next release. Releases carry the binaries from
  now on (the `binaries` workflow).
- `tools/setup-grav`: a GitHub Actions step that installs grav (prebuilt, else
  built and cached), its optional libraries, and caches the packages.

- An uncaught exception in a release build (no stack trace) says where it was
  thrown: `thrown at src/app.grav:42` after the message.
- `Exception.thrownAt()`: where it was first thrown ("file:line"), in release
  builds too, so a handler can log it. A rethrow keeps the first place; an
  exception never thrown gives "".

## 1.15.3 (2026-12-09)

### Fixes

- A package that two dependencies pin at different versions is now one copy,
  the newest of the pins, everywhere. Before, `grav install` and `grav add`
  kept whichever pin they met first or last, and the compiler loaded the
  version of whichever dependent it read first: an app on apogee-framework
  0.4.4 (apogee-routing 0.3.2) and apogee-modules 0.2.3 (apogee-routing 0.3.1)
  got the older `Router`, without `mount`, while its grav.lock said 0.3.2.
  The compiler now uses the version the program's grav.lock holds for a
  package the program reaches only through others; the editors' go to
  definition does the same.

## 1.15.2 (2026-12-09)

### Fixes

- Inside a generic method, a call whose type arguments are inferred now gets
  them per instance of the method. Before, the first instance's answer was
  used for every other: in `static fn count<T>(xs: Array<T>) { return
  items(xs).size() }`, `count(strings)` after `count(ints)` failed with
  "expects Array<int>, but got Array<string>". (Generic classes and free
  functions were not affected.)

## 1.15.1 (2026-12-09)

### Fixes

- A package's `import { A } from "..."` no longer reaches the programs that
  import the package. Written at the top of a file that keeps its code in
  namespaces, it now holds in those namespaces only. Before, it acted as a
  `use x.A` for the whole program and outranked the program's own `use y.*`:
  with the 1.15.0 Apogee releases (whose library code names its imports),
  `new RateLimiter()` in an app meant grav-cache's, not apogee-routing's.

## 1.15.0 (2026-12-09)

- Editors (VS Code extension 1.19.0, the Neovim plugin and the language
  server): go to definition resolves a name the way the compiler does, with
  the standard library's names last; hovering `use` and `from` explains the
  rules and the new lints. Diagnostics follow the unsaved text while you type;
  lints with a fix are quick fixes, and any lint can be allowed on its line;
  completion offers names not imported yet and adds the import.
- New lints: `arena-loop` (an `arena` holding only a loop keeps every round's
  garbage until the loop ends) and `empty-arena`. `// allow(unused-import)`
  keeps an import quiet, and editors offer it as a quick fix.
- `grav check --stdin-for FILE` checks standard input as FILE (its imports from
  disk); `--json` diagnostics carry a lint's `fix`, and an unused import's fix
  removes its line.
- `grav fmt` breaks lines longer than 100 columns (`--width N`; 0 never): after
  `;`, `+`, `&&`, `||`, `??` or `,`, at the outermost depth, never inside type
  arguments, strings or comments; the rest goes one level in.
- New lint, `explicit-imports`: a package's library code that brings another
  package in whole (`import "grav-db"`, which is `use db.*`) is told which names
  it uses, and `grav lint --fix` writes them (`import { Connection, Pool } from
  "grav-db"`), so a name a dependency adds later cannot change the package's
  meaning. Programs and tests are not affected.
- `tests/ecosystem.sh`: every package next to the checkout (`../modules`,
  `../frameworks/*`) tested with this compiler, its dependencies installed
  first.
- Fixed: a class the standard library added hid a program's or package's own
  class of the same name. 1.14.0's `std.text.Locale` and
  `std.concurrency.Pool<T>` broke code that got `Locale` or `Pool` from its own
  `use x.*` or from a package (apogee-lang's `Locale`, grav-db's `Pool`: "unknown
  type 'Pool'" across the Apogee packages). The standard library's names now come
  after every other namespace brought in whole, so a name std adds never hides one
  a program already uses; std's stays reachable by its full name.
- New warning, `ambiguous-use`: two namespaces brought in whole (`use a.*` and
  `use b.*`, or two packages) both have a name the code uses. The first one's is
  taken, as before; the warning, at the second `use`, says which and how to choose
  (`use a.Name`). `// allow(ambiguous-use)` keeps it quiet.
- `grav self-update` (and `--check`) compare the installed grav with its
  checkout, not just the checkout with the remote. A grav installed from your
  own checkout, which you have since pulled or committed in, was reported up
  to date while it was older; now `--check` lists the commits it is missing
  and `grav self-update` rebuilds it.
  A checkout with commits not pushed yet is reported as ahead of its remote
  instead of "an update is available … 0 commits".
- Fixed a use-after-free with struct and fixed-array parameters: a function
  that changed something inside one (`p.name = ...`, `xs[0] += ...`, a struct
  method that assigns `self`'s fields, or the same in a lambda) released the
  caller's strings and objects, which the caller then read. Such a parameter now
  takes references of its own first, as an assigned string parameter does; the
  caller's value is never changed.
- `s = s + ...` and `s = "${s}..."` append the same way as `s += ...` (in place
  while `s` holds the only reference to its string), for a variable or a field
  path, when nothing on the right can change `s`: 160,000 appends, 12 s before,
  4 ms now.
- `s += x` on a string no longer copies the whole string each time. While the
  variable (or field) holds the only reference to its string, `x` is written
  after the old text in the string's own memory; once anything else holds the
  string too, `+=` makes a new one as before, so no other holder ever sees a
  change. An interpolation or `+` chain on the right is appended piece by piece
  without becoming a string first. 160,000 appends: 22 s of CPU before, 0.04 s
  now, with the same peak memory.
- New `arena { ... }` block (`arena` is a keyword only before `{`, so existing
  names are unaffected): objects `new` creates on the thread while it runs come
  from a scoped region that is given back together. Behaviour is unchanged —
  counts, destructors and `weak` work as usual, an object still referenced after
  the block keeps its memory until it dies, and the block is closed on every way
  out, exceptions included. Programs without an arena compile exactly as before.
  See [Memory](docs/learn/15-memory.md#arenas).
- `--sanitize` and `--race` builds now keep the language's null-reference
  rule: using a null reference panics (and `Panic.recover`, tests and `try`
  regions recover from it) instead of the sanitizer aborting the program. Every
  other bad access is still handed to the sanitizer for its full report.
- Fixed a memory leak in `Thread`: a thread that was started and never joined
  (`Thread.spawn(...)` with a `WaitGroup`, say) kept its stack — 8 MB of
  address space each — for the rest of the program, so a program starting such
  threads over time ran out of memory. Threads now run detached and `join()`
  waits on a record of its own. Several threads may now also join the same one.
- Fixed `BloomFilter.approximateCount()` losing counts when several threads
  `add` at once: the counter is now updated atomically, like the bits.
- Fixed a data race in reference counting (programs with threads): reading
  which thread owns an object raced with that thread giving it up. The answer
  was right either way, but the read is now atomic; `--race` reported it.
- `Str.split` no longer slows to quadratic time in `--sanitize` and `--race`
  builds (the sanitizers' `strstr` measures the whole rest of the text on each
  call): splitting a 1 MB text under `--race` went from 49 s to 0.1 s.
  Regular builds are unchanged.
- Fixed `Mem.sizeOf` on a `HashMap` whose keys and values share one buffer: it
  asked the allocator for the size of a pointer into the middle of that buffer,
  and so reported a wrong size.
- Fixed a use-after-free: a string field passed to a method that reassigns that
  field (`s.rename(s.name)`, where `rename` sets `self.name`) was passed without
  holding it, so the method could read the freed string.
- Fewer reference-count operations: indexing a field (`self.cells[i]`), operator
  methods and statements whose calls cannot release anything no longer hold the
  field's object for the call. The analysis behind this now also understands
  methods that throw (e.g. a bounds check) and create plain objects, and covers
  operator methods, `for` loops over objects and property getters, which it
  previously did not look into. A grid simulation runs ~26% fewer instructions.
- `new` zeroes objects with a `memset` the C compiler can see, so it drops the
  zeroing of fields the constructor sets (~3–5% less CPU on allocation-heavy code
  with gcc).
- `grav --help` now lists `bench`, `--version` and the package commands' options,
  and `grav bench` with no file explains what is missing.

- More temporaries live on the stack: the escape analysis no longer treats a field
  read such as `self.x` inside a `new T(...)` constructor argument or a `T { ... }`
  struct literal as letting the reference escape (it passes a value, not the
  reference). A short-lived `new` object used as a method receiver in a chain — e.g.
  `new Vec(a, b).add(c)` — is now allocated on the stack when it does not escape,
  removing a heap allocation, a reference-count pair and an autorelease-list entry
  per occurrence. A reference that genuinely escapes (passed bare to a constructor
  or stored bare in a struct that keeps it) still stays on the heap. Behaviour is
  identical.
- Smaller objects: the per-object method-table pointer is dropped from classes that
  are never polymorphically dispatched (standalone classes whose methods are always
  called directly), shrinking each such object by 8 bytes and speeding up
  allocation- and memory-bound code. Classes that are dispatched, or that take part
  in an inheritance tree, keep the pointer, so virtual-call speed is unchanged.
  Behaviour is identical.
- Biased reference counting. In a multithreaded program, the thread that owns an
  object now updates its reference count without atomic instructions; only other
  threads use atomics, queuing the object back to its owner to reconcile a
  cross-thread release. An object touched only by its creating thread therefore
  pays no atomic cost even while other threads run, while objects shared across
  threads stay correct (validated under ThreadSanitizer). Objects a `weak`
  reference may point at keep a fully atomic count so weak loads stay safe.
  Behaviour is unchanged. Biased counting is enabled only for programs that can
  start a thread (they use `async`, generators or `Thread`); a program that never
  starts a thread keeps the smaller object header and the plain reference-counting
  fast path, so it pays nothing — in memory or speed — for a capability it does
  not use.
- Escape analysis for stack allocation. An object created with `new` that the
  compiler can prove never escapes its function — not returned, stored in a field,
  global or collection, captured by a closure, or passed anywhere that keeps it —
  is placed on the C stack instead of the heap, with no allocation and no
  reference-count traffic for the object itself. Covers objects held in a local
  and non-escaping temporaries, including classes with reference fields, a
  destructor or a single base class (disposed in place at scope end); borrowed
  arguments and reference-returning methods no longer force an object onto the
  heap. Behaviour is unchanged: destructors still run at the same points.

## 1.14.0 (2026-11-28)

- Twelve standard-library modules, each with a page under docs/std and tests checked against a
  reference implementation where there is one:
  - `std/text`: `Html` (escape, unescape, strip tags) and `HtmlSanitizer`, an allow-list sanitizer
    for HTML from users, done as one pass in C. `Template`: Mustache templates over `JsonValue`,
    HTML-escaped by default, compiled once and safe to render from many threads. `Diff`: line,
    word and character diffs (Myers' linear-space algorithm, in C), with unified output that matches
    `diff -u` and `<del>`/`<ins>` HTML. `Locale`: numbers, money (`KES 1,234.50`), dates and CLDR
    plural rules for English (many regions), Swahili, French, German, Spanish, Portuguese, Italian,
    Dutch, Russian, Japanese and Chinese.
  - `std/types`: `BigInt`, integers of any size with Karatsuba multiplication, Knuth division,
    `modPow`, `modInverse`, Miller–Rabin and product-tree factorials.
  - `std/concurrency`: `Pool<T>` for connections and buffers: a size cap with waiting and timeouts,
    health checks after idle time, idle eviction, discard, and per-thread affinity.
  - `std/sys`: `MetricsRegistry`, with lock-free counters, gauges and histograms (with labels) and
    the process's memory, CPU, threads, open files and GC backlog, in the Prometheus text format.
  - `std/data`: `Image` reads and writes PNG (every colour type, depth and interlacing; adaptive
    filters, as fast as Pillow) and JPEG (through libturbojpeg, loaded on first use, EXIF orientation
    applied), with Lanczos/bicubic resizing, thumbnails, cover crops, rotation and conversion.
    `QrCode` encodes QR codes, versions 1 to 40, matching python-qrcode module for module, as SVG,
    PNG, an Image or terminal text. `PdfDocument` writes PDFs: the standard fonts with real metrics,
    embedded TrueType fonts for any script, wrapped and justified text, shapes, images, vector QR
    codes, links, and tables that continue onto new pages. `ProtoSchema` encodes and decodes
    Protocol Buffers from a `.proto` file as JSON values (byte-identical to Google's runtime), and
    `ProtoWriter` and `ProtoReader` handle the wire format by hand.
  - `std/net`: `Dns` and `DnsResolver` query name servers directly for SRV, TXT, MX, A, AAAA, CNAME,
    NS, PTR and CAA records, over UDP with EDNS0 and over TCP for truncated answers, cached by TTL.
- `Bytes.appendUintLE` and `Bytes.readUintLE` write and read little-endian integers.

## 1.13.4 (2026-11-26)

- std/net: multipart bodies are split without `memmem`, which glibc before 2.38 (Debian bookworm's)
  hides from C11 programs: GCC took the undeclared call to return an `int`, so on 64-bit machines the
  pointer it found was truncated (a crash or a wrong match when parsing a form upload). Unix sockets
  build where `SOCK_CLOEXEC` is missing (macOS), as TCP ones already did.

## 1.13.3 (2026-11-26)

- `grav cache` shows how much the build cache holds (built programs, GCC's link-time partitions,
  inferred type arguments) and `grav cache clean [binaries|lto|infer]` empties it. GCC's partition
  cache is capped at 1024 entries (`GRAV_CACHE_LTO_ENTRIES`) instead of GCC's 2048, which for a large
  program reached several GB.

- In a terminal, `grav build` (and `run`, `test`) says which stage a long build is in (reading the imports,
  turning the program into C, compiling the C) once that stage has run for two seconds, and how long the
  build took. A large program spends a minute or two in each stage and printed nothing until it was done,
  which looked like a hang. Off when stderr is not a terminal and with `-v`.

## 1.13.2 (2026-11-26)

- The unused-import warning (and `grav lint --fix`) no longer flags an import that provides a concrete subclass
  of a decorated class: reflection (`ClassInfo.all`) finds such classes without their names being written, so the
  import is what puts them in the program (an app's `import "../modules/all.grav"`, a package's plugins).

- `--sanitize` builds of large programs are optimized on every core (`-flto=auto`), like normal builds: an
  app of about 66 MB of generated C (an Apogee app with every module) went from a single-threaded compile of
  over 18 minutes and 3.5 GB to about 5 minutes. GCC's `-Wstringop-overflow` false positive on string headers,
  which only cross-program inlining triggers, is silenced in those builds.

- Generic instances over class types share their methods: `Array<User>` and `Array<Order>` compile most
  methods to the same code, so it is written once and the other instances call it (`GRAV_FOLD=0` writes every
  copy). Stack traces through a shared method name the instance with `*` (`std.collections.Array$*.push`).
  `#line` directives name the file only when it changes. The 66 MB app above now emits about 50 MB of C.

## 1.13.1 (2026-11-26)

- std/net: the HTTP server splits paths with standard C (`strcspn`), so programs build with compilers that hide GNU extensions such as `strchrnul` (Debian bookworm's gcc 12).

## 1.13.0 (2026-11-25)

### Tools

- **`grav lint --fix`** applies the lints' meaning-preserving fixes to your own
  files, round by round, and undoes a round that breaks the build.
- New lints: **unused-private** (members), **unused-parameter** (protocol hooks
  such as `compareTo` and `hashCode` excepted) and **empty-catch** (a comment in
  the block says it is meant).

### Standard library

- **Data:** `JsonMap` (JSON straight into objects and back), `JsonSchema`
  (compiled schemas, and a schema from a class), `Yaml` (YAML 1.2), `MsgPack`,
  `Base32`, `Hotp` and `Totp`, `Uuid.v7` and `Ulid`, streamed `GzipWriter`/
  `GzipReader` and `TarWriter`/`TarReader`.
- **Text:** `Markdown` (to HTML, with a safe mode for users' text, and to plain
  text), `Unicode` normalization (NFC, NFD, NFKC, NFKD), and `Str.indexOf(s, sub,
  from)` and `Str.split(s, delim, limit)` overloads.
- **Concurrency:** `LruCache` (bounded, thread-safe, with expiry), `Retry`
  (exponential backoff with full jitter and a deadline), and the rate limits
  `TokenBucket`, `TokenBuckets` and `SlidingWindow`.
- **System:** `Cron` expressions (next, previous, due), `Process.executable()`.
- **Network:** `Http2Client` (HTTP/2 over TLS, many requests at once on one
  connection), and TLS ALPN (`Tls.connect` with protocols, `Tls.offer`,
  `Tls.protocol`).
- **Collections:** `BloomFilter`.
- **Memory:** `Mem.sizeOf`, `deepSizeOf` and `describe`: what a value uses at run
  time, following what it refers to.

### Faster

- The JSON parser reads members straight into storage (about 3x faster);
  `Str.splitN` runs in one pass (about 4x); `toString` and `join` on collections
  are linear (they were quadratic).

### Fixed

- JSON strings with a raw control character are an error, as JSON requires.
- `LruCache` entries put with their own time to live expire in a cache that has
  none.

## 1.12.0 (2026-11-24)

### Standard library

- **Crypto** (`std/data`, through the system's OpenSSL): SHA-1/256/384/512 and
  HMAC, secure random bytes, constant-time comparison, AES-GCM, RSA/ECDSA/
  Ed25519 keys (generate, sign, verify, PEM, JWK) and scrypt password hashes.
- **JWT**: HS, RS, ES and EdDSA tokens and key sets (JWKS); the key decides
  the algorithm, so `none` and algorithm confusion are refused. Interoperates
  with PyJWT both ways.
- **TOML** (matches Python's tomllib), **ZIP** (CRC-checked, size-limited,
  safe extraction), **XML** (DTDs refused), **MimeType** and **Semver** (npm
  ranges).
- `OS.loadAverage()`, `memoryTotal()`, `memoryAvailable()`, `uptime()`.
- `Process.onSignal` and `onShutdown`: handlers run as ordinary code; a second
  SIGINT or SIGTERM ends the program at once.
- `Dir.glob` with `**`, and `FileWatcher` (created, modified, deleted).
- `ThreadLocal<T>` (about 30 ns a get, no lock at any thread count) and
  `ConcurrentMap<K, V>` (16 shards); `AtomicLong`, `AtomicBool`.
- `DateTime.isoUtc`, `isoLocal`, `formatUtc`, `ofUtc`, `httpDate`,
  `parseHttpDate`.
- `Str.indexOfAny`, `lastIndexOfAny`; `Str.charAt` makes one call, not two;
  `Base64.encodeBytesUrl`.

### Language and tools

- `grav bench` and `bench "name" { ... }` blocks: timed in sized batches
  (median, fastest, runs per second); `grav test` skips them.
- A `binary` value indexes as bytes (`b[i]`, checked), as a string does.
- Lint `slow-char-at`: `s[i]` for `Str.charAt(s, i)`.
- Editors: the VS Code extension 1.17.0 and JetBrains plugin 0.11.0 know `bench`.

### Fixes

- `Thread.sleepMs`, `Async.sleepMs` and `Process.sleepMs` no longer end early
  when a signal arrives.

## 1.11.0 (2026-11-21)

- `grav check` and the build warn about unused imports: an import nothing in
  its file names (`// allow(unused)` after it keeps it quiet).
- Lints: warnings for code that is probably a mistake (`a == a`, `x = x`, code
  after a `return`, an empty `if`, a `?:` with the same value twice) or has a
  plainer form (`ok == true`, `c ? true : false`, `!(a == b)`, `!!x`,
  `xs.size() == 0`, `x = x + y`, `let x = e; return x`, a range loop that only
  indexes, `else { if }`, a cast or `str()` that changes nothing), each with a
  suggested fix. For the program's own files; `// allow(name)` on a line.
- `grav fmt` lays out a declared function's one-line body as a block.

## 1.10.1 (2026-11-21)

### Fixes

- The cycle collector disposes of a dead cycle's objects in order, an object
  before the objects it holds, as plain reference counting would: a destructor
  no longer finds what its object holds already torn down. (A database
  connection pool caught in a cycle crashed or corrupted memory when its
  connections' destructors walked their statement caches.)
- A bad memory access other than a null reference or a stack overflow ends the
  program at once with its report, in tests and recovery regions too:
  unwinding from it freed memory and could hang, when the fault was inside
  `malloc`.
- `grav install` after a dependency's version was changed by hand in
  `grav.toml`: the old version's commit from `grav.lock` is no longer checked
  out and filed under the new version's name, and a cached package folder that
  is not at its tag (left by an older grav) is fetched again.

## 1.10.0 (2026-11-20)

### Language

- **Generic local functions use the block's variables**: `fn join<T>(a: T, b: T)`
  inside a block can read the variables declared before it. Each call passes
  their values (hidden leading parameters), so it cannot assign them; a call
  where one of them is shadowed by another variable of that name is an error.
- **Tuple patterns in `match`**: `case (0, y) if y > 1:`, `case (_, "go", 1..=3):`,
  nested `case ((a, 2), s):`, several patterns per case (`case (0, _), (_, 0):`)
  and `case _:`, on a `Pair`, `Triple` or `Quad`; `match (a, b)` matches the
  tuple of the two. A case after one that matches every tuple is an error, and
  a tuple `match` used as a value needs one.

### Tools

- **`grav fmt` lays code out**, not only indents it: spacing within lines
  (operators, commas, colons, keywords and their parentheses, `} else {`), and a
  `{ a; b }` on one line becomes one statement per line. `<`/`>` in type
  arguments, map literals, preprocessor lines and wider gaps (alignment) are
  kept; continuation lines lined up under a bracket keep their place. It only
  changes whitespace, line breaks and the `;`s it splits at; formatting its
  result again changes nothing.
- Editors (VS Code extension 1.16.0, the language server): a tuple pattern's
  names have their types in hovers and inlay hints. `grav check --types` no
  longer lists the compiler's hidden locals.
- Generated C builds without warnings under Clang (`CC=clang`), and the
  compiler builds with `clang++`; it finds its own executable on macOS too, and
  the networking library falls back where macOS lacks `SOCK_CLOEXEC` and
  `MSG_NOSIGNAL`. (Untested on a Mac.)

### Standard library

- `StringBuilder.appendInt` writes the digits straight into the buffer instead
  of making a string of them; `Json.parse` of a small document no longer sets up
  its shared-key table (about 16% faster for a three-field object).

### Fixes

- `grav fmt` keeps the lines of a `"""` string as they are (it re-indented
  them, changing the string), and no longer indents the line after a `"""`
  string or a multi-line `%{ %}` block as a continuation.

## 1.9.0 (2026-11-20)

### Standard library

- More things can be walked one at a time instead of read whole:
  `File.lines()` and `FileReader` (a file's lines), `IO.lines()` (standard
  input), `Dir.entries(path)` and `Dir.files(path)` (a directory's names, and
  every file under it), `Regex.findEach(text)` (matches found as they are asked
  for), and JSON values (`for (item in json)`, `for ((k, v) in obj.entries())`).

### Fixes

- A class in a namespace can implement a generic interface of a type from that
  namespace (`class Items implements Iterator<Item>` in `namespace shop`).

## 1.8.0 (2026-11-19)

### Language

- **Generic methods in interfaces** (and traits, with default bodies): calls
  through the interface reach each implementing class's own copy for the type
  arguments the program uses.

### Build speed

- **Large programs compile several times faster.** The front end is about four
  times faster (name lookups are cached, and AST node tests are a pointer
  comparison instead of `dynamic_cast`), and GCC optimizes a large program's C
  on every core (`-flto=auto`). The example shop app (framework and all its
  packages, 1.5 million lines of C) went from 7 minutes to under 1.5.
- **Edits rebuild faster**: generated C no longer changes outside the code that
  changed (temporaries are numbered per function, lambdas and call adapters are
  named after where they are, and a build's C names itself the same way each
  time), and GCC 15+
  keeps its optimized partitions between builds (`-flto-incremental`). Editing
  one function of the example app rebuilds it in about 40 seconds.
- **One front-end pass instead of three** for most edits: inferred generic type
  arguments are kept between builds and reused for every function and method
  whose text (and the program's declarations) is unchanged. `grav check` of the
  example app after an edit inside a function: about 4 seconds instead of 9.
- **Less generated C**: functions nothing can reach (most methods of generic
  instances) are left out; the example app's C is 60% smaller, and `-Og` builds
  of it compile about 27% faster. A build to a new output path reuses GCC's
  optimized partitions too.
- **A build cache** (`~/.cache/grav/builds`): building, running or testing a
  program that has not changed reuses its binary in a fraction of a second; a
  change that leaves the generated C the same skips the C compiler. `GRAV_CACHE`,
  `GRAV_BUILD_CACHE=0`, `GRAV_CACHE_MAX` and `GRAV_LTO` control it.

### Fixes

- A generic method's type bounds (`fn m<T: Named>(...)`) are checked: a call
  with a type that breaks them is an error at the call, instead of an error
  inside the method body (or in an unrelated class with a method of that name).

## 1.7.0 (2026-11-19)

### Breaking changes

- The standard library **throws exceptions instead of panicking** on misuse:
  `IndexError` (an index out of range), `StateError` (`pop` on an empty
  container, `unwrap()` on `Err`, a closed channel), `NotFound` (`Map.get` of a
  missing key), `ValueError` (a sort comparison with no order). An uncaught one
  prints `uncaught exception: ...` instead of `panic: ...`, and a broad
  `catch (e: Exception)` now catches them.
- `for (x in v)` on a class with both `get(i)` and `iterator()` uses the
  iterator: a `LinkedList` loop is O(n) instead of O(n²), and a map with `int`
  keys is walked by its entries instead of by index.
- Maps hand out `Entry<K, V>` values (fields `first` and `second`) instead of
  `Pair<K, V>` objects when walked.
- `case 1:` followed directly by another `case` is an error; write `case 1, 2:`.
- String fields start out empty instead of null.

### Language

- **Iterators**: `for (x in v)` walks anything with `hasNext()`/`next()`, or an
  `iterator()` that returns one; std `Iterator<T>` and `Iterable<T>`;
  `for ((k, v) in map)` on `HashMap`, `Map` and `SortedMap`, allocating nothing
  per entry.
- An interface method may be implemented with a narrower return type.
- A `case` runs every statement up to the next `case`, without braces.
- Nullable types `T?` with `x!`, `x ?? y` and narrowing after null checks.
- Default values and named arguments; methods as values; spreading an array into
  a variadic parameter (`sum(...xs)`).
- `match` with guards, ranges, tuples and destructuring, and as an expression;
  enum members with values; exhaustiveness warnings for `switch` on an enum.
- Struct methods; slices `s[lo..hi]`; labeled `break`/`continue`; local
  functions; self-recursive lambdas.
- Literals: raw `r"..."` and multi-line `"""..."""` strings, character literals,
  hex/binary/separated numbers, format specs in interpolation (`${x:.2f}`),
  collection and map literals that take their type from context.
- Operators: `obj[k1, k2]` with several keys, compound assignment through
  `operator[]`, comparisons from `operator<`; strings and enums are ordered.
- Generics: bounds, static members of instances, inference through interfaces,
  `Self` in classes and generic statics.
- Classes: inherited constructors, `get`/`set` properties, weak fields, traits
  with fields and statics, decorators with named arguments, field initializers.
- Built-ins: `long(x)`, `byte(x)`, `double(x)` conversions, `nameof(T)`,
  `reflect(Class)`.
- **Closures can assign the variables they capture.** A variable a lambda
  assigns is shared (a heap cell) by the function and all its lambdas, so
  `let n = 0; xs.forEach(fn(x: int) { n += x })` works and counters outlive
  their function. Variables lambdas only read are still copied when the lambda
  is made.
- **Generators**: a function or method returning `Iterator<T>` can `yield`
  values one at a time; `for` loops walk it, and a loop that stops early ends it
  (its `finally` blocks run). Each value costs a thread switch.
- **`if` and `try` as values**: `if (c) a else b` (with `else if` chains) and
  `try value catch fallback` / `catch (e: T) fallback`; branches may be blocks
  whose last line is the value.
- **`async` methods**, static ones included.
- **`private constructor`**: only the class's own code can call it.
- **Extension methods**: `fn Point.norm() -> float { ... }` adds a method to a
  class, struct, interface or built-in type (`fn int.twice()`,
  `fn Array<int>.total()`) from outside it; `self` is the receiver. A type's own
  method of the same name wins.
- `type`, `typedef`, `trait`, `match`, `export` and `uses` can name locals,
  parameters, loop and catch variables.
- **Nested types**: a class, struct, enum or interface declared inside a class
  body; `Inner` inside the class, `Outer.Inner` outside it.
- **Generic local functions**: `fn twice<T>(x: T)` inside a block (they cannot
  use the block's variables).
- A fixed array's length may be a constant expression: `int[SIZE * 2]`.
- Tuples of four: `(a, b, c, d)`, the std `Quad<A, B, C, D>`.

### Memory and runtime

- **Reference counting** for objects, closures, strings and value structs, with
  a cycle collector and weak references, replacing the old ownership pass.
- Exceptions release the locals of every frame they unwind through; panic
  recovery points.
- Left-to-right evaluation everywhere C leaves the order open; signed overflow
  wraps (`-fwrapv`).
- Run-time checks for fixed-array indexes, integer division, null access, enum
  conversions and casts.
- O(1) string length and indexing; faster formatting, allocation and hash-map
  keys; floats print in their shortest exact form.

### Compiler and tools

- `grav self-update`; `install.sh`/`uninstall.sh` for Debian and Ubuntu,
  `install.ps1`/`uninstall.ps1` for Windows (through WSL), and Docker images
  ([Installing Grav](docs/tools/install.md)).
- `grav.toml` takes `grav = "..."`: the compiler versions a project or package
  builds with, checked when building and when installing packages.
- `grav check` (with `--json` and `--types`), `grav fmt`, `grav env`.
- The package manager: `grav new | add | install | update | remove | packages`,
  `grav.lock`, packages from local folders, one copy of each package per
  program.
- Selective imports, aliases, `use`, namespaces and a std prelude.
- `grav test` builds at `-Og`; gravc's own build defaults to RelWithDebInfo.
- Editors (VS Code extension 1.15.0, Neovim, JetBrains): typed loop variables,
  red squiggles for loops over non-iterable values, inlay type hints; `yield`,
  extension methods and nested types highlighted, outlined and completed.
- The MCP server for AI assistants.

### Standard library

- Exceptions instead of panics (see above); iterators for every collection.
- Reflection: creating objects, calling methods and converting values by name,
  `ClassInfo.forName`/`all`, properties and decorators.
- `std/types` (`Integer`, `Float`, `String`, ...), `Decimal`, `JsonValue`.
- Networking: an `HttpServer` limited only by the descriptor limit, idle
  connections that give back their buffers, `TcpStream.readText`.
- HMAC-SHA256, PBKDF2 and constant-time comparison; `Path.realPath`;
  `File.setModified`; DateTime microseconds and zones; trapped signals and
  memory usage; `Term.readHidden`.
- Fixes: `Str.join` and `HashMap` lookups no longer leak or write; a `Regex` can
  be shared between threads.

### Fixes

- A line that starts with `(` or an interpolated string begins a new statement
  instead of calling the previous line's value.

## 1.6.0 (2026-11-03) and earlier

Before 1.7.0 there were no release tags; see the git history.
