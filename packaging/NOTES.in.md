**TODO: the release in one line.**

## Install

Linux, any distribution (x86_64, aarch64, armv7, armv6: the installer picks the one of the machine):

```
curl -fsSL https://github.com/lejubila/xted/releases/latest/download/install.sh | sh
```

Windows, in PowerShell (x86_64 or ARM64):

```
irm https://github.com/lejubila/xted/releases/latest/download/install.ps1 | iex
```

### Packages of the Linux distributions

Debian, Ubuntu, Mint, Raspberry Pi OS (amd64, arm64, armhf):

```
f=xted_@V@_$(dpkg --print-architecture).deb
wget https://github.com/lejubila/xted/releases/download/v@V@/$f
sudo apt install ./$f
```

Fedora, RHEL and derivatives (x86_64, aarch64; on 32-bit ARM write `armv7hl` for `$(uname -m)`):

```
sudo dnf install https://github.com/lejubila/xted/releases/download/v@V@/xted-@V@-1.$(uname -m).rpm
```

openSUSE (the same packages):

```
sudo zypper install --allow-unsigned-rpm https://github.com/lejubila/xted/releases/download/v@V@/xted-@V@-1.$(uname -m).rpm
```

Alpine, as root (x86_64, aarch64, armv7, armhf):

```
f=xted_@V@_$(apk --print-arch).apk
wget https://github.com/lejubila/xted/releases/download/v@V@/$f
apk add --allow-untrusted ./$f
```

Arch, Manjaro (x86_64, aarch64; on 32-bit ARM write `armv7h` for `$(uname -m)`):

```
f=xted-@V@-1-$(uname -m).pkg.tar.zst
curl -fLO https://github.com/lejubila/xted/releases/download/v@V@/$f
sudo pacman -U ./$f
```

The packages are not signed; their sums are in `SHA256SUMS`. If xted was installed with `install.sh`, remove that one first, with its `--uninstall`.

## New

- TODO

## Files

- `xted-@V@-linux-<arch>` for `x86_64`, `aarch64`, `armv7` and `armv6`: the Linux binary alone (English interface).
- `xted-@V@-linux-<arch>.tar.gz`: the same binary with the `xt` link, the Italian catalog, the manual pages, the icon and the desktop entries.
- `.deb`, `.rpm`, `.apk`, `.pkg.tar.zst`: the packages above, with the same content.
- `xted-@V@-windows-x86_64.zip`, `xted-@V@-windows-arm64.zip`: `xted.exe`, `xtedw.exe`, the catalogs, README and LICENSE.
- `install.sh`, `install.ps1`: the installers above.

Check the downloads with `sha256sum -c --ignore-missing SHA256SUMS` (on Windows: `Get-FileHash`).

- **Linux:** static with musl. x86_64 is built with musl-gcc; the ARM binaries with zig cc.
- **Windows:** MinGW-w64 (llvm-mingw), Windows 10 1809 or later.

To build from source: `make`, `make ARCH=...` or `make WIN=1`; see the README.

MIT license — Copyright (C) 2026 David Bigagli.
