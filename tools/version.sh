#!/bin/sh
# version.sh OUT: write the build label to OUT as a header, but only if it changed (so it never forces a rebuild
# by itself). The label is BRANCH.COMMITS, the commits in this branch's history, with a + when the tree has
# uncommitted changes. Shown in Shelf's header.
out=$1
branch=$(git rev-parse --abbrev-ref HEAD 2>/dev/null | tr -c 'A-Za-z0-9.\n' '-')
count=$(git rev-list --count HEAD 2>/dev/null)
dirty=
git diff --quiet HEAD 2>/dev/null || dirty=+
tmp="$out.tmp"
echo "#define BUILD_LABEL \"$branch.$count$dirty\"" > "$tmp"
cmp -s "$tmp" "$out" || cp "$tmp" "$out"
