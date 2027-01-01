#!/bin/sh
# Installs xted from a GitHub release: the static binary, the xt link, the language catalogs, the
# manual pages and what the desktop needs (the icon, the menu entry, "Open with", "Open with xted"
# in Dolphin and Nemo). Nothing is compiled.
#
#   curl -fsSL https://github.com/lejubila/xted/releases/latest/download/install.sh | sh
#
# Settings, in the environment:
#   PREFIX=/dir         where to install (default: /usr/local for root, ~/.local otherwise)
#   XTED_VERSION=0.9.0  a given release (default: the latest)
#   XTED_URL=url        where the release files are (a mirror; default: GitHub)
#   XTED_DESKTOP=0      without the desktop entry and the icon
#   XTED_DEFAULT=1      xted as the default application of the text files it knows
# Arguments: --uninstall removes what it installs, --help prints this.
#   curl -fsSL .../install.sh | sh -s -- --uninstall
set -eu

REPO=lejubila/xted

say() { printf 'xted: %s\n' "$*"; }
die() { printf 'xted: %s\n' "$*" >&2; exit 1; }

usage() {
    cat <<'EOF'
Installs xted (a text editor for the terminal) from a GitHub release.

  sh install.sh [--uninstall]

  PREFIX=/dir         where to install (default: /usr/local for root, ~/.local otherwise)
  XTED_VERSION=0.9.0  a given release (default: the latest)
  XTED_URL=url        where the release files are (a mirror)
  XTED_DESKTOP=0      without the desktop entry and the icon
  XTED_DEFAULT=1      xted as the default application of the text files it knows
EOF
}

uninstall=0
for a in "$@"; do
    case $a in
    --uninstall) uninstall=1 ;;
    -h | --help) usage; exit 0 ;;
    *) die "unknown argument: $a (see --help)" ;;
    esac
done

if [ -z "${PREFIX:-}" ]; then
    if [ "$(id -u)" = 0 ]; then
        PREFIX=/usr/local
    else
        [ -n "${HOME:-}" ] || die "HOME is not set: give the folder with PREFIX=/dir"
        PREFIX=$HOME/.local
    fi
fi
BIN=$PREFIX/bin
LANGDIR=$PREFIX/share/xted/lang
MAN=$PREFIX/share/man
APPS=$PREFIX/share/applications
ICONS=$PREFIX/share/icons/hicolor
DOLPHIN=$PREFIX/share/kio/servicemenus
NEMO=$PREFIX/share/nemo/actions

# the menus and the icons know what changed (quietly: a desktop may have none of these tools)
refresh_desktop() {
    command -v update-desktop-database >/dev/null 2>&1 && update-desktop-database -q "$APPS" 2>/dev/null
    command -v gtk-update-icon-cache >/dev/null 2>&1 && gtk-update-icon-cache -q -t -f "$ICONS" 2>/dev/null
    return 0
}

# the files of a package are of its package manager
if [ -f "$PREFIX/share/xted/package" ]; then
    die "the xted in $PREFIX comes from a package: use the package manager for it (apt, dnf, apk, pacman)"
fi

