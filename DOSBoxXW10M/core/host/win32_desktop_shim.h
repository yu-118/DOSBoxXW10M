/* win32_desktop_shim.h -- declarations for desktop-only Win32 APIs
 * that the DOSBox-X core calls but the UWP API surface does not declare.
 *
 * Included from host/config.h (which every core file reaches through
 * dosbox.h), so the core sources need no extra #include.  Types are
 * spelled with plain C types (BOOL=int, HANDLE/HWND=void*) so this
 * header works whether or not <windows.h> has been included yet.
 * Names the UWP subset headers DO declare are declared below exactly
 * as the SDK declares them (__declspec(dllimport) __stdcall); plain
 * declarations of those gave C2373/C2733 in build2/build3.
 *
 * Implementations: host/host_win32_shim.cpp.  Most are honest
 * "not available on UWP" stubs returning failure, which the callers
 * already handle (clipboard paste, IME, named pipes, ...).  A few
 * (path/environment expansion, CreateFileA via CreateFile2, keyboard
 * mapping for paste) are implemented for real.
 */
#ifndef DOSBOX_UWP_WIN32_DESKTOP_SHIM_H
#define DOSBOX_UWP_WIN32_DESKTOP_SHIM_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Clipboard (src/misc/clipboard.cpp, src/dos/dos_misc.cpp) */
int   OpenClipboard(void *hwnd);
int   CloseClipboard(void);
int   EmptyClipboard(void);
void *GetClipboardData(unsigned int format);
void *SetClipboardData(unsigned int format, void *mem);

/* Keyboard mapping for clipboard paste (src/misc/clipboard.cpp) */
short        VkKeyScanA(char ch);
#ifndef MAPVK_VK_TO_VSC
#define MAPVK_VK_TO_VSC 0
#endif
#ifndef MAPVK_VSC_TO_VK
#define MAPVK_VSC_TO_VK 1
#endif

/* IME (src/misc/messages.cpp) */
int ImmDisableIME(unsigned long thread_id);

/* Message box (src/misc/support.cpp E_Exit path) */
int MessageBoxA(void *hwnd, const char *text, const char *caption,
                unsigned int type);

/* Shell execute (src/hardware/serialport/serialfile.cpp) */
void *ShellExecuteA(void *hwnd, const char *operation, const char *file,
                    const char *parameters, const char *directory,
                    int show_cmd);

/* Named pipes / file creation (src/misc/localpipe.cpp,
 * src/hardware/memory.cpp) */
void *CreateFileA(const char *file_name, unsigned long desired_access,
                  unsigned long share_mode, void *security_attributes,
                  unsigned long creation_disposition,
                  unsigned long flags_and_attributes, void *template_file);
int   WaitNamedPipeA(const char *pipe_name, unsigned long timeout_ms);

/* Display settings (src/hardware/vga.cpp vsync host-rate probe) */
int EnumDisplaySettingsA(const char *device_name, unsigned long mode_num,
                         void *dev_mode);
#ifndef ENUM_CURRENT_SETTINGS
#define ENUM_CURRENT_SETTINGS ((unsigned long)-1)
#endif
#ifndef ENUM_REGISTRY_SETTINGS
#define ENUM_REGISTRY_SETTINGS ((unsigned long)-2)
#endif

/* ANSI path helpers: UWP declares only the W forms
 * (src/hardware/hardware.cpp, src/misc/cross.cpp) */

/* Special folders (src/misc/cross.cpp config directory) */
int SHGetSpecialFolderPathA(void *hwnd, char *path, int csidl, int create);
#ifndef CSIDL_APPDATA
#define CSIDL_APPDATA 0x001a
#endif
#ifndef CSIDL_LOCAL_APPDATA
#define CSIDL_LOCAL_APPDATA 0x001c
#endif

/* POSIX name used by src/misc/cross.cpp (MSVC spells it _getcwd) */
char *getcwd(char *buffer, size_t size);


/* ---- patch2 additions (build2.log) ---- */

/* These three ARE declared (dllimport) by the UWP SDK headers
 * (winuser.h/fileapi.h/processenv.h), so declare them exactly as the
 * SDK does and link the real APIs; plain declarations gave C2373 in
 * every TU and C2491 for the patch1 implementations, which are removed. */
