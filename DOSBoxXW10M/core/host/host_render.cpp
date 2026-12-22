// host_render.cpp
//
// Replacement for upstream src/gui/render.cpp (+ the scaler blocks in
// src/gui/render_scalers.cpp / render_templates.h), which are NOT part of
// the M1 core file list.
//
// Instead of scaling into an SDL surface, this host layer keeps one
// BGRA8888 framebuffer (memory byte order B,G,R,A; as a little-endian
// uint32_t that is 0xAARRGGBB, matching a UWP WriteableBitmap) at the
// guest's native resolution and converts each scanline handed to
// RENDER_DrawLine into it. The UWP frontend reads the framebuffer via
// Host_GetFramebuffer() (see bottom of this file) and does its own
// scaling / aspect handling using render.src.dblw/dblh/ratio.
//
// Pixel-format contract with the core (verified against vga_draw.cpp /
// vga_dac.cpp):
//   - We publish GFX_bpp=32, GFX_Bshift=0, GFX_Gshift=8, GFX_Rshift=16,
//     GFX_Ashift=24 and matching masks (defined in host_stubs.cpp).
//     vga_dac.cpp therefore builds xlat32[] in exactly our BGRA layout,
//     so 32bpp scanlines can be copied verbatim (alpha forced to 0xFF,
//     because raw LIN32 guest data may carry a zero 4th byte).
//   - 8bpp scanlines are palette indices; RENDER_SetPal() below keeps
//     render.pal.rgb[], render.pal.lut.b32[] and GFX_palette32bpp[]
//     (the latter is read by hardware.cpp capture code) in BGRA layout.
//   - 15bpp scanlines are guest RGB555, 16bpp are guest RGB565
//     (LIN15/LIN16 raw video RAM; 24bpp modes are already converted to
//     32bpp inside vga_draw.cpp, so bpp==24 never reaches us).
//
// TempLineAlloc/TempLineFree are defined in core src/hardware/vga_draw.cpp
// and are only called from here, exactly like upstream RENDER_Reset().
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

#include <cstdint>

#include "dosbox.h"
#include "render.h"
#include "control.h"
#include "logging.h"
#include "mapper.h"
#include "menu.h"
#include "vga.h"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>

#include "host_render.h"

/* ---- globals normally defined by src/gui/render.cpp -------------------- */

Render_t render;
Bitu last_gfx_flags = 0;
ScalerLineHandler_t RENDER_DrawLine = nullptr;

int eurAscii = -1;
int aspect_ratio_x = 0;
int aspect_ratio_y = 0;
bool hardware_scaler_selected = false;

/* scaler cache bookkeeping (render_scalers.h externs). The host renderer
 * does not use a scaler cache, but keep the symbols and the alloc/free
 * pair functional in case core code paths reference them. */
bool useTraditionalRenderCache = false;
unsigned char *scalerSourceCacheBuffer = NULL;
unsigned int scalerSourceCacheBufferSize = 0;

bool scalerSourceCacheBufferAlloc(unsigned int p, unsigned int h) {
    if (scalerSourceCacheBuffer != NULL) return false;
    if (p == 0 || h == 0 || p > 65536u || h > 8192u) return false;
    scalerSourceCacheBufferSize = p * (h + 16u) + 4096u;
    scalerSourceCacheBuffer =
        (unsigned char *)calloc(1, scalerSourceCacheBufferSize);
    if (scalerSourceCacheBuffer == NULL) {
        scalerSourceCacheBufferSize = 0;
        return false;
    }
    return true;
}

void scalerSourceCacheBufferFree(void) {
    free(scalerSourceCacheBuffer);
    scalerSourceCacheBuffer = NULL;
    scalerSourceCacheBufferSize = 0;
}

/* GFX_palette32bpp is defined here (upstream: render.cpp) because
 * RENDER_SetPal maintains it. Declared extern in hardware.cpp. */
uint32_t GFX_palette32bpp[256] = {0};

