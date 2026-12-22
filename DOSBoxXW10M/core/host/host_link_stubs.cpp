#define HAVE_STDIO_H 1 /* SDL_rwops.h: expose hidden.stdio member */
// host_link_stubs.cpp
//
// Definitions for the symbols the M1 core references but whose upstream
// definitions live in files excluded from the UWP build (src/gui/
// sdlmain.cpp, sdl_mapper.cpp, sdl_gui.cpp, menu_callback.cpp,
// src/debug/, src/output/output_ttf.cpp, the PC-98 hardware files,
// src/hardware/parport/, src/hardware/RetroWaveLib/, the ASPI CD-ROM
// backend, ...).  The list is exactly the unresolved-symbol set of
// build6.log (144 unique symbols); nothing else is defined here, so
// there is no overlap with host_stubs.cpp / host_menu.cpp /
// host_sdl_shim.cpp / the compiled core.
//
// Types and initial values were taken from the upstream declarations
// and definitions (headers included below where the type is not a
// plain scalar).  Array globals are defined as arrays with the same
// extent as upstream; MSVC mangles them as pointers, matching the
// references.  Behaviour is inert: PC-98 state exists but stays
// zeroed (PC-98 is out of M1 scope), menu/TTF/ASPI entry points fail
// or do nothing, which the callers already handle.
//
// LOG::operator() and DEBUG_ShowMsg format into a fixed buffer and
// send it to OutputDebugStringA under MSVC (visible in the VS debug
// output), stderr otherwise.  That keeps early-boot diagnostics
// available without a console; severity/type filtering from upstream
// debug.cpp is not reproduced.
//
//  Copyright (C) 2002-2021  The DOSBox Team
//
//  This program is free software; you can redistribute it and/or modify
//  it under the terms of the GNU General Public License as published by
//  the Free Software Foundation; either version 2 of the License, or
//  (at your option) any later version.

#if defined(WIN32)
#include <windows.h>
#endif

#include <cstdlib>
#include <cstdarg>
#include <istream>
#include <ostream>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#include <mutex>
#include <deque>

#include "dosbox.h"
#include "logging.h"    /* LOG, DEBUG_ShowMsg */
#include "mouse.h"      /* MOUSE_EMULATION, Mouse_AutoLock */
#include "dos_inc.h"    /* BuiltinFileBlob */
#include "pc98_gdc.h"   /* PC98_GDC_state, egc_quad, gdc_defsync* */
#include "pc98_dac.h"   /* pc98_text_palette, pc98_pal_* */
#include "dos/cdrom.h"  /* CDROM_Interface_Aspi, TMSF */
#include "hardware/RetroWaveLib/RetroWave.h" /* RetroWaveContext */
#include "hardware/RetroWaveLib/Board/OPL3.h"
#include "hardware/opl2board/opl2board.h"
#include "hardware/opl3duoboard/opl3duoboard.h"
#include "parport.h"    /* CParallel */
#include "avi_writer.h" /* avi_writer (src/aviwriter, on the include path) */
#include "riff_wav_writer.h"
#include "libs/tinyfiledialogs/tinyfiledialogs.h"
#include "opusfile.h"
#include "speex/speex_resampler.h"
#include "SDL_rwops.h"
extern "C" const char *Host_GetLocalFolder(void); /* host_disk.h */
#undef SDL_realloc
#undef SDL_memcmp

/* ------------------------------------------------------------------ */
/* Logging (upstream: src/debug/debug.cpp)                            */
/* ------------------------------------------------------------------ */

namespace {
void host_log_vformat(const char *format, va_list ap) {
    char buffer[1024];
    if (format == nullptr) return;
    vsnprintf(buffer, sizeof(buffer), format, ap);
#if defined(_MSC_VER)
    OutputDebugStringA(buffer);
    OutputDebugStringA("\n");
#else
    std::fprintf(stderr, "%s\n", buffer);
#endif
}
} /* namespace */

/* patch71: log ring buffer for デバッグ>ログ表示/保存.
 * Capture only while enabled (INT21/fileio logging or log
 * panel), otherwise the patch24 drop behaviour stays. */
static std::mutex g_log_mutex;
static std::deque<std::string> g_log_lines;
static int g_log_enabled = 0;
bool host_wait_on_error = false;
extern "C" void Host_LogSetEnabledImpl(int on) { g_log_enabled = on ? 1 : 0; }
extern "C" void Host_LogClearImpl(void) {
    std::lock_guard<std::mutex> lock(g_log_mutex);
    g_log_lines.clear();
}
extern "C" int Host_LogCopyText(char *buf, int buf_size) {
    if (!buf || buf_size <= 0) return 0;
    std::lock_guard<std::mutex> lock(g_log_mutex);
    int pos = 0;
    for (size_t i = 0; i < g_log_lines.size(); i++) {
        const std::string &l = g_log_lines[i];
        int n = (int)l.size();
        if (pos + n + 1 >= buf_size) break;
        std::memcpy(buf + pos, l.data(), n); pos += n;
        buf[pos++] = '\n';
    }
    buf[pos] = '\0';
    return pos;
}
static void host_log_capture(const char *format, va_list ap) {
    if (!g_log_enabled) return;
    char buffer[1024];
    if (!format) return;
    vsnprintf(buffer, sizeof(buffer), format, ap);
    std::lock_guard<std::mutex> lock(g_log_mutex);
    g_log_lines.push_back(buffer);
    while (g_log_lines.size() > 4000) g_log_lines.pop_front();
}
void LOG::operator()(char const *format, ...) {
    /* Unfiltered OutputDebugString for every LOG call makes guest
     * file I/O crawl under the VS debugger (2026-12-20, Windows 3.1
     * setup copying files).  Keep warnings and above only. */
    va_list ap;
    va_start(ap, format);
    host_log_capture(format, ap);
    va_end(ap);
    if (d_severity < LOG_WARN) return;
    va_start(ap, format);
    host_log_vformat(format, ap);
    va_end(ap);
}

