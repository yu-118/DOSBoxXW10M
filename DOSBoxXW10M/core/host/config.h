/*
 * config-uwp.h -- DOSBox-X UWP (Windows 10 Mobile) 向け config.h
 *
 * 元: dosbox-x-src/vs/config.h（上流 Visual Studio 用、2026.12.01 時点）
 * 使い方: UWPプロジェクトのインクルードパス先頭に置き、ファイル名を
 *         config.h として参照させる（include/dosbox.h が "config.h" を読む）。
 *         config_package.h は上流 vs/ のものをそのまま使う。
 *
 * 上流からの変更点:
 *  - WINVER / _WIN32_WINNT: 0x0501 -> 0x0A00（Windows 10 / UWP 前提）
 *  - 無効化（#undef）:
 *      C_SDL_NET      SDL_net 不使用（ネットワーク切断）
 *      HAVE_D3D9_H    Direct3D9 は UWP 不可
 *      C_DIRECT3D     同上（出力は自前フレームバッファ）
 *      C_D3DSHADERS   同上
 *      C_MT32         MT-32 は後回し（libs/mt32 除外）
 *      C_DEBUG        内蔵デバッガ除外（src/debug 除外）
 *      C_HEAVY_DEBUG  同上
 *      C_DIRECTLPT    パラレル直結は UWP 不可（parport 除外）
 *      C_DIRECTSERIAL シリアル直結は UWP 不可
 *      C_FREETYPE     TTF出力は使わない（output 除外）
 *      C_IPX          IPX ネットワーク切断
 *      C_LIBPNG       スクリーンショット切断
 *      C_SSHOT        同上
 *      C_LIBZ         zlib 不使用（参照は hardware.cpp / vga_draw.cpp の
 *                     キャプチャ系のみ。必要になれば vs/zlib を追加して有効化）
 *      C_MODEM        内蔵モデム切断
 *      C_PRINTER      プリンタ切断
 *      C_PCAP         ethernet passthrough 切断
 *      C_OPENGL       デスクトップOpenGLは UWP 不可（上流も ARM Windows では無効）
 *      C_GAMELINK     GameLink 出力切断
 *      C_XBRZ         xBRZ スケーラ切断
 *      C_SURFACE_POSTRENDER_ASPECT  surface 出力自体を使わない
 *      HAVE_DDRAW_H   DirectDraw は UWP 不可
 *  - SDL: C_SDL1 を無効化し C_SDL2 を有効化。
 *      理由: (1) 上流 SDL1 は大幅改変されたデスクトップ専用同梱版で
 *            UWP バックエンドが無い。(2) SDL2 には上流に UWP(WinRT)
 *            バックエンドがあり、vs/sdl2/include のヘッダも同梱されている。
 *            (3) コア側の SDL 参照は主に型と音声/ミューテックス/タイマ等の
 *            小さなAPI面で、M1では SDL ライブラリ自体はリンクせず、
 *            ホスト側シムで吸収する想定（HOST-INTERFACE.md 参照）。
 *            ただし一部のファイルは config.h より前に C_SDL2 を見るため、
 *            プロジェクトのプリプロセッサ定義でも C_SDL2=1 を指定すること
 *            （上流 vcxproj の SDL2 構成も同じ方式）。
 *  - 有効のまま:
 *      C_DYNREC       dynrec JIT（ARMv4 バックエンドあり）。
 *                     C_DYNAMIC_X86 は上流通り x86/x64 のみ、ARM では無効
 *      C_FPU          FPU エミュレーション（Win95 に必要）
 *      C_UNALIGNED_MEMORY  ARM でも有効のまま（上流 ARM ビルドと同じ。
 *                     問題が出たら要再検討）
 */

/*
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
 *  GNU Library General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License along
 *  with this program; if not, write to the Free Software Foundation, Inc.,
 *  51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
 */

/* UWP build marker: core files use this to guard desktop-only Win32 code. */
#ifndef DOSBOX_UWP
#define DOSBOX_UWP 1
#endif

/* DOSBox-X currently targets Windows XP or higher. */
/* TODO: Can we drop this to 0x500 for Windows 2000? */
/* TODO: What is the minimum appropriate WINVER for HX DOS extender? */
#ifndef WINVER
#define WINVER 0x0A00
#endif

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

/* Define if building universal (internal helper macro) */
#undef AC_APPLE_UNIVERSAL_BUILD

