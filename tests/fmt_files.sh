#!/usr/bin/env bash
# `grav fmt` on a tree someone else wrote (issue #141): a symbolic link named
# x.grav is never followed, a hard link to a file outside is not written through,
# a file keeps its permission bits, and a link named on the command line is refused.
set -u
cd "$(dirname "$0")/.."
GRAV="${GRAVC:-build/gravc}"
case "$GRAV" in /*) ;; *) GRAV="$(pwd)/$GRAV" ;; esac
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
n=0
fail() { echo "FAIL (fmt files) $1"; exit 1; }
mkdir -p "$T/home/.ssh" "$T/repo/src"
printf 'export PATH=$HOME/bin:$PATH\nalias ll="ls -l"\n' > "$T/home/.bashrc"
printf 'ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIAbc user@host\n' > "$T/home/.ssh/authorized_keys"
printf 'fn  f(){}\n' > "$T/home/outside.grav"
printf 'fn main(){println( "hi" )}\n' > "$T/repo/src/main.grav"
chmod 600 "$T/repo/src/main.grav"
ln -s ../../home/.bashrc "$T/repo/src/bashrc.grav"
ln -s ../../home/.ssh/authorized_keys "$T/repo/src/keys.grav"
ln -s ../home/.ssh "$T/repo/ssh"
ln "$T/home/outside.grav" "$T/repo/src/hard.grav" 2>/dev/null || cp "$T/home/outside.grav" "$T/repo/src/hard.grav"
( cd "$T/home" && cat .bashrc .ssh/authorized_keys outside.grav ) > "$T/before"
( cd "$T/repo" && "$GRAV" fmt >"$T/out" 2>&1 ) || fail "grav fmt in the tree: exit $?"
( cd "$T/home" && cat .bashrc .ssh/authorized_keys outside.grav ) | cmp -s - "$T/before" || fail "a file outside the tree was changed"
n=$((n+1))
[ "$(cat "$T/repo/src/main.grav")" = "$(printf 'fn main() {\n    println("hi")\n}')" ] || fail "main.grav was not formatted"
[ "$(stat -c %a "$T/repo/src/main.grav")" = 600 ] || fail "main.grav lost its permission bits"
[ -L "$T/repo/src/bashrc.grav" ] || fail "a link was replaced"
n=$((n+1))
( cd "$T/repo" && "$GRAV" fmt src/bashrc.grav >"$T/out" 2>&1 ); rc=$?
[ $rc = 2 ] && grep -q "is a symbolic link" "$T/out" || fail "a link named on the command line: exit $rc"
( cd "$T/home" && cat .bashrc .ssh/authorized_keys outside.grav ) | cmp -s - "$T/before" || fail "a named link was written through"
n=$((n+1))
( cd "$T/repo" && "$GRAV" fmt --check >"$T/out" 2>&1 ) || fail "--check after formatting: exit $?"
n=$((n+1))
echo "fmt files: $n ok"