__declspec(dllimport) unsigned int __stdcall MapVirtualKeyA(unsigned int code, unsigned int map_type);
__declspec(dllimport) unsigned long __stdcall GetFullPathNameA(const char *file_name,
                               unsigned long buffer_length, char *buffer,
                               char **file_part);
__declspec(dllimport) unsigned long __stdcall ExpandEnvironmentStringsA(const char *src, char *dst,
                                        unsigned long size);

/* ANSI (A) forms the UWP SDK headers DO declare (build3.log C2373/
 * C2733, 14 functions): declare them exactly as the SDK does
 * (__declspec(dllimport) __stdcall, SDK parameter types spelled with
 * plain C equivalents: BOOL=int, DWORD=unsigned long, UINT=unsigned
 * int, HANDLE=void*) and link the real APIs.  The patch2 W-form
 * implementations are removed (C2491).  FindFirstFileA/FindNextFileA
 * take LPWIN32_FIND_DATAA and CreateDirectoryA takes
 * LPSECURITY_ATTRIBUTES in the SDK, so forward-declare those struct
 * tags; the later SDK definition of the same tag is compatible. */
struct _WIN32_FIND_DATAA;
struct _SECURITY_ATTRIBUTES;
__declspec(dllimport) unsigned long __stdcall GetCurrentDirectoryA(unsigned long buffer_length, char *buffer);
__declspec(dllimport) int __stdcall SetCurrentDirectoryA(const char *path);
__declspec(dllimport) int __stdcall GetComputerNameA(char *buffer, unsigned long *size);
__declspec(dllimport) int __stdcall GetLocaleInfoA(unsigned long locale, unsigned long type, char *data, int size);
__declspec(dllimport) void *__stdcall FindFirstFileA(const char *file_name, struct _WIN32_FIND_DATAA *find_data);
__declspec(dllimport) int __stdcall FindNextFileA(void *find_handle, struct _WIN32_FIND_DATAA *find_data);
__declspec(dllimport) int __stdcall CreateDirectoryA(const char *path, struct _SECURITY_ATTRIBUTES *security_attributes);
__declspec(dllimport) int __stdcall RemoveDirectoryA(const char *path);
__declspec(dllimport) int __stdcall DeleteFileA(const char *file_name);
__declspec(dllimport) int __stdcall SetFileAttributesA(const char *file_name, unsigned long attributes);
__declspec(dllimport) unsigned long __stdcall GetFileAttributesA(const char *file_name);
__declspec(dllimport) int __stdcall GetVolumeInformationA(const char *root_path, char *volume_name,
                            unsigned long volume_name_size,
                            unsigned long *serial, unsigned long *max_component,
                            unsigned long *flags, char *file_system,
                            unsigned long file_system_size);
__declspec(dllimport) unsigned int __stdcall GetDriveTypeA(const char *root_path);
__declspec(dllimport) int __stdcall GetDiskFreeSpaceA(const char *root_path, unsigned long *sectors_per_cluster,
                        unsigned long *bytes_per_sector,
                        unsigned long *free_clusters, unsigned long *total_clusters);

/* ANSI (A) forms with no SDK declaration (no C2373 in build3.log):
 * implemented in host_win32_shim.cpp. */
int   MoveFileA(const char *existing_name, const char *new_name);
int   PathFileExistsA(const char *path);
unsigned long GetCompressedFileSizeA(const char *file_name, unsigned long *file_size_high);
unsigned long GetFileSize(void *file_handle, unsigned long *file_size_high);

/* Explicit W forms the UWP headers do not declare (log C3861). */
void *CreateFileW(const wchar_t *file_name, unsigned long desired_access,
                  unsigned long share_mode, void *security_attributes,
                  unsigned long creation_disposition,
                  unsigned long flags_and_attributes, void *template_file);
int   MoveFileW(const wchar_t *existing_name, const wchar_t *new_name);
struct HINSTANCE__ *GetModuleHandleW(const wchar_t *module_name);

/* Module / library loading: not available to UWP apps; callers check
 * for NULL (ApplyPreventCap, glide, GetDiskFreeSpaceEx probe). */
