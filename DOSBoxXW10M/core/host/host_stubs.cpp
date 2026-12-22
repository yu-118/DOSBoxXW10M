// host_stubs.cpp
//
// Minimal replacements for the frontend pieces of upstream
// src/gui/sdlmain.cpp, src/gui/sdl_mapper.cpp, src/gui/sdl_gui.cpp,
// src/gui/midi.cpp and src/debug/debug.cpp that the M1 core files
// reference. Rendering itself lives in host_render.cpp, the menu in
// host_menu.cpp, SDL library calls in host_sdl_shim.cpp.
//
// Everything here is intentionally inert for M1 (DOS prompt on screen):
// no window, no mouse capture, no mapper UI, no MIDI output, no
// debugger. State the core reads back (sdl block, pixel-format globals,
// mouselocked) is given the sane values documented inline.
//
// Deliberately NOT defined here (another file already defines them):
// ToggleMenu/Reflect_Menu (host_menu.cpp); MENU_get_mute/
// MENU_get_swapstereo and MAPPER_VolumeUp/Down/MuteAWE (core mixer.cpp);
// vmware_mouse and VMWARE_Mouse*/VMWARE_ScreenParams (core mouse.cpp);
// GFX_palette32bpp (host_render.cpp); MIDI_OnSectionPropChange (core
// mpu401.cpp, which calls the MIDI_GUI_OnSectionPropChange stub below).
//
//  Copyright (C) 2002-2021  The DOSBox Team
//
//  This program is free software; you can redistribute it and/or modify
//  it under the terms of the GNU General Public License as published by
//  the Free Software Foundation; either version 2 of the License, or
//  (at your option) any later version.
//
//  This program is distributed in the hope that it will be useful,
//  but WITHOUT ANY WARRANTY; without even the implied warranty of
//  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
//  GNU General Public License for more details.
//
//  You should have received a copy of the GNU General Public License along
//  with this program; if not, write to the Free Software Foundation, Inc.,
//  51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.

#if defined(WIN32)
#include <windows.h>
#endif

#include <cstdint>

#include "dosbox.h"
#include "video.h"
#include "render.h"
#include "mapper.h"
#include "menu.h"
#include "menudef.h"
#include "sdlmain.h"
#include "midi.h"
#include "control.h"
#include "logging.h"
#include "debug.h"
#include "dos_inc.h" /* BuiltinFileBlob */
#include "programs.h"
#include "host_input.h" /* Host_DrainInput (M2) */
#include "host_disk.h"  /* Host_DrainDiskCommands (M2 disk mount) */
#include "callback.h" /* CALLBACK_Idle (patch71 pause w/ interrupts) */
#include <cstdio>

#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

/* From host_render.cpp. */
const uint32_t *Host_GetFramebuffer(int *width, int *height,
                                    int *pitch_bytes,
                                    uint64_t *frame_counter);
void Host_LockFramebuffer(void);
void Host_UnlockFramebuffer(void);

/* ---- pixel-format globals (upstream: sdlmain.cpp GFX_LogSDLState) ------- */
/* Host framebuffer is BGRA8888 (memory B,G,R,A). Publishing these shifts
 * makes vga_dac.cpp build xlat32[] in exactly that layout. */

uint32_t GFX_Rmask = 0x00FF0000u;
unsigned char GFX_Rshift = 16;
uint32_t GFX_Gmask = 0x0000FF00u;
unsigned char GFX_Gshift = 8;
uint32_t GFX_Bmask = 0x000000FFu;
unsigned char GFX_Bshift = 0;
uint32_t GFX_Amask = 0xFF000000u;
unsigned char GFX_Ashift = 24;
unsigned char GFX_bpp = 32;

unsigned int GFX_GetBShift() { return GFX_Bshift; }

Bitu GFX_GetRGB(uint8_t red, uint8_t green, uint8_t blue) {
    return 0xFF000000u | ((Bitu)red << GFX_Rshift) |
           ((Bitu)green << GFX_Gshift) | ((Bitu)blue << GFX_Bshift);
}

/* ---- SDL_Block and friends (upstream: sdlmain.cpp) ----------------------- */

