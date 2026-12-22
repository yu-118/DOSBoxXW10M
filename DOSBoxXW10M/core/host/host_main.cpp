// host_main.cpp
//
// Replacement for the startup half of upstream src/gui/sdlmain.cpp
// main(): config-section setup, the hardware/OS init sequence, and
// entering DOSBOX_RunMachine(). Command-line parsing, config-file
// discovery, SDL window creation, menu construction and the
// restart/exit dance of upstream main() are not reproduced.
//
// This file is plain C++ with no WinRT dependency. The UWP frontend
// (MainPage, M2) calls Host_RunEmulator() on a background thread; it
// blocks until the machine exits and returns a process-style status.
// Working directory / LocalFolder setup is the frontend's job and must
// happen before the call, because core file I/O is plain fopen()-style
// relative paths.
//
// Init order below mirrors sdlmain.cpp main() (the block starting at
// DOSBOX_InitTickLoop()). Deliberately skipped, with reasons:
//   - VOODOO_Init / GLIDE_Init: voodoo.cpp/glide.cpp are linked only
//     because pci_bus.cpp/memory.cpp reference them; Glide would
//     LoadLibrary a desktop glide2x wrapper that cannot exist in UWP.
//   - NE2K_Init / PARALLEL_Init / PRINTER_Init / IPX_Init: their
//     implementation files are excluded and the config switches
//     (C_IPX/C_PRINTER/...) are off.
//   - DEBUG_Init: C_DEBUG is off.
//   - AllocCallback1/2, Reflect_Menu, MAPPER_StartUp UI parts: no menu
//     or mapper UI in M1 (host_menu.cpp auto-allocates items instead).
//
// Also reproduced here, from the same sdlmain.cpp: VM_PowerOn() and
// VM_Boot_DOSBox_Kernel(). The latter is called by src/ints/bios.cpp
// during BIOS boot; without it the DOS prompt is never reached (and
// the link fails). Menu reflection inside it is omitted.
//
// Defaults: with config_file == NULL no config file is read; property
// values are the defaults registered by the section setup functions
// (Prop_* constructors set value = default_value, include/setup.h).
// Default machine is therefore "svga_s3" (DOSBOX_SetupConfigSections
// in src/dosbox.cpp).
//
// patch33: the fresh_boot loop of upstream main() is reproduced
// below (reboot/guest-boot/DOS-kernel-reboot int signals), so the
// メイン>リセット系 menu items and BOOT actually reboot instead of
// ending the emulator thread.  Full process teardown/restart is
// NOT reproduced: instance restart goes through the UWP app
// restart (MainPage), like upstream relaunching its own process.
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

/* No SDL library is linked and the UWP entry point starts us, so
 * SDL_main must not rename main() (vs/sdl2/include/SDL_main.h).
 * Defined before any core header that may pull in SDL.h. */
#ifndef SDL_MAIN_HANDLED
#define SDL_MAIN_HANDLED 1
#endif

#include <cstdint>

#include "dosbox.h" /* pulls in config.h (= config-uwp.h) first */
#include "control.h"
#include "logging.h"
#include "mapper.h"
#include "menu.h"
#include "mem.h"
#include "programs.h"
#include "setup.h"
#include "dos_inc.h" /* dos_kernel_disabled declaration */
#include "bios.h"    /* BIOS_DEFAULT_HANDLER_LOCATION (patch33) */
#include "regs.h"    /* SegSet16/reg_esp (patch33 guest boot) */

#include <cstdlib>
extern "C" const char *Host_GetAutoexec(void); /* host_disk.h */
extern "C" const char *Host_GetSoundDevice(void); /* host_disk.h */
extern "C" const char *Host_GetDosvMode(void);    /* host_disk.h */
#include <ctime>
#include <string>
#include <vector>

/* Core entry points (defined in src/dosbox.cpp; declared locally in
 * upstream sdlmain.cpp the same way). */
void DOSBOX_RealInit();
void DOSBOX_InitTickLoop();
void DOSBOX_SetupConfigSections(void);
void Null_Init(Section *sec);

/* Hardware / OS init functions, all defined in core files.
 * Signatures verified against their definitions (no-arg forms;
 * the Section* declarations in dosbox.cpp are stale overloads). */
