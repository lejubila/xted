#!/bin/sh
# The files of a release in build/release/, from a clean build of both systems:
#   xted-<v>-linux-<arch>            the static binary (musl), for x86_64, aarch64, armv7, armv6
#   xted-<v>-linux-<arch>.tar.gz     with xt, the catalogs and the manual pages (bin/, share/)
#   xted-<v>-windows-<arch>.zip      xted.exe, the catalogs, README and LICENSE: x86_64, arm64
#   xted_<v>_<arch>.deb, .apk, xted-<v>-1.<arch>.rpm, xted-<v>-1-<arch>.pkg.tar.zst
#                                    the packages of the distributions (packaging/nfpm.yaml)
#   install.sh, install.ps1          the installers
#   SHA256SUMS
#   NOTES.md                         the draft of the notes (packaging/NOTES.in.md): the commands
#                                    to install are ready, the news (TODO) are written by hand
# The version is src/version.h's. Each binary must stay under the limit of SPEC.md. The ARM
# binaries of Linux need zig (make ARCH=...), the packages nfpm (in ~/.local/opt/nfpm, or NFPM=).
#   tools/release.sh            both systems
#   tools/release.sh --no-win   Linux only (no MinGW at hand)
#   tools/release.sh --no-pkg   without the packages (no nfpm at hand)
set -eu

LIMIT=1048576                       # 1 MB: SPEC.md
LINUX_ARCHS="aarch64 armv7 armv6"   # besides x86_64

cd "$(dirname "$0")/.."
V=$(sed -n 's/^#define XTED_VERSION "\(.*\)"$/\1/p' src/version.h)
[ -n "$V" ] || { echo "release: no XTED_VERSION in src/version.h" >&2; exit 1; }
win=1
pkg=1
for o in "$@"; do
    case $o in
    --no-win) win=0 ;;
    --no-pkg) pkg=0 ;;
    *) echo "release: unknown option $o" >&2; exit 1 ;;
    esac
done
R=build/release

command -v zig >/dev/null 2>&1 || [ -n "${ZIG:-}" ] || [ -x "$HOME/.local/opt/zig/zig" ] ||
    { echo "release: zig is needed for the ARM binaries (https://ziglang.org/download/)" >&2
      exit 1; }

if [ "$pkg" = 1 ]; then
    if [ -z "${NFPM:-}" ]; then
        NFPM=$HOME/.local/opt/nfpm/nfpm
        [ -x "$NFPM" ] || NFPM=nfpm
    fi
    command -v "$NFPM" >/dev/null 2>&1 ||
        { echo "release: the packages need nfpm (https://nfpm.goreleaser.com), or --no-pkg" >&2
          exit 1; }
fi

size_ok() {
    s=$(wc -c < "$1")
    echo "release: $1: $s bytes (limit $LIMIT)"
    [ "$s" -le "$LIMIT" ] || { echo "release: $1 is over the limit" >&2; exit 1; }
}

rm -rf "$R" build/static build/win build/win-arm64
for a in $LINUX_ARCHS; do rm -rf "build/linux-$a"; done
mkdir -p "$R"

