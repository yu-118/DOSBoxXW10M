// host_sdl_shim.cpp
//
// Replacement for the SDL2 library itself (vs/sdl2), which is not linked
// in M1: config-uwp.h enables C_SDL2 so the core compiles against the
// bundled SDL2 headers, and this file provides the small SDL API surface
// the 216 core files actually reference (verified by grep over
// core-files.txt). Signatures are taken from vs/sdl2/include/*.h; the
// definitions below inherit the headers' extern "C" linkage.
//
// Behaviour summary:
//   - Mutex/cond/thread/timer: real implementations on std:: primitives
//     (imfc.cpp runs genuine worker threads and depends on these).
//   - Audio (M3): one XAudio2-backed playback device; the SDL
//     callback (mixer.cpp MIXER_CallBack) is invoked from
//     OnBufferEnd.  Any open failure still returns 0 so mixer.cpp
//     takes its documented nosound path.
//   - Clipboard/text-input/window: no-ops reporting "unavailable";
//     window-size queries answer with the host framebuffer size.
//   - SDL_CD* is intentionally NOT defined here by default:
//     src/dos/cdrom.cpp #includes vs/sdl/src/cdrom/SDL_cdrom.c
//     (+ the Win32 syscdrom) itself under C_SDL2, so defining them
//     here would duplicate. That Win32 CD code (MCI) is a known UWP
//     link risk; a failure-returning replacement is provided below
//     under HOST_SDL_SHIM_PROVIDE_CDROM for when that #include is
//     removed from cdrom.cpp.
//   - SDL1-only IME entry points (SDL_SetIMValues/GetIMValues/
//     SetCompositionFontName/EnableUNICODE) are defined at the end:
//     core call sites are all guarded by !defined(C_SDL2) &&
//     defined(SDL_DOSBOX_X_SPECIAL), so they are currently
//     unreferenced, but the symbols exist if the guards change.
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

/* No SDL library / SDL_main: the UWP entry point starts the host,
 * and SDL_main.h would otherwise rename main() to SDL_main. */
#ifndef SDL_MAIN_HANDLED
#define SDL_MAIN_HANDLED 1
#endif

#include <cstdint> /* dosbox.h uses uint16_t/uint32_t without including it */

#include "dosbox.h" /* config.h (= config-uwp.h) first, core convention */
#include "SDL.h"
#include "SDL_syswm.h"

/* On desktop Windows SDL_thread.h macro-redefines SDL_CreateThread
 * (3 args) into a 5-arg form taking _beginthreadex/_endthreadex.
 * Undo that so the definitions below match the declared signatures;
 * both forms are provided. On UWP (__WINRT__) there is no macro and
 * the plain 3-arg form is used. */
#ifdef SDL_CreateThread
#undef SDL_CreateThread
#endif
#ifdef SDL_CreateThreadWithStackSize
#undef SDL_CreateThreadWithStackSize
#endif

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

/* From host_render.cpp; used to answer window-size queries. */
const uint32_t *Host_GetFramebuffer(int *width, int *height,
                                    int *pitch_bytes,
                                    uint64_t *frame_counter);
void Host_LockFramebuffer(void);
void Host_UnlockFramebuffer(void);

namespace {

thread_local std::string tls_error;

void set_error(const char *msg) { tls_error = msg ? msg : ""; }

void host_display_size(int *w, int *h) {
    int fw = 0, fh = 0;
    Host_LockFramebuffer();
    Host_GetFramebuffer(&fw, &fh, nullptr, nullptr);
    Host_UnlockFramebuffer();
    /* Before the first mode set, report the NEO panel size. */
    if (w) *w = fw > 0 ? fw : 720;
    if (h) *h = fh > 0 ? fh : 1280;
}

Uint32 initialized_mask = 0;

} /* namespace */

/* ---- error -------------------------------------------------------------- */

int SDL_SetError(const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt ? fmt : "", ap);
    va_end(ap);
    set_error(buf);
    return -1;
}

const char *SDL_GetError(void) { return tls_error.c_str(); }
void SDL_ClearError(void) { tls_error.clear(); }

char *SDL_GetErrorMsg(char *errstr, int maxlen) {
    if (errstr && maxlen > 0) {
        std::strncpy(errstr, tls_error.c_str(), (size_t)maxlen - 1);
        errstr[maxlen - 1] = '\0';
    }
    return errstr;
}

/* SDL_OutOfMemory() in SDL_error.h expands to SDL_Error(SDL_ENOMEM);
 * the SDL1 CD-ROM code included by cdrom.cpp uses it. */
int SDL_Error(SDL_errorcode code) {
    set_error(code == SDL_ENOMEM ? "Out of memory" : "SDL error");
    return -1;
}

/* ---- init / quit ---------------------------------------------------------- */

int SDL_InitSubSystem(Uint32 flags) {
    /* Audio init "succeeds" so mixer.cpp proceeds to
     * SDL_OpenAudioDevice.  Even if that fails (nosound mode), it
     * fills *obtained first; failing here instead left obtained
     * uninitialized for the log line at the end of MIXER_Init
     * (RTC #3). */
    initialized_mask |= flags;
    return 0;
}

