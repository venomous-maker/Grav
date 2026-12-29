# HTTP server

`import "std/net"` (not included in `import "std"`) · namespace `std.net`

`HttpServer` answers HTTP/1.1 requests by routing them to handler functions.
Requests are served by a few event loops (one per CPU), and an idle
keep-alive connection costs no thread, so the server keeps up with thousands
of clients. The same server speaks HTTPS when given a
[`TlsContext`](tls.md).

```grav
import "std"
import "std/net"

fn main() {
    let app = new HttpServer()
    app.get("/items/:id", fn(req: HttpRequest) => HttpResponse.json(
        Json.object().set("id", req.paramInt("id", 0) as long)))
    app.delete("/items/:id", fn(req: HttpRequest) => HttpResponse.noContent())
    app.cors(Cors.allowOrigins("https://app.example"))
    app.start(0)

    let http = new HttpClient()
    print(http.get(app.baseUrl() + "/items/7").body())
    let opts = http.options(app.baseUrl() + "/items/7")
    print("${opts.status} " + opts.getHeader("Allow"))
    print(http.post(app.baseUrl() + "/items/7", "", "").status)

    let pre = new Headers()
    pre.set("Origin", "https://app.example").set("Access-Control-Request-Method", "DELETE")
    let p = http.send("OPTIONS", app.baseUrl() + "/items/7", null, "", pre)
    print(p.getHeader("Access-Control-Allow-Origin"))
    http.close()
    app.stop()
}
```

Output:

```text
{"id":7}
204 GET, HEAD, DELETE, OPTIONS
405
https://app.example
```

## Routes

- `get`, `post`, `put`, `patch`, `delete`, `head`, `options` and `any` add a
  handler for a path. `:name` captures one segment (`req.param("name")`), a
  trailing `*` the rest (`req.param("*")`).
- A GET route also answers HEAD (without sending the body). OPTIONS is answered
  from the routes with an `Allow` header; a known path with the wrong method gets
  405 with `Allow`; an unknown path gets 404, or what `onNotFound(handler)` returns.
- A handler that returns `null` answers 204. One that throws answers 500, or what
  `onError(fn(req, why) => ...)` returns. Each request is also a panic recovery
  point: a panicking handler answers 500, the panic is logged, and the server
  keeps serving (`withPanicRecovery(false)` turns that off). The client is told
  only "internal error"; what went wrong is written to the program's error
  output, with control characters escaped (`\n`, `\x1b`) so a client's text
  cannot add lines or terminal codes. `showErrors = true` puts it in the answer
  too, for development.
- `use(f)` runs before routing (return a response to answer early, `null` to
  continue); `after(f)` runs after the handler and may change the response.
  `req.path` is decoded and normalized first (`//`, `.` and `..` resolved, so
  `//admin/./x` is `/admin/x`): what middleware checks is what the router matches.
- `allowEncodedSlashes(true)` accepts paths with an encoded slash or backslash
  (`%2F`, `%5C`), which are otherwise refused (below). The path is then split on
  its real slashes first and each segment decoded afterwards, so an encoded slash
  is data in one segment, never a separator nor part of a `..`: `/files/a%2Fb`
  matches `/files/:name` with `req.param("name")` being `a/b`, and
  `/admin%2Fsecret` is not `/admin/secret`. Such a parameter may be `../x`: check
  it before making a file path of it. In `req.path` the slash stays `%2F`; `*`
  gives the decoded segments joined with `/`; `serveDir` answers 404.
- `serveDir("/static", "public")` serves a folder, with ETags and ranges. Hidden
  files and folders (`.env`, `.git/`) get 404 unless `allowDotfiles(true)`, though
  `/.well-known/` is served; a symbolic link is followed only when it points inside
  the folder, or inside one given to `allowLinksInto`, and the hidden-file rule holds
  for what it points at too (`config.txt` linked to `.env` is a 404). For Laravel's layout, where
  `public/storage` links to `storage/app/public`:
  `serveDir("/", "public").allowLinksInto("storage/app/public")`.
  Files may be of any size, over 2 GB too: one is sent in pieces of 64 KB rather than
  read into memory, and a `HEAD`, `304` or range answer reads no more than it sends.
  When a file is cut short or rewritten while it is sent, the connection is closed
  before the announced `Content-Length` is reached, so the client knows that what it
  has is not whole; one that only grows (a log) is sent up to the size it had. To
  replace a site's files safely, move the new ones over them.
