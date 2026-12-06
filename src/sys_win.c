/* The calls of sys.h on Windows. Paths are given back with '/' (Windows takes both), so the rest
 * of the editor, which splits them at '/', needs no change. */

#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "sys.h"
#include "win/appid.h"

#include <ctype.h>
#include <direct.h>
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void slashes(char *p)
{
    for (; *p; p++)
        if (*p == '\\')
            *p = '/';
}

char *sys_realpath(const char *path, char *out)
{
    char buf[PATH_MAX];

    if (!_fullpath(buf, path, sizeof buf))
        return NULL;
    if (GetFileAttributesA(buf) == INVALID_FILE_ATTRIBUTES) {
        errno = ENOENT;                 /* as realpath: the file must be there */
        return NULL;
    }
    slashes(buf);
    if (!out)
        return _strdup(buf);
    memcpy(out, buf, strlen(buf) + 1);
    return out;
}

int sys_rename(const char *from, const char *to)
{
    if (MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return 0;
    errno = GetLastError() == ERROR_ACCESS_DENIED ? EACCES : EIO;
    return -1;
}

int sys_fsync(int fd)
{
    return _commit(fd);
}

long sys_pread(int fd, void *buf, size_t n, long long off)
{
    if (_lseeki64(fd, off, SEEK_SET) < 0)
        return -1;
    return _read(fd, buf, n > INT_MAX ? INT_MAX : (unsigned)n);
}

long long sys_fsize(int fd)
{
    return _lseeki64(fd, 0, SEEK_END);
}

int sys_mkdir(const char *path, int mode)
{
    (void)mode;
    return _mkdir(path);
}

int sys_setenv(const char *name, const char *value)
{
    return _putenv_s(name, value) == 0 ? 0 : -1;
}

long sys_exe_path(char *buf, size_t n)
{
    DWORD r = GetModuleFileNameA(NULL, buf, (DWORD)n);

    if (r == 0 || r >= n)
        return -1;
    buf[r] = '\0';
    slashes(buf);
    return (long)r;
}

struct timespec sys_timespec(time_t t)
{
    struct timespec ts;

    ts.tv_sec = t;
    ts.tv_nsec = 0;
    return ts;
}

/* name = the folder in the variable from, with '/', unless name is set already. */
static void env_dir(const char *name, const char *from)
{
    const char *v = getenv(from);
    char buf[PATH_MAX];

    if ((getenv(name) && getenv(name)[0]) || !v || !v[0] || strlen(v) >= sizeof buf)
        return;
    memcpy(buf, v, strlen(v) + 1);
    slashes(buf);
    _putenv_s(name, buf);
}

/* Started by "xtedw --classic": the console window gets the identity of xted, and what the
 * taskbar needs to start it again when pinned from the window. shell32 is loaded only here, so
 * xted.exe imports nothing more. A window that refuses it just keeps the console's icon. */
static void window_identity(void)
{
    typedef HRESULT (WINAPI *StoreFn)(HWND, REFIID, void **);
    WCHAR dir[MAX_PATH], command[MAX_PATH + 32], icon[MAX_PATH + 32], flag[2], *slash;
    HWND w = GetConsoleWindow();
    IPropertyStore *s = NULL;
    HMODULE shell;
    StoreFn store;

    if (!GetEnvironmentVariableW(XTED_APPID_ENV, flag, 2))
        return;
    /* not for what xted runs: another console is another window */
    SetEnvironmentVariableW(XTED_APPID_ENV, NULL);
    if (!w || !GetModuleFileNameW(NULL, dir, MAX_PATH) || !(slash = wcsrchr(dir, L'\\')))
        return;
    *slash = L'\0';
    shell = LoadLibraryW(L"shell32.dll");
    if (!shell)
        return;
    store = (StoreFn)(void *)GetProcAddress(shell, "SHGetPropertyStoreForWindow");
    if (!store || FAILED(store(w, &appid_iid_store, (void **)&s)) || !s)
        return;
    /* joined by hand: swprintf would add 12 KB of wide formatting to xted.exe */
    wcscpy(command, L"\"");
    wcscat(command, dir);
    wcscat(command, L"\\xtedw.exe\" --classic");
    wcscpy(icon, dir);
    wcscat(icon, L"\\xtedw.exe,0");
    appid_set(s, APPID_RELAUNCH_COMMAND, command);
    appid_set(s, APPID_RELAUNCH_NAME, L"xted");
    appid_set(s, APPID_RELAUNCH_ICON, icon);
    appid_set(s, APPID_ID, XTED_APPID);
    IPropertyStore_Commit(s);
    IPropertyStore_Release(s);
}

/* Files in binary mode, as on POSIX: the C library of Windows would otherwise write CR LF for
 * every LF and stop reading at Ctrl+Z. The line ends are the editor's business.
 * The folders of the user as the variables the editor reads on every system: the configuration
 * in %APPDATA%\xted, the session in %LOCALAPPDATA%\xted, HOME for ~ (Git for Windows reads it
 * the same way). */
void sys_init(void)
{
    _set_fmode(_O_BINARY);
    _setmode(0, _O_BINARY);
    _setmode(1, _O_BINARY);
    env_dir("XDG_CONFIG_HOME", "APPDATA");
    env_dir("XDG_STATE_HOME", "LOCALAPPDATA");
    env_dir("HOME", "USERPROFILE");
    window_identity();
}

char *sys_getcwd(char *buf, size_t n)
{
    if (!_getcwd(buf, (int)n))
        return NULL;
    slashes(buf);
    return buf;
}

void sys_path_fix(char *path)
{
    slashes(path);
}

/* The language of Windows' interface, "it-IT" as "it". */
void sys_lang(char *out, size_t n)
{
    WCHAR name[LOCALE_NAME_MAX_LENGTH];
    size_t k;

    if (n < 3 || !LCIDToLocaleName(MAKELCID(GetUserDefaultUILanguage(), SORT_DEFAULT), name,
                                     LOCALE_NAME_MAX_LENGTH, 0))
        return;
    for (k = 0; k + 1 < n && name[k] && name[k] != '-' && name[k] < 0x80; k++)
        out[k] = (char)tolower((unsigned char)name[k]);
    if (k > 0)
        out[k] = '\0';
}

/* The console window to the front: the classic console lets it (xtedw.exe gave the right);
 * Windows Terminal's window is not the console's, and stays where it is. */
void sys_attention(void)
{
    HWND w = GetConsoleWindow();

    if (!w)
        return;
    if (IsIconic(w))
        ShowWindow(w, SW_RESTORE);
    SetForegroundWindow(w);
}

/* The clipboard is busy while another program reads or writes it: tried for a while. */
static int open_clipboard(void)
{
    int i;

    for (i = 0; i < 20; i++) {
        if (OpenClipboard(NULL))
            return 1;
        Sleep(10);
    }
    return 0;
}

/* UTF-8 with LF to the clipboard as UTF-16 with CR LF, as the programs of Windows want it. */
int sys_clip_set(const char *s, size_t n)
{
    size_t i, lf = 0;
    char *crlf;
    int wl;
    HGLOBAL g;
    WCHAR *w;

    for (i = 0; i < n; i++)
        lf += s[i] == '\n' && (i == 0 || s[i - 1] != '\r');
    crlf = malloc(n + lf + 1);
    if (!crlf)
        return -1;
    for (i = 0, lf = 0; i < n; i++) {
        if (s[i] == '\n' && (i == 0 || s[i - 1] != '\r'))
            crlf[lf++] = '\r';
        crlf[lf++] = s[i];
    }
    wl = n ? MultiByteToWideChar(CP_UTF8, 0, crlf, (int)lf, NULL, 0) : 0;
    g = GlobalAlloc(GMEM_MOVEABLE, ((size_t)wl + 1) * sizeof(WCHAR));
    if (!g || !(w = GlobalLock(g))) {
        if (g)
            GlobalFree(g);
        free(crlf);
        return -1;
    }
    if (wl)
        MultiByteToWideChar(CP_UTF8, 0, crlf, (int)lf, w, wl);
    w[wl] = 0;
    GlobalUnlock(g);
    free(crlf);
    if (!open_clipboard()) {
        GlobalFree(g);
        return -1;
    }
    EmptyClipboard();
    if (!SetClipboardData(CF_UNICODETEXT, g)) {
        CloseClipboard();
        GlobalFree(g);
        return -1;
    }
    CloseClipboard();                   /* the memory is the clipboard's now */
    return 0;
}

char *sys_clip_get(size_t *n)
{
    HANDLE h;
    const WCHAR *w;
    char *s = NULL;
    int len;
    size_t i, k;

    *n = 0;
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT) || !open_clipboard())
        return NULL;
    h = GetClipboardData(CF_UNICODETEXT);
    if (h && (w = GlobalLock(h)) != NULL) {
        len = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
        if (len > 1 && (s = malloc((size_t)len)) != NULL) {
            WideCharToMultiByte(CP_UTF8, 0, w, -1, s, len, NULL, NULL);
            /* CR LF (and a CR alone) as LF */
            for (i = k = 0; s[i]; i++) {
                if (s[i] == '\r') {
                    s[k++] = '\n';
                    if (s[i + 1] == '\n')
                        i++;
                } else {
                    s[k++] = s[i];
                }
            }
            s[k] = '\0';
            *n = k;
        }
        GlobalUnlock(h);
    }
    CloseClipboard();
    return s;
}

/* Opened with no sharing, and kept open until it is dropped or xted ends. */
intptr_t sys_lock_take(const char *path)
{
    HANDLE h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);

    return h == INVALID_HANDLE_VALUE ? -1 : (intptr_t)h;
}

void sys_lock_drop(intptr_t h)
{
    if (h != -1)
        CloseHandle((HANDLE)h);
}

int sys_is_abs(const char *p)
{
    return p[0] == '/' || p[0] == '\\' ||
           (isalpha((unsigned char)p[0]) && p[1] == ':' && (p[2] == '/' || p[2] == '\\'));
}
