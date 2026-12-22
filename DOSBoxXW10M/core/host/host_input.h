// host_input.h
//
// M2 input queue between the UWP UI thread and the emulator thread.
//
// KEYBOARD_AddKey() / Mouse_*() in the core are NOT thread-safe: they
// mutate the keyboard controller buffer, PIC state and mouse state
// with no locking (src/hardware/keyboard.cpp, src/ints/mouse.cpp),
// and upstream only ever calls them from the SDL event pump on the
// emulator thread.  So the UI thread only enqueues plain-data events
// here, and Host_DrainInput() -- called from GFX_Events(), which the
// tick loop in src/dosbox.cpp invokes on the emulator thread --
// replays them into the core.
//
// This header is plain C so the C++/CX MainPage can include it
// without pulling in core headers.  kbd_key values are the KBD_KEYS
// enum values from include/keyboard.h; MainPage includes that header
// directly (the props include paths cover core\include for every
// ClCompile item, MainPage included).

#ifndef DOSBOX_HOST_INPUT_H
#define DOSBOX_HOST_INPUT_H

#ifdef __cplusplus
extern "C" {
#endif

/* Enqueue a key press/release.  kbd_key is a KBD_KEYS value
 * (include/keyboard.h); KBD_NONE (0) is ignored. */
void Host_InputKey(int kbd_key, int pressed);

/* Enqueue absolute mouse movement.  x/y are normalized to the guest
 * screen (0..1, as upstream sdlmain.cpp computes them from sdl.clip),
 * xrel/yrel are guest-pixel deltas.  Replayed as
 * Mouse_CursorMoved(xrel, yrel, x, y, false): absolute positioning,
 * no relative-motion emulation (no mouse capture in M2). */
void Host_InputMouseMove(float xrel, float yrel, float x, float y);

/* Enqueue a mouse button press/release.
 * button: 0=left, 1=right, 2=middle (upstream sdlmain.cpp mapping). */
void Host_InputMouseButton(int button, int pressed);

/* Enqueue wheel movement in notches, already signed for
 * Mouse_WheelMoved(): negative = wheel up, positive = wheel down
 * (upstream HandleMouseWheel(true, amount) -> Mouse_WheelMoved(-amount)). */
void Host_InputMouseWheel(int scroll);

/* Emulator thread only: replay all queued events into the core.
 * Called from GFX_Events() in host_stubs.cpp. */
void Host_DrainInput(void);

#ifdef __cplusplus
}
#endif

#endif /* DOSBOX_HOST_INPUT_H */
