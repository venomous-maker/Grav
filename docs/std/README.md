# The standard library

The standard library is written in Grav itself (with inline C where it talks to
the operating system) and ships with the compiler. Its source is in
[`lib/`](../../lib/); every public function there has a doc comment, which editors
show on hover and these pages list.

## Importing

| Import | Brings in |
|--------|-----------|
| `import "std"` | every category below except `net` |
| `import "std/<category>"` | one category, e.g. `import "std/collections"` |
| `import "std/<category>/<module>"` | one module, e.g. `import "std/collections/hashmap"` |
| `import { A, B as C } from "std/<category>"` | only the names listed |
| `import "std/<category>" as alias` | the names behind a prefix: `alias.Json` |

Each category is a namespace (`std.core`, `std.collections`, ...). Importing
makes its names usable without the prefix, and your own declarations take
priority over the library's. See [Modules and packages](../learn/16-modules-and-packages.md).

## Modules

### core

| Module | Contents |
|--------|----------|
| [exception](core/exception.md) | `Exception` and the standard exception classes |
| [math](core/math.md) | `Math`: roots, powers, trigonometry, rounding, `gcd`, `isPrime`, constants; `Stats`: mean, median, standard deviation, percentiles |
| [random](core/random.md) | `Random` and `Rng`: random numbers, shuffling, choosing |
| [result](core/result.md) | `Result<T, E>` and `Option<T>` data enums |
| [optional](core/optional.md) | `Optional<T>`: a value or nothing, as a class |
| [sort](core/sort.md) | `Sort`: sorting and binary search |
| [timsort](core/timsort.md) | `TimSorter`: the sorting algorithm underneath |
| [panic](core/panic.md) | `Panic`: recovering from panics |
| [gc](core/gc.md) | `GC`: the cycle collector |
| [reflect](core/reflect.md) | `ClassInfo`, `FieldInfo`, `MethodInfo`, `Decorator`: classes, fields and decorators at run time |
| [mem](core/mem.md) | `Mem`: how much memory a value uses at run time (`sizeOf`, `deepSizeOf`, `describe`) |
| [iter](core/iter.md) | `Iterator<T>` and `Iterable<T>`: what `for (x in v)` walks besides positions |

### types

Each class's static methods whose first parameter is the value are also methods
of the value itself: `n.toHex()` is `Integer.toHex(n)`, `s.trim()` is
`String.trim(s)`, one direct call with nothing boxed. A cast converts through
them too: `"42" as int`, `price as float`, `19.99 as Decimal`.

| Module | Contents |
|--------|----------|
| [integer](types/integer.md) | `Integer`: limits, parsing in any base, text (hex, grouped, ordinal), gcd and powers, digits, checked arithmetic, bits, comparators |
| [float](types/float.md) | `Float`: limits, `NaN` and `Infinity`, parsing, rounding, tests, text, comparators |
| [string](types/string.md) | `String`: `Str`'s text functions as methods, plus conversions, characters, natural order |
| [bool](types/bool.md) | `Bool`: parsing ("yes", "on", ...), conversions, comparators |
| [byte](types/byte.md) | `Byte`: ASCII tests and case for the bytes of text (`s[i]`) |
| [decimal](types/decimal.md) | `Decimal`: exact decimal numbers, for money and DECIMAL/NUMERIC columns |
| [null](types/null.md) | `Null`: defaults and checks for `T?` values (`port.orElse(8080)`) |
| [object](types/object.md) | `Object`: any value's type, text, equality, hash and fields |
| [bigint](types/bigint.md) | `BigInt`: whole numbers of any size, modular arithmetic and primes |

### collections

