/* host_win32_shim.cpp -- implementations for win32_desktop_shim.h.
 *
 * Desktop-only Win32 APIs the DOSBox-X core calls, provided for UWP.
 * Clipboard/IME/message-box/shell-execute/named-pipe entry points are
 * honest failure stubs: every caller already handles failure (paste
 * becomes a no-op, E_Exit falls through to stderr, the serial-file
 * handler reports its error, local-pipe connect times out).
 * Path/environment helpers and CreateFileA are implemented on top of
 * the UWP-available W APIs / CreateFile2.  VkKeyScanA/MapVirtualKeyA
 * implement a US-layout subset so clipboard paste can type ASCII.
 */
#include <windows.h>
#include <direct.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "win32_desktop_shim.h"

/* ---- Clipboard: shared cache (patch54) ----
 * UWP has no Win32 clipboard; the core (misc/clipboard.cpp,
 * dos/dos_devices.cpp, dos/dos_misc.cpp) nevertheless calls
 * OpenClipboard/GetClipboardData(CF_UNICODETEXT)/
 * SetClipboardData/EmptyClipboard/CloseClipboard and
 * GlobalLock()s the returned HGLOBAL.  Serve those calls
 * from the UTF-16 cache in host_disk.cpp (Host_ClipWin32*),
 * which MainPage mirrors to/from the UWP clipboard
 * (Windows.ApplicationModel.DataTransfer.Clipboard).
 * Transaction staging (Empty/Set then Close commits) lives
 * in host_disk.cpp; here we only move HGLOBALs around.
 * Only CF_UNICODETEXT (13) is supported, which is all the
 * core asks for. */
extern "C" int Host_ClipWin32Open(void);
extern "C" int Host_ClipWin32Close(void);
extern "C" int Host_ClipWin32Empty(void);
extern "C" int Host_ClipWin32Get(wchar_t *buf, int buf_wchars);
extern "C" int Host_ClipWin32Set(const wchar_t *text);
extern "C" int Host_ClipWin32Available(void);

namespace {
/* Handle handed out by the last GetClipboardData.  Desktop
 * clipboard handles are owned by the system and must not be
 * freed by the caller (the core only GlobalUnlock()s), so we
 * free the previous one on the next OpenClipboard, when the
 * core is done with it. */
HGLOBAL g_clip_get_handle = NULL;
} /* namespace */

extern "C" int OpenClipboard(void *) {
    if (g_clip_get_handle) {
        GlobalFree(g_clip_get_handle);
        g_clip_get_handle = NULL;
    }
    return Host_ClipWin32Open() ? TRUE : FALSE;
}
extern "C" int CloseClipboard(void) {
    return Host_ClipWin32Close() ? TRUE : FALSE;
}
extern "C" int EmptyClipboard(void) {
    return Host_ClipWin32Empty() ? TRUE : FALSE;
}
extern "C" void *GetClipboardData(unsigned int format) {
    if (format != CF_UNICODETEXT) return NULL;
    int need = Host_ClipWin32Get(NULL, 0); /* wchars incl. NUL */
    if (need <= 0) return NULL;
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE,
                              (SIZE_T)need * sizeof(wchar_t));
    if (!mem) return NULL;
    wchar_t *dst = (wchar_t *)GlobalLock(mem);
    if (!dst) {
        GlobalFree(mem);
        return NULL;
    }
    Host_ClipWin32Get(dst, need);
    GlobalUnlock(mem);
    g_clip_get_handle = mem;
    return (void *)mem;
}
extern "C" void *SetClipboardData(unsigned int format, void *mem) {
    if (format != CF_UNICODETEXT || !mem) return NULL;
    const wchar_t *src = (const wchar_t *)GlobalLock((HGLOBAL)mem);
    if (!src) return NULL;
    int ok = Host_ClipWin32Set(src);
    GlobalUnlock((HGLOBAL)mem);
    if (!ok) return NULL;
    /* Desktop takes ownership of the handle on success; we
     * copied the text into the cache, so free it here (the
     * core never frees after a successful SetClipboardData). */
    GlobalFree((HGLOBAL)mem);
    return mem;
}

