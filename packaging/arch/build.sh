#!/usr/bin/env bash
# Build the Arch package from the current working tree:
#   ./packaging/arch/build.sh   -> packaging/arch/cairn-<ver>-<rel>-x86_64.pkg.tar.zst
# Then install it yourself:  sudo pacman -U packaging/arch/cairn-*.pkg.tar.zst
# Extra makepkg flags are passed through, e.g. --nocheck.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../.." && pwd)"
ver=$(sed -n 's/^project(cairn VERSION \([0-9.]*\).*/\1/p' "$root/CMakeLists.txt")
[ -n "$ver" ] || { echo "no version in CMakeLists.txt" >&2; exit 1; }
sed -i "s/^pkgver=.*/pkgver=$ver/" "$here/PKGBUILD"

# The tracked and new (not ignored) files as they are now, uncommitted changes included.
tarball="$here/cairn-$ver.tar.gz"
(cd "$root" && git ls-files -co --exclude-standard -z \
  | tar --null -T - --transform "s,^,cairn-$ver/," -czf "$tarball")

cd "$here"
makepkg -f --cleanbuild "$@"
command -v namcap >/dev/null && namcap PKGBUILD cairn-"$ver"-*-x86_64.pkg.tar.zst || true
ls -1 "$here"/cairn-"$ver"-*-x86_64.pkg.tar.zst