struct HINSTANCE__ *GetModuleHandleA(const char *module_name);
struct HINSTANCE__ *LoadLibraryA(const char *file_name);

/* Keyboard state/layout queries (bios.cpp, dos_keyboard_layout.cpp):
 * report a US 101/102-key layout; GetKeyState reports "up". */
short GetKeyState(int virt_key);
unsigned int GetKeyboardType(int type_flag);
void *GetKeyboardLayout(unsigned long thread_id);
int   GetKeyboardLayoutNameA(char *name);

/* Clipboard format query (clipboard.cpp): no Win32 clipboard on UWP. */
int   IsClipboardFormatAvailable(unsigned int format);

/* Window rectangle (programs.cpp CONFIG windowwidth/height): zeroed. */
int   GetWindowRect(void *hwnd, void *rect);

/* Shell execute / file info (dos.cpp "run as Windows application"):
 * not possible from a UWP app; ShellExecuteExA fails, SHGetFileInfoA
 * returns 0 so the caller takes the _spawnl branch, which also fails. */
#ifndef SEE_MASK_DOENVSUBST
#define SEE_MASK_DOENVSUBST 0x00000200
#endif
#ifndef SEE_MASK_NOCLOSEPROCESS
#define SEE_MASK_NOCLOSEPROCESS 0x00000040
#endif
#ifndef SE_ERR_DDEFAIL
#define SE_ERR_DDEFAIL 30
#endif
#ifndef SHGFI_EXETYPE
#define SHGFI_EXETYPE 0x00002000
#endif
struct SHELLEXECUTEINFOA {
    unsigned long cbSize;
    unsigned long fMask;
    void *hwnd;
    const char *lpVerb;
    const char *lpFile;
    const char *lpParameters;
    const char *lpDirectory;
    int nShow;
    void *hInstApp;
    void *lpIDList;
    const char *lpClass;
    void *hkeyClass;
    unsigned long dwHotKey;
    void *hIcon;
    void *hProcess;
};
#ifndef SHELLEXECUTEINFO
#define SHELLEXECUTEINFO SHELLEXECUTEINFOA
#endif
int   ShellExecuteExA(struct SHELLEXECUTEINFOA *exec_info);
unsigned long SHGetFileInfoA(const char *path, unsigned long attributes,
                             void *file_info, unsigned int file_info_size,
                             unsigned int flags);

/* Process spawn (dos.cpp): cannot spawn from UWP; -1 = failure. */
long long _spawnl(int mode, const char *cmd_name, const char *arg0, ...);

/* POSIX chdir (src/dos/dos_programs.cpp): MSVC spells it _chdir and
 * the UWP CRT headers do not declare the plain name.  Implemented on
 * SetCurrentDirectoryA; returns 0 on success, -1 on failure. */
int chdir(const char *path);

/* Floppy geometry (src/dos/dos_programs.cpp IMGMAKE floppy read):
 * <winioctl.h> in the UWP partition does not define DISK_GEOMETRY,
 * the MEDIA_TYPE values, or IOCTL_DISK_GET_DRIVE_GEOMETRY.  Layout
 * matches the desktop SDK struct; the physical-floppy path cannot
 * succeed from a UWP app, this only lets it compile. */
#ifndef IOCTL_DISK_GET_DRIVE_GEOMETRY
#define IOCTL_DISK_GET_DRIVE_GEOMETRY 0x00070000
#endif
#ifndef F5_1Pt2_512
#define F5_1Pt2_512 1
#endif
#ifndef F3_1Pt44_512
#define F3_1Pt44_512 2
#endif
#ifndef F3_2Pt88_512
#define F3_2Pt88_512 3
#endif
#ifndef F3_720_512
#define F3_720_512 5
#endif
#ifndef F5_360_512
#define F5_360_512 6
#endif
#ifndef F5_320_512
#define F5_320_512 7
#endif
#ifndef F5_180_512
#define F5_180_512 9
#endif
#ifndef F5_160_512
#define F5_160_512 10
#endif
typedef struct _DISK_GEOMETRY {
    union {
        long long QuadPart;
        struct {
            unsigned long LowPart;
            long HighPart;
        };
    } Cylinders;
    unsigned long MediaType;
    unsigned long TracksPerCylinder;
    unsigned long SectorsPerTrack;
    unsigned long BytesPerSector;
} DISK_GEOMETRY;