# ---- uninstall ------------------------------------------------------------
if [ "$uninstall" = 1 ]; then
    # what is left of an install is removed too, with the binary already deleted by hand
    found=
    for f in "$BIN/xted" "$APPS/xted.desktop" "$ICONS/scalable/apps/xted.svg" \
        "$MAN/man1/xted.1" "$LANGDIR" "$DOLPHIN/xted.desktop" "$NEMO/xted.nemo_action"; do
        [ -e "$f" ] && found=yes
    done
    [ -n "$found" ] || die "xted is not installed in $PREFIX (set PREFIX to the folder used)"
    rm -f "$BIN/xted" "$MAN/man1/xted.1" "$MAN/it/man1/xted.1"
    # xt only when it is our link
    if [ -L "$BIN/xt" ] && [ "$(readlink "$BIN/xt")" = xted ]; then
        rm -f "$BIN/xt"
    fi
    rm -f "$LANGDIR"/*
    rmdir "$LANGDIR" "$PREFIX/share/xted" 2>/dev/null || true
    rm -f "$APPS/xted.desktop" "$ICONS/scalable/apps/xted.svg" "$DOLPHIN/xted.desktop" "$NEMO/xted.nemo_action"
    refresh_desktop
    say "removed from $PREFIX (the settings in ~/.config/xted are left)"
    exit 0
fi

# ---- the system -----------------------------------------------------------
[ "$(uname -s)" = Linux ] || die "only Linux has a ready binary (this is $(uname -s)): build it from the source with make"
case $(uname -m) in
x86_64 | amd64) ARCH=x86_64 ;;
# a 64-bit kernel says aarch64 also under a 32-bit system (Raspberry Pi OS on a Pi 4 or 5): the
# static binary runs the same
aarch64 | arm64) ARCH=aarch64 ;;
armv7l | armv7* | armv8l) ARCH=armv7 ;;
armv6l | armv6*) ARCH=armv6 ;;
*) die "there is no ready binary for $(uname -m) (x86_64, aarch64, armv7, armv6): build it from the source with make" ;;
esac

if command -v curl >/dev/null 2>&1; then
    fetch() { curl -fsSL "$1" -o "$2"; }
elif command -v wget >/dev/null 2>&1; then
    fetch() { wget -q -O "$2" "$1"; }
else
    die "curl or wget is needed to download"
fi
if command -v sha256sum >/dev/null 2>&1; then
    sum() { sha256sum "$1" | cut -d' ' -f1; }
elif command -v shasum >/dev/null 2>&1; then
    sum() { shasum -a 256 "$1" | cut -d' ' -f1; }
else
    die "sha256sum is needed to check the download"
fi

if [ -n "${XTED_URL:-}" ]; then
    base=$XTED_URL
elif [ -n "${XTED_VERSION:-}" ]; then
    base=https://github.com/$REPO/releases/download/v${XTED_VERSION#v}
else
    base=https://github.com/$REPO/releases/latest/download
fi

tmp=$(mktemp -d "${TMPDIR:-/tmp}/xted.XXXXXX")
trap 'rm -rf "$tmp"' EXIT INT TERM

# ---- download and check ---------------------------------------------------
# SHA256SUMS names the archive, so it also says which version "latest" is
fetch "$base/SHA256SUMS" "$tmp/SHA256SUMS" || die "cannot download $base/SHA256SUMS"
line=$(grep "linux-$ARCH\.tar\.gz\$" "$tmp/SHA256SUMS" | head -n 1)
[ -n "$line" ] || die "the release has no archive for linux-$ARCH"
want=${line%% *}
name=${line##* }
name=${name#\*}
say "downloading $name"
fetch "$base/$name" "$tmp/$name" || die "cannot download $base/$name"
[ "$(sum "$tmp/$name")" = "$want" ] || die "$name does not match its SHA256SUMS: not installed"

tar -xzf "$tmp/$name" -C "$tmp" || die "cannot unpack $name"
src=
for d in "$tmp"/xted-*/; do
    [ -f "$d/bin/xted" ] && src=${d%/}
done
[ -n "$src" ] || die "$name has no bin/xted"

# ---- install --------------------------------------------------------------
if ! mkdir -p "$BIN" 2>/dev/null || [ ! -w "$BIN" ]; then
    die "cannot write in $BIN: run it as root (curl ... | sudo sh) or choose another PREFIX"
fi
mkdir -p "$LANGDIR" "$MAN/man1" "$MAN/it/man1"

# through a new file and a rename: an xted that is running keeps its own binary
cp "$src/bin/xted" "$BIN/.xted.new"
chmod 755 "$BIN/.xted.new"
mv -f "$BIN/.xted.new" "$BIN/xted"
also=" (also as xt)"
if [ -e "$BIN/xt" ] && ! { [ -L "$BIN/xt" ] && [ "$(readlink "$BIN/xt")" = xted ]; }; then
    say "$BIN/xt exists and is not a link to xted: left as it is"
    also=