| Module | Contents |
|--------|----------|
| [array](collections/array.md) | `Array<T>`: the growable list |
| [array_more](collections/array_more.md) | `groupBy`, `associateBy`, `sum`, `min`, `max`, `sort()` and more on arrays |
| [list](collections/list.md) | `List<T>`: a list with collection-style names |
| [deque](collections/deque.md) | `Deque<T>`: add and remove at both ends |
| [stack](collections/stack.md) | `Stack<T>` (last in, first out) and `Queue<T>` (first in, first out) |
| [hashmap](collections/hashmap.md) | `HashMap<K, V>`: fast key-value lookup; `mapOf` |
| [hashset](collections/hashset.md) | `HashSet<T>`: fast membership |
| [map](collections/map.md) | `Map<K, V>`: a small map in insertion order |
| [set](collections/set.md) | `Set<T>`: a small set in insertion order |
| [sortedmap](collections/sortedmap.md) | `SortedMap<K, V>`: keys kept in order |
| [heap](collections/heap.md) | `PriorityQueue<T>`: always the best element next |
| [linkedlist](collections/linkedlist.md) | `LinkedList<T>`: a doubly linked list |
| [bitset](collections/bitset.md) | `BitSet`: a compact set of small integers |
| [bloom](collections/bloom.md) | `BloomFilter`: "certainly not seen" or "probably seen", in a little memory |
| [tuple](collections/tuple.md) | `Pair<A, B>`, `Triple<A, B, C>` and `Quad<A, B, C, D>`: what `(a, b)` builds |

### text