int SDL_Init(Uint32 flags) { return SDL_InitSubSystem(flags); }

void SDL_QuitSubSystem(Uint32 flags) { initialized_mask &= ~flags; }

Uint32 SDL_WasInit(Uint32 flags) {
    return flags ? (initialized_mask & flags) : initialized_mask;
}

void SDL_Quit(void) { initialized_mask = 0; }

/* ---- timer ---------------------------------------------------------------- */

Uint32 SDL_GetTicks(void) {
    using namespace std::chrono;
    static const steady_clock::time_point start = steady_clock::now();
    return (Uint32)duration_cast<milliseconds>(steady_clock::now() - start)
        .count();
}

Uint64 SDL_GetTicks64(void) {
    using namespace std::chrono;
    static const steady_clock::time_point start = steady_clock::now();
    return (Uint64)duration_cast<milliseconds>(steady_clock::now() - start)
        .count();
}

Uint64 SDL_GetPerformanceCounter(void) {
    using namespace std::chrono;
    return (Uint64)steady_clock::now().time_since_epoch().count();
}

Uint64 SDL_GetPerformanceFrequency(void) {
    using namespace std::chrono;
    return (Uint64)steady_clock::period::den / steady_clock::period::num;
}

void SDL_Delay(Uint32 ms) {
    if (!ms) return;
    if (ms > 10) {
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
        return;
    }
    /* patch62: short delays must actually be short.  The core's
     * increaseticks() (dosbox.cpp) paces cycles=max/auto with
     * wrap_delay(1..4) and measures the slept time via GetTicks()
     * to correct ticksDone before estimating CPU_CycleMax.
     * std::this_thread::sleep_for on Windows is subject to the
     * default ~15.6ms timer granularity (real SDL raises the
     * timer resolution; this shim never did, and UWP offers no
     * timeBeginPeriod), so a requested 1ms sleep could return
     * ~15ms later.  That distorts the sleep measurement and the
     * ticksScheduled/ticksDone ratio, and the auto estimator
     * can collapse CPU_CycleMax to a tiny value while the host
     * sits mostly idle (yu measured exactly that; fixed cycles
     * were dramatically faster).  Yield-spin to a steady_clock
     * deadline instead: bounded to <=10ms, and yield lets the
     * UI/audio threads run on the NEO's cores meanwhile. */
    using namespace std::chrono;
    const steady_clock::time_point deadline =
        steady_clock::now() + milliseconds(ms);
    while (steady_clock::now() < deadline)
        std::this_thread::yield();
}

/* ---- mutex / cond --------------------------------------------------------- */
/* SDL mutexes are recursive; std::recursive_mutex matches. CondWait uses
 * condition_variable_any so it can wait on the recursive mutex. Caveat:
 * like the real SDL implementation's contract, the mutex must be locked
 * exactly once by the waiting thread (imfc.cpp does this); a recursion
 * depth > 1 would not be fully released by the wait. */

struct SDL_mutex {
    std::recursive_mutex m;
};

struct SDL_cond {
    std::condition_variable_any cv;
};

SDL_mutex *SDL_CreateMutex(void) { return new SDL_mutex(); }

int SDL_LockMutex(SDL_mutex *mutex) {
    if (!mutex) return -1;
    mutex->m.lock();
    return 0;
}

int SDL_TryLockMutex(SDL_mutex *mutex) {
    if (!mutex) return -1;
    return mutex->m.try_lock() ? 0 : SDL_MUTEX_TIMEDOUT;
}

int SDL_UnlockMutex(SDL_mutex *mutex) {
    if (!mutex) return -1;
    mutex->m.unlock();
    return 0;
}

void SDL_DestroyMutex(SDL_mutex *mutex) { delete mutex; }

SDL_cond *SDL_CreateCond(void) { return new SDL_cond(); }

int SDL_CondSignal(SDL_cond *cond) {
    if (!cond) return -1;
    cond->cv.notify_one();
    return 0;
}

int SDL_CondBroadcast(SDL_cond *cond) {
    if (!cond) return -1;
    cond->cv.notify_all();
    return 0;
}

int SDL_CondWait(SDL_cond *cond, SDL_mutex *mutex) {
    if (!cond || !mutex) return -1;
    std::unique_lock<std::recursive_mutex> lock(mutex->m,
                                                std::adopt_lock);
    cond->cv.wait(lock);
    lock.release(); /* caller still owns the (re-acquired) lock */
    return 0;
}

int SDL_CondWaitTimeout(SDL_cond *cond, SDL_mutex *mutex, Uint32 ms) {
    if (!cond || !mutex) return -1;
    std::unique_lock<std::recursive_mutex> lock(mutex->m,
                                                std::adopt_lock);
    const std::cv_status st =
        cond->cv.wait_for(lock, std::chrono::milliseconds(ms));
    lock.release();
    return st == std::cv_status::timeout ? SDL_MUTEX_TIMEDOUT : 0;
}

void SDL_DestroyCond(SDL_cond *cond) { delete cond; }

/* ---- thread --------------------------------------------------------------- */

