// host_disk.cpp
//
// M2 disk-image mounting: see host_disk.h for the design.
//
// Type detection mirrors MenuBrowseImageFile() in
// src/dos/dos_programs.cpp (extension lists for CD images, .ima =
// floppy), plus a size check so a floppy-sized .img lands on A:
// instead of being treated as a hard disk.  IMGMOUNT itself
// defaults to type "hdd" and switches to "floppy" for drive
// letters A/B and numbers 0/1, which the command strings below
// rely on exactly like the upstream menu does.
//
//  Copyright (C) 2002-2021  The DOSBox Team
//
//  This program is free software; you can redistribute it and/or modify
//  it under the terms of the GNU General Public License as published by
//  the Free Software Foundation; either version 2 of the License, or
//  (at your option) any later version.

#include "host_disk.h"

#include <cerrno>
#include <sys/stat.h> /* _stati64 preflight (patch17) */
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib> /* atof (patch39 vsyncrate) */
#include <cctype>  /* toupper (patch54 MIDI info) */
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

#include "dos_inc.h"    /* Drives[], DOS_DRIVES, dos_kernel_disabled */
#include "dos_system.h" /* DOS_Drive::GetInfo() */
#include "bios_disk.h"
#include "cpu.h"       /* CPU_CycleMax (patch32 cycles presets) */  /* imageDiskList[] (number-mount fallback) */
#include "control.h"   /* Config/Section/Property (patch34 config tool) */
#if defined(_MSC_VER)
#include <windows.h>    /* OutputDebugStringA */
#endif

/* Core entry points (src/dos/dos_programs.cpp, non-static; the
 * upstream menu calls the same functions). */
void runImgmount(const char *str);
void runImgmountISO(const char drive, const std::vector<std::string> &paths,
                    const bool replace);
void runBoot(const char *str);
extern bool qmount; /* dos_programs.cpp; menu sets it around runImgmount */
extern bool lockmount; /* dos_programs.cpp; fopen_lock exclusive locking */
extern std::string full_arguments; /* shell_misc.cpp; see below */

/* Program::ChangeToLongCmd() replaces the command line with the
 * shell's last full_arguments when arglength > 100 -- our LocalState
 * paths exceed that, so a stale shell line silently replaced the
 * IMGMOUNT arguments and ParseFiles saw no file paths (2026-12-20).
 * The number-mount fallback then worked only because the first call
 * had cleared full_arguments.  Clear it before every core call. */
static void HostRunImgmount(const char *str) {
    full_arguments.clear();
    runImgmount(str);
}
static void HostRunBoot(const char *str) {
    full_arguments.clear();
    runBoot(str);
}

/* Mapper handlers in src/cpu/cpu.cpp (non-static, no header
 * declaration upstream).  File scope: inside the anonymous
 * namespace they would get internal linkage and not link. */
extern void CPU_CycleIncrease(bool pressed);
extern void CPU_CycleDecrease(bool pressed);

/* patch35 CPU speed handlers in src/dosbox.cpp (non-static, no
 * header declaration upstream) and their state globals.
 * File scope for the same linkage reason as above. */
void DOSBOX_UnlockSpeed2(bool pressed); /* turbo toggle */
void DOSBOX_NormalSpeed(bool pressed);
void DOSBOX_SpeedUp(bool pressed);
void DOSBOX_SlowDown(bool pressed);
extern bool ticksLocked;          /* turbo on/off */
extern uint32_t emulator_speed;   /* percent, 100 = normal */

/* patch33 reset/power (upstream sdlmain.cpp ResetSystem/RebootGuest
 * mapper handlers, ints/bios.cpp GEN_PowerButton).  File scope for
 * the same linkage reason as above.  bootvm/bootfast are defined
 * in ints/bios.cpp, bootguest in dos/dos_programs.cpp; the BIOS
 * boot code reads them to decide logo/quick-reboot/boot-drive
 * behaviour after the reset signal. */
extern bool bootvm, bootguest, bootfast;
void GEN_PowerButton(bool pressed); /* ints/bios.cpp */
/* CurMode (ints/int10_modes.cpp); only ->type is read, mirroring
 * RebootGuest's text-mode check.  Minimal declaration instead of
 * including ints/int10.h. */
#include "vga.h" /* VGAModes / M_TEXT */
struct VideoModeBlock { uint16_t mode; VGAModes type; };
extern VideoModeBlock *CurMode;

/* patch39 video menu (upstream src/gui/menu_callback.cpp
 * clear_screen/intensity/setlines/vsync/refresh-rate callbacks).
 * File-scope declarations for the same linkage reason as above;
 * these symbols live in ints/int10_char.cpp, ints/callback.cpp,
 * hardware/vga.cpp and hardware/vga_draw.cpp, all in the core
 * subset.  regs.h gives reg_ax/reg_bx (cpu_regs). */
#include "dosbox.h"   /* machine / IS_EGAVGA_ARCH / IS_PC98_ARCH */
#include "regs.h"     /* reg_ax / reg_bx / reg_bl / reg_bh */
#include "callback.h" /* CALLBACK_RunRealInt */
#include "mem.h"      /* real_readb / real_readw (BIOS data area) */
void INT10_ScrollWindow(uint8_t rul, uint8_t cul, uint8_t rlr,
                        uint8_t clr, int8_t nlines, uint8_t attr,
                        uint8_t page);
void INT10_SetCursorPos(uint8_t row, uint8_t col, uint8_t page);
VGA_Vsync VGA_Vsync_Decode(const char *vsyncmodestr);
extern bool clearline;              /* shell/shell_misc.cpp */
extern double vga_force_refresh_rate; /* hardware/vga.cpp */

/* patch41 DOS menu (upstream gui/menu_callback.cpp DOS callbacks).
 * [dos] is registered with Null_Init (no onpropchange), so a
 * config apply alone changes nothing live for ver/lfn/ems/xms/
 * umb: upstream menu writes the globals directly, and so do we
 * (plus the config value, so a save persists the choice).
 * File-scope declarations for linkage, as above.  Definitions:
 * dos/dos.cpp (enablelfn, uselfn, winautorun, sync_time,
 * manualtime, disk/floppy_data_rate), dos/dos_programs.cpp
 * (Mouse_Drv, Mouse_Vertical, startwait/quiet/transpath,
 * use_quick_reboot), shell/shell_cmds.cpp
 * (enable_config_as_shell_commands), ints/ems.cpp
 * (EMS_DoShutDown/EMS_Startup), ints/bios_disk.cpp
 * (swapInNextDisk/CD), dos/dos.cpp (DOS_RescanAll).
 * dos.version comes via dos_inc.h (extern DOS_Block dos);
 * MEM_A20_* via mem.h. */
extern int enablelfn;   /* -2 autostart, -1 auto, 0 off, 1 on */
extern bool uselfn;     /* dosbox.h also declares this */
extern bool winrun; /* host_link_stubs.cpp (sdlmain upstream; always false here) */
extern bool winautorun, startwait, startquiet, starttranspath;
extern bool sync_time, manualtime;
extern bool use_quick_reboot;
extern bool enable_config_as_shell_commands;
extern bool Mouse_Drv, Mouse_Vertical;
extern int disk_data_rate, floppy_data_rate;
void EMS_DoShutDown(void);
void EMS_Startup(Section *sec);
void DOS_RescanAll(bool pressed);
void swapInNextDisk(bool pressed);
void swapInNextCD(bool pressed);

/* patch66 PC-98 options (upstream gui/menu_callback.cpp
 * vid_pc98_* / dos_pc98_clock / pc98_force_uskb callbacks).
 * File-scope declarations for linkage, as above.  Definitions:
 * hardware/vga_pc98_crtc.cpp (gdc_5mhz_mode(_initial),
 * gdc_clock_1/2, enable_pc98_*), hardware/vga.cpp
 * (pc98_allow_*, updateGDCpartitions4), hardware/pc98.cpp
 * (gdc_*_enable_update_vars), hardware/vga_pc98_gdc.cpp
 * (gdc_5mhz_mode_update_vars), hardware/vga_misc.cpp
 * (pc98_clear_*), hardware/keyboard.cpp
 * (pc98_force_ibm_layout), hardware/timer.cpp (TIMER_*). */
extern bool gdc_5mhz_mode, gdc_5mhz_mode_initial;
extern bool gdc_clock_1, gdc_clock_2;
extern bool enable_pc98_egc, enable_pc98_grcg;
extern bool enable_pc98_16color, enable_pc98_256color;
extern bool enable_pc98_188usermod;
extern bool pc98_allow_scanline_effect;
extern bool pc98_allow_4_display_partitions;
extern bool pc98_force_ibm_layout;
void gdc_5mhz_mode_update_vars(void);
void gdc_egc_enable_update_vars(void);
void gdc_grcg_enable_update_vars(void);
void gdc_16color_enable_update_vars(void);
void updateGDCpartitions4(bool enable);
void pc98_clear_text(void);
void pc98_clear_graphics(void);
void TIMER_OnPowerOn(Section *sec);
void TIMER_OnEnterPC98_Phase2_UpdateBDA(void);

/* patch42 image swapping / creation / drive info.  File-scope
 * declarations for linkage, as above.  runImgmake/runMount are
 * the upstream menu entry points in dos/dos_programs.cpp
 * (MakeDiskImage dialog / archive mount); swapInDrive is
 * ints/bios_disk.cpp (drive menu "Swap disk": DriveManager
 * cycle + BIOS diskSwap + media change); GetIDEInfo/
 * GetIDEPosition are hardware/ide.cpp (ShowIDEInfo /
 * ShowDriveNumber dialogs).  DriveManager (dos/drives.h) gives
 * the swap-chain size/position for status and info text. */
void runImgmake(const char *str);
void runMount(const char *str);
/* patch63 quick launch (upstream MenuBrowseProgramFile in
 * dos/dos_programs.cpp, gui/sdlmain.cpp QuickLaunch): mount the
 * program's folder on a free drive and run it through a fresh
 * DOS_Shell, exactly like upstream.  shell.h gives DOS_Shell
 * (src/shell/shell.cpp etc. are in the core subset); dos_mcb.h
 * comes via dos_inc.h for the already-running-program check;
 * filename_not_8x3 is dos/drive_cache.cpp, uselfn is dosbox.h
 * (included above), clearline is declared with the patch39
 * block above.  File scope for linkage. */
#include "shell.h" /* DOS_Shell::Execute/DoCommand/RunInternal */
bool filename_not_8x3(const char *n);
/* patch48 drive options: mountfro/mountiro are defined in
 * host_link_stubs.cpp (sdlmain.cpp upstream, excluded); the core
 * reads them in MountHelper (folder readonly) and IMGMOUNT
 * (image readonly).  saveDiskImage is ints/bios_disk.cpp;
 * fatDrive comes via dos/drives.h below.  File scope for linkage. */
extern bool mountfro[26], mountiro[26];
bool saveDiskImage(imageDisk *image, const char *name);
void swapInDrive(int drive, unsigned int position);
extern int swapInDisksSpecificDrive; /* ints/bios_disk.cpp */
std::string GetIDEInfo(void);
std::string GetIDEPosition(unsigned char bios_disk_index);
#include "dos/drives.h" /* DriveManager::GetDisksSize/Position */

/* patch54 sound menu (upstream def_menu_sound; callbacks in
 * gui/menu_callback.cpp, handlers in hardware/mixer.cpp).
 * MAPPER_VolumeUp/Down and MENU_mute/MENU_swapstereo are the
 * exact upstream entry points (mixer.mastervol/recordvol,
 * mixer.mute/swapstereo); mixerinfo() is the ShowMixerInfo /
 * MIXER command text.  GetSBtype/GetSBbase/GetSBirq/GetSBldma/
 * GetSBhdma are hardware/sblaster.cpp (ShowSBInfo);
 * getoplmode/getoplemu are hardware/adlib.cpp (ShowMidiDevice);
 * midi is the DB_Midi global (midi.h via dos_inc.h chain --
 * declared here minimally to avoid pulling the whole header:
 * only available/handler->GetName() are read, matching
 * ShowMidiDevice).  File scope for linkage, as above. */
void MAPPER_VolumeUp(bool pressed);
void MAPPER_VolumeDown(bool pressed);
void MAPPER_RecVolumeUp(bool pressed);
void MAPPER_RecVolumeDown(bool pressed);
void MENU_mute(bool enabled);
bool MENU_get_mute(void);
void MENU_swapstereo(bool enabled);
bool MENU_get_swapstereo(void);
std::string mixerinfo(void);
std::string GetSBtype(void);
std::string GetSBbase(void);
std::string GetSBirq(void);
std::string GetSBldma(void);
std::string GetSBhdma(void);
std::string getoplmode(void);
std::string getoplemu(void);
/* midi.h for DB_Midi (available/handler sit after the sysex
 * buffer, so a truncated declaration would read the wrong
 * offsets).  The midi object itself is defined in
 * host_stubs.cpp (gui/midi.cpp is excluded; MIDI output is a
 * stub in this frontend, so handler is normally the "none"
 * handler).  Upstream ShowMidiDevice also shows sffile (MT32
 * ROM / SoundFont path, gui/midi.cpp) -- that file is
 * excluded here, so the path line is omitted. */
#include "midi.h" /* DB_Midi midi */

/* patch54 clipboard (upstream SharedClipboard/MainHostKey;
 * callbacks in gui/menu_callback.cpp, engine in
 * misc/clipboard.cpp).  The Win32 clipboard calls inside
 * clipboard.cpp/dos_devices.cpp/dos_misc.cpp are served from
 * the shared cache below by host_win32_shim.cpp, which the UI
 * mirrors to/from the UWP clipboard (see host_disk.h).
 * direct_mouse_clipboard is defined in misc/clipboard.cpp;
 * clipboard_dosapi/clipboard_biospaste/mbutton/modifier/
 * paste_speed/mouse_start_x/y mouse_end_x/y fx/fy/selmark/
 * selsrow/selscol/selecol/selerow/hostkeyalt/strPasteBuffer
 * are sdlmain.cpp globals defined in host_link_stubs.cpp;
 * dos_clipboard_device_access is dos/dos.cpp.  Mouse_Select
 * is ints/mouse.cpp (selection highlight; coordinates are
 * window pixels scaled by w/h, here guest pixels with
 * w=guest width).  File scope for linkage, as above. */
extern bool direct_mouse_clipboard;
extern bool clipboard_dosapi, clipboard_biospaste;
extern int dos_clipboard_device_access;
extern int mbutton, paste_speed;
extern const char *modifier;
extern int mouse_start_x, mouse_start_y;
extern int mouse_end_x, mouse_end_y, fx, fy;
extern bool selmark;
extern int selsrow, selscol, selerow, selecol;
extern unsigned int hostkeyalt;
/* patch71 grey items */
extern bool noremark_save_state, force_load_state, use_save_file;
extern std::string savefilename;
extern unsigned int page;
extern bool log_int21, log_fileio;
extern bool video_debug_overlay;
extern bool gbk, chinasea;
extern bool uselangcp;
void SaveGameState_Run(void); void LoadGameState_Run(void);
size_t GetGameState_Run(void); void SetGameState_Run(int);
void NextSaveSlot_Run(void); void PreviousSaveSlot_Run(void);
void LastAutoSaveSlot_Run(void);
void Load_Language(std::string);
void SetVal(const std::string&, const std::string&, const std::string&);
extern "C" int Host_LogCopyText(char *buf, int buf_size);
extern "C" void Host_LogSetEnabledImpl(int on);
extern "C" void Host_LogClearImpl(void);
extern "C" int Host_WavCaptureToggleImpl(const char *path);
extern "C" int Host_MidiCaptureToggleImpl(const char *path);
static int g_pause_interrupts = 0;
static int g_capture_format = 0; /* 0 AVI+ZMBV 1 H264 2 H265 (label only) */
static bool g_enable_autosave = false;
extern std::string strPasteBuffer;
void CopyClipboard(int all);
void PasteClipboard(bool bPressed);
void PasteClipStop(bool bPressed);
void ClipKeySelect(int sym);
void Mouse_Select(int x1, int y1, int x2, int y2, int w, int h,
                  bool select);
/* Guest framebuffer size (host_stubs.cpp GFX_SetSize), for
 * Mouse_Select scaling; sdl.clip is {0,0,w,h} in this host. */
extern Bitu currentWindowWidth, currentWindowHeight;


