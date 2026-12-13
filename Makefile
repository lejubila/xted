# The modes (each compiles into its own folder, so that objects of different flags never mix):
#   make            static with musl-gcc, when it is installed: one binary that runs on any Linux
#                   (SPEC: under 1 MB); without musl, dynamic with the system's cc, with a note
#   make DYNAMIC=1  dynamic, with the system's cc (or the CC given): for packages, for development
#   make STATIC=1   static even with another CC (CC=musl-gcc is the default when installed)
#   make SAN=1      AddressSanitizer + UBSan, dynamic with gcc (the sanitizers need glibc)
#   make WIN=1      xted.exe for Windows 10/11, with MinGW-w64 (llvm-mingw in ~/.local/opt by
#                   default: MINGW=dir/bin/ for another); no regular expressions
#   make ARCH=aarch64|armv7|armv6   static Linux binary for ARM (Raspberry Pi: armv6 for Pi 1 and
#                   Zero, armv7 for Pi 2-4 with a 32-bit system), with zig cc (ZIG=path/zig for
#                   another one); into build/linux-<arch>/xted, ./xted stays the native one. Its
#                   test and smoke run there too, on x86_64 through qemu-user (binfmt)
#   make WIN=1 ARCH=arm64           xted.exe for Windows on ARM64, into build/win-arm64
# A CC given on the command line is used as it is (dynamic, unless STATIC=1).
LDFLAGS ?=
MUSL    := $(shell command -v musl-gcc 2>/dev/null)

ifdef WIN
MODE     = win
else ifdef ARCH
MODE     = cross
else ifdef SAN
MODE     = san
else ifdef DYNAMIC
MODE     = dynamic
else ifdef STATIC
MODE     = static
else ifneq ($(origin CC),default)
MODE     = dynamic
else ifneq ($(MUSL),)
MODE     = static
else
MODE     = dynamic
NO_MUSL  = 1
endif

ifeq ($(MODE),win)
MINGW   ?= $(wildcard $(HOME)/.local/opt/llvm-mingw/bin/)
ifeq ($(ARCH),arm64)
WINT     = aarch64-w64-mingw32
BUILD    = build/win-arm64
else ifeq ($(ARCH:x86_64=),)
WINT     = x86_64-w64-mingw32
BUILD    = build/win
else
$(error ARCH=$(ARCH): for Windows x86_64 or arm64)
endif
CC       = $(MINGW)$(WINT)-gcc
STRIP    = $(MINGW)$(WINT)-strip
WINDRES  = $(MINGW)$(WINT)-windres
CFLAGS  ?= -Os
LDFLAGS += -static
LDLIBS   = -lpthread
else ifeq ($(MODE),cross)
ZIG     ?= $(firstword $(shell command -v zig 2>/dev/null) \
                       $(wildcard $(HOME)/.local/opt/zig/zig))