struct SDL_Thread {
    std::thread th;
    SDL_threadID id = 0;
    int status = 0;
    std::string name;
    bool detached = false;
};

namespace {
std::atomic<SDL_threadID> next_thread_id{1};
thread_local SDL_threadID tls_thread_id = 0;
} /* namespace */

static SDL_Thread *create_thread(SDL_ThreadFunction fn, const char *name,
                                 void *data) {
    if (!fn) return nullptr;
    SDL_Thread *t = new SDL_Thread();
    t->name = name ? name : "";
    t->id = next_thread_id.fetch_add(1);
    const SDL_threadID id = t->id;
    try {
        t->th = std::thread([t, fn, data, id]() {
            tls_thread_id = id;
            t->status = fn(data);
        });
    } catch (...) {
        delete t;
        set_error("UWP host: thread creation failed");
        return nullptr;
    }
    return t;
}

#if defined(SDL_PASSED_BEGINTHREAD_ENDTHREAD)
/* Desktop-Windows form declared in SDL_thread.h; the begin/end
 * thread hooks are ignored because std::thread manages the CRT. */
SDL_Thread *SDL_CreateThread(SDL_ThreadFunction fn, const char *name,
                             void *data,
                             pfnSDL_CurrentBeginThread /*pfnBeginThread*/,
                             pfnSDL_CurrentEndThread /*pfnEndThread*/) {
    return create_thread(fn, name, data);
}

SDL_Thread *SDL_CreateThreadWithStackSize(
    SDL_ThreadFunction fn, const char *name, const size_t /*stacksize*/,
    void *data, pfnSDL_CurrentBeginThread /*pfnBeginThread*/,
    pfnSDL_CurrentEndThread /*pfnEndThread*/) {
    return create_thread(fn, name, data);
}
#else
SDL_Thread *SDL_CreateThread(SDL_ThreadFunction fn, const char *name,
                             void *data) {
    return create_thread(fn, name, data);
}

SDL_Thread *SDL_CreateThreadWithStackSize(SDL_ThreadFunction fn,
                                          const char *name,
                                          const size_t /*stacksize*/,
                                          void *data) {
    return create_thread(fn, name, data);
}
#endif

const char *SDL_GetThreadName(SDL_Thread *thread) {
    return thread ? thread->name.c_str() : "";
}

int SDL_SetThreadPriority(SDL_ThreadPriority /*priority*/) { return 0; }

SDL_threadID SDL_ThreadID(void) {
    if (tls_thread_id == 0) tls_thread_id = next_thread_id.fetch_add(1);
    return tls_thread_id;
}

SDL_threadID SDL_GetThreadID(SDL_Thread *thread) {
    return thread ? thread->id : 0;
}

void SDL_WaitThread(SDL_Thread *thread, int *status) {
    if (!thread) return;
    if (!thread->detached && thread->th.joinable()) thread->th.join();
    if (status) *status = thread->status;
    delete thread;
}

void SDL_DetachThread(SDL_Thread *thread) {
    if (!thread) return;
    thread->detached = true;
    if (thread->th.joinable()) thread->th.detach();
    /* Like SDL, the handle is freed here; caller must not reuse it.
     * status/name are lost, which is the documented detach contract. */
    delete thread;
}

/* ---- audio (XAudio2, M3) -------------------------------------------------- */
/* SDL audio device backed by XAudio2 (built into Windows 8+/W10M;
 * headers/libs in the Windows SDK, link xaudio2.lib -- see
 * dosbox-core.props and the pragma below).
 *
 * Model: one playback device (all the core opens; mixer.cpp).
 * SDL_OpenAudioDevice honours the desired spec exactly -- freq,
 * AUDIO_S16SYS, 1-2 channels, samples (clamped to a sane range) --
 * because XAudio2 source voices accept arbitrary PCM rates and the
 * mastering voice resamples to the endpoint.  *obtained therefore
 * reports what was actually adopted, which mixer.cpp then uses as
 * its rate/blocksize.  Any failure returns 0 with *obtained filled
 * from *desired, so mixer.cpp falls back to nosound exactly as in
 * M1 (and its final log line never reads uninitialized fields).
 *
 * Streaming: kNumAudioBuffers buffers of `samples` frames are kept queued
 * on the source voice.  OnBufferEnd (XAudio2 processing thread)
 * refills the finished buffer through the SDL callback and
 * resubmits it -- the same pattern SDL's own XAudio2 backend uses.
 * The callback therefore runs on a non-emulator thread, as SDL
 * guarantees and MIXER_CallBack assumes.  SDL_LockAudioDevice takes
 * the same recursive mutex the refill path holds while invoking the
 * callback, so MIXER_Mix/MIXER_FillUp on the emulator thread exclude
 * MIXER_CallBack just as with real SDL.  Recursive, so a nested
 * FillUp under the lock cannot self-deadlock.
 *
 * The device starts paused (SDL semantics): buffers are pre-queued
 * with silence and SDL_PauseAudioDevice(dev, 0) starts the voice.
 * Initial silence also gives the mixer its prebuffer time.
 * 3 x 1024 frames at 48 kHz queues ~64 ms; refill data is generated
 * ~43 ms before it plays, well inside mixer.cpp's drop/prebuffer
 * thresholds (2*blocksize / 20 ms).
 */

