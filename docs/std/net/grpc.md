# grpc

`import "std/net"` · namespace `std.net`

gRPC over HTTP/2: a server and a client for unary calls (one request message, one
answer). Messages are protobuf bytes (`handle`, `call`), or JSON values encoded
and decoded by a [.proto schema](../data/protobuf.md) with no code generation
(`handleJson`, `callJson`).

```grav
import "std"
import "std/net"

fn main() {
    let schema = ProtoSchema.parse("syntax = \"proto3\"; package shop; message GetOrder { int64 id = 1; } message Order { int64 id = 1; string item = 2; }")
    let server = new GrpcServer()
    server.handleJson(schema, "/shop.Orders/Get", "shop.GetOrder", "shop.Order", fn(call: GrpcCall, req: JsonValue) -> JsonValue {
        if (!req.has("id")) { throw new GrpcError(GrpcStatus.INVALID_ARGUMENT, "an id is needed") }
        return Json.parse("{\"id\": ${req["id"].asLong()}, \"item\": \"book\"}")
    })
    let t = Thread.spawn(fn() { server.listen("127.0.0.1", 0) })
    while (server.port() <= 0) { Thread.sleepMs(2) }

    let client = GrpcClient.open(server.address())
    let order = client.callJson(schema, "/shop.Orders/Get", "shop.GetOrder", "shop.Order", Json.parse("{\"id\": 7}"))
    print(order.toString())
    try {
        client.callJson(schema, "/shop.Orders/Get", "shop.GetOrder", "shop.Order", Json.parse("{}"))
    } catch (e: GrpcError) {
        print(e.describeStatus())
    }
    client.close()
    server.stop()
    t.join()
}
```

Output:

```text
{"id":7,"item":"book"}
INVALID_ARGUMENT: an id is needed
```

- **Statuses.** A handler throws `GrpcError(code, message)` to answer with a
  status (`GrpcStatus.NOT_FOUND`, ...). Any other exception is `INTERNAL` with
  the message "internal error", and its kind and message are written to the
  program's error output (`server.showErrors = true` sends them to the caller
  too, for development). A panic (a null reference, an index out of range) is
  `INTERNAL` too: it is logged, the call gets its answer and the worker goes on. On
  the client, a status other than OK throws `GrpcError` with the server's code
  and message. A connection that cannot be made or breaks is `UNAVAILABLE`, and
  the next call connects again.
- **Deadlines.** `client.call(method, bytes, ctx)` sends the context's deadline
  as `grpc-timeout`. On the server, `call.context()` ends at that deadline, or
  when `server.stop()` cancels the running calls. A call that runs out of time
  answers `DEADLINE_EXCEEDED`.
- **Limits.** The server holds at most `server.maxConnections` connections
  (1024 by default) and closes more as they arrive (`maxConnectionsPerAddress`
  limits one address, off by default). A client has 10 seconds to send the HTTP/2
  preface and 10 more to start a call, and a connection with no call running, whose
  client has sent no part of one for `idleTimeoutMs` (60 s), gets GOAWAY and is
  closed; `GrpcClient` reconnects on its next call. When `maxConnections` are open,
  one quiet for 2 s or more is closed for a new one: first those that never made a
  call, then the one quiet for longest. Only calls count: PINGs and other frames
  keep no connection open, and more than 1000 of them in 10 s with no call running
  end it (`ENHANCE_YOUR_CALM`). A client that keeps making calls is never quiet, so
  where clients connect directly set `maxConnectionsPerAddress` as well. An answer the client takes nothing of (flow-control windows shut) waits
  until the call's deadline, and at most `sendTimeoutMs` (10 s) for each 16 KB, and
  then the call is reset (RST_STREAM) and its worker freed. At most
  `maxStalledPerConnection` (2) answers of one connection wait like this at once,
  and never more than half the workers in all: more are reset at once, and a
  connection with 8 answers reset this way is closed (GOAWAY), so the other half of
  the workers always serve. When the process runs out of file descriptors the
  server waits a moment and goes on accepting.
- **Metadata.** `client.metadata` is sent with every call, and
  `call.header(name)` reads it. `call.trailers` goes back with the answer, and
  `client.lastMetadata` holds the last answer's headers and trailers. A trailer
  that HTTP/2 cannot carry (a line break in its value, a space or `:` in its name)
  makes the answer `INTERNAL`, and is logged.