void DEBUG_ShowMsg(char const *format, ...) {
    /* LOG_MSG is used pervasively (incl. per-file-open); printing
     * every line to the debugger is the main slowdown.  Drop it;
     * host_* diagnostics use OutputDebugString directly. */
    va_list ap;
    va_start(ap, format);
    host_log_capture(format, ap);
    va_end(ap);
    return;
    va_list ap2;
    va_start(ap2, format);
    host_log_vformat(format, ap2);
    va_end(ap2);
}

int  log_dev_con = 0;
bool log_int21   = false;
bool log_fileio  = false;

/* ------------------------------------------------------------------ */
/* SDL standard functions (upstream: the SDL library itself).         */
/* Declared in vs/sdl2/include/SDL_stdinc.h as                         */
/*   void *SDL_memset(void *dst, int c, size_t len);                   */
/*   void *SDL_memcpy(void *dst, const void *src, size_t len);        */
/* SDLCALL is __cdecl on Win32, matching the _SDL_memset/_SDL_memcpy  */
/* references.  Not added to host_sdl_shim.cpp to keep this patch     */
/* self-contained.                                                    */
/* ------------------------------------------------------------------ */

extern "C" void *SDL_memset(void *dst, int c, std::size_t len) {
    return std::memset(dst, c, len);
}

extern "C" void *SDL_memcpy(void *dst, const void *src, std::size_t len) {
    return std::memcpy(dst, src, len);
}

/* CRT-internal handle count referenced from dos_files.obj (via CRT   */
/* headers; no source-level reference in the core).  The UWP CRT      */
/* does not export it.  Defined as 0 so the link succeeds; if any     */
/* CRT inline actually reads it as a bound, that path needs a real    */
/* replacement in M2.  See patch6/README.md.                          */
/* NOTE (patch7): the C name is "_nhandle", not "__nhandle": MSVC     */
/* x86 prefixes C symbols with one underscore, so "_nhandle" becomes  */
/* the "__nhandle" the linker asked for.  Patch6 spelled it with two */
/* leading underscores, producing "___nhandle" and leaving the       */
/* reference unresolved.                                             */
extern "C" int _nhandle = 0;

/* ------------------------------------------------------------------ */
/* Frontend state (upstream: src/gui/sdlmain.cpp unless noted).       */
/* Initial values copied from the upstream definitions.               */
/* ------------------------------------------------------------------ */

bool winrun            = false;
bool use_save_file     = false;
bool tooutttf          = false;
bool rtl               = false;
bool selmark           = false;
bool kana_input        = false;
bool clipboard_dosapi  = true;
bool clipboard_biospaste = true;
/* Upstream leaves this pointing at the clip_key_modifier config
 * string; clipboard.cpp strcmp()s it unconditionally, so it must
 * not be NULL.  "none" is the upstream default modifier. */
const char *modifier   = "none";

bool startup_state_numlock = false;
bool startup_state_capslock = false;
bool startup_state_scrlock  = false;

int mouse_start_x = -1, mouse_start_y = -1;
int mouse_end_x   = -1, mouse_end_y   = -1;
int fx = -1, fy = -1;
int paste_speed = 20;
int wheel_key   = 0;
int mbutton     = 3;
bool wheel_guest = false;

int selsrow = -1, selscol = -1;
int selerow = -1, selecol = -1;

unsigned int page        = 0;
unsigned int hostkeyalt  = 0;
unsigned int sendkeymap  = 0;
#include <cstdint>
uintptr_t time_limit_ms = 0; /* Bitu upstream (uintptr_t) */
double rtdelta = 0;

bool user_cursor_locked = false;
MOUSE_EMULATION user_cursor_emulation = MOUSE_EMULATION_NEVER;
int user_cursor_x  = 0,   user_cursor_y  = 0;
int user_cursor_sw = 640, user_cursor_sh = 480;

std::string working_dir;
std::string savefilename;
std::string configfile;
std::string strPasteBuffer;

bool mountfro[26] = {};
bool mountiro[26] = {};

bool boot_debug_break = false;
bool dos_shell_running_program = false;
std::vector<unsigned char> boot_code_image;
unsigned int   boot_code_image_load_to  = 0;
unsigned short boot_code_image_stack_ss = 0;
unsigned short boot_code_image_stack_sp = 0;

bool          custom_bios              = false;
unsigned char *custom_bios_image       = nullptr;
size_t         custom_bios_image_size  = 0; /* size_t upstream */
uintptr_t      custom_bios_image_offset = 0; /* Bitu upstream */

/* Upstream (sdlmain.cpp) returns the executable directory with a
 * trailing separator.  In the UWP sandbox the writable equivalent
 * is the app LocalFolder, which MainPage registers via
 * Host_SetLocalFolder() (host_disk.h) before starting the
 * emulator.  Falls back to "./" if unset. */
std::string GetDOSBoxXPath(bool /*withexe*/) {
    const char *local = Host_GetLocalFolder();
    if (local && local[0])
        return std::string(local) + "\\";
    return "./";
}

bool Get_Custom_SaveDir(std::string &savedir) {
    /* patch71: save states under LocalFolder\save (the
     * upstream default \save at drive root is outside the
     * UWP container and unwritable).  MainPage creates the
     * folder at startup. */
    const char *local = Host_GetLocalFolder();
    if (!local || !local[0]) return false;
    savedir = std::string(local) + "\\save";
    return true;
}

void RebootLanguage(std::string /*filename*/, bool /*confirm*/) {}
void dos_ver_menu(bool /*start*/) {}
void update_dos_ems_menu(void) {}
void SetIMPosition(void) {}
void Mouse_AutoLock(bool /*enable*/) {}
void DOSBox_ConsolePauseWait(void) {}
bool sdl_wait_on_error(void) { return host_wait_on_error; }