#if defined(_MSC_VER)
#pragma comment(lib, "xaudio2.lib")
#endif

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <xaudio2.h>

namespace {

const SDL_AudioDeviceID kAudioDeviceId = 2; /* 0 invalid, 1 legacy */
const int kNumAudioBuffers = 8; /* patch37: was 3 (~64ms), yu reported stuttering audio in Win3.1; 8x1024@48k ~= 170ms queue */

void audio_log(const char *fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    OutputDebugStringA(buf);
}

/* patch71 音声を WAV に保存: tap the mixer callback output
 * (16-bit PCM, device freq/channels) into a WAV file. */
static std::FILE *g_wav_capture = nullptr;
static long g_wav_data_bytes = 0;
static void wav_write_header(std::FILE *f, int freq, int channels,
                             long data_bytes) {
    unsigned char h[44] = {};
    std::memcpy(h, "RIFF", 4);
    unsigned int riff = (unsigned int)(36 + data_bytes);
    std::memcpy(h + 4, &riff, 4);
    std::memcpy(h + 8, "WAVEfmt ", 8);
    unsigned int sub = 16; std::memcpy(h + 16, &sub, 4);
    unsigned short fmt = 1; std::memcpy(h + 20, &fmt, 2);
    unsigned short ch = (unsigned short)channels;
    std::memcpy(h + 22, &ch, 2);
    unsigned int fr = (unsigned int)freq; std::memcpy(h + 24, &fr, 4);
    unsigned int br = fr * ch * 2; std::memcpy(h + 28, &br, 4);
    unsigned short ba = (unsigned short)(ch * 2);
    std::memcpy(h + 32, &ba, 2);
    unsigned short bps = 16; std::memcpy(h + 34, &bps, 2);
    std::memcpy(h + 36, "data", 4);
    unsigned int db = (unsigned int)data_bytes;
    std::memcpy(h + 40, &db, 4);
    std::fwrite(h, 1, 44, f);
}
struct HostAudioDevice : IXAudio2VoiceCallback {
    IXAudio2 *engine = nullptr;
    IXAudio2MasteringVoice *master = nullptr;
    IXAudio2SourceVoice *source = nullptr;
    SDL_AudioCallback callback = nullptr;
    void *userdata = nullptr;
    int freq = 48000; int channels = 2; /* patch71 WAV tap */
    Uint32 buffer_bytes = 0;
    std::vector<Uint8> buffers[kNumAudioBuffers];
    std::recursive_mutex mutex; /* callback vs SDL_LockAudioDevice */
    bool closing = false;
    bool failed = false; /* OnVoiceError: stop resubmitting */
    bool com_initialized = false;

    virtual ~HostAudioDevice() {}

    void STDMETHODCALLTYPE OnVoiceProcessingPassStart(UINT32) override {}
    void STDMETHODCALLTYPE OnVoiceProcessingPassEnd(void) override {}
    void STDMETHODCALLTYPE OnStreamEnd(void) override {}
    void STDMETHODCALLTYPE OnBufferStart(void *) override {}
    void STDMETHODCALLTYPE OnLoopEnd(void *) override {}

    void STDMETHODCALLTYPE OnBufferEnd(void *context) override {
        const int index = (int)(std::intptr_t)context;
        if (index < 0 || index >= kNumAudioBuffers) return;
        std::lock_guard<std::recursive_mutex> lock(mutex);
        if (closing || failed || !source || !callback) return;
        Uint8 *data = buffers[index].data();
        std::memset(data, 0, buffer_bytes); /* silence if callback short */
        callback(userdata, data, (int)buffer_bytes);
        if (g_wav_capture) {
            std::fwrite(data, 1, buffer_bytes, g_wav_capture);
            g_wav_data_bytes += buffer_bytes;
        }
        XAUDIO2_BUFFER buf;
        std::memset(&buf, 0, sizeof(buf));
        buf.AudioBytes = buffer_bytes;
        buf.pAudioData = data;
        buf.pContext = context;
        const HRESULT hr = source->SubmitSourceBuffer(&buf, nullptr);
        if (FAILED(hr)) {
            failed = true;
            audio_log("host_audio: SubmitSourceBuffer failed hr=0x%08lX\n",
                      (unsigned long)hr);
        }
    }