void RENDER_Init();
void CAPTURE_Init();
void IO_Init();
void HARDWARE_Init();
void CPU_PreInit();
void Init_AddressLimitAndGateMask();
void Init_MemoryAccessArray();
void Init_A20_Gate();
void Init_PS2_Port_92h();
void Init_RAM();
void Init_DMA();
void Init_PIC();
void TIMER_Init();
void PCIBUS_Init();
void PAGING_Init();
void CMOS_Init();
void ROMBIOS_Init();
void CALLBACK_Init();
void Init_VGABIOS();
void PROGRAMS_Init();
void PCSPEAKER_Init();
void TANDYSOUND_Init();
void MPU401_Init();
void MIXER_Init();
void MIDI_Init();
void CPU_Init();
void Weitek_Init();
#if C_FPU
void FPU_Init();
#endif
void VGA_Init();
void ISAPNP_Cfg_Init();
void FDC_Primary_Init();
void KEYBOARD_Init();
void SBLASTER_Init();
void JOYSTICK_Init();
void PS1SOUND_Init();
void DISNEY_Init();
void GUS_Init();
void IDE_Init();
void IMFC_Init();
void INNOVA_Init();
void WSS_Init();
void BIOS_Init();
void INT10_Init();
void SERIAL_Init();
void DONGLE_Init();
void DOS_Init();
void DRIVES_Init();
void DOS_KeyboardLayout_Init();
void MOUSE_Init();
void XMS_Init();
void EMS_Init();
void AUTOEXEC_Init();
void MSCDEX_Init();
void CDROM_Image_Init();
void Init_MemHandles();
void MSG_Init();

/* Host pieces. */
void Host_InitSdlBlock(void);
void AllocCallback1(void);
void AllocCallback2(void);

/* Globals defined by upstream sdlmain.cpp that core files extern.
 * Initial values match upstream (sdlmain.cpp:67,85,88,89,760). */
bool dos_kernel_disabled = true;   /* dos_inc.h; cleared by VM_Boot_DOSBox_Kernel */
bool guest_machine_power_on = false;
unsigned int maincp = 0;
bool tonoime = false, enableime = false; /* dosbox.cpp SetIME/RealInit; IME off in M1 */
bool usesystemcursor = false;            /* ints/mouse.cpp; touch host, no system cursor */

/* VM_Boot_DOSBox_Kernel callees (forward declarations as in
 * sdlmain.cpp:764-801; definitions are in core files). */
void SHELL_Run();
void DisableINT33();
void EMS_DoShutDown();
void XMS_DoShutDown();
void DOS_DoShutDown();
void GUS_DOS_Shutdown();
void SBLASTER_DOS_Shutdown();
void RemoveEMSPageFrame(void);
void RemoveUMBBlock();
void DOS_GetMemory_unmap();
void VFILE_Shutdown(void);
void PROGRAMS_Shutdown(void);
void DOS_UninstallMisc(void);
void SHELL_Init(void);
/* patch33 fresh_boot loop callees (definitions in core files;
 * MAPPER_* are host_stubs.cpp no-ops). */
void Add_VFiles(bool usecp);
void ShutDownMemHandles(Section *sec);
void CPU_Snap_Back_To_Real_Mode();
void CPU_Snap_Back_Forget();
void BIOS_Enter_Boot_Phase(void);
void INT10_Startup(Section *sec);
void CPU_OnReset(Section *sec);
void MAPPER_ReleaseAllKeys(void);
void MAPPER_LosingFocus(void);
extern bool keep_umb_on_boot;           /* ints/xms.cpp */
extern bool keep_private_area_on_boot;  /* dos/dos.cpp */
extern bool bootguest;                  /* dos/dos_programs.cpp */
/* Defined in host_link_stubs.cpp (upstream: gui/sdlmain.cpp). */
extern std::vector<unsigned char> boot_code_image;
extern unsigned int boot_code_image_load_to;
extern unsigned short boot_code_image_stack_ss;
extern unsigned short boot_code_image_stack_sp;
void SHELL_MessagesInit(void);
void CONFIGSHELL_Init(void);
void CONFIGSHELL_Run(void);
void DOS_InitClock();

/* Upstream sdlmain.cpp:8125. DispatchVMEvent (src/misc/setup.cpp)
 * runs the reset handlers each *_Init registered. */