/* ------------------------------------------------------------------ */
/* Mapper / joystick (upstream: src/gui/sdl_mapper.cpp)               */
/* ------------------------------------------------------------------ */

bool autofire = false;
int joy1axes[8] = {};
int joy2axes[8] = {};

/* ------------------------------------------------------------------ */
/* TTF output (upstream: src/output/output_ttf.cpp).  cpMap_AX is     */
/* the real upstream table; drive_local.cpp uses it for code-page     */
/* mapping even when TTF output itself is absent.                     */
/* ------------------------------------------------------------------ */

bool TTF_using(void) { return false; }

unsigned short cpMap_AX[32] = {
    0x0020, 0x00b6, 0x2195, 0x2194, 0x2191, 0x2193, 0x2192, 0x2190,
    0x2500, 0x2502, 0x250c, 0x2510, 0x2518, 0x2514, 0x251c, 0x252c,
    0x2524, 0x2534, 0x253c, 0x2550, 0x2551, 0x2554, 0x2557, 0x255d,
    0x255a, 0x2560, 0x2566, 0x2563, 0x2569, 0x256c, 0x00ab, 0x00bb
};

/* Box-drawing character maps (upstream: sdlmain.cpp / output_ttf). */
std::map<int, int> pc98boxdrawmap;
std::map<int, int> lowboxdrawmap;

/* ------------------------------------------------------------------ */
/* Parallel ports (upstream: src/hardware/parport/parport.cpp).       */
/* The class is only forward-declared here; the array extent (9) and  */
/* NULL contents match upstream.                                      */
/* ------------------------------------------------------------------ */

class CParallel;
CParallel *parallelPortObjects[9] = {
    nullptr, nullptr, nullptr, nullptr, nullptr,
    nullptr, nullptr, nullptr, nullptr
};

/* RetroWave (upstream: src/hardware/RetroWaveLib/RetroWave_DOSBoX.cpp).
 * Zeroed context: adlib.cpp only queues to it when a RetroWave board
 * is configured, which M1 never does. */
RetroWaveContext retrowave_global_context = {};

/* patch66: PC-98 state/functions now provided by the real
 * src/hardware/pc98*.cpp, vga_pc98_*.cpp, src/ints/pc98_lio.cpp
 * and src/builtin/*_pc98.cpp (stubs removed). */

/* ------------------------------------------------------------------ */
/* ASPI CD-ROM backend (upstream: src/dos/cdrom_aspi_win32.cpp,       */
/* excluded).  Every operation fails, like a drive with no media;     */
/* image CD-ROMs go through CDROM_Interface_Image instead.            */
/* ------------------------------------------------------------------ */

bool CDROM_Interface_Aspi::SetDevice(const char * /*path*/, int /*forceCD*/) {
    return false;
}
bool CDROM_Interface_Aspi::GetUPC(unsigned char & /*attr*/, char * /*upc*/) {
    return false;
}
bool CDROM_Interface_Aspi::GetAudioTracks(int & /*stTrack*/, int & /*end*/,
                                          TMSF & /*leadOut*/) {
    return false;
}
bool CDROM_Interface_Aspi::GetAudioTrackInfo(int /*track*/, TMSF & /*start*/,
                                             unsigned char & /*attr*/) {
    return false;
}
bool CDROM_Interface_Aspi::GetAudioSub(unsigned char & /*attr*/,
                                       unsigned char & /*track*/,
                                       unsigned char & /*index*/,
                                       TMSF & /*relPos*/, TMSF & /*absPos*/) {
    return false;
}
bool CDROM_Interface_Aspi::GetAudioStatus(bool & /*playing*/, bool & /*pause*/) {
    return false;
}
bool CDROM_Interface_Aspi::GetMediaTrayStatus(bool & /*mediaPresent*/,
                                              bool & /*mediaChanged*/,
                                              bool & /*trayOpen*/) {
    return false;
}
bool CDROM_Interface_Aspi::PlayAudioSector(unsigned long /*start*/,
                                           unsigned long /*len*/) {
    return false;
}
bool CDROM_Interface_Aspi::PauseAudio(bool /*resume*/) { return false; }
bool CDROM_Interface_Aspi::StopAudio(void) { return false; }
bool CDROM_Interface_Aspi::ReadSectors(PhysPt /*buffer*/, bool /*raw*/,
                                       unsigned long /*sector*/,
                                       unsigned long /*num*/) {
    return false;
}
bool CDROM_Interface_Aspi::ReadSectorsHost(void * /*buffer*/, bool /*raw*/,
                                           unsigned long /*sector*/,
                                           unsigned long /*num*/) {
    return false;
}
bool CDROM_Interface_Aspi::LoadUnloadMedia(bool /*unload*/) { return false; }

/* ================================================================== */
/* Patch7: the build7.log unresolved set (174 unique symbols).        */
/* Same policy as above: inert/failing stubs for excluded frontend,   */
/* PC-98, physical-board, TTF, capture and dialog code; real          */
/* implementations only where they are small and self-contained       */
/* (SDL stdlib/RWops, byte_reverse).  Opus/Speex decoding is stubbed  */
/* to fail cleanly (CD audio decode is out of M1 scope), which        */
/* opus_open() in src/libs/decoders/opus.c already handles.           */
/* ================================================================== */

/* ---- Save-state frontend portion (upstream: src/gui/sdlmain.cpp).  */
/* Nothing is written/read; a state saved by this build loads back    */
/* consistently, states from upstream builds are not compatible.      */
void POD_Save_Sdlmain(std::ostream & /*stream*/) {}
void POD_Load_Sdlmain(std::istream & /*stream*/) {}

/* ---- LOG statics (upstream: src/debug/debug.cpp).  SetupConfigSection
 * is called by host_main; the [log] section it would register is not
 * needed for M1, and EarlyInit/Init only set up upstream's log file. */
