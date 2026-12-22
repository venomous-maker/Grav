# Compress

`import "std/data"` (included in `import "std"`) · namespace `std.data`

gzip, zlib and raw deflate compression, using the system's zlib (loaded the
first time it is needed). The formats are the ones `.gz` files, HTTP
`Content-Encoding` and zip archives use, so the results interoperate with
`gzip`, browsers and other languages.

```grav
import "std"

fn main() {
    let text = Str.repeat("the same words again and again ", 300)
    let packed = Compress.gzipText(text)
    print("${text.length} bytes -> under 1%: ${packed.size() * 100 < text.length}, gzip: ${Compress.isGzip(packed)}")
    print(Compress.gunzipText(packed) == text)

    let z = Compress.deflate(Bytes.fromString(text), 9)
    print(Compress.inflate(z).size())

    try {
        Compress.decompress(Compress.gzipText(Str.repeat("a", 100000)), 1000)
    } catch (e: ValueError) {
        print(e.message())
    }
}
```

Output:

```text
9300 bytes -> under 1%: true, gzip: true
true
9300
the data decompresses to more than the limit
```

- **gzip:** `gzip(data[, level])`, `gunzip(data)`, `gzipText`, `gunzipText`.
  Levels go from 1 (fastest) to 9 (smallest), 0 stores without compressing; the
  default is 6.