/* ---- host framebuffer --------------------------------------------------- */

namespace {

std::mutex fb_mutex;
std::vector<uint32_t> fb_pixels; /* BGRA8888, pitch == width * 4 */
int fb_width = 0;
int fb_height = 0;
uint64_t fb_frame_counter = 0;
void (*fb_frame_callback)(void *) = nullptr;
void *fb_frame_callback_userdata = nullptr;

inline uint32_t pack_bgra(uint8_t r, uint8_t g, uint8_t b) {
    return 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) |
           (uint32_t)b;
}

void empty_line_handler(const void * /*src*/) {}

void draw_line_8(const void *src) {
    if (src == nullptr || render.scale.inLine >= render.src.height) return;
    std::lock_guard<std::mutex> lock(fb_mutex);
    if (fb_pixels.empty()) return;
    const uint8_t *in = (const uint8_t *)src;
    uint32_t *out = &fb_pixels[(size_t)render.scale.inLine * fb_width];
    const uint32_t *lut = render.pal.lut.b32;
    for (Bitu x = 0; x < render.src.width; x++) out[x] = lut[in[x]];
    render.scale.inLine++;
    render.scale.outLine++;
}

void draw_line_15(const void *src) {
    if (src == nullptr || render.scale.inLine >= render.src.height) return;
    std::lock_guard<std::mutex> lock(fb_mutex);
    if (fb_pixels.empty()) return;
    const uint16_t *in = (const uint16_t *)src;
    uint32_t *out = &fb_pixels[(size_t)render.scale.inLine * fb_width];
    for (Bitu x = 0; x < render.src.width; x++) {
        const uint16_t p = in[x]; /* RGB555 */
        const uint8_t r = (uint8_t)(((p >> 10) & 0x1F) << 3);
        const uint8_t g = (uint8_t)(((p >> 5) & 0x1F) << 3);
        const uint8_t b = (uint8_t)((p & 0x1F) << 3);
        out[x] = pack_bgra((uint8_t)(r | (r >> 5)), (uint8_t)(g | (g >> 5)),
                           (uint8_t)(b | (b >> 5)));
    }
    render.scale.inLine++;
    render.scale.outLine++;
}

void draw_line_16(const void *src) {
    if (src == nullptr || render.scale.inLine >= render.src.height) return;
    std::lock_guard<std::mutex> lock(fb_mutex);
    if (fb_pixels.empty()) return;
    const uint16_t *in = (const uint16_t *)src;
    uint32_t *out = &fb_pixels[(size_t)render.scale.inLine * fb_width];
    for (Bitu x = 0; x < render.src.width; x++) {
        const uint16_t p = in[x]; /* RGB565 */
        const uint8_t r = (uint8_t)(((p >> 11) & 0x1F) << 3);
        const uint8_t g = (uint8_t)(((p >> 5) & 0x3F) << 2);
        const uint8_t b = (uint8_t)((p & 0x1F) << 3);
        out[x] = pack_bgra((uint8_t)(r | (r >> 5)), (uint8_t)(g | (g >> 6)),
                           (uint8_t)(b | (b >> 5)));
    }
    render.scale.inLine++;
    render.scale.outLine++;
}

void draw_line_32(const void *src) {
    if (src == nullptr || render.scale.inLine >= render.src.height) return;
    std::lock_guard<std::mutex> lock(fb_mutex);
    if (fb_pixels.empty()) return;
    const uint32_t *in = (const uint32_t *)src;
    uint32_t *out = &fb_pixels[(size_t)render.scale.inLine * fb_width];
    for (Bitu x = 0; x < render.src.width; x++)
        out[x] = in[x] | 0xFF000000u;
    render.scale.inLine++;
    render.scale.outLine++;
}

ScalerLineHandler_t handler_for_bpp(Bitu bpp) {
    switch (bpp) {
    case 15: return draw_line_15;
    case 16: return draw_line_16;
    case 32: return draw_line_32;
    case 8:
    default: return draw_line_8;
    }
}

