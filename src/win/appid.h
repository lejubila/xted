/* The identity of xted on the taskbar of Windows (its AppUserModelID): the same on the shortcut
 * xtedw.exe makes and on the console window of xted.exe, so that the pinned icon and the open
 * windows are one. Only for the classic console: the window of Windows Terminal is its own.
 * COBJMACROS must be defined, and windows.h included, before this header. */
#ifndef XTED_APPID_H
#define XTED_APPID_H

#include <shobjidl.h>
#include <string.h>

#define XTED_APPID L"io.github.lejubila.xted"
/* set by xtedw.exe for the xted.exe it starts in the classic console */
#define XTED_APPID_ENV L"XTED_APPID"

/* the properties of System.AppUserModel; the relaunch ones must be set before the id */
#define APPID_RELAUNCH_COMMAND 2
#define APPID_RELAUNCH_ICON 3
#define APPID_RELAUNCH_NAME 4
#define APPID_ID 5

/* their own copies: no library of GUIDs for xted.exe */
static const GUID appid_iid_store =
    { 0x886d8eeb, 0x8cf2, 0x4446, { 0x8d, 0x02, 0xcd, 0xba, 0x1d, 0xbd, 0xcf, 0x99 } };
static const GUID appid_format =
    { 0x9f4c2855, 0x9f79, 0x4b39, { 0xa8, 0xd0, 0xe1, 0xd4, 0x2d, 0xe1, 0xd5, 0xf3 } };

static HRESULT appid_set(IPropertyStore *s, DWORD pid, const WCHAR *value)
{
    PROPERTYKEY k;
    PROPVARIANT v;

    k.fmtid = appid_format;
    k.pid = pid;
    memset(&v, 0, sizeof v);
    v.vt = VT_LPWSTR;
    v.pwszVal = (WCHAR *)value;
    return IPropertyStore_SetValue(s, &k, &v);
}

#endif