void LOG::SetupConfigSection(void) {}
void LOG::EarlyInit(void) {}
void LOG::Init(void) {}

/* ---- SDL standard library (upstream: the SDL library itself).
 * Declarations: vs/sdl2/include/SDL_stdinc.h / SDL_rwops.h. */
extern "C" void *SDL_realloc(void *mem, std::size_t size) {
    return std::realloc(mem, size);
}
extern "C" void SDL_qsort(void *base, std::size_t nmemb, std::size_t size,
                          int (*compare)(const void *, const void *)) {
    std::qsort(base, nmemb, size, compare);
}
extern "C" int SDL_memcmp(const void *s1, const void *s2, std::size_t len) {
    return std::memcmp(s1, s2, len);
}

namespace {

Sint64 SDLCALL host_rw_stdio_size(SDL_RWops *context) {
    std::FILE *fp = context->hidden.stdio.fp;
#if defined(_MSC_VER)
    Sint64 pos = _ftelli64(fp);
    if (pos < 0 || _fseeki64(fp, 0, SEEK_END) != 0) return -1;
    Sint64 end = _ftelli64(fp);
    _fseeki64(fp, pos, SEEK_SET);
#else
    long pos = std::ftell(fp);
    if (pos < 0 || std::fseek(fp, 0, SEEK_END) != 0) return -1;
    long end = std::ftell(fp);
    std::fseek(fp, pos, SEEK_SET);
#endif
    return (Sint64)end;
}
Sint64 SDLCALL host_rw_stdio_seek(SDL_RWops *context, Sint64 offset,
                                  int whence) {
#if defined(_MSC_VER)
    if (_fseeki64(context->hidden.stdio.fp, offset, whence) != 0) return -1;
    return _ftelli64(context->hidden.stdio.fp);
#else
    if (std::fseek(context->hidden.stdio.fp, (long)offset, whence) != 0)
        return -1;
    return (Sint64)std::ftell(context->hidden.stdio.fp);
#endif
}
std::size_t SDLCALL host_rw_stdio_read(SDL_RWops *context, void *ptr,
                                       std::size_t size, std::size_t maxnum) {
    return std::fread(ptr, size, maxnum, context->hidden.stdio.fp);
}
std::size_t SDLCALL host_rw_stdio_write(SDL_RWops *context, const void *ptr,
                                        std::size_t size, std::size_t num) {
    return std::fwrite(ptr, size, num, context->hidden.stdio.fp);
}
int SDLCALL host_rw_stdio_close(SDL_RWops *context) {
    int result = 0;
    if (context->hidden.stdio.autoclose)
        result = std::fclose(context->hidden.stdio.fp) == 0 ? 0 : -1;
    std::free(context);
    return result;
}

Sint64 SDLCALL host_rw_mem_size(SDL_RWops *context) {
    return (Sint64)(context->hidden.mem.stop - context->hidden.mem.base);
}
Sint64 SDLCALL host_rw_mem_seek(SDL_RWops *context, Sint64 offset,
                                int whence) {
    Uint8 *base = context->hidden.mem.base;
    Uint8 *stop = context->hidden.mem.stop;
    Sint64 pos;
    switch (whence) {
    case SEEK_SET: pos = offset; break;
    case SEEK_CUR: pos = (context->hidden.mem.here - base) + offset; break;
    case SEEK_END: pos = (stop - base) + offset; break;
    default: return -1;
    }
    if (pos < 0) return -1;
    if (pos > (Sint64)(stop - base)) pos = (Sint64)(stop - base);
    context->hidden.mem.here = base + (std::size_t)pos;
    return pos;
}
std::size_t SDLCALL host_rw_mem_read(SDL_RWops *context, void *ptr,
                                     std::size_t size, std::size_t maxnum) {
    std::size_t avail = (std::size_t)(context->hidden.mem.stop -
                                      context->hidden.mem.here);
    std::size_t want = size * maxnum;
    if (want > avail) want = avail - (avail % (size ? size : 1));
    std::memcpy(ptr, context->hidden.mem.here, want);
    context->hidden.mem.here += want;
    return size ? want / size : 0;
}
std::size_t SDLCALL host_rw_mem_write(SDL_RWops *context, const void *ptr,
                                      std::size_t size, std::size_t num) {
    std::size_t avail = (std::size_t)(context->hidden.mem.stop -
                                      context->hidden.mem.here);
    std::size_t want = size * num;
    if (want > avail) want = avail - (avail % (size ? size : 1));
    std::memcpy(context->hidden.mem.here, ptr, want);
    context->hidden.mem.here += want;
    return size ? want / size : 0;
}
int SDLCALL host_rw_mem_close(SDL_RWops *context) {
    std::free(context);
    return 0;
}

} /* namespace */

extern "C" SDL_RWops *SDLCALL SDL_RWFromFile(const char *file,
                                             const char *mode) {
    if (file == nullptr || mode == nullptr) return nullptr;
    std::FILE *fp = std::fopen(file, mode);
    if (fp == nullptr) return nullptr;
    SDL_RWops *rw = (SDL_RWops *)std::calloc(1, sizeof(SDL_RWops));
    if (rw == nullptr) { std::fclose(fp); return nullptr; }
    rw->size = host_rw_stdio_size;
    rw->seek = host_rw_stdio_seek;
    rw->read = host_rw_stdio_read;
    rw->write = host_rw_stdio_write;
    rw->close = host_rw_stdio_close;
    rw->type = SDL_RWOPS_STDFILE;
    rw->hidden.stdio.autoclose = SDL_TRUE;
    rw->hidden.stdio.fp = fp;
    return rw;
}