scalerMode_t mode_for_bpp(Bitu bpp) {
    switch (bpp) {
    case 15: return scalerMode15;
    case 16: return scalerMode16;
    case 32: return scalerMode32;
    case 8:
    default: return scalerMode8;
    }
}

/* Same dblw/dblh/ratio computation as upstream
 * RENDER_CalcDoubleWidthHeight() in render.cpp, minus the
 * machine-specific doublescan exceptions (those only refine the hint;
 * the frontend may ignore it). */
void calc_double_width_height(Bitu width, Bitu height, double scrn_ratio,
                              bool &dblw, bool &dblh, double &ratio) {
    dblw = false;
    dblh = false;
    if (height == 0 || scrn_ratio == 0) {
        ratio = 1.0;
        return;
    }
    ratio = ((double)width / (double)height) / scrn_ratio;
    if (ratio > 1.6) {
        dblh = true;
        ratio /= 2.0;
    } else if (ratio < 0.75) {
        dblw = true;
        ratio *= 2.0;
    } else if (width < 370 && height < 280) {
        dblw = true;
        dblh = true;
    }
}

void refresh_palette_lut(void) {
    for (int i = 0; i < 256; i++) {
        const uint32_t c = pack_bgra(render.pal.rgb[i].red,
                                     render.pal.rgb[i].green,
                                     render.pal.rgb[i].blue);
        render.pal.lut.b32[i] = c;
        GFX_palette32bpp[i] = c;
        render.pal.modified[i] = 0;
    }
    render.pal.changed = false;
    render.pal.first = 256;
    render.pal.last = 0;
}

} /* namespace */

/* ---- RENDER_* interface (include/render.h) ------------------------------ */

void RENDER_SetPal(uint8_t entry, uint8_t red, uint8_t green, uint8_t blue) {
    render.pal.rgb[entry].red = red;
    render.pal.rgb[entry].green = green;
    render.pal.rgb[entry].blue = blue;
    render.pal.rgb[entry].unused = 0;
    const uint32_t c = pack_bgra(red, green, blue);
    render.pal.lut.b32[entry] = c;
    GFX_palette32bpp[entry] = c;
    if (render.pal.first > entry) render.pal.first = entry;
    if (render.pal.last < entry) render.pal.last = entry;
    render.pal.modified[entry] = 1;
    render.pal.changed = true;
}

void RENDER_SetSize(Bitu width, Bitu height, Bitu bpp, float fps,
                    double scrn_ratio) {
    if (width == 0 || height == 0) {
        LOG(LOG_MISC, LOG_WARN)("RENDER_SetSize: zero size %ux%u ignored",
                                (unsigned)width, (unsigned)height);
        render.active = false;
        return;
    }
    if (width > 8192 || height > 8192 ||
        (uint64_t)width * (uint64_t)height > 64u * 1024u * 1024u) {
        LOG(LOG_MISC, LOG_WARN)("RENDER_SetSize: oversized %ux%u ignored",
                                (unsigned)width, (unsigned)height);
        render.active = false;
        return;
    }

    bool dblw, dblh;
    double ratio;
    calc_double_width_height(width, height, scrn_ratio, dblw, dblh, ratio);

    {
        std::lock_guard<std::mutex> lock(fb_mutex);
        fb_width = (int)width;
        fb_height = (int)height;
        fb_pixels.assign((size_t)width * height, 0xFF000000u);
    }

    render.src.width = width;
    render.src.height = height;
    render.src.bpp = bpp;
    render.src.dblw = dblw;
    render.src.dblh = dblh;
    render.src.ratio = ratio;
    render.src.fps = fps;
    render.src.scrn_ratio = scrn_ratio;
    render.src.start = (width * ((bpp + 7) / 8)) / sizeof(Bitu);

    render.scale.size = 1;
    render.scale.inMode = mode_for_bpp(bpp);
    render.scale.outMode = scalerMode32;
    render.scale.op = scalerOpNormal;
    render.scale.clearCache = true;
    render.scale.hardware = false;
    render.scale.lineHandler = handler_for_bpp(bpp);
    render.scale.linePalHandler = nullptr;
    render.scale.complexHandler = nullptr;
    render.scale.blocks = width / SCALER_BLOCKSIZE;
    render.scale.lastBlock = width % SCALER_BLOCKSIZE;
    render.scale.outPitch = width * 4;
    render.scale.outWrite = nullptr;
    render.scale.cachePitch = width * ((bpp + 7) / 8);
    render.scale.cacheRead = nullptr;
    render.scale.frameCachePitch = width * 4;
    render.scale.inHeight = height;
    render.scale.inLine = 0;
    render.scale.outLine = 0;

    render.cache.pointer = nullptr;
    render.cache.width = width;
    render.cache.height = height;

    render.updating = false;
    render.active = true;
    render.disablerender = false;
    render.fullFrame = true;
    render.forceUpdate = true;

    refresh_palette_lut();

    /* vga_draw.cpp renders into TempLine; upstream RENDER_Reset()
     * (re)allocates it sized for the new width. */
    TempLineFree();
    TempLineAlloc((unsigned int)width);

    RENDER_DrawLine = empty_line_handler;
    vga.draw.must_complete_frame = true;
    last_gfx_flags = GFX_CAN_32 | GFX_RGBONLY;
}