TARGET_aarch64 = -target aarch64-linux-musl
TARGET_armv7   = -target arm-linux-musleabihf -mcpu=cortex_a7
TARGET_armv6   = -target arm-linux-musleabihf -mcpu=arm1176jzf_s
ifeq ($(TARGET_$(ARCH)),)
$(error ARCH=$(ARCH): aarch64, armv7 or armv6 (arm64 with WIN=1))
endif
ifeq ($(ZIG),)
$(error ARCH=$(ARCH) needs zig (https://ziglang.org/download/), or ZIG=path/zig)
endif
CC       = $(ZIG) cc $(TARGET_$(ARCH))
CFLAGS  ?= -Os
# the linker strips: the system's strip does not know ARM
LDFLAGS += -static -s
STRIP    = :
BUILD    = build/linux-$(ARCH)
else ifeq ($(MODE),san)
ifeq ($(origin CC),default)
CC       = gcc
endif
CFLAGS   = -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer
LDFLAGS += -fsanitize=address,undefined
BUILD    = build/san
else ifeq ($(MODE),static)
ifeq ($(origin CC),default)
CC       = $(if $(MUSL),musl-gcc,cc)
endif
CFLAGS  ?= -Os
LDFLAGS += -static
BUILD    = build/static
else
CFLAGS  ?= -O2
BUILD    = build
endif

PROG     = xted
STRIP   ?= strip
PREFIX  ?= /usr/local
MANDIR  ?= $(PREFIX)/share/man

WARN     = -std=c99 -Wall -Wextra -pedantic
DEFS     = -D_POSIX_C_SOURCE=200809L -D_XOPEN_SOURCE=700 -DXTED_DATADIR='"$(PREFIX)/share/xted"'
ifeq ($(MODE),win)
PROG     = xted.exe
EXE      = .exe
DEFS    += -DXTED_NO_REGEX
endif
ALLFLAGS = $(WARN) $(DEFS) $(CFLAGS) -ffunction-sections -fdata-sections -MMD -MP
LINK     = $(LDFLAGS) -Wl,--gc-sections

# what changes between the systems: the terminal, the commands, the calls of sys.h
ifeq ($(MODE),win)
TERMSRC  = src/term_win.c src/sys_win.c
SHELLSRC = src/shell_win.c src/ipc_win.c
else
TERMSRC  = src/term.c
SHELLSRC = src/shell.c src/ipc_unix.c src/launch.c src/clip_unix.c src/sys_unix.c
endif
LIBSRC   = src/util.c src/utf8.c $(TERMSRC) src/term_keys.c src/undo.c src/clip.c src/buffer.c \
           src/syntax.c src/langs.c src/theme.c src/themeedit.c src/doc.c src/layout.c src/fuzzy.c src/picker.c src/lineedit.c src/files.c src/session.c src/recent.c src/cmdhist.c src/search.c src/find.c src/commands.c src/complete.c src/snippet.c src/snipedit.c src/cursors.c src/fold.c src/wrap.c src/menu.c src/format.c $(SHELLSRC) src/ipc.c src/unsaved.c src/recover.c src/run.c src/cmdlist.c src/update.c src/updcmd.c src/savebrowse.c src/errors.c src/keymap.c src/keyedit.c src/macro.c src/macrocmd.c src/ai.c src/aicmd.c src/hex.c src/hexcmd.c src/image.c src/png.c src/jpeg.c src/imgcmd.c src/gfx.c src/config.c src/git.c src/tags.c src/mouse.c src/symbols.c src/stdsym.c src/indent.c src/editorconfig.c src/cfgsave.c src/i18n.c src/imports.c src/json.c src/md.c \
           src/render.c src/edit.c src/editor.c
OBJ      = $(LIBSRC:src/%.c=$(BUILD)/%.o) $(BUILD)/main.o
ifeq ($(MODE),win)
RESOBJ   = $(BUILD)/xted_res.o
OBJ     += $(RESOBJ)
EXTRA    = $(BUILD)/xtedw.exe
endif


# a binary of another CPU never takes the place of ./xted (./xted.exe is the x86_64 one)
ifneq ($(filter cross winarm64,$(MODE) $(MODE)$(ARCH)),)
MAIN     = $(BUILD)/$(PROG)
else
MAIN     = $(PROG)
endif

all: $(MAIN) $(EXTRA)

# ./xted is the program of the mode just built: copied each time, so that switching mode (make,
# make DYNAMIC=1, make SAN=1) never leaves the binary of another one
$(PROG): $(BUILD)/$(PROG)
	cp $< $@

$(BUILD)/$(PROG): $(OBJ)
	$(CC) -o $@ $(OBJ) $(LINK) $(LDLIBS)
ifndef SAN
	$(STRIP) -s $@
endif
ifdef NO_MUSL
	@echo "xted: built dynamic, musl-gcc was not found. For the static binary install musl"
	@echo "      (apt install musl-tools, dnf install musl-gcc, pacman -S musl) and run make again."
endif

$(BUILD)/%.o: src/%.c
	@mkdir -p $(BUILD)
	$(CC) $(ALLFLAGS) -c -o $@ $<

# Windows: the manifest (UTF-8 code page) and the icon into the program (the classic console
# shows the icon of the program it runs)
$(BUILD)/xted_res.o: src/win/xted.rc src/win/xted.manifest desktop/xted.ico
	@mkdir -p $(BUILD)
	cd src/win && $(WINDRES) xted.rc -O coff -o $(CURDIR)/$@

# Windows: xtedw.exe, the launcher with no console of the Start menu and of "Open with" (the
# single instance's client, and the icon)
$(BUILD)/xtedw_res.o: src/win/xtedw.rc src/win/xted.manifest desktop/xted.ico
	@mkdir -p $(BUILD)
	cd src/win && $(WINDRES) xtedw.rc -O coff -o $(CURDIR)/$@

$(BUILD)/xtedw.exe: src/xtedw.c src/ipc.c src/ipc_win.c src/win/appid.h $(BUILD)/xtedw_res.o
	$(CC) $(WARN) $(DEFS) $(CFLAGS) -Isrc -mwindows -o $@ src/xtedw.c src/ipc.c src/ipc_win.c \
	    $(BUILD)/xtedw_res.o $(LDFLAGS) -lshell32 -lole32 -luuid
	$(STRIP) -s $@

# on Windows with the program's manifest: the tests run with its UTF-8 code page
$(BUILD)/test_core$(EXE): tests/test_core.c tests/test_images.inc $(LIBSRC) $(RESOBJ)
	@mkdir -p $(BUILD)
	$(CC) $(WARN) $(DEFS) $(CFLAGS) -Isrc -o $@ $(filter-out %.inc,$^) $(LDFLAGS) $(LDLIBS)

ifeq ($(MODE),win)
# built here, run on Windows (from its folder: it makes \tmp on the drive)
test: $(BUILD)/test_core$(EXE)
	@echo "$(BUILD)/test_core.exe: run it on Windows"
else
test: $(BUILD)/test_core$(EXE)
	./$(BUILD)/test_core$(EXE)
endif

# the editor on a real pseudo-terminal: what is drawn and the files written (needs python3)
smoke: $(MAIN)
	python3 tests/smoke/run.py ./$(MAIN)

clean:
	rm -rf build $(PROG)

# xt is a short name for the same program: a link, never a second binary. An xt that is not
# ours (another program with that name) is left alone.
install: $(PROG)
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 755 $(PROG) $(DESTDIR)$(PREFIX)/bin/$(PROG)
	install -d $(DESTDIR)$(PREFIX)/share/xted/lang
	install -m 644 lang/* $(DESTDIR)$(PREFIX)/share/xted/lang/
	install -d $(DESTDIR)$(MANDIR)/man1 $(DESTDIR)$(MANDIR)/it/man1
	install -m 644 man/xted.1 $(DESTDIR)$(MANDIR)/man1/xted.1
	install -m 644 man/it/xted.1 $(DESTDIR)$(MANDIR)/it/man1/xted.1
	install -d $(DESTDIR)$(PREFIX)/share/applications $(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps
	sed 's|^Exec=xted |Exec="$(PREFIX)/bin/$(PROG)" |' desktop/xted.desktop > $(DESTDIR)$(PREFIX)/share/applications/xted.desktop
	install -m 644 desktop/xted.svg $(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps/xted.svg
	-update-desktop-database -q $(DESTDIR)$(PREFIX)/share/applications 2>/dev/null
	@if [ -e $(DESTDIR)$(PREFIX)/bin/xt ] && [ "$$(readlink $(DESTDIR)$(PREFIX)/bin/xt)" != "$(PROG)" ]; then \
	    echo "xt esiste già in $(DESTDIR)$(PREFIX)/bin e non è un collegamento a $(PROG): non lo tocco"; \
	else \
	    ln -sf $(PROG) $(DESTDIR)$(PREFIX)/bin/xt; \
	fi

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/$(PROG)
	rm -f $(addprefix $(DESTDIR)$(PREFIX)/share/xted/,$(wildcard lang/*))
	-rmdir $(DESTDIR)$(PREFIX)/share/xted/lang $(DESTDIR)$(PREFIX)/share/xted
	rm -f $(DESTDIR)$(MANDIR)/man1/xted.1 $(DESTDIR)$(MANDIR)/it/man1/xted.1
	rm -f $(DESTDIR)$(PREFIX)/share/applications/xted.desktop $(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps/xted.svg
	@if [ "$$(readlink $(DESTDIR)$(PREFIX)/bin/xt)" = "$(PROG)" ]; then rm -f $(DESTDIR)$(PREFIX)/bin/xt; fi

.PHONY: all test smoke clean install uninstall $(PROG)
-include $(OBJ:.o=.d)