- `upgrade(path, handler)` hands the connection over for other protocols
  ([`WebSocket.route`](websocket.md) uses it).

## Requests it refuses

A request that a proxy in front might read another way than the server does is
answered 400 and the connection closed: more than one `Content-Length`, or one that
is not just digits; `Content-Length` together with `Transfer-Encoding`; a transfer
coding other than `chunked`; white space before a header's colon; lines that end in a
bare LF; chunks longer than their size; and more than one `Host` header, or one
that is not a host name or address and an optional port (`req.host()` and `req.url()`
then name the server the client asked for). So is a method that is not all capital
letters (`delete` is not `DELETE`: methods are case-sensitive, and a proxy's rule
for one does not cover the other), and, unless `allowEncodedSlashes(true)` is set,
a path with an encoded slash or backslash (`%2F`, `%5C`), which a proxy may take for
part of a segment. A body over `maxBodyBytes` gets 413,
and a line over 16 KB 431.

## Browsers and caches

- **CORS:** `cors(Cors.allowAll())` lets pages on any site call the server;
  `Cors.allowOrigins("https://a.example", "https://b.example")` lists the allowed
  ones (an array works too, for a list read from configuration), with `allowCredentials`,
  `allowMethods`, `allowHeaderNames`, `exposeHeaderNames` and `maxAge`. Preflight
  OPTIONS requests are answered automatically. Credentials (cookies) are allowed
  only for origins listed by name: `"*"` never covers them. With origins listed by
  name every response says `Vary: Origin`, refused and Origin-less ones too, so a
  shared cache cannot serve one origin's answer to another.
- **Conditional requests:** a response with an `etag(...)` is answered
  `304 Not Modified` when the client already has that version (`If-None-Match`).
- **Ranges:** a `Range: bytes=a-b` request for a tagged response gets
  `206 Partial Content` (or 416), so downloads can resume and media can seek.
- **Streaming:** `HttpResponse.stream` and `HttpResponse.eventStream` (server-sent
  events) are sent with chunked encoding as they are written.
- **Compression:** `compress(true)` gzips text, JSON, JavaScript, XML, SVG and
  WASM responses of 1 KiB or more (`compressMinBytes`) for clients that send
  `Accept-Encoding: gzip`, with `Vary: Accept-Encoding` and a weak ETag. Ranges
  and streams are sent uncompressed, and so are images and archives, which are
  compressed already. Compressing a file takes the whole of it in memory, so
  `serveDir` sends one over `maxStaticCompressBytes` (8 MiB) as it is; 0 compresses
  no files.

## Running

- `listen(port)` serves until `stop()`; `start(port)` serves in the background
  (port 0 picks a free one; `port()` and `baseUrl()` say which).
- HTTPS: `listenTls(port, ctx)` / `startTls(port, ctx)` with
  `TlsContext.server(certFile, keyFile)`, or `TlsContext.selfSigned("localhost")`
  while developing. `isTls()` tells which kind is running.
- `stop()` stops accepting; `stopAndWait(ms)` also waits for open connections.
  `activeConnections()` and `requestsServed()` report the load.
- Limits: `maxBodyBytes` (413 above it), `maxConnections` (503 above it; by
  default as many as the process may open files for, less a few: serving
  raises the soft descriptor limit to the hard one, so tens of thousands of
  connections at once need no setup),
  `maxUpgrades` (1024 WebSockets and other upgraded connections at once, each a
  thread of its own: when it is reached, the WebSocket whose client has sent no
  message for longest, 2 s at least (pings and pongs are not messages), is closed for the new one; with none like that, 503, before a thread is
  started; `activeUpgrades()`
  counts them; `maxUpgradesPerAddress` limits one address, off by default since a
  reverse proxy gives every client its own address), `idleTimeoutMs` for idle keep-alive connections (and bodies that stop
  arriving), `headerTimeoutMs` for a request's line and headers (408 when they
  take longer), `maxRequestsPerConnection`. Header lines longer than 16 KiB are
  refused with 431.