    void STDMETHODCALLTYPE OnVoiceError(void *, HRESULT error) override {
        /* e.g. endpoint removed.  No restart attempt in M3: stop
         * resubmitting so the guest runs silent instead of spinning;
         * reopening the app recovers. */
        failed = true;
        audio_log("host_audio: voice error hr=0x%08lX, audio stopped\n",
                  (unsigned long)error);
    }
};

HostAudioDevice *g_audio = nullptr;

void audio_teardown(HostAudioDevice *dev) {
    if (!dev) return;
    {
        std::lock_guard<std::recursive_mutex> lock(dev->mutex);
        dev->closing = true;
    }
    /* Do not hold dev->mutex below: Flush/DestroyVoice invoke
     * OnBufferEnd, which takes it. */
    if (dev->source) {
        dev->source->Stop(0);
        dev->source->FlushSourceBuffers();
        dev->source->DestroyVoice();
        dev->source = nullptr;
    }
    if (dev->master) {
        dev->master->DestroyVoice();
        dev->master = nullptr;
    }
    if (dev->engine) {
        dev->engine->Release();
        dev->engine = nullptr;
    }
    if (dev->com_initialized) CoUninitialize();
    delete dev;
}

HostAudioDevice *audio_device_for(SDL_AudioDeviceID id) {
    /* 1 is the legacy SDL_OpenAudio id; both name the one device. */
    if (!g_audio) return nullptr;
    return (id == kAudioDeviceId || id == 1) ? g_audio : nullptr;
}

} /* namespace */

SDL_AudioDeviceID SDL_OpenAudioDevice(const char * /*device*/,
                                      int iscapture,
                                      const SDL_AudioSpec *desired,
                                      SDL_AudioSpec *obtained,
                                      int /*allowed_changes*/) {
    if (obtained && desired) *obtained = *desired;
    if (!desired || !desired->callback) {
        set_error("UWP host: audio spec/callback missing");
        return 0;
    }
    if (iscapture) {
        set_error("UWP host: audio capture not implemented");
        return 0;
    }
    if (g_audio) {
        set_error("UWP host: audio device already open");
        return 0;
    }
    if (desired->format != AUDIO_S16SYS ||
        (desired->channels != 1 && desired->channels != 2) ||
        desired->freq < 4000 || desired->freq > 384000) {
        set_error("UWP host: unsupported audio format/channels/freq");
        return 0;
    }

    Uint16 samples = desired->samples ? desired->samples : 1024;
    if (samples < 128) samples = 128;
    if (samples > 8192) samples = 8192;

    HostAudioDevice *dev = new HostAudioDevice();
    dev->callback = desired->callback;
    dev->userdata = desired->userdata;
    dev->freq = desired->freq; dev->channels = desired->channels;
    dev->buffer_bytes =
        (Uint32)samples * (Uint32)desired->channels * 2u;

    /* XAudio2Create requires COM initialized on the calling thread.
     * This runs on the emulator thread (MIXER_Init), which nothing
     * else initializes.  RPC_E_CHANGED_MODE means COM is already up
     * in another apartment; that still satisfies XAudio2, but then
     * the CoUninitialize is not ours to call. */
    const HRESULT hr_com =
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    dev->com_initialized = SUCCEEDED(hr_com);
    if (FAILED(hr_com) && hr_com != RPC_E_CHANGED_MODE) {
        audio_log("host_audio: CoInitializeEx failed hr=0x%08lX\n",
                  (unsigned long)hr_com);
        set_error("UWP host: CoInitializeEx failed");
        audio_teardown(dev);
        return 0;
    }

    HRESULT hr = XAudio2Create(&dev->engine, 0,
                               XAUDIO2_DEFAULT_PROCESSOR);
    if (FAILED(hr)) {
        audio_log("host_audio: XAudio2Create failed hr=0x%08lX\n",
                  (unsigned long)hr);
        set_error("UWP host: XAudio2Create failed");
        audio_teardown(dev);
        return 0;
    }

    /* Default mastering voice: endpoint channels/rate; the source
     * voice resamples from the mixer's rate. */
    hr = dev->engine->CreateMasteringVoice(&dev->master);
    if (FAILED(hr)) {
        audio_log("host_audio: CreateMasteringVoice failed hr=0x%08lX\n",
                  (unsigned long)hr);
        set_error("UWP host: CreateMasteringVoice failed");
        audio_teardown(dev);
        return 0;
    }

    WAVEFORMATEX wfx;
    std::memset(&wfx, 0, sizeof(wfx));
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = desired->channels;
    wfx.nSamplesPerSec = (DWORD)desired->freq;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = (WORD)(desired->channels * 2);
    wfx.nAvgBytesPerSec = wfx.nSamplesPerSec * wfx.nBlockAlign;
    wfx.cbSize = 0;

    hr = dev->engine->CreateSourceVoice(&dev->source, &wfx, 0,
                                        XAUDIO2_DEFAULT_FREQ_RATIO,
                                        dev, nullptr, nullptr);
    if (FAILED(hr)) {
        audio_log("host_audio: CreateSourceVoice failed hr=0x%08lX\n",
                  (unsigned long)hr);
        set_error("UWP host: CreateSourceVoice failed");
        audio_teardown(dev);
        return 0;
    }

    for (int i = 0; i < kNumAudioBuffers; i++) {
        dev->buffers[i].assign(dev->buffer_bytes, 0);
        XAUDIO2_BUFFER buf;
        std::memset(&buf, 0, sizeof(buf));
        buf.AudioBytes = dev->buffer_bytes;
        buf.pAudioData = dev->buffers[i].data();
        buf.pContext = (void *)(std::intptr_t)i;
        hr = dev->source->SubmitSourceBuffer(&buf, nullptr);
        if (FAILED(hr)) {
            audio_log("host_audio: initial SubmitSourceBuffer "
                      "failed hr=0x%08lX\n", (unsigned long)hr);
            set_error("UWP host: SubmitSourceBuffer failed");
            audio_teardown(dev);
            return 0;
        }
    }

    if (obtained) {
        *obtained = *desired;
        obtained->samples = samples;
        obtained->silence = 0;
        obtained->padding = 0;
        obtained->size = dev->buffer_bytes;
    }
    g_audio = dev;
    audio_log("host_audio: opened freq=%d channels=%d samples=%d "
              "buffers=%d (paused)\n",
              desired->freq, (int)desired->channels, (int)samples,
              kNumAudioBuffers);
    return kAudioDeviceId;
}