extern "C" SDL_RWops *SDLCALL SDL_RWFromMem(void *mem, int size) {
    if (mem == nullptr || size < 0) return nullptr;
    SDL_RWops *rw = (SDL_RWops *)std::calloc(1, sizeof(SDL_RWops));
    if (rw == nullptr) return nullptr;
    rw->size = host_rw_mem_size;
    rw->seek = host_rw_mem_seek;
    rw->read = host_rw_mem_read;
    rw->write = host_rw_mem_write;
    rw->close = host_rw_mem_close;
    rw->type = SDL_RWOPS_MEMORY;
    rw->hidden.mem.base = (Uint8 *)mem;
    rw->hidden.mem.here = (Uint8 *)mem;
    rw->hidden.mem.stop = (Uint8 *)mem + size;
    return rw;
}

extern "C" Sint64 SDLCALL SDL_RWseek(SDL_RWops *context, Sint64 offset,
                                     int whence) {
    if (context == nullptr || context->seek == nullptr) return -1;
    return context->seek(context, offset, whence);
}
extern "C" Sint64 SDLCALL SDL_RWtell(SDL_RWops *context) {
    return SDL_RWseek(context, 0, SEEK_CUR);
}
extern "C" std::size_t SDLCALL SDL_RWread(SDL_RWops *context, void *ptr,
                                          std::size_t size,
                                          std::size_t maxnum) {
    if (context == nullptr || context->read == nullptr) return 0;
    return context->read(context, ptr, size, maxnum);
}
extern "C" int SDLCALL SDL_RWclose(SDL_RWops *context) {
    if (context == nullptr || context->close == nullptr) return -1;
    return context->close(context);
}

/* ---- Opus/Speex (upstream: src/libs/decoders/internal/opusfile,
 * speexdsp; not compiled).  op_open_callbacks fails with OP_EREAD
 * (-128, include/opusfile.h), which opus_open() handles by bailing
 * out; the rest are then unreachable but defined for the link. */
extern "C" OggOpusFile *op_open_callbacks(void * /*stream*/,
                                          const OpusFileCallbacks * /*cb*/,
                                          const unsigned char * /*initial*/,
                                          std::size_t /*initial_bytes*/,
                                          int *error) {
    if (error != nullptr) *error = -128; /* OP_EREAD */
    return nullptr;
}
extern "C" void op_free(OggOpusFile * /*of*/) {}
extern "C" int op_seekable(const OggOpusFile * /*of*/) { return 0; }
extern "C" ogg_int64_t op_pcm_total(const OggOpusFile * /*of*/,
                                    int /*li*/) {
    return -131; /* OP_EINVAL */
}
extern "C" const OpusHead *op_head(const OggOpusFile * /*of*/,
                                    int /*li*/) {
    return nullptr;
}
extern "C" int op_pcm_seek(OggOpusFile * /*of*/,
                           ogg_int64_t /*pcm_offset*/) {
    return -128; /* OP_EREAD */
}
extern "C" int op_read(OggOpusFile * /*of*/, opus_int16 * /*pcm*/,
                       int /*buf_size*/, int * /*li*/) {
    return -128; /* OP_EREAD */
}
extern "C" SpeexResamplerState *speex_resampler_init(
        spx_uint32_t /*nb_channels*/, spx_uint32_t /*in_rate*/,
        spx_uint32_t /*out_rate*/, int /*quality*/, int *err) {
    if (err != nullptr) *err = 1; /* RESAMPLER_ERR_ALLOC_FAILED-ish */
    return nullptr;
}
extern "C" void speex_resampler_destroy(SpeexResamplerState * /*st*/) {}
extern "C" int speex_resampler_process_int(
        SpeexResamplerState * /*st*/, spx_uint32_t /*channel_index*/,
        const spx_int16_t * /*in*/, spx_uint32_t *in_len,
        spx_int16_t * /*out*/, spx_uint32_t *out_len) {
    if (in_len != nullptr) *in_len = 0;
    if (out_len != nullptr) *out_len = 0;
    return 1;
}

/* ---- TTF output / frontend helpers (upstream: src/output/,
 * src/gui/sdlmain.cpp, menu_callback.cpp, sdl_mapper.cpp, sdl_gui.cpp).
 * clear_screen/setlines report failure so MODE commands in
 * dos_programs.cpp fall through without touching the display. */
void ttf_reset(void) {}
void SetNumLock(void) {}
bool Mouse_IsLocked(void) { return false; }
bool MOUSE_IsLocked(void) { return false; }
bool clear_screen(void) { return false; }
void show_prompt(void) {}
bool setlines(const char * /*mname*/) { return false; }
void KeyboardLayoutDetect(void) {}
void UpdateKeyboardLEDState(Bitu /*led_state*/) {}
void refreshExtChar(void) {}
void update_bindbutton_text(void) {}
void set_eventbutton_text(const char * /*eventname*/,
                          const char * /*buttonname*/) {}
std::string GetDefaultOutput(void) { return "surface"; }
bool toOutput(const char * /*what*/) { return false; }
void SetWindowTransparency(int /*trans*/) {}
void ReloadMapper(Section_prop * /*section*/, bool /*init*/) {}
void RebootConfig(std::string /*filename*/, bool /*confirm*/) {}
void SetDisplayNumber(int /*display*/) {}
void GetMaxWidthHeight(unsigned int *width, unsigned int *height) {
    if (width != nullptr) *width = 720;
    if (height != nullptr) *height = 1280;
}
void GetDrawWidthHeight(unsigned int *width, unsigned int *height) {
    if (width != nullptr) *width = 720;
    if (height != nullptr) *height = 1280;
}
void refresh_slots(void) {}

/* ---- tinyfiledialogs (upstream: src/libs/tinyfiledialogs).
 * Returning NULL is the documented "cancel" result. */