#ifdef __cplusplus
}
#endif


/* Generic (non-suffixed) names: the core is built MultiByte, so these
 * must map to the A forms, but the UWP subset headers omit several of
 * the generic macros (build3.log C3861: CreateFile, MoveFile,
 * PathFileExists, GetCompressedFileSize, MessageBox, GetModuleHandle,
 * LoadLibrary, ShellExecuteEx, SHGetFileInfo, WaitNamedPipe,
 * GetKeyboardLayoutName).  Defining the rest too is harmless: where
 * the SDK later defines the same macro, the replacement list is
 * identical, and A/W-suffixed SDK declarations are unaffected. */
#ifndef VkKeyScan
#define VkKeyScan VkKeyScanA
#endif
#ifndef MessageBox
#define MessageBox MessageBoxA
#endif
#ifndef ShellExecute
#define ShellExecute ShellExecuteA
#endif
#ifndef CreateFile
#define CreateFile CreateFileA
#endif
#ifndef WaitNamedPipe
#define WaitNamedPipe WaitNamedPipeA
#endif
#ifndef EnumDisplaySettings
#define EnumDisplaySettings EnumDisplaySettingsA
#endif
#ifndef SHGetSpecialFolderPath
#define SHGetSpecialFolderPath SHGetSpecialFolderPathA
#endif
#ifndef MapVirtualKey
#define MapVirtualKey MapVirtualKeyA
#endif
#ifndef GetFullPathName
#define GetFullPathName GetFullPathNameA
#endif
#ifndef ExpandEnvironmentStrings
#define ExpandEnvironmentStrings ExpandEnvironmentStringsA
#endif
#ifndef GetCurrentDirectory
#define GetCurrentDirectory GetCurrentDirectoryA
#endif
#ifndef SetCurrentDirectory
#define SetCurrentDirectory SetCurrentDirectoryA
#endif
#ifndef GetComputerName
#define GetComputerName GetComputerNameA
#endif
#ifndef GetLocaleInfo
#define GetLocaleInfo GetLocaleInfoA
#endif
#ifndef FindFirstFile
#define FindFirstFile FindFirstFileA
#endif
#ifndef FindNextFile
#define FindNextFile FindNextFileA
#endif
#ifndef CreateDirectory
#define CreateDirectory CreateDirectoryA
#endif
#ifndef RemoveDirectory
#define RemoveDirectory RemoveDirectoryA
#endif
#ifndef DeleteFile
#define DeleteFile DeleteFileA
#endif
#ifndef SetFileAttributes
#define SetFileAttributes SetFileAttributesA
#endif
#ifndef GetFileAttributes
#define GetFileAttributes GetFileAttributesA
#endif
#ifndef GetVolumeInformation
#define GetVolumeInformation GetVolumeInformationA
#endif
#ifndef GetDriveType
#define GetDriveType GetDriveTypeA
#endif
#ifndef GetDiskFreeSpace
#define GetDiskFreeSpace GetDiskFreeSpaceA
#endif
#ifndef MoveFile
#define MoveFile MoveFileA
#endif
#ifndef PathFileExists
#define PathFileExists PathFileExistsA
#endif
#ifndef GetCompressedFileSize
#define GetCompressedFileSize GetCompressedFileSizeA
#endif
#ifndef GetModuleHandle
#define GetModuleHandle GetModuleHandleA
#endif
#ifndef LoadLibrary
#define LoadLibrary LoadLibraryA
#endif
#ifndef GetKeyboardLayoutName
#define GetKeyboardLayoutName GetKeyboardLayoutNameA
#endif
#ifndef ShellExecuteEx
#define ShellExecuteEx ShellExecuteExA
#endif
#ifndef SHGetFileInfo
#define SHGetFileInfo SHGetFileInfoA
#endif

#endif /* DOSBOX_UWP_WIN32_DESKTOP_SHIM_H */