# ---- Linux ----------------------------------------------------------------
# linux_pkg arch binary: the binary alone and the tar.gz
linux_pkg() {
    file "$2" | grep -q "statically linked" ||
        { echo "release: $2 is not static (is musl-gcc installed?)" >&2; exit 1; }
    size_ok "$2"
    cp "$2" "$R/xted-$V-linux-$1"
    S=$R/stage/xted-$V
    rm -rf "$R/stage"
    mkdir -p "$S/bin" "$S/share/xted/lang" "$S/share/man/man1" "$S/share/man/it/man1" \
             "$S/share/applications" "$S/share/icons/hicolor/scalable/apps" "$S/share/xted/desktop"
    cp "$2" "$S/bin/xted"
    ln -s xted "$S/bin/xt"
    cp lang/* "$S/share/xted/lang/"
    cp man/xted.1 "$S/share/man/man1/"
    cp man/it/xted.1 "$S/share/man/it/man1/"
    cp LICENSE README.md "$S/"
    cp desktop/xted.desktop "$S/share/applications/"
    cp desktop/xted.svg "$S/share/icons/hicolor/scalable/apps/"
    cp desktop/dolphin-xted.desktop desktop/xted.nemo_action "$S/share/xted/desktop/"
    chmod 755 "$S/bin/xted"
    chmod 644 "$S"/share/xted/lang/* "$S"/share/man/man1/* "$S"/share/man/it/man1/* \
              "$S"/share/applications/* "$S"/share/icons/hicolor/scalable/apps/* \
              "$S"/share/xted/desktop/*
    tar -C "$R/stage" --owner=0 --group=0 -czf "$R/xted-$V-linux-$1.tar.gz" "xted-$V"
    rm -rf "$R/stage"
}

make >/dev/null
linux_pkg x86_64 build/static/xted
for a in $LINUX_ARCHS; do
    make ARCH="$a" >/dev/null
    linux_pkg "$a" "build/linux-$a/xted"
done

# ---- the packages ---------------------------------------------------------
# package format nfpm-arch binary file: file has @ for the version, as in share/xted/package
package() {
    S=$R/stage
    mkdir -p "$S"
    cp "$3" "$S/xted"
    gzip -9nc man/xted.1 > "$S/xted.1.gz"
    gzip -9nc man/it/xted.1 > "$S/xted.it.1.gz"
    echo "$1 $4" > "$S/package"
    PKG_ARCH=$2 PKG_VERSION=$V PKG_STAGE=$S "$NFPM" package -f packaging/nfpm.yaml -p "$1" \
        -t "$R/$(echo "$4" | sed "s/@/$V/")" >/dev/null
    rm -rf "$S"
}

if [ "$pkg" = 1 ]; then
    SOURCE_DATE_EPOCH=$(git log -1 --format=%ct)
    export SOURCE_DATE_EPOCH
    x64=build/static/xted
    package deb amd64 "$x64" "xted_@_amd64.deb"
    package rpm amd64 "$x64" "xted-@-1.x86_64.rpm"
    package apk amd64 "$x64" "xted_@_x86_64.apk"
    package archlinux amd64 "$x64" "xted-@-1-x86_64.pkg.tar.zst"
    a64=build/linux-aarch64/xted
    package deb arm64 "$a64" "xted_@_arm64.deb"
    package rpm arm64 "$a64" "xted-@-1.aarch64.rpm"
    package apk arm64 "$a64" "xted_@_aarch64.apk"
    package archlinux arm64 "$a64" "xted-@-1-aarch64.pkg.tar.zst"
    # armhf of Raspberry Pi OS runs on the Pi 1 and Zero too: the armv6 binary
    package deb arm6 build/linux-armv6/xted "xted_@_armhf.deb"
    package apk arm6 build/linux-armv6/xted "xted_@_armhf.apk"
    a7=build/linux-armv7/xted
    package rpm arm7 "$a7" "xted-@-1.armv7hl.rpm"
    package apk arm7 "$a7" "xted_@_armv7.apk"
    package archlinux arm7 "$a7" "xted-@-1-armv7h.pkg.tar.zst"
fi

# ---- Windows --------------------------------------------------------------
# win_pkg arch folder: the zip
win_pkg() {
    size_ok "$2/xted.exe"
    python3 - "$V" "$R" "$1" "$2" <<'EOF'
import sys, zipfile, os
v, r, arch, d = sys.argv[1:5]
top = "xted-%s/" % v
with zipfile.ZipFile(os.path.join(r, "xted-%s-windows-%s.zip" % (v, arch)), "w",
                     zipfile.ZIP_DEFLATED) as z:
    z.write(d + "/xted.exe", top + "xted.exe")
    z.write(d + "/xtedw.exe", top + "xtedw.exe")
    for f in sorted(os.listdir("lang")):
        z.write(os.path.join("lang", f), top + "lang/" + f)
    z.write("README.md", top + "README.md")
    z.write("LICENSE", top + "LICENSE")
EOF
}

if [ "$win" = 1 ]; then
    make WIN=1 >/dev/null
    win_pkg x86_64 build/win
    make WIN=1 ARCH=arm64 >/dev/null
    win_pkg arm64 build/win-arm64
fi

# ---- the installers and the sums ------------------------------------------
cp install.sh install.ps1 "$R/"
(cd "$R" && sha256sum -- * > SHA256SUMS)
# after the sums: the text of the release, not one of its files; it names every file, so only
# with all of them
if [ "$win$pkg" = 11 ]; then
    sed "s/@V@/$V/g" packaging/NOTES.in.md > "$R/NOTES.md"
fi
echo "release: $R"
ls -l "$R"
