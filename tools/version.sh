#!/bin/sh
# Print the emulator's version. On a release tag (vX.Y.Z) that is the tag; in
# a git checkout after a tag, git describe (1.0.0-3-gabc1234[-dirty]); in a
# checkout with no tag yet, VERSION plus the commit; without git, VERSION.
cd "$(dirname "$0")/.." || exit 1
base=$(cat VERSION)
if d=$(git describe --tags --match 'v[0-9]*' --dirty 2>/dev/null); then
    echo "${d#v}"
elif h=$(git rev-parse --short HEAD 2>/dev/null); then
    dirty=$(git diff --quiet HEAD -- 2>/dev/null || echo -dirty)
    echo "$base-g$h$dirty"
else
    echo "$base"
fi
