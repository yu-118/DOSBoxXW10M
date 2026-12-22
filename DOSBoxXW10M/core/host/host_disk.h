// host_disk.h
//
// M2 disk-image mounting for the UWP frontend.
//
// Why this shape:
//   * UWP apps can only fopen() inside their container (LocalFolder)
//     plus the read-only install folder.  A FileOpenPicker path
//     outside the container is NOT openable by the core's plain
//     fopen()/CreateFileA() (drive_fat.cpp fopen_lock), so MainPage
//     copies the picked image into LocalFolder\disks\ first and hands
//     us the container path.  The original file is never modified;
//     guest writes land in the copy.
//   * Mounting itself reuses the core's own entry points
//     runImgmount()/runImgmountISO()/runBoot() from
//     src/dos/dos_programs.cpp -- the same functions the upstream
//     menu (MenuBrowseImageFile) calls after its file dialog.  No
//     keystroke injection, no IMGMOUNT typed by hand.
//   * Those functions mutate Drives[]/imageDiskList with no locking,
//     so like host_input they must run on the emulator thread.
//     The UI thread only enqueues; Host_DrainDiskCommands() runs
//     from GFX_Events() (tick loop, emulator thread).
//   * While a guest OS is running (dos_kernel_disabled), upstream
//     only allows CD image replacement from the menu; floppy/HDD
//     hot-swap and BOOT are refused here the same way.
//
// Paths are char* in the ANSI codepage, matching what the core
// passes to fopen()/CreateFileA() (core TUs are built without
// UNICODE).  MainPage converts from UTF-16 with CP_ACP.
//
// This header is plain C so the C++/CX MainPage can include it.

#ifndef DOSBOX_HOST_DISK_H
#define DOSBOX_HOST_DISK_H