namespace {
/* vga_draw.cpp's debug overlay dereferences sdl.surface->format, so
 * provide a static fake surface describing the host framebuffer
 * instead of leaving it NULL. */
SDL_PixelFormat host_pixel_format = {};
SDL_Surface host_surface = {};

struct HostSdlInit {
    HostSdlInit() {
        host_pixel_format.format = SDL_PIXELFORMAT_BGRA8888;
        host_pixel_format.BitsPerPixel = 32;
        host_pixel_format.BytesPerPixel = 4;
        host_pixel_format.Rmask = GFX_Rmask;
        host_pixel_format.Gmask = GFX_Gmask;
        host_pixel_format.Bmask = GFX_Bmask;
        host_pixel_format.Amask = GFX_Amask;
        host_pixel_format.Rshift = GFX_Rshift;
        host_pixel_format.Gshift = GFX_Gshift;
        host_pixel_format.Bshift = GFX_Bshift;
        host_pixel_format.Ashift = GFX_Ashift;
        host_surface.format = &host_pixel_format;
        host_surface.w = 720;
        host_surface.h = 1280;
        host_surface.pitch = 720 * 4;
        host_surface.clip_rect = {0, 0, 720, 1280};
    }
};
HostSdlInit host_sdl_init;
} /* namespace */

SDL_Block sdl;
ScreenSizeInfo screen_size_info;
Bitu frames = 0;
Bitu userResizeWindowWidth = 0;
Bitu userResizeWindowHeight = 0;
Bitu currentWindowWidth = 720;
Bitu currentWindowHeight = 1280;
bool mouselocked = false;

#if defined(WIN32)
BOOL CALLBACK EnumDispProc(HMONITOR, HDC, RECT *, LPARAM) { return FALSE; }
#endif

/* Called from host_main before emulation starts to fill in sdl defaults
 * that need the fake surface (static-init order safe). */
void Host_InitSdlBlock(void) {
    sdl.inited = true;
    sdl.active = true;
    sdl.updating = false;
    sdl.desktop.type = SCREEN_SURFACE;
    sdl.desktop.want_type = SCREEN_SURFACE;
    sdl.desktop.fullscreen = true; /* UWP app is always fullscreen-ish */
    sdl.desktop.bpp = 32;
    sdl.surface = &host_surface;
    sdl.window = NULL;
    sdl.clip = {0, 0, 720, 1280};
    sdl.mouse.locked = false;
    sdl.mouse.xsensitivity = 100;
    sdl.mouse.ysensitivity = 100;
}

/* ---- GFX_* (include/video.h, sdlmain.h; upstream sdlmain.cpp) ----------- */

/* patch54 clipboard paste (upstream sdlmain.cpp tick):
 * PasteClipboardNext feeds one queued character per call
 * (BIOS keyboard buffer or key strokes); upstream calls it
 * every paste_speed ticks ([sdl] clip_paste_speed, applied
 * to the global by host_disk.cpp).  File-scope declarations
 * for linkage. */
extern int paste_speed;
bool PasteClipboardNext(void);

void GFX_Events(void) {
    /* Input pump contact point from the tick loop (dosbox.cpp), on
     * the emulator thread.  M2: replay queued UWP keyboard/mouse
     * events into the core here (see host_input.h). */
    Host_DrainInput();
    /* patch54: drive clipboard paste at the configured speed.
     * Same throttle as upstream: paste_speed <= 0 means every
     * tick is skipped only when 0... upstream: if (paste_speed
     * && (ticker++ % paste_speed) == 0).  A negative value
     * (bad conf) is treated as 1 here to avoid modulo traps.
     * While paused the loop below blocks, so paste pauses too. */
    {
        static int paste_ticker = 0;
        int speed = paste_speed < 0 ? 1 : paste_speed;
        if (speed && (paste_ticker++ % speed) == 0)
            PasteClipboardNext();
    }
    /* Queued mount/boot/unmount commands from the UI thread run
     * here too: runImgmount/runBoot mutate Drives[] unlocked, so
     * they belong on the emulator thread (see host_disk.h). */
    Host_DrainDiskCommands();
    /* patch32 pause (メイン>一時停止): block the tick loop here
     * until the UI unpauses.  Input/disk queues keep draining so
     * menu actions and unmount work while paused; guest keys
     * queued meanwhile replay on resume. */
    /* patch71 一時停止(割込みは有効): upstream
     * PauseWithInterruptsEnabled loops CALLBACK_Idle so IRQ
     * handlers keep running while the guest main flow is
     * held.  The UI clears the flag directly
     * (Host_SetPauseInterrupts), so no queue deadlock. */
    while (Host_IsPauseInterrupts()) {
        CALLBACK_Idle();
        Host_DrainDiskCommands();
    }
    while (Host_IsPaused()) {
#if defined(WIN32)
        Sleep(50);
#endif
        Host_DrainDiskCommands();
    }
}