- `logRequests(true)` prints one line per request with its status and time.
- Connections: event loops serve the requests, one per CPU unless `workers`
  says how many, each on its own thread. One thread accepts connections and
  gives each to the loop with the fewest, passing over a loop stuck in a long
  handler. A loop reads only what has arrived and answers each complete request
  on the spot (pipelined ones too). A request still on its way (a slow client,
  a big upload, an https handshake) waits without holding the loop up, and
  `Expect: 100-continue` is answered meanwhile. Handlers run on their
  connection's loop, so one that blocks for long (on another server, say)
  delays the other connections on that loop: such servers want more
  `workers`. Streamed responses (`HttpResponse.stream`, `eventStream`), bodies
  over 64 KiB, answers a slow reader has not taken in yet, and WebSocket and
  other upgraded connections go to threads of their own. Outside Linux each
  connection gets its own thread instead (and `maxConnections` defaults to 1024).
- Many connections: an idle connection costs about 1 KB (its read buffer is
  given back while it waits), and the listening socket queues as many
  connections not yet accepted as the system allows (`net.core.somaxconn` on
  Linux), so a burst of thousands waits its turn instead of being retried.

## API

<!-- api:begin (generated by docs/std/gen-api.js from the library source; do not edit) -->

### class Dispatch

The outcome of dispatching one request (filled in inside a recovery point).

**Constructors**

- `new Dispatch()`

**Fields**

- `res: HttpResponse` — The response to send (null after an upgrade).
- `upgraded: bool` — Whether an upgrade handler took the connection.
- `upgrade: Route` — The upgrade route that wants the connection (run by the caller).
- `route: string` — The pattern of the route that answered ("" when none did).

### class HttpLoop

One event loop: its own readiness set and the connections it serves. Only
its thread touches `conns`; other threads hand connections back through
`returning` and a wake-up.

**Constructors**

- `new HttpLoop()`

**Fields**

- `ep: int` — The epoll descriptor.
- `wake: int` — The eventfd that wakes the loop for handed-back connections.
- `conns: HashMap<int, PoolConn>` — The connections it watches, by descriptor.
- `returning: Array<PoolConn>` — Connections other threads hand back (after a stream, say), under `lock`.
- `lock: Mutex` — Guards `returning` and `open`.
- `open: bool` — Whether it still runs (handing back to a stopped loop closes the connection).
- `served: AtomicInt` — Requests it answered.
- `load: AtomicInt` — Connections given to it and not yet closed (the acceptor balances on this).
- `busySince: AtomicInt` — When it began its current turn with a connection (monotonic ms; 0 between turns).
- `threadId: long` — Its thread (Thread.currentId), once running.

### class PoolConn

A connection served by an event loop.

**Constructors**

- `new PoolConn(stream: TcpStream, loop: HttpLoop)`

**Fields**

