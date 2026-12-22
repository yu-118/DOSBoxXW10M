// host_input.cpp
//
// M2 input queue: see host_input.h for why this exists (core input
// entry points are not thread-safe; upstream calls them only from
// the emulator thread's event pump).
//
//  Copyright (C) 2002-2021  The DOSBox Team
//
//  This program is free software; you can redistribute it and/or modify
//  it under the terms of the GNU General Public License as published by
//  the Free Software Foundation; either version 2 of the License, or
//  (at your option) any later version.

#include "host_input.h"

#include <cstdint>
#include <deque>
#include <mutex>

#include "keyboard.h" /* KBD_KEYS, KEYBOARD_AddKey */
#include "mouse.h"    /* Mouse_CursorMoved/ButtonPressed/Released/WheelMoved */

/* Frontend cursor globals (defined in host_link_stubs.cpp).  File
 * scope: declarations inside the extern "C" drain function would
 * get C linkage and fail to link. */
extern bool user_cursor_locked;
extern int user_cursor_x, user_cursor_y;
extern int user_cursor_sw, user_cursor_sh;

namespace {

struct InputEvent {
    enum Type { Key, MouseMove, MouseButton, MouseWheel } type;
    int a;       /* Key: KBD_KEYS; MouseButton: button; MouseWheel: scroll */
    int pressed; /* Key / MouseButton */
    float xrel, yrel, x, y; /* MouseMove */
};

std::mutex queue_mutex;
std::deque<InputEvent> queue;

/* Bound the queue so a stalled emulator thread cannot grow it without
 * limit.  Mouse moves are the only events that can arrive faster than
 * the tick loop drains; dropping the oldest move is harmless because
 * every move carries absolute coordinates.  Keys/buttons are never
 * dropped preferentially: if the queue is full of them, the oldest
 * event goes (the emulator is wedged anyway in that case). */
const std::size_t kMaxQueued = 1024;

void Enqueue(const InputEvent &ev) {
    std::lock_guard<std::mutex> lock(queue_mutex);
    /* Coalesce mouse moves: PointerMoved arrives far faster than
     * the guest consumes PS/2 packets, and every move becomes a
     * 3-byte packet in the 8042 buffer.  When no mouse driver is
     * reading (e.g. DOS/Windows setup text phase) the buffer fills,
     * "Buffer full, dropping code" clears it, and keyboard input
     * dies with it (seen 2026-12-20).  Merge into the pending move:
     * relative deltas add up, absolute position is the latest. */
    if (ev.type == InputEvent::MouseMove && !queue.empty() &&
        queue.back().type == InputEvent::MouseMove) {
        queue.back().xrel += ev.xrel;
        queue.back().yrel += ev.yrel;
        queue.back().x = ev.x;
        queue.back().y = ev.y;
        return;
    }
    if (queue.size() >= kMaxQueued) {
        /* Prefer dropping the oldest mouse move. */
        for (std::deque<InputEvent>::iterator it = queue.begin();
             it != queue.end(); ++it) {
            if (it->type == InputEvent::MouseMove) {
                queue.erase(it);
                break;
            }
        }
        if (queue.size() >= kMaxQueued)
            queue.pop_front();
    }
    queue.push_back(ev);
}

} /* namespace */

extern "C" void Host_InputKey(int kbd_key, int pressed) {
    if (kbd_key <= KBD_NONE || kbd_key >= KBD_LAST)
        return;
    InputEvent ev = {};
    ev.type = InputEvent::Key;
    ev.a = kbd_key;
    ev.pressed = pressed;
    Enqueue(ev);
}

extern "C" void Host_InputMouseMove(float xrel, float yrel, float x,
                                    float y) {
    InputEvent ev = {};
    ev.type = InputEvent::MouseMove;
    ev.xrel = xrel;
    ev.yrel = yrel;
    ev.x = x;
    ev.y = y;
    Enqueue(ev);
}

extern "C" void Host_InputMouseButton(int button, int pressed) {
    InputEvent ev = {};
    ev.type = InputEvent::MouseButton;
    ev.a = button;
    ev.pressed = pressed;
    Enqueue(ev);
}

extern "C" void Host_InputMouseWheel(int scroll) {
    if (scroll == 0)
        return;
    InputEvent ev = {};
    ev.type = InputEvent::MouseWheel;
    ev.a = scroll;
    Enqueue(ev);
}

extern "C" void Host_DrainInput(void) {
    /* Swap the queue out under the lock, then replay without holding
     * it so the UI thread never blocks on core work. */
    std::deque<InputEvent> pending;
    {
        std::lock_guard<std::mutex> lock(queue_mutex);
        pending.swap(queue);
    }
    for (std::deque<InputEvent>::const_iterator it = pending.begin();
         it != pending.end(); ++it) {
        switch (it->type) {
        case InputEvent::Key:
            KEYBOARD_AddKey((KBD_KEYS)it->a, it->pressed != 0);
            break;
        case InputEvent::MouseMove: {
            /* The core only accumulates PS/2 relative motion when
             * user_cursor_locked, and otherwise forces the int33
             * position from user_cursor_x/y (frontend globals our
             * stubs left at 0,0).  That is why clicks worked but
             * movement did not in Windows 3.1 (2026-12-20).  Feed
             * both: locked for PS/2 relative packets, absolute
             * globals for int33. */
            user_cursor_locked = true;
            user_cursor_sw = 1000;
            user_cursor_sh = 1000;
            user_cursor_x = (int)(it->x * 999.0f);
            user_cursor_y = (int)(it->y * 999.0f);
            Mouse_CursorMoved(it->xrel, it->yrel, it->x, it->y, false);
            break;
        }
        case InputEvent::MouseButton:
            if (it->pressed)
                Mouse_ButtonPressed((uint8_t)it->a);
            else
                Mouse_ButtonReleased((uint8_t)it->a);
            break;
        case InputEvent::MouseWheel:
            Mouse_WheelMoved((int32_t)it->a);
            break;
        }
    }
}
