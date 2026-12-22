#!/bin/bash
# Builds, tests and packages CAIRN inside a distribution container (podman), from the
# tracked files with their uncommitted changes. One package per distribution release, because each
# links against that release's Qt.
#
#   packaging/linux/build-in-container.sh arch latest   -> dist/cairn-<ver>-1-x86_64.pkg.tar.zst
#   packaging/linux/build-in-container.sh fedora 44     -> dist/cairn-<ver>-1.fc44.x86_64.rpm
#   packaging/linux/build-in-container.sh ubuntu 26.04  -> dist/cairn_<ver>-ubuntu26.04_amd64.deb
#
# The package is then installed into a fresh container of the same release and started
# offscreen with --report, to catch missing dependencies.
set -euo pipefail
distro=$1
release=$2
root=$(cd "$(dirname "$0")/../.." && pwd)
dist="$root/dist"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$dist"
# Committed files with their uncommitted changes (stash create), so a release can be tried before committing.
tree=$(git -C "$root" stash create); tree=${tree:-HEAD}
git -C "$root" archive --format=tar.gz --prefix=cairn/ "$tree" > "$work/cairn-src.tar.gz"
version=$(sed -n 's/^project(cairn VERSION \([0-9.]*\).*/\1/p' "$root/CMakeLists.txt")

case $distro in
arch)
    image=docker.io/library/archlinux:$release
    deps="base-devel cmake ninja qt6-base qt6-svg qt6-tools vulkan-headers hicolor-icon-theme lib32-glibc lib32-gcc-libs appstream"
    # The 32-bit libraries are in multilib, which the image leaves commented out.
    install="printf '[multilib]\nInclude = /etc/pacman.d/mirrorlist\n' >> /etc/pacman.conf && pacman -Syu --noconfirm --needed"
    gen=ARCH
    ;;
fedora)
    image=registry.fedoraproject.org/fedora:$release
    deps="cmake ninja-build gcc-c++ rpm-build qt6-qtbase-devel qt6-qttools-devel qt6-linguist appstream qt6-qtsvg vulkan-headers libstdc++-devel.x86_64 libatomic.x86_64 glibc-devel.i686 libstdc++-devel.i686 libatomic.i686"
    # Both libstdc++-devel named: with only the i686 one asked for, dnf lets it satisfy gcc-c++ too,
    # and the 64-bit build has no headers. Fedora's libstdc++.so links libatomic for each arch.
    # A codec from Cisco's own server, which is down at times; Fedora has a stand-in for it.
    dnf="dnf install -y -q --disablerepo=fedora-cisco-openh264"
    install="$dnf --setopt=install_weak_deps=False"
    lib32=lib
    gen=RPM
    ;;
ubuntu | debian)
    image=docker.io/library/$distro:$release
    deps="cmake ninja-build g++ g++-multilib dpkg-dev file appstream qt6-base-dev qt6-tools-dev qt6-tools-dev-tools qt6-l10n-tools libqt6sql6-sqlite libvulkan-dev"
    install="apt-get update -qq && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends"
    lib32=lib/i386-linux-gnu
    gen=DEB
    ;;
*)
    echo "unknown distribution: $distro" >&2
    exit 2
    ;;
esac

if [ "$gen" = ARCH ]; then
    # By the PKGBUILD, as an ordinary user: makepkg refuses to run as root.
    git -C "$root" archive --format=tar.gz --prefix="cairn-$version/" "$tree" > "$work/cairn-$version.tar.gz"
    cat > "$work/build.sh" <<EOF
set -euo pipefail
$install $deps >/dev/null
useradd -m builder
cd /home/builder
cp /work/cairn-$version.tar.gz .
tar xzf cairn-$version.tar.gz --strip-components=3 cairn-$version/packaging/arch/PKGBUILD
chown -R builder: .
su builder -c "makepkg --noconfirm" > /tmp/makepkg.log 2>&1 || { tail -40 /tmp/makepkg.log; exit 1; }
grep "tests passed" /tmp/makepkg.log
cp cairn-$version-*-x86_64.pkg.tar.zst /work/
EOF
else
    cat > "$work/build.sh" <<EOF
set -euo pipefail
$install $deps >/dev/null
cd /tmp && tar xzf /work/cairn-src.tar.gz && cd cairn
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr -DCAIRN_LIB32_DIR=$lib32 > /tmp/cmake.log 2>&1 || { tail -30 /tmp/cmake.log; exit 1; }
grep -E "32-bit|CAIRN_HAVE_M32" /tmp/cmake.log || true
ninja -C build > /tmp/ninja.log 2>&1 || { grep -E "error|FAILED" -A3 /tmp/ninja.log | head -40; exit 1; }
QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure >/tmp/ctest.log || { cat /tmp/ctest.log; exit 1; }
tail -n 3 /tmp/ctest.log
cd build && cpack -G $gen >/dev/null
cp cairn*.rpm cairn*.deb /work/ 2>/dev/null || true
EOF
fi
podman run --rm -v "$work:/work:Z" "$image" bash /work/build.sh

if [ "$gen" = ARCH ]; then
    pkg=$(ls "$work"/cairn-*-x86_64.pkg.tar.zst)
    out="$dist/$(basename "$pkg")"
    check="pacman -Syu --noconfirm >/dev/null && pacman -U --noconfirm /work/$(basename "$pkg") >/dev/null"
elif [ "$gen" = RPM ]; then
    pkg=$(ls "$work"/cairn-*.rpm)
    out="$dist/$(basename "$pkg")"
    check="$dnf /work/$(basename "$pkg") >/dev/null"
else
    pkg=$(ls "$work"/cairn_*.deb)
    out="$dist/cairn_${version}-${distro}${release}_amd64.deb"
    check="apt-get update -qq && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq /work/$(basename "$pkg") >/dev/null"
fi
cat > "$work/check.sh" <<EOF
set -euo pipefail
$check
test -x /usr/bin/cairn
test "\$(cairn-system-libs /x/SteamLinuxRuntime_sniper/_v2-entry-point --verb=run -- echo out)" = out
test -f /usr/share/vulkan/implicit_layer.d/cairn_frames.json
test -f /usr/lib/systemd/user/cairn-watch.service
test -f /usr/share/metainfo/io.github.re_v0.Cairn.metainfo.xml
test -f /usr/share/applications/io.github.re_v0.Cairn.desktop
ls /usr/lib*/libcairn_frames.so /usr/lib/*/libcairn_frames.so 2>/dev/null || true
mkdir -p /tmp/home && HOME=/tmp/home XDG_RUNTIME_DIR=/tmp QT_QPA_PLATFORM=offscreen cairn --steam-root /nonexistent --report | head -n 3
EOF
podman run --rm -v "$work:/work:Z" "$image" bash /work/check.sh
cp "$pkg" "$out"
echo "$out"
