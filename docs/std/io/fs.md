# File and Dir

`import "std/io"` (included in `import "std"`) · namespace `std.io`

`File` reads and writes files; `Dir` creates, lists and removes directories.
Reading a file that cannot be read (it is missing, a directory, or not
permitted) throws an `IOError` that says why; `readOr(fallback)` returns the
fallback instead. Writing methods return `false` when they fail, and `size()`
returns -1 for a missing file.

```grav
import "std"

fn main() {
    let dir = Path.combine(Dir.temp(), "grav-docs-demo")
    Dir.create(dir)
    let f = new File(Path.combine(dir, "notes.txt"))
    f.writeLine("first")
    f.appendLine("second")
    print(f.exists())
    print(f.size())
    print(f.readLines())
    print(Str.trim(f.read()))

    let copy = Path.combine(dir, "copy.txt")
    f.copyTo(copy)
    let names = Dir.list(dir)
    Sort.sort(names)
    print(names)

    new File(copy).delete()
    f.delete()
    print(Dir.remove(dir))
    print(new File(copy).readOr("(gone)"))
    try {
        new File(copy).read()
    } catch (e: IOError) {
        print("read failed: ${Str.contains(e.message(), "No such file")}")
    }
}
```

Output:

```text
true
13
["first", "second"]
first
second
["copy.txt", "notes.txt"]
true
(gone)
read failed: true
```

- `read`/`write`/`append` work with text; `readBytes` reads raw bytes into a
  [`Bytes`](../data/bytes.md) buffer, freed with it, and `readBinary`/`writeBinary`
  use the built-in `binary` (whose memory is never given back: prefer `readBytes`
  for a file read again and again).