/* ---- IME / message box / shell execute: no-ops ---- */
extern "C" int ImmDisableIME(unsigned long) { return FALSE; }
extern "C" int MessageBoxA(void *, const char *, const char *,
                           unsigned int) {
    return 0;
}
extern "C" void *ShellExecuteA(void *, const char *, const char *,
                               const char *, const char *, int) {
    /* <= 32 signals failure to the caller, as on desktop. */
    return (void *)(INT_PTR)5 /* SE_ERR_ACCESSDENIED */;
}
extern "C" int WaitNamedPipeA(const char *, unsigned long) {
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}
extern "C" int EnumDisplaySettingsA(const char *, unsigned long, void *) {
    return FALSE; /* caller falls back to the configured vsync rate */
}

/* ---- CreateFileA via CreateFile2 (the UWP file-creation API) ---- */
extern "C" void *CreateFileA(const char *file_name,
                             unsigned long desired_access,
                             unsigned long share_mode, void *,
                             unsigned long creation_disposition,
                             unsigned long flags_and_attributes, void *) {
    wchar_t wname[MAX_PATH];
    if (MultiByteToWideChar(CP_ACP, 0, file_name, -1, wname,
                            MAX_PATH) == 0) {
        SetLastError(ERROR_INVALID_NAME);
        return INVALID_HANDLE_VALUE;
    }
    CREATEFILE2_EXTENDED_PARAMETERS params = {};
    params.dwSize = sizeof(params);
    params.dwFileAttributes = flags_and_attributes & 0x0000FFFF;
    params.dwFileFlags = flags_and_attributes & 0xFFF00000;
    HANDLE h = CreateFile2(wname, desired_access, share_mode,
                           creation_disposition, &params);
    return (void *)h;
}

extern "C" int SHGetSpecialFolderPathA(void *, char *path, int csidl,
                                       int) {
    const char *env = NULL;
    if (csidl == CSIDL_LOCAL_APPDATA)
        env = getenv("LOCALAPPDATA");
    else if (csidl == CSIDL_APPDATA)
        env = getenv("APPDATA");
    if (!env || !env[0])
        return FALSE;
    strncpy(path, env, MAX_PATH - 1);
    path[MAX_PATH - 1] = '\0';
    return TRUE;
}

extern "C" char *getcwd(char *buffer, size_t size) {
    return _getcwd(buffer, (int)size);
}

/* ---- Keyboard mapping subset (US layout) for clipboard paste ---- */
extern "C" short VkKeyScanA(char ch) {
    /* Low byte: VK code.  High byte: shift state (1 = Shift). */
    if (ch >= 'a' && ch <= 'z') return (short)(ch - 'a' + 'A');
    if (ch >= 'A' && ch <= 'Z') return (short)((1 << 8) | ch);
    if (ch >= '0' && ch <= '9') return (short)ch;
    const char *shifted = "!@#$%^&*()";
    const char *p = strchr(shifted, ch);
    if (p) return (short)((1 << 8) | "1234567890"[p - shifted]);
    switch (ch) {
    case ' ':  return VK_SPACE;
    case '\r': case '\n': return VK_RETURN;
    case '\t': return VK_TAB;
    case '-':  return VK_OEM_MINUS;
    case '_':  return (short)((1 << 8) | VK_OEM_MINUS);
    case '=':  return VK_OEM_PLUS;
    case '+':  return (short)((1 << 8) | VK_OEM_PLUS);
    case '[':  return VK_OEM_4;
    case '{':  return (short)((1 << 8) | VK_OEM_4);
    case ']':  return VK_OEM_6;
    case '}':  return (short)((1 << 8) | VK_OEM_6);
    case ';':  return VK_OEM_1;
    case ':':  return (short)((1 << 8) | VK_OEM_1);
    case '\'': return VK_OEM_7;
    case '"':  return (short)((1 << 8) | VK_OEM_7);
    case '`':  return VK_OEM_3;
    case '~':  return (short)((1 << 8) | VK_OEM_3);
    case '\\': return VK_OEM_5;
    case '|':  return (short)((1 << 8) | VK_OEM_5);
    case ',':  return VK_OEM_COMMA;
    case '<':  return (short)((1 << 8) | VK_OEM_COMMA);
    case '.':  return VK_OEM_PERIOD;
    case '>':  return (short)((1 << 8) | VK_OEM_PERIOD);
    case '/':  return VK_OEM_2;
    case '?':  return (short)((1 << 8) | VK_OEM_2);
    default:   return -1;
    }
}