extern bool host_wait_on_error;
namespace {

std::string g_local_folder;
std::string g_autoexec;
std::string g_sound_device = "sb1.5"; /* patch27 default */
std::string g_dosv_mode; /* patch49: "" = follow conf */

struct DiskCommand {
    enum Type { Mount, Boot, Unmount, MenuAction,
                ConfigSnapshot, ConfigApply, ConfigSave,
                CpuStateQuery, VideoStateQuery, DosStateQuery,
                SoundClipStateQuery,
                MountMultiple, ReplaceImage, CreateImage,
                MountArchive, InfoQuery,
                MountFolder, SaveImage, MountReadOnly,
                QuickLaunch, LoadLanguage, SetSaveFile } type;
    std::string path; /* Mount/Boot/ConfigSave */
    std::string section, name, value; /* ConfigApply */
    int drive;        /* 0 = auto, else 'A'..'Z'; MenuAction: arg */
    int action;       /* MenuAction only; ConfigSave: everything */
};

std::mutex queue_mutex;
std::deque<DiskCommand> queue;

std::mutex status_mutex;
std::string status_message;
int status_generation = 0;

/* patch34 config snapshot: serialized on the emulator thread,
 * read by the UI thread under the mutex. */
std::mutex config_mutex;
std::string config_snapshot;
int config_generation = 0;

/* patch35 CPU menu state: serialized on the emulator thread,
 * read by the UI thread under the mutex (see host_disk.h). */
std::mutex cpu_state_mutex;
std::string cpu_state;
int cpu_state_generation = 0;

/* patch39 video menu state (see host_disk.h). */
std::mutex video_state_mutex;
std::string video_state;
int video_state_generation = 0;

/* patch41 DOS menu state (see host_disk.h). */
std::mutex dos_state_mutex;
std::string dos_state;
int dos_state_generation = 0;

/* patch42 drive/IDE info text (see host_disk.h). */
std::mutex info_mutex;
std::string info_text;
int info_generation = 0;

/* patch54 sound/clipboard menu state (see host_disk.h). */
std::mutex soundclip_state_mutex;
std::string soundclip_state;
int soundclip_state_generation = 0;
bool clip_config_applied = false; /* [sdl] clip_* read once */

/* patch54 shared clipboard cache (see host_disk.h).  Written
 * by the UI thread (UWP clipboard mirror) and by the emulator
 * thread (guest copy via host_win32_shim.cpp SetClipboardData);
 * read by both.  clip_pending is the in-progress Win32
 * clipboard transaction (Open..Close) on the emulator thread:
 * EmptyClipboard/SetClipboardData stage into it and
 * CloseClipboard commits, so the UI never sees the transient
 * empty state of a guest copy. */
std::mutex clip_mutex;
std::wstring clip_cache;
int clip_generation = 0;
std::wstring clip_pending;
bool clip_open = false;
bool clip_dirty = false;

/* Diagnostics go to the VS debug output (OutputDebugStringA) and
 * stderr.  patch12 only fprintf(stderr)'d the final status, which
 * is invisible in a UWP app under the VS debugger -- that is why
 * the 2026-12-20 mount failure left no trace in the debug output.
 * Every step of the mount path now logs with a "host_disk:" prefix
 * so yu can filter the output window for it. */
void Log(const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    std::fprintf(stderr, "host_disk: %s\n", buf);
#if defined(_MSC_VER)
    std::string line = "host_disk: ";
    line += buf;
    line += "\n";
    OutputDebugStringA(line.c_str());
#endif
}

void SetStatus(const std::string &msg) {
    {
        std::lock_guard<std::mutex> lock(status_mutex);
        status_message = msg;
        status_generation++;
    }
    Log("status: %s", msg.c_str());
}

std::string BaseName(const std::string &path) {
    std::size_t pos = path.find_last_of("\\/");
    return pos == std::string::npos ? path : path.substr(pos + 1);
}

std::string Extension(const std::string &path) {
    std::string name = BaseName(path);
    std::size_t pos = name.find_last_of('.');
    if (pos == std::string::npos) return std::string();
    std::string ext = name.substr(pos);
    for (std::size_t i = 0; i < ext.size(); i++)
        if (ext[i] >= 'A' && ext[i] <= 'Z') ext[i] += 'a' - 'A';
    return ext;
}

int64_t FileSize(const std::string &path) {
    errno = 0;
    std::FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) {
        Log("fopen failed: path=\"%s\" errno=%d (%s)",
            path.c_str(), errno, std::strerror(errno));
        return -1;
    }
#if defined(_MSC_VER)
    if (_fseeki64(f, 0, SEEK_END) != 0) { std::fclose(f); return -1; }
    int64_t size = _ftelli64(f);
#else
    if (std::fseek(f, 0, SEEK_END) != 0) { std::fclose(f); return -1; }
    int64_t size = (int64_t)std::ftell(f);
#endif
    std::fclose(f);
    return size;
}

enum ImageType { ImgFloppy, ImgHdd, ImgCd };

const char *TypeName(ImageType t) {
    return t == ImgFloppy ? "floppy" : t == ImgHdd ? "hdd" : "cd";
}

ImageType Classify(const std::string &path) {
    const std::string ext = Extension(path);
    const int64_t size = FileSize(path);
    Log("classify: path=\"%s\" ext=%s size=%lld",
        path.c_str(), ext.empty() ? "(none)" : ext.c_str(),
        (long long)size);
    /* CD list from MenuBrowseImageFile(). */
    if (ext == ".iso" || ext == ".cue" || ext == ".bin" ||
        ext == ".chd" || ext == ".mdf" || ext == ".gog" ||
        ext == ".ins" || ext == ".inst" || ext == ".ccd")
        return ImgCd;
    if (ext == ".vhd" || ext == ".hdi" || ext == ".nhd" ||
        ext == ".qcow2")
        return ImgHdd;
    /* Floppy formats; .img is ambiguous, decided by size
     * (2.88 MB is the largest standard floppy image). */
    if (ext == ".ima" || ext == ".fdi" || ext == ".d88" ||
        ext == ".xdf" || ext == ".hdm" || ext == ".nfd" ||
        ext == ".td0")
        return ImgFloppy;
    if (size >= 0 && size <= 2880 * 1024)
        return ImgFloppy;
    return ImgHdd;
}

bool IsIsoDrive(int d) {
    return Drives[d] &&
           std::strncmp(Drives[d]->GetInfo(), "isoDrive ", 9) == 0;
}

/* First free drive letter for the type, or 0 if none.
 * Z: is the DOSBox-X internal drive and is never handed out. */
int AutoDrive(ImageType type) {
    int first = (type == ImgFloppy) ? 0 : (type == ImgHdd) ? 2 : 3;
    int last = (type == ImgFloppy) ? 1 : 24; /* up to Y: */
    for (int d = first; d <= last; d++)
        if (!Drives[d]) return 'A' + d;
    return 0;
}

void UnmountLetter(int drive) {
    std::string cmd(1, (char)drive);
    cmd += " -u";
    Log("runImgmount(\"%s\") [unmount]", cmd.c_str());
    qmount = true;
    HostRunImgmount(cmd.c_str());
    qmount = false;
}

/* Mount path at drive letter.  Returns true if Drives[] is now
 * occupied by (presumably) this image.  Emulator thread only. */
bool MountAt(const std::string &path, int drive, ImageType type) {
    const int d = drive - 'A';
    if (type == ImgCd) {
        const bool replace = IsIsoDrive(d);
        if (Drives[d] && !replace) UnmountLetter(drive);
        std::vector<std::string> paths;
        paths.push_back(path);
        Log("runImgmountISO(%c, \"%s\", replace=%d)",
            drive, path.c_str(), replace ? 1 : 0);
        runImgmountISO((char)drive, paths, replace);
        Log("after ISO mount: Drives[%c]=%p%s", drive,
            (void *)Drives[d],
            Drives[d] ? Drives[d]->GetInfo() : " (null)");
        return Drives[d] != NULL;
    }
    if (Drives[d]) {
        Log("drive %c: occupied by \"%s\", unmounting first",
            drive, Drives[d]->GetInfo());
        UnmountLetter(drive);
    }
    /* Drive letter FIRST, then options, then quoted path.
     * patch12 put "-t floppy " before the letter (copying upstream
     * MenuBrowseImageFile), but IMGMOUNT::Run() parses parameter 1
     * as the drive spec: with "-t" first, tdr stays 0, no drive is
     * chosen and the mount silently does nothing.  (Auto-assigned
     * floppies land on A:/B: so patch12 never hit this; explicit
     * drives did.)  FindString("-t") finds the option anywhere. */
    std::string cmd(1, (char)drive);
    /* Always spell the type out (patch16).  IMGMOUNT::Run does
     * default to "floppy" for A:/B: (tdr=='A'||'B'||'0'||'1'), so
     * the missing "-t floppy" in the 2026-12-20 log was NOT the
     * cause of the failure -- but explicit is unambiguous in logs
     * and immune to upstream default changes. */
    cmd += " \"";
    cmd += path;
    cmd += "\"";
    /* No -t option: IMGMOUNT defaults A:/B: to floppy.  The
     * "no file paths parsed" failure was full_arguments, above. */
    Log("runImgmount(\"%s\") qmount=1", cmd.c_str());
    qmount = true;
    HostRunImgmount(cmd.c_str());
    qmount = false;
    Log("after mount: Drives[%c]=%p%s", drive, (void *)Drives[d],
        Drives[d] ? Drives[d]->GetInfo() : " (null)");
    return Drives[d] != NULL;
}

/* Fallback when the FAT mount fails: attach the image by BIOS
 * drive number with -fs none (IMGMOUNT <number> "path").  This is
 * the normal state of a freshly IMGMAKE'd / unformatted / Win95
 * install-target image: no FAT filesystem yet, so fatDrive refuses
 * it (created_successfully=false), but the image is perfectly
 * usable for BOOT and for FDISK/FORMAT from a boot floppy.  The
 * 2026-12-20 failure was IMGMAKE.IMG, exactly this shape.
 * Returns the BIOS number (0/1 floppy, 2 HDD) or -1. */
int MountByNumber(const std::string &path, ImageType type) {
    const int number = (type == ImgFloppy) ? 0 : 2;
    if (imageDiskList[number]) {
        Log("number mount: slot %d already occupied, skipping",
            number);
        return -1;
    }
    std::string cmd(1, (char)('0' + number));
    cmd += " \"";
    cmd += path;
    cmd += "\"";
    Log("runImgmount(\"%s\") [number fallback, -fs none implied]",
        cmd.c_str());
    qmount = true;
    HostRunImgmount(cmd.c_str());
    qmount = false;
    Log("after number mount: imageDiskList[%d]=%p",
        number, (void *)imageDiskList[number]);
    return imageDiskList[number] ? number : -1;
}

/* Dump the first sector's BPB-relevant fields before a FAT mount
 * attempt (patch16).  The 2026-12-20 "formatted floppy still says
 * No FAT" case could not be settled from the log alone: this line
 * distinguishes a blank/unformatted image (all-zero BPB, no 55AA
 * magic -- e.g. a fresh IMGMAKE image, or a formatted copy in
 * disks\ that got overwritten by re-picking the blank original)
 * from a real FAT12 boot sector that fatDrive rejected for some
 * other reason. */
void LogBootSector(const std::string &path) {
    std::FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) return;
    unsigned char b[512];
    std::size_t n = std::fread(b, 1, sizeof(b), f);
    std::fclose(f);
    if (n < sizeof(b)) {
        Log("boot sector: short read (%u bytes)", (unsigned)n);
        return;
    }
    int nonzero = 0;
    for (int i = 0; i < 512; i++) if (b[i]) nonzero++;
    Log("boot sector: jmp=%02x %02x %02x oem=\"%.8s\" "
        "bytes/sec=%u sec/clus=%u rsvd=%u nfats=%u rootent=%u "
        "totsec16=%u media=%02x fatsz16=%u spt=%u heads=%u "
        "magic=%02x%02x nonzero=%d/512",
        b[0], b[1], b[2], (const char *)b + 3,
        (unsigned)(b[11] | (b[12] << 8)), (unsigned)b[13],
        (unsigned)(b[14] | (b[15] << 8)), (unsigned)b[16],
        (unsigned)(b[17] | (b[18] << 8)),
        (unsigned)(b[19] | (b[20] << 8)), (unsigned)b[21],
        (unsigned)(b[22] | (b[23] << 8)),
        (unsigned)(b[24] | (b[25] << 8)),
        (unsigned)(b[26] | (b[27] << 8)),
        b[510], b[511], nonzero);
}

/* patch17: fopen_lock() with lockmount=true (upstream default)
 * opens images via CreateFile(share=0) + _open_osfhandle(O_RDONLY)
 * + _fdopen("rb+").  In the UWP sandbox that path is suspect
 * (known-good FAT12 TESTFD.IMG still said "No FAT" on 2026-12-20,
 * with no fatDrive LOG_MSG at all -- the silent failure point is
 * fopen_lock returning NULL in the fatDrive constructor), and the
 * exclusive share=0 lock also makes re-mounting an image that the
 * BIOS-disk fallback already holds fail.  Single-app sandbox:
 * locking buys nothing, turn it off. */
void DisableImageLocking() {
    if (lockmount) {
        lockmount = false;
        Log("lockmount disabled (UWP sandbox, patch17)");
    }
}

/* patch17 preflight: can we open the image read/write ourselves,
 * and does _stati64 (IMGMOUNT ParseFiles' pref_stat) see it?
 * Distinguishes lock/open failure from IMGMOUNT parsing failure
 * in one log line. */
void Preflight(const std::string &path) {
    errno = 0;
    std::FILE *f = std::fopen(path.c_str(), "rb+");
    int e = errno;
    if (f) std::fclose(f);
    Log("preflight fopen rb+: %s errno=%d (%s)",
        f ? "ok" : "FAILED", e, std::strerror(e));
#if defined(_MSC_VER)
    struct _stat64 st;
    int r = _stati64(path.c_str(), &st);
    Log("preflight _stati64: r=%d size=%lld mode=%o errno=%d",
        r, r == 0 ? (long long)st.st_size : -1LL,
        r == 0 ? (unsigned)st.st_mode : 0u, errno);
#endif
}

void ExecuteMount(const DiskCommand &c) {
    DisableImageLocking();
    Log("ExecuteMount: path=\"%s\" requested_drive=%s",
        c.path.c_str(),
        c.drive ? std::string(1, (char)c.drive).c_str() : "auto");
    const int64_t size = FileSize(c.path);
    const std::string name = BaseName(c.path);
    if (size < 0) {
        SetStatus("Mount failed (file not openable): " + name);
        return;
    }
    if (size == 0) {
        SetStatus("Mount failed (empty file): " + name);
        return;
    }
    const ImageType type = Classify(c.path);
    Log("ExecuteMount: %s size=%lld type=%s dos_kernel_disabled=%d",
        name.c_str(), (long long)size, TypeName(type),
        dos_kernel_disabled ? 1 : 0);
    if (dos_kernel_disabled && type != ImgCd) {
        /* Guest OS running: upstream menu refuses this too
         * (MenuBrowseImageFile returns early); only CD swap is
         * supported while Windows 95 etc. is up. */
        SetStatus("Guest OS running: only CD images can be swapped");
        return;
    }
    int drive = c.drive ? c.drive : AutoDrive(type);
    if (!drive) {
        SetStatus("No free drive letter for " + name);
        return;
    }
    Log("ExecuteMount: chosen drive %c:", drive);
    if (type != ImgCd) { LogBootSector(c.path); Preflight(c.path); }
    /* patch17: if the BIOS slot for this letter already holds an
     * image (e.g. the number-mount fallback from an earlier failed
     * attempt, or a startup auto-mount), it may hold the file
     * exclusively and the FAT mount's fopen fails silently.
     * Detach it first; mounting at the letter replaces it anyway
     * (AttachToBiosByIndex releases the old image). */
    if (type == ImgFloppy && drive - 'A' < 2 &&
        imageDiskList[drive - 'A']) {
        Log("BIOS slot %d occupied, unmounting before FAT mount",
            drive - 'A');
        std::string cmd(1, (char)('0' + (drive - 'A')));
        cmd += " -u";
        qmount = true;
        HostRunImgmount(cmd.c_str());
        qmount = false;
    }
    if (MountAt(c.path, drive, type)) {
        std::string msg = "Mounted ";
        msg += (char)drive;
        msg += ": ";
        msg += name;
        SetStatus(msg);
        return;
    }
    /* FAT mount failed.  Most likely the image has no FAT
     * filesystem yet (blank IMGMAKE image, unpartitioned HDD):
     * attach by number so BOOT/FDISK can use it, and say so. */
    if (type != ImgCd) {
        const int number = MountByNumber(c.path, type);
        if (number >= 0) {
            char buf[256];
            _snprintf(buf, sizeof(buf),
                "No FAT on %s; attached as BIOS disk %d "
                "(use BOOT / FDISK)", name.c_str(), number);
            SetStatus(buf);
            return;
        }
    }
    SetStatus("Mount failed: " + name +
              " (see guest screen / debug output)");
}

void ExecuteBoot(const DiskCommand &c) {
    DisableImageLocking();
    Log("ExecuteBoot: path=\"%s\" size=%lld",
        c.path.c_str(), (long long)FileSize(c.path));
    const ImageType type = Classify(c.path);
    const std::string name = BaseName(c.path);
    if (type == ImgCd) {
        SetStatus("Cannot BOOT a CD image directly: " + name);
        return;
    }
    if (dos_kernel_disabled) {
        SetStatus("Guest OS already running; BOOT needs the DOS prompt");
        return;
    }
    const int drive = c.drive ? c.drive
                              : (type == ImgFloppy ? 'A' : 'C');
    const int number = drive - 'A'; /* 0=A:, 2=C: */
    /* Upstream menu boot path: unmount by number, mount by number
     * (so the BIOS/INT13 side sees it), then BOOT -Q <letter>:.
     * A successful BOOT does not return here (machine reset);
     * reaching the lines after runBoot means it failed. */
    std::string unmount(1, (char)('0' + number));
    unmount += " -u";
    Log("runImgmount(\"%s\") [boot unmount]", unmount.c_str());
    qmount = true;
    HostRunImgmount(unmount.c_str());
    std::string cmd(1, (char)('0' + number));
    cmd += " \"";
    cmd += c.path;
    cmd += "\"";
    Log("runImgmount(\"%s\") [boot mount]", cmd.c_str());
    HostRunImgmount(cmd.c_str());
    qmount = false;
    Log("boot mount result: Drives[%d]=%p imageDiskList[%d]=%p",
        number, (void *)Drives[number],
        number, (void *)imageDiskList[number]);
    if (!imageDiskList[number]) {
        SetStatus("Boot mount failed: " + name);
        return;
    }
    std::string boot = "-Q ";
    boot += (char)drive;
    boot += ":";
    SetStatus(std::string("Booting ") + (char)drive + ": " + name);
    HostRunBoot(boot.c_str());
    SetStatus("Boot failed: " + name);
    qmount = true;
    HostRunImgmount(unmount.c_str());
    qmount = false;
}


/* patch42: current image display name for a drive letter, from
 * Drives[d]->GetInfo() ("fatDrive <path>" / "isoDrive <path>" /
 * "local directory <path>" ...), plus swap position "n / N"
 * when the drive holds a swap chain.  Emulator thread only. */
std::string DriveImageName(int d) {
    if (d < 0 || d >= DOS_DRIVES || !Drives[d]) return "(none)";
    std::string info = Drives[d]->GetInfo();
    std::size_t sp = info.find(' ');
    std::string path = sp == std::string::npos
                           ? info : info.substr(sp + 1);
    if (path.empty()) path = info;
    return BaseName(path);
}
std::string SwapPositionText(int d) {
    int n = DriveManager::GetDisksSize(d);
    if (n <= 1) return std::string();
    return std::string(" (") + DriveManager::GetDrivePosition(d) + ")";
}