- `write` replaces the file; `append` adds to its end. Both create it if needed.
- `modified()` is the last change time in Unix seconds.
- `Dir.list` returns names (not full paths), sorted.
- `Dir.create` creates the directory and any missing parents; `Dir.remove`
  removes an empty directory and `Dir.removeAll` a whole tree. `removeAll` never
  follows a symbolic link, also one swapped in for a directory while it runs (it
  opens each directory from its parent's descriptor), so it is safe on a tree
  another account can write to. The tree can be of any depth: only a few
  directories are open at a time.
- `copyTo` onto the file itself (its path spelled any way, or a symbolic or hard
  link to it) copies nothing, leaves the file as it is and returns `false`.
- **Permissions.** Files are created `0o666` and folders `0o777`, less the
  process's umask (usually readable by every account). For a secret,
  `f.write(data, 0o600)`, `f.writeBinary(data, 0o600)` and `Dir.create(path,
  0o700)` create them with that mode (a file that exists gets it too, before the
  data is written); `f.mode()` and `f.setMode(0o640)` read and change it, and
  `Process.setUmask(0o077)` changes the default for everything after. Files,
  sockets and pipes are close-on-exec: a program `Command` starts inherits none.
- **Shared files.** For a file several processes read and write, such as a
  cached token: `f.replace(data)` writes a new file beside it (0o600, or
  `f.replace(data, mode)`) and renames it over the old one, so a reader sees the
  old contents or the new, never part; it never follows a link or reuses a file
  that was there. `f.readIfOwned()` reads it only if it is a regular file of this
  user, checked on the file it opened, so nothing can be swapped in between (the
  temporary folder is everybody's); `null` otherwise. (`f.isOwned()` is the check
  alone, for when nothing is read after it.) `FileLock.acquire(path,
  10000)` lets one process at a time past, and one thread of it: the wait is in the
  kernel, so one of those waiting has the lock the moment it is let go. `null` when the wait
  runs out, and at once when the lock file cannot be opened. It is a `flock` lock:
  the `flock` command and other programs that use it are kept out too. (Such waits
  end by a signal to the waiting thread: `SIGRTMAX - 3` on Linux, `SIGURG`
  elsewhere, which a program should not use for itself.)
- Paths are plain strings; [`Path`](path.md) builds and takes them apart.

```grav
let lock = FileLock.acquire(Dir.temp() + "/app-token.lock", 10000)
try {
    let f = new File(Dir.temp() + "/app-token.json")
    let token = f.readIfOwned()
    if (token == null) { f.replace(fetchToken()) }
} finally { if (lock != null) { lock!.release() } }
```

## Folders, globs and large files

`Dir.walk(path)` lists every file under a folder; `Dir.find(path, "*.grav")`
filters them by a glob pattern; `Dir.size` adds up their sizes. For files too
large to read at once, `FileReader` reads one line at a time and `FileWriter`
writes through a buffer.

```grav
import "std"

fn main() {
    let root = Path.combine(Dir.temp(), "grav-docs-tree")
    Dir.removeAll(root)
    Dir.create(Path.combine(root, "src/util"))
    new File(Path.combine(root, "src/main.grav")).write("fn main() { }\n")
    new File(Path.combine(root, "src/util/text.grav")).write("// helpers\n")
    new File(Path.combine(root, "notes.txt")).write("todo\n")

    for (f in Dir.find(root, "*.grav")) { print(f[root.length + 1..]) }

    let w = new FileWriter(Path.combine(root, "log.txt"))
    for (i in 1..=3) { w.writeLine("line ${i}") }
    w.close()

    let r = new FileReader(Path.combine(root, "log.txt"))
    print(r.readLine())
    r.forEachLine(fn(line) { print("then: " + line) })

    print(Dir.removeAll(root))
}
```

Output:

```text
src/main.grav
src/util/text.grav
line 1
then: line 2
then: line 3
true
```

`FileReader.readLine()` returns a `string?`: the next line without its line break,
or `null` at the end of the file.

### Glob patterns

`Dir.glob("src/**/*.grav")` returns the paths matching a pattern, sorted: `*` is
any text within one name, `?` one character, `[abc]` one of, and `**` any number
of directories. As in a shell, `*` and `?` skip names starting with "." (write
`.*` for those), and `**` does not follow links to directories. `Dir.find(dir,
"*.grav")` matches names only, anywhere under `dir`.

However many `**` a pattern has, each directory is read once. In a pattern with two
or more `..` after a wildcard (`**/../**/../x`), whose paths would multiply, a
directory reached again by another path is not searched again. `..` does lead out of
the folder a pattern starts in, so refuse it in a pattern that comes from outside.

## API

<!-- api:begin (generated by docs/std/gen-api.js from the library source; do not edit) -->

### class File

**Constructors**

- `new File(path: string)`

**Methods**

- `fn name() -> string` — The path the file was opened with.
- `fn path() -> string` — The path the file was opened with.
- `fn exists() -> bool` — Whether a regular file exists at the path.
- `fn size() -> long` — Size in bytes (-1 if it does not exist); 64-bit, so large files are fine.
- `fn modified() -> long` — Last modification time (unix seconds), or -1.
- `fn setModified(unixSeconds: long) -> bool` — Sets the last modification (and access) time to `unixSeconds`, which may lie in the future (a cache can stamp a file with when it expires); false when the file is missing or cannot be changed.
- `fn read() -> string` — The whole file as text; IOError when it cannot be read (missing, a directory, no permission).
- `fn readOr(fallback: string) -> string` — The whole file as text, or `fallback` when it cannot be read.
- `fn write(data: string) -> bool` — Replaces the file's contents with `data`; whether it worked. A new file gets the usual permissions (0666 less the umask: usually readable by everyone).
- `fn write(data: string, mode: int) -> bool` — write, with the file's permission bits set to `mode` (such as 0o600: only this user) before the data goes in, whether the file is new or not: for secrets.
- `fn append(data: string) -> bool` — Adds `data` at the end of the file (creating it); whether it worked.
- `fn mode() -> int` — The file's permission bits (such as 0o644), or -1 when it does not exist.
- `fn setMode(mode: int) -> bool` — Sets the file's permission bits (0o600, 0o644...); whether it worked.
- `fn replace(data: string, mode: int) -> bool` — Replaces the contents whole, with permission bits `mode` (0o600: only this user) from the start: written to a new file beside it, then renamed over it, so another process reading it at the same moment sees the old contents or the new, never part. Never follows a link, never reuses a file that was there; whether it worked.
- `fn replace(data: string) -> bool` — replace, with the usual bits for a file only this user reads (0o600).
- `fn isOwned() -> bool` — Whether it is a regular file (not a link to one) owned by this process's user. A check alone: where others can write and delete, as in a shared folder without the sticky bit, the file can be swapped before a later read. To read it, readIfOwned.
- `fn readIfOwned() -> string?` — The contents, if the file is a regular file (not a link) owned by this process's user; null if it is missing or is not. The check and the read are on one open file, so nothing can be swapped in between: for files kept where others can write, such as the temporary folder. IOError when it is such a file but cannot be read.
- `fn writeLine(line: string) -> bool` — Adds a line (with "\n") at the end of the file; whether it worked.
- `fn appendLine(line: string) -> bool` — Adds a line (with "\n") at the end of the file; whether it worked.
- `fn readLines() -> Array<string>` — Lines of the file (handles \n and \r\n); IOError when it cannot be read.
- `fn lines() -> FileReader` — The lines one at a time, read as the loop asks for them: for files too big to hold. `for (line in new File("big.log").lines())`.
- `fn writeLines(lines: Array<string>) -> bool` — Replaces the contents with the lines joined by "\n"; whether it worked.
- `fn readBytes() -> Bytes` — The whole file as a Bytes buffer, which frees it with its last reference; IOError when it cannot be read, or holds more than the 2 GiB a Bytes can.
- `fn readBinary() -> binary` — The whole file as raw bytes (NUL-safe); IOError when it cannot be read. Nothing frees a `binary`: its memory stays for the rest of the program, so for a large file, or one read again and again (a server's), use readBytes().
- `fn writeBinary(data: binary) -> bool` — Replaces the file's contents with raw bytes; whether it worked.
- `fn writeBinary(data: binary, mode: int) -> bool` — writeBinary, with the file's permission bits set to `mode` first (as write).
- `fn appendBinary(data: binary) -> bool` — Adds raw bytes at the end of the file; whether it worked.
- `fn delete() -> bool` — Deletes the file; whether it worked.
- `fn copyTo(dest: string) -> bool` — Byte-for-byte copy (works for binary files); whether it worked. The copy gets this file's permission bits before any data goes in, so a copy of a 0600 file is 0600 too, also over an existing file with looser ones. When `dest` is this same file (its path spelled any way, or a link to it), nothing is copied, the file keeps its contents and the result is false.
- `fn moveTo(dest: string) -> bool` — Renames or moves the file to `dest`; whether it worked.

### class Dir

Directory operations on paths.

**Static members**

- `static fn exists(path: string) -> bool` — Whether a directory exists at `path`.
- `static fn create(path: string) -> bool` — Creates the directory and any missing parents (like mkdir -p).
- `static fn create(path: string, mode: int) -> bool` — create, with the directories it makes given permission bits `mode` (such as 0o700: only this user; the umask can take bits away).
- `static fn remove(path: string) -> bool` — Removes an empty directory.
- `static fn list(path: string) -> Array<string>` — Entry names (not paths), sorted, without "." and "..".
- `static fn isFile(path: string) -> bool` — Whether a regular file exists at `path`.
- `static fn current() -> string` — The working directory.
- `static fn change(path: string) -> bool` — Changes the working directory; whether it worked.
- `static fn temp() -> string` — The system temporary directory ($TMPDIR, else /tmp).
- `static fn entries(path: string) -> DirEntries` — Entry names (not paths) one at a time, in the order the system lists them (unsorted), without "." and "..": for directories too big to list at once.
- `static fn files(path: string) -> DirFiles` — Every file under `path`, recursively, one at a time (unsorted, as paths starting with `path`): walk() without holding them all.
- `static fn walk(path: string) -> Array<string>` — Every file under `path`, recursively, as paths starting with `path`, sorted.
- `static fn find(path: string, pattern: string) -> Array<string>` — The files under `path` (recursively) whose name matches a glob pattern such as "*.grav" or "test_?.txt" (* any text, ? one character, [abc] one of).
- `static fn glob(pattern: string) -> Array<string>` — The paths matching a glob pattern, sorted: `*` any text within one name, `?` one character, `[abc]` one of, and `**` any number of directories ("src/**/*.grav", "logs/*.log", "/etc/*.conf"). As in a shell, `*` and `?` do not match a leading "." (write ".*" for hidden files), and links to directories are not followed by `**`. Each directory is read once, however many `**` the pattern has. In a pattern with two or more ".." after a wildcard, a directory reached again by another path is not searched again.
- `static fn removeAll(path: string) -> bool` — Removes a directory and everything in it (like rm -r); whether it worked. Symbolic links are removed, not followed, also when one is swapped in for a directory while it runs: each directory is opened from its parent's descriptor without following links, never by its path again. The tree may be of any depth: only a few directories are open at a time.
- `static fn isLink(path: string) -> bool` — Whether `path` is a symbolic link.
- `static fn size(path: string) -> long` — The total size in bytes of the files under `path`.

### class FileReader implements Iterator<string>

Reads a text file one line at a time, without loading it all: for large files.

  for (line in new FileReader("big.log")) { ... }       // closed at the end
  let r = new FileReader("big.log")
  while (true) { let line = r.readLine(); if (line == null) { break }  ... }
  r.close()

**Constructors**

- `new FileReader(path: string)` — Opens `path` for reading; IOError when it cannot be opened.

**Static members**

- `static fn stdin() -> FileReader` — Standard input, line by line (see IO.lines).

**Fields**

- `readonly path: string` — The path being read.

**Methods**

- `fn readLine() -> string?` — The next line without its line break (\n or \r\n), or null at the end of the file.
- `fn hasNext() -> bool` — Whether there is another line (what `for (line in reader)` asks; the file is closed at its end).
- `fn next() -> string` — The next line (StateError at the end of the file).
- `fn forEachLine(f: fn(string))` — Calls f with each remaining line, then closes the file.
- `fn close()` — Closes the file (safe to call twice).

### class DirEntries implements Iterator<string>

A directory's entry names, read as they are asked for (see Dir.entries).

**Constructors**

- `new DirEntries(path: string)`

**Methods**

- `fn hasNext() -> bool`
- `fn next() -> string`
- `fn close()` — Stops reading (done by itself at the end).

### class DirFiles implements Iterator<string>

The files under a directory, recursively, found as they are asked for (see Dir.files).

**Constructors**

- `new DirFiles(path: string)`

**Methods**

- `fn hasNext() -> bool`
- `fn next() -> string`

### class FileLock

An exclusive lock that processes on this machine share, held on a file (created if
needed, readable by this user only): one process at a time gets past acquire, and one
thread of it.
Released by release(), or when it is no longer referenced, or when the process ends.

  let lock = FileLock.acquire("/var/run/app/token.lock", 10000)
  try { ... } finally { if (lock != null) { lock.release() } }

**Static members**

- `static fn tryAcquire(path: string) -> FileLock?` — The lock if no other process holds it; null at once when one does, or when the file cannot be opened (a folder that cannot be written, or a link).
- `static fn acquire(path: string, waitMs: long) -> FileLock?` — Waits up to `waitMs` milliseconds for the lock, in the kernel: one of those waiting has it the moment the holder lets go (no order among them is promised). null when the time runs out, and at once when the file cannot be opened (no point waiting: callers usually go on without the lock).

**Fields**

- `readonly path: string` — The file the lock is held on.

**Methods**

- `fn held() -> bool` — Whether it is still held by this one.
- `fn release()` — Lets the next process have it; again does nothing.

### class FileWriter

Writes a file piece by piece through a buffer: for large or incremental output.

**Constructors**

- `new FileWriter(path: string, append: bool)` — Opens `path` for writing, replacing it, or adding to its end when `append` is true; IOError when it cannot be opened.
- `new FileWriter(path: string)` — Opens `path` for writing, replacing it.

**Fields**

- `readonly path: string` — The path being written.

**Methods**

- `fn write(text: string) -> FileWriter` — Writes text; IOError after close().
- `fn writeLine(text: string) -> FileWriter` — Writes text and a line break.
- `fn flush()` — Sends buffered text to the file now.
- `fn close()` — Flushes and closes the file (safe to call twice).

<!-- api:end -->
