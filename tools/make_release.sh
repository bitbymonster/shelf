#!/bin/sh
# Begin release X.Y (README.md, "Releases"): the tag vX.Y.0 on main's last commit, and the
# branch release_X_Y from it, checked out.  Its builds are then X.Y.Z, Z the commits since the
# tag (tools/version.sh).  Nothing is pushed.
# Usage: tools/make_release.sh X Y
set -e
case "$1$2" in
'' | *[!0-9]*) echo "usage: $0 X Y (numbers)" >&2; exit 1 ;;
esac
[ $# -eq 2 ] || { echo "usage: $0 X Y" >&2; exit 1; }
cd "$(git rev-parse --show-toplevel)"
tag="v$1.$2.0"
branch="release_$1_$2"
if git rev-parse -q --verify "refs/tags/$tag" >/dev/null || git rev-parse -q --verify "refs/heads/$branch" >/dev/null; then
    echo "$tag or $branch exists already" >&2
    exit 1
fi
git tag -a "$tag" -m "Release $1.$2 begins" main
git branch "$branch" "$tag"
git switch "$branch"
echo "$branch from $tag; to publish: git push origin $tag $branch"