bool RENDER_StartUpdate(void) {
    if (render.updating || !render.active || render.disablerender)
        return false;

    if (render.frameskip.count < render.frameskip.max) {
        render.frameskip.count++;
        render.frameskip.hadSkip[render.frameskip.index] = 1;
        return false;
    }
    render.frameskip.count = 0;
    render.frameskip.hadSkip[render.frameskip.index] = 0;

    if (render.pal.changed) refresh_palette_lut();

    render.scale.inLine = 0;
    render.scale.outLine = 0;
    render.scale.clearCache = false;
    RENDER_DrawLine = handler_for_bpp(render.src.bpp);
    render.updating = true;
    return true;
}

void RENDER_EndUpdate(bool abort) {
    if (!render.updating) return;
    RENDER_DrawLine = empty_line_handler;
    render.updating = false;
    render.frameskip.index =
        (render.frameskip.index + 1) % RENDER_SKIP_CACHE;
    if (abort) return;

    void (*cb)(void *) = nullptr;
    void *ud = nullptr;
    {
        std::lock_guard<std::mutex> lock(fb_mutex);
        fb_frame_counter++;
        cb = fb_frame_callback;
        ud = fb_frame_callback_userdata;
    }
    /* Called on the emulation thread, without fb_mutex held. The UWP
     * side should only queue a UI-thread redraw from here. */
    if (cb) cb(ud);
}

bool RENDER_GetForceUpdate(void) { return render.forceUpdate; }
void RENDER_SetForceUpdate(bool f) { render.forceUpdate = f; }

/* Declared locally in vga_draw.cpp; upstream render.cpp returns false
 * only for advanced scalers. We always use the normal path. */
bool RENDER_IsScalerCompatibleWithDoublescan(void) { return true; }

/* ---- RENDER_Init (upstream: src/gui/render.cpp) ------------------------- */
/* Subset: read the "render" config section into the fields the core
 * actually consults.  Scaler selection is a frontend concern
 * (MainPage integer scaling, patch39); aspect_ratio_menu()
 * (menu_callback.cpp) is likewise not reproduced.
 * patch39: RENDER_OnSectionPropChange (upstream render.cpp) is
 * registered so [render] edits from the video menu / config tool
 * (frameskip, aspect, aspect_ratio, char9, doublescan,
 * modeswitch, euro, monochrome_pal) take effect live instead of
 * only at the next launch. */