- **zlib** (HTTP's `deflate`): `deflate(data[, level])` and `inflate(data)`.
  **Raw deflate** (no header, as in zip files): `deflateRaw` and `inflateRaw`.
- **Any of them:** `decompress(data, maxBytes)` detects the format and stops
  with `ValueError` past `maxBytes`, so a small hostile input cannot expand into
  gigabytes (`gunzip`, `inflate` and `inflateRaw` allow up to 64 MiB).
- `isGzip(data)` and `isZlib(data)` look at the first bytes.
- Corrupt or truncated input throws `ValueError` saying which. Without zlib,
  `Compress.available()` is false and the calls throw `StateError`.
- [`HttpServer.compress(true)`](../net/http_server.md) and
  [`HttpClient`](../net/http_client.md) use this for HTTP compression, with
  Brotli and zstd below.

## Brotli and zstd

`Brotli` and `Zstd` are separate libraries (libbrotli, libzstd), loaded the
first time they are used; each class's `available()` says whether it could be.

```grav
import "std"

fn main() {
    let page = Bytes.fromString(Str.repeat("<li class=\"item\">an item</li>\n", 400))
    if (Brotli.available() && Zstd.available()) {
        let br = Brotli.compress(page)
        let zs = Zstd.compress(page)
        print("${page.size()} bytes: gzip ${Compress.gzip(page).size()}, br ${br.size()}, zstd ${zs.size()}")
        print("${Brotli.decompress(br).size()} ${Zstd.decompress(zs).size()} ${Zstd.isZstd(zs)}")
        try {
            Zstd.decompress(zs, 1000)
        } catch (e: ValueError) {
            print(e.message())
        }
    }
}
```

Output:

```text
12000 bytes: gzip 98, br 34, zstd 46
12000 12000 true
the data decompresses to more than the limit
```

- **Zstd** (`zstd`): `compress(data[, level])`, `decompress(data[, maxBytes])`.
  Levels run from 1 (fastest) to 19 (smallest; up to 22 needs much more
  memory), with 3 the default; negative levels are faster still. It is several
  times faster than gzip and usually smaller. Frames written one after another
  decompress as one.
- **Brotli** (`br`): `compress(data[, quality])`, `decompress(data[, maxBytes])`.
  Quality runs from 0 to 11, with 5 the default. Brotli is the smallest of the
  three for text, but slower to compress than gzip.
- **Limits.** `decompress` stops with `ValueError` past `maxBytes` (64 MiB by
  default), and on corrupt or truncated input. Pass a larger `maxBytes` for
  data you trust, or use the streaming readers.
- **HTTP.** A server with `compress(true)` answers with the first of
  `server.encodings` the client accepts: `zstd` (level 3), then `br` (quality
  4), then `gzip` (level 5). `HttpClient` asks for every coding it can decode.
  On a 33 KB JSON response, zstd took a quarter of gzip's time for 20% fewer
  bytes; Brotli took about twice gzip's time for 28% fewer.

## Streams

`GzipWriter` and `GzipReader` compress and decompress a piece at a time, so a
file of any size passes through in a little memory: 200 MB compressed in pieces
peaks at about 2 MB, against 210 MB for `Compress.gzip` on the whole, at the same
speed.

```grav
import "std"

fn main() {
    let path = Dir.temp() + "/notes.gz"
    let gz = GzipWriter.toFile(path)                      // or new GzipWriter(fn(b: Bytes) { ... })
    for (i in 0..3) { gz.writeString("line ${i}\n") }
    gz.finish()                                           // writes the end; closes the file
    print("${gz.bytesIn} bytes in")
    let r = GzipReader.fromFile(path)                     // or new GzipReader(fn(n: int) -> Bytes { ... })
    while (true) {
        let part = r.read(4)                              // up to 4 bytes at a time
        if (part.isEmpty()) { break }
        print(Str.replace(part.toString(), "\n", "|"))
    }
    new File(path).delete()
}
```

Output:

```text
21 bytes in
line
 0|l
ine 
1|li
ne 2
|
```

- **Sinks and sources are functions**, so streams chain: a
  [TarWriter](tar.md) writing into a `GzipWriter` makes a `.tar.gz`.
  `GzipReader`'s source is asked for up to n bytes and returns an empty `Bytes` at
  the end.
- **Members written one after another** (as `cat a.gz b.gz` makes) read as one
  stream. Data that ends too soon, or is not gzip, is a `ValueError`.

## API

<!-- api:begin (generated by docs/std/gen-api.js from the library source; do not edit) -->

### class Compress

gzip, zlib and raw deflate compression.

**Static members**

- `static fn available() -> bool` — Whether zlib could be loaded (compression works).
- `static fn libraryVersion() -> string` — The zlib version in use ("1.3.1"), "" without zlib.
- `static fn gzip(data: Bytes) -> Bytes` — gzip-compressed (the .gz and HTTP "gzip" format) at the default level 6.
- `static fn gzip(data: Bytes, level: int) -> Bytes` — gzip at a level from 1 (fastest) to 9 (smallest); 0 stores without compressing.
- `static fn gunzip(data: Bytes) -> Bytes` — The bytes of gzip (or zlib) data; ValueError when corrupt or past 64 MiB (a megabyte of zeros compresses to a kilobyte: for more, decompress(data, maxBytes)).
- `static fn deflate(data: Bytes) -> Bytes` — zlib-compressed (the HTTP "deflate" format).
- `static fn deflate(data: Bytes, level: int) -> Bytes` — zlib at a level from 0 to 9.
- `static fn deflateRaw(data: Bytes) -> Bytes` — Raw deflate, with no header or checksum (as in zip files).
- `static fn inflate(data: Bytes) -> Bytes` — The bytes of zlib (or gzip) data, at most 64 MiB (as gunzip).
- `static fn inflateRaw(data: Bytes) -> Bytes` — The bytes of raw deflate data, at most 64 MiB (as gunzip).
- `static fn decompress(data: Bytes, maxBytes: int) -> Bytes` — Decompresses gzip, zlib or raw deflate data (whichever it is), producing at most `maxBytes` bytes (ValueError beyond that).
- `static fn gzipText(text: string) -> Bytes` — Text gzip-compressed.
- `static fn gunzipText(data: Bytes) -> string` — gzip data decompressed to text.
- `static fn isGzip(data: Bytes) -> bool` — Whether the data starts like gzip (1f 8b).
- `static fn isZlib(data: Bytes) -> bool` — Whether the data starts like a zlib stream.

### class GzipWriter

gzip written a piece at a time: each write hands the compressed output
made so far to the sink (or the file), so nothing needs to fit in memory.

  let gz = GzipWriter.toFile("backup.tar.gz")
  gz.write(chunk); ...; gz.finish()                     // finish() writes the end

**Constructors**

- `new GzipWriter(sink: fn(Bytes), level: int = 6)` — Compressed output goes to `sink`, in pieces, as it is made.

**Static members**

- `static fn toFile(path: string, level: int = 6) -> GzipWriter` — Compressed output to the file at `path` (replaced); IOError when it cannot be opened.

**Fields**

- `bytesIn: long = 0` — Bytes given to write, and compressed bytes handed on.
- `bytesOut: long = 0`

**Methods**

- `fn write(data: Bytes) -> GzipWriter`
- `fn writeString(text: string) -> GzipWriter`
- `fn finish()` — Ends the stream (writing its trailer) and closes the file; once.

### class GzipReader

gzip read a piece at a time: compressed input comes from the source (or
the file) as needed, and read() gives up to `max` bytes of the original.
Members written one after another read as one stream.

  let gz = GzipReader.fromFile("backup.tar.gz")
  while (true) { let part = gz.read(65536); if (part.isEmpty()) { break }; ... }

**Constructors**

- `new GzipReader(source: fn(int) -> Bytes)` — Compressed input is asked of `source` (up to the number of bytes given; an empty result means there is no more).

**Static members**

- `static fn fromFile(path: string) -> GzipReader` — Reads the gzip file at `path`; IOError when it cannot be opened.

**Methods**

- `fn read(max: int = 65536) -> Bytes` — Up to `max` bytes of the original; empty at the end. ValueError on bad data.
- `fn readAll() -> Bytes` — Everything left, at once.

### class Brotli

Brotli compression (RFC 7932), using the system's libbrotli: smaller than
gzip for text, and what browsers ask for as `br`.

  let packed = Brotli.compress(Bytes.fromString(page))
  let back = Brotli.decompress(packed)

**Static members**

- `static fn available() -> bool` — Whether libbrotli could be loaded.
- `static fn libraryVersion() -> string` — The library's version ("1.1.0").
- `static fn compress(data: Bytes, quality: int = 5) -> Bytes` — Compresses at quality 0 (fastest) to 11 (smallest, and slow); 5 by default, about as fast as gzip and smaller.
- `static fn decompress(data: Bytes, maxBytes: int = 1 << 26) -> Bytes` — Decompresses; ValueError when the data is corrupt, or would come to more than `maxBytes` (64 MiB by default).

### class Zstd

Zstandard compression (RFC 8878), using the system's libzstd: fast at
every level, and smaller than gzip.

  let packed = Zstd.compress(Bytes.fromString(log))
  let back = Zstd.decompress(packed)

**Static members**

- `static fn available() -> bool` — Whether libzstd could be loaded.
- `static fn libraryVersion() -> string` — The library's version ("1.5.7").
- `static fn compress(data: Bytes, level: int = 3) -> Bytes` — Compresses at `level`: 1 (fastest) to 19 (smallest; up to 22 uses much more memory), 3 by default. Negative levels are faster still.
- `static fn decompress(data: Bytes, maxBytes: int = 1 << 26) -> Bytes` — Decompresses (several frames one after another too); ValueError when the data is corrupt, or would come to more than `maxBytes` (64 MiB by default).
- `static fn isZstd(data: Bytes) -> bool` — Whether the data starts like a zstd frame.

<!-- api:end -->
