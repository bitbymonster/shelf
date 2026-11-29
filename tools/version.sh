#!/bin/sh
# version.sh OUT: write the build label to OUT as a header, but only if it changed (so it never forces a rebuild
# by itself). Shown in Shelf's header. On a release branch release_X_Y (tools/make_release.sh) the label is X.Y.Z, Z the
# commits since the tag vX.Y.0; elsewhere it is BRANCH.COMMITS, the commits in the branch's history. A + at the end
# means uncommitted changes.
out=$1
raw=$(git rev-parse --abbrev-ref HEAD 2>/dev/null)
dirty=
git diff --quiet HEAD 2>/dev/null || dirty=+
case "$raw" in
release_[0-9]*_[0-9]*)
    xy=${raw#release_}
    x=${xy%_*}
    y=${xy#*_}
    label="$x.$y.$(git rev-list --count "v$x.$y.0..HEAD" 2>/dev/null)"
    ;;
*)
    label="$(echo "$raw" | tr -c 'A-Za-z0-9.\n' '-').$(git rev-list --count HEAD 2>/dev/null)"
    ;;
esac
tmp="$out.tmp"
echo "#define BUILD_LABEL \"$label$dirty\"" > "$tmp"
cmp -s "$tmp" "$out" || cp "$tmp" "$out"