void GFX_SetPalette(Bitu start, Bitu count, GFX_PalEntry *entries) {
    if (!entries) return;
    for (Bitu i = 0; i < count && start + i < 256; i++)
        RENDER_SetPal((uint8_t)(start + i), entries[i].r, entries[i].g,
                      entries[i].b);
}

Bitu GFX_GetBestMode(Bitu flags) { return flags | GFX_CAN_32; }

Bitu GFX_SetSize(Bitu width, Bitu height, Bitu flags, double /*scalex*/,
                 double /*scaley*/, GFX_CallBack_t callback) {
    sdl.draw.width = (uint32_t)width;
    sdl.draw.height = (uint32_t)height;
    sdl.draw.flags = flags;
    sdl.draw.callback = callback;
    currentWindowWidth = width;
    currentWindowHeight = height;
    host_surface.w = (int)width;
    host_surface.h = (int)height;
    host_surface.pitch = (int)width * 4;
    host_surface.clip_rect = {0, 0, (int)width, (int)height};
    sdl.clip = host_surface.clip_rect;
    return GFX_CAN_32 | GFX_RGBONLY;
}

void GFX_TearDown(void) {}
void GFX_SetShader(const char * /*src*/) {}
void GFX_ResetScreen(void) { RENDER_SetForceUpdate(true); }
void GFX_RestoreMode(void) {}
void GFX_Start(void) { sdl.active = true; }
void GFX_Stop(void) { sdl.active = false; }
void GFX_SwitchFullScreen(void) {}
void GFX_SwitchFullscreenNoReset(void) {}
void GFX_SwitchLazyFullscreen(bool /*lazy*/) {}
bool GFX_LazyFullscreenRequested(void) { return false; }
bool GFX_IsFullscreen(void) { return true; }
bool GFX_IsModeswitch(void) { return false; }
void GFX_UpdateSDLCaptureState(void) {}
void GFX_LosingFocus(void) {}

#if defined(WIN32)
bool GFX_SDLUsingWinDIB(void) { return false; }
#endif

bool GFX_StartUpdate(uint8_t *&pixels, Bitu &pitch) {
    /* Only reached from the USE_TTF path in vga_draw.cpp, which is
     * compiled out (C_FREETYPE off). Provide the framebuffer anyway. */
    int w = 0, h = 0, p = 0;
    Host_LockFramebuffer();
    const uint32_t *fb = Host_GetFramebuffer(&w, &h, &p, nullptr);
    Host_UnlockFramebuffer();
    if (!fb) return false;
    pixels = (uint8_t *)fb;
    pitch = (Bitu)p;
    return true;
}

void GFX_EndUpdate(const uint16_t * /*changedLines*/) {}

void GFX_GetSize(int &width, int &height, bool &fullscreen) {
    int w = 0, h = 0;
    Host_LockFramebuffer();
    Host_GetFramebuffer(&w, &h, nullptr, nullptr);
    Host_UnlockFramebuffer();
    width = w > 0 ? w : 720;
    height = h > 0 ? h : 1280;
    fullscreen = true;
}

void GFX_CaptureMouse(void) { mouselocked = true; sdl.mouse.locked = true; }
void GFX_CaptureMouse(bool capture) {
    mouselocked = capture;
    sdl.mouse.locked = capture;
}
void CaptureMouseNotify() {}
void CaptureMouseNotify(bool /*capture*/) {}
void GFX_ReleaseMouse(void) {
    mouselocked = false;
    sdl.mouse.locked = false;
}

/* Declared locally at core call sites (dos.cpp, programs.cpp, ...). */
bool GFX_GetPreventFullscreen(void) { return false; }
void GFX_ForceRedrawScreen(void) { RENDER_SetForceUpdate(true); }
void GFX_EndTextLines(bool /*force*/) {}
void GFX_SetResizeable(bool /*enable*/) {}
SDL_Window *GFX_GetSDLWindow(void) { return NULL; }