- `stream: TcpStream` — The connection.
- `fd: int` — Its socket descriptor (the loop's key for it).
- `loop: HttpLoop` — The loop that serves it.
- `lastActive: long` — When it last finished a request (monotonic ms), for the idle timeout.
- `requests: int` — Requests served on it so far.
- `handshaken: bool` — Whether its TLS handshake is done.
- `headSince: long` — When the head of the request (or the handshake) now arriving began (0: none is).
- `continued: bool` — Whether "100 Continue" went out for the request now arriving.

### class Route

One route: method + path pattern -> handler.

**Constructors**

- `new Route(method: string, pattern: string)`

**Static members**

- `static fn split(path: string) -> Array<string>` — The non-empty segments of a path ("/a/b/" gives "a", "b").

**Fields**

- `method: string` — The method it answers ("*" for any).
- `parts: Array<string>` — The pattern's path segments.
- `handler: fn(HttpRequest) -> HttpResponse` — The handler of an ordinary route.
- `upgrader: fn(HttpRequest, TcpStream)` — The handler of an upgrade route (gets the connection).
- `isUpgrade: bool` — Whether this is an upgrade route.
- `pattern: string` — As given ("/users/:id").

**Methods**

- `fn matches(segs: Array<string>, req: HttpRequest) -> bool` — Does `segs` match? Captures go into `req`.
- `fn allows(method: string) -> bool` — Whether this route answers `method` (a GET route also answers HEAD).

### class Cors

Cross-origin resource sharing: which other sites' pages may call this server
from a browser. HttpServer.cors(...) answers preflight OPTIONS requests and
adds the Access-Control headers to responses.

**Constructors**

- `new Cors()`

**Static members**

- `static fn allowAll() -> Cors` — Any origin, without credentials (a public API).
- `static fn allowOrigins(...origins: string) -> Cors` — Only these origins: Cors.allowOrigins("https://a.example", "https://b.example").
- `static fn allowOrigins(list: Array<string>) -> Cors` — The same, for origins in an array (read from configuration, say).
- `static fn isPreflight(req: HttpRequest) -> bool` — Whether `req` is a CORS preflight (OPTIONS with Access-Control-Request-Method).

**Fields**

- `origins: Array<string>` — Allowed origins ("https://app.example.com"); "*" allows any.
- `methods: string` — The methods allowed in preflight answers.
- `allowHeaders: string` — Request headers allowed ("" = whatever the preflight asks for).
- `exposeHeaders: string` — Response headers scripts may read.
- `credentials: bool` — Whether browsers may send cookies and credentials (needs explicit origins).
- `maxAgeSeconds: int` — How long browsers may cache a preflight answer (seconds).

**Methods**

- `fn allowOrigin(origin: string) -> Cors` — Adds an allowed origin ("*" for any); returns this policy.
- `fn allowMethods(list: string) -> Cors` — The allowed methods ("GET, POST"); returns this policy.
- `fn allowHeaderNames(list: string) -> Cors` — Request headers browsers may send ("Content-Type, Authorization"); by default whatever a preflight asks for is allowed.
- `fn exposeHeaderNames(list: string) -> Cors` — Response headers scripts may read ("X-Total-Count").
- `fn allowCredentials(on: bool) -> Cors` — Lets browsers send cookies, from the origins listed by name; "*" never covers them (any site could then read a signed-in user's data). Returns this policy.
- `fn maxAge(seconds: int) -> Cors` — How long a preflight answer may be cached; returns this policy.
- `fn allows(origin: string) -> bool` — Whether a request from `origin` is allowed.
- `fn preflight(req: HttpRequest) -> HttpResponse` — The answer to a preflight request.
- `fn decorate(req: HttpRequest, res: HttpResponse)` — Adds the response headers for an allowed origin. When the answer depends on the Origin header (origins listed by name, or credentials) every response says `Vary: Origin`, refused and Origin-less ones too, so a shared cache never hands one origin's answer to another.

### class HttpServer

An HTTP/1.1 server with a router.

**Constructors**

- `new HttpServer()`

**Fields**

- `workers: int` — Event loops serving connections, each on its own thread (0: one per CPU). Handlers run on their connection's loop, so handlers that block for long (on other servers, say) want more of them.
- `maxBodyBytes: int` — Largest request body accepted (bytes); larger ones get 413.
- `idleTimeoutMs: int` — Idle keep-alive connections are closed after this many milliseconds (and so are connections whose request body stops arriving for as long).
- `headerTimeoutMs: int` — A request's line and headers (and an https connection's handshake) must arrive within this many milliseconds of their first byte; slower ones are answered 408 and closed.
- `maxConnections: int` — At most this many connections at once; more are answered 503 and closed. 0 (the default): as many as the process may open files for, less a few for its own use; serving raises the soft limit to the hard one.
- `maxUpgrades: int` — At most this many upgraded connections (WebSockets) at once: each has a thread of its own. Past it, the WebSocket that has gone longest without a message from its client (2 s at least; pings and pongs do not count) is closed to make room; with none like that, a request to upgrade is answered 503. 1024 by default; 0: no limit but maxConnections.
- `maxUpgradesPerAddress: int` — Of those, at most this many from one address (0, the default: no limit, as clients behind a proxy share its address). Past it, 503.
- `maxRequestsPerConnection: int` — Requests served on one connection before it is closed (0 = no limit).
- `compressMinBytes: int` — Responses at least this large (bytes) are compressed for clients that accept it; 0 turns compression off (see compress).
- `maxStaticCompressBytes: int` — The largest file compress() compresses (serveDir's, and HttpResponse.file's over 1 MiB): it takes the whole file in memory. A larger one is sent as it is. 8 MiB by default; 0 compresses none.
- `encodings: Array<string>` — The codings responses are compressed with, best first: the first one the client accepts (and whose library could be loaded) is used. By default "zstd" (fastest, and small), "br" (Brotli: smallest, slower) and "gzip".
- `recoverPanics: bool` — A panic in a handler (or middleware, or WebSocket handler) is recovered: the client gets a 500, the panic is logged, and the server keeps running. false: panics on this server's threads stop the program. Panic.setRecovery(false) turns recovery off everywhere.
- `showErrors: bool` — Whether the 500 a thrown exception or a panic gives tells the client what it was (for development). false by default: messages hold paths, SQL and addresses, so they go to the server's error output only.
- `requestTimeoutMs: int` — A request's context (req.context()) ends this many milliseconds after the handler first asks for it; 0 (the default): no deadline of its own.

**Methods**

- `fn route(method: string, pattern: string, handler: fn(HttpRequest) -> HttpResponse) -> HttpServer` — Adds a handler for requests with this method whose path matches `pattern` (`:name` captures a segment); returns this server.
- `fn get(pattern: string, h: fn(HttpRequest) -> HttpResponse) -> HttpServer` — Handles GET (and HEAD) requests matching `pattern`; returns this server.
- `fn post(pattern: string, h: fn(HttpRequest) -> HttpResponse) -> HttpServer` — Handles POST requests matching `pattern`; returns this server.
- `fn put(pattern: string, h: fn(HttpRequest) -> HttpResponse) -> HttpServer` — Handles PUT requests matching `pattern`; returns this server.
- `fn patch(pattern: string, h: fn(HttpRequest) -> HttpResponse) -> HttpServer` — Handles PATCH requests matching `pattern`; returns this server.
- `fn delete(pattern: string, h: fn(HttpRequest) -> HttpResponse) -> HttpServer` — Handles DELETE requests matching `pattern`; returns this server.
- `fn head(pattern: string, h: fn(HttpRequest) -> HttpResponse) -> HttpServer` — Handles HEAD requests matching `pattern` itself (else the GET route answers them).
- `fn options(pattern: string, h: fn(HttpRequest) -> HttpResponse) -> HttpServer` — Handles OPTIONS requests matching `pattern` itself (else they are answered from the routes, with an Allow header).
- `fn any(pattern: string, h: fn(HttpRequest) -> HttpResponse) -> HttpServer` — Any method.
- `fn upgrade(pattern: string, handler: fn(HttpRequest, TcpStream)) -> HttpServer` — Hand the raw connection to `handler` when a request for `pattern` asks to upgrade the protocol (lib/net/websocket.grav uses this).
- `fn trace(t: Tracer) -> HttpServer` — Records a server span per request with `t` (Tracer.global(), usually), continuing the trace a `traceparent` header brings: named "GET /users/:id" by its route, with the method, path, route, status and client address, and failed for a 5xx or a panic. Spans begun while handling it are its children.
- `fn use(f: fn(HttpRequest) -> HttpResponse) -> HttpServer` — Runs before routing; return a response to answer immediately, or null to continue.
- `fn after(f: fn(HttpRequest, HttpResponse)) -> HttpServer` — Runs after a handler, and may change its response (add headers, log, ...).
- `fn onNotFound(h: fn(HttpRequest) -> HttpResponse) -> HttpServer` — Answers requests no route matches (instead of a plain 404).
- `fn onError(h: fn(HttpRequest, string) -> HttpResponse) -> HttpServer` — Builds the response when a handler throws (gets the error's description).
- `fn cors(policy: Cors) -> HttpServer` — Applies a CORS policy to every route; returns this server.
- `fn corsPolicyOrNull() -> Cors` — The policy set with cors(), or null.
- `fn serveDir(prefix: string, dir: string) -> HttpServer` — Serves the files under `dir` at URLs starting with `prefix` ("/static" maps /static/css/site.css to dir/css/site.css; a folder serves its index.html). Paths that try to leave `dir` get 404: with "..", and through a symbolic link that points outside it (a link within it is followed). So does a hidden file or folder, a name starting with "." (.env, .git/config), asked for by its name or reached through a link, unless allowDotfiles(true); /.well-known/ is served. Files get an ETag, so repeat visits are answered 304 Not Modified, and Range requests work. A file may be of any size: it is sent in pieces of 64 KB, and HEAD, 304 and Range answers read no more than they send.
- `fn compress(on: bool) -> HttpServer` — Compresses text, JSON and other compressible responses of 1 KiB or more for clients that accept it (Accept-Encoding: zstd, br or gzip; see encodings); returns this server.
- `fn allowEncodedSlashes(on: bool) -> HttpServer` — Whether a path may hold an encoded slash or backslash (%2F, %5C); returns this server. Off (the default), such a request is answered 400. On, the path is split on its real slashes and each segment decoded afterwards: an encoded slash is part of its segment, so "/files/a%2Fb" matches "/files/:name" with the parameter "a/b" (check it before using it as a file name), and req.path shows it as "%2F". serveDir answers 404 for one.
- `fn allowDotfiles(on: bool) -> HttpServer` — Whether serveDir serves hidden files and folders, names starting with "." (off by default: .env, .git and .npmrc stay private); returns this server.
- `fn allowLinksInto(dir: string) -> HttpServer` — Lets serveDir follow symbolic links whose target is inside `dir` too (it follows only links that stay inside the served folder otherwise); returns this server. For Laravel's layout, where public/storage links to storage/app/public: serveDir("/", "public").allowLinksInto("storage/app/public"). Links to anywhere else still get 404, and so do hidden names inside `dir`, by name or by link (`dir` itself may be hidden). Call it once per folder.
- `fn logRequests(on: bool) -> HttpServer` — Print one line per request ("GET /path -> 200 (1.2 ms)").
- `fn withPanicRecovery(on: bool) -> HttpServer` — Whether a panic in a handler is answered with a 500 instead of stopping the server (on by default).
- `fn listen(host: string, port: int)` — Serve on host:port, blocking until stop().
- `fn listen(port: int)` — Serves on every interface at `port`, blocking until stop().
- `fn listenTls(port: int, ctx: TlsContext)` — Serves https on every interface at `port` with `ctx`'s certificate, blocking.
- `fn listenTls(host: string, port: int, ctx: TlsContext)` — Serves https on host:port, blocking until stop().
- `fn start(host: string, port: int) -> HttpServer` — Serve on a background thread and return at once (port 0 picks a free port).
- `fn start(port: int) -> HttpServer` — Serves on 127.0.0.1:port on a background thread and returns at once (port 0 picks a free port).
- `fn startTls(port: int, ctx: TlsContext) -> HttpServer` — Serves https on 127.0.0.1:port in the background.
- `fn startTls(host: string, port: int, ctx: TlsContext) -> HttpServer` — Serves https on host:port in the background.
- `fn port() -> int` — The port being served; 0 before listen (or start) has bound it, and after stop. Any thread may ask, as one that waits for a listen() on another does.
- `fn isTls() -> bool` — Whether this server uses TLS.
- `fn baseUrl() -> string` — "http://127.0.0.1:8080" (or https) for the address being served.
- `fn activeConnections() -> int` — Connections open now.
- `fn activeUpgrades() -> int` — Upgraded connections (WebSockets) open now; activeConnections counts them too.
- `fn requestsServed() -> long` — Requests answered so far.
- `fn stop()` — Stop accepting connections; requests being served are finished first (except when a handler calls this: then it returns at once, and the server winds down after that handler's request).
- `fn stopAndWait(ms: int) -> bool` — Stops, then waits up to `ms` for open connections to finish; returns whether they all did. Requests still running then have their contexts cancelled (CancelledError in the waits that take them), and get up to a second more to wind down.
- `fn context() -> Context` — The server's context: requests' contexts are its children, and stopAndWait cancels it when requests outlast the grace period.

<!-- api:end -->