#ifdef __cplusplus
extern "C" {
#endif

/* Call before starting the emulator thread.  path is the app
 * LocalFolder (no trailing separator needed).  Also becomes the
 * GetDOSBoxXPath() result, so config/resource lookup lands in a
 * writable container folder instead of "./" (install folder). */
void Host_SetLocalFolder(const char *path);
const char *Host_GetLocalFolder(void); /* "" if unset */

/* Call before starting the emulator thread.  Newline-separated
 * autoexec lines (mount/imgmount for LocalFolder\disks contents),
 * appended to control->auto_bat_additional by host_main.cpp. */
void Host_SetAutoexec(const char *lines);
const char *Host_GetAutoexec(void); /* "" if unset */

/* Call before starting the emulator thread.  Sound Blaster type
 * for [sblaster] sbtype: "sb16" / "sbpro2" / "sb1.5" / "none"
 * (patch27 menu; persisted by MainPage in LocalSettings, default
 * sb1.5 for Windows 3.1's bundled drivers).  Applied by
 * host_main.cpp after config parsing; changing it needs a
 * relaunch.  Unknown values are ignored (keep previous). */
void Host_SetSoundDevice(const char *sbtype);
const char *Host_GetSoundDevice(void); /* never NULL/empty */

/* patch49: DOS/V mode for [dosv] dosv: "off" / "jp" / "ko" /
 * "chs" / "cht" (DOS menu; persisted by MainPage in
 * LocalSettings "DosvMode").  [dosv] dosv is OnlyAtStart
 * (dosbox.cpp DOSBOX_RealInit reads it once, before the
 * fresh_boot loop), so host_main.cpp applies this after config
 * parsing and changing it needs an app restart -- VM/guest
 * reset does not re-run DOSBOX_RealInit.  Empty (the default,
 * menu never touched) means "follow the conf file".
 * Unknown values are ignored (keep previous). */
void Host_SetDosvMode(const char *mode);
const char *Host_GetDosvMode(void); /* "" = follow conf */

/* Enqueue a mount of a container-local image file.
 * drive: 0 = auto (floppy A/B, HDD C.., CD D.. by extension/size),
 *        or 'A'..'Z'.  An occupied drive is unmounted first
 *        (replace semantics), except while a guest OS runs. */
void Host_MountImage(const char *host_path, int drive);

/* Enqueue mount-by-number + BOOT (upstream menu boot path):
 * floppy -> 0/A:, HDD -> 2/C:.  drive 0 = auto as above.
 * This is the Windows 95 path: pick HDD image, BOOT. */
void Host_BootImage(const char *host_path, int drive);

/* Enqueue unmount of a drive letter ('A'..'Z'). */
void Host_UnmountDrive(int drive);

/* patch42 image swapping / creation.
 * Host_MountImages: newline-separated container paths mounted as
 * one swap chain on drive ('A'..'Z', or 0 = auto from the first
 * image).  All images must classify the same (all CD, or all
 * floppy/HDD); this is upstream IMGMOUNT with several paths /
 * runImgmountISO with several paths, so DriveManager and the
 * BIOS diskSwap list hold the chain and swap cycles it.
 * Host_ReplaceImage: kind 0 = floppy, 1 = CD; replaces the image
 * on the first mounted drive of that kind (A:/B: floppy, first
 * isoDrive), or mounts at A:/D: if none (upstream DOS menu
 * "Change current floppy/CD image...").
 * Host_CreateImage: create disks\<filename> with upstream
 * runImgmake (formatted FAT unless format=0 -> -nofs).  type is
 * an IMGMAKE -t value (fd_360/fd_400/fd_720/fd_1200/fd_1440/
 * fd_2880/hd_250/hd_520/hd_1gig/hd_2gig/hd_4gig/hd_8gig) or
 * "hd<sizeMB>" (10/20/50/100/512...).  Existing files are never
 * overwritten.  mount_drive: -1 = do not mount, 0 = auto,
 * else 'A'..'Z'.
 * Host_MountArchive: mount a .zip/.7z copied into disks\ via
 * upstream runMount (physfs), drive 'A'..'Z' or 0 = auto. */
/* patch63 quick launch (upstream メイン > クイック起動...):
 * host_path is a container-local copy the UI made of the
 * picked file (exe/com/bat under LocalFolder\quick\<name>\,
 * zip/7z/iso/img/... under disks\).  mode 0 = mount only,
 * 1 = primary action: run the program (folder mounted on
 * the first free drive, DOS_Shell::Execute, upstream
 * MenuBrowseProgramFile), mount archive + DIR, mount CD
 * (D: preferred) + SETUP/INSTALL if present else DIR, or
 * BOOT a floppy/HDD image.  Refused while paused; while a
 * guest OS runs only the CD swap is done (upstream rule),
 * everything else is refused with a status message. */
void Host_QuickLaunch(const char *host_path, int mode);
void Host_MountImages(const char *host_paths_newline, int drive);
void Host_ReplaceImage(const char *host_path, int kind);
void Host_CreateImage(const char *filename, const char *type,
                      int format, int mount_drive);
void Host_MountArchive(const char *host_path, int drive);

/* patch48 drive options (upstream drive menu folder mount /
 * read-only options / save to disk image).
 * Host_MountFolder: mount a container-local folder (the UI has
 * already copied the picked folder into LocalFolder\folders\;
 * a picker path outside the container is not fopen-able by the
 * core, and FutureAccessList does not help plain fopen).
 * drive 'A'..'Y'; type 0 = HDD/dir, 1 = CD-ROM, 2 = floppy;
 * readonly = MOUNT -ro (also sets mountfro[drive]); label is a
 * sanitized volume label or ""/NULL.  Replace semantics; refused
 * while a guest OS runs, like upstream.
 * Host_SaveDriveImage: convert the drive (folder mounts; image
 * drives are refused like upstream) to LocalFolder\exports\
 * <filename> via saveDiskImage/imageDisk.  Never overwrites.
 * Host_SetMountReadOnly: upstream mountfro (kind 0) / mountiro
 * (kind 1) per-drive toggles; affect the next mount only. */
void Host_MountFolder(const char *host_path, int drive, int type,
                      int readonly, const char *label);
void Host_SaveDriveImage(int drive, const char *filename);
void Host_SetMountReadOnly(int drive, int kind, int on);

/* patch42 drive/IDE information text (emulator thread fills it,
 * UI polls the generation like the config snapshot).
 * kind: 0 = all mounted drives, 1 = BIOS drive numbers
 * (imageDiskList, upstream ShowDriveNumber), 2 = IDE status
 * (upstream GetIDEInfo), 3 = one drive (drive 'A'..'Z',
 * upstream drive information dialog). */
void Host_InfoRequest(int kind, int drive);
int Host_InfoGeneration(void);
int Host_InfoSize(void);
void Host_InfoCopy(char *buf, int buf_size);

/* Emulator thread only: execute queued commands.
 * Called from GFX_Events() in host_stubs.cpp. */
void Host_DrainDiskCommands(void);

/* patch32/33/35 menu actions (emulator thread, via the disk-command
 * queue): 1=cycle up, 2=cycle down, 3=set cycles to arg,
 * 4=reset virtual machine, 5=reboot guest system,
 * 6=APM power button, 7=turbo toggle (DOSBOX_UnlockSpeed2),
 * 8=normal speed (DOSBOX_NormalSpeed), 9=speed up
 * (DOSBOX_SpeedUp), 10=speed down (DOSBOX_SlowDown),
 * 11=toggle auto cycles (upstream CPU_ToggleAutoCycles logic:
 * max -> fixed CPU_CyclesSet -> auto -> max).
 * patch39 video: 12=clear screen, 13=text background intensity,
 * 14=text blinking intensity, 15=set text mode lines (arg 0..7 =
 * 80x25/80x43/80x50/80x60/132x25/132x43/132x50/132x60),
 * 16=vsync mode (arg 0=off 1=on 2=force 3=host; also writes
 * [vsync] vsyncmode), 17=force refresh rate (arg = Hz*100,
 * 0=unlock; upstream vga_force_refresh_rate).  4/5 throw the
 * upstream int reboot signal out of Host_DrainDiskCommands;
 * host_main.cpp's fresh_boot loop catches it.  They also clear
 * the pause flag.
 * patch41 DOS menu: 18=DOS version (arg=major*100+minor, e.g.
 * 710; sets dos.version live like upstream dos_ver_set and
 * [dos] ver), 19=LFN (arg -1=auto 1=on 0=off; enablelfn/uselfn
 * + [dos] lfn), 20=EMS (arg 0=true 1=emsboard 2=emm386
 * 3=false; [dos] ems + EMS shutdown/startup like upstream),
 * 21=INT33 mouse toggle, 22=mouse Y reverse toggle,
 * 23=HDD rate limit toggle, 24=floppy rate limit toggle,
 * 25=A20 gate toggle, 26=quick reboot toggle,
 * 27=sync host date/time toggle, 28=config-as-shell-commands
 * toggle, 29=host autorun toggle, 30=host path translation
 * toggle, 31=host wait toggle, 32=host quiet toggle,
 * 33=rescan all drives, 34=swap floppy, 35=swap CD.
 * patch42: 36=swap one drive (arg = 0..25, upstream
 * swapInDrive), 37=rescan one drive (arg = 0..25).
 * patch48: 38=boot from drive (arg = 0..25, upstream
 * MenuBootDrive: runBoot -Q <letter>:).
 * patch54 sound menu (upstream def_menu_sound): 39=volume up
 * (MAPPER_VolumeUp), 40=volume down, 41=recording volume up
 * (MAPPER_RecVolumeUp), 42=recording volume down,
 * 43=mute toggle (MENU_mute), 44=swap stereo toggle
 * (MENU_swapstereo).
 * patch54 clipboard (upstream SharedClipboard + MainHostKey):
 * 45=quick edit toggle (direct_mouse_clipboard),
 * 46=clip mouse button (arg 2=middle 3=right 4=arrows;
 * also writes [sdl] clip_mouse_button),
 * 47=DOS clipboard device toggle (dos_clipboard_device_access
 * 4<->1, upstream callback; also writes [dos] dos clipboard
 * device enable), 48=DOS clipboard API toggle
 * (clipboard_dosapi; also writes [dos] dos clipboard api),
 * 49=BIOS paste toggle (clipboard_biospaste; also writes
 * [sdl] clip_paste_bios), 50=copy all screen text
 * (CopyClipboard(2)), 51=paste from clipboard
 * (PasteClipboard(true); text comes from the clipboard cache
 * below, which the UI fills from the UWP clipboard first),
 * 52=stop paste (PasteClipStop), 53=host key (arg 0=mapper
 * 1=Ctrl+Alt 2=Ctrl+Shift 3=Alt+Shift; hostkeyalt),
 * 54=clipboard selection drag start, 55=drag move,
 * 56=drag end (arg = guest x | guest y<<16; upstream
 * HandleMouseButton/Motion selection: drag copies the
 * selected text, a click without drag pastes),
 * 57=clipboard arrow-key selection (arg 0=Esc 1=Home 2=End
 * 3=Left 4=Right 5=Up 6=Down; ClipKeySelect),
 * 58=clear selection highlight (left press with modifier,
 * upstream).
 * patch66 PC-98 options (upstream vid_pc98_* callbacks):
 * 59 with arg 0=US keyboard layout, 1=200-line scanline,
 * 2=4 display partitions, 3=5MHz GDC clock, 4=PIT 4MHz,
 * 5=PIT 5MHz, 6=EGC, 7=GRCG, 8=analog display,
 * 9=analog 256-color, 10=188+ user CG, 11=clear text layer,
 * 12=clear graphics layer.  Toggles write the live globals
 * plus the [pc98] config value, as upstream; refused unless
 * machine=pc98 is running. */
void Host_MenuAction(int action, int arg);
/* patch71: remaining grey menu items. */
void Host_LoadLanguageFile(const char *container_path);
void Host_SetSaveFile(const char *container_path);
void Host_SetPauseInterrupts(int on);
int Host_IsPauseInterrupts(void);
void Host_LogSetEnabled(int on);
void Host_LogClear(void);
int Host_WavCaptureToggle(const char *container_path);
int Host_MidiCaptureToggle(const char *container_path);
int Host_LogCopyText(char *buf, int buf_size);

/* patch35 CPU menu state.  The UI cannot read control/CPU globals
 * (emulator thread owns them), so it enqueues a query and polls
 * the generation; buf receives
 * "core=<v>;cputype=<v>;turbo=<0|1>;speed=<percent>;
 *  autocycle=<max|auto|off>;cyclemax=<n>".
 * State is also refreshed after every CPU menu action and every
 * [cpu] config apply, so checks converge without extra queries.
 * Safe to call from any thread. */
void Host_CpuRequestState(void);
int Host_CpuState(char *buf, int buf_size);

/* patch39 video menu state, same pattern as Host_CpuState.
 * buf receives semicolon fields:
 *   aspect=<0|1>;aspect_ratio=<x:y>;frameskip=<n>;char9=<0|1>;
 *   doublescan=<0|1>;modeswitch=<0|1>;overscan=<n>;
 *   vsyncmode=<off|on|force|host>;preventcapture=<v>;
 *   machine=<v>;vmemsize=<n>;output=<v>;scaler=<type>;
 *   scalerforce=<0|1>;showdetails=<0|1>;showmenu=<0|1>;
 *   transparency=<n>;overscancolor=<RRGGBB>;titlebar=<text>;
 *   pc98active=<0|1>;pc98uskb=<0|1>;pc98scanline=<0|1>;
 *   pc984parts=<0|1>;pc985mhzgdc=<0|1>;pc98pit=<4|5>;
 *   pc98egc=<0|1>;pc98grcg=<0|1>;pc98analog=<0|1>;
 *   pc98analog256=<0|1>;pc98188=<0|1>
 * The pc98* fields are the live globals (patch66; upstream
 * menu checks read those, pc98pit normalized from config).
 * Refreshed after video menu actions and after config applies to
 * [render]/[sdl]/[video]/[vsync]/[dosbox]/[pc98].  Any thread. */
void Host_VideoRequestState(void);
int Host_VideoState(char *buf, int buf_size);

/* patch41 DOS menu state, same pattern.  buf fields:
 *   vermaj=<n>;vermin=<n>;lfn=<-2|-1|0|1>;uselfn=<0|1>;
 *   ems=<v>;xms=<0|1>;umb=<0|1>;mouseint33=<0|1>;
 *   mouseyrev=<0|1>;hddrate=<n>;floppyrate=<n>;a20=<0|1>;
 *   quickreboot=<0|1>;synctime=<0|1>;shellcmd=<0|1>;
 *   winautorun=<0|1>;starttranspath=<0|1>;startwait=<0|1>;
 *   startquiet=<0|1>
 * vermaj/vermin/lfn/uselfn/a20 and the toggles are the live
 * globals (upstream menu reads those); ems/xms/umb are the
 * [dos] config values.  Refreshed after DOS menu actions and
 * [dos] config applies.  Any thread. */
void Host_DosRequestState(void);
int Host_DosState(char *buf, int buf_size);

/* patch54 sound/clipboard menu state, same pattern as
 * Host_CpuState.  buf fields:
 *   vol=<0..100>;recvol=<0..100>;mute=<0|1>;swap=<0|1>;
 *   quickedit=<0|1>;mbutton=<2|3|4>;clipdevice=<0..4>;
 *   clipdosapi=<0|1>;clipbios=<0|1>;hostkey=<0..3>;
 *   pasting=<0|1>
 * vol/recvol are parsed from mixerinfo() MASTER/RECORD (the
 * mixer struct itself is private to mixer.cpp).  Refreshed
 * after sound/clipboard menu actions and [sdl]/[dos] config
 * applies.  The first query also applies the [sdl] clip_*
 * config values to the frontend globals (mbutton, modifier,
 * clipboard_biospaste, paste_speed), which upstream reads in
 * SDL_Init; later queries never override menu choices.
 * Any thread. */
void Host_SoundClipRequestState(void);
int Host_SoundClipState(char *buf, int buf_size);

/* patch54 shared clipboard cache.  The core's clipboard code
 * (src/misc/clipboard.cpp, DOS clipboard device/API in
 * dos_devices.cpp/dos_misc.cpp) talks to the Win32 clipboard
 * (OpenClipboard/GetClipboardData/SetClipboardData), which UWP
 * does not offer; host_win32_shim.cpp serves those calls from
 * this UTF-16 cache instead.  The UI thread owns the real UWP
 * clipboard (Windows.ApplicationModel.DataTransfer.Clipboard)
 * and mirrors it here: Host_ClipCacheSet on UWP content
 * change / before paste, and polls Host_ClipCacheGeneration
 * in OnTick to push guest-side copies back to the UWP
 * clipboard.  Generation increments on every cache change
 * from either side.  Any thread. */
void Host_ClipCacheSet(const wchar_t *text);
int Host_ClipCacheGeneration(void);
int Host_ClipCacheSize(void); /* UTF-16 code units, excl. NUL */
void Host_ClipCacheCopy(wchar_t *buf, int buf_wchars);

/* patch32 pause: UI sets the flag; GFX_Events (host_stubs.cpp)
 * waits while paused, which stops the tick loop/emulation.
 * Disk commands still drain so unmount etc. work while paused. */
void Host_SetPaused(int paused);
int Host_IsPaused(void);

/* patch34 configuration tool.  All control/Section access happens
 * on the emulator thread via the same queue: the UI requests a
 * snapshot, polls its generation, and reads the serialized text
 * (tab-separated, backslash-escaped fields; see host_disk.cpp).
 * Apply uses Section::HandleInputline (which fires onpropchange,
 * like upstream sdl_gui.cpp); save uses Config::PrintConfig. */
void Host_ConfigRequestSnapshot(void);
int Host_ConfigSnapshotGeneration(void);
int Host_ConfigSnapshotSize(void); /* bytes, excluding NUL */
void Host_ConfigSnapshotCopy(char *buf, int buf_size);
void Host_ConfigApply(const char *section, const char *name,
                      const char *value);
void Host_ConfigSave(const char *path, int everything);

/* Status for the UI: returns a generation counter that increments
 * on every completed/failed command; buf receives an ASCII message
 * such as "Mounted C: win95.img" or "Mount failed: ...".
 * Safe to call from any thread. */
int Host_DiskStatus(char *buf, int buf_size);

#ifdef __cplusplus
}
#endif

#endif /* DOSBOX_HOST_DISK_H */
