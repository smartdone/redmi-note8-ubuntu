#!/bin/bash
# Runs in the build container: generates a kernel patch from an edit step,
# leaving the (already patched) tree in /work/linux unchanged.
#   mkpatch.sh <out.patch> <file>... -- <command run in the tree>
set -euo pipefail
out=$1; shift
files=()
while [ "$1" != -- ]; do files+=("$1"); shift; done; shift
cd /work/linux
tmp=/work/mkpatch; rm -rf "$tmp"; mkdir -p "$tmp/a" "$tmp/b"
for f in "${files[@]}"; do
    mkdir -p "$tmp/a/$(dirname "$f")"
    [ -e "$f" ] && cp "$f" "$tmp/a/$f"
done
"$@"
for f in "${files[@]}"; do
    mkdir -p "$tmp/b/$(dirname "$f")"; cp "$f" "$tmp/b/$f"
    # restore
    if [ -e "$tmp/a/$f" ]; then cp "$tmp/a/$f" "$f"; else rm -f "$f"; fi
done
(cd "$tmp" && for f in "${files[@]}"; do
    if [ -e "a/$f" ]; then diff -u "a/$f" "b/$f" || true
    else diff -u /dev/null "b/$f" | sed "1s#^--- /dev/null.*#--- /dev/null#" || true; fi
 done) | sed -E 's#^(---|\+\+\+) ([ab]/[^\t]*)\t.*#\1 \2#' > "$out"
rm -rf "$tmp"
echo ">> $out: $(grep -c '^+' "$out") added lines"
