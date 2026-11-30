#!/bin/sh
# The files of a release in build/release/, from a clean build of both systems:
#   xted-<v>-linux-<arch>            the static binary (musl), for x86_64, aarch64, armv7, armv6
#   xted-<v>-linux-<arch>.tar.gz     with xt, the catalogs and the manual pages (bin/, share/)
#   xted-<v>-windows-<arch>.zip      xted.exe, the catalogs, README and LICENSE: x86_64, arm64
#   install.sh, install.ps1          the installers
#   SHA256SUMS
# The version is src/version.h's. Each binary must stay under the limit of SPEC.md. The ARM
# binaries of Linux need zig (make ARCH=...).
#   tools/release.sh            both systems
#   tools/release.sh --no-win   Linux only (no MinGW at hand)
set -eu

LIMIT=786432                        # 768 KB: SPEC.md
LINUX_ARCHS="aarch64 armv7 armv6"   # besides x86_64

cd "$(dirname "$0")/.."
V=$(sed -n 's/^#define XTED_VERSION "\(.*\)"$/\1/p' src/version.h)
[ -n "$V" ] || { echo "release: no XTED_VERSION in src/version.h" >&2; exit 1; }
win=1
[ "${1:-}" = "--no-win" ] && win=0
R=build/release

command -v zig >/dev/null 2>&1 || [ -n "${ZIG:-}" ] || [ -x "$HOME/.local/opt/zig/zig" ] ||
    { echo "release: zig is needed for the ARM binaries (https://ziglang.org/download/)" >&2
      exit 1; }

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
echo "release: $R"
ls -l "$R"