/* Compiling on BSD */
#undef BSD

/* Determines if the compilers supports always_inline attribute. */
#undef C_ATTRIBUTE_ALWAYS_INLINE

/* Determines if the compilers supports fastcall attribute. */
#undef C_ATTRIBUTE_FASTCALL

/* Indicate whether SDL_net is present */
#undef C_SDL_NET /* UWP: disabled, see header comment */

/* Define to 1 if you have the <d3d9.h> header file. */
#undef HAVE_D3D9_H /* UWP: disabled, see header comment */

/* Define to 1 if you want to add Direct3D output to the list of available outputs */
#undef C_DIRECT3D /* UWP: disabled, see header comment */

/* Define to 1 to use Direct3D shaders, requires d3d9.h and libd3dx9 */
#undef C_D3DSHADERS /* UWP: disabled, see header comment */

/* MT32 (munt) emulation */
#undef C_MT32 /* UWP: disabled, see header comment */

/* Define to 1 to enable internal debugger, requires libcurses */
#undef C_DEBUG /* UWP: disabled, see header comment */

/* Define to 1 if you want parallel passthrough support (Win32, Linux). */
#undef C_DIRECTLPT /* UWP: disabled, see header comment */

/* Define to 1 if you want serial passthrough support (Win32, Posix and OS/2).
   */
#undef C_DIRECTSERIAL /* UWP: disabled, see header comment */

#if defined (_M_AMD64)
/* The type of cpu this target has */
# define C_TARGETCPU X86_64
/* Define to 1 to use x86 dynamic cpu core */
# define C_DYNAMIC_X86 1
# define C_DYNREC 1
#elif defined (_M_ARM64) || defined (_M_ARM) /* Microsoft C++ amd64, arm32 and arm64 */
# undef C_TARGETCPU
# undef C_DYNAMIC_X86
# define C_DYNREC 1
#else
# define C_TARGETCPU X86
# define C_DYNAMIC_X86 1
# define C_DYNREC 1
#endif

/* Define to 1 to enable libfluidsynth MIDI synthesis */
#undef C_FLUIDSYNTH

/* Force SDL drawn menus */
#undef C_FORCE_MENU_SDLDRAW

/* Define to 1 to enable floating point emulation */
#define C_FPU 1

/* Define to 1 to use a x86/x64 assembly fpu core */
/* FIXME: VS2015 x86_64 will not allow inline asm! */
#ifdef _M_AMD64 /* Microsoft C++ amd64 */
//TODO
#elif defined(_M_ARM64) || defined (_M_ARM) /* Microsoft C++ arm32 and arm64 */
# undef C_FPU_X86
#else
# define C_FPU_X86 1
#endif

/* Define to 1 to enable freetype support */
#undef C_FREETYPE /* UWP: disabled, see header comment */

/* Determines if the compilers supports attributes for structures. */
#undef C_HAS_ATTRIBUTE

/* Determines if the compilers supports __builtin_expect for branch
   prediction. */
#undef C_HAS_BUILTIN_EXPECT

/* Define to 1 if you have the mprotect function */
#undef C_HAVE_MPROTECT

/* Define to 1 to enable heavy debugging, also have to enable C_DEBUG */
#undef C_HEAVY_DEBUG /* UWP: disabled, see header comment */

/* Define to 1 to enable IPX over Internet networking, requires SDL_net */
#undef C_IPX /* UWP: disabled, see header comment */

/* Define to 1 if you have libpng */
#undef C_LIBPNG /* UWP: disabled, see header comment */

/* Define to 1 if you have libz */
#undef C_LIBZ /* UWP: disabled, see header comment */

/* Define to 1 to enable internal modem support, requires SDL_net */
#undef C_MODEM /* UWP: disabled, see header comment */

/* Define to 1 to enable internal printer redirection support*/
#undef C_PRINTER /* UWP: disabled, see header comment */

/* Define to 1 to enable ethernet passthrough, requires libpcap */
#undef C_PCAP /* UWP: disabled, see header comment */

/* Define to 1 to enable userspace TCP/IP emulation, requires libslirp */
/* #undef C_SLIRP */

/* Set to 1 to enable SDL 1.x support */
#undef C_SDL1 /* UWP: SDL2 を使う（冒頭コメント参照） */

/* Set to 1 to enable SDL 2.x support */
#define C_SDL2 1 /* UWP: SDL2 ヘッダ + ホストシム（冒頭コメント参照） */

