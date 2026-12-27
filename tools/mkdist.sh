#!/bin/bash
# Build the Linux binary bundle: dist/emu1616-VERSION-linux-ARCH.tar.gz and its
# .sha256. The emulator is built afresh in build-dist/ with SDL2 bundled in
# lib/ (found through an $ORIGIN rpath), so the bundle needs no SDL2 package.
# Build it on the oldest Linux it should run on: the binary needs that glibc
# or newer. The release workflow (.github/workflows/ci.yml) uses Ubuntu 22.04.
#
# usage: tools/mkdist.sh [--release]
#   --release   refuse a version that is not a clean vX.Y.Z tag matching VERSION
set -euo pipefail

repo=$(cd "$(dirname "$0")/.." && pwd)
cd "$repo"
v=$(tools/version.sh)
if [ "${1:-}" = --release ]; then
    [ "$v" = "$(cat VERSION)" ] || { echo "version $v is not a clean tag v$(cat VERSION)" >&2; exit 1; }
fi
name=emu1616-$v-linux-$(uname -m)
stage=dist/$name
rm -rf "$stage" "dist/$name.tar.gz" "dist/$name.tar.gz.sha256"
mkdir -p "$stage"/{bin,lib,tools,licences,builtin-rom}

make -s BUILD=build-dist LDFLAGS="-Wl,-rpath,'\$\$ORIGIN/../lib'" -j"$(nproc)"
cp build-dist/emu1616 "$stage/bin/"
strip "$stage/bin/emu1616"

sdl=$(ldd build-dist/emu1616 | awk '/libSDL2-2\.0\.so/ {print $3}')
[ -n "$sdl" ] || { echo "libSDL2 not found in ldd output" >&2; exit 1; }
cp -L "$sdl" "$stage/lib/libSDL2-2.0.so.0"
for f in /usr/share/doc/libsdl2-2.0-0/copyright /usr/share/licenses/sdl2/LICENSE.txt; do
    [ -f "$f" ] && { cp "$f" "$stage/licences/SDL2.txt"; break; }
done
[ -f "$stage/licences/SDL2.txt" ] || { echo "SDL2 licence file not found" >&2; exit 1; }

cp tools/disklib.py tools/emu1616ctl "$stage/tools/"
cp -r docs "$stage/"
cp README.md CHANGES.md LICENSE VERSION "$stage/"
cp builtin-rom/README.md "$stage/builtin-rom/"
cp vendor/musashi/readme.txt "$stage/licences/Musashi.txt"
cp vendor/musashi/softfloat/README.txt "$stage/licences/SoftFloat.txt"
cp vendor/nuklear/LICENSE "$stage/licences/Nuklear.txt"
cp vendor/z80/LICENSE "$stage/licences/z80.txt"

cat > "$stage/INSTALL.txt" <<EOF
Applix 1616 emulator $v, Linux $(uname -m) binary

Unpack anywhere and run:

    bin/emu1616                 the window, with 1616/OS V4.7x built in
    bin/emu1616 --help          every option
    bin/emu1616 --version

The bundle carries its own SDL2 (lib/). It needs glibc $(ldd --version | head -1 | awk '{print $NF}') or newer,
zlib (libz.so.1, part of every Linux base system) and a desktop session (X11 or Wayland). tools/disklib.py and tools/emu1616ctl
need Python 3. README.md and docs/ describe the emulator; CHANGES.md lists
what each release changed.

Licences: LICENSE (MIT) for the emulator, builtin-rom/README.md for the
built-in ROM, and licences/ for the bundled third-party code.
EOF

# Smoke test the staged copy: it must start and boot without the build tree.
SDL_VIDEODRIVER=dummy "$stage/bin/emu1616" --headless --seconds 2 > /dev/null 2>&1
[ "$("$stage/bin/emu1616" --version)" = "emu1616 $v" ]

tar -C dist -czf "dist/$name.tar.gz" "$name"
(cd dist && sha256sum "$name.tar.gz" > "$name.tar.gz.sha256")
rm -rf "$stage"
echo "dist/$name.tar.gz"