extern "C" char *tinyfd_openFileDialog(
        char const * /*aTitle*/, char const * /*aDefaultPathAndOrFile*/,
        int /*aNumOfFilterPatterns*/,
        char const * const * /*aFilterPatterns*/,
        char const * /*aSingleFilterDescription*/,
        int /*aAllowMultipleSelects*/) {
    return nullptr;
}
extern "C" char *tinyfd_selectFolderDialog(
        char const * /*aTitle*/, char const * /*aDefaultPath*/) {
    return nullptr;
}
extern "C" char *tinyfd_inputBox(char const * /*aTitle*/,
                                 char const * /*aMessage*/,
                                 char const * /*aDefaultInput*/) {
    /* patch71: return empty remark instead of cancel, so
     * save-state saving proceeds (no modal input in UWP
     * frontend; use 状態保存時に確認しない to skip). */
    static char empty[1] = {0};
    return empty;
}

/* ---- Physical OPL boards / RetroWave / passthrough I/O
 * (upstream: src/hardware/opl2board, opl3duoboard, RetroWaveLib,
 * src/libs/passthroughio).  No serial/USB hardware on the target;
 * connect/init report failure, writes are dropped.  The board
 * constructors only default-construct their members (thread, queue,
 * COMPORT pointer), which is safe. */
OPL2AudioBoard::OPL2AudioBoard() {}
void OPL2AudioBoard::connect(const char * /*port*/) {}
void OPL2AudioBoard::disconnect(void) {}
void OPL2AudioBoard::reset(void) {}
void OPL2AudioBoard::write(uint8_t /*reg*/, uint8_t /*val*/) {}

Opl3DuoBoard::Opl3DuoBoard() {}
void Opl3DuoBoard::connect(const char * /*port*/) {}
void Opl3DuoBoard::disconnect(void) {}
void Opl3DuoBoard::reset(void) {}
void Opl3DuoBoard::write(uint32_t /*reg*/, uint8_t /*val*/) {}

extern "C" void retrowave_flush(RetroWaveContext * /*ctx*/) {}
extern "C" void retrowave_opl3_queue_port0(RetroWaveContext * /*ctx*/,
                                           uint8_t /*reg*/,
                                           uint8_t /*val*/) {}
extern "C" void retrowave_opl3_queue_port1(RetroWaveContext * /*ctx*/,
                                           uint8_t /*reg*/,
                                           uint8_t /*val*/) {}
extern "C" void retrowave_opl3_reset(RetroWaveContext * /*ctx*/) {}
void retrowave_init_dosbox(const std::string & /*bus*/,
                           const std::string & /*path*/,
                           const std::string & /*spi_cs*/) {}

bool initPassthroughIO(void) { return false; }
uint8_t inportb(uint16_t /*port*/) { return 0xFF; }
void outportb(uint16_t /*port*/, uint8_t /*value*/) {}

/* ---- Microphone input (upstream: src/hardware/mic_input_win32.cpp).
 * Unavailable; MIC_GenerateInput fills silence so SoundBlaster DMA
 * does not consume uninitialized data if selected anyway. */
bool MIC_Initialize(void) { return false; }
void MIC_Shutdown(void) {}
bool MIC_IsAvailable(void) { return false; }
void MIC_GenerateInput(uint8_t *buffer, std::size_t bytes,
                       uint32_t /*sampleRate*/, bool /*stereo*/,
                       bool signed16bit) {
    if (buffer != nullptr)
        std::memset(buffer, signed16bit ? 0 : 0x80, bytes);
}
uint8_t MIC_GetDirectADCSample(void) { return 0x80; }

/* ---- AVI/WAV capture writers (upstream: src/aviwriter).
 * create() returns a zeroed writer so callers' NULL checks pass;
 * open/begin/write return 0 (upstream failure), which makes
 * hardware.cpp destroy the writer and abandon capture. */
riff_wav_writer *riff_wav_writer_create(void) {
    riff_wav_writer *w =
        (riff_wav_writer *)std::calloc(1, sizeof(riff_wav_writer));
    if (w != nullptr) w->fd = -1;
    return w;
}
int riff_wav_writer_set_format(riff_wav_writer * /*w*/,
                               windows_WAVEFORMAT * /*f*/) {
    return 0;
}
int riff_wav_writer_open_file(riff_wav_writer * /*w*/,
                              const char * /*path*/) {
    return 0;
}
int riff_wav_writer_begin_header(riff_wav_writer * /*w*/) { return 0; }
int riff_wav_writer_begin_data(riff_wav_writer * /*w*/) { return 0; }
int riff_wav_writer_end_data(riff_wav_writer * /*w*/) { return 0; }
riff_wav_writer *riff_wav_writer_destroy(riff_wav_writer *w) {
    std::free(w);
    return nullptr;
}
int riff_wav_writer_data_write(riff_wav_writer * /*w*/, void * /*buffer*/,
                               std::size_t /*len*/) {
    return 0;
}

avi_writer *avi_writer_create(void) {
    avi_writer *w = (avi_writer *)std::calloc(1, sizeof(avi_writer));
    if (w != nullptr) w->fd = -1;
    return w;
}
int avi_writer_stream_set_format(avi_writer_stream * /*s*/, void * /*data*/,
                                 std::size_t /*len*/) {
    return 0;
}
riff_strh_AVISTREAMHEADER *avi_writer_stream_header(avi_writer_stream *s) {
    static riff_strh_AVISTREAMHEADER dummy;
    return s != nullptr ? &s->header : &dummy;
}
riff_avih_AVIMAINHEADER *avi_writer_main_header(avi_writer *w) {
    static riff_avih_AVIMAINHEADER dummy;
    return w != nullptr ? &w->main_header : &dummy;
}
avi_writer_stream *avi_writer_new_stream(avi_writer * /*w*/) {
    return (avi_writer_stream *)std::calloc(1, sizeof(avi_writer_stream));
}
void avi_writer_close_file(avi_writer * /*w*/) {}
int avi_writer_open_file(avi_writer * /*w*/, const char * /*path*/) {
    return 0;
}
avi_writer *avi_writer_destroy(avi_writer *w) {
    if (w != nullptr) std::free(w->avi_stream);
    std::free(w);
    return nullptr;
}
int avi_writer_begin_data(avi_writer * /*w*/) { return 0; }
int avi_writer_begin_header(avi_writer * /*w*/) { return 0; }
int avi_writer_stream_write(avi_writer * /*w*/, avi_writer_stream * /*s*/,
                            void * /*data*/, std::size_t /*len*/,
                            uint32_t /*flags*/) {
    return 0;
}
int avi_writer_set_stream_writing(avi_writer * /*w*/) { return 0; }
int avi_writer_end_data(avi_writer * /*w*/) { return 0; }
int avi_writer_finish(avi_writer * /*w*/) { return 0; }