void GFX_SetTitle(int32_t /*cycles*/, int /*frameskip*/, Bits /*timing*/,
                  bool /*paused*/) {
    /* Title-bar status; the UWP frontend can surface this later. */
}

/* sdlmain.h declarations */
void GFX_DrawSDLMenu(DOSBoxMenu & /*menu*/,
                     DOSBoxMenu::displaylist & /*dl*/) {}
void GFX_LogSDLState(void) {}
void GFX_SDL_Overscan(void) {}
void GFX_SetIcon(void) {}
void GFX_ForceFullscreenExit(void) {}
void SDL_rect_cliptoscreen(SDL_Rect &r) {
    if (r.x < 0) r.x = 0;
    if (r.y < 0) r.y = 0;
}
void UpdateWindowDimensions(void) {}
void UpdateWindowDimensions(Bitu width, Bitu height) {
    currentWindowWidth = width;
    currentWindowHeight = height;
}
void DoKillSwitch() {}
void ResetSystem(bool /*pressed*/) {}
void PauseDOSBox(bool /*pressed*/) {}
int GetNumScreen() { return 1; }
int GetDisplayNumber(void) { return 0; }

bool systemmessagebox(char const *aTitle, char const *aMessage,
                      char const * /*aDialogType*/,
                      char const * /*aIconType*/, int aDefaultButton) {
    LOG_MSG("systemmessagebox: %s: %s", aTitle ? aTitle : "",
            aMessage ? aMessage : "");
    /* No dialog in M1: answer with the default button (1 == yes/ok in
     * upstream callers). */
    return aDefaultButton == 1;
}

#if defined(C_SDL2)
SDL_Window *GFX_SetSDLWindowMode(uint16_t /*width*/, uint16_t /*height*/,
                                 SCREEN_TYPES /*screenType*/) {
    return NULL; /* glide.cpp checks for NULL before using it */
}
void GFX_KeyboardCapture(bool /*enabled*/) {}
#endif

/* ---- mapper (include/mapper.h; upstream sdl_mapper.cpp) ------------------ */
/* Handlers are discarded, but ret_menuitem must be a valid item:
 * callers immediately do item->set_text(...) on it. Naming follows
 * upstream: "mapper_" + eventname. */

void MAPPER_AddHandler(MAPPER_Handler * /*handler*/, MapKeys /*key*/,
                       Bitu /*mods*/, char const *const eventname,
                       char const *const buttonname,
                       DOSBoxMenu::item **ret_menuitem) {
    DOSBoxMenu::item &menuitem = mainMenu.alloc_item(
        DOSBoxMenu::item_type_id,
        std::string("mapper_") + (eventname ? eventname : ""));
    menuitem.set_mapper_event(std::string("hand_") +
                              (eventname ? eventname : ""));
    if (ret_menuitem == NULL) {
        if (buttonname) menuitem.set_text(buttonname);
    } else {
        *ret_menuitem = &menuitem;
    }
}

void MAPPER_Init(void) {}
void MAPPER_StartUp() {}
void MAPPER_Run(bool /*pressed*/) {}
void MAPPER_RunEvent(Bitu) {}
void MAPPER_RunInternal() {}
void MAPPER_LosingFocus(void) {}
void MAPPER_CheckEvent(SDL_Event * /*event*/) {}
void MAPPER_ReleaseAllKeys(void) {}
void MAPPER_UpdateJoysticks(void) {}

std::string mapper_event_keybind_string(const std::string & /*x*/) {
    return std::string();
}

std::map<std::string, std::string> get_event_map() {
    return std::map<std::string, std::string>();
}

/* Declared locally in dos_programs.cpp / shell_cmds.cpp. */
std::vector<std::string> MAPPER_GetEventNames(const std::string & /*prefix*/) {
    return std::vector<std::string>();
}
void MAPPER_AutoType(std::vector<std::string> & /*sequence*/,
                     const uint32_t /*wait_ms*/,
                     const uint32_t /*pacing_ms*/, bool /*choice*/) {}

/* ---- MIDI (include/midi.h; upstream src/gui/midi.cpp) -------------------- */
/* No MIDI output device in M1: bytes are dropped, availability is
 * false. DB_Midi state still exists for savestate/core references. */