/* patch42: mount several images as one swap chain (upstream
 * "Mount multiple disk/CD images": IMGMOUNT with several paths
 * for floppy/HDD, runImgmountISO with several paths for CD;
 * both register the chain in DriveManager, floppies also in
 * the BIOS diskSwap list).  c.path is newline-separated. */
void ExecuteMountMultiple(const DiskCommand &c) {
    DisableImageLocking();
    std::vector<std::string> paths;
    std::size_t pos = 0;
    while (pos <= c.path.size()) {
        std::size_t nl = c.path.find('\n', pos);
        std::string one = c.path.substr(
            pos, nl == std::string::npos ? std::string::npos
                                         : nl - pos);
        if (!one.empty()) paths.push_back(one);
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
    if (paths.empty()) { SetStatus("Mount failed: no images"); return; }
    if (paths.size() == 1) { /* plain single mount path */
        DiskCommand one = c;
        one.path = paths[0];
        ExecuteMount(one);
        return;
    }
    ImageType type = Classify(paths[0]);
    for (std::size_t i = 0; i < paths.size(); i++) {
        if (FileSize(paths[i]) <= 0) {
            SetStatus("Mount failed (file not openable): " +
                      BaseName(paths[i]));
            return;
        }
        ImageType t = Classify(paths[i]);
        if ((t == ImgCd) != (type == ImgCd)) {
            SetStatus("Mount failed: cannot mix CD and disk images");
            return;
        }
    }
    if (dos_kernel_disabled && type != ImgCd) {
        SetStatus("Guest OS running: only CD images can be swapped");
        return;
    }
    int drive = c.drive ? c.drive : AutoDrive(type);
    if (!drive) {
        SetStatus("No free drive letter for " + BaseName(paths[0]));
        return;
    }
    const int d = drive - 'A';
    Log("ExecuteMountMultiple: %u images type=%s drive=%c:",
        (unsigned)paths.size(), TypeName(type), drive);
    if (type == ImgCd) {
        const bool replace = IsIsoDrive(d);
        if (Drives[d] && !replace) UnmountLetter(drive);
        Log("runImgmountISO(%c, %u paths, replace=%d)", drive,
            (unsigned)paths.size(), replace ? 1 : 0);
        runImgmountISO((char)drive, paths, replace);
    } else {
        if (Drives[d]) UnmountLetter(drive);
        /* Same BIOS-slot detach as ExecuteMount (patch17). */
        if (type == ImgFloppy && d < 2 && imageDiskList[d]) {
            std::string cmd(1, (char)('0' + d));
            cmd += " -u";
            qmount = true;
            HostRunImgmount(cmd.c_str());
            qmount = false;
        }
        std::string cmd(1, (char)drive);
        for (std::size_t i = 0; i < paths.size(); i++) {
            cmd += " \"";
            cmd += paths[i];
            cmd += "\"";
        }
        Log("runImgmount(\"%s\") qmount=1 [multiple]", cmd.c_str());
        qmount = true;
        HostRunImgmount(cmd.c_str());
        qmount = false;
    }
    Log("after multiple mount: Drives[%c]=%p%s chain=%d", drive,
        (void *)Drives[d],
        Drives[d] ? Drives[d]->GetInfo() : " (null)",
        DriveManager::GetDisksSize(d));
    if (Drives[d]) {
        char buf[320];
        _snprintf(buf, sizeof(buf), "Mounted %c: %s (1/%u, swap for next)",
                  drive, DriveImageName(d).c_str(),
                  (unsigned)paths.size());
        SetStatus(buf);
    } else {
        SetStatus("Mount failed: " + BaseName(paths[0]) +
                  " (see guest screen / debug output)");
    }
}

/* patch42: replace the current floppy/CD image (upstream DOS
 * menu "Change current floppy/CD image...": MenuBrowseFDImage /
 * MenuBrowseCDImage pick a new file for each mounted drive of
 * that kind).  We replace the first such drive; with none
 * mounted, mount at A: (floppy) / D: (CD) so the menu item
 * still does something useful.  c.drive: 0 = floppy, 1 = CD. */
void ExecuteReplaceImage(const DiskCommand &c) {
    int drive = 0;
    if (c.drive == 1) {
        for (int d = 2; d < DOS_DRIVES && !drive; d++)
            if (IsIsoDrive(d)) drive = 'A' + d;
        if (!drive) drive = 'D';
    } else {
        for (int d = 0; d < 2 && !drive; d++)
            if (Drives[d] &&
                std::strncmp(Drives[d]->GetInfo(), "fatDrive ", 9) == 0)
                drive = 'A' + d;
        if (!drive) drive = 'A';
    }
    Log("ExecuteReplaceImage: kind=%d -> drive %c: path=\"%s\"",
        c.drive, drive, c.path.c_str());
    DiskCommand m = c;
    m.drive = drive;
    ExecuteMount(m); /* replace semantics: unmounts occupant */
}

/* patch42: create a blank disk image in LocalFolder\disks with
 * upstream runImgmake (the MakeDiskImage dialog path), so the
 * FAT formatting (BPB/FAT/root dir, partition for HDD) is
 * exactly upstream IMGMAKE's.  c.path = file name (no
 * directories), c.section = type, c.action = format flag,
 * c.drive = mount drive (-1 none, 0 auto, 'A'..'Z').
 * Never overwrites: no -force, and we refuse up front. */
void ExecuteCreateImage(const DiskCommand &c) {
    DisableImageLocking();
    static const char *kTypes[] = {
        "fd_360", "fd_400", "fd_720", "fd_1200", "fd_1440",
        "fd_2880", "hd_250", "hd_520", "hd_1gig", "hd_2gig",
        "hd_4gig", "hd_8gig" };
    std::string type = c.section;
    std::string imgmake_type;
    for (std::size_t i = 0; i < sizeof(kTypes) / sizeof(kTypes[0]); i++)
        if (type == kTypes[i]) imgmake_type = "-t " + type;
    if (imgmake_type.empty() && type.size() > 2 &&
        type.compare(0, 2, "hd") == 0) {
        /* hd<sizeMB>: IMGMAKE -t hd -size <MB> (10..2048). */
        int mb = std::atoi(type.c_str() + 2);
        if (mb >= 3 && mb <= 2048) {
            char buf[64];
            _snprintf(buf, sizeof(buf), "-t hd -size %d", mb);
            imgmake_type = buf;
        }
    }
    if (imgmake_type.empty()) {
        SetStatus("Create failed: unknown type " + type);
        return;
    }
    std::string name = BaseName(c.path); /* strip any directory */
    if (name.empty() || name == "." || name == ".." ||
        name.find('"') != std::string::npos) {
        SetStatus("Create failed: bad file name");
        return;
    }
    if (name.find('.') == std::string::npos) name += ".img";
    if (g_local_folder.empty()) {
        SetStatus("Create failed: LocalFolder unknown");
        return;
    }
    std::string path = g_local_folder + "\\disks\\" + name;
    if (FileSize(path) >= 0) {
        SetStatus("Create failed: " + name +
                  " already exists in disks (not overwritten)");
        return;
    }
    std::string cmd = imgmake_type;
    if (!c.action) cmd += " -nofs";
    cmd += " \"";
    cmd += path;
    cmd += "\"";
    Log("runImgmake(\"%s\")", cmd.c_str());
    full_arguments.clear();
    runImgmake(cmd.c_str());
    int64_t size = FileSize(path);
    Log("after imgmake: path=\"%s\" size=%lld", path.c_str(),
        (long long)size);
    if (size <= 0) {
        SetStatus("Create failed: " + name +
                  " (see guest screen / debug output)");
        return;
    }
    char buf[320];
    _snprintf(buf, sizeof(buf), "Created %s (%lld KB%s)",
              name.c_str(), (long long)(size / 1024),
              c.action ? ", FAT formatted"
                       : ", unformatted: FORMAT/FDISK in guest");
    SetStatus(buf);
    if (c.drive >= 0) {
        DiskCommand m;
        m.type = DiskCommand::Mount;
        m.path = path;
        m.drive = c.drive; /* 0 = auto */
        m.action = 0;
        ExecuteMount(m);
    }
}

/* patch42: mount a .zip/.7z archive (upstream drive menu
 * "Mount an archive file": MenuBrowseImageFile arc=true runs
 * MOUNT <drive> "<file>" -q, physfs-backed).  The archive was
 * copied into disks\ by the UI like other images. */
void ExecuteMountArchive(const DiskCommand &c) {
    DisableImageLocking();
    if (dos_kernel_disabled) {
        SetStatus("Guest OS running: archive mount refused");
        return;
    }
    if (FileSize(c.path) <= 0) {
        SetStatus("Mount failed (file not openable): " +
                  BaseName(c.path));
        return;
    }
    int drive = c.drive ? c.drive : AutoDrive(ImgHdd);
    if (!drive) {
        SetStatus("No free drive letter for " + BaseName(c.path));
        return;
    }
    if (Drives[drive - 'A']) UnmountLetter(drive);
    std::string cmd(1, (char)drive);
    cmd += " \"";
    cmd += c.path;
    cmd += "\" -q";
    Log("runMount(\"%s\") [archive]", cmd.c_str());
    full_arguments.clear();
    runMount(cmd.c_str());
    if (Drives[drive - 'A']) {
        std::string msg = "Mounted ";
        msg += (char)drive;
        msg += ": ";
        msg += BaseName(c.path);
        SetStatus(msg);
    } else {
        SetStatus("Mount failed: " + BaseName(c.path) +
                  " (see guest screen / debug output)");
    }
}

/* patch48: folder mount.  The UI copied the picked folder into
 * LocalFolder\folders\<drive>_<name> first (the core fopen()s
 * paths, so a picker folder outside the container is unreachable;
 * FutureAccessList grants brokered WinRT access only, which plain
 * fopen/CreateFileA in localDrive does not use).  Mounting is the
 * upstream MOUNT command via runMount, exactly what
 * MenuBrowseFolder/MountHelper end up doing for -t dir/floppy,
 * plus -t cdrom for the CD variant.  c.drive = 'A'..'Z',
 * c.action = type (0 dir/HDD, 1 cdrom, 2 floppy), c.section =
 * volume label (may be empty), c.name = "ro" for read-only.
 * Replace semantics like image mount (upstream menu refuses when
 * occupied; replacing is the established frontend behaviour).
 * Guest OS running: refused, like upstream folder mount. */
void ExecuteMountFolder(const DiskCommand &c) {
    DisableImageLocking();
    const int drive = c.drive;
    const int d = drive - 'A';
    if (d < 0 || d >= DOS_DRIVES || drive == 'Z') {
        SetStatus("Folder mount failed: bad drive");
        return;
    }
    if (dos_kernel_disabled) {
        SetStatus("Guest OS running: folder mount refused");
        return;
    }
#if defined(_MSC_VER)
    struct _stat64 st;
    if (_stati64(c.path.c_str(), &st) != 0 ||
        !(st.st_mode & _S_IFDIR)) {
        SetStatus("Folder mount failed (not a folder): " +
                  BaseName(c.path));
        return;
    }
#endif
    const char *type = c.action == 1 ? "cdrom"
                       : c.action == 2 ? "floppy" : "dir";
    const bool readonly = (c.name == "ro");
    mountfro[d] = readonly; /* MountHelper reads this too */
    if (Drives[d]) UnmountLetter(drive);
    std::string cmd(1, (char)drive);
    cmd += " \"";
    cmd += c.path;
    cmd += "\" -t ";
    cmd += type;
    if (readonly) cmd += " -ro";
    /* Label: MOUNT -label takes one token; the UI sanitizes to
     * [A-Z0-9_-] (max 11), re-check here so a stray space/quote
     * can never break the command line. */
    bool label_ok = !c.section.empty() && c.section.size() <= 11;
    for (std::size_t i = 0; label_ok && i < c.section.size(); i++) {
        char ch = c.section[i];
        if (!((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
              (ch >= '0' && ch <= '9') || ch == '_' || ch == '-'))
            label_ok = false;
    }
    if (label_ok) cmd += " -label " + c.section;
    Log("runMount(\"%s\") [folder]", cmd.c_str());
    full_arguments.clear();
    runMount(cmd.c_str());
    if (Drives[d]) {
        char buf[320];
        _snprintf(buf, sizeof(buf), "Mounted %c: %s (folder %s%s)",
                  drive, BaseName(c.path).c_str(), type,
                  readonly ? ", read-only" : "");
        SetStatus(buf);
    } else {
        SetStatus("Folder mount failed: " + BaseName(c.path) +
                  " (see guest screen / debug output)");
    }
}

/* patch48: per-drive read-only options (upstream drive menu
 * mountfro/mountiro toggles).  They only affect the NEXT mount
 * of that kind, exactly like upstream: mountfro is read by
 * MountHelper, mountiro by IMGMOUNT.  c.drive = 'A'..'Z',
 * c.action = 0 folder / 1 image, c.name = "1"/"0". */
void ExecuteMountReadOnly(const DiskCommand &c) {
    const int d = c.drive - 'A';
    if (d < 0 || d >= 26) return;
    const bool on = (c.name == "1");
    if (c.action == 1) mountiro[d] = on;
    else mountfro[d] = on;
    char buf[160];
    _snprintf(buf, sizeof(buf), "%c: %s mount read-only %s "
              "(applies to next mount)",
              c.drive, c.action == 1 ? "image" : "folder",
              on ? "ON" : "OFF");
    SetStatus(buf);
}

/* patch48: save drive to a disk image (upstream drive menu
 * saveimg / drive_saveimg_menu_callback).  A fatDrive is already
 * an image file, so upstream refuses; a localDrive (folder) is
 * converted to a FAT image via imageDisk's fatFromDOSDrive,
 * honouring [dosbox] convert fat free space/timeout.  The file
 * lands in LocalFolder\exports\<name> (NOT disks\, so the next
 * startup does not auto-mount the export); the UI copies it out
 * through a save picker afterwards if the user wants.
 * c.drive = 'A'..'Z', c.path = file name (no directories). */
void ExecuteSaveImage(const DiskCommand &c) {
    DisableImageLocking();
    const int d = c.drive - 'A';
    std::string name = BaseName(c.path);
    if (d < 0 || d >= DOS_DRIVES || name.empty() ||
        name.find('"') != std::string::npos) {
        SetStatus("Save image failed: bad drive or name");
        return;
    }
    if (!Drives[d]) {
        char buf[128];
        _snprintf(buf, sizeof(buf),
                  "Save image failed: %c: not mounted", c.drive);
        SetStatus(buf);
        return;
    }
    if (dynamic_cast<fatDrive *>(Drives[d])) {
        SetStatus("Save image: already a disk image file "
                  "(copy it from disks instead)");
        return;
    }
    if (g_local_folder.empty()) {
        SetStatus("Save image failed: LocalFolder unknown");
        return;
    }
    std::string dir = g_local_folder + "\\exports";
#if defined(_MSC_VER)
    CreateDirectoryA(dir.c_str(), NULL); /* ok if it exists */
#endif
    std::string path = dir + "\\" + name;
    if (FileSize(path) >= 0) {
        SetStatus("Save image failed: " + name +
                  " already exists in exports (not overwritten)");
        return;
    }
    /* Already-converted drive (BOOTed folder): save that image. */
    for (int i = 0; i < MAX_DISK_IMAGES; i++) {
        if (imageDiskList[i] && imageDiskList[i]->ffdd &&
            imageDiskList[i]->drvnum == (unsigned int)d) {
            bool ok = saveDiskImage(imageDiskList[i], path.c_str());
            SetStatus(ok ? "Saved image: exports\\" + name
                         : "Save image failed: " + name);
            return;
        }
    }
    if (dos_kernel_disabled) {
        SetStatus("Guest OS running: save image refused");
        return;
    }
    uint32_t freeMB = 250;
    int timeout = 4;
    if (control) {
        if (Section_prop *sec = dynamic_cast<Section_prop *>(
                control->GetSection("dosbox"))) {
            freeMB = (uint32_t)sec->Get_int("convert fat free space");
            timeout = sec->Get_int("convert fat timeout");
        }
    }
    Log("save image: %c: -> \"%s\" freeMB=%u timeout=%d",
        c.drive, path.c_str(), (unsigned)freeMB, timeout);
    imageDisk *imagedrv = new imageDisk(Drives[d], (unsigned int)d,
                                        freeMB, timeout);
    bool ok = saveDiskImage(imagedrv, path.c_str());
    delete imagedrv;
    if (ok) {
        char buf[320];
        _snprintf(buf, sizeof(buf), "Saved %c: to exports\\%s "
                  "(%lld KB)", c.drive, name.c_str(),
                  (long long)(FileSize(path) / 1024));
        SetStatus(buf);
    } else {
        SetStatus("Save image failed: " + name +
                  " (see guest screen / debug output)");
    }
}

/* patch42: drive/IDE information text for the UI panel.
 * kind/drive as in host_disk.h.  Emulator thread only. */
void ExecuteInfoQuery(const DiskCommand &c) {
    std::string out;
    char buf[512];
    if (c.action == 8) {
        /* patch71: keep info_text set by a preceding menu
         * action (state info / about / lists). */
        std::lock_guard<std::mutex> lock(info_mutex);
        info_generation++;
        return;
    } else if (c.action == 7) {
        std::vector<char> lb(262144);
        int n = Host_LogCopyText(&lb[0], (int)lb.size());
        out.assign(&lb[0], n > 0 ? (size_t)n : 0);
        if (out.empty()) out = "(log empty; enable INT 21h / file I/O logging)\n";
    } else if (c.action == 4) {
        /* patch54: mixer volumes (upstream ShowMixerInfo;
         * mixerinfo() is the same text the MIXER command
         * prints). */
        out = mixerinfo();
        if (MENU_get_mute()) out += "(muted)\n";
        if (MENU_get_swapstereo()) out += "(stereo swapped)\n";
    } else if (c.action == 5) {
        /* patch54: Sound Blaster configuration (upstream
         * ShowSBInfo, same GetSB* helpers). */
        out = "Sound Blaster type: " + GetSBtype() +
              "\nSound Blaster base: " + GetSBbase() +
              "\nSound Blaster IRQ: " + GetSBirq() +
              "\nSound Blaster Low DMA: " + GetSBldma() +
              "\nSound Blaster High DMA: " + GetSBhdma() + "\n";
    } else if (c.action == 6) {
        /* patch54: MIDI/OPL device (upstream ShowMidiDevice,
         * minus the sffile ROM/SoundFont path: gui/midi.cpp is
         * excluded and MIDI output is a host stub, so the
         * handler is normally "none"). */
        std::string name = !midi.handler || !midi.handler->GetName()
                               ? "-" : midi.handler->GetName();
        if (name == "mt32") name = "MT32";
        else if (name == "fluidsynth") name = "FluidSynth";
        else if (!name.empty() && name != "-")
            name[0] = (char)std::toupper((unsigned char)name[0]);
        out = std::string("MIDI available: ") +
              (midi.available ? "Yes" : "No") +
              "\nMIDI device: " + name +
              "\nOPL mode: " + getoplmode() +
              "\nOPL emulation: " + getoplemu() + "\n";
    } else if (c.action == 1) {
        /* BIOS drive numbers (upstream ShowDriveNumber). */
        for (int i = 0; i < MAX_DISK_IMAGES; i++) {
            if (imageDiskList[i]) {
                if (i < 2) {
                    int swaps = 0;
                    if (swapInDisksSpecificDrive == i)
                        for (int si = 0; si < MAX_SWAPPABLE_DISKS; si++)
                            if (diskSwap[si]) swaps++;
                    if (!swaps) swaps = 1;
                    _snprintf(buf, sizeof(buf),
                              "%d - Swap position: %d/%d - %s\n",
                              i, swaps == 1 ? 1 : (int)swapPosition + 1,
                              swaps,
                              BaseName(imageDiskList[i]->diskname)
                                  .c_str());
                } else {
                    std::string ide = GetIDEPosition(
                        (unsigned char)i);
                    _snprintf(buf, sizeof(buf),
                              "%d - IDE controller: %s - %s\n", i,
                              ide.empty() ? "NA" : ide.c_str(),
                              BaseName(imageDiskList[i]->diskname)
                                  .c_str());
                }
            } else {
                _snprintf(buf, sizeof(buf), "%d - Not yet mounted\n", i);
            }
            out += buf;
        }
    } else if (c.action == 2) {
        out = GetIDEInfo(); /* upstream ShowIDEInfo text */
        if (out.empty()) out = "(no IDE devices)\n";
    } else if (c.action == 3) {
        /* One drive (upstream drive information dialog, minus
         * the volume-label lookup). */
        int d = c.drive - 'A';
        if (d < 0 || d >= DOS_DRIVES || !Drives[d]) {
            _snprintf(buf, sizeof(buf), "%c: not mounted\n",
                      c.drive ? c.drive : '?');
            out = buf;
        } else {
            std::string info = Drives[d]->GetInfo();
            std::size_t sp = info.find(' ');
            _snprintf(buf, sizeof(buf),
                      "Drive root: %c:\\\nDrive type: %s\n"
                      "Mounted as: %s\nRead only : %s\n"
                      "Swap slot : %s\n",
                      'A' + d,
                      sp == std::string::npos
                          ? info.c_str()
                          : info.substr(0, sp).c_str(),
                      sp == std::string::npos
                          ? "-"
                          : info.substr(sp + 1).c_str(),
                      Drives[d]->readonly ? "Yes" : "No",
                      DriveManager::GetDisksSize(d) > 0
                          ? DriveManager::GetDrivePosition(d)
                          : "-");
            out = buf;
        }
    } else {
        /* All mounted drives. */
        for (int d = 0; d < DOS_DRIVES; d++) {
            if (!Drives[d]) continue;
            _snprintf(buf, sizeof(buf), "%c: %s%s\n", 'A' + d,
                      Drives[d]->GetInfo(),
                      SwapPositionText(d).c_str());
            out += buf;
        }
        if (out.empty()) out = "(no drives mounted)\n";
    }
    {
        std::lock_guard<std::mutex> lock(info_mutex);
        info_text = out;
        info_generation++;
    }
    Log("info query kind=%d: %u bytes", c.action,
        (unsigned)out.size());
}

void ExecuteUnmount(const DiskCommand &c) {
    if (dos_kernel_disabled) {
        SetStatus("Guest OS running: unmount refused");
        return;
    }
    UnmountLetter(c.drive);
    std::string msg = "Unmounted ";
    msg += (char)c.drive;
    msg += ":";
    SetStatus(msg);
}

/* patch32 pause flag (UI thread writes, emulator reads). */
volatile int g_paused = 0;

/* patch63: quick launch (yu request; upstream メイン >
 * クイック起動... / MenuBrowseProgramFile).  The UI copied the
 * picked file into the container first (exe/com/bat into
 * LocalFolder\quick\<name>\, everything else into disks\);
 * c.path is that container path, c.action is the mode chosen
 * in the confirmation panel: 0 = mount only, 1 = primary
 * action (run program / mount archive + DIR / mount CD +
 * SETUP / boot image).
 *
 * Program run mirrors upstream MenuBrowseProgramFile: refuse
 * while a guest OS runs (dos_kernel_disabled, upstream
 * QuickLaunch returns) or another program is in front (PSP
 * name not COMMAND/4DOS), mount the program folder on the
 * first free drive (C:..Y:, then A:/B:; upstream falls back
 * to replacing C: after a prompt -- here that would silently
 * drop the Win95 HDD / c\ folder mount, so no free drive is
 * a refusal instead), switch to it, and DOS_Shell::Execute
 * the file (8.3 name via DOS_GetSFNPath when needed, .bat
 * via RunInternal with echo off).  Execute blocks this
 * thread until the program exits, like upstream's menu
 * handler; input still drains through GFX_Events in the tick
 * loop, and the disk queue was swapped out before dispatch,
 * so nested commands queue normally (a nested quick launch
 * is refused by the PSP check).  After exit the drive stays
 * mounted (upstream asks with a message box; there is no
 * such dialog here) -- unmount from the drive menu.
 *
 * Archive run mounts (physfs) and shows DIR; picking an exe
 * inside the archive is not implemented.  CD run mounts at
 * D: when free/replaceable (else first free CD letter) and
 * runs SETUP/INSTALL if present, else DIR; while a guest OS
 * runs only the CD swap happens (upstream rule) and the
 * status says so.  Image primary is BOOT (ExecuteBoot),
 * mount-only is ExecuteMount. */
int QuickFreeDrive(void) {
    for (int d = 2; d <= 24; d++) /* C:..Y: (Z: is internal) */
        if (!Drives[d]) return 'A' + d;
    for (int d = 0; d < 2; d++)
        if (!Drives[d]) return 'A' + d;
    return 0;
}

bool QuickGuestBusy(void) {
    /* Upstream MenuBrowseProgramFile PSP check. */
    DOS_MCB mcb(dos.psp() - 1);
    std::string psp_name = mcb.GetFileName();
    return !psp_name.empty() && psp_name != "COMMAND" &&
           psp_name != "4DOS";
}

void QuickShellCommand(const char *line) {
    DOS_Shell shell;
    char buf[128];
    _snprintf(buf, sizeof(buf), "%s", line);
    shell.DoCommand(buf);
    shell.ShowPrompt();
}

void ExecuteQuickLaunch(const DiskCommand &c) {
    DisableImageLocking();
    const std::string name = BaseName(c.path);
    const std::string ext = Extension(c.path);
    const bool run = c.action == 1;
    Log("ExecuteQuickLaunch: path=\"%s\" ext=%s run=%d "
        "dos_kernel_disabled=%d",
        c.path.c_str(), ext.c_str(), run ? 1 : 0,
        dos_kernel_disabled ? 1 : 0);
    if (FileSize(c.path) < 0) {
        SetStatus("Quick launch failed (file not openable): " +
                  name);
        return;
    }
    if (g_paused) {
        SetStatus("Quick launch refused while paused: " + name);
        return;
    }
    const bool program = ext == ".exe" || ext == ".com" ||
                         ext == ".bat";
    const bool archive = ext == ".zip" || ext == ".7z";
    if (!program && !archive) {
        /* Disk/CD image: primary = boot (CD cannot boot, so
         * CD primary mounts and runs SETUP below). */
        if (Classify(c.path) != ImgCd) {
            DiskCommand m = c;
            m.drive = 0; /* auto */
            if (run) ExecuteBoot(m);
            else ExecuteMount(m);
            return;
        }
        int drive = (!Drives[3] || IsIsoDrive(3))
                        ? 'D' : AutoDrive(ImgCd);
        if (!drive) {
            SetStatus("No free drive letter for " + name);
            return;
        }
        if (!MountAt(c.path, drive, ImgCd)) {
            SetStatus("Mount failed: " + name +
                      " (see guest screen / debug output)");
            return;
        }
        char buf[320];
        if (!run || dos_kernel_disabled) {
            _snprintf(buf, sizeof(buf), "Mounted %c: %s%s",
                      drive, name.c_str(),
                      run ? " (guest OS running: SETUP not run)"
                          : "");
            SetStatus(buf);
            return;
        }
        if (QuickGuestBusy()) {
            _snprintf(buf, sizeof(buf),
                      "Mounted %c: %s (program running: "
                      "SETUP not run)", drive, name.c_str());
            SetStatus(buf);
            return;
        }
        DOS_SetDefaultDrive((uint8_t)(drive - 'A'));
        static const char *kSetup[] = {
            "SETUP.EXE", "SETUP.COM", "SETUP.BAT",
            "INSTALL.EXE", "INSTALL.COM", "INSTALL.BAT" };
        const char *setup = NULL;
        for (size_t i = 0; i < sizeof(kSetup) / sizeof(kSetup[0]);
             i++) {
            char search[64];
            _snprintf(search, sizeof(search), "%c:\\%s",
                      drive, kSetup[i]);
            if (DOS_FindFirst(search, 0x3f)) {
                setup = kSetup[i];
                break;
            }
        }
        _snprintf(buf, sizeof(buf), "Mounted %c: %s; %s",
                  drive, name.c_str(),
                  setup ? "running SETUP" : "no SETUP, DIR");
        SetStatus(buf);
        QuickShellCommand(setup ? setup : "DIR");
        return;
    }
    if (dos_kernel_disabled) {
        SetStatus("Guest OS running: quick launch refused "
                  "(only CD images can be swapped)");
        return;
    }
    if (archive) {
        int drive = QuickFreeDrive();
        if (!drive) {
            SetStatus("No free drive letter for " + name);
            return;
        }
        DiskCommand m = c;
        m.drive = drive;
        ExecuteMountArchive(m);
        if (!Drives[drive - 'A']) return; /* status already set */
        if (!run) return;
        if (QuickGuestBusy()) {
            char buf[320];
            _snprintf(buf, sizeof(buf),
                      "Mounted %c: %s (program running: "
                      "DIR not shown)", drive, name.c_str());
            SetStatus(buf);
            return;
        }
        DOS_SetDefaultDrive((uint8_t)(drive - 'A'));
        QuickShellCommand("DIR");
        return;
    }
    /* exe/com/bat */
    if (run && QuickGuestBusy()) {
        SetStatus("Quick launch refused: another program is "
                  "running (return to the DOS prompt first)");
        return;
    }
    std::size_t slash = c.path.find_last_of("\\/");
    if (slash == std::string::npos) {
        SetStatus("Quick launch failed (no folder): " + name);
        return;
    }
    std::string folder = c.path.substr(0, slash);
    int drive = QuickFreeDrive();
    if (!drive) {
        SetStatus("No free drive letter for " + name);
        return;
    }
    clearline = true; /* upstream: redraw prompt line after */
    std::string cmd(1, (char)drive);
    cmd += " \"";
    cmd += folder;
    cmd += "\" -Q -U"; /* quiet, unmount occupant first */
    Log("runMount(\"%s\") [quick launch]", cmd.c_str());
    full_arguments.clear();
    runMount(cmd.c_str());
    if (!Drives[drive - 'A']) {
        SetStatus("Quick launch mount failed: " + name +
                  " (see guest screen / debug output)");
        return;
    }
    DOS_SetDefaultDrive((uint8_t)(drive - 'A'));
    char buf[320];
    if (!run) {
        _snprintf(buf, sizeof(buf), "Mounted %c: %s (folder)",
                  drive, name.c_str());
        SetStatus(buf);
        return;
    }
    /* 8.3 name for the shell, upstream MenuBrowseProgramFile. */
    char name1[300], name2[300], name3[300];
    _snprintf(name1, sizeof(name1), "%s", name.c_str());
    if (filename_not_8x3(name1)) {
        bool olduselfn = uselfn;
        uselfn = true;
        _snprintf(name3, sizeof(name3), "\"%s\"", name.c_str());
        if (DOS_GetSFNPath(name3, name2, false)) {
            char *sep = std::strrchr(name2, '\\');
            _snprintf(name1, sizeof(name1), "%s",
                      sep ? sep + 1 : name2);
        }
        uselfn = olduselfn;
    }
    std::string msg = "\r\nLaunching " + name + "...\r\n";
    uint16_t n = (uint16_t)msg.size();
    DOS_WriteFile(STDERR, (const uint8_t *)msg.c_str(), &n);
    _snprintf(buf, sizeof(buf), "Launching %s on %c:",
              name.c_str(), drive);
    SetStatus(buf);
    {
        DOS_Shell shell;
        shell.Execute(name1, " ");
        if (ext == ".bat") {
            bool echo = shell.echo;
            shell.echo = false;
            shell.RunInternal();
            shell.echo = echo;
        } else {
            n = 2;
            DOS_WriteFile(STDOUT, (const uint8_t *)"\r\n", &n);
        }
        shell.ShowPrompt();
    }
    _snprintf(buf, sizeof(buf),
              "Finished %s (%c: still mounted)", name.c_str(),
              drive);
    SetStatus(buf);
}

/* patch32/33 menu actions on the emulator thread.  CPU_CycleIncrease/
 * Decrease are the mapper handlers in src/cpu/cpu.cpp (non-static,
 * no header declaration upstream).
 *
 * patch33 reset actions replicate upstream ResetSystem/RebootGuest
 * (gui/sdlmain.cpp): set the boot flag and throw the int signal
 * DOSBOX_RunMachine's caller (host_main.cpp fresh_boot loop, like
 * upstream main()) catches to shut the DOS kernel down and reboot.
 * Throwing from here is safe: we run inside GFX_Events on the
 * emulator thread, the same place upstream mapper handlers throw
 * from.  Any commands queued after the reset in the same drain
 * batch are discarded with the pending deque. */
/* Emulator thread only: snapshot the CPU menu check state.
 * core/cputype come from the [cpu] section (what the menu set);
 * the actual decoder can differ for prefetch types, mirroring
 * upstream menu_update_core is out of scope -- the section value
 * is what a later config save would persist. */
void UpdateCpuState(void) {
    std::string core = "normal", cputype = "auto";
    if (control) {
        if (Section_prop *sec = dynamic_cast<Section_prop *>(
                control->GetSection("cpu"))) {
            const char *v = sec->Get_string("core");
            if (v && *v) core = v;
            v = sec->Get_string("cputype");
            if (v && *v) cputype = v;
        }
    }
    const char *autocycle = CPU_CycleAutoAdjust ? "max"
        : (CPU_AutoDetermineMode & CPU_AUTODETERMINE_CYCLES)
              ? "auto" : "off";
    char buf[256];
    _snprintf(buf, sizeof(buf),
              "core=%s;cputype=%s;turbo=%d;speed=%u;"
              "autocycle=%s;cyclemax=%ld",
              core.c_str(), cputype.c_str(),
              ticksLocked ? 1 : 0, (unsigned)emulator_speed,
              autocycle, (long)CPU_CycleMax);
    std::lock_guard<std::mutex> lock(cpu_state_mutex);
    cpu_state = buf;
    cpu_state_generation++;
}

/* patch39: serialize the video-menu-relevant config values.
 * Emulator thread only (reads control sections + vga globals).
 * Missing sections/properties yield defaults, never a crash:
 * [sdl] is registered by host_main.cpp, the rest by
 * DOSBOX_SetupConfigSections. */
std::string VideoCfgString(const char *section, const char *name,
                           const char *fallback) {
    if (control) {
        if (Section_prop *sec = dynamic_cast<Section_prop *>(
                control->GetSection(section))) {
            const char *v = sec->Get_string(name);
            if (v) return v;
        }
    }
    return fallback;
}
int VideoCfgInt(const char *section, const char *name, int fallback) {
    if (control) {
        if (Section_prop *sec = dynamic_cast<Section_prop *>(
                control->GetSection(section)))
            return (int)sec->Get_int(name);
    }
    return fallback;
}
bool VideoCfgBool(const char *section, const char *name, bool fallback) {
    if (control) {
        if (Section_prop *sec = dynamic_cast<Section_prop *>(
                control->GetSection(section)))
            return sec->Get_bool(name);
    }
    return fallback;
}

/* patch66: normalized PC-98 PIT master rate for the menu
 * check (upstream update_pc98_clock_pit_menu): config 0=auto
 * shows as 5, >6 is halved, <5 shows as 4, else 5. */
int Pc98PitRate(void) {
    int rate = VideoCfgInt("pc98", "pc-98 timer master frequency", 0);
    if (rate > 6) rate /= 2;
    if (rate == 0) return 5;
    return rate < 5 ? 4 : 5;
}

/* Write one [pc98] value (config-save persistence); [pc98] has
 * no onpropchange (Null_Init), so the live effect is applied
 * by the caller via the globals, as upstream.  Emulator
 * thread only. */
void Pc98CfgSet(const char *name, const std::string &value) {
    if (control) {
        if (Section *sec = control->GetSection("pc98"))
            sec->HandleInputline(std::string(name) + "=" + value);
    }
}

void UpdateVideoState(void) {
    std::string aspect = VideoCfgString("render", "aspect", "false");
    int aspect_on = (aspect == "true" || aspect == "1" ||
                     aspect == "yes" || aspect == "nearest" ||
                     aspect == "bilinear") ? 1 : 0;
    /* [render] scaler is a Prop_multival: type + force sub-values
     * (upstream RENDER_GetScaler reads the same way). */
    std::string scaler = "normal2x";
    int scaler_force = 0;
    if (control) {
        if (Section_prop *sec = dynamic_cast<Section_prop *>(
                control->GetSection("render"))) {
            if (Prop_multival *prop = sec->Get_multival("scaler")) {
                const char *t =
                    prop->GetSection()->Get_string("type");
                if (t && *t) scaler = t;
                const char *f =
                    prop->GetSection()->Get_string("force");
                scaler_force = (f && std::string(f) == "forced")
                                   ? 1 : 0;
            }
        }
    }
    /* Overscan border color: attribute controller overscan index
     * into the DAC (upstream sdlmain.cpp does the same lookup).
     * DAC entries are 6-bit, hence <<2. */
    unsigned int oc = vga.attr.overscan_color;
    unsigned int orr = 0, og = 0, ob = 0;
    if (oc < 256) {
        orr = (unsigned int)vga.dac.rgb[oc].red << 2;
        og  = (unsigned int)vga.dac.rgb[oc].green << 2;
        ob  = (unsigned int)vga.dac.rgb[oc].blue << 2;
    }
    std::string title = VideoCfgString("sdl", "titlebar", "");
    for (std::size_t i = 0; i < title.size(); i++)
        if (title[i] == ';' || title[i] == '\n' || title[i] == '\r')
            title[i] = ' ';
    char buf[1536];
    _snprintf(buf, sizeof(buf),
              "aspect=%d;aspect_ratio=%s;frameskip=%d;char9=%d;"
              "doublescan=%d;modeswitch=%d;overscan=%d;"
              "vsyncmode=%s;preventcapture=%s;machine=%s;"
              "vmemsize=%d;output=%s;scaler=%s;scalerforce=%d;"
              "showdetails=%d;showmenu=%d;transparency=%d;"
              "overscancolor=%02X%02X%02X;titlebar=%s;"
              /* patch66 PC-98 options: live globals (upstream
               * menu checks read globals, not config; PIT rate
               * normalized like update_pc98_clock_pit_menu). */
              "pc98active=%d;pc98uskb=%d;pc98scanline=%d;"
              "pc984parts=%d;pc985mhzgdc=%d;pc98pit=%d;"
              "pc98egc=%d;pc98grcg=%d;pc98analog=%d;"
              "pc98analog256=%d;pc98188=%d",
              aspect_on,
              VideoCfgString("render", "aspect_ratio", "0:0").c_str(),
              VideoCfgInt("render", "frameskip", 0),
              VideoCfgBool("render", "char9", true) ? 1 : 0,
              VideoCfgBool("render", "doublescan", true) ? 1 : 0,
              VideoCfgBool("render", "modeswitch", false) ? 1 : 0,
              VideoCfgInt("sdl", "overscan", 0),
              VideoCfgString("vsync", "vsyncmode", "off").c_str(),
              VideoCfgString("video", "prevent capture", "").c_str(),
              VideoCfgString("dosbox", "machine", "svga_s3").c_str(),
              VideoCfgInt("video", "vmemsize", -1),
              VideoCfgString("sdl", "output", "default").c_str(),
              scaler.c_str(), scaler_force,
              VideoCfgBool("sdl", "showdetails", false) ? 1 : 0,
              VideoCfgBool("sdl", "showmenu", true) ? 1 : 0,
              VideoCfgInt("sdl", "transparency", 0),
              orr, og, ob, title.c_str(),
              IS_PC98_ARCH ? 1 : 0,
              pc98_force_ibm_layout ? 1 : 0,
              pc98_allow_scanline_effect ? 1 : 0,
              pc98_allow_4_display_partitions ? 1 : 0,
              gdc_5mhz_mode ? 1 : 0,
              Pc98PitRate(),
              enable_pc98_egc ? 1 : 0,
              enable_pc98_grcg ? 1 : 0,
              enable_pc98_16color ? 1 : 0,
              enable_pc98_256color ? 1 : 0,
              enable_pc98_188usermod ? 1 : 0);
    std::lock_guard<std::mutex> lock(video_state_mutex);
    video_state = buf;
    video_state_generation++;
}

/* patch41: serialize DOS-menu check state.  Emulator thread
 * only.  Live globals for ver/lfn/toggles (upstream menu reads
 * dos.version/enablelfn/...), config values for ems/xms/umb. */
void UpdateDosState(void) {
    char buf[768];
    _snprintf(buf, sizeof(buf),
              "vermaj=%d;vermin=%d;lfn=%d;uselfn=%d;ems=%s;"
              "xms=%d;umb=%d;mouseint33=%d;mouseyrev=%d;"
              "hddrate=%d;floppyrate=%d;a20=%d;quickreboot=%d;"
              "synctime=%d;shellcmd=%d;winautorun=%d;"
              "starttranspath=%d;startwait=%d;startquiet=%d;"
              "dosv=%s;dosvactive=%s",
              (int)dos.version.major, (int)dos.version.minor,
              enablelfn, uselfn ? 1 : 0,
              VideoCfgString("dos", "ems", "true").c_str(),
              VideoCfgBool("dos", "xms", true) ? 1 : 0,
              VideoCfgBool("dos", "umb", true) ? 1 : 0,
              Mouse_Drv ? 1 : 0, Mouse_Vertical ? 1 : 0,
              disk_data_rate, floppy_data_rate,
              MEM_A20_Enabled() ? 1 : 0,
              use_quick_reboot ? 1 : 0,
              sync_time ? 1 : 0,
              enable_config_as_shell_commands ? 1 : 0,
              winautorun ? 1 : 0,
              starttranspath ? 1 : 0,
              startwait ? 1 : 0,
              startquiet ? 1 : 0,
              /* patch49: configured [dosv] dosv (menu check;
               * may differ from active until app restart) and
               * the mode actually running (dos.set_*dosv_enabled,
               * set once in DOSBOX_RealInit; VGA-only). */
              VideoCfgString("dosv", "dosv", "off").c_str(),
              dos.set_jdosv_enabled ? "jp"
              : dos.set_kdosv_enabled ? "ko"
              : dos.set_pdosv_enabled ? "chs"
              : dos.set_tdosv_enabled ? "cht" : "off");
    std::lock_guard<std::mutex> lock(dos_state_mutex);
    dos_state = buf;
    dos_state_generation++;
}

/* Write one [dos] value (for config save persistence); the live
 * effect is applied by the caller via the globals, since [dos]
 * has no onpropchange.  Emulator thread only. */
void DosCfgSet(const char *name, const std::string &value) {
    if (control) {
        if (Section *sec = control->GetSection("dos"))
            sec->HandleInputline(std::string(name) + "=" + value);
    }
}

/* patch39: upstream clear_screen() (menu_callback.cpp), minus the
 * PC-98/DOSV branches (excluded components) and show_prompt()
 * (clearline makes the shell drop its input line; the prompt is
 * redrawn on the next keypress, as upstream without COMMAND). */
bool HostClearScreen(void) {
    if (!CurMode) return false;
    if (CurMode->mode > 7 && CurMode->mode != 0x0019 &&
        CurMode->mode != 0x0043 && CurMode->mode != 0x0054 &&
        CurMode->mode != 0x0055 && CurMode->mode != 0x0064)
        return false; /* graphics mode: upstream refuses too */
    if (CurMode->type == M_TEXT || dos_kernel_disabled) {
        /* BIOS data area: NB_ROWS is rows-1, NB_COLS is columns. */
        const uint8_t rows = IS_EGAVGA_ARCH
            ? real_readb(0x40, 0x84) : (uint8_t)24;
        const uint16_t cols = real_readw(0x40, 0x4A);
        INT10_ScrollWindow(0, 0, rows,
                           (uint8_t)(cols > 0 ? cols - 1 : 79),
                           (int8_t)-((int)rows + 1), 0x7, 0xff);
        INT10_SetCursorPos(0, 0, 0);
    } else {
        uint16_t oldax = reg_ax;
        reg_ax = CurMode->mode;
        CALLBACK_RunRealInt(0x10);
        reg_ax = oldax;
    }
    clearline = true;
    return true;
}

/* patch54: apply the [sdl] clip_* config values to the
 * frontend globals once (upstream reads them in SDL_Init,
 * sdlmain.cpp).  Menu actions afterwards change the globals
 * and write the config back, so this must not run again or
 * it would undo menu choices that were not saved yet.
 * Emulator thread only. */
void ApplyClipConfigOnce(void) {
    if (clip_config_applied) return;
    clip_config_applied = true;
    std::string button = VideoCfgString("sdl", "clip_mouse_button",
                                        "right");
    if (button == "middle") mbutton = 2;
    else if (button == "right") mbutton = 3;
    else if (button == "arrows") mbutton = 4;
    else mbutton = 0;
    /* modifier must point at stable storage: clipboard.cpp
     * strcmp()s it in isModifierApplied().  Keep our own copy
     * (upstream points into the config property). */
    static std::string clip_modifier;
    clip_modifier = VideoCfgString("sdl", "clip_key_modifier",
                                   "shift");
    modifier = clip_modifier.c_str();
    std::string pastebios = VideoCfgString("sdl", "clip_paste_bios",
                                           "default");
    if (pastebios == "true" || pastebios == "1")
        clipboard_biospaste = true;
    else if (pastebios == "false" || pastebios == "0")
        clipboard_biospaste = false;
    /* "default" keeps the upstream initial value (true). */
    paste_speed = VideoCfgInt("sdl", "clip_paste_speed", 30);
    Log("clip config: mbutton=%d modifier=%s biospaste=%d "
        "paste_speed=%d", mbutton, modifier,
        clipboard_biospaste ? 1 : 0, paste_speed);
}

/* patch54: serialize sound/clipboard menu check state.
 * Emulator thread only.  Volume percentages are parsed from
 * mixerinfo() (MASTER/RECORD lines) because the mixer struct
 * is private to mixer.cpp. */
void UpdateSoundClipState(void) {
    ApplyClipConfigOnce();
    int vol = -1, recvol = -1;
    std::string info = mixerinfo();
    std::size_t pos = 0;
    while (pos < info.size()) {
        std::size_t eol = info.find('\n', pos);
        std::string line = info.substr(
            pos, eol == std::string::npos ? std::string::npos
                                          : eol - pos);
        int left = -1, right = -1;
        if (std::sscanf(line.c_str(), "%*s %d:%d", &left, &right) == 2) {
            if (line.compare(0, 6, "MASTER") == 0) vol = left;
            else if (line.compare(0, 6, "RECORD") == 0) recvol = left;
        }
        if (eol == std::string::npos) break;
        pos = eol + 1;
    }
    char buf[320];
    _snprintf(buf, sizeof(buf),
              "vol=%d;recvol=%d;mute=%d;swap=%d;quickedit=%d;"
              "mbutton=%d;clipdevice=%d;clipdosapi=%d;clipbios=%d;"
              "hostkey=%u;pasting=%d",
              vol, recvol,
              MENU_get_mute() ? 1 : 0,
              MENU_get_swapstereo() ? 1 : 0,
              direct_mouse_clipboard ? 1 : 0,
              mbutton, dos_clipboard_device_access,
              clipboard_dosapi ? 1 : 0,
              clipboard_biospaste ? 1 : 0,
              hostkeyalt,
              strPasteBuffer.empty() ? 0 : 1);
    std::lock_guard<std::mutex> lock(soundclip_state_mutex);
    soundclip_state = buf;
    soundclip_state_generation++;
}

void ExecuteMenuAction(const DiskCommand &c) {
    switch (c.action) {
    case 1: CPU_CycleIncrease(true); break;
    case 2: CPU_CycleDecrease(true); break;
    case 3: {
        /* Emulate-CPU-speed presets: set fixed cycles like the
         * upstream cpu_speed_emulate_menu_callback. */
        if (c.drive > 0) CPU_CycleMax = c.drive;
        break;
    }
    case 4: /* 仮想マシンのリセット = ResetSystem */
        g_paused = 0; /* upstream unpauses first */
        bootvm = true;
        SetStatus("Resetting virtual machine");
        throw int(3);
    case 5: /* ゲスト・システムのリセット = RebootGuest */
        g_paused = 0;
        if (!dos_kernel_disabled) {
            if (CurMode && CurMode->type == M_TEXT) {
                /* Integrated DOS at a text prompt: clear screen and
                 * reboot just the DOS kernel (int 6). */
                char msg[] = "\033[2J";
                uint16_t n = (uint16_t)std::strlen(msg);
                DOS_WriteFile(STDERR, (uint8_t *)msg, &n);
                SetStatus("Rebooting guest system");
                throw int(6);
            }
            /* Graphics mode (e.g. Windows 3.1): fast machine reboot. */
            bootfast = true;
            SetStatus("Rebooting guest system");
            throw int(3);
        }
        /* Guest OS running: reboot it from its boot drive. */
        bootguest = true;
        SetStatus("Rebooting guest system");
        throw int(3);
    case 6: /* APM電源ボタン = GEN_PowerButton */
        GEN_PowerButton(true);
        SetStatus("APM power button");
        break;
    case 7: /* ターボ = DOSBOX_UnlockSpeed2 (toggle) */
        DOSBOX_UnlockSpeed2(true);
        SetStatus(ticksLocked ? "Turbo (Fast Forward) ON"
                              : "Turbo (Fast Forward) OFF");
        break;
    case 8: /* 通常の速度 = DOSBOX_NormalSpeed */
        DOSBOX_NormalSpeed(true);
        SetStatus("Emulation speed: normal (100%)");
        break;
    case 9: /* スピード:増 = DOSBOX_SpeedUp (+5%) */
        DOSBOX_SpeedUp(true);
        {
            char buf[64];
            _snprintf(buf, sizeof(buf), "Emulation speed: %u%%",
                      (unsigned)emulator_speed);
            SetStatus(buf);
        }
        break;
    case 10: /* スピード:減 = DOSBOX_SlowDown (-5%) */
        DOSBOX_SlowDown(true);
        {
            char buf[64];
            _snprintf(buf, sizeof(buf), "Emulation speed: %u%%",
                      (unsigned)emulator_speed);
            SetStatus(buf);
        }
        break;
    case 11: {
        /* 自動サイクル = upstream CPU_ToggleAutoCycles
         * (src/cpu/cpu.cpp, static): max -> fixed -> auto. */
        if (Section *sec = control ? control->GetSection("cpu")
                                   : NULL) {
            std::string tmp("cycles=");
            if (CPU_CycleAutoAdjust) {
                char num[32];
                _snprintf(num, sizeof(num), "fixed %ld",
                          (long)CPU_CyclesSet);
                tmp += num;
            } else if (CPU_AutoDetermineMode &
                       CPU_AUTODETERMINE_CYCLES) {
                tmp += "max";
            } else {
                tmp += "auto";
            }
            sec->HandleInputline(tmp);
            SetStatus("CPU " + tmp);
        }
        break;
    }
    case 12: /* スクリーンを消去 = upstream clear_screen */
        SetStatus(HostClearScreen() ? "Screen cleared"
                                    : "Clear screen: text mode only");
        break;
    case 13: /* 強調: 背景色 / 14: テキスト点滅 (INT 10h AX=1003) */
    case 14: {
        if (IS_PC98_ARCH || machine == MCH_CGA ||
            machine == MCH_OLIVETTI || machine == MCH_3270PC ||
            !CurMode ||
            (CurMode->mode > 7 && CurMode->mode != 0x0019 &&
             CurMode->mode != 0x0043 && CurMode->mode != 0x0054 &&
             CurMode->mode != 0x0055 && CurMode->mode != 0x0064)) {
            /* Upstream shows a warning dialog here. */
            SetStatus("High intensity: not available in this mode");
            break;
        }
        uint16_t oldax = reg_ax, oldbx = reg_bx;
        reg_bl = (c.action == 13) ? 0 : 1;
        reg_bh = 0;
        reg_ax = 0x1003;
        CALLBACK_RunRealInt(0x10);
        reg_ax = oldax;
        reg_bx = oldbx;
        SetStatus(c.action == 13 ? "Intensity: background color"
                                 : "Intensity: blinking");
        break;
    }
    case 15: {
        /* テキスト・モード行数 = upstream setlines() table.
         * arg: 0=80x25 1=80x43 2=80x50 3=80x60 4=132x25
         *      5=132x43 6=132x50 7=132x60.  Refused in graphics
         * modes exactly like lines_menu_callback. */
        static const uint16_t kModeAx[8] = {
            0x0003, 0x0019, 0x0003, 0x0043,
            0x0055, 0x0054, 0x0055, 0x0064 };
        if (c.drive < 0 || c.drive > 7 || IS_PC98_ARCH || !CurMode ||
            (CurMode->mode > 7 && CurMode->mode != 0x0019 &&
             CurMode->mode != 0x0043 && CurMode->mode != 0x0054 &&
             CurMode->mode != 0x0055 && CurMode->mode != 0x0064)) {
            SetStatus("Text mode lines: text mode only");
            break;
        }
        HostClearScreen();
        uint16_t oldax = reg_ax, oldbx = reg_bx, oldcx = reg_cx;
        if (c.drive == 2) { /* 80x50: 8x8 font select first */
            reg_ax = 0x1202; reg_bl = 0x30;
            CALLBACK_RunRealInt(0x10);
        }
        reg_ax = kModeAx[c.drive];
        CALLBACK_RunRealInt(0x10);
        if (c.drive == 2 || c.drive == 6) {
            reg_ax = 0x1112; /* load 8x8 font */
            CALLBACK_RunRealInt(0x10);
            reg_ax = 0x0100; reg_cx = 0x0808; /* cursor shape */
            CALLBACK_RunRealInt(0x10);
        }
        reg_ax = oldax; reg_bx = oldbx; reg_cx = oldcx;
        clearline = true;
        SetStatus("Text mode lines changed");
        break;
    }
    case 16: {
        /* 垂直同期 = upstream vsync menu callback: write
         * [vsync] vsyncmode and apply live via
         * VGA_VsyncUpdateMode (change_output(9) upstream only
         * reopens the SDL output; our frontend is fixed). */
        static const char *kVsyncNames[4] = {
            "off", "on", "force", "host" };
        int idx = c.drive < 0 ? 0 : c.drive > 3 ? 3 : c.drive;
        if (control) {
            if (Section *sec = control->GetSection("vsync"))
                sec->HandleInputline(
                    std::string("vsyncmode=") + kVsyncNames[idx]);
        }
        VGA_VsyncUpdateMode(VGA_Vsync_Decode(kVsyncNames[idx]));
        SetStatus(std::string("Vsync: ") + kVsyncNames[idx]);
        break;
    }
    case 17: {
        /* リフレッシュレート = upstream SetRefreshRate dialog:
         * vga_force_refresh_rate, 0/negative unlocks.  arg is
         * Hz*100 so 59.94 fits an int. */
        vga_force_refresh_rate =
            c.drive > 0 ? c.drive / 100.0 : -1;
        char buf[80];
        if (vga_force_refresh_rate > 0)
            _snprintf(buf, sizeof(buf),
                      "Video refresh rate locked to %.2f fps",
                      vga_force_refresh_rate);
        else
            _snprintf(buf, sizeof(buf),
                      "Video refresh rate unlocked");
        SetStatus(buf);
        break;
    }
    case 18: {
        /* DOSバージョン戻り値 = upstream dos_ver_set: writes
         * dos.version directly (INT 21h AH=30h reads it live);
         * LFN auto follows the version (dos_ver_menu).  Also
         * store [dos] ver so a config save persists it. */
        int major = c.drive / 100, minor = c.drive % 100;
        if (major <= 0) break;
        dos.version.major = (uint8_t)major;
        dos.version.minor = (uint8_t)minor;
        if (enablelfn == -1 || enablelfn == -2)
            uselfn = enablelfn == 1 ||
                     ((enablelfn == -1 || enablelfn == -2) &&
                      (dos.version.major > 6 || winrun));
        char ver[16];
        _snprintf(ver, sizeof(ver), "%d.%02d", major, minor);
        DosCfgSet("ver", ver);
        SetStatus(std::string("DOS version reported: ") + ver +
                  (uselfn ? " (LFN on)" : " (LFN off)"));
        break;
    }
    case 19: {
        /* LFN = upstream dos_lfn_*: enablelfn/uselfn live. */
        enablelfn = c.drive;
        uselfn = enablelfn == 1 ||
                 (enablelfn == -1 &&
                  (dos.version.major > 6 || winrun));
        DosCfgSet("lfn", enablelfn == 1 ? "true"
                         : enablelfn == 0 ? "false" : "auto");
        SetStatus(std::string("LFN: ") +
                  (enablelfn == 1 ? "enabled"
                   : enablelfn == 0 ? "disabled" : "auto") +
                  (uselfn ? " (active)" : " (inactive)"));
        break;
    }
    case 20: {
        /* EMS = upstream dos_ems_menu_callback: config value
         * plus live EMS shutdown/startup. */
        static const char *kEmsNames[4] = {
            "true", "emsboard", "emm386", "false" };
        int idx = c.drive < 0 ? 0 : c.drive > 3 ? 3 : c.drive;
        DosCfgSet("ems", kEmsNames[idx]);
        EMS_DoShutDown();
        EMS_Startup(NULL);
        SetStatus(std::string("EMS: ") + kEmsNames[idx]);
        break;
    }
    case 21: /* マウス内部エミュレーション (INT 33h) */
        Mouse_Drv = !Mouse_Drv;
        DosCfgSet("int33", Mouse_Drv ? "true" : "false");
        SetStatus(Mouse_Drv ? "DOS mouse (INT 33h) ON"
                            : "DOS mouse (INT 33h) OFF");
        break;
    case 22: /* マウスY軸反転 (no config property upstream) */
        Mouse_Vertical = !Mouse_Vertical;
        SetStatus(Mouse_Vertical ? "Mouse Y axis reversed"
                                 : "Mouse Y axis normal");
        break;
    case 23: {
        /* HDD転送速度制限 = upstream dos_hdd_rate callback.
         * pcibus_enable is not read here (pci_bus.h); the ISA
         * rate is the conservative upstream value. */
        disk_data_rate = disk_data_rate ? 0 : 3500000;
        char num[32];
        _snprintf(num, sizeof(num), "%d", disk_data_rate);
        DosCfgSet("hard drive data rate limit", num);
        SetStatus(disk_data_rate ? "Hard disk data rate limited"
                                 : "Hard disk data rate unlimited");
        break;
    }
    case 24: /* フロッピー転送速度制限 */
        floppy_data_rate = floppy_data_rate ? 0 : 22400;
        {
            char num[32];
            _snprintf(num, sizeof(num), "%d", floppy_data_rate);
            DosCfgSet("floppy drive data rate limit", num);
        }
        SetStatus(floppy_data_rate
                      ? "Floppy data rate limited"
                      : "Floppy data rate unlimited");
        break;
    case 25: {
        /* A20ゲート = upstream a20gate_on callback; may be
         * locked by the guest, then nothing changes. */
        bool bef = MEM_A20_Enabled();
        MEM_A20_Enable(!bef);
        bool aft = MEM_A20_Enabled();
        SetStatus(bef != aft
                      ? (aft ? "A20 gate enabled"
                             : "A20 gate disabled")
                      : "A20 gate is locked and cannot be changed");
        break;
    }
    case 26: /* 高速再起動 */
        use_quick_reboot = !use_quick_reboot;
        DosCfgSet("quick reboot",
                  use_quick_reboot ? "true" : "false");
        SetStatus(use_quick_reboot ? "Quick reboot ON"
                                   : "Quick reboot OFF");
        break;
    case 27: /* ホスト日時と同期 (upstream logic verbatim) */
        if (!sync_time) sync_time = true;
        else if (!manualtime) sync_time = false;
        manualtime = false;
        SetStatus(sync_time ? "Host date/time sync ON"
                            : "Host date/time sync OFF");
        break;
    case 28: /* オプションをコマンドとして設定 */
        enable_config_as_shell_commands =
            !enable_config_as_shell_commands;
        DosCfgSet("shell configuration as commands",
                  enable_config_as_shell_commands ? "true"
                                                  : "false");
        SetStatus(enable_config_as_shell_commands
                      ? "Config options as shell commands ON"
                      : "Config options as shell commands OFF");
        break;
    case 29: /* ホスト上で実行 (START command autorun) */
        winautorun = !winautorun;
        DosCfgSet("startcmd", winautorun ? "true" : "false");
        SetStatus(winautorun ? "Host application autorun ON"
                             : "Host application autorun OFF");
        break;
    case 30: /* ホストパス変換 */
        starttranspath = !starttranspath;
        DosCfgSet("starttranspath",
                  starttranspath ? "true" : "false");
        SetStatus(starttranspath ? "Host path translation ON"
                                 : "Host path translation OFF");
        break;
    case 31: /* ホストアプリを待つ */
        startwait = !startwait;
        DosCfgSet("startwait", startwait ? "true" : "false");
        SetStatus(startwait ? "Wait for host application ON"
                            : "Wait for host application OFF");
        break;
    case 32: /* ホスト非表示モード */
        startquiet = !startquiet;
        DosCfgSet("startquiet", startquiet ? "true" : "false");
        SetStatus(startquiet ? "Host quiet mode ON"
                             : "Host quiet mode OFF");
        break;
    case 33: /* すべてのドライブを再スキャン */
        DOS_RescanAll(true);
        SetStatus(dos_kernel_disabled
                      ? "Rescan: guest OS running, skipped"
                      : "Rescanned all drives");
        break;
    case 34: { /* フロッピーを入替 (mapper swapimg) */
        swapInNextDisk(true);
        std::string msg = "Swapped floppy:";
        for (int d = 0; d < 2; d++)
            if (Drives[d]) {
                msg += " ";
                msg += (char)('A' + d);
                msg += ": ";
                msg += DriveImageName(d);
                msg += SwapPositionText(d);
            }
        SetStatus(msg);
        break;
    }
    case 35: { /* CDを入替 (mapper swapcd) */
        swapInNextCD(true);
        std::string msg = "Swapped CD:";
        for (int d = 2; d < DOS_DRIVES; d++)
            if (IsIsoDrive(d)) {
                msg += " ";
                msg += (char)('A' + d);
                msg += ": ";
                msg += DriveImageName(d);
                msg += SwapPositionText(d);
            }
        SetStatus(msg);
        break;
    }
    case 36: { /* patch42: ディスクの入替 (drive menu swap) */
        int d = c.drive;
        if (d < 0 || d >= DOS_DRIVES || !Drives[d]) {
            SetStatus("Swap: drive not mounted");
            break;
        }
        swapInDrive(d, 0);
        char buf[320];
        _snprintf(buf, sizeof(buf), "Swapped %c: %s%s", 'A' + d,
                  DriveImageName(d).c_str(),
                  SwapPositionText(d).c_str());
        SetStatus(buf);
        break;
    }
    case 37: { /* patch42: ドライブの再スキャン */
        int d = c.drive;
        if (dos_kernel_disabled) {
            SetStatus("Rescan: guest OS running, skipped");
        } else if (d < 0 || d >= DOS_DRIVES || !Drives[d]) {
            SetStatus("Rescan: drive not mounted");
        } else {
            Drives[d]->EmptyCache();
            char buf[160];
            _snprintf(buf, sizeof(buf), "Rescanned %c: %s", 'A' + d,
                      DriveImageName(d).c_str());
            SetStatus(buf);
        }
        break;
    }
    case 38: { /* patch48: ドライブからブート (upstream boot) */
        int d = c.drive;
        if (dos_kernel_disabled) {
            SetStatus("Guest OS already running; BOOT needs "
                      "the DOS prompt");
        } else if (d < 0 || d >= DOS_DRIVES || !Drives[d]) {
            SetStatus("Boot: drive not mounted");
        } else {
            std::string boot = "-Q ";
            boot += (char)('A' + d);
            boot += ":";
            char buf[128];
            _snprintf(buf, sizeof(buf), "Booting %c: %s",
                      'A' + d, DriveImageName(d).c_str());
            SetStatus(buf);
            HostRunBoot(boot.c_str());
            /* Reaching here means BOOT failed (success resets). */
            SetStatus("Boot failed (not bootable?)");
        }
        break;
    }
    case 39: /* ボリューム:上 (mapper volup) */
        MAPPER_VolumeUp(true);
        UpdateSoundClipState();
        {
            std::string st;
            {
                std::lock_guard<std::mutex> lock(
                    soundclip_state_mutex);
                st = soundclip_state;
            }
            std::size_t pos = st.find("vol=");
            SetStatus("Volume: " +
                      (pos == std::string::npos
                           ? std::string("?")
                           : st.substr(pos + 4,
                                       st.find(';', pos) - pos - 4)) +
                      "%");
        }
        break;
    case 40: /* ボリューム:下 (mapper voldown) */
        MAPPER_VolumeDown(true);
        UpdateSoundClipState();
        {
            std::string st;
            {
                std::lock_guard<std::mutex> lock(
                    soundclip_state_mutex);
                st = soundclip_state;
            }
            std::size_t pos = st.find("vol=");
            SetStatus("Volume: " +
                      (pos == std::string::npos
                           ? std::string("?")
                           : st.substr(pos + 4,
                                       st.find(';', pos) - pos - 4)) +
                      "%");
        }
        break;
    case 41: /* 録音レベル:上 (mapper recvolup; RECORD volume,
              * used by SB recording / capture) */
        MAPPER_RecVolumeUp(true);
        UpdateSoundClipState();
        SetStatus("Recording volume up");
        break;
    case 42: /* 録音レベル:下 (mapper recvoldown) */
        MAPPER_RecVolumeDown(true);
        UpdateSoundClipState();
        SetStatus("Recording volume down");
        break;
    case 43: /* ミュート (mixer_mute) */
        MENU_mute(!MENU_get_mute());
        SetStatus(MENU_get_mute() ? "Muted" : "Unmuted");
        break;
    case 44: /* 音声の左右入替 (mixer_swapstereo) */
        MENU_swapstereo(!MENU_get_swapstereo());
        SetStatus(MENU_get_swapstereo() ? "Stereo swapped"
                                        : "Stereo normal");
        break;
    case 45: /* クイック編集 (mapper fastedit) */
        direct_mouse_clipboard = !direct_mouse_clipboard;
        SetStatus(direct_mouse_clipboard
                      ? "Quick edit ON (drag selects/copies, "
                        "click pastes)"
                      : "Quick edit OFF");
        break;
    case 46: { /* クリップボード選択ボタン (clipboard_right/
                * middle/arrows) */
        if (c.drive == 2 || c.drive == 3 || c.drive == 4) {
            mbutton = c.drive;
            if (control) {
                if (Section *sec = control->GetSection("sdl"))
                    sec->HandleInputline(
                        std::string("clip_mouse_button=") +
                        (mbutton == 2 ? "middle"
                         : mbutton == 3 ? "right" : "arrows"));
            }
            SetStatus(mbutton == 2 ? "Clipboard: middle button"
                      : mbutton == 3 ? "Clipboard: right button"
                                     : "Clipboard: arrow keys");
        }
        break;
    }
    case 47: { /* DOSクリップボードアクセス (clipboard_device,
                * upstream callback verbatim: full <-> dummy;
                * the CLIP$ device itself is added at DOS init
                * when access != 0, which the conf default
                * "false" maps to dummy=1) */
        if (dos_clipboard_device_access == 4)
            dos_clipboard_device_access = 1;
        else if (dos_clipboard_device_access)
            dos_clipboard_device_access = 4;
        if (control) {
            if (Section *sec = control->GetSection("dos"))
                sec->HandleInputline(
                    std::string("dos clipboard device enable=") +
                    (dos_clipboard_device_access == 4 ? "full"
                                                      : "false"));
        }
        SetStatus(dos_clipboard_device_access == 4
                      ? "DOS clipboard device (CLIP$): full access"
                      : "DOS clipboard device (CLIP$): dummy "
                        "(no access)");
        break;
    }
    case 48: { /* clipboard API (clipboard_dosapi) */
        clipboard_dosapi = !clipboard_dosapi;
        if (control && control->SecureMode())
            clipboard_dosapi = false;
        if (control) {
            if (Section *sec = control->GetSection("dos"))
                sec->HandleInputline(
                    std::string("dos clipboard api=") +
                    (clipboard_dosapi ? "true" : "false"));
        }
        SetStatus(clipboard_dosapi
                      ? "DOS clipboard API: enabled"
                      : "DOS clipboard API: disabled");
        break;
    }
    case 49: { /* BIOS貼付け (clipboard_biospaste) */
        clipboard_biospaste = !clipboard_biospaste;
        if (control) {
            if (Section *sec = control->GetSection("sdl"))
                sec->HandleInputline(
                    std::string("clip_paste_bios=") +
                    (clipboard_biospaste ? "true" : "false"));
        }
        SetStatus(clipboard_biospaste
                      ? "Clipboard paste: BIOS function"
                      : "Clipboard paste: key strokes");
        break;
    }
    case 50: /* DOS画面上のテキストをすべてコピー (copyall) */
        CopyClipboard(2);
        SetStatus("Copied screen text to clipboard");
        break;
    case 51: { /* クリップボードからの貼り付け (paste).  The UI
                * mirrored the UWP clipboard into the cache
                * before enqueueing this; PasteClipboard reads
                * it through the Win32 shim and queues key
                * strokes / BIOS keys into strPasteBuffer,
                * drained by PasteClipboardNext in GFX_Events
                * at [sdl] clip_paste_speed. */
        ApplyClipConfigOnce();
        paste_speed = VideoCfgInt("sdl", "clip_paste_speed", 30);
        std::size_t before = strPasteBuffer.size();
        PasteClipboard(true);
        char buf[128];
        _snprintf(buf, sizeof(buf),
                  strPasteBuffer.size() > before
                      ? "Pasting %u characters..."
                      : "Paste: clipboard empty or unsupported",
                  (unsigned)(strPasteBuffer.size() - before));
        SetStatus(buf);
        break;
    }
    case 52: /* 貼り付けを停止 (pasteend) */
        PasteClipStop(true);
        SetStatus("Paste stopped");
        break;
    case 53: /* ホスト・キー (hostkey_*) */
        if (c.drive >= 0 && c.drive <= 3) {
            hostkeyalt = (unsigned int)c.drive;
            SetStatus(hostkeyalt == 1 ? "Host key: Ctrl+Alt"
                      : hostkeyalt == 2 ? "Host key: Ctrl+Shift"
                      : hostkeyalt == 3 ? "Host key: Alt+Shift"
                                        : "Host key: mapper-defined");
        }
        break;
    case 54: /* 選択ドラッグ開始 (quick edit press) */
        mouse_start_x = c.drive & 0xFFFF;
        mouse_start_y = (c.drive >> 16) & 0xFFFF;
        mouse_end_x = mouse_start_x;
        mouse_end_y = mouse_start_y;
        fx = fy = -1;
        break;
    case 55: { /* 選択ドラッグ中 (highlight follows, upstream
                * HandleMouseMotion: unselect old, select new;
                * Mouse_Select toggles attributes, so the pair
                * must stay balanced) */
        int x = c.drive & 0xFFFF;
        int y = (c.drive >> 16) & 0xFFFF;
        if (mouse_start_x >= 0 && mouse_start_y >= 0) {
            if (fx >= 0 && fy >= 0)
                Mouse_Select(mouse_start_x, mouse_start_y, fx, fy,
                             (int)currentWindowWidth,
                             (int)currentWindowHeight, false);
            Mouse_Select(mouse_start_x, mouse_start_y, x, y,
                         (int)currentWindowWidth,
                         (int)currentWindowHeight, true);
            fx = x;
            fy = y;
        }
        break;
    }
    case 56: { /* 選択ドラッグ終了 (upstream SDL_RELEASED:
                * click without drag pastes, drag copies) */
        mouse_end_x = c.drive & 0xFFFF;
        mouse_end_y = (c.drive >> 16) & 0xFFFF;
        if (mouse_start_x >= 0 && mouse_start_y >= 0) {
            int dx = mouse_end_x - mouse_start_x;
            int dy = mouse_end_y - mouse_start_y;
            if (dx < 0) dx = -dx;
            if (dy < 0) dy = -dy;
            if (dx + dy < 5) {
                PasteClipboard(true);
                SetStatus("Pasting from clipboard...");
            } else {
                CopyClipboard(0);
                SetStatus("Copied selection to clipboard");
            }
            if (fx >= 0 && fy >= 0)
                Mouse_Select(mouse_start_x, mouse_start_y, fx, fy,
                             (int)currentWindowWidth,
                             (int)currentWindowHeight, false);
        }
        mouse_start_x = mouse_start_y = -1;
        mouse_end_x = mouse_end_y = -1;
        fx = fy = -1;
        break;
    }
    case 57: { /* カーソルキー選択 (ClipKeySelect; arg mapping
                * in host_disk.h, SDLK values: ESCAPE=27,
                * HOME/END/RIGHT/LEFT/DOWN/UP are
                * SDL_SCANCODE_TO_KEYCODE = scancode|(1<<30)) */
        static const int kClipKeys[] = {
            27,                 /* Esc */
            74 | (1 << 30),     /* Home */
            77 | (1 << 30),     /* End */
            80 | (1 << 30),     /* Left */
            79 | (1 << 30),     /* Right */
            82 | (1 << 30),     /* Up */
            81 | (1 << 30)      /* Down */
        };
        if (c.drive >= 0 && c.drive < 7)
            ClipKeySelect(kClipKeys[c.drive]);
        break;
    }
    case 58: /* 選択ハイライト消去 (left press with modifier,
              * upstream HandleMouseButton) */
        if (mbutton == 4 && selsrow > -1 && selscol > -1) {
            Mouse_Select(selscol, selsrow,
                         selmark ? selecol : selscol,
                         selmark ? selerow : selsrow, -1, -1, false);
            selmark = false;
            selsrow = selscol = selerow = selecol = -1;
        } else if (mouse_start_x >= 0 && mouse_start_y >= 0 &&
                   fx >= 0 && fy >= 0) {
            Mouse_Select(mouse_start_x, mouse_start_y, fx, fy,
                         (int)currentWindowWidth,
                         (int)currentWindowHeight, false);
            mouse_start_x = mouse_start_y = -1;
            mouse_end_x = mouse_end_y = -1;
            fx = fy = -1;
        }
        break;
    case 59: {
        /* patch66 PC-98 options = upstream vid_pc98_* /
         * dos_pc98_clock / pc98_force_uskb callbacks.
         * arg: 0 uskb, 1 scanline, 2 4parts, 3 5mhz GDC,
         * 4 PIT 4MHz, 5 PIT 5MHz, 6 EGC, 7 GRCG, 8 analog,
         * 9 analog256, 10 188user, 11 clear text,
         * 12 clear graphics.  Upstream enables the whole
         * submenu only in PC-98 mode (sdlmain.cpp); the UI
         * mirrors that, and the guard is repeated here
         * (uskb/PIT have no upstream guard but are only
         * reachable from the enabled submenu). */
        if (!IS_PC98_ARCH) {
            SetStatus("PC-98 options: PC-98 mode only");
            break;
        }
        switch (c.drive) {
        case 0:
            pc98_force_ibm_layout = !pc98_force_ibm_layout;
            SetStatus(pc98_force_ibm_layout
                          ? "PC-98 US keyboard layout ON"
                          : "PC-98 US keyboard layout OFF");
            break;
        case 1:
            pc98_allow_scanline_effect =
                !pc98_allow_scanline_effect;
            Pc98CfgSet("pc-98 allow scanline effect",
                       pc98_allow_scanline_effect ? "1" : "0");
            SetStatus(pc98_allow_scanline_effect
                          ? "PC-98 200-line scanline effect ON"
                          : "PC-98 200-line scanline effect OFF");
            break;
        case 2:
            updateGDCpartitions4(
                !pc98_allow_4_display_partitions);
            Pc98CfgSet("pc-98 allow 4 display partition graphics",
                       pc98_allow_4_display_partitions ? "1" : "0");
            SetStatus(pc98_allow_4_display_partitions
                          ? "PC-98 4 display partitions ON"
                          : "PC-98 4 display partitions OFF");
            break;
        case 3:
            gdc_5mhz_mode = !gdc_5mhz_mode;
            gdc_5mhz_mode_update_vars();
            gdc_5mhz_mode_initial = gdc_5mhz_mode;
            gdc_clock_1 = gdc_5mhz_mode;
            gdc_clock_2 = gdc_5mhz_mode;
            Pc98CfgSet("pc-98 start gdc at 5mhz",
                       gdc_5mhz_mode ? "1" : "0");
            SetStatus(gdc_5mhz_mode ? "PC-98 GDC clock 5MHz"
                                    : "PC-98 GDC clock 2.5MHz");
            break;
        case 4:
        case 5: {
            int rate = c.drive == 4 ? 4 : 5;
            char num[16];
            _snprintf(num, sizeof(num), "%d", rate);
            Pc98CfgSet("pc-98 timer master frequency", num);
            TIMER_OnPowerOn(NULL);
            TIMER_OnEnterPC98_Phase2_UpdateBDA();
            SetStatus(rate == 4
                          ? "PC-98 PIT master clock 4MHz/8MHz"
                          : "PC-98 PIT master clock 5MHz/10MHz");
            break;
        }
        case 6:
            enable_pc98_egc = !enable_pc98_egc;
            gdc_egc_enable_update_vars();
            Pc98CfgSet("pc-98 enable egc",
                       enable_pc98_egc ? "1" : "0");
            if (enable_pc98_egc && !enable_pc98_grcg) {
                enable_pc98_grcg = true;
                mem_writeb(0x54C, (uint8_t)(0x02 |
                    (enable_pc98_16color ? 0x04 : 0x00)));
                Pc98CfgSet("pc-98 enable grcg", "1");
            }
            SetStatus(enable_pc98_egc ? "PC-98 EGC ON"
                                      : "PC-98 EGC OFF");
            break;
        case 7:
            enable_pc98_grcg = !enable_pc98_grcg;
            gdc_grcg_enable_update_vars();
            Pc98CfgSet("pc-98 enable grcg",
                       enable_pc98_grcg ? "1" : "0");
            if (!enable_pc98_grcg && enable_pc98_egc) {
                enable_pc98_egc = false;
                gdc_egc_enable_update_vars();
                Pc98CfgSet("pc-98 enable egc", "0");
            }
            SetStatus(enable_pc98_grcg ? "PC-98 GRCG ON"
                                       : "PC-98 GRCG OFF");
            break;
        case 8:
            enable_pc98_16color = !enable_pc98_16color;
            gdc_16color_enable_update_vars();
            Pc98CfgSet("pc-98 enable 16-color",
                       enable_pc98_16color ? "1" : "0");
            SetStatus(enable_pc98_16color
                          ? "PC-98 analog display ON"
                          : "PC-98 analog display OFF");
            break;
        case 9:
            enable_pc98_256color = !enable_pc98_256color;
            gdc_16color_enable_update_vars();
            Pc98CfgSet("pc-98 enable 256-color",
                       enable_pc98_256color ? "1" : "0");
            SetStatus(enable_pc98_256color
                          ? "PC-98 analog 256-color ON"
                          : "PC-98 analog 256-color OFF");
            break;
        case 10:
            enable_pc98_188usermod = !enable_pc98_188usermod;
            gdc_egc_enable_update_vars();
            Pc98CfgSet("pc-98 enable 188 user cg",
                       enable_pc98_188usermod ? "1" : "0");
            SetStatus(enable_pc98_188usermod
                          ? "PC-98 188+ user CG ON"
                          : "PC-98 188+ user CG OFF");
            break;
        case 11:
            pc98_clear_text();
            SetStatus("PC-98 text layer cleared");
            break;
        case 12:
            pc98_clear_graphics();
            SetStatus("PC-98 graphics layer cleared");
            break;
        default: break;
        }
        break;
    }

    case 60: SaveGameState_Run(); { char b[64]; _snprintf(b,sizeof(b),"State saved to slot %u",(unsigned)GetGameState_Run()+1); SetStatus(b);} break;
    case 61: LoadGameState_Run(); { char b[64]; _snprintf(b,sizeof(b),"State loaded from slot %u",(unsigned)GetGameState_Run()+1); SetStatus(b);} break;
    case 62: g_enable_autosave=!g_enable_autosave; SetStatus(g_enable_autosave?"Auto save state ON (set interval in config [dosbox] autosave)":"Auto save state OFF"); break;
    case 63: noremark_save_state=!noremark_save_state; SetStatus(noremark_save_state?"Save without remark ON":"Save without remark OFF"); break;
    case 64: force_load_state=!force_load_state; SetStatus(force_load_state?"Load without warning ON":"Load without warning OFF"); break;
    case 65: use_save_file=!use_save_file; SetStatus(use_save_file?"Use save file ON":"Use save file OFF"); break;
    case 66: { int a=c.drive; if(a==-2)page=0; else if(a==-1)page=(page+9)%10; else if(a==1)page=(page+1)%10; else if(a==2)page=9; char b[64]; _snprintf(b,sizeof(b),"Save slot page %u/10",page+1); SetStatus(b);} break;
    case 67: if(c.drive>=0&&c.drive<100){SetGameState_Run(c.drive); page=(unsigned)c.drive/10; char b[64]; _snprintf(b,sizeof(b),"Save slot %d selected",c.drive+1); SetStatus(b);} break;
    case 68: LastAutoSaveSlot_Run(); SetStatus("Last auto-save slot selected"); break;
    case 69: PreviousSaveSlot_Run(); page=(unsigned)GetGameState_Run()/10; SetStatus("Previous save slot"); break;
    case 70: NextSaveSlot_Run(); page=(unsigned)GetGameState_Run()/10; SetStatus("Next save slot"); break;
    case 71: { /* removeState via SaveState API is in dosbox.h */
        SaveState::instance().removeState(GetGameState_Run());
        SetStatus("Save slot deleted"); } break;
    case 72: SetStatus("Save slot display refreshed"); break;
    case 73: { std::string t="Save to: "+(use_save_file&&savefilename.size()?"File "+savefilename:"Slot "+std::to_string(GetGameState_Run()+1))+"\n"+SaveState::instance().getName(GetGameState_Run(),true);
        std::lock_guard<std::mutex> lock(info_mutex); info_text=t; info_generation++; SetStatus("State info"); } break;
    case 74: CPU_Raise_NMI(); SetStatus("NMI raised"); break;
    case 75: gbk=!gbk; chinasea=gbk; SetVal("ttf","gbk",gbk?"true":"false"); SetVal("ttf","chinasea",chinasea?"true":"false"); SetStatus(gbk?"Extended charset ON":"Extended charset OFF"); break;
    case 76: log_int21=!log_int21; Host_LogSetEnabledImpl(log_int21||log_fileio?1:0); SetStatus(log_int21?"Log INT 21h ON":"Log INT 21h OFF"); break;
    case 77: log_fileio=!log_fileio; Host_LogSetEnabledImpl(log_int21||log_fileio?1:0); SetStatus(log_fileio?"Log file I/O ON":"Log file I/O OFF"); break;
    case 78: Host_LogSetEnabledImpl(0); log_int21=false; log_fileio=false; SetStatus("Logging disabled"); break;
    case 79: { host_wait_on_error=!host_wait_on_error; SetStatus(host_wait_on_error?"Wait on error ON":"Wait on error OFF"); } break;
    case 80: video_debug_overlay=!video_debug_overlay; SetStatus(video_debug_overlay?"Video debug overlay ON":"Video debug overlay OFF"); break;
    case 81: { char msg[]="\033[2J"; uint16_t n=(uint16_t)std::strlen(msg); DOS_WriteFile(STDERR,(uint8_t*)msg,&n); SetStatus("Refresh test (blank screen)"); } break;
    case 82: DOSBOX_UnlockSpeed2(true); SetStatus(ticksLocked?"Speedlock ON":"Speedlock OFF"); break;
    case 83: g_capture_format=c.drive; SetStatus(c.drive==1?"Capture format: MPEG-TS + H.264 (AVI writer used)":c.drive==2?"Capture format: MPEG-TS + H.265 (AVI writer used)":"Capture format: AVI + ZMBV"); break;
    case 84: { const char* keys[3]={"autodbcs","autoboxdraw","halfwidthkana"}; if(c.drive>=0&&c.drive<3){SetVal("ttf",keys[c.drive],"true"); SetStatus("CJK option written to [ttf] config (TTF output not included)");} } break;
    case 85: SetStatus("INT 2Fh hook: log capture enabled"); Host_LogSetEnabledImpl(1); break;
    case 86: { std::string t="DOSBox-X UWP frontend (patch71)\nCore: DOSBox-X emulation core with custom UWP frontend.\nSave states, PC-98, DOS/V, JIT (codeGeneration) supported.\n";
        std::lock_guard<std::mutex> lock(info_mutex); info_text=t; info_generation++; } break;
    case 87: { std::string t="Printer devices: none (printer emulation excluded)\n";
        std::lock_guard<std::mutex> lock(info_mutex); info_text=t; info_generation++; } break;
    case 88: { std::string t="Network interfaces: see Windows settings (IPX/modem excluded)\n";
        std::lock_guard<std::mutex> lock(info_mutex); info_text=t; info_generation++; } break;
    default: break;
    }
    /* Refresh menu checks (reset cases throw before this). */
    UpdateCpuState();
    UpdateVideoState(); /* patch39 */
    UpdateDosState();   /* patch41 */
    UpdateSoundClipState(); /* patch54 */
}

/* ---- patch34 configuration tool ------------------------------------
 * Snapshot format (one record per line, tab-separated fields,
 * backslash escapes \\ \t \n \r inside fields):
 *   S <section>
 *   P <section> <name> <type> <change> <value> <default> <help>
 *     <suggested values, \x1f-separated>
 * type is Value::Etype (1 hex, 2 bool, 3 int, 4 string, 5 double;
 * 0 = free-form line section such as [autoexec], whose single
 * pseudo-property "@data" carries the whole section text).
 * change is Property::Changeable::Value (0 always, 1 when idle,
 * 2 only at start).  Section_prop extra data ([config]/[4dos]
 * content box upstream) is also exposed as "@data". */
std::string ConfigEscape(const std::string &in) {
    std::string out;
    for (std::size_t i = 0; i < in.size(); i++) {
        char c = in[i];
        if (c == '\\') out += "\\\\";
        else if (c == '\t') out += "\\t";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else out += c;
    }
    return out;
}

void ExecuteConfigSnapshot(void) {
    std::string out;
    if (control) {
        for (int si = 0; ; si++) {
            Section *sec = control->GetSection(si);
            if (!sec) break;
            out += "S\t";
            out += ConfigEscape(sec->GetName());
            out += "\n";
            Section_prop *sp = dynamic_cast<Section_prop *>(sec);
            Section_line *sl = dynamic_cast<Section_line *>(sec);
            if (sp) {
                for (int pi = 0; ; pi++) {
                    Property *prop = sp->Get_prop(pi);
                    if (!prop) break;
                    out += "P\t";
                    out += ConfigEscape(sec->GetName()); out += "\t";
                    out += ConfigEscape(prop->propname); out += "\t";
                    char num[32];
                    _snprintf(num, sizeof(num), "%d\t%d\t",
                                  (int)prop->Get_type(),
                                  (int)prop->getChange());
                    out += num;
                    out += ConfigEscape(prop->GetValue().ToString());
                    out += "\t";
                    out += ConfigEscape(prop->Get_Default_Value().ToString());
                    out += "\t";
                    const char *help = prop->Get_help();
                    out += ConfigEscape(help ? help : "");
                    out += "\t";
                    const std::vector<Value> &vals = prop->GetValues();
                    for (std::size_t vi = 0; vi < vals.size(); vi++) {
                        if (vi) out += "\x1f";
                        out += ConfigEscape(vals[vi].ToString());
                    }
                    out += "\n";
                }
                if (!sp->data.empty()) {
                    out += "P\t";
                    out += ConfigEscape(sec->GetName());
                    out += "\t@data\t0\t2\t";
                    out += ConfigEscape(sp->data);
                    out += "\t\t";
                    out += ConfigEscape(
                        "Additional section content (upstream "
                        "configuration tool content box).");
                    out += "\t\n";
                }
            } else if (sl) {
                out += "P\t";
                out += ConfigEscape(sec->GetName());
                out += "\t@data\t0\t2\t";
                out += ConfigEscape(sl->data);
                out += "\t\t";
                out += ConfigEscape(
                    "Free-form section text, one command per line "
                    "(e.g. [autoexec]).");
                out += "\t\n";
            }
        }
    }
    {
        std::lock_guard<std::mutex> lock(config_mutex);
        config_snapshot = out;
        config_generation++;
    }
    Log("config snapshot: %u bytes", (unsigned)out.size());
}

void ExecuteConfigApply(const DiskCommand &c) {
    if (!control) { SetStatus("Config apply failed: no config"); return; }
    Section *sec = control->GetSection(c.section);
    if (!sec) {
        SetStatus("Config apply failed: no section " + c.section);
        return;
    }
    bool ok = false;
    if (c.name == "@data") {
        if (Section_prop *sp = dynamic_cast<Section_prop *>(sec)) {
            sp->data = c.value;
            ok = true;
        } else if (Section_line *sl = dynamic_cast<Section_line *>(sec)) {
            sl->data = c.value;
            ok = true;
        }
    } else {
        /* HandleInputline fires onpropchange, like upstream
         * sdl_gui.cpp PropertyEditor OK handling. */
        ok = sec->HandleInputline(c.name + "=" + c.value);
    }
    SetStatus(ok ? ("Config applied: [" + c.section + "] " +
                    c.name + "=" + c.value)
                 : ("Config apply failed: [" + c.section + "] " +
                    c.name + "=" + c.value));
    if (c.section == "cpu") UpdateCpuState(); /* patch35 checks */
    if (c.section == "dos" || c.section == "dosv")
        UpdateDosState(); /* patch41/49 checks */
    if (c.section == "sdl" || c.section == "dos" ||
        c.section == "mixer" || c.section == "sblaster")
        UpdateSoundClipState(); /* patch54 checks */
    /* patch39 video checks + live vsync rate: [vsync] vsyncrate
     * is only read in VGA_Reset upstream, so apply the period
     * here when edited via menu/config tool. */
    if (c.section == "render" || c.section == "sdl" ||
        c.section == "video" || c.section == "vsync" ||
        c.section == "dosbox" || c.section == "pc98") {
        if (c.section == "vsync" && c.name == "vsyncrate") {
            double rate = std::atof(c.value.c_str());
            if (rate > 0) vsync.period = 1000.0 / rate;
        }
        UpdateVideoState();
    }
}

void ExecuteConfigSave(const DiskCommand &c) {
    bool ok = control && control->PrintConfig(c.path.c_str(), c.action);
    SetStatus(ok ? ("Config saved: " + BaseName(c.path))
                 : ("Config save failed: " + BaseName(c.path)));
}


void Enqueue(DiskCommand::Type type, const char *path, int drive,
             int action = 0) {
    Log("enqueue type=%d path=\"%s\" drive=%d",
        (int)type, path ? path : "(null)", drive);
    DiskCommand c;
    c.type = type;
    if (path) c.path = path;
    c.drive = drive;
    c.action = action;
    std::lock_guard<std::mutex> lock(queue_mutex);
    queue.push_back(c);
}

} /* namespace */

extern "C" void Host_SetLocalFolder(const char *path) {
    Log("Host_SetLocalFolder(\"%s\")", path ? path : "(null)");
    g_local_folder = path ? path : "";
    while (!g_local_folder.empty() &&
           (g_local_folder.back() == '\\' || g_local_folder.back() == '/'))
        g_local_folder.pop_back();
}

extern "C" const char *Host_GetLocalFolder(void) {
    return g_local_folder.c_str();
}

extern "C" void Host_SetAutoexec(const char *lines) {
    g_autoexec = lines ? lines : "";
    Log("Host_SetAutoexec:\n%s", g_autoexec.c_str());
}

extern "C" const char *Host_GetAutoexec(void) {
    return g_autoexec.c_str();
}

extern "C" void Host_SetSoundDevice(const char *sbtype) {
    if (!sbtype) return;
    /* Whitelist mirrors the menu; all four exist in dosbox.cpp's
     * sbtypes[] Set_values list. */
    if (std::string(sbtype) == "sb16" ||
        std::string(sbtype) == "sbpro2" ||
        std::string(sbtype) == "sb1.5" ||
        std::string(sbtype) == "none") {
        g_sound_device = sbtype;
        Log("Host_SetSoundDevice(\"%s\")", sbtype);
    } else {
        Log("Host_SetSoundDevice: ignoring unknown \"%s\"", sbtype);
    }
}

extern "C" const char *Host_GetSoundDevice(void) {
    return g_sound_device.c_str();
}

extern "C" void Host_SetDosvMode(const char *mode) {
    if (!mode) return;
    /* Whitelist mirrors the menu; all five exist in dosbox.cpp's
     * dosv_settings[] Set_values list (cn/tw aliases omitted). */
    if (std::string(mode) == "off" ||
        std::string(mode) == "jp" ||
        std::string(mode) == "ko" ||
        std::string(mode) == "chs" ||
        std::string(mode) == "cht") {
        g_dosv_mode = mode;
        Log("Host_SetDosvMode(\"%s\")", mode);
    } else {
        Log("Host_SetDosvMode: ignoring unknown \"%s\"", mode);
    }
}

extern "C" const char *Host_GetDosvMode(void) {
    return g_dosv_mode.c_str();
}

extern "C" void Host_MountImage(const char *host_path, int drive) {
    if (host_path && host_path[0])
        Enqueue(DiskCommand::Mount, host_path, drive);
}

extern "C" void Host_BootImage(const char *host_path, int drive) {
    if (host_path && host_path[0])
        Enqueue(DiskCommand::Boot, host_path, drive);
}

extern "C" void Host_UnmountDrive(int drive) {
    if (drive >= 'A' && drive <= 'Z')
        Enqueue(DiskCommand::Unmount, NULL, drive);
}

extern "C" void Host_MountImages(const char *host_paths_newline,
                                 int drive) {
    if (host_paths_newline && host_paths_newline[0])
        Enqueue(DiskCommand::MountMultiple, host_paths_newline, drive);
}
extern "C" void Host_ReplaceImage(const char *host_path, int kind) {
    if (host_path && host_path[0])
        Enqueue(DiskCommand::ReplaceImage, host_path, kind);
}
extern "C" void Host_CreateImage(const char *filename,
                                 const char *type, int format,
                                 int mount_drive) {
    if (!filename || !type) return;
    DiskCommand c;
    c.type = DiskCommand::CreateImage;
    c.path = filename;
    c.section = type;
    c.drive = mount_drive;
    c.action = format ? 1 : 0;
    std::lock_guard<std::mutex> lock(queue_mutex);
    queue.push_back(c);
}
extern "C" void Host_QuickLaunch(const char *host_path, int mode) {
    if (host_path && host_path[0])
        Enqueue(DiskCommand::QuickLaunch, host_path, 0, mode);
}
extern "C" void Host_MountArchive(const char *host_path, int drive) {
    if (host_path && host_path[0])
        Enqueue(DiskCommand::MountArchive, host_path, drive);
}
extern "C" void Host_MountFolder(const char *host_path, int drive,
                                 int type, int readonly,
                                 const char *label) {
    if (!host_path || !host_path[0]) return;
    DiskCommand c;
    c.type = DiskCommand::MountFolder;
    c.path = host_path;
    c.drive = drive;
    c.action = type;
    c.name = readonly ? "ro" : "";
    c.section = label ? label : "";
    std::lock_guard<std::mutex> lock(queue_mutex);
    queue.push_back(c);
}
extern "C" void Host_SaveDriveImage(int drive, const char *filename) {
    if (!filename || !filename[0]) return;
    DiskCommand c;
    c.type = DiskCommand::SaveImage;
    c.path = filename;
    c.drive = drive;
    c.action = 0;
    std::lock_guard<std::mutex> lock(queue_mutex);
    queue.push_back(c);
}
extern "C" void Host_SetMountReadOnly(int drive, int kind, int on) {
    DiskCommand c;
    c.type = DiskCommand::MountReadOnly;
    c.drive = drive;
    c.action = kind;
    c.name = on ? "1" : "0";
    std::lock_guard<std::mutex> lock(queue_mutex);
    queue.push_back(c);
}
extern "C" void Host_InfoRequest(int kind, int drive) {
    Enqueue(DiskCommand::InfoQuery, NULL, drive, kind);
}
extern "C" int Host_InfoGeneration(void) {
    std::lock_guard<std::mutex> lock(info_mutex);
    return info_generation;
}
extern "C" int Host_InfoSize(void) {
    std::lock_guard<std::mutex> lock(info_mutex);
    return (int)info_text.size();
}
extern "C" void Host_InfoCopy(char *buf, int buf_size) {
    if (!buf || buf_size <= 0) return;
    std::lock_guard<std::mutex> lock(info_mutex);
    std::size_t n = info_text.size();
    if (n > (std::size_t)buf_size - 1) n = (std::size_t)buf_size - 1;
    std::memcpy(buf, info_text.data(), n);
    buf[n] = '\0';
}
extern "C" void Host_MenuAction(int action, int arg) {
    Enqueue(DiskCommand::MenuAction, NULL, arg, action);
}

extern "C" void Host_LoadLanguageFile(const char *path) {
    if (path) Enqueue(DiskCommand::LoadLanguage, path, 0);
}
extern "C" void Host_SetSaveFile(const char *path) {
    if (path) Enqueue(DiskCommand::SetSaveFile, path, 0);
}
extern "C" void Host_SetPauseInterrupts(int on) { g_pause_interrupts = on ? 1 : 0; }
extern "C" int Host_IsPauseInterrupts(void) { return g_pause_interrupts; }
extern "C" void Host_LogSetEnabled(int on) { Host_LogSetEnabledImpl(on); }
extern "C" void Host_LogClear(void) { Host_LogClearImpl(); }
extern "C" int Host_WavCaptureToggle(const char *path) {
    return Host_WavCaptureToggleImpl(path ? path : "");
}
extern "C" int Host_MidiCaptureToggle(const char *path) {
    return Host_MidiCaptureToggleImpl(path ? path : "");
}
extern "C" void Host_SetPaused(int paused) { g_paused = paused ? 1 : 0; }
extern "C" int Host_IsPaused(void) { return g_paused; }

extern "C" void Host_DrainDiskCommands(void) {
    std::deque<DiskCommand> pending;
    {
        std::lock_guard<std::mutex> lock(queue_mutex);
        pending.swap(queue);
    }
    for (std::deque<DiskCommand>::const_iterator it = pending.begin();
         it != pending.end(); ++it) {
        switch (it->type) {
        case DiskCommand::Mount:   ExecuteMount(*it);   break;
        case DiskCommand::Boot:    ExecuteBoot(*it);    break;
        case DiskCommand::Unmount: ExecuteUnmount(*it); break;
        case DiskCommand::MenuAction: ExecuteMenuAction(*it); break;
        case DiskCommand::ConfigSnapshot: ExecuteConfigSnapshot(); break;
        case DiskCommand::ConfigApply: ExecuteConfigApply(*it); break;
        case DiskCommand::ConfigSave: ExecuteConfigSave(*it); break;
        case DiskCommand::CpuStateQuery: UpdateCpuState(); break;
        case DiskCommand::VideoStateQuery: UpdateVideoState(); break;
        case DiskCommand::DosStateQuery: UpdateDosState(); break;
        case DiskCommand::SoundClipStateQuery:
            UpdateSoundClipState(); break;
        case DiskCommand::MountMultiple: ExecuteMountMultiple(*it); break;
        case DiskCommand::ReplaceImage: ExecuteReplaceImage(*it); break;
        case DiskCommand::CreateImage: ExecuteCreateImage(*it); break;
        case DiskCommand::MountArchive: ExecuteMountArchive(*it); break;
        case DiskCommand::InfoQuery: ExecuteInfoQuery(*it); break;
        case DiskCommand::MountFolder: ExecuteMountFolder(*it); break;
        case DiskCommand::SaveImage: ExecuteSaveImage(*it); break;
        case DiskCommand::MountReadOnly:
            ExecuteMountReadOnly(*it); break;
        case DiskCommand::QuickLaunch:
            ExecuteQuickLaunch(*it); break;
        case DiskCommand::LoadLanguage:
            if (dos_kernel_disabled) {
                SetVal("dosbox", "language", it->path);
                SetStatus("Language file set; restart to apply (guest OS running)");
            } else {
                uselangcp = true;
                SetVal("dosbox", "language", it->path);
                Load_Language(it->path);
                uselangcp = false;
                SetStatus("Language file loaded");
            }
            break;
        case DiskCommand::SetSaveFile:
            savefilename = it->path;
            use_save_file = true;
            SetStatus("Save file selected");
            break;
        }
    }
}

extern "C" void Host_CpuRequestState(void) {
    Enqueue(DiskCommand::CpuStateQuery, NULL, 0);
}
extern "C" int Host_CpuState(char *buf, int buf_size) {
    std::lock_guard<std::mutex> lock(cpu_state_mutex);
    if (buf && buf_size > 0) {
        std::size_t n = cpu_state.size();
        if (n > (std::size_t)buf_size - 1) n = (std::size_t)buf_size - 1;
        std::memcpy(buf, cpu_state.data(), n);
        buf[n] = '\0';
    }
    return cpu_state_generation;
}

extern "C" void Host_VideoRequestState(void) {
    Enqueue(DiskCommand::VideoStateQuery, NULL, 0);
}
extern "C" int Host_VideoState(char *buf, int buf_size) {
    std::lock_guard<std::mutex> lock(video_state_mutex);
    if (buf && buf_size > 0) {
        std::size_t n = video_state.size();
        if (n > (std::size_t)buf_size - 1) n = (std::size_t)buf_size - 1;
        std::memcpy(buf, video_state.data(), n);
        buf[n] = '\0';
    }
    return video_state_generation;
}
extern "C" void Host_DosRequestState(void) {
    Enqueue(DiskCommand::DosStateQuery, NULL, 0);
}
extern "C" int Host_DosState(char *buf, int buf_size) {
    std::lock_guard<std::mutex> lock(dos_state_mutex);
    if (buf && buf_size > 0) {
        std::size_t n = dos_state.size();
        if (n > (std::size_t)buf_size - 1) n = (std::size_t)buf_size - 1;
        std::memcpy(buf, dos_state.data(), n);
        buf[n] = '\0';
    }
    return dos_state_generation;
}
extern "C" void Host_SoundClipRequestState(void) {
    Enqueue(DiskCommand::SoundClipStateQuery, NULL, 0);
}
extern "C" int Host_SoundClipState(char *buf, int buf_size) {
    std::lock_guard<std::mutex> lock(soundclip_state_mutex);
    if (buf && buf_size > 0) {
        std::size_t n = soundclip_state.size();
        if (n > (std::size_t)buf_size - 1) n = (std::size_t)buf_size - 1;
        std::memcpy(buf, soundclip_state.data(), n);
        buf[n] = '\0';
    }
    return soundclip_state_generation;
}

/* patch54 shared clipboard cache (see host_disk.h).  The
 * Win32 transaction functions below are called only from
 * host_win32_shim.cpp (emulator thread); the cache functions
 * are the UI mirror.  All share clip_mutex. */
extern "C" void Host_ClipCacheSet(const wchar_t *text) {
    std::lock_guard<std::mutex> lock(clip_mutex);
    std::wstring next = text ? text : L"";
    if (next == clip_cache) return;
    clip_cache = next;
    clip_generation++;
}
extern "C" int Host_ClipCacheGeneration(void) {
    std::lock_guard<std::mutex> lock(clip_mutex);
    return clip_generation;
}
extern "C" int Host_ClipCacheSize(void) {
    std::lock_guard<std::mutex> lock(clip_mutex);
    return (int)clip_cache.size();
}
extern "C" void Host_ClipCacheCopy(wchar_t *buf, int buf_wchars) {
    if (!buf || buf_wchars <= 0) return;
    std::lock_guard<std::mutex> lock(clip_mutex);
    std::size_t n = clip_cache.size();
    if (n > (std::size_t)buf_wchars - 1) n = (std::size_t)buf_wchars - 1;
    std::memcpy(buf, clip_cache.data(), n * sizeof(wchar_t));
    buf[n] = L'\0';
}
extern "C" int Host_ClipWin32Open(void) {
    std::lock_guard<std::mutex> lock(clip_mutex);
    clip_pending = clip_cache;
    clip_open = true;
    clip_dirty = false;
    return 1;
}
extern "C" int Host_ClipWin32Close(void) {
    std::lock_guard<std::mutex> lock(clip_mutex);
    if (clip_open && clip_dirty && clip_pending != clip_cache) {
        clip_cache = clip_pending;
        clip_generation++;
    }
    clip_open = false;
    clip_dirty = false;
    return 1;
}
extern "C" int Host_ClipWin32Empty(void) {
    std::lock_guard<std::mutex> lock(clip_mutex);
    clip_pending.clear();
    clip_dirty = true;
    return 1;
}
/* Returns wchars needed including NUL (0 = no text).  Copies
 * at most buf_wchars-1 wchars plus NUL when buf is given. */
extern "C" int Host_ClipWin32Get(wchar_t *buf, int buf_wchars) {
    std::lock_guard<std::mutex> lock(clip_mutex);
    const std::wstring &src = clip_open ? clip_pending : clip_cache;
    if (src.empty()) return 0;
    if (buf && buf_wchars > 0) {
        std::size_t n = src.size();
        if (n > (std::size_t)buf_wchars - 1)
            n = (std::size_t)buf_wchars - 1;
        std::memcpy(buf, src.data(), n * sizeof(wchar_t));
        buf[n] = L'\0';
    }
    return (int)src.size() + 1;
}
extern "C" int Host_ClipWin32Set(const wchar_t *text) {
    std::lock_guard<std::mutex> lock(clip_mutex);
    clip_pending = text ? text : L"";
    clip_dirty = true;
    if (!clip_open) { /* defensive: commit immediately */
        if (clip_pending != clip_cache) {
            clip_cache = clip_pending;
            clip_generation++;
        }
    }
    return 1;
}
extern "C" int Host_ClipWin32Available(void) {
    std::lock_guard<std::mutex> lock(clip_mutex);
    return (clip_open ? clip_pending : clip_cache).empty() ? 0 : 1;
}

extern "C" void Host_ConfigRequestSnapshot(void) {
    Enqueue(DiskCommand::ConfigSnapshot, NULL, 0);
}
extern "C" int Host_ConfigSnapshotGeneration(void) {
    std::lock_guard<std::mutex> lock(config_mutex);
    return config_generation;
}
extern "C" int Host_ConfigSnapshotSize(void) {
    std::lock_guard<std::mutex> lock(config_mutex);
    return (int)config_snapshot.size();
}
extern "C" void Host_ConfigSnapshotCopy(char *buf, int buf_size) {
    if (!buf || buf_size <= 0) return;
    std::lock_guard<std::mutex> lock(config_mutex);
    std::size_t n = config_snapshot.size();
    if (n > (std::size_t)buf_size - 1) n = (std::size_t)buf_size - 1;
    std::memcpy(buf, config_snapshot.data(), n);
    buf[n] = '\0';
}
extern "C" void Host_ConfigApply(const char *section, const char *name,
                                 const char *value) {
    if (!section || !name) return;
    DiskCommand c;
    c.type = DiskCommand::ConfigApply;
    c.section = section;
    c.name = name;
    c.value = value ? value : "";
    c.drive = 0;
    c.action = 0;
    std::lock_guard<std::mutex> lock(queue_mutex);
    queue.push_back(c);
}
extern "C" void Host_ConfigSave(const char *path, int everything) {
    if (path && path[0])
        Enqueue(DiskCommand::ConfigSave, path, 0, everything);
}

extern "C" int Host_DiskStatus(char *buf, int buf_size) {
    std::lock_guard<std::mutex> lock(status_mutex);
    if (buf && buf_size > 0) {
        std::strncpy(buf, status_message.c_str(), (std::size_t)buf_size - 1);
        buf[buf_size - 1] = '\0';
    }
    return status_generation;
}