bool VM_PowerOn() {
    if (!guest_machine_power_on) {
        guest_machine_power_on = true;
        DispatchVMEvent(VM_EVENT_POWERON);
        DispatchVMEvent(VM_EVENT_RESET);
        DispatchVMEvent(VM_EVENT_RESET_END);
    }
    return true;
}

/* Upstream sdlmain.cpp:8017, minus Reflect_Menu/mainMenu updates and
 * the PC-98 function-row update (default machine is svga_s3).
 * Called from src/ints/bios.cpp when BIOS boot hands over to the
 * DOSBox-X kernel; SHELL_Init changes the CPU instruction pointer. */
bool VM_Boot_DOSBox_Kernel() {
    if (!dos_kernel_disabled) {
        /* Returning from a guest OS / reboot path; not taken on the
         * first M1 boot, kept to match upstream. */
#if !defined(OSFREE)
        RemoveEMSPageFrame();
        RemoveUMBBlock();
#endif
        DisableINT33();
        DOS_GetMemory_unmap();
        VFILE_Shutdown();
        PROGRAMS_Shutdown();
        DOS_UninstallMisc();
        SBLASTER_DOS_Shutdown();
        GUS_DOS_Shutdown();
#if !defined(OSFREE)
        EMS_DoShutDown();
#endif
        XMS_DoShutDown();
        DOS_DoShutDown();
        DispatchVMEvent(VM_EVENT_DOS_SURPRISE_REBOOT);
        dos_kernel_disabled = true;
    }

    if (dos_kernel_disabled) {
        Init_MemHandles();
        DispatchVMEvent(VM_EVENT_DOS_BOOT);

        dos_kernel_disabled = false;
        void DOS_Startup(Section *sec);
        DOS_Startup(NULL);
        maincp = 0;

        void DRIVES_Startup(Section *s);
        DRIVES_Startup(NULL);

        DispatchVMEvent(VM_EVENT_DOS_INIT_KERNEL_READY);
        DOS_InitClock();

#if !defined(OSFREE)
        void DOS_KeyboardLayout_Startup(Section *sec);
        DOS_KeyboardLayout_Startup(NULL);
#endif
        void XMS_Startup(Section *sec);
        XMS_Startup(NULL);
#if !defined(OSFREE)
        void EMS_Startup(Section *sec);
        EMS_Startup(NULL);
#endif
        SHELL_MessagesInit();
        CONFIGSHELL_Init();
        CONFIGSHELL_Run();

        DispatchVMEvent(VM_EVENT_DOS_INIT_CONFIG_SYS_DONE);
        SHELL_Init(); /* changes CPU instruction pointer */
        DispatchVMEvent(VM_EVENT_DOS_INIT_SHELL_READY);

        void AUTOEXEC_Startup(Section *sec);
        AUTOEXEC_Startup(NULL);
        void MSCDEX_Startup(Section *sec);
        MSCDEX_Startup(NULL);
        void MOUSE_Startup(Section *sec);
        MOUSE_Startup(NULL);

        DispatchVMEvent(VM_EVENT_DOS_INIT_AUTOEXEC_BAT_DONE);
        DispatchVMEvent(VM_EVENT_DOS_INIT_AT_PROMPT);
        SHELL_Run();
    }
    return true;
}