/* ---- Physical CD-ROM backends (upstream: cdrom_aspi_win32.cpp,
 * cdrom_ioctl_win32.cpp).  Patch6 defined the ASPI operations; the
 * destructor and the whole Ioctl class were still missing.  Defining
 * the Ioctl constructor/destructor makes this TU emit its vtable, so
 * every virtual override is defined here as failing, like a drive
 * with no media.  Image CD-ROMs are unaffected. */
CDROM_Interface_Aspi::~CDROM_Interface_Aspi(void) {}

CDROM_Interface_Ioctl::CDROM_Interface_Ioctl(cdioctl_cdatype ioctl_cda)
    : cdioctl_cda_selected(ioctl_cda), hIOCTL(nullptr),
      track_start_valid(false), track_start_first(0), track_start_last(0),
      use_mciplay(false), mci_devid(0), use_dxplay(false) {
    pathname[0] = '\0';
    std::memset(&oldLeadOut, 0, sizeof(oldLeadOut));
    std::memset(track_start, 0, sizeof(track_start));
}
CDROM_Interface_Ioctl::~CDROM_Interface_Ioctl(void) {}
CDROM_Interface_Ioctl::dxPlayer CDROM_Interface_Ioctl::player = {};

bool CDROM_Interface_Ioctl::SetDevice(const char * /*path*/,
                                      int /*forceCD*/) {
    return false;
}
bool CDROM_Interface_Ioctl::GetUPC(unsigned char & /*attr*/,
                                   char * /*upc*/) {
    return false;
}
bool CDROM_Interface_Ioctl::GetAudioTracks(int & /*stTrack*/,
                                           int & /*end*/,
                                           TMSF & /*leadOut*/) {
    return false;
}
bool CDROM_Interface_Ioctl::GetAudioTrackInfo(int /*track*/,
                                              TMSF & /*start*/,
                                              unsigned char & /*attr*/) {
    return false;
}
bool CDROM_Interface_Ioctl::GetAudioSub(unsigned char & /*attr*/,
                                        unsigned char & /*track*/,
                                        unsigned char & /*index*/,
                                        TMSF & /*relPos*/,
                                        TMSF & /*absPos*/) {
    return false;
}
bool CDROM_Interface_Ioctl::GetAudioStatus(bool & /*playing*/,
                                           bool & /*pause*/) {
    return false;
}
bool CDROM_Interface_Ioctl::GetMediaTrayStatus(bool & /*mediaPresent*/,
                                               bool & /*mediaChanged*/,
                                               bool & /*trayOpen*/) {
    return false;
}
bool CDROM_Interface_Ioctl::PlayAudioSector(unsigned long /*start*/,
                                            unsigned long /*len*/) {
    return false;
}
bool CDROM_Interface_Ioctl::PauseAudio(bool /*resume*/) { return false; }
bool CDROM_Interface_Ioctl::StopAudio(void) { return false; }
void CDROM_Interface_Ioctl::ChannelControl(TCtrl /*ctrl*/) {}
bool CDROM_Interface_Ioctl::ReadSector(uint8_t * /*buffer*/, bool /*raw*/,
                                       unsigned long /*sector*/) {
    return false;
}
bool CDROM_Interface_Ioctl::ReadSectors(PhysPt /*buffer*/, bool /*raw*/,
                                        unsigned long /*sector*/,
                                        unsigned long /*num*/) {
    return false;
}
bool CDROM_Interface_Ioctl::ReadSectorsHost(void * /*buffer*/,
                                            bool /*raw*/,
                                            unsigned long /*sector*/,
                                            unsigned long /*num*/) {
    return false;
}
bool CDROM_Interface_Ioctl::LoadUnloadMedia(bool /*unload*/) {
    return false;
}
bool CDROM_Interface_Ioctl::Open(void) { return false; }
void CDROM_Interface_Ioctl::Close(void) {}
bool CDROM_Interface_Ioctl::GetAudioTracksAll(void) { return false; }
bool CDROM_Interface_Ioctl::mci_CDioctl(UINT /*msg*/, DWORD /*flags*/,
                                        void * /*arg*/) {
    return false;
}
bool CDROM_Interface_Ioctl::mci_CDOpen(char /*drive*/) { return false; }
bool CDROM_Interface_Ioctl::mci_CDClose(void) { return false; }
bool CDROM_Interface_Ioctl::mci_CDPlay(int /*start*/, int /*length*/) {
    return false;
}
bool CDROM_Interface_Ioctl::mci_CDPause(void) { return false; }
bool CDROM_Interface_Ioctl::mci_CDResume(void) { return false; }
bool CDROM_Interface_Ioctl::mci_CDStop(void) { return false; }
int CDROM_Interface_Ioctl::mci_CDStatus(void) { return 0; }
bool CDROM_Interface_Ioctl::mci_CDPosition(int * /*position*/) {
    return false;
}
void CDROM_Interface_Ioctl::dx_CDAudioCallBack(Bitu /*len*/) {}