void setAspectRatio(Section_prop *section) {
    if (!section) return;
    /* Get_string returns a pointer into the property; copy before
     * splitting (upstream mutates it in place and restores it). */
    std::string ratiostr = section->Get_string("aspect_ratio");
    const size_t colon = ratiostr.find(':');
    if (colon != std::string::npos) {
        const int ratiox = atoi(ratiostr.c_str());
        const int ratioy = atoi(ratiostr.c_str() + colon + 1);
        aspect_ratio_x =
            ratiox > 0 && ratioy > 0 ? ratiox : (ratiox == -1 && ratioy == -1 ? -1 : 0);
        aspect_ratio_y =
            ratiox > 0 && ratioy > 0 ? ratioy : (ratiox == -1 && ratioy == -1 ? -1 : 0);
    } else {
        aspect_ratio_x = aspect_ratio_y = 0;
    }
}

static void ReadMonochromePal(Section_prop *section) {
    vga.draw.monochrome_pal = MonochromeColor::Green;
    vga.draw.monochrome_bright = 1;
    if (Prop_multival *prop = section->Get_multival("monochrome_pal")) {
        const std::string s_bright =
            prop->GetSection()->Get_string("bright");
        const std::string s_color =
            prop->GetSection()->Get_string("color");
        if (s_bright == "bright") vga.draw.monochrome_bright = 0;
        if (s_color == "green")
            vga.draw.monochrome_pal = MonochromeColor::Green;
        else if (s_color == "amber")
            vga.draw.monochrome_pal = MonochromeColor::Amber;
        else if (s_color == "gray" || s_color == "grey")
            vga.draw.monochrome_pal = MonochromeColor::Gray;
        else if (s_color == "white")
            vga.draw.monochrome_pal = MonochromeColor::White;
    }
}

static int ReadAspect(Section_prop *section) {
    /* aspectmodes in dosbox.cpp: false/true/0/1/yes/no/nearest/
     * bilinear.  nearest/bilinear select the surface post-render
     * filter upstream (C_SURFACE_POSTRENDER_ASPECT, not built
     * here); the UWP Image has no scaling-mode switch, so both
     * mean plain aspect correction in the frontend. */
    const std::string s_aspect = section->Get_string("aspect");
    if (s_aspect == "true" || s_aspect == "1" ||
        s_aspect == "yes" || s_aspect == "nearest" ||
        s_aspect == "bilinear")
        return ASPECT_TRUE;
    return ASPECT_FALSE;
}

/* Upstream RENDER_OnSectionPropChange, minus scaler/xBRZ/menu
 * refresh (frontend checks come from Host_VideoState).  Fires on
 * the emulator thread from Section::HandleInputline. */
static void RENDER_OnSectionPropChange(Section * /*x*/) {
    Section_prop *section =
        static_cast<Section_prop *>(control->GetSection("render"));
    if (!section) return;
    const bool p_doublescan = vga.draw.doublescan_set;
    const bool p_char9 = vga.draw.char9_set;
    const bool p_modeswitch = vga.draw.modeswitch_set;

    render.aspect = ReadAspect(section);
    setAspectRatio(section);
    render.frameskip.max = (Bitu)section->Get_int("frameskip");
    vga.draw.doublescan_set = section->Get_bool("doublescan");
    vga.draw.char9_set = section->Get_bool("char9");
#if C_SDL2
    vga.draw.modeswitch_set = section->Get_bool("modeswitch");
#endif
    eurAscii = section->Get_int("euro");
    if (eurAscii != -1 && (eurAscii < 33 || eurAscii > 255))
        eurAscii = -1;
    ReadMonochromePal(section);

    /* char9/doublescan/modeswitch change the guest mode geometry;
     * upstream schedules a VGA resize (RENDER_CallBackReset +
     * VGA_StartResize).  The framebuffer size follows via
     * RENDER_SetSize on the next mode set. */
    if (vga.draw.doublescan_set != p_doublescan ||
        vga.draw.char9_set != p_char9 ||
        vga.draw.modeswitch_set != p_modeswitch)
        VGA_StartResize();
}

