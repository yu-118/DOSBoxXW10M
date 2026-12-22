/*
 * host_render.h -- DOSBox-X UWP (Windows 10 Mobile) ホスト側公開API
 *
 * host_render.cpp（上流 src/gui/render.cpp の置き換え）が保持する
 * フレームバッファを、UWP側（WriteableBitmap への提示など）から
 * 読むための宣言。コア側のヘッダには存在しない、ホスト内部の取り決め。
 *
 *  Copyright (C) 2002-2021  The DOSBox Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License along
 *  with this program; if not, write to the Free Software Foundation, Inc.,
 *  51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
 */

#ifndef HOST_RENDER_H
#define HOST_RENDER_H

#include <cstdint>

/*
 * フレームバッファ形式: BGRA8888（メモリ上 B,G,R,A の順、A は常に 0xFF）。
 * uint32_t 値としては 0xAARRGGBB。pitch はバイト単位（= 幅 * 4）。
 *
 * スレッド規約:
 *  - 書き込みはエミュレーションスレッド（RENDER_* 経由）のみ。
 *  - 読み出し側（UIスレッド）は Host_LockFramebuffer() 〜
 *    Host_UnlockFramebuffer() の間で Host_GetFramebuffer() を呼び、
 *    必要な分をコピーしてから解放すること。ロック外で得たポインタは
 *    モード変更（RENDER_SetSize）で無効になり得るため保持しないこと。
 *  - frame_counter は RENDER_EndUpdate(abort=false) ごとに +1 される。
 *    前回値との比較で「新しいフレームがあるか」を判定できる。
 *  - Host_SetFrameReadyCallback() のコールバックはエミュレーション
 *    スレッドから（ロック無しで）呼ばれる。UIスレッドへの再描画要求を
 *    キューするだけに留めること。
 */
void Host_LockFramebuffer(void);
void Host_UnlockFramebuffer(void);

/* ロック保持中に呼ぶこと。各 out 引数は nullptr 可。
 * 未初期化時は nullptr を返し、幅・高さ・pitch は 0。 */
const uint32_t *Host_GetFramebuffer(int *width, int *height,
                                    int *pitch_bytes,
                                    uint64_t *frame_counter);

void Host_SetFrameReadyCallback(void (*callback)(void *), void *userdata);

#endif /* HOST_RENDER_H */
