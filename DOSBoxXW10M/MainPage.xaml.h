#pragma once
#include "MainPage.g.h"
namespace DOSBoxXW10M {
    public ref class MainPage sealed {
    public:
        MainPage();
    private:
        Windows::UI::Xaml::DispatcherTimer^ timer_;
        Windows::UI::Xaml::Media::Imaging::WriteableBitmap^ bitmap_;
        int bmpW_ = 0, bmpH_ = 0;
        unsigned long long lastFrame_ = 0;
        bool started_ = false;
        /* M2 disk mount: last Host_DiskStatus generation shown. */
        int diskStatusGen_ = 0;
        Platform::String^ localPath_; /* LocalFolder path (UTF-16) */
        /* Last normalized mouse position (0..1) for relative deltas. */
        bool mouseSeen_ = false;
        float mouseX_ = 0, mouseY_ = 0;
        void OnLoaded(Platform::Object^ sender, Windows::UI::Xaml::RoutedEventArgs^ e);
        void OnTick(Platform::Object^ sender, Platform::Object^ e);
        /* M2 input: CoreWindow keys (focus-independent, as in
         * Tiny8086W10M) and pointer events on the page.  Both only
         * enqueue into host_input; the emulator thread drains. */
        void OnKeyDown(Windows::UI::Core::CoreWindow^ sender,
                       Windows::UI::Core::KeyEventArgs^ e);
        void OnKeyUp(Windows::UI::Core::CoreWindow^ sender,
                     Windows::UI::Core::KeyEventArgs^ e);
        void OnAcceleratorKey(
            Windows::UI::Core::CoreDispatcher^ sender,
            Windows::UI::Core::AcceleratorKeyEventArgs^ e);
        void OnPointerMoved(Platform::Object^ sender,
                            Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e);
        void OnPointerPressed(Platform::Object^ sender,
                              Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e);
        void OnPointerReleased(Platform::Object^ sender,
                               Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e);
        void OnPointerWheelChanged(Platform::Object^ sender,
                                   Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e);
        void OnPointerCanceled(Platform::Object^ sender,
                               Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e);
        bool PointerToGuest(Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e,
                            float* nx, float* ny);
        /* M2 disk mount: picker -> copy into LocalFolder\disks ->
         * Host_MountImage/Host_BootImage (host_disk.h). */
        void OnOpenImage(Platform::Object^ sender,
                         Windows::UI::Xaml::RoutedEventArgs^ e);
        void OnBootImage(Platform::Object^ sender,
                         Windows::UI::Xaml::RoutedEventArgs^ e);
        void OnOpenConfig(Platform::Object^ sender,
                          Windows::UI::Xaml::RoutedEventArgs^ e);
        /* patch34: configuration tool overlay.  Snapshot/edit
         * state lives in file-static structs in the .cpp (single
         * page instance); the panel controls are in XAML. */
        bool configOpen_ = false;
        int configSnapshotGen_ = -1;
        Platform::String^ configName_; /* selected conf file name */
        Windows::UI::Xaml::DispatcherTimer^ configTimer_ = nullptr;
        void OpenConfigTool();
        /* patch35: open at a section/search (CPU サイクルを編集). */
        Platform::String^ configPendingSection_;
        Platform::String^ configPendingSearch_;
        void OpenConfigToolAt(Platform::String^ section,
                              Platform::String^ search);
        void CloseConfigTool();
        void OnConfigTimer(Platform::Object^ sender,
                           Platform::Object^ e);
        /* patch44: section picker is a button list (yu request),
         * not a ComboBox. */
        Platform::String^ configSection_;
        void BuildConfigSections();
        void OnConfigSectionButton(
            Platform::Object^ sender,
            Windows::UI::Xaml::RoutedEventArgs^ e);
        void OnConfigSearchChanged(
            Platform::Object^ sender,
            Windows::UI::Xaml::Controls::TextChangedEventArgs^ e);
        void BuildConfigProps();
        void HarvestConfigEditors();
        void ApplyConfigEdits(bool saveAfter);
        void PickAndMount(bool boot, int drive = 0);
        /* patch42: image swapping / creation / drive info.
         * PickAndMountMultiple registers a swap chain on one
         * drive; PickAndReplace swaps the current floppy/CD
         * image (kind 0/1); the create/info overlays mirror the
         * upstream MakeDiskImage / ShowDriveNumber / ShowIDEInfo
         * dialogs.  Physical keys are suppressed while either
         * panel is open, like the config tool. */
        /* patch48: drive options.  Folder mount copies the
         * picked folder into LocalFolder\folders\ first (core
         * fopen cannot reach outside the container); write-back
         * copies it to the original folder via the
         * FutureAccessList token saved at pick time.  Per-drive
         * folder/image read-only toggles persist in LocalSettings
         * (DriveFro_X / DriveIro_X) and are pushed to the host
         * (mountfro/mountiro) at startup and on toggle. */
        bool driveFro_[26] = {};
        bool driveIro_[26] = {};
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^
            driveFroItems_[26] = {};
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^
            driveIroItems_[26] = {};
        Platform::String^ pendingExportName_;
        Windows::Storage::StorageFile^ pendingExportFile_ = nullptr;
        void PickAndMountFolder(int drive, int type);
        void WriteBackFolder(int drive);
        void PickAndSaveDriveImage(int drive);
        void ClearFolderMountSetting(int drive);
        /* patch50: user data folder (yu request: LocalState is
         * awkward to reach).  The core fopen()s host paths, so
         * it cannot work in a picked folder outside the
         * container; instead the picked folder is synced with
         * LocalFolder (newer file wins, deletions never sync):
         * import at startup before the emulator starts,
         * write-back from the menu / on exit / on suspend.
         * Scope: root *.conf/*.cfg/*.lng/*.map plus disks\
         * and c\ trees.  Token/name/path persist in
         * LocalSettings (DataFolderToken/Name/Path). */
        bool dataSyncBusy_ = false;
        bool restartSynced_ = false; /* patch50: sync-once guard */
        Windows::UI::Xaml::Controls::MenuFlyoutItem^ dataFolderNameItem_ = nullptr;
        /* patch51: 大容量イメージも同期（64MB超）toggle,
         * default OFF, LocalSettings DataFolderSyncLarge. */
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ dataFolderSyncLargeItem_ = nullptr;
        void PickDataFolder();
        void SyncDataFolderOut(bool thenExit);
        void ClearDataFolder();
        void UpdateDataFolderMenu();
        void PickAndMountMultiple(int drive);
        void PickAndReplace(int kind);
        void PickAndMountArchive(int drive);
        bool createOpen_ = false;
        bool infoOpen_ = false;
        int infoGen_ = -1;
        void OpenCreatePanel();
        void CloseCreatePanel();
        void OnCreateOk(Platform::Object^ sender,
                        Windows::UI::Xaml::RoutedEventArgs^ e);
        void OpenInfoPanel(Platform::String^ title, int kind,
                           int drive);
        void CloseInfoPanel();
        /* patch63: quick launch (メイン > クイック起動...).
         * Picker -> copy into the container (exe/com/bat into
         * LocalFolder\quick\<name>\, zip/7z/iso/img/... into
         * disks\) -> confirmation panel -> Host_QuickLaunch
         * (mode 1 = run/DIR/SETUP/boot, 0 = mount only).
         * quickKind_: 0 program, 1 archive, 2 CD, 3 image.
         * Physical keys suppressed while the panel is open,
         * like create/info. */
        bool quickOpen_ = false;
        int quickKind_ = 0;
        Platform::String^ quickPath_;
        Platform::String^ quickName_; /* patch64: re-texting */
        void PickQuickLaunch();
        void OpenQuickPanel(Platform::String^ path,
                            Platform::String^ name, int kind);
        void CloseQuickPanel();
        void OnQuickPrimary(Platform::Object^ sender,
                            Windows::UI::Xaml::RoutedEventArgs^ e);
        void OnQuickMountOnly(Platform::Object^ sender,
                              Windows::UI::Xaml::RoutedEventArgs^ e);
        /* patch32: upstream-style menu bar (code-generated). */
        bool paused_ = false;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ soundSb16Item_ = nullptr;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ soundSbPro2Item_ = nullptr;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ soundSb15Item_ = nullptr;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ soundNoneItem_ = nullptr;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ virtualKeyboardItem_ = nullptr;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ touchpadItem_ = nullptr;
        /* patch58: 拡張設定 フルスクリーン toggle; check =
         * ApplicationView.IsFullScreenMode (not persisted,
         * same as the existing video-menu fullscreen item). */
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ fullscreenItem_ = nullptr;
        void UpdateFullscreenMenuCheck();
        /* patch46/47: UI theme (yu request): 0=dark, 1=light,
         * 2=high contrast.  Persisted in LocalSettings "Theme"
         * ("dark"/"light"/"highcontrast"); the patch46
         * "LightTheme" ("1"/"0") key is still read as a fallback
         * and written back for downgrade compatibility.
         * ApplyTheme recolors every frontend surface (guest
         * screen untouched).  ThemeBrush roles are in the .cpp. */
        int theme_ = 0;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ themeDarkItem_ = nullptr;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ themeLightItem_ = nullptr;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ themeHighContrastItem_ = nullptr;
        void UpdateThemeMenuChecks();
        /* patch64: UI language (yu request): 0=Japanese
         * (default), 1=English.  Persisted in LocalSettings
         * "UiLanguage" ("ja"/"en"); switching rebuilds the
         * menu flyout and re-texts the XAML panels at once
         * (SetUiLanguage).  Labels are Japanese literals
         * mapped through the Tr() dictionary in the .cpp. */
        int uiLang_ = 0;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ langJaItem_ = nullptr;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ langEnItem_ = nullptr;
        void UpdateLanguageMenuChecks();
        void SetUiLanguage(int lang);
        void ApplyLanguageTexts();
        Windows::UI::Xaml::Media::SolidColorBrush^ ThemeBrush(int role);
        void ApplyTheme();
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ pauseItem_ = nullptr;
        /* patch35 CPU menu checks (core/cputype item lists are
         * file-static in the .cpp).  State comes from
         * Host_CpuState, polled in OnTick. */
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ turboItem_ = nullptr;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ autoCycleItem_ = nullptr;
        int cpuStateGen_ = -1;
        int cpuTick_ = 0;
        void UpdateCpuMenuChecks();
        /* patch39 video menu.  Config-backed checks come from
         * Host_VideoState (polled in OnTick, like CPU); the
         * frontend display state below is applied in
         * UpdateScreenRect (aspect/overscan/scaler/rotation),
         * PointerToGuest and the touchpad sensitivity, which
         * must all agree on the same display rect. */
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ aspectItem_ = nullptr;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ showMenuItem_ = nullptr;
        /* patch55: root-flyout メニューバーを表示 toggle;
         * check = [sdl] showmenu (see BuildMenuBar). */
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ rootShowMenuItem_ = nullptr;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ showDetailsItem_ = nullptr;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ fscalerItem_ = nullptr;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ doublescanItem_ = nullptr;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ modeswitchItem_ = nullptr;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ char9Item_ = nullptr;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ surfaceItem_ = nullptr;
        int videoStateGen_ = -1;
        bool aspectOn_ = false;      /* [render] aspect */
        double aspectRatio_ = 0;     /* 0 = 4:3, -1 = original */
        int overscan_ = 0;           /* [sdl] overscan (DIP border) */
        Platform::String^ scalerType_; /* [render] scaler type */
        bool scalerForced_ = false;  /* [render] scaler force */
        bool scalerApplied_ = false; /* picked this session */
        int rotation_ = 0;           /* 0/90/180/270, LocalSettings */
        bool showMenu_ = true;       /* [sdl] showmenu */
        bool showMenuApplied_ = true; /* last applied to MenuBarGrid */
        /* patch53: deadline (GetTickCount64) for the transient
         * "how to reveal the menu bar" hint overlay shown right
         * after hiding; 0 = hint not showing.  Hidden in OnTick. */
        unsigned long long menuHintUntilTick_ = 0;
        void HideMenuBarWithHint();
        bool showDetails_ = false;   /* [sdl] showdetails */
        long long cpuCycleMax_ = 0;  /* for showdetails status */
        unsigned long long fpsFrameBase_ = 0;
        unsigned long long fpsTickBase_ = 0;
        double dispW_ = 0, dispH_ = 0; /* last display rect size */
        void UpdateVideoMenuChecks();
        void UpdateScreenRect();
        /* patch41 DOS menu checks from Host_DosState (polled in
         * OnTick like CPU/video; ver/lfn/ems item lists are
         * file-static in the .cpp). */
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ dosMouseItem_ = nullptr;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ dosMouseYItem_ = nullptr;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ dosHddRateItem_ = nullptr;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ dosFloppyRateItem_ = nullptr;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ dosA20Item_ = nullptr;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ dosQuickRebootItem_ = nullptr;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ dosSyncTimeItem_ = nullptr;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ dosShellCmdItem_ = nullptr;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ dosWinAutorunItem_ = nullptr;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ dosWinTranspathItem_ = nullptr;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ dosWinWaitItem_ = nullptr;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ dosWinQuietItem_ = nullptr;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ dosXmsItem_ = nullptr;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ dosUmbItem_ = nullptr;
        int dosStateGen_ = -1;
        void UpdateDosMenuChecks();
        /* patch54 sound/clipboard menu checks from
         * Host_SoundClipState (polled in OnTick like CPU/
         * video/DOS).  mbutton/hostkey item lists are
         * file-static in the .cpp.  quickEdit_/clipMbutton_/
         * hostKey_ mirror the state for pointer/key handling
         * (quick-edit selection drag, arrow-key selection,
         * host-key F5/F6). */
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ muteItem_ = nullptr;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ swapStereoItem_ = nullptr;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ quickEditItem_ = nullptr;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ clipDeviceItem_ = nullptr;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ clipDosApiItem_ = nullptr;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ clipBiosPasteItem_ = nullptr;
        int soundClipStateGen_ = -1;
        bool quickEdit_ = false;
        int clipMbutton_ = 3; /* 2=middle 3=right 4=arrows */
        int hostKey_ = 0;     /* 0=mapper 1=Ctrl+Alt 2=Ctrl+Shift
                                 3=Alt+Shift */
        void UpdateSoundClipMenuChecks();
        /* patch54 UWP clipboard mirror: the core talks to the
         * Win32 clipboard, served from the host_disk cache;
         * this side mirrors cache <-> UWP clipboard.
         * clipCacheGen_ is the last generation pushed to the
         * UWP clipboard; clipUwpText_ is the last text seen
         * from either side, so our own SetContent does not
         * echo back into the cache. */
        int clipCacheGen_ = -1;
        Platform::String^ clipUwpText_;
        void SyncClipboardToUwp();
        void SyncClipboardFromUwp(bool thenPaste);
        bool HandleClipKeys(int vk);
        void OnClipboardContentChanged(Platform::Object^ sender,
                                       Platform::Object^ e);
        /* patch54 quick-edit selection drag (physical mouse on
         * the guest area; coordinates are guest pixels).
         * clipSelectId_ is the pointer running the selection,
         * 0 = none. */
        unsigned int clipSelectId_ = 0;
        int clipSelectX_ = 0, clipSelectY_ = 0;
        void BuildMenuBar();
        /* patch54fix: BuildMenuBar split per top menu (C1061);
         * MenuSub/MenuSep/MenuItem/MenuToggle are the former
         * BuildMenuBar lambdas as member helpers. */
        Windows::Foundation::Collections::IVector<
            Windows::UI::Xaml::Controls::MenuFlyoutItemBase^>^
        MenuSub(Windows::Foundation::Collections::IVector<
            Windows::UI::Xaml::Controls::MenuFlyoutItemBase^>^ parent,
                const wchar_t* text);
        void MenuSep(Windows::Foundation::Collections::IVector<
            Windows::UI::Xaml::Controls::MenuFlyoutItemBase^>^ parent);
        Windows::UI::Xaml::Controls::MenuFlyoutItem^
        MenuItem(Windows::Foundation::Collections::IVector<
            Windows::UI::Xaml::Controls::MenuFlyoutItemBase^>^ parent,
                 const wchar_t* text, const wchar_t* action);
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^
        MenuToggle(Windows::Foundation::Collections::IVector<
            Windows::UI::Xaml::Controls::MenuFlyoutItemBase^>^ parent,
                   const wchar_t* text, const wchar_t* action);
        void BuildMenuMain(Windows::Foundation::Collections::IVector<
            Windows::UI::Xaml::Controls::MenuFlyoutItemBase^>^ rootItems);
        void BuildMenuCpu(Windows::Foundation::Collections::IVector<
            Windows::UI::Xaml::Controls::MenuFlyoutItemBase^>^ rootItems);
        void BuildMenuVideo(Windows::Foundation::Collections::IVector<
            Windows::UI::Xaml::Controls::MenuFlyoutItemBase^>^ rootItems);
        void BuildMenuSound(Windows::Foundation::Collections::IVector<
            Windows::UI::Xaml::Controls::MenuFlyoutItemBase^>^ rootItems);
        void BuildMenuDos(Windows::Foundation::Collections::IVector<
            Windows::UI::Xaml::Controls::MenuFlyoutItemBase^>^ rootItems);
        void BuildMenuDrive(Windows::Foundation::Collections::IVector<
            Windows::UI::Xaml::Controls::MenuFlyoutItemBase^>^ rootItems);
        void BuildMenuDriveAM(Windows::Foundation::Collections::IVector<
            Windows::UI::Xaml::Controls::MenuFlyoutItemBase^>^ top);
        void BuildMenuDriveNZ(Windows::Foundation::Collections::IVector<
            Windows::UI::Xaml::Controls::MenuFlyoutItemBase^>^ top);
        void BuildMenuCapture(Windows::Foundation::Collections::IVector<
            Windows::UI::Xaml::Controls::MenuFlyoutItemBase^>^ rootItems);
        void BuildMenuDebug(Windows::Foundation::Collections::IVector<
            Windows::UI::Xaml::Controls::MenuFlyoutItemBase^>^ rootItems);
        void BuildMenuHelp(Windows::Foundation::Collections::IVector<
            Windows::UI::Xaml::Controls::MenuFlyoutItemBase^>^ rootItems);
        void BuildMenuExt(Windows::Foundation::Collections::IVector<
            Windows::UI::Xaml::Controls::MenuFlyoutItemBase^>^ rootItems);
        /* patch52: while [sdl] showmenu is off, a pointer press
         * in the top 24 DIP of the guest area reveals the bar
         * (touch has no hover, so PointerMoved alone is not
         * enough).  Returns true when the press was consumed
         * by the reveal and must not reach the guest. */
        bool RevealMenuBarForPointer(
            Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e);
        void OnMenuAction(Platform::Object^ sender,
                          Windows::UI::Xaml::RoutedEventArgs^ e);
        /* patch54fix2: OnMenuAction dispatch chain split
         * into three parts (C1061); each returns true when
         * it handled the action.  Tried in original order. */
        bool OnMenuActionPart1(
            Platform::String^ action, Platform::Object^ sender,
            Windows::UI::Xaml::RoutedEventArgs^ e);
        bool OnMenuActionPart2(
            Platform::String^ action, Platform::Object^ sender,
            Windows::UI::Xaml::RoutedEventArgs^ e);
        bool OnMenuActionPart3(
            Platform::String^ action, Platform::Object^ sender,
            Windows::UI::Xaml::RoutedEventArgs^ e);
        void SendSpecialKey(Platform::String^ name);
        /* patch33: instance/config restart (app restart). */
        void RestartApp();
        void PickConfigAndRestart();
        void SaveScreenshot();
        /* patch71 remaining grey menu items */
        void HandleGrey71(Platform::String^ action);
        void PickLanguageFile71();
        void PickSaveFile71();
        void SaveScreenshotRaw71();
        void ToggleAvi71();
        void AviFrame71();
        bool capKeyboard71_ = false;
        bool mouseCapture71_ = false;
        bool mouseAutolock71_ = false;
        int wheelKey71_ = 0;
        bool wheelGuest71_ = false;
        bool pauseInts71_ = false;
        bool wav71_ = false, midi71_ = false, netLog71_ = false;
        void* aviFile71_ = nullptr;
        int aviW71_ = 0, aviH71_ = 0, aviFrames71_ = 0;
        unsigned long long aviLast71_ = 0;
        /* patch27: sound device selection (sbtype value:
         * sb16/sbpro2/sb1.5/none), persisted in LocalSettings,
         * applied on next launch via Host_SetSoundDevice. */
        Platform::String^ soundDevice_;
        /* patch49: DOS/V mode ([dosv] dosv value:
         * off/jp/ko/chs/cht), persisted in LocalSettings
         * "DosvMode", applied on next app launch via
         * Host_SetDosvMode.  nullptr = menu never touched,
         * follow the conf file.  Menu checks sync from
         * Host_DosState (configured value). */
        Platform::String^ dosvMode_;
        void OnSoundDevice(Platform::Object^ sender,
                           Windows::UI::Xaml::RoutedEventArgs^ e);
        void UpdateSoundMenuChecks();
        /* patch28: virtual keyboard + touchpad mode (NEO touch
         * input).  Both persist in LocalSettings ("1"/"0"). */
        bool virtualKeyboard_ = false;
        bool touchpadMode_ = false;
        bool stickyShift_ = false, stickyCtrl_ = false, stickyAlt_ = false;
        Windows::UI::Xaml::Controls::Button^ shiftKeyButton_ = nullptr;
        Windows::UI::Xaml::Controls::Button^ ctrlKeyButton_ = nullptr;
        Windows::UI::Xaml::Controls::Button^ altKeyButton_ = nullptr;
        void BuildVirtualKeyboard();
        void ApplyVirtualKeyboardVisibility();
        void UpdateStickyVisuals();
        void ReleaseStickyKeys();
        void OnVirtualKeyboardToggle(Platform::Object^ sender,
                                     Windows::UI::Xaml::RoutedEventArgs^ e);
        void OnTouchpadToggle(Platform::Object^ sender,
                              Windows::UI::Xaml::RoutedEventArgs^ e);
        /* patch29: floating keyboard panel (move/resize/persist).
         * Rect is in KeyboardCanvas coordinates (DIP). */
        double kbX_ = 0, kbY_ = 0, kbW_ = 0, kbH_ = 0;
        bool kbPlaced_ = false;     /* rect valid (saved or default) */
        bool kbHasSavedRect_ = false;
        bool kbCanvasSized_ = false; /* first layout done */
        int kbDragMode_ = 0;        /* 0 none, 1 move, 2 resize */
        unsigned int kbPointerId_ = 0;
        double kbDragStartX_ = 0, kbDragStartY_ = 0;
        double kbDragRectX_ = 0, kbDragRectY_ = 0;
        double kbDragRectW_ = 0, kbDragRectH_ = 0;
        void PlaceKeyboardPanel(bool fitInside);
        void SaveKeyboardRect();
        /* patch59: docking (yu request).  0=float, 1=bottom,
         * 2=top, 3=left, 4=right for each panel; dock size is
         * the height (top/bottom) or width (left/right) in DIP.
         * Docked panels reserve space via GuestArea Margin, so
         * UpdateScreenRect / PointerToGuest / touchpad
         * sensitivity follow automatically.  Floating rects
         * above are untouched while docked.  Persisted as
         * VirtualKeyboardDock[/Size], TouchpadDock[/Size]. */
        int kbDock_ = 0;
        int padDock_ = 0;
        double kbDockSize_ = 300;
        double padDockSize_ = 280;
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^
            kbDockItems_[5] = {};
        Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^
            padDockItems_[5] = {};
        void ApplyDockLayout();
        void SetDock(bool keyboard, int dock);
        void SaveDockSettings();
        void UpdateDockMenuChecks();
        bool IsPortraitLayout();
        void OnKeyboardCanvasSizeChanged(
            Platform::Object^ sender,
            Windows::UI::Xaml::SizeChangedEventArgs^ e);
        void OnKeyboardDragPressed(
            Platform::Object^ sender,
            Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e);
        void OnKeyboardDragMoved(
            Platform::Object^ sender,
            Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e);
        void OnKeyboardDragReleased(
            Platform::Object^ sender,
            Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e);
        /* Touchpad gesture state (single pointer). */
        Windows::UI::Xaml::DispatcherTimer^ touchpadTimer_ = nullptr;
        bool tpDown_ = false, tpMoved_ = false, tpLongFired_ = false;
        bool tpDragButtonDown_ = false, tpPassthroughButton_ = false;
        unsigned int tpPointerId_ = 0;
        double tpStartX_ = 0, tpStartY_ = 0, tpLastX_ = 0, tpLastY_ = 0;
        unsigned long long tpDownTick_ = 0, tpLastTapTick_ = 0;
        double tpLastTapX_ = 0, tpLastTapY_ = 0;
        void OnTouchpadLongPress(Platform::Object^ sender,
                                 Platform::Object^ e);
        /* patch38: floating touchpad panel (move/resize/persist,
         * same scheme as the keyboard panel; rect is in
         * KeyboardCanvas coordinates, DIP).  Gestures run on
         * TouchpadSurface only. */
        double padX_ = 0, padY_ = 0, padW_ = 0, padH_ = 0;
        bool padPlaced_ = false;
        bool padHasSavedRect_ = false;
        int padDragMode_ = 0;       /* 0 none, 1 move, 2 resize */
        unsigned int padPointerId_ = 0;
        double padDragStartX_ = 0, padDragStartY_ = 0;
        double padDragRectX_ = 0, padDragRectY_ = 0;
        double padDragRectW_ = 0, padDragRectH_ = 0;
        void PlaceTouchpadPanel(bool fitInside);
        void SaveTouchpadRect();
        void ApplyTouchpadVisibility();
        void CancelTouchpadGesture();
        void OnTouchpadDragPressed(
            Platform::Object^ sender,
            Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e);
        void OnTouchpadDragMoved(
            Platform::Object^ sender,
            Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e);
        void OnTouchpadDragReleased(
            Platform::Object^ sender,
            Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e);
        void OnTouchpadSurfacePressed(
            Platform::Object^ sender,
            Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e);
        void OnTouchpadSurfaceMoved(
            Platform::Object^ sender,
            Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e);
        void OnTouchpadSurfaceReleased(
            Platform::Object^ sender,
            Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e);
        void OnTouchpadSurfaceCanceled(
            Platform::Object^ sender,
            Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e);
    };
}