/* ---- Voodoo OpenGL output (upstream: src/hardware/voodoo_opengl.cpp).
 * voodoo_ogl_init reports failure so the software renderer is used. */
bool voodoo_ogl_init(struct _voodoo_state * /*v*/) { return false; }
void voodoo_ogl_shutdown(struct _voodoo_state * /*v*/) {}
void voodoo_ogl_set_window(struct _voodoo_state * /*v*/) {}
void voodoo_ogl_swap_buffer(void) {}
void voodoo_ogl_vblank_flush(void) {}
void voodoo_ogl_clear(void) {}
void voodoo_ogl_fastfill(void) {}
void voodoo_ogl_clip_window(struct _voodoo_state * /*v*/) {}
void voodoo_ogl_texture_clear(unsigned int /*address*/, int /*TMU*/) {}
void voodoo_ogl_invalidate_paltex(void) {}
void voodoo_ogl_draw_pixel(int /*x*/, int /*y*/, bool /*has_rgb*/,
                           bool /*has_alpha*/, int /*r*/, int /*g*/,
                           int /*b*/, int /*a*/) {}
void voodoo_ogl_draw_pixel_pipeline(int /*x*/, int /*y*/, int /*r*/,
                                    int /*g*/, int /*b*/) {}
unsigned int voodoo_ogl_read_pixel(int /*x*/, int /*y*/) { return 0; }
void voodoo_ogl_draw_triangle(struct _poly_extra_data * /*extra*/) {}

/* ---- Parallel ports (upstream: src/hardware/parport/parport.cpp).
 * No ports are registered, so the BIOS POST count is 0. */
uint8_t CParallel::getPrinterStatus(void) { return 0; }
void CParallel::initialize(void) {}
Bitu bios_post_parport_count(void) { return 0; }
void BIOS_Post_register_parports(void) {}

/* ---- MapVirtualKeyA: declared __declspec(dllimport) in the UWP SDK
 * headers (and in host/win32_desktop_shim.h to match), but
 * WindowsApp.lib has no import for it, leaving __imp__MapVirtualKeyA@8
 * unresolved.  Provide the import pointer ourselves, aimed at a
 * small US-layout implementation (the table from patch1's shim,
 * which clipboard paste uses with MAPVK_VK_TO_VSC).  The
 * /alternatename maps the missing import symbol onto our pointer
 * variable; MSVC x86 prefixes the C variable name with one
 * underscore, hence the three leading underscores in the target. */
namespace {
/* VK code -> scancode for the keys clipboard paste can generate.
 * Copied from patch1's host_win32_shim.cpp implementation. */
unsigned int host_vk_to_scancode(unsigned int vk) {
    if (vk >= 'A' && vk <= 'Z') {
        static const unsigned char row_q[] = {
            0x10,0x11,0x12,0x13,0x14,0x15,0x16,0x17,0x18,0x19, /* Q..P */
        };
        static const unsigned char row_a[] = {
            0x1E,0x1F,0x20,0x21,0x22,0x23,0x24,0x25,0x26,      /* A..L */
        };
        static const unsigned char row_z[] = {
            0x2C,0x2D,0x2E,0x2F,0x30,0x31,0x32,                /* Z..M */
        };
        const char *q = "QWERTYUIOP", *a = "ASDFGHJKL", *z = "ZXCVBNM";
        const char *p;
        if ((p = std::strchr(q, (char)vk)) != nullptr) return row_q[p - q];
        if ((p = std::strchr(a, (char)vk)) != nullptr) return row_a[p - a];
        if ((p = std::strchr(z, (char)vk)) != nullptr) return row_z[p - z];
        return 0;
    }
    if (vk >= '1' && vk <= '9') return 0x02 + (vk - '1');
    switch (vk) {
    case '0':        return 0x0B;
    case VK_SPACE:   return 0x39;
    case VK_RETURN:  return 0x1C;
    case VK_TAB:     return 0x0F;
    case VK_BACK:    return 0x0E;
    case VK_ESCAPE:  return 0x01;
    case VK_SHIFT:   return 0x2A;
    case VK_CONTROL: return 0x1D;
    case VK_MENU:    return 0x38;
    case VK_OEM_MINUS:  return 0x0C;
    case VK_OEM_PLUS:   return 0x0D;
    case VK_OEM_4:      return 0x1A; /* [ */
    case VK_OEM_6:      return 0x1B; /* ] */
    case VK_OEM_1:      return 0x27; /* ; */
    case VK_OEM_7:      return 0x28; /* ' */
    case VK_OEM_3:      return 0x29; /* ` */
    case VK_OEM_5:      return 0x2B; /* \ */
    case VK_OEM_COMMA:  return 0x33;
    case VK_OEM_PERIOD: return 0x34;
    case VK_OEM_2:      return 0x35; /* / */
    default:
        if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) {
            static const unsigned char np[] = {
                0x52,0x4F,0x50,0x51,0x4B,0x4C,0x4D,0x47,0x48,0x49,
            };
            return np[vk - VK_NUMPAD0];
        }
        return 0;
    }
}

unsigned int __stdcall host_map_virtual_key_a(unsigned int code,
                                              unsigned int map_type) {
    if (map_type == 0) /* MAPVK_VK_TO_VSC */
        return host_vk_to_scancode(code);
    return 0;
}
} /* namespace */

#if defined(_MSC_VER)
extern "C" void *__imp_host_MapVirtualKeyA =
    (void *)&host_map_virtual_key_a;
#if defined(_M_IX86)
#pragma comment(linker, "/alternatename:__imp__MapVirtualKeyA@8=___imp_host_MapVirtualKeyA")
#else
/* x64/ARM: no leading underscore, no @bytes decoration */
#pragma comment(linker, "/alternatename:__imp_MapVirtualKeyA=__imp_host_MapVirtualKeyA")
#endif
#endif