namespace {

/* Replacement for SDL_SetupConfigSection() in sdlmain.cpp. Core code
 * reads [sdl] output (bios.cpp, int10_modes.cpp, shell.cpp) and
 * config-file parsing / ApplySetting may touch the rest, so register
 * the same property names and defaults as upstream, minus help text
 * and value lists. */
void Host_SetupSdlConfigSection() {
    Section_prop *sdl_sec = control->AddSection_prop("sdl", &Null_Init);
    const Property::Changeable::Value always =
        Property::Changeable::Always;
    const Property::Changeable::Value idle =
        Property::Changeable::WhenIdle;
    const Property::Changeable::Value start =
        Property::Changeable::OnlyAtStart;

    sdl_sec->Add_bool("fullscreen", always, false);
    sdl_sec->Add_bool("fulldouble", always, false);
    sdl_sec->Add_string("fullresolution", always, "desktop");
    sdl_sec->Add_string("windowresolution", always, "original");
    sdl_sec->Add_string("windowposition", always, "-");
    sdl_sec->Add_int("display", always, 0);
    sdl_sec->Add_string("output", always, "default");
    sdl_sec->Add_string("videodriver", start, "");
    sdl_sec->Add_int("transparency", idle, 0);
    sdl_sec->Add_bool("maximize", start, false);
    sdl_sec->Add_bool("autolock", idle, false);
    sdl_sec->Add_string("autolock_feedback", always, "beep");
    sdl_sec->Add_string("middle_unlock", always, "manual");
    sdl_sec->Add_string("clip_mouse_button", always, "right");
    sdl_sec->Add_string("clip_key_modifier", always, "shift");
    sdl_sec->Add_string("clip_paste_bios", idle, "default");
    sdl_sec->Add_int("clip_paste_speed", idle, 30);
    Prop_multival *sensitivity = sdl_sec->Add_multi("sensitivity", always, ",");
    sensitivity->SetValue("100"); /* upstream SDL_SetupConfigSection */
    sensitivity->GetSection()->Add_int("xsens", always, 100);
    sensitivity->GetSection()->Add_int("ysens", always, 100);
    sdl_sec->Add_bool("raw_mouse_input", start, false);
    sdl_sec->Add_bool("usesystemcursor", start, false);
    sdl_sec->Add_string("mouse_emulation", always, "locked");
    sdl_sec->Add_int("mouse_wheel_key", idle, -1);
    sdl_sec->Add_bool("keyboard_capture", always, false);
    sdl_sec->Add_bool("waitonerror", always, true);
    Prop_multival *priority = sdl_sec->Add_multi("priority", always, ",");
    priority->SetValue("higher,normal", true); /* upstream, init=true */
    priority->GetSection()->Add_string("active", always, "higher");
    priority->GetSection()->Add_string("inactive", always, "normal");
    sdl_sec->Add_path("mapperfile", always, "mapper-dosbox-x.map");
    sdl_sec->Add_path("mapperfile_sdl1", always, "");
    sdl_sec->Add_path("mapperfile_sdl2", always, "");
    sdl_sec->Add_bool("forcesquarecorner", start, true);
    sdl_sec->Add_string("usescancodes", start, "auto");
    sdl_sec->Add_bool("gamelink master", start, false);
    sdl_sec->Add_bool("gamelink snoop", start, false);
    sdl_sec->Add_int("gamelink load address", always, 0);
    sdl_sec->Add_int("overscan", always, 0);
    sdl_sec->Add_string("titlebar", always, "");
    sdl_sec->Add_bool("showbasic", always, true);
    sdl_sec->Add_bool("showdetails", always, false);
    sdl_sec->Add_bool("showmenu", always, true);
}

} /* namespace */

/* Run the emulator. config_file may be NULL (built-in defaults only).
 * extra_autoexec lines are appended to the [autoexec] section, e.g.
 * "mount c ." / "c:" from the frontend. Blocks until the machine
 * exits; call on a background thread. Not re-entrant: DOSBox-X core
 * state is global and a second call after exit is a reset path that
 * M1 does not support. */