| Module | Contents |
|--------|----------|
| [string](text/string.md) | `Str`: searching, splitting, trimming, case, padding |
| [strbuf](text/strbuf.md) | `StringBuilder`: building long strings efficiently |
| [convert](text/convert.md) | `Format`: text to numbers and numbers to formatted text |
| [regex](text/regex.md) | `Regex`: regular expressions: find, match, replace, split |
| [markdown](text/markdown.md) | `Markdown`: Markdown to HTML (with a safe mode for users' text) and to plain text |
| [unicode](text/unicode.md) | `Unicode`: normalization (NFC, NFD, NFKC, NFKD) and accents stripped |
| [html](text/html.md) | `Html`, `HtmlSanitizer`: escaping, entities, tags stripped, and an allow-list sanitizer for HTML from users |
| [template](text/template.md) | `Template`: Mustache templates over JSON, HTML-escaped by default |
| [diff](text/diff.md) | `Diff`: line, word and character diffs; unified output and HTML |
| [locale](text/locale.md) | `Locale`: numbers, money (`KES 1,234.50`), dates and plural rules by country |

### data

| Module | Contents |
|--------|----------|
| [json](data/json.md) | `Json` and `JsonValue`: parsing, building, writing JSON |
| [json_map](data/json_map.md) | `JsonMap`: JSON read straight into objects and written back |
| [json_schema](data/json_schema.md) | `JsonSchema`: checking JSON against a schema, and a schema from a class |
| [msgpack](data/msgpack.md) | `MsgPack`: MessagePack read into and written from `JsonValue` |
| [otp](data/otp.md) | `Totp` and `Hotp`: two-factor one-time passwords |
| [tar](data/tar.md) | `TarWriter` and `TarReader`: tar archives, streamed (with gzip: `.tar.gz`) |
| [bytes](data/bytes.md) | `Bytes`: a buffer of raw bytes |
| [encoding](data/encoding.md) | `Base64`, `Hex`, `Utf8` |
| [hash](data/hash.md) | `Hash` (SHA-256, SHA-1, MD5, CRC-32, FNV-1a, random tokens), `Uuid` (v4, v7) and `Ulid` |
| [csv](data/csv.md) | `Csv`: reading and writing comma-separated values |
| [compress](data/compress.md) | `Compress`: gzip, zlib and raw deflate (system zlib); `GzipWriter` and `GzipReader` streams |
| [crypto](data/crypto.md) | `Crypto` (SHA-2 digests, HMAC, random bytes), `AesGcm`, `CryptoKey` (RSA, ECDSA, Ed25519: sign, verify, PEM, JWK), `PasswordHash` (scrypt) |
| [jwt](data/jwt.md) | `Jwt`, `JwtKey`, `Jwks`, `JwtOptions`: JSON Web Tokens (HS, RS, ES, EdDSA) and key sets |
| [toml](data/toml.md) | `Toml`: TOML 1.0 read into and written from `JsonValue` |
| [yaml](data/yaml.md) | `Yaml`: YAML 1.2 read into and written from `JsonValue` |
| [zip](data/zip.md) | `ZipWriter`, `ZipReader`: ZIP archives (stored or deflated), safe extraction |
| [xml](data/xml.md) | `Xml`, `XmlNode`: XML parsed, queried by path, written; DTDs refused |
| [mime](data/mime.md) | `MimeType`: media types by extension and back |
| [image](data/image.md) | `Image`: PNG and JPEG read and written, resized, cropped, rotated; thumbnails |
| [qrcode](data/qrcode.md) | `QrCode`: QR codes as SVG, PNG, an Image or terminal text |
| [pdf](data/pdf.md) | `PdfDocument`, `PdfPage`, `PdfTable`: PDFs with text, fonts, tables, images, QR codes and links |
| [protobuf](data/protobuf.md) | `ProtoSchema`, `ProtoWriter`, `ProtoReader`: Protocol Buffers from a .proto schema, as JSON |
| [semver](data/semver.md) | `Semver`: semantic versions, ordering and npm-style ranges |

### io

| Module | Contents |
|--------|----------|
| [io](io/io.md) | `IO`: console input and output, `printRaw`, `eprint`, `readLine` |
| [fs](io/fs.md) | `File`, `Dir`, `FileReader`, `FileWriter`: files and folders, walking and globbing |
| [path](io/path.md) | `Path`: building and splitting paths |
| [term](io/term.md) | `Term`: colours and cursor control in the terminal |
| [watch](io/watch.md) | `FileWatcher`: files created, changed or deleted under some paths |

### sys

| Module | Contents |
|--------|----------|
| [os](sys/os.md) | `OS`: platform, user, environment variables |
| [command](sys/command.md) | `Command`: running programs without a shell |
| [process](sys/process.md) | `Process`: running shell command lines |
| [time](sys/time.md) | `Time`, `Stopwatch` and `Duration`: clocks, measuring, lengths of time |
| [datetime](sys/datetime.md) | `DateTime`: calendar dates and times, parsing and arithmetic |
| [cron](sys/cron.md) | `Cron`: cron expressions, when they are next or last due |
| [log](sys/log.md) | `Log` and `Logger`: leveled logging to standard error or a file |
| [args](sys/args.md) | `Args`: command-line options, flags and `--help` |
| [metrics](sys/metrics.md) | `MetricsRegistry`: counters, gauges, histograms and process metrics in the Prometheus format |
| [dynlib](sys/dynlib.md) | `DynLib`: C libraries loaded at run time, and function pointer tables for inline C |
| [trace](sys/trace.md) | `Tracer`, `Span`: distributed tracing with W3C trace context, sampling and batched export |

### concurrency

| Module | Contents |
|--------|----------|
| [context](concurrency/context.md) | `Context`, `CancelledError`, `awaitWithin`: cancellation and deadlines that end waits (channels, sockets, HTTP requests) |
| [async](concurrency/async.md) | `Async`, `Mutex`, `AtomicInt`, `AtomicLong`, `AtomicBool`, `Channel<T>`, `awaitAll` |
| [thread](concurrency/thread.md) | `Thread`, `WaitGroup`, `CountDownLatch`, `Semaphore`, `RWLock`, `Once` |
| [shared](concurrency/shared.md) | `ThreadLocal<T>`, `ConcurrentMap<K, V>`, `LruCache<K, V>`: per-thread values, a sharded map, a bounded cache |
| [retry](concurrency/retry.md) | `Retry`: trying again with exponential backoff and jitter, within a deadline |
| [ratelimit](concurrency/ratelimit.md) | `TokenBucket`, `TokenBuckets`, `SlidingWindow`: rate limits in memory |
| [pool](concurrency/pool.md) | `Pool<T>`: reusable connections and buffers, capped, health-checked, shared by threads |
| [generator](concurrency/generator.md) | `Generator<T>`: what a function that `yield`s becomes |

### net (import "std/net")

| Module | Contents |
|--------|----------|
| [tcp](net/tcp.md) | `TcpStream`, `TcpListener`, `Net`: TCP clients and servers |
| [tls](net/tls.md) | `Tls`, `TlsContext`: encrypted connections (OpenSSL), certificates |
| [udp](net/udp.md) | `UdpSocket`, `UdpPacket`: datagrams |
| [unix](net/unix.md) | `UnixSocket`: local connections through a file path |
| [ip](net/ip.md) | `IpAddress`, `Cidr`: IPv4/IPv6 addresses and ranges |
| [url](net/url.md) | `Url`: parsing, building, resolving links, percent-encoding |
| [http](net/http.md) | `HttpRequest`, `HttpResponse`, `Headers`, `Cookie`, `FormData`, streaming and server-sent events |
| [http_server](net/http_server.md) | `HttpServer`, `Cors`: routing, CORS, HTTPS, conditional and range requests |
| [http_client](net/http_client.md) | `HttpClient`: pooled keep-alive, HTTPS, redirects, auth, cookies |
| [http2](net/http2.md) | `Http2Client`: HTTP/2 requests, many at once on one connection |
| [otlp](net/otlp.md) | `OtlpExporter`: spans to an OpenTelemetry collector (OTLP/HTTP JSON) |
| [grpc](net/grpc.md) | `GrpcServer`, `GrpcClient`: unary gRPC calls over HTTP/2, as protobuf bytes or JSON by a schema |
| [websocket](net/websocket.md) | `WebSocket`: two-way connections over HTTP (`ws://`, `wss://`) |
| [smtp](net/smtp.md) | `SmtpClient`, `EmailMessage`: sending email with STARTTLS and login |
| [dns](net/dns.md) | `Dns`, `DnsResolver`: SRV, TXT, MX, A/AAAA and other records from the name servers, cached |

## Conventions

The collections share one shape, so moving from one to another is easy:

| Member | Meaning |
|--------|---------|
| `size()` (also `length()`) | the number of elements |
| `isEmpty()`, `clear()` | emptiness, removing everything |
| `contains(x)` | membership |
| `forEach(f)`, `toArray()` | visiting every element, copying into an `Array` |
| `get(i)`, `c[i]` | indexed access, where it makes sense; always bounds-checked |
| `getOr(k, fallback)`, `peekOr(fallback)` | lookups that never fail |
| `remove(x) -> bool` | whether something was removed |
| `for (x in c)` | works on every collection with indexed access |
| `toString()` | the contents as text: `[1, 2]` for sequences, `{1, 2}` for sets, `{"a": 1}` for maps, `("a", 1)` for pairs; strings in quotes |

Across the library:

- **Misuse throws an exception** from [`exception`](core/exception.md):
  `IndexError` for bad positions, `StateError` for taking from something empty,
  `NotFound` for missing keys in strict lookups, `ValueError` for bad arguments,
  `IOError` for the outside world (file writes instead return `false` when they fail).
- **Methods that build a collection return a new one** (`keys()`, `toArray()`,
  `filter`, `map`), so changing the result never changes the source.
- **Most builder-style methods return the object**, so calls chain:
  `sb.append("a").append("b")`, `new Command("ls").arg("-l").run()`.
- **Static-function classes** (`Str`, `Math`, `Path`, `Format`, `OS`, `Time`)
  group related functions; you never create them.

## Built-in functions

`print`, `str`, `input`, `argv`, `assert`, `panic` and the other functions that
need no import are described in the [built-ins reference](../reference/builtins.md).

## About the API sections

Each page has a hand-written introduction and examples, followed by an **API**
section generated from the library source by
[`gen-api.js`](gen-api.js). Run `node docs/std/gen-api.js` after changing the
library; the test suite checks that the pages are up to date.