int SDL_OpenAudio(SDL_AudioSpec *desired, SDL_AudioSpec *obtained) {
    /* Legacy entry point: same single device, id 1 semantics are
     * handled by audio_device_for().  With obtained==NULL SDL
     * promises the desired spec is used as-is, which we honour. */
    return SDL_OpenAudioDevice(nullptr, 0, desired, obtained, 0) ? 0 : -1;
}

void SDL_PauseAudioDevice(SDL_AudioDeviceID id, int pause_on) {
    HostAudioDevice *dev = audio_device_for(id);
    if (!dev || !dev->source) return;
    const HRESULT hr =
        pause_on ? dev->source->Stop(0) : dev->source->Start(0);
    if (FAILED(hr))
        audio_log("host_audio: %s failed hr=0x%08lX\n",
                  pause_on ? "Stop" : "Start", (unsigned long)hr);
    else
        audio_log("host_audio: %s\n", pause_on ? "paused" : "playing");
}

void SDL_PauseAudio(int pause_on) { SDL_PauseAudioDevice(1, pause_on); }

void SDL_LockAudioDevice(SDL_AudioDeviceID id) {
    HostAudioDevice *dev = audio_device_for(id);
    if (dev) dev->mutex.lock();
}

void SDL_UnlockAudioDevice(SDL_AudioDeviceID id) {
    HostAudioDevice *dev = audio_device_for(id);
    if (dev) dev->mutex.unlock();
}

void SDL_LockAudio(void) { SDL_LockAudioDevice(1); }
void SDL_UnlockAudio(void) { SDL_UnlockAudioDevice(1); }

void SDL_CloseAudioDevice(SDL_AudioDeviceID id) {
    HostAudioDevice *dev = audio_device_for(id);
    if (!dev) return;
    g_audio = nullptr;
    audio_teardown(dev);
    audio_log("host_audio: closed\n");
}

void SDL_CloseAudio(void) { SDL_CloseAudioDevice(1); }

/* ---- clipboard -------------------------------------------------------------- */
/* Callers in clipboard.cpp / dos_misc.cpp null-check GetClipboardText
 * and free it with SDL_free; returning NULL is the documented failure. */

int SDL_SetClipboardText(const char * /*text*/) {
    set_error("UWP host: clipboard not implemented (M1)");
    return -1;
}

char *SDL_GetClipboardText(void) { return nullptr; }
SDL_bool SDL_HasClipboardText(void) { return SDL_FALSE; }

void *SDL_malloc(size_t size) { return malloc(size); }
void SDL_free(void *mem) { free(mem); }

/* Used by the SDL1 CD-ROM code cdrom.cpp #includes (win32 syscdrom).
 * SDL_memcpy/SDL_memset/SDL_arraysize are macros in SDL_stdinc.h and
 * SDL_SwapBE16/32/64 and SDL_SwapLE16/32/64 are macros/inlines in
 * SDL_endian.h, so they need
 * no symbols here. */
char *SDL_strdup(const char *str) {
    if (!str) return nullptr;
    const size_t len = std::strlen(str) + 1;
    char *copy = (char *)malloc(len);
    if (copy) std::memcpy(copy, str, len);
    return copy;
}

int SDL_vsnprintf(char *text, size_t maxlen, const char *fmt, va_list ap) {
    return vsnprintf(text, maxlen, fmt, ap);
}

int SDL_snprintf(char *text, size_t maxlen, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    const int ret = vsnprintf(text, maxlen, fmt, ap);
    va_end(ap);
    return ret;
}

/* ---- keyboard / text input -------------------------------------------------- */

void SDL_StartTextInput(void) {}
void SDL_StopTextInput(void) {}
SDL_bool SDL_IsTextInputActive(void) { return SDL_FALSE; }

SDL_Keymod SDL_GetModState(void) { return KMOD_NONE; }