int Host_RunEmulator(const char *config_file,
                     const std::vector<std::string> &extra_autoexec) {
    static bool already_ran = false;
    if (already_ran) {
        LOG_MSG("Host_RunEmulator: already ran once; reset unsupported");
        return 1;
    }
    already_ran = true;

    srand((unsigned int)time(NULL));
    Host_InitSdlBlock();

    /* CommandLine/Config must outlive the machine; leak them on
     * purpose rather than risking teardown order issues at exit. */
    static const char *const argv[] = {"dosbox-x"};
    CommandLine *com_line = new CommandLine(1, argv);
    Config *myconf = new Config(com_line);
    control = myconf;

    LOG::EarlyInit();

    Host_SetupSdlConfigSection();
    LOG::SetupConfigSection();
    DOSBOX_SetupConfigSections();

    if (config_file && config_file[0])
        control->ParseConfigFile(config_file);

    /* JIT now works (patch36, 2026-12-20): manifest declares
     * rescap codeGeneration and dynamic_alloc_common.h uses
     * VirtualAllocFromApp + VirtualProtectFromApp.  yu confirmed
     * dynamic_rec runs and is visibly faster, so core is no
     * longer forced to normal; conf/default (auto) applies. */

    /* patch27: sound device from the menu (LocalSettings, default
     * sb1.5 -- Windows 3.1's bundled drivers top out there; core
     * default is sb16).  Same override point as core=normal:
     * after config parsing, before SBLASTER_Init reads sbtype.
     * The BLASTER environment variable follows automatically
     * (sblaster.cpp DOS_Startup builds it from the card type,
     * T value included; none/gb emit nothing). */
    if (Section *sb = control->GetSection("sblaster")) {
        std::string line = std::string("sbtype=") + Host_GetSoundDevice();
        sb->HandleInputline(line);
    }

    /* patch49: DOS/V mode from the DOS menu (LocalSettings
     * "DosvMode"; empty = follow the conf file).  [dosv] dosv is
     * OnlyAtStart: DOSBOX_RealInit reads it once below and sets
     * dos.set_*dosv_enabled (VGA machines only; other machines
     * log a warning and DOS/V stays off), then JFONT_Init loads
     * the embedded DBCS font (int_dosv.cpp INCJFONT; the GDI
     * system-font path is DOSBOX_UWP-guarded since patch1 and
     * GetWindowsFont returns false, so glyphs come from the
     * internal JPNZN16X data).  Codepage follows automatically:
     * DOS_KeyboardLayout forces 932/949/936/950 for jp/ko/chs/
     * cht.  Changing the menu therefore needs an app restart;
     * VM/guest reset does not re-run DOSBOX_RealInit. */
    {
        const char *dosv = Host_GetDosvMode();
        Section *sec = (dosv && dosv[0])
            ? control->GetSection("dosv") : NULL;
        if (sec) {
            std::string line = std::string("dosv=") + dosv;
            sec->HandleInputline(line);
        }
    }

    for (const std::string &line : extra_autoexec)
        control->auto_bat_additional.push_back(line);

    /* M2 disk mount: MainPage scans LocalFolder\disks before
     * starting us and leaves mount/imgmount lines in
     * Host_SetAutoexec() (host_disk.h).  They run in the shell at
     * the DOS prompt, like upstream's auto_bat_additional mount
     * of the executable directory (sdlmain.cpp). */
    {
        const char *lines = Host_GetAutoexec();
        std::string all = lines ? lines : "";
        std::size_t pos = 0;
        while (pos < all.size()) {
            std::size_t eol = all.find('\n', pos);
            std::string line = all.substr(
                pos, eol == std::string::npos ? std::string::npos
                                              : eol - pos);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (!line.empty())
                control->auto_bat_additional.push_back(line);
            if (eol == std::string::npos) break;
            pos = eol + 1;
        }
    }

    LOG::Init(); /* upstream main(): after config parsing */

    AllocCallback1(); /* no-op in this host; kept for sequence parity */
    MAPPER_StartUp(); /* no-op */

    DOSBOX_InitTickLoop();
    DOSBOX_RealInit();

    RENDER_Init();
    CAPTURE_Init();
    IO_Init();
    HARDWARE_Init();
    CPU_PreInit();
    Init_AddressLimitAndGateMask();
    Init_MemoryAccessArray();
    Init_A20_Gate();
    Init_PS2_Port_92h();
    Init_RAM();
    Init_DMA();
    Init_PIC();
    TIMER_Init();
    PCIBUS_Init();
    PAGING_Init();
    CMOS_Init();
    ROMBIOS_Init();
    CALLBACK_Init();
    Init_VGABIOS();
    /* VOODOO_Init / GLIDE_Init skipped: see header comment. */
    PROGRAMS_Init();
    PCSPEAKER_Init();
    TANDYSOUND_Init();
    MPU401_Init();
    MIXER_Init();
    MIDI_Init(); /* host stub: no output device */
    CPU_Init();
    Weitek_Init();
#if C_FPU
    FPU_Init();
#endif
    VGA_Init();
    ISAPNP_Cfg_Init();
    FDC_Primary_Init();
    KEYBOARD_Init();
    SBLASTER_Init();
    JOYSTICK_Init();
    PS1SOUND_Init();
    DISNEY_Init();
    GUS_Init();
    IDE_Init();
    IMFC_Init(); /* returns immediately unless [imfc] imfc=true */
    INNOVA_Init();
    WSS_Init();
    BIOS_Init();
    INT10_Init();
    SERIAL_Init();
    DONGLE_Init();
    /* PARALLEL_Init / NE2K_Init skipped: excluded files. */

    MEM_A20_Enable(true);

    DOS_Init();
    DRIVES_Init();
#if !defined(OSFREE)
    DOS_KeyboardLayout_Init();
#endif
    MOUSE_Init(); /* after DOS_Init: uses DOS_GetMemory */
    XMS_Init();
#if !defined(OSFREE)
    EMS_Init();
#endif
    AUTOEXEC_Init();
    MSCDEX_Init();
    CDROM_Image_Init();
    Init_MemHandles();

    MAPPER_Init();    /* no-op */
    AllocCallback2(); /* no-op */
    MSG_Init();

    control->initialised = true;

    if (!VM_PowerOn()) {
        LOG_MSG("Host_RunEmulator: VM failed to power on");
        return 1;
    }

    /* BIOS boot eventually calls VM_Boot_DOSBox_Kernel() (bios.cpp),
     * which starts the DOS kernel and shell.
     *
     * patch33: fresh_boot loop, mirroring upstream main()
     * (gui/sdlmain.cpp:10293-10727) minus menu reflection, TTF,
     * Voodoo/Glide, custom-BIOS image loading and the debugger.
     * Exit/restart requests arrive as thrown ints: 0/1 kill switch,
     * 2 guest-OS boot (BOOT command), 3/9 machine reboot
     * (仮想マシンのリセット / guest OS reboot / JMP F000:FFF0),
     * 6/7 DOS kernel reboot (ゲスト・システムのリセット at a text
     * prompt), 8 custom BIOS boot.  Before patch33 these just ended
     * the emulator thread. */
    for (;;) {
        bool run_bios = false;
        bool reboot_dos = false;
        bool run_machine = false;
        bool reboot_machine = false;
        bool dos_kernel_shutdown = false;
        guest_msdos_mcb_chain = (uint16_t)(~0u);
        guest_msdos_dev_chain = (uint32_t)(~0u);

        try {
            DOSBOX_RunMachine();
        } catch (int x) {
            LOG_MSG("Host_RunEmulator: RunMachine signal %d", x);
            if (x == 2) {          /* BOOT: guest OS image loaded */
                run_machine = true;
                dos_kernel_shutdown = !dos_kernel_disabled;
            } else if (x == 3 || x == 9) { /* reboot the system */
                reboot_machine = true;
                dos_kernel_shutdown = !dos_kernel_disabled;
            } else if (x == 6 || x == 7) { /* reboot DOS kernel */
                reboot_dos = true;
                dos_kernel_shutdown = !dos_kernel_disabled;
            } else if (x == 8) {   /* boot into a BIOS image */
                run_bios = true;
                dos_kernel_shutdown = !dos_kernel_disabled;
            } else {               /* 0/1 kill switch */
                return x;
            }
        } catch (...) {
            /* Upstream rethrows; convert instead so an unknown
             * exception does not tear down the UWP process from a
             * background thread. */
            LOG_MSG("Host_RunEmulator: unknown exception from RunMachine");
            return -1;
        }

        if (dos_kernel_shutdown) {
            /* Upstream DOS-kernel shutdown block.  Skipped vs
             * upstream: codepage juggling around Add_VFiles (kept
             * minimal below), turbo unlock, Voodoo/Glide. */
            DispatchVMEvent(reboot_machine
                                ? VM_EVENT_DOS_EXIT_REBOOT_BEGIN
                                : VM_EVENT_DOS_EXIT_BEGIN);
#if !defined(OSFREE)
            RemoveEMSPageFrame();
            if (!keep_umb_on_boot) RemoveUMBBlock();
#endif
            DisableINT33();
            if (!keep_private_area_on_boot || reboot_machine)
                DOS_GetMemory_unmap();
            else if (DOS_PRIVATE_SEGMENT < 0xA000)
                DOS_GetMemory_unmap();
            if (!reboot_machine) {
                real_writed(0, 0x01 * 4,
                            (uint32_t)BIOS_DEFAULT_HANDLER_LOCATION);
                real_writed(0, 0x03 * 4,
                            (uint32_t)BIOS_DEFAULT_HANDLER_LOCATION);
            }
            VFILE_Shutdown();
            PROGRAMS_Shutdown();
            {
                unsigned int cpbak = dos.loaded_codepage;
                dos.loaded_codepage = maincp;
                Add_VFiles(false);
                dos.loaded_codepage = cpbak;
            }
            DOS_UninstallMisc();
            SBLASTER_DOS_Shutdown();
            GUS_DOS_Shutdown();
#if !defined(OSFREE)
            EMS_DoShutDown();
#endif
            XMS_DoShutDown();
            DOS_DoShutDown();
            ShutDownMemHandles(NULL);
            dos_kernel_disabled = true;
            DispatchVMEvent(reboot_machine
                                ? VM_EVENT_DOS_EXIT_REBOOT_KERNEL
                                : VM_EVENT_DOS_EXIT_KERNEL);
            CPU_Snap_Back_To_Real_Mode();
            CPU_Snap_Back_Forget();
        }

        if (run_machine) {
            /* BOOT command: DOS kernel is down, boot sector loaded. */
            bootguest = false;
            if (static_cast<Section_prop *>(
                    control->GetSection("dosbox"))
                    ->Get_bool("turn off a20 gate on boot"))
                MEM_A20_Enable(false);
            if (!boot_code_image.empty()) {
                MEM_BlockWrite(boot_code_image_load_to,
                               boot_code_image.data(),
                               boot_code_image.size());
                boot_code_image_load_to = 0;
                boot_code_image.clear();
            }
            DispatchVMEvent(VM_EVENT_GUEST_OS_BOOT);
            SegSet16(ss, boot_code_image_stack_ss);
            reg_esp = boot_code_image_stack_sp;
            LOG_MSG("Host_RunEmulator: booting guest OS");
            continue; /* fresh_boot */
        }

        if (run_bios) {
            /* Custom BIOS images are not supported by this frontend;
             * reset the CPU and let the built-in BIOS boot again
             * rather than ending the thread. */
            LOG_MSG("Host_RunEmulator: BIOS boot signal, resetting");
            boothax = BOOTHAX_NONE;
            guest_msdos_LoL = 0;
            guest_msdos_mcb_chain = 0;
            guest_msdos_dev_chain = 0;
            CPU_Snap_Back_To_Real_Mode();
            CPU_Snap_Back_Forget();
            MAPPER_ReleaseAllKeys();
            MAPPER_LosingFocus();
            CPU_OnReset(NULL);
            continue;
        } else if (reboot_machine) {
            LOG_MSG("Host_RunEmulator: rebooting the system");
            boothax = BOOTHAX_NONE;
            guest_msdos_LoL = 0;
            guest_msdos_mcb_chain = 0;
            guest_msdos_dev_chain = 0;
            CPU_Snap_Back_To_Real_Mode();
            CPU_Snap_Back_Forget();
            DispatchVMEvent(VM_EVENT_RESET);
            MAPPER_ReleaseAllKeys();
            MAPPER_LosingFocus();
            DispatchVMEvent(VM_EVENT_RESET_END);
            /* EGA/VGA modes need the VGA BIOS mapped back in. */
            if (IS_EGAVGA_ARCH) INT10_Startup(NULL);
            continue;
        } else if (reboot_dos) {
            LOG_MSG("Host_RunEmulator: rebooting DOS kernel");
            CPU_Snap_Back_To_Real_Mode();
            CPU_Snap_Back_Forget();
            BIOS_Enter_Boot_Phase();
            continue;
        }

        return 0; /* RunMachine returned without a signal */
    }
}

/* Plain-C entry for the UWP frontend: config_file is the
 * dosbox-x.conf path in LocalFolder (patch31), or NULL/empty for
 * built-in defaults.  core=normal and the menu sbtype still
 * override the file.  Same blocking/threading contract. */
extern "C" int Host_RunEmulator(const char *config_file) {
    return Host_RunEmulator(
        (config_file && config_file[0]) ? config_file : NULL,
        std::vector<std::string>());
}

#ifdef DOSBOX_HOST_STANDALONE_MAIN
/* Desktop test harness only; never defined in the UWP project (it
 * would collide with the UWP app entry point). */
int main(int argc, char *argv[]) {
    return Host_RunEmulator(argc > 1 ? argv[1] : NULL,
                            std::vector<std::string>());
}
#endif