/* Define to 1 to use opengl display output support */
/* UWP: デスクトップOpenGLは使えないため常に無効（上流もARM Windowsでは無効） */
#undef C_OPENGL

/* UWP: GameLink 出力は使わない */
#undef C_GAMELINK

/* Set to 1 to enable XBRZ support */
#undef C_XBRZ /* UWP: disabled, see header comment */

/* Set to 1 to enable scaler friendly but CPU intensive aspect ratio correction options (post-scalers) for 'surface' output */
/* Please note that this option includes small part of xBRZ code and uses task group parallelism like xBRZ (batch size is hardcoded here) */
#undef C_SURFACE_POSTRENDER_ASPECT /* UWP: disabled, see header comment */
/* #define C_SURFACE_POSTRENDER_ASPECT_BATCH_SIZE 16 (UWP: surface出力不使用) */

/* Define to 1 if you have setpriority support */
#undef C_SET_PRIORITY

/* Define to 1 to enable screenshots, requires libpng */
#undef C_SSHOT /* UWP: disabled, see header comment */

/* Define to 1 to use a unaligned memory access */
#define C_UNALIGNED_MEMORY		1

/* define to 1 if you have XKBlib.h and X11 lib */
#undef C_X11_XKB

/* libm doesn't include powf */
#undef DB_HAVE_NO_POWF

/* struct dirent has d_type */
#undef DIRENT_HAS_D_TYPE

/* environ can be included */
#define ENVIRON_INCLUDED 1

/* environ can be linked */
#undef ENVIRON_LINKED

/* Define to 1 to use ALSA for MIDI */
#undef HAVE_ALSA

/* Define to 1 if you have the <ddraw.h> header file. */
/* UWP: DirectDraw は使えない */
#undef HAVE_DDRAW_H

/* Define to 1 if you have the <inttypes.h> header file. */
#undef HAVE_INTTYPES_H

/* Define to 1 if you have the `asound' library (-lasound). */
#undef HAVE_LIBASOUND

/* Define to 1 if you have the <memory.h> header file. */
#undef HAVE_MEMORY_H

/* Define to 1 if you have the <netinet/in.h> header file. */
#undef HAVE_NETINET_IN_H

/* Define to 1 if you have the <pwd.h> header file. */
#undef HAVE_PWD_H

/* Define to 1 if you have the <stdint.h> header file. */
#undef HAVE_STDINT_H

/* Define to 1 if you have the <stdlib.h> header file. */
#define HAVE_STDLIB_H		1

/* Define to 1 if you have the <strings.h> header file. */
#undef HAVE_STRINGS_H

/* Define to 1 if you have the <string.h> header file. */
#define HAVE_STRING_H		1

/* Define to 1 if you have the <sys/socket.h> header file. */
#undef HAVE_SYS_SOCKET_H

/* Define to 1 if you have the <sys/stat.h>	header file. */
#define HAVE_SYS_STAT_H		1

/* Define to 1 if you have the <sys/types.h> header file. */
#undef HAVE_SYS_TYPES_H

/* Define to 1 if you have the <unistd.h> header file. */
#undef HAVE_UNISTD_H

/* Compiling on GNU/Linux */
#undef LINUX

/* Compiling on Mac OS X */
#undef MACOSX

/* Compiling on OS/2 EMX */
#undef OS2

/* Define to the address where bug reports for this package should be sent. */

/* Define to the full name of this package. */

/* Define to the full name and version of this package. */

/* Define to the one symbol short name of this package. */

/* Define to the home page for this package. */

/* Define to the version of this package. */

/* The size of `int *', as computed by sizeof. */
#if defined (_M_AMD64) || defined (_M_ARM64) /* Microsoft C++ amd64 and arm64*/
# define SIZEOF_INT_P				8
#else
# define SIZEOF_INT_P				4
#endif

/* The size of `unsigned char', as computed by sizeof. */
#define SIZEOF_UNSIGNED_CHAR		1

/* The size of `unsigned int', as computed by sizeof. */
#define SIZEOF_UNSIGNED_INT		4

/* The size of `unsigned long', as computed by sizeof. */
#define SIZEOF_UNSIGNED_LONG		4

/* The size of `unsigned long long', as computed by sizeof. */
#define SIZEOF_UNSIGNED_LONG_LONG	8

/* The size of `unsigned short', as computed by sizeof. */
#define SIZEOF_UNSIGNED_SHORT	2