void RENDER_Init() {
    Section_prop *section =
        static_cast<Section_prop *>(control->GetSection("render"));
    if (!section) {
        LOG(LOG_MISC, LOG_ERROR)("RENDER_Init: no [render] section");
        return;
    }

    LOG(LOG_MISC, LOG_DEBUG)("Initializing renderer (UWP host)");

    /* patch39: live [render] edits.  RENDER_Init runs again on
     * fresh_boot re-entry (patch33), so register only once. */
    static bool onpropchange_registered = false;
    if (!onpropchange_registered) {
        control->GetSection("render")
            ->onpropchange.push_back(&RENDER_OnSectionPropChange);
        onpropchange_registered = true;
    }

    vga.draw.doublescan_set = section->Get_bool("doublescan");
    vga.draw.char9_set = section->Get_bool("char9");
#if C_SDL2
    vga.draw.modeswitch_set = section->Get_bool("modeswitch");
#endif

    eurAscii = section->Get_int("euro");
    if (eurAscii != -1 && (eurAscii < 33 || eurAscii > 255)) {
        LOG_MSG("Euro ASCII value has to be between 33 and 255\n");
        eurAscii = -1;
    }
    setAspectRatio(section);

    ReadMonochromePal(section);

    render.scale.cacheRead = NULL;
    render.scale.outWrite = NULL;
    render.pal.first = 0;
    render.pal.last = 255;

    render.aspect = ReadAspect(section); /* patch39: yes/nearest/bilinear too */

    render.frameskip.max = (Bitu)section->Get_int("frameskip");
    render.frameskip.count = 0;
    render.frameskip.index = 0;
    render.scale.size = 1;
    render.scale.op = scalerOpNormal;
    render.scale.hardware = false;
    render.scale.forced = false;
    render.active = false;
    render.updating = false;
    render.disablerender = false;
    RENDER_DrawLine = empty_line_handler;

    mainMenu.get_item("vga_9widetext")
        .check(vga.draw.char9_set)
        .refresh_item(mainMenu);
    mainMenu.get_item("doublescan")
        .check(vga.draw.doublescan_set)
        .refresh_item(mainMenu);
    mainMenu.get_item("mapper_aspratio")
        .check(render.aspect != ASPECT_FALSE)
        .refresh_item(mainMenu);
#if C_SDL2
    mainMenu.get_item("modeswitch")
        .check(vga.draw.modeswitch_set)
        .refresh_item(mainMenu);
#endif
}

/* dosbox.cpp declares this overload (unused upstream, where sdlmain.cpp
 * calls the no-arg form); provide it so either call site links. */
void RENDER_Init(Section * /*sec*/) { RENDER_Init(); }

/* ---- framebuffer access for the UWP frontend ---------------------------- */
/* Not part of upstream; this is the seam MainPage will use in M2.
 * Usage: Host_LockFramebuffer(); copy pixels; Host_UnlockFramebuffer().
 * The pixel pointer is only valid while locked (RENDER_SetSize may
 * reallocate on a mode change). */

void Host_LockFramebuffer(void) { fb_mutex.lock(); }
void Host_UnlockFramebuffer(void) { fb_mutex.unlock(); }

const uint32_t *Host_GetFramebuffer(int *width, int *height,
                                    int *pitch_bytes,
                                    uint64_t *frame_counter) {
    if (width) *width = fb_width;
    if (height) *height = fb_height;
    if (pitch_bytes) *pitch_bytes = fb_width * 4;
    if (frame_counter) *frame_counter = fb_frame_counter;
    return fb_pixels.empty() ? nullptr : fb_pixels.data();
}

void Host_SetFrameReadyCallback(void (*callback)(void *), void *userdata) {
    std::lock_guard<std::mutex> lock(fb_mutex);
    fb_frame_callback = callback;
    fb_frame_callback_userdata = userdata;
}