DB_Midi midi;
bool roland_gs_sysex = true;

MidiHandler *handler_list = NULL;

MidiHandler::MidiHandler() {
    next = handler_list;
    handler_list = this;
}

/* patch71 MIDI 出力を保存: record the raw MIDI byte stream
 * (MPU-401 output) to a container file while enabled. */
static std::FILE *g_midi_capture = nullptr;
extern "C" int Host_MidiCaptureToggleImpl(const char *path) {
    if (g_midi_capture) {
        std::fclose(g_midi_capture);
        g_midi_capture = nullptr;
        return 0;
    }
    if (!path || !path[0]) return -1;
    g_midi_capture = std::fopen(path, "wb");
    return g_midi_capture ? 1 : -1;
}
void MIDI_RawOutByte(uint8_t data) {
    if (g_midi_capture) std::fputc(data, g_midi_capture);
}
bool MIDI_Available(void) { return false; }
void MIDI_ListHandler(Program *caller, const char *name) {
    if (caller)
        caller->WriteOut("MIDI handler not available - %s\n",
                         name ? name : "");
}
void MIDI_Init() { midi.available = false; midi.handler = NULL; }
/* dosbox.cpp declares this overload (unused upstream); provide it so
 * either call site links. */
void MIDI_Init(Section * /*sec*/) { MIDI_Init(); }
void MIDI_GUI_OnSectionPropChange(Section * /*x*/) {}

/* ---- GUI / menu callbacks (upstream sdl_gui.cpp, menu_callback.cpp) ----- */

void GUI_Run(bool /*pressed*/) {}
void GUI_Shortcut(int /*select*/) {}
void AllocCallback1(void) {}
void AllocCallback2(void) {}
bool DOSBox_Paused() { return false; }

/* Referenced by core files; definitions live in excluded frontend
 * files (menu.cpp, output_ttf.cpp, parport/printer.cpp). */
void DOSBox_SetSysMenu(void) {}
void UpdateDefaultPrinterFont(void) {}
void resetFontSize(void) {}
void ttf_reset_colors(void) {}

/* ---- debugger (include/debug.h; upstream src/debug/debug.cpp) ----------- */
/* C_DEBUG/C_HEAVY_DEBUG are off, so core call sites are compiled out;
 * these exist so the symbols resolve if a guard differs. */

Bitu debugCallback = 0;

void DEBUG_SetupConsole(void) {}
void DEBUG_DrawScreen(void) {}
bool DEBUG_Breakpoint(void) { return false; }
bool DEBUG_IntBreakpoint(uint8_t /*intNum*/) { return false; }
void DEBUG_Enable(bool /*pressed*/) {}
void DEBUG_CheckExecuteBreakpoint(uint16_t /*seg*/, uint32_t /*off*/) {}
bool DEBUG_ExitLoop(void) { return false; }
void DEBUG_RefreshPage(char /*scroll*/) {}
Bitu DEBUG_EnableDebugger(void) { return 0; }
bool DEBUG_HeavyIsBreakpoint(void) { return false; }
void DEBUG_HeavyWriteLogInstruction(void) {}

/* ---- excluded-subsystem leftovers referenced by core --------------------- */
/* addipx/addne2k are defined in excluded ipx.cpp/ne2000.cpp but read by
 * dos_programs.cpp/shell.cpp; the builtin blobs live in excluded
 * glide2x.cpp/ne2000bin.cpp and are registered only when the flags are
 * true, which they never are here. PARALLEL_ProgramStart/runParallel
 * live in excluded parport.cpp. */

bool addipx = false;
bool addne2k = false;

namespace {
const unsigned char empty_blob_data[1] = {0};
} /* namespace */

struct BuiltinFileBlob bfb_GLIDE2X_OVL = {"GLIDE2X.OVL", empty_blob_data, 0};
struct BuiltinFileBlob bfb_NE2000_COM = {"NE2000.COM", empty_blob_data, 0};

void PARALLEL_ProgramStart(Program **make) {
    /* No parallel port in M1. PROGRAMS_MakeFile stores the pointer;
     * a NULL program must not be run. See host/README.md. */
    if (make) *make = NULL;
}
void runParallel(const char * /*str*/) {}