/* ---- patch3: the 14 A-form APIs the UWP SDK declares dllimport
 * (GetCurrentDirectoryA, FindFirstFileA, ...) are no longer
 * implemented here; the real APIs are linked instead.  What remains
 * below is only what the SDK does not declare. ---- */
extern "C" int MoveFileA(const char *old_name, const char *new_name) {
    return rename(old_name, new_name) == 0 ? TRUE : FALSE;
}
extern "C" int _wrename(const wchar_t *old_name, const wchar_t *new_name);
extern "C" int MoveFileW(const wchar_t *old_name, const wchar_t *new_name) {
    return _wrename(old_name, new_name) == 0 ? TRUE : FALSE;
}
extern "C" int PathFileExistsA(const char *path) {
    return GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
}
extern "C" unsigned long GetCompressedFileSizeA(const char *,
                                                unsigned long *high) {
    if (high) *high = 0;
    SetLastError(ERROR_NOT_SUPPORTED);
    return INVALID_FILE_SIZE; /* caller falls back to uncompressed size */
}
extern "C" unsigned long GetFileSize(void *handle, unsigned long *high) {
    LARGE_INTEGER size;
    if (!GetFileSizeEx((HANDLE)handle, &size)) return INVALID_FILE_SIZE;
    if (high) *high = (unsigned long)(size.QuadPart >> 32);
    return (unsigned long)(size.QuadPart & 0xFFFFFFFF);
}

/* ---- patch2: explicit W / module / misc stubs ---- */
extern "C" void *CreateFileW(const wchar_t *name, unsigned long access,
                             unsigned long share, void *,
                             unsigned long disposition,
                             unsigned long flags, void *) {
    CREATEFILE2_EXTENDED_PARAMETERS params = {};
    params.dwSize = sizeof(params);
    params.dwFileAttributes = flags & 0x0000FFFF;
    params.dwFileFlags = flags & 0xFFF00000;
    return (void *)CreateFile2(name, access, share, disposition, &params);
}
extern "C" struct HINSTANCE__ *GetModuleHandleA(const char *) { return NULL; }
extern "C" struct HINSTANCE__ *GetModuleHandleW(const wchar_t *) { return NULL; }
extern "C" struct HINSTANCE__ *LoadLibraryA(const char *) { return NULL; }
extern "C" short GetKeyState(int) { return 0; }
extern "C" unsigned int GetKeyboardType(int) { return 4; /* 101/102-key */ }
extern "C" void *GetKeyboardLayout(unsigned long) {
    return (void *)(UINT_PTR)0x04090409; /* en-US */
}
extern "C" int GetKeyboardLayoutNameA(char *) { return FALSE; }
extern "C" int IsClipboardFormatAvailable(unsigned int format) {
    /* patch54: served from the shared clipboard cache. */
    return format == CF_UNICODETEXT && Host_ClipWin32Available()
               ? TRUE : FALSE;
}
extern "C" int GetWindowRect(void *, void *rect) {
    if (rect) memset(rect, 0, sizeof(RECT));
    return FALSE;
}
extern "C" int ShellExecuteExA(struct SHELLEXECUTEINFOA *info) {
    if (info) {
        info->hProcess = NULL;
        info->hInstApp = (void *)(INT_PTR)5; /* SE_ERR_ACCESSDENIED */
    }
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}
extern "C" unsigned long SHGetFileInfoA(const char *, unsigned long, void *,
                                        unsigned int, unsigned int) {
    return 0;
}
extern "C" long long _spawnl(int, const char *, const char *, ...) {
    return -1;
}

/* POSIX chdir via the real SetCurrentDirectoryA (dllimport, above). */
extern "C" int chdir(const char *path) {
    return SetCurrentDirectoryA(path) ? 0 : -1;
}
