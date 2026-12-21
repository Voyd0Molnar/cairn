#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# Signs the packages of the draft release the "Release packages" workflow made, adds the
# signatures and the public key, and publishes it after asking:
#   packaging/publish-release.sh v0.20.0
set -euo pipefail
tag=$1
key=8E5BE1576DAA07CFFBE4FE66BCFC9EF7CA9E68B7
repo=Voyd0Molnar/cairn
here=$(cd "$(dirname "$0")" && pwd)
[ "$(gh release view "$tag" -R "$repo" --json isDraft -q .isDraft)" = true ] || { echo "$tag is not a draft" >&2; exit 1; }
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
gh release download "$tag" -R "$repo" -D "$work"
cd "$work"
rm -f -- *.sig re-v0-packages.asc # from an earlier, unfinished run
sha256sum --strict -c SHA256SUMS
for f in *; do
    gpg --yes --local-user "$key" --detach-sign -o "$f.sig" "$f"
    gpg --batch --status-fd 1 --verify "$f.sig" "$f" 2>/dev/null | grep "VALIDSIG $key" >/dev/null
done
cp "$here/re-v0-packages.asc" .
ls -l
read -rp "Publish $tag with these files? [y/N] " answer
[ "$answer" = y ] || { echo "Still a draft, nothing uploaded."; exit 0; }
gh release upload "$tag" -R "$repo" --clobber -- *.sig re-v0-packages.asc
gh release edit "$tag" -R "$repo" --draft=false