/* Define to 1 if you have the ANSI C header files. */
#undef STDC_HEADERS

/* Define to 1 if your <sys/time.h> declares `struct tm'. */
#undef TM_IN_SYS_TIME

/* Define WORDS_BIGENDIAN to 1 if your processor stores words with the most
   significant byte first (like Motorola and SPARC, unlike Intel). */
#if defined AC_APPLE_UNIVERSAL_BUILD
# if defined __BIG_ENDIAN__
#  define WORDS_BIGENDIAN 1
# endif
#else
# ifndef WORDS_BIGENDIAN
#  undef WORDS_BIGENDIAN
# endif
#endif

/* Define to empty if `const' does not conform to ANSI C. */
#undef const

#ifndef CONST
#define CONST const
#endif

/* Define to `__inline__' or `__inline' if that's what the C compiler
   calls it, or to nothing if 'inline' is not supported under any name.  */
#ifndef __cplusplus
#undef inline
#endif

/* Define to `unsigned int' if <sys/types.h> does not define. */
#undef size_t

#if C_ATTRIBUTE_ALWAYS_INLINE
#define INLINE inline __attribute__((always_inline))
#else
#define INLINE inline
#endif

#if C_ATTRIBUTE_FASTCALL
#define DB_FASTCALL __attribute__((fastcall))
#else
#define DB_FASTCALL
#endif

#if C_HAS_ATTRIBUTE
#define GCC_ATTRIBUTE(x) __attribute__ ((x))
#else
#define GCC_ATTRIBUTE(x) /* attribute not supported */
#endif

#if C_HAS_BUILTIN_EXPECT
#define GCC_UNLIKELY(x) __builtin_expect((x),0)
#define GCC_LIKELY(x) __builtin_expect((x),1)
#else
#define GCC_UNLIKELY(x) (x)
#define GCC_LIKELY(x) (x)
#endif


typedef         double     Real64;

#if SIZEOF_UNSIGNED_CHAR != 1
#  error "sizeof (unsigned char) != 1"
#else
  typedef unsigned char Bit8u;
  typedef   signed char Bit8s;
#endif

#if SIZEOF_UNSIGNED_SHORT != 2
#  error "sizeof (unsigned short) != 2"
#else
  typedef unsigned short Bit16u;
  typedef   signed short Bit16s;
#endif

#if SIZEOF_UNSIGNED_INT == 4
  typedef unsigned int Bit32u;
  typedef   signed int Bit32s;
#elif SIZEOF_UNSIGNED_LONG == 4
  typedef unsigned long Bit32u;
  typedef   signed long Bit32s;
#else
#  error "can't find sizeof(type) of 4 bytes!"
#endif

#if SIZEOF_UNSIGNED_LONG == 8
  typedef unsigned long Bit64u;
  typedef   signed long Bit64s;
#elif SIZEOF_UNSIGNED_LONG_LONG == 8
  typedef unsigned long long Bit64u;
  typedef   signed long long Bit64s;
#else
#  error "can't find data type of 8 bytes"
#endif

#if SIZEOF_INT_P == 4
  typedef Bit32u Bitu;
  typedef Bit32s Bits;
#else
  typedef Bit64u Bitu;
  typedef Bit64s Bits;
#endif

/* Fuck off MSVC I don't care if some C library functions aren't POSIX compliant --J.C. */
#if defined(WIN32)
# pragma warning(disable:4996)
#endif

/*
  Define HAS_CDIRECTLPT as 1 if C_DIRECTLPT is defined (as 1) *and* parallel
  pass-through is available on the current platform. It is only available on
  x86{_64} with Windows or BSD, and on Linux.
*/
#ifdef C_DIRECTLPT
#if (defined __i386__ || defined __x86_64__ || defined _M_IX86 || defined _M_X64) && \
    defined WIN32
#define HAS_CDIRECTLPT 1
#endif
#endif // C_DIRECTLPT
#ifndef HAS_CDIRECTLPT
#define HAS_CDIRECTLPT 0
#endif

/* Linux-side configure script will write/rewrite this file so both Windows and Linux builds carry the same information --J.C. */
#include "config_package.h"

/* UWP: declarations for desktop-only Win32 APIs used by the core.
 * Implementations are in host/host_win32_shim.cpp. */
#ifdef __cplusplus
#include "win32_desktop_shim.h"
#endif