SDL_Scancode SDL_GetScancodeFromKey(SDL_Keycode key) {
    /* Minimal US-layout mapping; enough for clipboard paste strokes
     * (clipboard.cpp GenKBStroke) once PushEvent is wired to the guest
     * keyboard in M2. */
    if (key >= SDLK_a && key <= SDLK_z)
        return (SDL_Scancode)(SDL_SCANCODE_A + (key - SDLK_a));
    if (key >= SDLK_1 && key <= SDLK_9)
        return (SDL_Scancode)(SDL_SCANCODE_1 + (key - SDLK_1));
    switch (key) {
    case SDLK_0: return SDL_SCANCODE_0;
    case SDLK_RETURN: return SDL_SCANCODE_RETURN;
    case SDLK_ESCAPE: return SDL_SCANCODE_ESCAPE;
    case SDLK_BACKSPACE: return SDL_SCANCODE_BACKSPACE;
    case SDLK_TAB: return SDL_SCANCODE_TAB;
    case SDLK_SPACE: return SDL_SCANCODE_SPACE;
    case SDLK_MINUS: return SDL_SCANCODE_MINUS;
    case SDLK_EQUALS: return SDL_SCANCODE_EQUALS;
    case SDLK_LEFTBRACKET: return SDL_SCANCODE_LEFTBRACKET;
    case SDLK_RIGHTBRACKET: return SDL_SCANCODE_RIGHTBRACKET;
    case SDLK_BACKSLASH: return SDL_SCANCODE_BACKSLASH;
    case SDLK_SEMICOLON: return SDL_SCANCODE_SEMICOLON;
    case SDLK_QUOTE: return SDL_SCANCODE_APOSTROPHE;
    case SDLK_BACKQUOTE: return SDL_SCANCODE_GRAVE;
    case SDLK_COMMA: return SDL_SCANCODE_COMMA;
    case SDLK_PERIOD: return SDL_SCANCODE_PERIOD;
    case SDLK_SLASH: return SDL_SCANCODE_SLASH;
    case SDLK_CAPSLOCK: return SDL_SCANCODE_CAPSLOCK;
    case SDLK_UP: return SDL_SCANCODE_UP;
    case SDLK_DOWN: return SDL_SCANCODE_DOWN;
    case SDLK_LEFT: return SDL_SCANCODE_LEFT;
    case SDLK_RIGHT: return SDL_SCANCODE_RIGHT;
    case SDLK_HOME: return SDL_SCANCODE_HOME;
    case SDLK_END: return SDL_SCANCODE_END;
    case SDLK_PAGEUP: return SDL_SCANCODE_PAGEUP;
    case SDLK_PAGEDOWN: return SDL_SCANCODE_PAGEDOWN;
    case SDLK_INSERT: return SDL_SCANCODE_INSERT;
    case SDLK_DELETE: return SDL_SCANCODE_DELETE;
    default:
        if (key >= SDLK_F1 && key <= SDLK_F12)
            return (SDL_Scancode)(SDL_SCANCODE_F1 + (key - SDLK_F1));
        return SDL_SCANCODE_UNKNOWN;
    }
}

SDL_bool SDL_SetHint(const char * /*name*/, const char * /*value*/) {
    return SDL_TRUE;
}

/* ---- events / mouse --------------------------------------------------------- */

int SDL_PushEvent(SDL_Event * /*event*/) {
    /* M1: dropped. Clipboard paste-to-guest needs this translated to
     * KEYBOARD_AddKey by the host input path (M2). */
    return 0;
}

int SDL_ShowCursor(int toggle) {
    static int state = SDL_ENABLE;
    if (toggle == SDL_ENABLE || toggle == SDL_DISABLE) state = toggle;
    return state;
}

/* ---- video / window --------------------------------------------------------- */
/* There is no SDL window; GFX_GetSDLWindow() (host_stubs.cpp) returns
 * NULL and every function here tolerates it. */

void SDL_SetWindowTitle(SDL_Window * /*window*/, const char * /*title*/) {}
void SDL_SetWindowPosition(SDL_Window * /*window*/, int /*x*/, int /*y*/) {}

void SDL_GetWindowSize(SDL_Window * /*window*/, int *w, int *h) {
    host_display_size(w, h);
}

SDL_Surface *SDL_GetWindowSurface(SDL_Window * /*window*/) {
    return nullptr;
}

int SDL_GetNumVideoDisplays(void) { return 1; }

int SDL_GetDisplayBounds(int displayIndex, SDL_Rect *rect) {
    if (displayIndex != 0 || !rect) return -1;
    rect->x = 0;
    rect->y = 0;
    host_display_size(&rect->w, &rect->h);
    return 0;
}

int SDL_GetDesktopDisplayMode(int displayIndex, SDL_DisplayMode *mode) {
    if (displayIndex != 0 || !mode) return -1;
    mode->format = SDL_PIXELFORMAT_BGRA8888;
    host_display_size(&mode->w, &mode->h);
    mode->refresh_rate = 60;
    mode->driverdata = nullptr;
    return 0;
}

SDL_bool SDL_GetWindowWMInfo(SDL_Window * /*window*/,
                             SDL_SysWMinfo * /*info*/) {
    return SDL_FALSE;
}

/* ---- pixel format ----------------------------------------------------------- */

Uint32 SDL_MapRGBA(const SDL_PixelFormat *format, Uint8 r, Uint8 g,
                   Uint8 b, Uint8 a) {
    if (!format) {
        /* Host framebuffer layout: BGRA8888. */
        return ((Uint32)a << 24) | ((Uint32)r << 16) | ((Uint32)g << 8) |
               (Uint32)b;
    }
    return (((Uint32)(r >> format->Rloss)) << format->Rshift) |
           (((Uint32)(g >> format->Gloss)) << format->Gshift) |
           (((Uint32)(b >> format->Bloss)) << format->Bshift) |
           (((Uint32)(a >> format->Aloss)) << format->Ashift);
}