- **What a call is.** Its method and metadata come only from the header block that
  opened it, which is what a proxy in front of the server decided by. Trailers a
  client sends after its message are checked and dropped: handlers cannot read
  them (gRPC gives them no meaning). A request is reset (RST_STREAM,
  `PROTOCOL_ERROR`) without running when its trailers hold a pseudo-header
  (`:path`, say) or do not end the stream; when a pseudo-header is repeated,
  unknown or after the other headers; or when a header has a NUL, CR or LF in its
  value, or an upper-case letter, a space, a control or non-ASCII character or a `:` in
  its name. Any other byte in a value is given to the handler as it came. The
  connection's other calls go on.
- **Limits and flow control.** Messages larger than `maxMessageBytes` (4 MiB) are
  refused with `RESOURCE_EXHAUSTED`, on both sides. Larger answers are sent as
  the client's HTTP/2 windows allow. A client may have `maxConcurrentCalls` (100)
  calls open on one connection; more are refused with `REFUSED_STREAM`, which says
  they may be tried again. A header list larger than 256 KB ends the connection.
- **Threads.** Each connection has a reader thread. Calls run on the server's
  `workers` (4 per CPU), shared by all connections, so calls on one connection
  run side by side. A `GrpcClient` is for one thread at a time; give each
  thread its own.
- **Tracing.** `server.trace(tracer)` records a span per call that continues
  the caller's trace. A client call made inside a span of `Tracer.global()`
  makes a client span and sends `traceparent`. See [trace](../sys/trace.md).
- **What it speaks.** The server uses HTTP/2 in the clear (h2c with prior
  knowledge), as gRPC does inside a cluster or behind a TLS-terminating proxy.
  The client takes `http://` (h2c) or `https://` (TLS). Unary calls only:
  streaming calls and compressed messages are answered `UNIMPLEMENTED`.
- **Speed.** Eight clients calling one server in the same process made about
  43,000 calls a second, with memory flat at about 11 MB.

## API

<!-- api:begin (generated by docs/std/gen-api.js from the library source; do not edit) -->

### class GrpcStatus

gRPC status codes.

**Static members**

- `static OK: int = 0`
- `static CANCELLED: int = 1`
- `static UNKNOWN: int = 2`
- `static INVALID_ARGUMENT: int = 3`
- `static DEADLINE_EXCEEDED: int = 4`
- `static NOT_FOUND: int = 5`
- `static ALREADY_EXISTS: int = 6`
- `static PERMISSION_DENIED: int = 7`
- `static RESOURCE_EXHAUSTED: int = 8`
- `static FAILED_PRECONDITION: int = 9`
- `static ABORTED: int = 10`
- `static OUT_OF_RANGE: int = 11`
- `static UNIMPLEMENTED: int = 12`
- `static INTERNAL: int = 13`
- `static UNAVAILABLE: int = 14`
- `static DATA_LOSS: int = 15`
- `static UNAUTHENTICATED: int = 16`
- `static fn name(code: int) -> string` — A code's name ("NOT_FOUND").

### class GrpcError extends Exception

A call that ended with a status other than OK: thrown by a handler to answer
with it, and by GrpcClient when the server answered with it.

**Constructors**

- `new GrpcError(code: int, message: string)`

**Fields**

- `code: int`

**Methods**

- `fn kind() -> string`
- `fn describeStatus() -> string` — "NOT_FOUND: no such order".

### class GrpcCall

One call, as a handler sees it.

**Constructors**

- `new GrpcCall(method: string, metadata: HashMap<string, string>, peer: string, ctx: Context)`

**Fields**

- `method: string` — "/package.Service/Method".
- `metadata: HashMap<string, string>` — The request's metadata: the headers it began with, names in lower case. (Trailers a client sends after its message are no part of it, and are not kept.)
- `peer: string` — The client's address.
- `trailers: HashMap<string, string>` — Metadata sent back with the answer (in the trailers). A name that is not visible ASCII, or has a ':', or a value with a line break, makes the answer INTERNAL.

**Methods**

- `fn header(name: string) -> string` — A metadata value ("" when not sent).
- `fn context() -> Context` — Ends at the client's deadline (grpc-timeout), or when the server stops.

### class GrpcStream

A unary call waiting for its request body, then for its answer.

**Constructors**