else
    ln -sf xted "$BIN/xt"
fi
for f in "$src"/share/xted/lang/*; do
    [ -f "$f" ] && cp "$f" "$LANGDIR/" && chmod 644 "$LANGDIR/${f##*/}"
done
[ -f "$src/share/man/man1/xted.1" ] && cp "$src/share/man/man1/xted.1" "$MAN/man1/"
[ -f "$src/share/man/it/man1/xted.1" ] && cp "$src/share/man/it/man1/xted.1" "$MAN/it/man1/"

# ---- the desktop ----------------------------------------------------------
# a desktop file of the archive with the full path of xted in its Exec lines
put_desktop() {
    mkdir -p "$2" && sed "s|^Exec=xted |Exec=\"$BIN/xted\" |" "$1" > "$2/$3" && chmod "${4:-644}" "$2/$3"
}
desk=
if [ "${XTED_DESKTOP:-1}" != 0 ] && [ -f "$src/share/applications/xted.desktop" ]; then
    put_desktop "$src/share/applications/xted.desktop" "$APPS" xted.desktop
    mkdir -p "$ICONS/scalable/apps"
    cp "$src/share/icons/hicolor/scalable/apps/xted.svg" "$ICONS/scalable/apps/xted.svg"
    # "Open with xted" at the top of the menu of the file managers that have a way for it
    if command -v dolphin >/dev/null 2>&1 && [ -f "$src/share/xted/desktop/dolphin-xted.desktop" ]; then
        put_desktop "$src/share/xted/desktop/dolphin-xted.desktop" "$DOLPHIN" xted.desktop 755
    fi
    if command -v nemo >/dev/null 2>&1 && [ -f "$src/share/xted/desktop/xted.nemo_action" ]; then
        put_desktop "$src/share/xted/desktop/xted.nemo_action" "$NEMO" xted.nemo_action
    fi
    refresh_desktop
    desk=yes
    if [ "${XTED_DEFAULT:-0}" = 1 ] && command -v xdg-mime >/dev/null 2>&1; then
        # shellcheck disable=SC2046
        xdg-mime default xted.desktop $(sed -n 's/^MimeType=//p' "$APPS/xted.desktop" | tr ';' ' ')
        say "xted is the default application of the text files"
    fi
fi

say "installed $("$BIN/xted" --version | head -n 1) in $BIN$also"
[ -n "$desk" ] && say "in the menu of the applications too, and in \"Open with\" of the files"

# an older install in the user's ~/.local comes before this one: its xted in PATH, its menu entry
# over this one (hidden, if its xted is gone). With sudo the user is the one who called it.
uhome=${HOME:-}
if [ "$(id -u)" = 0 ] && [ -n "${SUDO_USER:-}" ] && command -v getent >/dev/null 2>&1; then
    uhome=$(getent passwd "$SUDO_USER" | cut -d: -f6) || uhome=
fi
if [ -n "$uhome" ] && ! [ "$uhome/.local" -ef "$PREFIX" ] &&
    { [ -e "$uhome/.local/bin/xted" ] || [ -e "$uhome/.local/share/applications/xted.desktop" ]; }; then
    say "warning: another install in $uhome/.local comes before this one (menu and PATH)."
    say "to remove it, without sudo:"
    printf '\n    curl -fsSL https://github.com/%s/releases/latest/download/install.sh | PREFIX="%s/.local" sh -s -- --uninstall\n\n' \
        "$REPO" "$uhome"
fi
if [ -f /usr/share/xted/package ]; then
    say "warning: xted is installed from a package too, in /usr/bin: the first one in PATH is used."
fi
case ":${PATH:-}:" in
*":$BIN:"*) ;;
*)
    say "$BIN is not in PATH: add this line to ~/.profile (or ~/.bashrc), then open a new terminal:"
    printf '\n    export PATH="%s:$PATH"\n\n' "$BIN"
    ;;
esac