Uint32 SDL_MapRGB(const SDL_PixelFormat *format, Uint8 r, Uint8 g, Uint8 b) {
    return SDL_MapRGBA(format, r, g, b, 0xFF);
}

/* ---- SDL1-only IME entry points ------------------------------------------ */
/* Declarations are from the bundled SDL1 headers
 * (vs/sdl/include/SDL_events.h, SDL_keyboard.h); SDL2 headers do not
 * declare them. All core call sites (dosbox.cpp SetIME,
 * ints/int_dosv.cpp, ints/bios_keyboard.cpp, ints/int10_modes.cpp)
 * are guarded by !defined(C_SDL2) && defined(SDL_DOSBOX_X_SPECIAL),
 * so with config-uwp.h these are unreferenced. SDL_imvalue is an
 * enum in SDL1; int is ABI-compatible for the symbol. GetIMValues
 * callers treat a NULL return as success and then read the output
 * value, so failure must return non-NULL to avoid uninitialised
 * reads if a call site is ever enabled. */

extern "C" char *SDL_SetIMValues(int /*value*/, ...) {
    return (char *)"UWP host: SDL1 IME not supported";
}

extern "C" char *SDL_GetIMValues(int /*value*/, ...) {
    return (char *)"UWP host: SDL1 IME not supported";
}

extern "C" void SDL_SetCompositionFontName(const char * /*name*/) {}

extern "C" int SDL_EnableUNICODE(int /*enable*/) { return 0; }

/* ---- SDL_CD* (disabled by default, see header comment) -------------------- */
#if defined(HOST_SDL_SHIM_PROVIDE_CDROM)
/* Enable only after removing the SDL_cdrom.c/syscdrom #includes from
 * src/dos/cdrom.cpp, otherwise these duplicate its definitions.
 * Types copied from vs/sdl/src/cdrom/compat_SDL_cdrom.h (the header
 * src/dos/cdrom.h uses under C_SDL2); keep layouts in sync.
 * Behaviour: no physical CD drives on W10M; CD images go through
 * cdrom_image.cpp, which does not use this API. */
extern "C" {

typedef enum {
    CD_TRAYEMPTY,
    CD_STOPPED,
    CD_PLAYING,
    CD_PAUSED,
    CD_ERROR = -1
} CDstatus;

typedef struct SDL_CDtrack {
    Uint8 id;
    Uint8 type;
    Uint16 unused;
    Uint32 length;
    Uint32 offset;
} SDL_CDtrack;

typedef struct SDL_CD {
    int id;
    CDstatus status;
    int numtracks;
    int cur_track;
    int cur_frame;
    SDL_CDtrack track[99 + 1]; /* SDL_MAX_TRACKS + 1 */
} SDL_CD;

int SDL_CDROMInit(void) { return -1; }
void SDL_CDROMQuit(void) {}
int SDL_CDNumDrives(void) { return 0; }
const char *SDL_CDName(int /*drive*/) { return nullptr; }
SDL_CD *SDL_CDOpen(int /*drive*/) { return nullptr; }
CDstatus SDL_CDStatus(SDL_CD * /*cdrom*/) { return CD_ERROR; }
int SDL_CDPlayTracks(SDL_CD * /*cdrom*/, int /*start_track*/,
                     int /*start_frame*/, int /*ntracks*/,
                     int /*nframes*/) {
    return -1;
}
int SDL_CDPlay(SDL_CD * /*cdrom*/, int /*start*/, int /*length*/) {
    return -1;
}
int SDL_CDPause(SDL_CD * /*cdrom*/) { return -1; }
int SDL_CDResume(SDL_CD * /*cdrom*/) { return -1; }
int SDL_CDStop(SDL_CD * /*cdrom*/) { return -1; }
int SDL_CDEject(SDL_CD * /*cdrom*/) { return -1; }
void SDL_CDClose(SDL_CD * /*cdrom*/) {}

} /* extern "C" */
#endif /* HOST_SDL_SHIM_PROVIDE_CDROM */

extern "C" int Host_WavCaptureToggleImpl(const char *path) {
    if (g_wav_capture) {
        std::FILE *f = g_wav_capture;
        g_wav_capture = nullptr;
        int freq = g_audio ? g_audio->freq : 48000;
        int ch = g_audio ? g_audio->channels : 2;
        std::fseek(f, 0, SEEK_SET);
        wav_write_header(f, freq, ch, g_wav_data_bytes);
        std::fclose(f);
        g_wav_data_bytes = 0;
        return 0;
    }
    if (!path || !path[0]) return -1;
    std::FILE *f = std::fopen(path, "wb");
    if (!f) return -1;
    int freq = g_audio ? g_audio->freq : 48000;
    int ch = g_audio ? g_audio->channels : 2;
    wav_write_header(f, freq, ch, 0);
    g_wav_data_bytes = 0;
    g_wav_capture = f;
    return 1;
}