- `new GrpcStream(id: int, window: long)`

**Fields**

- `id: int`
- `headers: HashMap<string, string>`
- `body: Bytes`
- `sendWindow: long`
- `queued: bool = false               // given to a worker (a running call)` — given to a worker (a running call)

### class GrpcConn

One HTTP/2 connection to a GrpcServer: its reader runs on its own thread;
calls are answered from the worker pool, one writer at a time.

**Constructors**

- `new GrpcConn(conn: TcpStream, server: GrpcServer)`

**Static members**

- `static fn u32(v: long) -> Bytes`
- `static fn read32(p: Bytes, at: int) -> long`
- `static fn hpHeader(out: Bytes, name: string, value: string)` — A header field, literal without indexing (no dynamic table to keep).
- `static fn percent(s: string) -> string` — grpc-message's percent-encoding (RFC 3986 unreserved and printable ASCII stay).
- `static fn unpercent(s: string) -> string`

**Fields**

- `conn: TcpStream`
- `server: GrpcServer`
- `peer: string`
- `activeAt: long` — When the client last did something about a call: sent (part of) a request, or was answered. Other frames do not count, so PINGs do not make a connection busy.

**Methods**

- `fn serve()` — Reads frames until the client goes away.
- `fn shutdown()` — Ends the connection politely (GOAWAY), then closes it: its reader stops.
- `fn finished()` — For GrpcServer: a worker is done with a call.
- `fn wants(st: GrpcStream) -> bool` — For GrpcServer: whether the client still waits for the call's answer.
- `fn reply(st: GrpcStream, message: Bytes, code: int, why: string, trailers: HashMap<string, string>, ctx: Context = null)` — Sends the answer: headers, the message (as the windows allow), then the trailers with the status; with `message` null, a trailers-only answer. While the windows are shut it waits until `ctx` (the call's; may be null) passes its deadline, and at most the server's sendTimeoutMs for each 16 KB; then it resets the stream. (The client writes the deadline, so that alone would be no limit.)
- `fn evictable(now: long) -> bool` — For GrpcServer: whether this connection may make room for a new one, being full: no call running, and for 2 s or more nothing from the client about one.
- `fn goesBefore(o: GrpcConn) -> bool` — For GrpcServer: whether this connection goes before `o`: one that never made a call before one that did, then the one quiet for longer.
- `fn evict()` — For GrpcServer: closes it for a new connection (GOAWAY, then the socket).

### class GrpcJob

A call waiting for a worker.

**Constructors**

- `new GrpcJob(conn: GrpcConn, stream: GrpcStream)`

**Fields**

- `conn: GrpcConn`
- `stream: GrpcStream`

### class GrpcAnswer

What a call came to, as a worker answers it.

**Constructors**

- `new GrpcAnswer()`

**Fields**

- `code: int = 0`
- `why: string = ""`
- `out: Bytes = null`
- `call: GrpcCall = null`
- `span: Span = null`

### class GrpcServer

A gRPC server: unary methods, each a function from the request message to
the answer, as protobuf bytes (handle) or JSON by a schema (handleJson).

**Constructors**

- `new GrpcServer()`

**Fields**

- `maxMessageBytes: int` — Requests (and answers) larger than this many bytes are refused (RESOURCE_EXHAUSTED). 4 MiB by default, as in other gRPC servers.
- `maxConcurrentCalls: int` — Calls a client may have open on one connection (set before listen()); more are refused (REFUSED_STREAM), and clients wait instead. 100 by default.
- `workers: int` — Threads that run calls (set before listen()): calls on every connection share them, and wait in a queue when all are busy. 4 per CPU by default.
- `maxConnections: int` — Connections open at once (set before listen()). When it is reached, one with no call running, whose client has sent no part of a call for 2 s, is closed for a new one: one that never made a call first, then the one quiet for longest. (PINGs and other frames do not make it busy.) With none like that, new ones are closed as they arrive, so a client cannot use up the descriptors (each one is a thread). 1024 by default. A connection must start a call within 10 s of connecting.
- `maxConnectionsPerAddress: int` — Of those, connections open at once from one address; more are closed as they arrive. 0 (the default): no limit, as clients behind a proxy share its address. Set it where clients connect directly: one that keeps making calls is never quiet.
- `idleTimeoutMs: int` — A connection with no call running for this many milliseconds, and no part of one sent, is told so (GOAWAY) and closed, PINGs or not. Clients connect again when they next call. 60000 by default; 0 = never.
- `sendTimeoutMs: int` — How long an answer waits for a client that does not take it: past this many milliseconds without room for 16 KB more in the client's flow-control windows, or past the call's own deadline, the call is reset and its worker freed; a connection that takes no bytes at all for as long is closed. 10000 by default; 0 = no limit but the call's deadline.
- `maxStalledPerConnection: int` — Answers of one connection that may wait at once for room in the client's windows, each on a worker; more are reset at once (2 by default). Waiting answers never hold more than half the workers in all, and a connection with 8 answers reset this way is closed.
- `stalledAnswers: AtomicInt          // answers waiting for windows now, in all` — answers waiting for windows now, in all
- `showErrors: bool = false` — Whether a handler's unexpected exception (anything but a GrpcError, a timeout or a cancellation) is told to the caller in grpc-message (off by default: its text can hold file paths, hosts or credentials). It is always written to standard error; the caller otherwise gets INTERNAL with "internal error".

**Methods**

- `fn handle(method: string, h: fn(GrpcCall, Bytes) -> Bytes) -> GrpcServer` — Answers `method` ("/package.Service/Method") with `h`, given the request message's bytes and returning the answer's.
- `fn handleJson(schema: ProtoSchema, method: string, requestType: string, responseType: string, h: fn(GrpcCall, JsonValue) -> JsonValue) -> GrpcServer` — Answers `method` with `h`, the messages decoded from and encoded to JSON by `schema` (as `requestType` and `responseType`, full names where the schema has a package). A request that does not decode is INVALID_ARGUMENT.
- `fn trace(t: Tracer) -> GrpcServer` — Records a server span per call with `t`, continuing the caller's trace.
- `fn listen(port: int)` — Serves on `port` (0: any free one; see port()) until stop().
- `fn listen(host: string, port: int)`
- `fn port() -> int` — The port it serves on (0 until listen() has bound it).
- `fn address() -> string` — Its address: "http://127.0.0.1:<port>".
- `fn stop()` — Stops accepting connections and cancels the calls running (their contexts end).
- `fn forget(g: GrpcConn)` — For GrpcConn: a connection that ended.
- `fn enqueue(j: GrpcJob)` — For GrpcConn: queues a call (waiting while the queue is full).

### class Grpc

Helpers shared by the server and the client.

**Static members**

- `static fn parseTimeout(t: string) -> long` — A grpc-timeout header ("250m", "5S", "1H") in milliseconds; -1 when absent or bad.
- `static fn formatTimeout(ms: long) -> string` — Milliseconds as a grpc-timeout header ("250m"; at most 8 digits).

### class GrpcClient

A gRPC client over one HTTP/2 connection (for one thread at a time).

  let c = GrpcClient.open("http://localhost:50051")
  let answer = c.call("/shop.Orders/Get", requestBytes)          // protobuf bytes

**Constructors**

- `new GrpcClient(url: string)`

**Static members**

- `static fn open(url: string) -> GrpcClient` — A client for "http://host:port" (h2c) or "https://host:port" (TLS, "h2" by ALPN). It connects on the first call, and again after the connection breaks.

**Fields**

- `metadata: HashMap<string, string>` — Metadata sent with every call ("authorization", say).
- `maxMessageBytes: int` — Answers larger than this many bytes are refused (RESOURCE_EXHAUSTED).
- `lastMetadata: HashMap<string, string>` — The headers and trailers of the last answer (names in lower case).

**Methods**

- `fn call(method: string, request: Bytes) -> Bytes` — Calls `method` ("/package.Service/Method") with a request message's bytes; the answer's bytes, or GrpcError with the status the server gave.
- `fn call(method: string, request: Bytes, ctx: Context) -> Bytes` — The same, bounded by `ctx`: its deadline goes to the server (grpc-timeout).
- `fn callJson(schema: ProtoSchema, method: string, requestType: string, responseType: string, request: JsonValue) -> JsonValue` — Calls `method` with a JSON request, encoded and the answer decoded by `schema`.
- `fn callJson(schema: ProtoSchema, method: string, requestType: string, responseType: string, request: JsonValue, ctx: Context) -> JsonValue`
- `fn close()` — Ends the connection (a later call makes a new one).

<!-- api:end -->
