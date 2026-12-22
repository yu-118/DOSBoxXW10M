#include "pch.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h> /* WideCharToMultiByte (CP_ACP path conversion) */
#include "MainPage.xaml.h"
#include <thread>
#include <cstring>
#include <string>
#include <vector>
#include <algorithm>
#include <map>
#include <functional>
#include <cstdlib>  /* wcstod (patch29 keyboard rect) */
#include <cstdio>   /* sscanf (patch39 video state) */
#include <cwchar>   /* swprintf */
#include <ppltasks.h> /* concurrency::create_task (picker/LocalFolder) */
#include <collection.h> /* Platform::Collections::Vector (patch48 save picker) */
#include <robuffer.h>
#include <wrl.h>
#include "host_render.h"
#include "host_input.h" /* Host_InputKey/Mouse* (M2) */
#include "host_disk.h"  /* Host_MountImage/BootImage (M2 disk mount) */
#include "keyboard.h"   /* KBD_KEYS (core\include, via props) */

using namespace DOSBoxXW10M;
using namespace Windows::UI::Xaml;
using namespace Windows::UI::Xaml::Media::Imaging;
using namespace Windows::Storage::Streams;
using namespace Windows::UI::Core;
using namespace Windows::System;
using namespace Windows::Storage;
using namespace Windows::Storage::Pickers;
using namespace concurrency;
using Microsoft::WRL::ComPtr;

extern "C" int Host_RunEmulator(const char *config_file);

/* Diagnostics to the VS debug output.  patch12 had none on the
 * picker/copy/autoexec path, so the 2026-12-20 mount failure
 * (IMGMAKE.IMG) left nothing to look at.  Filter: "host_disk:". */
static std::string ToAnsi(Platform::String^ s); /* defined below */
static Platform::String^ FromAnsi(const char* s); /* patch35 fwd */

/* patch50 fwd (defined before OnLoaded).
 * patch51: DataSyncResult also counts large files skipped by
 * the 64MB sync exclusion (yu: syncing big HDD images wastes
 * capacity on both sides). */
struct DataSyncResult {
    int copied = 0;
    int skippedLarge = 0;
};
static Platform::String^ DataFolderSetting(const wchar_t* key);
static bool DataSyncLargeEnabled();
static concurrency::task<DataSyncResult> SyncDataTree(
    Windows::Storage::StorageFolder^ src,
    Windows::Storage::StorageFolder^ dst, bool root,
    bool runtimeImport, bool syncLarge);

static void UiLog(Platform::String^ msg) {
    OutputDebugStringW((L"host_disk: [ui] " + msg + L"\n")->Data());
}


/* ---- patch64: UI language (yu request: English UI too) ----
 * Menu/panel/status labels are Japanese literals in the code
 * (upstream ja_JP.lng :MENU: labels plus UWP additions).  Tr()
 * maps a Japanese label to English when the UI language is
 * English; Japanese mode and untranslated labels fall back to
 * the literal itself, so existing behavior is unchanged.
 * English texts for upstream menu items come from
 * contrib/translations/en/en_US.lng (same :MENU: keys as the
 * Japanese labels); UWP additions and status/panel texts are
 * translated here.  The dictionary is split into four tables
 * so no single initializer/function gets huge (C1061).
 * Language choice: 拡張設定 -> UI言語, persisted in
 * LocalSettings "UiLanguage" ("ja"/"en", default Japanese),
 * applied immediately by rebuilding the menu flyout and
 * re-texting the XAML panels (ApplyLanguageTexts).  Core-side
 * texts (config-tool property help, info-panel contents,
 * host_disk status) follow the core language and are not
 * translated here. */
namespace {
bool g_uiEnglish = false;
struct UiText { const wchar_t* ja; const wchar_t* en; };
const UiText kUiText1[] = {
    { L"言語ファイル: ", L"Language file: " },
    { L"セーブファイル: ", L"Save file: " },
    { L"キーボードキャプチャ ON", L"Keyboard capture ON" },
    { L"キーボードキャプチャ OFF", L"Keyboard capture OFF" },
    { L"マウスキャプチャ ON（相対移動）", L"Mouse capture ON (relative)" },
    { L"マウスキャプチャ OFF", L"Mouse capture OFF" },
    { L"マウス自動ロック ON", L"Mouse autolock ON" },
    { L"マウス自動ロック OFF", L"Mouse autolock OFF" },
    { L"ホイール変換を設定", L"Wheel conversion set" },
    { L"ホイールはゲストに直接送信", L"Wheel sent directly to guest" },
    { L"ホイール変換を適用", L"Wheel conversion applied" },
    { L"常に手前を切替", L"Always on top toggled" },
    { L"常に手前はこの環境では使えません", L"Always on top unavailable here" },
    { L"一時停止中（割込みは有効）", L"Paused (interrupts enabled)" },
    { L"ウィンドウを中央に配置", L"Window centered" },
    { L"ウィンドウ位置は変更できません", L"Window position cannot be changed" },
    { L"プリンタ未接続（印刷はスクリーンショットで代用）", L"No printer (screenshot saved instead)" },
    { L"WAV 保存中: capture.wav", L"Recording WAV: capture.wav" },
    { L"WAV 保存終了: capture.wav", L"WAV saved: capture.wav" },
    { L"WAV 保存失敗", L"WAV recording failed" },
    { L"MIDI 保存中: capture.mid", L"Recording MIDI: capture.mid" },
    { L"MIDI 保存終了: capture.mid", L"MIDI saved: capture.mid" },
    { L"MIDI 保存失敗", L"MIDI recording failed" },
    { L"ネットワーク記録 ON（ログへ）", L"Network logging ON (to log)" },
    { L"ネットワーク記録 OFF", L"Network logging OFF" },
    { L"ログ", L"Log" },
    { L"保存: dosbox-x.log", L"Saved: dosbox-x.log" },
    { L"ログ保存失敗", L"Log save failed" },
    { L"ログ消去", L"Log cleared" },
    { L"コードの概要", L"Code overview" },
    { L"状態の情報", L"State info" },
    { L"情報", L"Info" },
    { L"動画保存終了", L"Video recording stopped" },
    { L"動画保存中: ", L"Recording video: " },
    { L"デバッグログ有効（ログ表示で確認）", L"Debug log enabled (see log view)" },
    { L"未実装", L"Not implemented" },
    { L"  [アイドル時に反映]", L"  [applies when idle]" },
    { L"  [要再起動]", L"  [restart required]" },
    { L" (UWPではキャプチャ除外は効きません)", L" (capture exclusion has no effect on UWP)" },
    { L" (UWP動的コード禁止で落ちる可能性あり)", L" (may crash: dynamic code is restricted on UWP)" },
    { L" (アスペクト比に合わせる がOFF)", L" (fit to aspect ratio is OFF)" },
    { L" (リセット/再起動で反映)", L" (applies on reset/restart)" },
    { L" (整数スケーリング)", L" (integer scaling)" },
    { L" [要アプリ再起動] DOS→DOS/Vモード→今すぐ再起動して反映", L" [app restart required] DOS > DOS/V mode > Restart now to apply" },
    { L" [要再起動] 設定を保存して再起動してください", L" [restart required] save the setting and restart" },
    { L" イメージ", L" image(s)" },
    { L" セクション", L" section(s)" },
    { L" ファイル", L" file(s)" },
    { L" ファイル（64MB超）", L" file(s) (over 64MB)" },
    { L" ファイル）", L" file(s))" },
    { L" 件)", L" item(s))" },
    { L"(追加コンテンツ)", L"(additional content)" },
    { L"200-ライン スキャンライン効果有効", L"Allow 200-line scanline effect" },
    { L"286 (プリフェッチ有)", L"286 with prefetch" },
    { L"286 12MHz (～1510 サイクル)", L"286 12MHz (~1510 cycles)" },
    { L"286 25MHz (～3300 サイクル)", L"286 25MHz (~3300 cycles)" },
    { L"286 8MHz (～750 サイクル)", L"286 8MHz (~750 cycles)" },
    { L"386 (プリフェッチ有)", L"386 with prefetch" },
    { L"386DX 25MHz (～4595 サイクル)", L"386DX 25MHz (~4595 cycles)" },
    { L"386DX 33MHz (～6075 サイクル)", L"386DX 33MHz (~6075 cycles)" },
    { L"3dfxエミュレーション", L"3dfx emulation" },
    { L"486 (プリフェッチ有)", L"486 with prefetch" },
    { L"486 (旧(プリフェッチ有))", L"486 (old) with prefetch" },
    { L"486 (旧)", L"486 (old)" },
    { L"486DX 33MHz (～12010 サイクル)", L"486DX 33MHz (~12010 cycles)" },
    { L"486DX2 66MHz (～23880 サイクル)", L"486DX2 66MHz (~23880 cycles)" },
    { L"486DX4 100MHz (～33445 サイクル)", L"486DX4 100MHz (~33445 cycles)" },
    { L"486DX5 133MHz (～47810 サイクル)", L"486DX5 133MHz (~47810 cycles)" },
    { L"5MHz GDC クロック", L"5MHz GDC clock" },
    { L"80186 (プリフェッチ有)", L"80186 with prefetch" },
    { L"8086 (プリフェッチ有)", L"8086 with prefetch" },
    { L"8088 XT 4.77MHz (～240 サイクル)", L"8088 XT 4.77MHz (~240 cycles)" },
    { L"9ピクセル 幅広フォントを許可", L"Allow 9-pixel wide fonts" },
    { L"A20ゲート有効", L"Enable A20 gate" },
    { L"AMD Athlon 600MHz (~306000 サイクル)", L"AMD Athlon 600MHz (~306000 cycles)" },
    { L"AMD K6 200MHz (～130000 サイクル)", L"AMD K6 200MHz (~130000 cycles)" },
    { L"AMD K6-2 300MHz (～193000 サイクル)", L"AMD K6-2 300MHz (~193000 cycles)" },
    { L"APM電源ボタン", L"APM power button" },
    { L"AdvMAME / HQ / 2xSaI 等", L"AdvMAME / HQ / 2xSaI etc." },
    { L"Alt+Tabを送信", L"Send Alt+Tab" },
    { L"BOOT要求: ", L"Boot requested: " },
    { L"CD ドライブを入替", L"Swap CD drive" },
    { L"CDイメージ", L"CD image" },
    { L"CDイメージの入替...", L"Change current CD image..." },
    { L"CD入替要求: ", L"CD swap requested: " },
    { L"CJK: DBCS/SBCS モードを切替", L"CJK: Switch between DBCS/SBCS modes" },
    { L"CJK: 拡張漢字セットを有効にする", L"CJK: Enable extended Chinese character set" },
    { L"CJK: 日本語半角カナ文字を使用", L"CJK: Allow half-width Japanese Katakana" },
    { L"CJK: 罫線文字を自動検出", L"CJK: Auto-detect box-drawing characters" },
    { L"CPU コア", L"CPU core" },
    { L"CPU スピード調整", L"Emulate CPU speed" },
    { L"CPU タイプ", L"CPU type" },
    { L"Ctrl+Alt+Delを送信", L"Send Ctrl+Alt+Del" },
    { L"Ctrl+Breakを送信", L"Send Ctrl+Break" },
    { L"Ctrl+Escを送信", L"Send Ctrl+Esc" },
    { L"Ctrl+PgUp/PgDn キーに変換", L"Convert to Ctrl+PgUp/PgDn keys" },
    { L"Ctrl+W/Z キーに変換", L"Convert to Ctrl+W/Z keys" },
    { L"Ctrl+カーソル上下に変換", L"Convert to Ctrl+up/down arrows" },
    { L"Ctrl+カーソル左右に変換", L"Convert to Ctrl+left/right arrows" },
    { L"D:（使えなければ空きドライブ）にCDマウントし、", L"Mounts the CD on D: (or a free drive if unavailable), and " },
    { L"DOS のアプリケーション用clipboard APIの使用を許可", L"Enable DOS clipboard API for applications" },
    { L"DOS のクリップボードアクセスを許可", L"Enable DOS clipboard device access" },
    { L"DOS コマンド", L"DOS commands" },
    { L"DOS テキスト画面を印刷", L"Print DOS text screen" },
    { L"DOS バージョン戻り値", L"Reported DOS version" },
    { L"DOS/Vモード (UWP追加)", L"DOS/V mode (UWP addition)" },
    { L"DOS/Vモード: ", L"DOS/V mode: " },
    { L"DOSBox-X Wiki ガイド", L"DOSBox-X Wiki guide" },
    { L"DOSBox-X について", L"About DOSBox-X" },
    { L"DOSBox-X の紹介", L"Introduction" },
    { L"DOSBox-X インスタンスを再起動", L"Restart DOSBox-X instance" },
    { L"DOSBox-X サポート", L"DOSBox-X support" },
    { L"DOSBox-X デバッガの起動", L"Start DOSBox-X Debugger" },
    { L"DOSBox-X ホームページ", L"DOSBox-X homepage" },
    { L"DOSBox-Xを終了する", L"Quit from DOSBox-X" },
    { L"DOSのバージョンに応じて自動設定", L"Auto per reported DOS version" },
    { L"DOSプロンプトで使ってください（ゲストOS実行中・", L"Use at the DOS prompt (refused while a guest OS or " },
    { L"DOS画面上のテキストをすべてコピー", L"Copy all text on the DOS screen" },
    { L"Direct3D ピクセルシェーダの選択...", L"Select Direct3D pixel shader..." },
    { L"EGC有効", L"Enable EGC" },
    { L"EMM386 エミュレーション", L"EMM386 emulation" },
    { L"EMS エミュレーション:有効", L"Enable EMS emulation" },
    { L"EMS エミュレーション:無効", L"Disable EMS emulation" },
    { L"EMS ボード エミュレーション", L"EMS board emulation" },
    { L"EMS切替中...", L"Switching EMS..." },
    { L"FATフォーマットする", L"Format with FAT" },
    { L"FM (OPL) 出力を保存", L"Record FM (OPL) output" },
    { L"FPS と RT スピードをタイトルバーに表示", L"Show FPS and RT speed in title bar" },
    { L"GDCのグラフィック分割領域を4つに拡張", L"Allow 4 display partitions in graphics layer" },
    { L"GRCG有効", L"Enable GRCG" },
    { L"Glide をパススルー", L"Glide passthrough" },
    { L"IDE ディスク・CD の状態", L"IDE disk/CD status" },
    { L"IDE ディスク・CD の状態を表示", L"Show IDE disk or CD status" },
    { L"INT 21h コールを記録", L"Log INT 21h calls" },
    { L"INT 2Fh コールをフック", L"Hook INT 2Fh calls" },
    { L"JITテスト: core=", L"JIT test: core=" },
    { L"LocalFolder\\disks に作成します（既存ファイルは上書きしません）。フォーマットなしの場合はゲストで FDISK / FORMAT してください。", L"Created in LocalFolder\\disks (existing files are not overwritten). Without formatting, run FDISK / FORMAT in the guest." },
    { L"Logo キーを送信", L"Send logo key" },
    { L"MIDI 出力を保存", L"Record MIDI output" },
    { L"MIDI/OPLデバイス設定", L"MIDI/OPL device configuration" },
    { L"MIDI/OPLデバイス設定の表示", L"Show MIDI/OPL device configuration" },
    { L"Mapper \"特殊キーを送信\": Alt+Tab", L"Mapper \"Send special key\": Alt+Tab" },
    { L"Mapper \"特殊キーを送信\": Ctrl+Alt+Del", L"Mapper \"Send special key\": Ctrl+Alt+Del" },
    { L"Mapper \"特殊キーを送信\": Ctrl+Break", L"Mapper \"Send special key\": Ctrl+Break" },
    { L"Mapper \"特殊キーを送信\": Ctrl+Esc", L"Mapper \"Send special key\": Ctrl+Esc" },
    { L"Mapper \"特殊キーを送信\": Logo キー", L"Mapper \"Send special key\": Logo key" },
    { L"Mapper \"特殊キーを送信\": Menu キー", L"Mapper \"Send special key\": Menu key" },
    { L"Menu キーを送信", L"Send menu key" },
    { L"NMI 割り込みを発生", L"Generate NMI interrupt" },
    { L"OpenGL(GLSL)シェーダの選択...", L"Select OpenGL (GLSL) shader..." },
    { L"PC-98 オプション", L"PC-98 options" },
    { L"Pentium 100MHz (～60000 サイクル)", L"Pentium 100MHz (~60000 cycles)" },
    { L"Pentium 120MHz (～74000 サイクル)", L"Pentium 120MHz (~74000 cycles)" },
    { L"Pentium 133MHz (～80000 サイクル)", L"Pentium 133MHz (~80000 cycles)" },
    { L"Pentium 166MHz MMX (～97240 サイクル)", L"Pentium 166MHz MMX (~97240 cycles)" },
    { L"Pentium 60MHz (～31545 サイクル)", L"Pentium 60MHz (~31545 cycles)" },
    { L"Pentium 66MHz (～35620 サイクル)", L"Pentium 66MHz (~35620 cycles)" },
    { L"Pentium 75MHz (～43500 サイクル)", L"Pentium 75MHz (~43500 cycles)" },
    { L"Pentium 90MHz (～52000 サイクル)", L"Pentium 90MHz (~52000 cycles)" },
    { L"Pentium III 866MHz EB (~407000 サイクル)", L"Pentium III 866MHz EB (~407000 cycles)" },
    { L"PgUp/PgDn キーに変換", L"Convert to PgUp/PgDn keys" },
    { L"SETUP/INSTALLがあれば実行、なければDIR表示します。", L"runs SETUP/INSTALL if present, otherwise shows DIR." },
    { L"Sound Blaster設定", L"Sound Blaster configuration" },
    { L"Sound Blaster設定の表示", L"Show Sound Blaster configuration" },
    { L"TTF ワードプロセッサー: FastEdit", L"TTF word processor: FastEdit" },
    { L"TTF ワードプロセッサー: WordPerfect", L"TTF word processor: WordPerfect" },
    { L"TTF ワードプロセッサー: WordStar", L"TTF word processor: WordStar" },
    { L"TTF ワードプロセッサー: XyWrite", L"TTF word processor: XyWrite" },
    { L"TTF ワードプロセッサー: なし", L"TTF word processor: None" },
    { L"TTFでカーソル点滅を表示", L"Display TTF blinking cursor" },
    { L"TTFオプション", L"TTF options" },
    { L"TTFカラースキームをリセット", L"Reset TTF color scheme" },
    { L"TTFフォントサイズ: 拡大", L"Increase TTF font size" },
    { L"TTFフォントサイズ: 縮小", L"Decrease TTF font size" },
    { L"TrueTypeフォント", L"TrueType font" },
    { L"TrueTypeフォント(TTF/OTF)の選択...", L"Select TrueType font (TTF/OTF)..." },
};
const UiText kUiText2[] = {
    { L"UI言語", L"UI language" },
    { L"UMB サポート", L"UMB support" },
    { L"UMB: 有効 (リセット/再起動で反映)", L"UMB: enabled (applies on reset/restart)" },
    { L"UMB: 無効 (リセット/再起動で反映)", L"UMB: disabled (applies on reset/restart)" },
    { L"USキーボードレイアウトを使用", L"Use US keyboard layout" },
    { L"VGAのみ (vgaonly)", L"VGA only (vgaonly)" },
    { L"Windows のホスト上で実行する", L"Launch to run on the Windows host" },
    { L"XMS エミュレーション", L"XMS emulation" },
    { L"XMS: 有効 (リセット/再起動で反映)", L"XMS: enabled (applies on reset/restart)" },
    { L"XMS: 無効 (リセット/再起動で反映)", L"XMS: disabled (applies on reset/restart)" },
    { L"Y軸反転", L"Y-axis Reverse" },
    { L"raw スクリーンショット", L"Take raw screenshot" },
    { L"、confは次回起動から反映）", L", conf applies from next launch)" },
    { L"、大容量のため除外 ", L", skipped as too large: " },
    { L"このWindowsでは自動再起動不可（手動で再起動して）", L"Automatic restart is not available on this Windows (restart manually)" },
    { L"すべてのドライブを再スキャン", L"Rescan all drives" },
    { L"そのドライブへ移動して手動でどうぞ。", L"switch to that drive and run it manually." },
    { L"その他 (設定ツール)...", L"Other (configuration tool)..." },
    { L"なし", L"None" },
    { L"なし (フィット)", L"None (fit)" },
    { L"アスペクト比", L"Aspect ratio" },
    { L"アスペクト比: ", L"Aspect ratio: " },
    { L"アスペクト比に合わせる", L"Fit to aspect ratio" },
    { L"アナログ256色表示", L"Enable analog 256-color display" },
    { L"アナログディスプレイ", L"Enable analog display" },
    { L"イメージからBOOT", L"Boot from image" },
    { L"イメージを開く", L"Open image" },
    { L"イメージ作成要求: ", L"Image creation requested: " },
    { L"イメージ保存要求: ", L"Save image requested: " },
    { L"ウィンドウサイズを初期化", L"Window size reset" },
    { L"ウィンドウサイズ初期化", L"Reset window size" },
    { L"ウィンドウサイズ変更不可 (全画面/携帯)", L"Cannot resize window (fullscreen/phone)" },
    { L"ウィンドウ位置を中央にする", L"Center window position" },
    { L"エラー時にコンソールを停止", L"Console wait on error" },
    { L"オフ", L"Off" },
    { L"オプション: イメージを読み取り専用でマウント", L"Option: mount image read-only" },
    { L"オプション: フォルダを読み取り専用でマウント", L"Option: mount folder read-only" },
    { L"オプションをコマンドとして設定", L"Config options as commands" },
    { L"オート", L"Auto" },
    { L"オート (テスト・JITで落ちる可能性)", L"Auto (test; may crash with JIT)" },
    { L"オーバースキャン", L"Overscan" },
    { L"カスタムコードページ", L"Custom code page" },
    { L"カーソルキーにより (Home=開始, End=終了)", L"By cursor keys (Home=start, End=end)" },
    { L"カーソル上下に変換", L"Convert to up/down arrows" },
    { L"カーソル左右に変換", L"Convert to left/right arrows" },
    { L"キャプチャ", L"Capture" },
    { L"キャプチャのフォーマット", L"Capture format" },
    { L"キャンセル", L"Cancel" },
    { L"キーボード/国 (UWP追加)", L"Keyboard/country (UWP addition)" },
    { L"キーボード: ", L"Keyboard: " },
    { L"キーボードレイアウト", L"Keyboard layout" },
    { L"キーボード配置", L"Keyboard placement" },
    { L"キーボード（ドラッグでサイズ変更）", L"Keyboard (drag to resize)" },
    { L"キーボード（ドラッグで移動）", L"Keyboard (drag to move)" },
    { L"クイック編集: 選択時コピーとテキスト貼付け", L"Quick edit: copy on select and paste text" },
    { L"クイック起動", L"Quick launch program" },
    { L"クイック起動...", L"Quick launch program..." },
    { L"クイック起動要求: ", L"Quick launch requested: " },
    { L"クリップボードからの貼り付け", L"Pasting from the clipboard" },
    { L"クリップボードからの貼り付けを停止", L"Stop clipboard pasting" },
    { L"クリップボードの貼り付けにBIOS ファンクションを使用", L"Use BIOS function for clipboard pasting" },
    { L"クリップボード共有設定", L"Shared clipboard functions" },
    { L"グラフィックス・レイヤーの消去", L"Clear graphics layer" },
    { L"ゲストOS実行中はCD入替のみ行います。", L"While a guest OS is running, only the CD is swapped." },
    { L"ゲストOS実行中は拒否されます。", L"Refused while a guest OS is running." },
    { L"ゲストをリセット中...", L"Resetting guest..." },
    { L"ゲストシステムにも適用", L"Enable for guest systems also" },
    { L"ゲスト・システムのリセット", L"Reboot guest system" },
    { L"コピーするため、データファイルが別に必要なソフトは", L"copied, so software needing separate data files " },
    { L"コピー中... ", L"Copying... " },
    { L"コピー失敗（使用中のイメージ？）", L"Copy failed (image in use?)" },
    { L"コピー失敗（使用中のファイル？）", L"Copy failed (file in use?)" },
    { L"コードの概要を表示する", L"Show code overview" },
    { L"サイクル:増", L"Increment cycles" },
    { L"サイクル:減", L"Decrement cycles" },
    { L"サイクルを編集", L"Edit cycles" },
    { L"サイクル増加", L"Cycles increased" },
    { L"サイクル減少", L"Cycles decreased" },
    { L"サイズ", L"Size" },
    { L"サイズ変更 ◢", L"Resize ◢" },
    { L"サウンド", L"Sound" },
    { L"サウンドデバイス", L"Sound device" },
    { L"サウンドデバイス: ", L"Sound device: " },
    { L"システムクロック5MHz系", L"5MHz/10MHz PIT master clock" },
    { L"システムクロック8MHz系", L"4MHz/8MHz PIT master clock" },
    { L"スクリーン: 132 カラム x 25 行", L"Screen: 132 columns x 25 lines" },
    { L"スクリーン: 132 カラム x 43 行", L"Screen: 132 columns x 43 lines" },
    { L"スクリーン: 132 カラム x 50 行", L"Screen: 132 columns x 50 lines" },
    { L"スクリーン: 132 カラム x 60 行", L"Screen: 132 columns x 60 lines" },
    { L"スクリーン: 80 カラム x 25 行", L"Screen: 80 columns x 25 lines" },
    { L"スクリーン: 80 カラム x 43 行", L"Screen: 80 columns x 43 lines" },
    { L"スクリーン: 80 カラム x 50 行", L"Screen: 80 columns x 50 lines" },
    { L"スクリーン: 80 カラム x 60 行", L"Screen: 80 columns x 60 lines" },
    { L"スクリーンを消去", L"Clear the screen" },
    { L"スクリーンショット", L"Take screenshot" },
    { L"スクリーンショット保存失敗", L"Failed to save screenshot" },
    { L"スクリーンショット失敗（画面なし）", L"Screenshot failed (no screen)" },
    { L"スケーラ", L"Scaler" },
    { L"スケーラ: ", L"Scaler: " },
    { L"スケーラ強制使用", L"Force scaler" },
    { L"スケーラ強制使用: OFF", L"Force scaler: OFF" },
    { L"スケーラ強制使用: ON (整数倍率の上限なし)", L"Force scaler: ON (no integer-scale cap)" },
    { L"スピード:増", L"Speed up" },
    { L"スピード:減", L"Slow down" },
    { L"スピードロックの切替", L"Turbo (fast-forward): burst mode" },
    { L"スロットに保存した状態を削除", L"Remove state in slot" },
    { L"セット比率", L"Set ratio" },
    { L"セーブスロットではなくセーブファイルを使用", L"Use save file instead of save slot" },
    { L"セーブスロットを選択", L"Select save slot" },
    { L"セーブファイルの一覧...", L"Browse save file..." },
    { L"タイトルバーのテキストを設定する...", L"Set title bar text..." },
    { L"タッチパッド", L"Touchpad" },
    { L"タッチパッド: ", L"Touchpad: " },
    { L"タッチパッド: パネル内ドラッグ=移動 タップ=左 長押し=右 ボタン=押しっぱなし", L"Touchpad: drag in panel=move, tap=left, long-press=right, buttons=hold" },
    { L"タッチパッド配置", L"Touchpad placement" },
    { L"タッチパッド（ドラッグでサイズ変更）", L"Touchpad (drag to resize)" },
    { L"タッチパッド（ドラッグで移動）", L"Touchpad (drag to move)" },
    { L"ターボ (Fast Forward)", L"Turbo (fast-forward)" },
    { L"ダイナミックコア (dynamic_rec・テスト)", L"Dynamic core (dynamic_rec, test)" },
    { L"ダイナミックコア (dynamic_x86・テスト)", L"Dynamic core (dynamic_x86, test)" },
    { L"ダブルスキャン", L"Doublescan" },
    { L"ダブル・バッファ (全画面表示)", L"Double buffering (fullscreen)" },
    { L"ダーク", L"Dark" },
    { L"ダークテーマ", L"Dark theme" },
    { L"テキストを右から左に表示", L"Display text from right to left" },
    { L"テキスト・モード", L"Text-mode" },
    { L"テキスト・レイヤーの消去", L"Clear text layer" },
    { L"テーマ", L"Theme" },
    { L"ディスク/CDイメージをマウント", L"Mount a disk or CD image file" },
    { L"ディスクの入替", L"Swap disk" },
    { L"ディスクイメージ", L"Disk image" },
    { L"ディスクイメージからブート", L"Boot from disk image" },
    { L"ディスクイメージに保存", L"Save to disk image" },
    { L"ディスク転送速度を制限する", L"Limit disk transfer speed" },
    { L"ディスプレイ情報を更新する", L"Refresh display status" },
    { L"デバッガオプション: Watchを実行", L"Debugger option: Run watch" },
    { L"デバッガオプション: デバッガを実行", L"Debugger option: Run debugger" },
    { L"デバッガオプション: 通常実行", L"Debugger option: Run normal" },
    { L"デバッグ", L"Debug" },
    { L"デバッグ用ライン表示 (CRTCステータス読取り)", L"Retrace poll debug line" },
};
const UiText kUiText3[] = {
    { L"デバッグ用ライン表示 (CRTCレジスタ書込み)", L"Page flip debug line" },
    { L"データフォルダ", L"Data folder" },
    { L"データフォルダへ同期してから再起動...", L"Syncing to data folder, then restarting..." },
    { L"データフォルダへ同期中...", L"Syncing to data folder..." },
    { L"データフォルダを指定...", L"Select data folder..." },
    { L"データフォルダ取り込み: 大容量のため除外 ", L"Data folder import: skipped as too large: " },
    { L"データフォルダ同期中... ", L"Syncing data folder... " },
    { L"データフォルダ同期失敗（アクセス不可）", L"Data folder sync failed (inaccessible)" },
    { L"データフォルダ同期完了: ", L"Data folder sync complete: " },
    { L"データフォルダ指定: ", L"Data folder set: " },
    { L"データフォルダ指定を解除（ファイルは残ります）", L"Data folder cleared (files remain)" },
    { L"データフォルダ未指定（拡張設定から指定）", L"No data folder set (set it in Extra settings)" },
    { L"ドック", L"Dock" },
    { L"ドライブ", L"Drive" },
    { L"ドライブからブート", L"Boot from drive" },
    { L"ドライブのマウント解除", L"Unmount drive" },
    { L"ドライブの再スキャン", L"Rescan drive" },
    { L"ドライブ情報", L"Drive information" },
    { L"ドライブ情報 %c:", L"Drive information %c:" },
    { L"ドラッグ=移動　タップ=左　長押し=右", L"Drag=move  Tap=left  Long-press=right" },
    { L"ネットワークインターフェースの一覧", L"List network interfaces" },
    { L"ネットワーク入出力を記録", L"Record network traffic" },
    { L"ハイコントラスト", L"High contrast" },
    { L"ハイコントラストテーマ", L"High contrast theme" },
    { L"ハードディスクのデータレートを制限する", L"Limit hard disk data rate" },
    { L"パスをホストシステムパスに変換します", L"Translate paths to host system paths" },
    { L"ビデオ", L"Video" },
    { L"ビデオメモリ", L"Video memory" },
    { L"ビデオメモリ: ", L"Video memory: " },
    { L"ビデオ出力デバッグ表示", L"Video debug overlay" },
    { L"ファイル I/Oを記録", L"Log file I/O" },
    { L"ファイル名", L"File name" },
    { L"フォルダへ書き戻し", L"Write back to folder" },
    { L"フォルダをCDでマウント", L"Mount folder as CD drive" },
    { L"フォルダをFDDでマウント", L"Mount folder as floppy drive" },
    { L"フォルダをHDDでマウント", L"Mount folder as hard drive" },
    { L"フォルダコピー中... ", L"Copying folder... " },
    { L"フォルダコピー失敗", L"Folder copy failed" },
    { L"フォルダマウント要求: ", L"Folder mount requested: " },
    { L"フルスクリーン", L"Fullscreen" },
    { L"フレーム", L" frame(s)" },
    { L"フレームスキップ", L"Frameskip" },
    { L"フロッピー/HDDイメージです。ブートはDOSプロンプトで", L"Floppy/HDD image. Boot from the DOS prompt; " },
    { L"フロッピーを入替", L"Swap floppy drive" },
    { L"フロッピーイメージの入替...", L"Change current floppy image..." },
    { L"フロッピーディスクのデータレートを制限する", L"Limit floppy disk data rate" },
    { L"フロッピー入替要求: ", L"Floppy swap requested: " },
    { L"フローティング", L"Floating" },
    { L"ブート", L"Boot" },
    { L"ブート要求", L"Boot requested" },
    { L"プリンタデバイスの一覧", L"List printer devices" },
    { L"プロパティ検索", L"Search properties" },
    { L"ヘルプ", L"Help" },
    { L"ホイール動作をキーに変換しない", L"Do not convert to arrow keys" },
    { L"ホスト", L"Host" },
    { L"ホストの日時と同期", L"Synchronize host date/time" },
    { L"ホストシステムのアプリケーション", L"Host system applications" },
    { L"ホスト・キーの選択", L"Select host key" },
    { L"ボリューム:上", L"Increase volume" },
    { L"ボリューム:下", L"Decrease volume" },
    { L"マウス エミュレーション", L"Mouse emulation" },
    { L"マウス: 絶対位置", L"Mouse: absolute position" },
    { L"マウスをキャプチャ", L"Capture mouse" },
    { L"マウスを自動ロック", L"Autolock mouse" },
    { L"マウスホイールの動作", L"Mouse wheel movements" },
    { L"マウス中クリックにより", L"By middle mouse click" },
    { L"マウス右クリックにより", L"By right mouse click" },
    { L"マウントされたドライブ番号", L"Mounted drive numbers" },
    { L"マウントされたドライブ番号を表示", L"Show mounted drive numbers" },
    { L"マウントしてDIR表示", L"Mount and show DIR" },
    { L"マウントしてSETUP実行", L"Mount and run SETUP" },
    { L"マウントのみ", L"Mount only" },
    { L"マウントのみなら空きドライブに割り当てます", L"Mount only assigns it to a free drive " },
    { L"マウント要求: ", L"Mount requested: " },
    { L"マウント解除要求", L"Unmount requested" },
    { L"マシン (要再起動)", L"Machine (restart required)" },
    { L"マシン: ", L"Machine: " },
    { L"マッパーエディター", L"Mapper editor" },
    { L"マッパーファイルの読込み...", L"Load mapper file..." },
    { L"マッパー設定値", L"Mapper-defined" },
    { L"ミュート", L"Mute" },
    { L"メイン", L"Main" },
    { L"メニュー", L"Menu" },
    { L"メニューバーを表示", L"Show menu bar" },
    { L"メニューバーを隠しました — 画面上端をタップ／ホバーで再表示", L"Menu bar hidden - tap/hover at the top edge to show it again" },
    { L"メニューバー表示切替", L"Hide/show menu bar" },
    { L"メモリ (UWP追加)", L"Memory (UWP addition)" },
    { L"ユーザ定義文字数(188以上)有効", L"Enable 188+ user CG cells" },
    { L"ライト", L"Light" },
    { L"ライトテーマ", L"Light theme" },
    { L"リフレッシュのテスト (空白の画面)", L"Refresh test (blank display)" },
    { L"リフレッシュレートを調整する...", L"Adjust refresh rate..." },
    { L"ログテキストを表示する", L"Show logging text" },
    { L"ログ出力を無効にする", L"Disable logging output" },
    { L"ログ用コンソール", L"Logging console" },
    { L"ログ用コンソールを消去", L"Clear logging console" },
    { L"ログ用コンソールを表示", L"Show logging console" },
    { L"一時停止", L"Pause emulation" },
    { L"一時停止(割込みは有効)", L"Pause with interrupts enabled" },
    { L"一時停止中", L"Paused" },
    { L"上にドック", L"Dock top" },
    { L"下にドック", L"Dock bottom" },
    { L"下線をTTFで表示", L"Display underlined text in TTF" },
    { L"不可視にする", L"Make invisible" },
    { L"今すぐ再起動して反映", L"Restart now to apply" },
    { L"今すぐ同期（データフォルダへ書き戻し）", L"Sync now (write back to data folder)" },
    { L"仮想キーボード", L"Virtual keyboard" },
    { L"仮想マシンのリセット", L"Reset virtual machine" },
    { L"仮想マシンをリセット中...", L"Resetting virtual machine..." },
    { L"作成", L"Create" },
    { L"作成後にマウント", L"Mount after creation" },
    { L"使ってください（ゲストOS実行中は拒否されます）。", L"use it there (refused while a guest OS is running)." },
    { L"保存", L"Save" },
    { L"保存: ", L"Saved: " },
    { L"保存ファイルが見つかりません", L"Saved file not found" },
    { L"保存先へのコピー失敗", L"Failed to copy to destination" },
    { L"元の比率", L"Original ratio" },
    { L"入", L"On" },
    { L"全画面表示との切替", L"Toggle fullscreen" },
    { L"全項目", L"All items" },
    { L"内部 Voodoo カード", L"Internal Voodoo card" },
    { L"内部エミュレーション", L"Internal Emulation" },
    { L"再起動できなかった", L"Could not restart" },
    { L"再起動できなかった（前面でない）", L"Could not restart (not in foreground)" },
    { L"再起動中...", L"Restarting..." },
    { L"再開", L"Resumed" },
    { L"出力", L"Output" },
    { L"出力: Surface (UWP固定)", L"Output: Surface (fixed on UWP)" },
    { L"切", L"Off" },
    { L"別プログラム実行中は拒否されます）。単体ファイルのみ", L"another program is running). Only the single file is " },
    { L"前のスロットを選択", L"Select previous slot" },
    { L"前のページへ", L"Previous page" },
    { L"動きません。終了後もドライブはマウントされたままです。", L"will not work. The drive stays mounted after it exits." },
    { L"動画を AVI に保存", L"Record video to AVI" },
    { L"取得中...", L"Loading..." },
    { L"可能であればアプリケーションを待つ", L"Wait for the application if possible" },
    { L"右", L"Right" },
    { L"右にドック", L"Dock right" },
    { L"同期レートを設定", L"Set syncrate" },
    { L"同期中です", L"Sync in progress" },
};
const UiText kUiText4[] = {
    { L"名前をつけてログを保存...", L"Save logging as..." },
    { L"国/コードページ", L"Country/code page" },
    { L"垂直同期", L"V-Sync" },
    { L"大容量イメージも同期（64MB超）", L"Also sync large images (over 64MB)" },
    { L"大容量イメージ（64MB超）は同期しません", L"Large images (over 64MB) will not be synced" },
    { L"大容量イメージ（64MB超）も同期します", L"Large images (over 64MB) will also be synced" },
    { L"太字をTTFで表示", L"Display bold text in TTF" },
    { L"完全コア", L"Full core" },
    { L"実行", L"Run" },
    { L"実行ファイル", L"Program file" },
    { L"実行中 ", L"Running " },
    { L"実験用 CPU", L"Experimental" },
    { L"左", L"Left" },
    { L"左にドック", L"Dock left" },
    { L"常に手前", L"Always on top" },
    { L"強制", L"Force" },
    { L"強調: テキスト点滅", L"High intensity: blinking text" },
    { L"強調: 背景色", L"High intensity: background color" },
    { L"感度", L"Sensitivity" },
    { L"打ち消し線をTTFで表示", L"Display strikeout text in TTF" },
    { L"拡張メモリ (EMS)", L"Expanded memory (EMS)" },
    { L"拡張設定", L"Extra settings" },
    { L"指定を解除", L"Clear selection" },
    { L"改ページ送信", L"Send form-feed" },
    { L"斜体をTTFで表示", L"Display italic text in TTF" },
    { L"日本語", L"Japanese" },
    { L"日本語 (jp)", L"Japanese (jp)" },
    { L"書き戻し中...", L"Writing back..." },
    { L"書き戻し先がありません（先にフォルダをマウント）", L"No write-back target (mount a folder first)" },
    { L"書き戻し失敗（コピーが見つかりません）", L"Write-back failed (copy not found)" },
    { L"書き戻し失敗（元のフォルダへアクセス不可）", L"Write-back failed (original folder inaccessible)" },
    { L"書き戻し完了: ", L"Write-back complete: " },
    { L"書庫", L"Archive" },
    { L"書庫(ZIP/7Z)をマウント", L"Mount an archive file (ZIP/7Z)" },
    { L"書庫を空きドライブにマウントします。中身の実行は", L"Mounts the archive on a free drive. To run its contents, " },
    { L"書庫マウント要求: ", L"Archive mount requested: " },
    { L"最初のページへ", L"Go to first page" },
    { L"最後にセーブした自動セーブスロットを選択", L"Select last auto-saved slot" },
    { L"最後のページへ", L"Go to last page" },
    { L"標準コア", L"Normal core" },
    { L"次のスロットを選択", L"Select next slot" },
    { L"次のページへ", L"Next page" },
    { L"注: メニューのサウンドデバイスは次回起動時に上書きされます。「要再起動」の項目は保存して再起動してください。", L"Note: the menu sound device overrides this on next launch. Save and restart for \"restart required\" items." },
    { L"浮動", L"Float" },
    { L"特殊キーの送信", L"Send special key" },
    { L"状態の情報表示", L"Display state information" },
    { L"状態セーブ/ロード オプション", L"Save/load options" },
    { L"状態保存", L"Save state" },
    { L"状態保存時に確認しない", L"No remark when saving state" },
    { L"状態読込", L"Load state" },
    { L"状態読込時に警告しない", L"No warning when loading state" },
    { L"現在: ", L"Current: " },
    { L"現在: 未指定", L"Current: not set" },
    { L"現在のTTFフォントを印刷に使用", L"Use current TTF font for printing" },
    { L"現在のページ: 1/10", L"Current page: 1/10" },
    { L"画面キャプチャ制御", L"Screen capture control" },
    { L"画面キャプチャ制御: ", L"Screen capture control: " },
    { L"画面回転 (UWP追加)", L"Screen rotation (UWP addition)" },
    { L"画面回転: ", L"Screen rotation: " },
    { L"空ディスクのイメージを作成", L"Create blank disk image" },
    { L"空ディスクのイメージを作成...", L"Create blank disk image..." },
    { L"空白を表示", L"Show blank" },
    { L"簡体字中国語 (chs)", L"Simplified Chinese (chs)" },
    { L"簡易コア", L"Simple core" },
    { L"編集", L"Edit" },
    { L"繁体字中国語 (cht)", L"Traditional Chinese (cht)" },
    { L"自動", L"Auto" },
    { L"自動 (-1)", L"Auto (-1)" },
    { L"自動サイクル設定", L"Auto cycles" },
    { L"自動サイクル設定 [最大]", L"Auto cycles [max]" },
    { L"自動サイクル設定 [無効]", L"Auto cycles [off]" },
    { L"自動サイクル設定 [自動]", L"Auto cycles [auto]" },
    { L"自動セーブの設定...", L"Auto-save settings..." },
    { L"自動状態保存を有効化", L"Enable auto-saving state" },
    { L"自由入力（例: fixed 20000）", L"Free input (e.g. fixed 20000)" },
    { L"複数ディスク/CDイメージをマウント", L"Mount multiple disk/CD images" },
    { L"複数マウント要求: ", L"Multiple mount requested: " },
    { L"解除 (自動)", L"None (auto)" },
    { L"言語ファイルの読込み...", L"Load language file..." },
    { L"設定の読み込みに失敗（エミュレータ未起動？）", L"Failed to load settings (emulator not started?)" },
    { L"設定を読み込み中...", L"Loading settings..." },
    { L"設定を適用して保存中...", L"Applying and saving settings..." },
    { L"設定を適用中... (", L"Applying settings... (" },
    { L"設定ツール", L"Configuration tool" },
    { L"設定ツール — ", L"Configuration tool - " },
    { L"設定ツール: ", L"Configuration tool: " },
    { L"設定ツール: [cpu] cycles を編集", L"Configuration tool: edit [cpu] cycles" },
    { L"設定ツール: [dos] country [要再起動]", L"Configuration tool: [dos] country [restart required]" },
    { L"設定ツール: [dos] customcodepage", L"Configuration tool: [dos] customcodepage" },
    { L"設定ツール: [dos] keyboardlayout", L"Configuration tool: [dos] keyboardlayout" },
    { L"設定ツール: [dos] ver (保存→再起動、即時変更はプリセット) ", L"Configuration tool: [dos] ver (save, then restart; presets apply immediately) " },
    { L"設定ツール: [dosbox] machine [要再起動]", L"Configuration tool: [dosbox] machine [restart required]" },
    { L"設定ツール: [dosv] dosv [要アプリ再起動]", L"Configuration tool: [dosv] dosv [app restart required]" },
    { L"設定ツール: [render] aspect_ratio を編集", L"Configuration tool: edit [render] aspect_ratio" },
    { L"設定ツール: [sdl] sensitivity", L"Configuration tool: [sdl] sensitivity" },
    { L"設定ツール: [sdl] titlebar を編集", L"Configuration tool: edit [sdl] titlebar" },
    { L"設定ツール: [sdl] transparency (0-90)", L"Configuration tool: [sdl] transparency (0-90)" },
    { L"設定ツール: [vsync] vsyncrate を編集", L"Configuration tool: edit [vsync] vsyncrate" },
    { L"設定ツールで編集", L"Edit in configuration tool" },
    { L"設定ファイル: ", L"Config file: " },
    { L"設定ファイル: 編集は次回起動時に反映", L"Config file: edits apply on next launch" },
    { L"設定ファイルを用いて DOSBox-X を再起動 ...", L"Restart DOSBox-X with config file..." },
    { L"設定ファイルを開く", L"Open config file" },
    { L"設定ファイルを開けなかった", L"Could not open config file" },
    { L"許可", L"Allow" },
    { L"起動中...", L"Starting..." },
    { L"透明度を設定する...", L"Set transparency..." },
    { L"通常の速度", L"Normal speed" },
    { L"適用", L"Apply" },
    { L"配置フォルダを空きドライブにマウントして実行します。", L"Mounts its folder on a free drive and runs it. " },
    { L"録音レベル:上", L"Increase recording volume" },
    { L"録音レベル:下", L"Decrease recording volume" },
    { L"長いファイル名 エミュレーション有効", L"Enable long filename emulation" },
    { L"長いファイル名 エミュレーション無効", L"Disable long filename emulation" },
    { L"長いファイル名(LFN)のサポート", L"Long filename support" },
    { L"閉じる", L"Close" },
    { L"非表示モード(スタート時のメッセージを非表示)", L"Quiet mode - no start messages" },
    { L"韓国語 (ko)", L"Korean (ko)" },
    { L"音声の左右入替", L"Swap stereo" },
    { L"音声を WAV に保存", L"Record audio to WAV" },
    { L"音声をmulti-track AVIに保存", L"Record audio to multi-track AVI" },
    { L"音量ミキサのボリューム", L"Sound mixer volumes" },
    { L"音量ミキサのボリュームの表示", L"Show sound mixer volumes" },
    { L"高DPI有効", L"High DPI enable" },
    { L"高速再起動を有効化", L"Enable quick reboot" },
    { L"（", L" (" },
    { L"（64MB超は同期除外）", L" (over 64MB excluded from sync)" },
    { L"（FATが無い場合はBIOSディスクとして接続）。", L"(without FAT it is attached as a BIOS disk)." },
    { L"（ゲスト書き込み中は一時停止推奨）", L" (pausing is recommended while the guest writes)" },
    { L"（コピーをマウント、書き戻しはメニューから）", L" (copy mounted; write back from the menu)" },
    { L"（再起動して反映）", L" (restart to apply)" },
    { L"（同期 ", L" (synced " },
    { L"（大容量のため除外 ", L" (skipped as too large: " },
    { L"（既定: ", L" (default: " },
    { L"（次回起動時に反映）", L" (applies on next launch)" },
    { L"（該当するプロパティなし）", L"(no matching properties)" },
    { L"）", L")" },
};
Platform::String^ Tr(const wchar_t* ja) {
    if (!ja) return nullptr;
    if (!g_uiEnglish) return ref new Platform::String(ja);
    /* Dynamic frameskip labels ("1フレーム".."10フレーム")
     * are built from the number, so they are not dictionary
     * keys; translate the suffix. */
    size_t len = wcslen(ja);
    if (len > 4 && wcscmp(ja + len - 4, L"フレーム") == 0) {
        bool digits = true;
        for (size_t i = 0; i + 4 < len; i++)
            if (ja[i] < L'0' || ja[i] > L'9') digits = false;
        if (digits)
            return ref new Platform::String(ja,
                       (unsigned int)(len - 4)) + L" frame(s)";
    }
    const UiText* tables[] = { kUiText1, kUiText2, kUiText3,
                               kUiText4 };
    const size_t counts[] = {
        sizeof(kUiText1) / sizeof(kUiText1[0]),
        sizeof(kUiText2) / sizeof(kUiText2[0]),
        sizeof(kUiText3) / sizeof(kUiText3[0]),
        sizeof(kUiText4) / sizeof(kUiText4[0]) };
    for (int t = 0; t < 4; t++)
        for (size_t i = 0; i < counts[t]; i++)
            if (wcscmp(ja, tables[t][i].ja) == 0)
                return ref new Platform::String(tables[t][i].en);
    return ref new Platform::String(ja); /* untranslated */
}
} /* namespace */

MainPage::MainPage() {
    /* patch64: UI language, read before any UI text is built
     * (menu flyout, create-panel combo, XAML panel texts).
     * Default Japanese; "en" = English. */
    {
        auto values = ApplicationData::Current->LocalSettings->Values;
        if (values->HasKey(L"UiLanguage") &&
            dynamic_cast<Platform::String^>(
                values->Lookup(L"UiLanguage")) == L"en") {
            uiLang_ = 1;
            g_uiEnglish = true;
        }
    }
    InitializeComponent();
    Loaded += ref new RoutedEventHandler(this, &MainPage::OnLoaded);
    /* patch50: write back to the user data folder on suspend
     * (best effort; the deferral is bounded by the OS). */
    Windows::ApplicationModel::Core::CoreApplication::Suspending +=
        ref new Windows::Foundation::EventHandler<
            Windows::ApplicationModel::SuspendingEventArgs^>(
            [this](Object^, Windows::ApplicationModel::
                                SuspendingEventArgs^ args) {
                Platform::String^ token =
                    DataFolderSetting(L"DataFolderToken");
                if (!token || token->Length() == 0 || dataSyncBusy_)
                    return;
                auto deferral =
                    args->SuspendingOperation->GetDeferral();
                dataSyncBusy_ = true;
                create_task(Windows::Storage::AccessCache::
                    StorageApplicationPermissions::FutureAccessList->
                        GetFolderAsync(token))
                .then([](StorageFolder^ external) {
                    return SyncDataTree(
                        ApplicationData::Current->LocalFolder,
                        external, true, false,
                        DataSyncLargeEnabled());
                })
                .then([this, deferral](task<DataSyncResult> prev) {
                    try { prev.get(); } catch (...) {}
                    dataSyncBusy_ = false;
                    deferral->Complete();
                });
            });
    /* CoreWindow-level keys arrive regardless of XAML focus
     * (Tiny8086W10M lesson: page KeyDown needs a focused element). */
    Window::Current->CoreWindow->KeyDown +=
        ref new Windows::Foundation::TypedEventHandler<CoreWindow^, KeyEventArgs^>(this, &MainPage::OnKeyDown);
    Window::Current->CoreWindow->KeyUp +=
        ref new Windows::Foundation::TypedEventHandler<CoreWindow^, KeyEventArgs^>(this, &MainPage::OnKeyUp);
    /* Alt+key combos are eaten by XAML accelerator handling and may
     * never reach CoreWindow KeyDown (yu: Ctrl/Alt not working,
     * 2026-12-20).  AcceleratorKeyActivated sees them. */
    Window::Current->CoreWindow->Dispatcher->AcceleratorKeyActivated +=
        ref new Windows::Foundation::TypedEventHandler<
            Windows::UI::Core::CoreDispatcher^,
            Windows::UI::Core::AcceleratorKeyEventArgs^>(
            this, &MainPage::OnAcceleratorKey);
    /* Pointer handlers on GuestArea only, so toolbar button clicks
     * do not leak into the guest mouse (M2 disk mount toolbar). */
    GuestArea->PointerMoved += ref new Windows::UI::Xaml::Input::PointerEventHandler(
        this, &MainPage::OnPointerMoved);
    GuestArea->PointerPressed += ref new Windows::UI::Xaml::Input::PointerEventHandler(
        this, &MainPage::OnPointerPressed);
    GuestArea->PointerReleased += ref new Windows::UI::Xaml::Input::PointerEventHandler(
        this, &MainPage::OnPointerReleased);
    GuestArea->PointerWheelChanged += ref new Windows::UI::Xaml::Input::PointerEventHandler(
        this, &MainPage::OnPointerWheelChanged);
    GuestArea->PointerCanceled += ref new Windows::UI::Xaml::Input::PointerEventHandler(
        this, &MainPage::OnPointerCanceled);
    /* patch54: mirror the UWP clipboard into the host cache
     * the core reads through the Win32 clipboard shim, and
     * follow later host-side changes (ContentChanged fires
     * for our own SetContent too; SyncClipboardFromUwp
     * ignores text we just pushed). */
    Windows::ApplicationModel::DataTransfer::Clipboard::
        ContentChanged += ref new Windows::Foundation::
            EventHandler<Platform::Object^>(
                this, &MainPage::OnClipboardContentChanged);
    SyncClipboardFromUwp(false);
    /* patch27: sound device.  Read the persisted choice (default
     * sb1.5: Windows 3.1's bundled drivers top out at SB1.5, yu
     * 2026-12-20) and hand it to the host before the emulator
     * thread starts in OnLoaded. */
    soundDevice_ = L"sb1.5";
    {
        auto values = ApplicationData::Current->LocalSettings->Values;
        if (values->HasKey(L"SoundDevice")) {
            Platform::String^ saved =
                dynamic_cast<Platform::String^>(values->Lookup(L"SoundDevice"));
            if (saved == L"sb16" || saved == L"sbpro2" ||
                saved == L"sb1.5" || saved == L"none")
                soundDevice_ = saved;
        }
    }
    Host_SetSoundDevice(ToAnsi(soundDevice_).c_str());
    /* patch49: DOS/V mode.  Read the persisted choice (none =
     * follow the conf file's [dosv] dosv) and hand it to the
     * host before the emulator thread starts in OnLoaded.
     * [dosv] dosv is OnlyAtStart (DOSBOX_RealInit), so the menu
     * change applies on the next app launch, not on VM reset. */
    {
        auto values = ApplicationData::Current->LocalSettings->Values;
        if (values->HasKey(L"DosvMode")) {
            Platform::String^ saved =
                dynamic_cast<Platform::String^>(values->Lookup(L"DosvMode"));
            if (saved == L"off" || saved == L"jp" || saved == L"ko" ||
                saved == L"chs" || saved == L"cht") {
                dosvMode_ = saved;
                Host_SetDosvMode(ToAnsi(dosvMode_).c_str());
            }
        }
    }
    /* patch28: virtual keyboard + touchpad mode.  Persisted as
     * "1"/"0" strings (same LocalSettings style as SoundDevice,
     * avoids bool boxing differences in C++/CX).  Defaults off:
     * PC has a real keyboard/mouse; NEO users turn them on once. */
    {
        auto values = ApplicationData::Current->LocalSettings->Values;
        if (values->HasKey(L"VirtualKeyboard"))
            virtualKeyboard_ =
                dynamic_cast<Platform::String^>(
                    values->Lookup(L"VirtualKeyboard")) == L"1";
        if (values->HasKey(L"TouchpadMode"))
            touchpadMode_ =
                dynamic_cast<Platform::String^>(
                    values->Lookup(L"TouchpadMode")) == L"1";
        /* patch46/47: UI theme.  Read here so code-generated
         * UI is built in the right colors; ApplyTheme() at the
         * end of the ctor recolors the XAML surfaces.  New
         * "Theme" key wins; patch46 "LightTheme" is the
         * migration fallback. */
        if (values->HasKey(L"Theme")) {
            Platform::String^ t = dynamic_cast<Platform::String^>(
                values->Lookup(L"Theme"));
            if (t == L"light") theme_ = 1;
            else if (t == L"highcontrast") theme_ = 2;
            else theme_ = 0;
        } else if (values->HasKey(L"LightTheme")) {
            theme_ = dynamic_cast<Platform::String^>(
                values->Lookup(L"LightTheme")) == L"1" ? 1 : 0;
        }
    }
    /* patch48: per-drive folder/image read-only options.
     * Push to the host now so the first mount honours them
     * (mountfro/mountiro are read at mount time). */
    {
        auto values = ApplicationData::Current->LocalSettings->Values;
        for (int d = 0; d < 26; d++) {
            wchar_t key[16];
            swprintf(key, 16, L"DriveFro_%c", L'A' + d);
            Platform::String^ k = ref new Platform::String(key);
            driveFro_[d] = values->HasKey(k) &&
                dynamic_cast<Platform::String^>(values->Lookup(k)) == L"1";
            swprintf(key, 16, L"DriveIro_%c", L'A' + d);
            k = ref new Platform::String(key);
            driveIro_[d] = values->HasKey(k) &&
                dynamic_cast<Platform::String^>(values->Lookup(k)) == L"1";
            if (driveFro_[d]) Host_SetMountReadOnly('A' + d, 0, 1);
            if (driveIro_[d]) Host_SetMountReadOnly('A' + d, 1, 1);
        }
    }
    /* patch29: floating keyboard rect, persisted as invariant
     * "%.1f" strings (same string style as the other settings).
     * Clamped to the canvas on first layout. */
    {
        auto values = ApplicationData::Current->LocalSettings->Values;
        auto loadRect = [&values](const wchar_t* key, double* out) {
            if (!values->HasKey(ref new Platform::String(key)))
                return false;
            Platform::String^ v = dynamic_cast<Platform::String^>(
                values->Lookup(ref new Platform::String(key)));
            if (!v) return false;
            wchar_t* end = nullptr;
            double d = wcstod(v->Data(), &end);
            if (end == v->Data()) return false;
            *out = d;
            return true;
        };
        kbHasSavedRect_ =
            loadRect(L"VirtualKeyboardX", &kbX_) &&
            loadRect(L"VirtualKeyboardY", &kbY_) &&
            loadRect(L"VirtualKeyboardWidth", &kbW_) &&
            loadRect(L"VirtualKeyboardHeight", &kbH_) &&
            kbW_ > 0 && kbH_ > 0;
        kbPlaced_ = kbHasSavedRect_;
        /* patch38: floating touchpad rect, same style/keys
         * pattern (TouchpadX/Y/Width/Height). */
        padHasSavedRect_ =
            loadRect(L"TouchpadX", &padX_) &&
            loadRect(L"TouchpadY", &padY_) &&
            loadRect(L"TouchpadWidth", &padW_) &&
            loadRect(L"TouchpadHeight", &padH_) &&
            padW_ > 0 && padH_ > 0;
        padPlaced_ = padHasSavedRect_;
        /* patch59: dock state/size.  Default float, so
         * existing installs keep the floating panels. */
        auto loadDock = [&values](const wchar_t* key, int* out) {
            if (!values->HasKey(ref new Platform::String(key)))
                return;
            Platform::String^ v = dynamic_cast<Platform::String^>(
                values->Lookup(ref new Platform::String(key)));
            if (v == L"bottom") *out = 1;
            else if (v == L"top") *out = 2;
            else if (v == L"left") *out = 3;
            else if (v == L"right") *out = 4;
            else *out = 0;
        };
        loadDock(L"VirtualKeyboardDock", &kbDock_);
        loadDock(L"TouchpadDock", &padDock_);
        double ds = 0;
        if (loadRect(L"VirtualKeyboardDockSize", &ds) && ds > 0)
            kbDockSize_ = ds;
        if (loadRect(L"TouchpadDockSize", &ds) && ds > 0)
            padDockSize_ = ds;
    }
    KeyboardCanvas->SizeChanged +=
        ref new Windows::UI::Xaml::SizeChangedEventHandler(
            this, &MainPage::OnKeyboardCanvasSizeChanged);
    /* patch29: drag handle (move) + corner grip (resize).  Plain
     * Pointer events with capture; ManipulationDelta would also
     * work at 10586 but this keeps mouse/touch behavior identical
     * and the math explicit. */
    Windows::UI::Xaml::UIElement^ dragElements[] = {
        KeyboardHandle, KeyboardResizeGrip };
    for (Windows::UI::Xaml::UIElement^ el : dragElements) {
        el->PointerPressed +=
            ref new Windows::UI::Xaml::Input::PointerEventHandler(
                this, &MainPage::OnKeyboardDragPressed);
        el->PointerMoved +=
            ref new Windows::UI::Xaml::Input::PointerEventHandler(
                this, &MainPage::OnKeyboardDragMoved);
        el->PointerReleased +=
            ref new Windows::UI::Xaml::Input::PointerEventHandler(
                this, &MainPage::OnKeyboardDragReleased);
        el->PointerCanceled +=
            ref new Windows::UI::Xaml::Input::PointerEventHandler(
                this, &MainPage::OnKeyboardDragReleased);
    }
    /* patch38: touchpad panel drag handle/grip (Tag move/resize,
     * same as keyboard) and gesture surface.  The surface is a
     * sibling of GuestArea, so panel gestures never reach the
     * guest-area handlers; conversely guest-area touch is
     * ignored while touchpad mode is on (see OnPointer*). */
    Windows::UI::Xaml::UIElement^ padDragElements[] = {
        TouchpadHandle, TouchpadResizeGrip };
    for (Windows::UI::Xaml::UIElement^ el : padDragElements) {
        el->PointerPressed +=
            ref new Windows::UI::Xaml::Input::PointerEventHandler(
                this, &MainPage::OnTouchpadDragPressed);
        el->PointerMoved +=
            ref new Windows::UI::Xaml::Input::PointerEventHandler(
                this, &MainPage::OnTouchpadDragMoved);
        el->PointerReleased +=
            ref new Windows::UI::Xaml::Input::PointerEventHandler(
                this, &MainPage::OnTouchpadDragReleased);
        el->PointerCanceled +=
            ref new Windows::UI::Xaml::Input::PointerEventHandler(
                this, &MainPage::OnTouchpadDragReleased);
    }
    TouchpadSurface->PointerPressed +=
        ref new Windows::UI::Xaml::Input::PointerEventHandler(
            this, &MainPage::OnTouchpadSurfacePressed);
    TouchpadSurface->PointerMoved +=
        ref new Windows::UI::Xaml::Input::PointerEventHandler(
            this, &MainPage::OnTouchpadSurfaceMoved);
    TouchpadSurface->PointerReleased +=
        ref new Windows::UI::Xaml::Input::PointerEventHandler(
            this, &MainPage::OnTouchpadSurfaceReleased);
    TouchpadSurface->PointerCanceled +=
        ref new Windows::UI::Xaml::Input::PointerEventHandler(
            this, &MainPage::OnTouchpadSurfaceCanceled);
    /* patch59: panel dock buttons toggle float <-> bottom
     * dock (other sides via 拡張設定 -> キーボード配置 /
     * タッチパッド配置). */
    KeyboardDockButton->Click += ref new RoutedEventHandler(
        [this](Object^, RoutedEventArgs^) {
            SetDock(true, kbDock_ == 0 ? 1 : 0);
        });
    TouchpadDockButton->Click += ref new RoutedEventHandler(
        [this](Object^, RoutedEventArgs^) {
            SetDock(false, padDock_ == 0 ? 1 : 0);
        });
    touchpadTimer_ = ref new DispatcherTimer();
    touchpadTimer_->Interval = Windows::Foundation::TimeSpan{ 5000000 }; /* 500ms */
    touchpadTimer_->Tick += ref new Windows::Foundation::EventHandler<Object^>(
        this, &MainPage::OnTouchpadLongPress);
    /* Touchpad mouse buttons: press-and-hold left/right. */
    struct { Windows::UI::Xaml::Controls::Button^ btn; int id; } mouseBtns[] = {
        { MouseLeftButton, 0 }, { MouseRightButton, 1 } };
    for (auto& mb : mouseBtns) {
        int id = mb.id;
        mb.btn->AddHandler(Windows::UI::Xaml::UIElement::PointerPressedEvent,
            ref new Windows::UI::Xaml::Input::PointerEventHandler(
                [id](Object^, Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e) {
                    Host_InputMouseButton(id, 1);
                    e->Handled = true;
                }), true);
        auto release = ref new Windows::UI::Xaml::Input::PointerEventHandler(
            [id](Object^, Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e) {
                Host_InputMouseButton(id, 0);
                e->Handled = true;
            });
        mb.btn->AddHandler(Windows::UI::Xaml::UIElement::PointerReleasedEvent, release, true);
        mb.btn->AddHandler(Windows::UI::Xaml::UIElement::PointerCanceledEvent, release, true);
        mb.btn->AddHandler(Windows::UI::Xaml::UIElement::PointerCaptureLostEvent, release, true);
    }
    /* patch38: left/right buttons live inside TouchpadFloat;
     * panel visibility is applied at the end of the ctor. */
    /* patch34: configuration tool panel wiring. */
    ConfigCloseButton->Click += ref new RoutedEventHandler(
        [this](Object^, RoutedEventArgs^) { CloseConfigTool(); });
    ConfigApplyButton->Click += ref new RoutedEventHandler(
        [this](Object^, RoutedEventArgs^) { ApplyConfigEdits(false); });
    ConfigSaveButton->Click += ref new RoutedEventHandler(
        [this](Object^, RoutedEventArgs^) { ApplyConfigEdits(true); });
    ConfigOpenFileButton->Click += ref new RoutedEventHandler(
        this, &MainPage::OnOpenConfig);
    ConfigSearchBox->TextChanged +=
        ref new Windows::UI::Xaml::Controls::TextChangedEventHandler(
            this, &MainPage::OnConfigSearchChanged);
    configTimer_ = ref new DispatcherTimer();
    configTimer_->Interval = Windows::Foundation::TimeSpan{ 2000000 }; /* 200ms */
    configTimer_->Tick += ref new Windows::Foundation::EventHandler<Object^>(
        this, &MainPage::OnConfigTimer);
    /* patch39: screen rotation (UWP addition; NEO portrait use).
     * Persisted as "0"/"90"/"180"/"270" like the other settings. */
    scalerType_ = L"normal2x";
    {
        auto values = ApplicationData::Current->LocalSettings->Values;
        if (values->HasKey(L"VideoRotation")) {
            Platform::String^ v = dynamic_cast<Platform::String^>(
                values->Lookup(L"VideoRotation"));
            if (v == L"90") rotation_ = 90;
            else if (v == L"180") rotation_ = 180;
            else if (v == L"270") rotation_ = 270;
        }
    }
    /* patch42: create/info overlay wiring.  ComboBox items are
     * ComboBoxItem with Content (patch34 lesson: raw strings
     * throw InvalidArgument on Append in this app). */
    CreateCloseButton->Click += ref new RoutedEventHandler(
        [this](Object^, RoutedEventArgs^) { CloseCreatePanel(); });
    CreateCancelButton->Click += ref new RoutedEventHandler(
        [this](Object^, RoutedEventArgs^) { CloseCreatePanel(); });
    CreateOkButton->Click += ref new RoutedEventHandler(
        this, &MainPage::OnCreateOk);
    InfoCloseButton->Click += ref new RoutedEventHandler(
        [this](Object^, RoutedEventArgs^) { CloseInfoPanel(); });
    /* patch63: quick launch confirmation panel wiring. */
    QuickCloseButton->Click += ref new RoutedEventHandler(
        [this](Object^, RoutedEventArgs^) { CloseQuickPanel(); });
    QuickCancelButton->Click += ref new RoutedEventHandler(
        [this](Object^, RoutedEventArgs^) { CloseQuickPanel(); });
    QuickPrimaryButton->Click += ref new RoutedEventHandler(
        this, &MainPage::OnQuickPrimary);
    QuickMountButton->Click += ref new RoutedEventHandler(
        this, &MainPage::OnQuickMountOnly);
    {
        using namespace Windows::UI::Xaml::Controls;
        static const wchar_t* kCreateTypes[] = {
            L"FD 360KB (fd_360)", L"FD 400KB (fd_400)",
            L"FD 720KB (fd_720)", L"FD 1.2MB (fd_1200)",
            L"FD 1.44MB (fd_1440)", L"FD 2.88MB (fd_2880)",
            L"HDD 10MB", L"HDD 20MB", L"HDD 50MB", L"HDD 100MB",
            L"HDD 250MB (hd_250)", L"HDD 512MB",
            L"HDD 520MB (hd_520)", L"HDD 1GB (hd_1gig)",
            L"HDD 2GB (hd_2gig)", L"HDD 4GB (hd_4gig)",
            L"HDD 8GB (hd_8gig)" };
        for (size_t i = 0;
             i < sizeof(kCreateTypes) / sizeof(kCreateTypes[0]); i++) {
            auto item = ref new ComboBoxItem();
            item->Content = ref new Platform::String(kCreateTypes[i]);
            CreateTypeBox->Items->Append(item);
        }
        CreateTypeBox->SelectedIndex = 4; /* 1.44MB */
        auto autoItem = ref new ComboBoxItem();
        autoItem->Content = Tr(L"自動");
        CreateDriveBox->Items->Append(autoItem);
        for (wchar_t d = L'A'; d <= L'Z'; d++) {
            auto item = ref new ComboBoxItem();
            wchar_t buf[3] = { d, L':', 0 };
            item->Content = ref new Platform::String(buf);
            CreateDriveBox->Items->Append(item);
        }
        CreateDriveBox->SelectedIndex = 0;
    }
    BuildMenuBar();
    ApplyLanguageTexts(); /* patch64 */
    BuildVirtualKeyboard();
    ApplyVirtualKeyboardVisibility();
    ApplyTouchpadVisibility();
    ApplyTheme(); /* patch46 */
}

void MainPage::UpdateSoundMenuChecks() {
    soundSb16Item_->IsChecked = (soundDevice_ == L"sb16");
    soundSbPro2Item_->IsChecked = (soundDevice_ == L"sbpro2");
    soundSb15Item_->IsChecked = (soundDevice_ == L"sb1.5");
    soundNoneItem_->IsChecked = (soundDevice_ == L"none");
}


/* patch35 CPU core/type menu items: value -> toggle, for check
 * updates from Host_CpuState.  File-static (single page). */
namespace {
struct CpuMenuToggle {
    const char* value;
    Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^ item;
};
std::vector<CpuMenuToggle> g_cpuCoreItems;
std::vector<CpuMenuToggle> g_cpuTypeItems;
/* patch39 video menu item lists (same value->toggle shape;
 * values are config values, or the numeric value as text). */
std::vector<CpuMenuToggle> g_prevcapItems;
std::vector<CpuMenuToggle> g_ratioItems;
std::vector<CpuMenuToggle> g_scalerItems;
std::vector<CpuMenuToggle> g_vsyncItems;
std::vector<CpuMenuToggle> g_overscanItems;
std::vector<CpuMenuToggle> g_frameskipItems;
std::vector<CpuMenuToggle> g_machineItems;
/* patch66 PC-98 options: value = Host_VideoState field name
 * for the boolean toggles; PIT items use "4"/"5".  Clear
 * items are plain MenuFlyoutItems kept for enable/disable
 * (upstream enables the submenu only in PC-98 mode). */
std::vector<CpuMenuToggle> g_pc98Items;
std::vector<CpuMenuToggle> g_pc98PitItems;
std::vector<Windows::UI::Xaml::Controls::MenuFlyoutItem^>
    g_pc98ClearItems;
std::vector<CpuMenuToggle> g_vmemItems;
std::vector<CpuMenuToggle> g_rotationItems;
/* patch41 DOS menu item lists (value -> toggle). */
std::vector<CpuMenuToggle> g_dosVerItems;
std::vector<CpuMenuToggle> g_dosLfnItems;
std::vector<CpuMenuToggle> g_dosEmsItems;
/* patch49 DOS/V mode item list ([dosv] dosv value -> toggle). */
std::vector<CpuMenuToggle> g_dosvItems;
/* patch54 clipboard item lists (mbutton 2/3/4, hostkey 0..3). */
std::vector<CpuMenuToggle> g_clipButtonItems;
std::vector<CpuMenuToggle> g_hostKeyItems;
} /* namespace */


/* ---- patch46/47: dark/light/high-contrast UI theme ------------------
 * yu: 設定はダーク調だけどライト調にもできるようにして /
 * ハイコントラストモードも追加して 設定のテキストが読みにくい.
 * Square and fully opaque in every theme (yu: no rounded
 * corners/transparency).  The guest screen (GuestArea/Screen)
 * is never recolored.  Default-styled controls follow
 * RequestedTheme; every explicit color in XAML/code goes
 * through ThemeBrush roles so ApplyTheme can flip existing
 * elements and creation sites pick the current theme.
 * Dark mode uses ElementTheme::Default, preserving the
 * pre-patch46 default-control appearance exactly; high
 * contrast uses ElementTheme::Dark plus explicit black/
 * white/yellow colors and thicker borders. */
namespace {
enum ThemeRole {
    kPanelBg = 0,  /* config/create/info panel */
    kFloatBg,      /* keyboard/touchpad panel */
    kBarBg,        /* menu bar, resize grips */
    kBtnBg,        /* buttons, drag handles, panel headers */
    kBorder,       /* panel borders */
    kBorder2,      /* touchpad surface border */
    kText,         /* primary text */
    kMuted,        /* help/note text */
    kHandleText,   /* drag handle labels */
    kGripText,     /* resize grip glyph */
    kAccent,       /* selected section / sticky key */
    kSurface,      /* touchpad gesture surface */
    kAccentText,   /* text on kAccent (patch47) */
    kEditorBg,     /* config/create editors (patch47) */
    kEditorText,
    kEditorBorder,
};
struct ThemeColor { byte r, g, b; };
const ThemeColor kDarkColors[] = {
    { 20, 20, 20 },    /* kPanelBg  #141414 */
    { 17, 17, 17 },    /* kFloatBg  #111111 */
    { 34, 34, 34 },    /* kBarBg    #222222 */
    { 51, 51, 51 },    /* kBtnBg    #333333 */
    { 119, 119, 119 }, /* kBorder   #777777 (patch47: was
                          #555555, too faint) */
    { 102, 102, 102 }, /* kBorder2  #666666 */
    { 255, 255, 255 }, /* kText     white */
    { 208, 208, 208 }, /* kMuted    #D0D0D0 (patch47: was
                          #AAAAAA; config help was hard to
                          read, yu) */
    { 232, 232, 232 }, /* kHandleText #E8E8E8 */
    { 187, 187, 187 }, /* kGripText #BBBBBB */
    { 0, 120, 215 },   /* kAccent   #0078D7 */
    { 26, 26, 26 },    /* kSurface  #1A1A1A (was opaque white
                          after patch43 stripped alpha; dark
                          surface keeps the hint readable) */
    { 255, 255, 255 }, /* kAccentText white */
    { 31, 31, 31 },    /* kEditorBg #1F1F1F */
    { 255, 255, 255 }, /* kEditorText white */
    { 136, 136, 136 }, /* kEditorBorder #888888 */
};
const ThemeColor kLightColors[] = {
    { 255, 255, 255 }, /* kPanelBg  white */
    { 242, 242, 242 }, /* kFloatBg  #F2F2F2 */
    { 230, 230, 230 }, /* kBarBg    #E6E6E6 */
    { 217, 217, 217 }, /* kBtnBg    #D9D9D9 */
    { 118, 118, 118 }, /* kBorder   #767676 (patch47: was
                          #A6A6A6, too faint) */
    { 138, 138, 138 }, /* kBorder2  #8A8A8A */
    { 0, 0, 0 },       /* kText     black */
    { 51, 51, 51 },    /* kMuted    #333333 (patch47: was
                          #595959; config help readability) */
    { 0, 0, 0 },       /* kHandleText black */
    { 64, 64, 64 },    /* kGripText #404040 */
    { 0, 120, 215 },   /* kAccent   #0078D7 */
    { 255, 255, 255 }, /* kSurface  white */
    { 255, 255, 255 }, /* kAccentText white */
    { 255, 255, 255 }, /* kEditorBg white */
    { 0, 0, 0 },       /* kEditorText black */
    { 118, 118, 118 }, /* kEditorBorder #767676 */
};
/* patch47: high contrast -- black background, white primary
 * text, yellow secondary/accent text, white borders.  No
 * grey text anywhere; selection is yellow + black text. */
const ThemeColor kHighContrastColors[] = {
    { 0, 0, 0 },       /* kPanelBg  black */
    { 0, 0, 0 },       /* kFloatBg  black */
    { 0, 0, 0 },       /* kBarBg    black */
    { 0, 0, 0 },       /* kBtnBg    black */
    { 255, 255, 255 }, /* kBorder   white */
    { 255, 255, 255 }, /* kBorder2  white */
    { 255, 255, 255 }, /* kText     white */
    { 255, 255, 0 },   /* kMuted    yellow (help/notes) */
    { 255, 255, 0 },   /* kHandleText yellow */
    { 255, 255, 0 },   /* kGripText yellow */
    { 255, 255, 0 },   /* kAccent   yellow */
    { 0, 0, 0 },       /* kSurface  black */
    { 0, 0, 0 },       /* kAccentText black */
    { 0, 0, 0 },       /* kEditorBg black */
    { 255, 255, 255 }, /* kEditorText white */
    { 255, 255, 255 }, /* kEditorBorder white */
};
/* Recolor every Button under root (menu bar tops, virtual
 * keys); sticky keys are recolored afterwards by
 * UpdateStickyVisuals. */
void ThemeButtons(Windows::UI::Xaml::DependencyObject^ root,
                  Windows::UI::Xaml::Media::SolidColorBrush^ bg,
                  Windows::UI::Xaml::Media::SolidColorBrush^ fg,
                  Windows::UI::Xaml::Media::SolidColorBrush^ border,
                  double thickness) {
    using namespace Windows::UI::Xaml;
    int n = Media::VisualTreeHelper::GetChildrenCount(root);
    for (int i = 0; i < n; i++) {
        auto child = Media::VisualTreeHelper::GetChild(root, i);
        auto btn = dynamic_cast<Controls::Button^>(child);
        if (btn) {
            btn->Background = bg;
            btn->Foreground = fg;
            btn->BorderBrush = border;
            btn->BorderThickness = Thickness(thickness);
        }
        ThemeButtons(child, bg, fg, border, thickness);
    }
}
} /* namespace */

Windows::UI::Xaml::Media::SolidColorBrush^ MainPage::ThemeBrush(
        int role) {
    const ThemeColor& c = (theme_ == 1 ? kLightColors
                           : theme_ == 2 ? kHighContrastColors
                                         : kDarkColors)[role];
    return ref new Windows::UI::Xaml::Media::SolidColorBrush(
        Windows::UI::ColorHelper::FromArgb(255, c.r, c.g, c.b));
}

void MainPage::UpdateThemeMenuChecks() {
    if (themeDarkItem_) themeDarkItem_->IsChecked = theme_ == 0;
    if (themeLightItem_) themeLightItem_->IsChecked = theme_ == 1;
    if (themeHighContrastItem_)
        themeHighContrastItem_->IsChecked = theme_ == 2;
}

void MainPage::ApplyTheme() {
    /* patch47: high contrast rides on the dark default-control
     * style (white glyphs) with explicit colors on top. */
    RequestedTheme = theme_ == 1
        ? Windows::UI::Xaml::ElementTheme::Light
        : theme_ == 2 ? Windows::UI::Xaml::ElementTheme::Dark
                      : Windows::UI::Xaml::ElementTheme::Default;
    auto panelBg = ThemeBrush(kPanelBg);
    auto floatBg = ThemeBrush(kFloatBg);
    auto barBg = ThemeBrush(kBarBg);
    auto btnBg = ThemeBrush(kBtnBg);
    auto border = ThemeBrush(kBorder);
    auto text = ThemeBrush(kText);
    auto muted = ThemeBrush(kMuted);
    /* patch47: thicker borders in high contrast. */
    double bt = theme_ == 2 ? 2.0 : 1.0;
    auto themeButton = [&](Windows::UI::Xaml::Controls::Button^ b) {
        if (!b) return;
        b->Background = btnBg;
        b->Foreground = text;
        b->BorderBrush = border;
        b->BorderThickness = Thickness(bt);
    };
    auto themeEditor = [&](Windows::UI::Xaml::Controls::Control^ c) {
        if (!c) return;
        c->Background = ThemeBrush(kEditorBg);
        c->Foreground = ThemeBrush(kEditorText);
        c->BorderBrush = ThemeBrush(kEditorBorder);
        c->BorderThickness = Thickness(bt);
        /* ComboBox items created once (create panel) must
         * follow theme switches too. */
        auto combo = dynamic_cast<Windows::UI::Xaml::Controls::ComboBox^>(c);
        if (combo) {
            for (unsigned i = 0; i < combo->Items->Size; i++) {
                auto item = dynamic_cast<
                    Windows::UI::Xaml::Controls::ComboBoxItem^>(
                    combo->Items->GetAt(i));
                if (item) item->Foreground = ThemeBrush(kEditorText);
            }
        }
    };
    /* Menu bar + status.  patch52: the bar is one root menu
     * button plus the status text. */
    MenuBarGrid->Background = barBg;
    Status->Foreground = text;
    themeButton(MenuButton);
    /* patch53: transient reveal-hint overlay. */
    MenuHint->Background = barBg;
    MenuHint->BorderBrush = border;
    MenuHint->BorderThickness = Thickness(bt);
    MenuHintText->Foreground = text;
    /* FlyoutBase.RequestedTheme is not in min 10586; flyouts follow page theme. */
    /* Virtual keyboard panel. */
    KeyboardFloat->Background = floatBg;
    KeyboardFloat->BorderBrush = border;
    KeyboardFloat->BorderThickness = Thickness(bt);
    KeyboardHandle->Background = btnBg;
    KeyboardHandleText->Foreground = ThemeBrush(kHandleText);
    themeButton(KeyboardDockButton); /* patch59 */
    KeyboardResizeGrip->Background = barBg;
    KeyboardGripText->Foreground = ThemeBrush(kGripText);
    ThemeButtons(KeyboardPanel, btnBg, text, border, bt);
    UpdateStickyVisuals();
    /* Touchpad panel. */
    TouchpadFloat->Background = floatBg;
    TouchpadFloat->BorderBrush = border;
    TouchpadFloat->BorderThickness = Thickness(bt);
    TouchpadHandle->Background = btnBg;
    TouchpadHandleText->Foreground = ThemeBrush(kHandleText);
    themeButton(TouchpadDockButton); /* patch59 */
    TouchpadSurface->Background = ThemeBrush(kSurface);
    TouchpadSurface->BorderBrush = ThemeBrush(kBorder2);
    TouchpadSurface->BorderThickness = Thickness(0, bt, 0, bt);
    TouchpadHintText->Foreground = muted;
    TouchpadResizeGrip->Background = barBg;
    TouchpadGripText->Foreground = ThemeBrush(kGripText);
    themeButton(MouseLeftButton);
    themeButton(MouseRightButton);
    /* Empty-disk creation panel. */
    CreatePanel->Background = panelBg;
    CreatePanel->BorderBrush = border;
    CreatePanel->BorderThickness = Thickness(bt);
    CreateHeader->Background = btnBg;
    CreateTitle->Foreground = text;
    CreateNameLabel->Foreground = text;
    CreateTypeLabel->Foreground = text;
    CreateFormatBox->Foreground = text;
    CreateMountBox->Foreground = text;
    CreateNote->Foreground = muted;
    themeEditor(CreateNameBox);
    themeEditor(CreateTypeBox);
    themeEditor(CreateDriveBox);
    themeButton(CreateCloseButton);
    themeButton(CreateOkButton);
    themeButton(CreateCancelButton);
    /* Drive/IDE info panel. */
    InfoPanel->Background = panelBg;
    InfoPanel->BorderBrush = border;
    InfoPanel->BorderThickness = Thickness(bt);
    InfoHeader->Background = btnBg;
    InfoTitle->Foreground = text;
    InfoText->Foreground = text;
    themeButton(InfoCloseButton);
    /* patch63: quick launch confirmation panel. */
    QuickPanel->Background = panelBg;
    QuickPanel->BorderBrush = border;
    QuickPanel->BorderThickness = Thickness(bt);
    QuickHeader->Background = btnBg;
    QuickTitle->Foreground = text;
    QuickFileText->Foreground = text;
    QuickNote->Foreground = muted;
    themeButton(QuickCloseButton);
    themeButton(QuickPrimaryButton);
    themeButton(QuickMountButton);
    themeButton(QuickCancelButton);
    /* Configuration tool (full screen). */
    ConfigPanel->Background = panelBg;
    ConfigPanel->BorderBrush = border;
    ConfigPanel->BorderThickness = Thickness(bt);
    ConfigTitle->Foreground = text;
    ConfigNote->Foreground = muted;
    ConfigSaveAllBox->Foreground = text;
    themeEditor(ConfigSearchBox);
    themeButton(ConfigCloseButton);
    themeButton(ConfigApplyButton);
    themeButton(ConfigSaveButton);
    themeButton(ConfigOpenFileButton);
    if (configOpen_) {
        /* Section buttons / property rows are code-generated;
         * rebuild them in the new colors, keeping edits. */
        HarvestConfigEditors();
        BuildConfigSections();
        BuildConfigProps();
    }
}

/* ---- patch32: upstream DOSBox-X menu bar ------------------------------
 * Structure/labels mirror upstream src/gui/menu.cpp def_menu_*
 * arrays and contrib/translations/ja/ja_JP.lng :MENU: labels
 * (2025.02.01 Japanese UI).  Items with a Tag action are wired in
 * OnMenuAction; items with nullptr are shown disabled (not yet
 * implemented in the UWP frontend -- see patch32 README).
 * Existing UWP features moved: image open/BOOT -> ドライブ,
 * config file -> メイン (設定ツール), sound device -> サウンド,
 * virtual keyboard/touchpad -> メイン.
 * patch52 (yu request): the ten top menus are no longer a row
 * of buttons; they are submenus of the single メニュー button
 * in the bar (MenuButton in XAML, colored by ApplyTheme).
 * Only the Top() helper changed -- every item below, its Tag
 * action and its check-sync member are unchanged. */
/* patch53: hide the menu bar now and briefly show how to get
 * it back.  Writes [sdl] showmenu=false through the same
 * Host_ConfigApply path as the video-menu toggle, so the
 * setting persists when the conf is saved and the toggle's
 * check state (synced from Host_VideoState) agrees.  Local
 * state is updated immediately so the bar collapses without
 * waiting for the state poll, and so the top-edge reveal
 * (which no-ops while showMenu_ is true) works right away. */
void MainPage::HideMenuBarWithHint() {
    Host_ConfigApply("sdl", "showmenu", "false");
    showMenu_ = false;
    showMenuApplied_ = false;
    if (showMenuItem_) showMenuItem_->IsChecked = false;
    if (rootShowMenuItem_) rootShowMenuItem_->IsChecked = false;
    MenuBarGrid->Visibility =
        Windows::UI::Xaml::Visibility::Collapsed;
    MenuHint->Visibility =
        Windows::UI::Xaml::Visibility::Visible;
    menuHintUntilTick_ = GetTickCount64() + 3000;
    Host_VideoRequestState();
    UiLog(L"menu bar hidden; pointer at top edge reveals");
}

/* patch54fix: BuildMenuBar split into per-top-menu functions
 * (C1061: the single ~1300-line function exceeded MSVC's block
 * limit).  The former Sub/Sep/Item/Toggle lambdas are now member
 * helpers with identical bodies; item order, labels, Tag actions
 * and check-sync members are unchanged. */
Windows::Foundation::Collections::IVector<
        Windows::UI::Xaml::Controls::MenuFlyoutItemBase^>^
MainPage::MenuSub(Windows::Foundation::Collections::IVector<
        Windows::UI::Xaml::Controls::MenuFlyoutItemBase^>^ parent,
                  const wchar_t* text) {
    using namespace Windows::UI::Xaml::Controls;
    auto sub = ref new MenuFlyoutSubItem();
    sub->Text = Tr(text); /* patch64 */
    parent->Append(sub);
    return sub->Items;
}

void MainPage::MenuSep(Windows::Foundation::Collections::IVector<
        Windows::UI::Xaml::Controls::MenuFlyoutItemBase^>^ parent) {
    using namespace Windows::UI::Xaml::Controls;
    parent->Append(ref new MenuFlyoutSeparator());
}

Windows::UI::Xaml::Controls::MenuFlyoutItem^
MainPage::MenuItem(Windows::Foundation::Collections::IVector<
        Windows::UI::Xaml::Controls::MenuFlyoutItemBase^>^ parent,
                   const wchar_t* text, const wchar_t* action) {
    using namespace Windows::UI::Xaml::Controls;
    auto item = ref new MenuFlyoutItem();
    item->Text = Tr(text); /* patch64 */
    if (action) {
        item->Tag = ref new Platform::String(action);
        item->Click += ref new RoutedEventHandler(
            this, &MainPage::OnMenuAction);
    } else {
        item->IsEnabled = false;
    }
    parent->Append(item);
    return item;
}

Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem^
MainPage::MenuToggle(Windows::Foundation::Collections::IVector<
        Windows::UI::Xaml::Controls::MenuFlyoutItemBase^>^ parent,
                     const wchar_t* text, const wchar_t* action) {
    using namespace Windows::UI::Xaml::Controls;
    auto item = ref new ToggleMenuFlyoutItem();
    item->Text = Tr(text); /* patch64 */
    item->Tag = ref new Platform::String(action);
    item->Click += ref new RoutedEventHandler(
        this, &MainPage::OnMenuAction);
    parent->Append(item);
    return item;
}


void MainPage::BuildMenuBar() {
    using namespace Windows::UI::Xaml::Controls;
    auto rootFlyout = ref new MenuFlyout();
    MenuButton->Flyout = rootFlyout;
    auto rootItems = rootFlyout->Items;
    /* patch53 (yu request): hiding the bar used to require
     * digging into ビデオ -> メニューバー表示切替.  Put it at
     * the head of the root flyout; same [sdl] showmenu setting
     * (see the "hidemenu" action), so the video-menu toggle
     * and the saved conf stay in sync.
     * patch55 (yu request): toggle item instead of a one-way
     * "hide" item.  Checked = [sdl] showmenu on (bar shown
     * permanently); unchecked = off.  The check follows the
     * setting, not the actual visibility, so while the bar
     * is only temporarily revealed (top-edge tap/hover with
     * showmenu off) it stays unchecked, and tapping it then
     * turns showmenu back on.  Synced in HideMenuBarWithHint
     * and UpdateVideoMenuChecks like the video-menu toggle. */
    rootShowMenuItem_ = MenuToggle(rootItems,
        L"メニューバーを表示", L"hidemenu");
    rootShowMenuItem_->IsChecked = showMenu_;
    MenuSep(rootItems);
    BuildMenuMain(rootItems);
    BuildMenuCpu(rootItems);
    BuildMenuVideo(rootItems);
    BuildMenuSound(rootItems);
    BuildMenuDos(rootItems);
    BuildMenuDrive(rootItems);
    BuildMenuCapture(rootItems);
    BuildMenuDebug(rootItems);
    BuildMenuHelp(rootItems);
    BuildMenuExt(rootItems);
    /* Initial check states (persisted settings read in ctor). */
    UpdateSoundMenuChecks();
    if (virtualKeyboardItem_) virtualKeyboardItem_->IsChecked = virtualKeyboard_;
    if (touchpadItem_) touchpadItem_->IsChecked = touchpadMode_;
    UpdateThemeMenuChecks(); /* patch47 */
    UpdateLanguageMenuChecks(); /* patch64 */
    UpdateDataFolderMenu(); /* patch50 */
    for (int d = 0; d < 26; d++) { /* patch48 */
        if (driveFroItems_[d])
            driveFroItems_[d]->IsChecked = driveFro_[d];
        if (driveIroItems_[d])
            driveIroItems_[d]->IsChecked = driveIro_[d];
    }
}

void MainPage::BuildMenuMain(Windows::Foundation::Collections::IVector<Windows::UI::Xaml::Controls::MenuFlyoutItemBase^>^ rootItems) {
    using namespace Windows::UI::Xaml::Controls;
    { auto top = MenuSub(rootItems, L"メイン");
    MenuItem(top, L"設定ツール", L"config");
    MenuItem(top, L"設定ファイルを開く", L"configfile");
    MenuItem(top, L"マッパーエディター", nullptr);
    MenuSep(top);
    MenuItem(top, L"クイック起動...", L"quicklaunch"); /* patch63 */
    MenuItem(top, L"言語ファイルの読込み...", L"g71:lang");
    MenuItem(top, L"マッパーファイルの読込み...", nullptr);
    MenuSep(top);
    { auto s1_8 = MenuSub(top, L"特殊キーの送信");
    MenuItem(s1_8, L"Logo キーを送信", L"sendkey:winlogo");
    MenuItem(s1_8, L"Menu キーを送信", L"sendkey:winmenu");
    MenuItem(s1_8, L"Alt+Tabを送信", L"sendkey:alttab");
    MenuItem(s1_8, L"Send Alt+SysRq/PrtScr", L"sendkey:altsysrq");
    MenuItem(s1_8, L"Ctrl+Escを送信", L"sendkey:ctrlesc");
    MenuItem(s1_8, L"Ctrl+Breakを送信", L"sendkey:ctrlbreak");
    MenuItem(s1_8, L"Ctrl+Alt+Delを送信", L"sendkey:cad");
    MenuSep(s1_8);
    MenuItem(s1_8, L"Mapper \"特殊キーを送信\": Logo キー", L"sendkey:winlogo");
    MenuItem(s1_8, L"Mapper \"特殊キーを送信\": Menu キー", L"sendkey:winmenu");
    MenuItem(s1_8, L"Mapper \"特殊キーを送信\": Alt+Tab", L"sendkey:alttab");
    MenuItem(s1_8, L"Mapper \"特殊キーを送信\": Ctrl+Esc", L"sendkey:ctrlesc");
    MenuItem(s1_8, L"Mapper \"特殊キーを送信\": Ctrl+Break", L"sendkey:ctrlbreak");
    MenuItem(s1_8, L"Mapper \"特殊キーを送信\": Ctrl+Alt+Del", L"sendkey:cad");
    }
    { auto s1_24 = MenuSub(top, L"ホスト・キーの選択");
    /* patch54: hostkeyalt 1/2/3/0 (upstream MainHostKey).
     * The mapper editor is excluded, so the frontend binds
     * host+F5 = copy all, host+F6 = paste (upstream mapper
     * defaults copyall=Mod1+F5, paste=Mod1+F6); mapper-defined
     * (0) leaves F5/F6 to the guest. */
    g_hostKeyItems.clear();
    auto HostKeyToggle = [&](const wchar_t* text,
                             const wchar_t* action,
                             const char* value) {
        CpuMenuToggle t;
        t.value = value;
        t.item = MenuToggle(s1_24, text, action);
        g_hostKeyItems.push_back(t);
    };
    HostKeyToggle(L"Ctrl+Alt", L"hostkey:1", "1");
    HostKeyToggle(L"Ctrl+Shift", L"hostkey:2", "2");
    HostKeyToggle(L"Alt+Shift", L"hostkey:3", "3");
    MenuSep(s1_24);
    HostKeyToggle(L"マッパー設定値", L"hostkey:0", "0");
    }
    { auto s1_31 = MenuSub(top, L"クリップボード共有設定");
    /* patch54: upstream SharedClipboard wired through the
     * core clipboard engine (misc/clipboard.cpp) + Win32
     * clipboard shim cache + UWP clipboard mirror.  Checks
     * sync from Host_SoundClipState. */
    quickEditItem_ = MenuToggle(
        s1_31, L"クイック編集: 選択時コピーとテキスト貼付け",
        L"clip:quickedit");
    g_clipButtonItems.clear();
    auto ClipButtonToggle = [&](const wchar_t* text,
                                const wchar_t* action,
                                const char* value) {
        CpuMenuToggle t;
        t.value = value;
        t.item = MenuToggle(s1_31, text, action);
        g_clipButtonItems.push_back(t);
    };
    ClipButtonToggle(L"マウス右クリックにより", L"clipbutton:3", "3");
    ClipButtonToggle(L"マウス中クリックにより", L"clipbutton:2", "2");
    ClipButtonToggle(L"カーソルキーにより (Home=開始, End=終了)",
                     L"clipbutton:4", "4");
    MenuSep(s1_31);
    clipDeviceItem_ = MenuToggle(
        s1_31, L"DOS のクリップボードアクセスを許可",
        L"clip:device");
    clipDosApiItem_ = MenuToggle(
        s1_31, L"DOS のアプリケーション用clipboard APIの使用を許可",
        L"clip:dosapi");
    clipBiosPasteItem_ = MenuToggle(
        s1_31, L"クリップボードの貼り付けにBIOS ファンクションを使用",
        L"clip:bios");
    MenuSep(s1_31);
    MenuItem(s1_31, L"DOS画面上のテキストをすべてコピー",
         L"clip:copyall");
    MenuItem(s1_31, L"クリップボードからの貼り付け", L"clip:paste");
    MenuItem(s1_31, L"クリップボードからの貼り付けを停止",
         L"clip:pastestop");
    }
    MenuSep(top);
    MenuToggle(top, L"Capture keyboard", L"g71:capkb");
    MenuToggle(top, L"マウスをキャプチャ", L"g71:capmouse"); /* UWP touchpad moved to 拡張設定 (yu 2026-12-20) */
    MenuToggle(top, L"マウスを自動ロック", L"g71:autolock");
    { auto s1_49 = MenuSub(top, L"マウスホイールの動作");
    MenuToggle(s1_49, L"カーソル上下に変換", L"g71:wheel:1");
    MenuToggle(s1_49, L"カーソル左右に変換", L"g71:wheel:2");
    MenuToggle(s1_49, L"PgUp/PgDn キーに変換", L"g71:wheel:3");
    MenuToggle(s1_49, L"Ctrl+カーソル上下に変換", L"g71:wheel:4");
    MenuToggle(s1_49, L"Ctrl+カーソル左右に変換", L"g71:wheel:5");
    MenuToggle(s1_49, L"Ctrl+PgUp/PgDn キーに変換", L"g71:wheel:6");
    MenuToggle(s1_49, L"Ctrl+W/Z キーに変換", L"g71:wheel:7");
    MenuSep(s1_49);
    MenuToggle(s1_49, L"ホイール動作をキーに変換しない", L"g71:wheel:0");
    MenuToggle(s1_49, L"ゲストシステムにも適用", L"g71:wheelguest");
    }
    MenuSep(top);
    MenuToggle(top, L"常に手前", L"g71:ontop");
    pauseItem_ = MenuToggle(top, L"一時停止", L"pause");
    MenuToggle(top, L"一時停止(割込みは有効)", L"g71:pauseints");
    MenuSep(top);
    MenuItem(top, L"仮想マシンのリセット", L"vmreset");
    MenuItem(top, L"ゲスト・システムのリセット", L"guestreset");
    MenuItem(top, L"APM電源ボタン", L"apmpower");
    MenuSep(top);
    MenuItem(top, L"DOSBox-X インスタンスを再起動", L"restartinst");
    MenuItem(top, L"設定ファイルを用いて DOSBox-X を再起動 ...", L"restartconf");
    MenuSep(top);
    MenuItem(top, L"DOSBox-Xを終了する", L"exit");
    }
}

void MainPage::BuildMenuCpu(Windows::Foundation::Collections::IVector<Windows::UI::Xaml::Controls::MenuFlyoutItemBase^>^ rootItems) {
    using namespace Windows::UI::Xaml::Controls;
    { auto top = MenuSub(rootItems, L"CPU");
    /* patch35: def_menu_cpu wired.  スピードロックの切替
     * (mapper_speedlock) is a hold-key mapper action upstream,
     * not in def_menu_cpu; it stays disabled (ターボ covers the
     * toggle use). */
    turboItem_ = MenuToggle(top, L"ターボ (Fast Forward)", L"turbo");
    MenuToggle(top, L"スピードロックの切替", L"g71:speedlock");
    MenuItem(top, L"通常の速度", L"speednorm");
    MenuItem(top, L"スピード:増", L"speedup");
    MenuItem(top, L"スピード:減", L"slowdown");
    MenuSep(top);
    MenuItem(top, L"サイクル:増", L"cycleup");
    MenuItem(top, L"サイクル:減", L"cycledown");
    { auto s1_86 = MenuSub(top, L"CPU スピード調整");
    MenuItem(s1_86, L"8088 XT 4.77MHz (～240 サイクル)", L"cycles:240");
    MenuItem(s1_86, L"286 8MHz (～750 サイクル)", L"cycles:750");
    MenuItem(s1_86, L"286 12MHz (～1510 サイクル)", L"cycles:1510");
    MenuItem(s1_86, L"286 25MHz (～3300 サイクル)", L"cycles:3300");
    MenuItem(s1_86, L"386DX 25MHz (～4595 サイクル)", L"cycles:4595");
    MenuItem(s1_86, L"386DX 33MHz (～6075 サイクル)", L"cycles:6075");
    MenuItem(s1_86, L"486DX 33MHz (～12010 サイクル)", L"cycles:12010");
    MenuItem(s1_86, L"486DX2 66MHz (～23880 サイクル)", L"cycles:23880");
    MenuItem(s1_86, L"486DX4 100MHz (～33445 サイクル)", L"cycles:33445");
    MenuItem(s1_86, L"486DX5 133MHz (～47810 サイクル)", L"cycles:47810");
    MenuItem(s1_86, L"Pentium 60MHz (～31545 サイクル)", L"cycles:32090");
    MenuItem(s1_86, L"Pentium 66MHz (～35620 サイクル)", L"cycles:35620");
    MenuItem(s1_86, L"Pentium 75MHz (～43500 サイクル)", L"cycles:40072");
    MenuItem(s1_86, L"Pentium 90MHz (～52000 サイクル)", L"cycles:48087");
    MenuItem(s1_86, L"Pentium 100MHz (～60000 サイクル)", L"cycles:53430");
    MenuItem(s1_86, L"Pentium 120MHz (～74000 サイクル)", L"cycles:64180");
    MenuItem(s1_86, L"Pentium 133MHz (～80000 サイクル)", L"cycles:71240");
    MenuItem(s1_86, L"Pentium 166MHz MMX (～97240 サイクル)", L"cycles:95548");
    MenuItem(s1_86, L"Pentium 200MHz MMX (~114657 cycles)", L"cycles:114657");
    MenuItem(s1_86, L"AMD K6 200MHz (～130000 サイクル)", L"cycles:130000");
    MenuItem(s1_86, L"AMD K6-2 300MHz (～193000 サイクル)", L"cycles:193000");
    MenuItem(s1_86, L"AMD Athlon 600MHz (~306000 サイクル)", L"cycles:306000");
    MenuItem(s1_86, L"Pentium III 866MHz EB (~407000 サイクル)", L"cycles:407000");
    }
    MenuItem(top, L"サイクルを編集", L"editcycles");
    MenuSep(top);
    { auto s1_113 = MenuSub(top, L"CPU コア");
    /* mapper_cycauto: label follows state (AUTO_CYCLE_*). */
    autoCycleItem_ = MenuToggle(s1_113, L"自動サイクル設定", L"cycauto");
    MenuSep(s1_113);
    /* core=auto/dynamic need the JIT, which UWP forbids
     * (patch23: core=normal forced after the Win3.1 crash);
     * auto is therefore not offered and dynamic stays disabled.
     * normal/simple/full are interpreters and switch live via
     * [cpu] core (upstream CPU_Toggle*Core). */
    g_cpuCoreItems.clear();
    auto CoreItem = [&](const wchar_t* text, const char* value) {
        auto item = MenuToggle(s1_113, text,
            (L"core:" + FromAnsi(value))->Data());
        CpuMenuToggle t; t.value = value; t.item = item;
        g_cpuCoreItems.push_back(t);
    };
    CoreItem(L"オート (テスト・JITで落ちる可能性)", "auto");
    CoreItem(L"標準コア", "normal");
    CoreItem(L"ダイナミックコア (dynamic_x86・テスト)", "dynamic_x86");
    CoreItem(L"ダイナミックコア (dynamic_rec・テスト)", "dynamic_rec");
    CoreItem(L"簡易コア", "simple");
    CoreItem(L"完全コア", "full");
    }
    { auto s1_121 = MenuSub(top, L"CPU タイプ");
    /* [cpu] cputype values (dosbox.cpp cputype_values); upstream
     * menu omits pentium_4, so we do too. */
    g_cpuTypeItems.clear();
    auto TypeItem = [&](const wchar_t* text, const char* value) {
        auto item = MenuToggle(s1_121, text,
            (L"cputype:" + FromAnsi(value))->Data());
        CpuMenuToggle t; t.value = value; t.item = item;
        g_cpuTypeItems.push_back(t);
    };
    TypeItem(L"オート", "auto");
    MenuSep(s1_121);
    TypeItem(L"8086", "8086");
    TypeItem(L"8086 (プリフェッチ有)", "8086_prefetch");
    TypeItem(L"80186", "80186");
    TypeItem(L"80186 (プリフェッチ有)", "80186_prefetch");
    TypeItem(L"286", "286");
    TypeItem(L"286 (プリフェッチ有)", "286_prefetch");
    TypeItem(L"386", "386");
    TypeItem(L"386 (プリフェッチ有)", "386_prefetch");
    TypeItem(L"486 (旧)", "486old");
    TypeItem(L"486 (旧(プリフェッチ有))", "486old_prefetch");
    TypeItem(L"486", "486");
    TypeItem(L"486 (プリフェッチ有)", "486_prefetch");
    TypeItem(L"Pentium", "pentium");
    TypeItem(L"Pentium MMX", "pentium_mmx");
    TypeItem(L"Pentium Pro", "ppro_slow");
    TypeItem(L"Pentium II", "pentium_ii");
    TypeItem(L"Pentium III", "pentium_iii");
    MenuSep(s1_121);
    TypeItem(L"実験用 CPU", "experimental");
    }
    Host_CpuRequestState(); /* initial checks via OnTick poll */
    }
}

void MainPage::BuildMenuVideo(Windows::Foundation::Collections::IVector<Windows::UI::Xaml::Controls::MenuFlyoutItemBase^>^ rootItems) {
    using namespace Windows::UI::Xaml::Controls;
    { auto top = MenuSub(rootItems, L"ビデオ");
    /* patch39: def_menu_video wired.  Config-backed items go
     * through Host_ConfigApply ([render]/[sdl]/[video]/[vsync]/
     * [dosbox], emulator thread) and their checks sync from
     * Host_VideoState in OnTick.  Frontend items (aspect
     * letterbox, overscan border, integer scaler, rotation,
     * menu-bar visibility, transparency, title, FPS status)
     * apply in UpdateVideoMenuChecks/UpdateScreenRect.
     * Still disabled: output backends other than Surface,
     * advanced scalers, TTF, 3dfx, shader/font pickers
     * (excluded components; see patch39 README).  PC-98
     * options wired in patch66 (live globals via
     * Host_MenuAction 59, checks from Host_VideoState). */
    auto VideoToggle = [&](std::vector<CpuMenuToggle>& list,
                           Windows::Foundation::Collections::IVector<
                               MenuFlyoutItemBase^>^ parent,
                           const wchar_t* text, const wchar_t* action,
                           const char* value) {
        auto item = MenuToggle(parent, text, action);
        CpuMenuToggle t; t.value = value; t.item = item;
        list.push_back(t);
        return item;
    };
    { auto s1_146 = MenuSub(top, L"画面キャプチャ制御");
    /* [video] prevent capture: none/blank/invisible.  The value
     * is stored/applied in the core (CheckPreventCap), but UWP
     * has no SetWindowDisplayAffinity equivalent and GetHWND()
     * is NULL in this frontend, so capture exclusion itself
     * cannot take effect; status says so when picked. */
    g_prevcapItems.clear();
    VideoToggle(g_prevcapItems, s1_146, L"許可",
                L"prevcap:none", "none");
    VideoToggle(g_prevcapItems, s1_146, L"空白を表示",
                L"prevcap:blank", "blank");
    VideoToggle(g_prevcapItems, s1_146, L"不可視にする",
                L"prevcap:invisible", "invisible");
    }
    { auto s1_151 = MenuSub(top, L"アスペクト比");
    /* [render] aspect_ratio.  0:0 (default) displays as 4:3 and
     * checks 4:3, mirroring upstream aspect_ratio_menu(). */
    g_ratioItems.clear();
    VideoToggle(g_ratioItems, s1_151, L"1:1", L"ratio:1:1", "1:1");
    VideoToggle(g_ratioItems, s1_151, L"3:2", L"ratio:3:2", "3:2");
    VideoToggle(g_ratioItems, s1_151, L"4:3", L"ratio:4:3", "4:3");
    VideoToggle(g_ratioItems, s1_151, L"16:9", L"ratio:16:9", "16:9");
    VideoToggle(g_ratioItems, s1_151, L"16:10", L"ratio:16:10", "16:10");
    VideoToggle(g_ratioItems, s1_151, L"18:10", L"ratio:18:10", "18:10");
    MenuSep(s1_151);
    VideoToggle(g_ratioItems, s1_151, L"元の比率",
                L"ratio:-1:-1", "-1:-1");
    MenuItem(s1_151, L"セット比率", L"ratioset");
    }
    aspectItem_ = MenuToggle(top, L"アスペクト比に合わせる", L"aspect");
    /* center_window: UWP has no window-position API. */
    MenuItem(top, L"ウィンドウ位置を中央にする", L"g71:center");
    /* highdpienable: upstream macOS SDL1 only; UWP DPI is
     * handled by the system. */
    MenuItem(top, L"高DPI有効", nullptr);
    MenuItem(top, L"ウィンドウサイズ初期化", L"resetsize");
    MenuSep(top);
    MenuItem(top, L"全画面表示との切替", L"fullscreen");
    showMenuItem_ = MenuToggle(top, L"メニューバー表示切替", L"togmenu");
    showDetailsItem_ = MenuToggle(top,
        L"FPS と RT スピードをタイトルバーに表示", L"showdetails");
    MenuSep(top);
    MenuItem(top, L"タイトルバーのテキストを設定する...", L"titletext");
    MenuItem(top, L"透明度を設定する...", L"transparency");
    { auto s1_174 = MenuSub(top, L"リフレッシュレートを調整する...");
    /* Upstream opens a rate dialog (vga_force_refresh_rate);
     * presets here, arg = Hz*100 via Host_MenuAction(17). */
    MenuItem(s1_174, L"解除 (自動)", L"refreshrate:0");
    MenuItem(s1_174, L"50 Hz", L"refreshrate:5000");
    MenuItem(s1_174, L"59.94 Hz", L"refreshrate:5994");
    MenuItem(s1_174, L"60 Hz", L"refreshrate:6000");
    MenuItem(s1_174, L"70 Hz", L"refreshrate:7000");
    MenuItem(s1_174, L"75 Hz", L"refreshrate:7500");
    }
    MenuSep(top);
    fscalerItem_ = MenuToggle(top, L"スケーラ強制使用", L"fscaler");
    { auto s1_176 = MenuSub(top, L"スケーラ");
    /* [render] scaler type.  normal/hardware Nx are frontend
     * integer scaling (UpdateScreenRect); the advanced scaler
     * blocks (advmame/hq/2xsai/tv/rgb/scan/gray/xBRZ) are not
     * in the core subset and stay disabled. */
    g_scalerItems.clear();
    VideoToggle(g_scalerItems, s1_176, L"なし (フィット)",
                L"scaler:none", "none");
    VideoToggle(g_scalerItems, s1_176, L"Normal 2x",
                L"scaler:normal2x", "normal2x");
    VideoToggle(g_scalerItems, s1_176, L"Normal 3x",
                L"scaler:normal3x", "normal3x");
    VideoToggle(g_scalerItems, s1_176, L"Normal 4x",
                L"scaler:normal4x", "normal4x");
    VideoToggle(g_scalerItems, s1_176, L"Normal 5x",
                L"scaler:normal5x", "normal5x");
    VideoToggle(g_scalerItems, s1_176, L"Hardware 2x",
                L"scaler:hardware2x", "hardware2x");
    VideoToggle(g_scalerItems, s1_176, L"Hardware 3x",
                L"scaler:hardware3x", "hardware3x");
    VideoToggle(g_scalerItems, s1_176, L"Hardware 4x",
                L"scaler:hardware4x", "hardware4x");
    VideoToggle(g_scalerItems, s1_176, L"Hardware 5x",
                L"scaler:hardware5x", "hardware5x");
    MenuSep(s1_176);
    MenuItem(s1_176, L"AdvMAME / HQ / 2xSaI 等", nullptr);
    MenuItem(s1_176, L"xBRZ", nullptr);
    }
    { auto s1_178 = MenuSub(top, L"出力");
    /* Frontend output is fixed: BGRA framebuffer ->
     * WriteableBitmap (Surface equivalent).  Direct3D/OpenGL/
     * TTF/GameLink/Metal backends are excluded components. */
    surfaceItem_ = MenuToggle(s1_178, L"Surface", L"output:surface");
    MenuItem(s1_178, L"Direct3D", nullptr);
    MenuItem(s1_178, L"output_direct3d11", nullptr);
    MenuItem(s1_178, L"OpenGL", nullptr);
    MenuItem(s1_178, L"OpenGL nearest", nullptr);
    MenuItem(s1_178, L"OpenGL perfect", nullptr);
    MenuItem(s1_178, L"TrueTypeフォント", nullptr);
    MenuItem(s1_178, L"Game Link", nullptr);
    MenuItem(s1_178, L"output_metal", nullptr);
    MenuSep(s1_178);
    doublescanItem_ = MenuToggle(s1_178, L"ダブルスキャン",
                             L"doublescan");
    /* doublebuf: SDL1 fullscreen double buffering; the UWP
     * compositor always double-buffers. */
    MenuItem(s1_178, L"ダブル・バッファ (全画面表示)", nullptr);
    modeswitchItem_ = MenuToggle(s1_178, L"Modeswitch", L"modeswitch");
    }
    { auto s1_193 = MenuSub(top, L"垂直同期");
    /* [vsync] vsyncmode, applied live (Host_MenuAction 16). */
    g_vsyncItems.clear();
    VideoToggle(g_vsyncItems, s1_193, L"入", L"vsync:1", "on");
    VideoToggle(g_vsyncItems, s1_193, L"強制", L"vsync:2", "force");
    VideoToggle(g_vsyncItems, s1_193, L"ホスト", L"vsync:3", "host");
    VideoToggle(g_vsyncItems, s1_193, L"切", L"vsync:0", "off");
    MenuSep(s1_193);
    MenuItem(s1_193, L"同期レートを設定", L"vsyncrate");
    }
    MenuSep(top);
    { auto s1_202 = MenuSub(top, L"オーバースキャン");
    /* [sdl] overscan 0..10: frontend border (DIP) in the VGA
     * overscan color, like upstream surface output. */
    g_overscanItems.clear();
    VideoToggle(g_overscanItems, s1_202, L"切",
                L"overscan:0", "0");
    for (int i = 1; i <= 10; i++) {
        /* value pointers must outlive the menu: use literals */
        static const char* kNums[11] = {
            "0","1","2","3","4","5","6","7","8","9","10" };
        VideoToggle(g_overscanItems, s1_202,
                    (i.ToString())->Data(),
                    (L"overscan:" + i.ToString())->Data(),
                    kNums[i]);
    }
    }
    { auto s1_215 = MenuSub(top, L"フレームスキップ");
    /* [render] frameskip 0..10 (host_render RENDER_StartUpdate). */
    g_frameskipItems.clear();
    VideoToggle(g_frameskipItems, s1_215, L"切",
                L"frameskip:0", "0");
    for (int i = 1; i <= 10; i++) {
        static const char* kNums[11] = {
            "0","1","2","3","4","5","6","7","8","9","10" };
        VideoToggle(g_frameskipItems, s1_215,
                    (i.ToString() + L"フレーム")->Data(),
                    (L"frameskip:" + i.ToString())->Data(),
                    kNums[i]);
    }
    }
    { auto s1_228 = MenuSub(top, L"テキスト・モード");
    MenuItem(s1_228, L"スクリーンを消去", L"clearscreen");
    char9Item_ = MenuToggle(s1_228, L"9ピクセル 幅広フォントを許可",
                        L"char9");
    MenuSep(s1_228);
    MenuItem(s1_228, L"強調: 背景色", L"textbg");
    MenuItem(s1_228, L"強調: テキスト点滅", L"textblink");
    MenuSep(s1_228);
    MenuItem(s1_228, L"スクリーン: 80 カラム x 25 行", L"lines:0");
    MenuItem(s1_228, L"スクリーン: 80 カラム x 43 行", L"lines:1");
    MenuItem(s1_228, L"スクリーン: 80 カラム x 50 行", L"lines:2");
    MenuItem(s1_228, L"スクリーン: 80 カラム x 60 行", L"lines:3");
    MenuItem(s1_228, L"スクリーン: 132 カラム x 25 行", L"lines:4");
    MenuItem(s1_228, L"スクリーン: 132 カラム x 43 行", L"lines:5");
    MenuItem(s1_228, L"スクリーン: 132 カラム x 50 行", L"lines:6");
    MenuItem(s1_228, L"スクリーン: 132 カラム x 60 行", L"lines:7");
    }
    { auto s1_244 = MenuSub(top, L"TTFオプション");
    MenuItem(s1_244, L"TTFフォントサイズ: 拡大", nullptr);
    MenuItem(s1_244, L"TTFフォントサイズ: 縮小", nullptr);
    MenuItem(s1_244, L"TTFカラースキームをリセット", nullptr);
    MenuSep(s1_244);
    MenuItem(s1_244, L"太字をTTFで表示", nullptr);
    MenuItem(s1_244, L"斜体をTTFで表示", nullptr);
    MenuItem(s1_244, L"下線をTTFで表示", nullptr);
    MenuItem(s1_244, L"打ち消し線をTTFで表示", nullptr);
    MenuSep(s1_244);
    MenuItem(s1_244, L"TTF ワードプロセッサー: なし", nullptr);
    MenuItem(s1_244, L"TTF ワードプロセッサー: WordPerfect", nullptr);
    MenuItem(s1_244, L"TTF ワードプロセッサー: WordStar", nullptr);
    MenuItem(s1_244, L"TTF ワードプロセッサー: XyWrite", nullptr);
    MenuItem(s1_244, L"TTF ワードプロセッサー: FastEdit", nullptr);
    MenuSep(s1_244);
    MenuItem(s1_244, L"TTFでカーソル点滅を表示", nullptr);
    MenuItem(s1_244, L"テキストを右から左に表示", nullptr);
    MenuItem(s1_244, L"現在のTTFフォントを印刷に使用", nullptr);
    MenuSep(s1_244);
    MenuToggle(s1_244, L"CJK: DBCS/SBCS モードを切替", L"g71:cjk:0");
    MenuToggle(s1_244, L"CJK: 罫線文字を自動検出", L"g71:cjk:1");
    MenuToggle(s1_244, L"CJK: 日本語半角カナ文字を使用", L"g71:cjk:2");
    MenuToggle(s1_244, L"CJK: 拡張漢字セットを有効にする", L"g71:extcharset");
    }
    { auto s1_269 = MenuSub(top, L"PC-98 オプション");
    /* patch66: upstream def_menu_video_pc98 wired.  Actions
     * pc98:<arg> go to Host_MenuAction(59, arg) (see
     * host_disk.cpp); checks/enable sync from the pc98*
     * Host_VideoState fields in UpdateVideoMenuChecks.
     * Upstream enables these only in PC-98 mode
     * (sdlmain.cpp .enable(IS_PC98_ARCH)); mirrored there. */
    g_pc98Items.clear();
    g_pc98PitItems.clear();
    g_pc98ClearItems.clear();
    VideoToggle(g_pc98Items, s1_269,
                L"USキーボードレイアウトを使用",
                L"pc98:0", "pc98uskb");
    VideoToggle(g_pc98Items, s1_269,
                L"200-ライン スキャンライン効果有効",
                L"pc98:1", "pc98scanline");
    VideoToggle(g_pc98Items, s1_269,
                L"GDCのグラフィック分割領域を4つに拡張",
                L"pc98:2", "pc984parts");
    VideoToggle(g_pc98Items, s1_269, L"5MHz GDC クロック",
                L"pc98:3", "pc985mhzgdc");
    MenuSep(s1_269);
    VideoToggle(g_pc98PitItems, s1_269,
                L"システムクロック8MHz系", L"pc98:4", "4");
    VideoToggle(g_pc98PitItems, s1_269,
                L"システムクロック5MHz系", L"pc98:5", "5");
    MenuSep(s1_269);
    VideoToggle(g_pc98Items, s1_269, L"EGC有効",
                L"pc98:6", "pc98egc");
    VideoToggle(g_pc98Items, s1_269, L"GRCG有効",
                L"pc98:7", "pc98grcg");
    VideoToggle(g_pc98Items, s1_269, L"アナログディスプレイ",
                L"pc98:8", "pc98analog");
    VideoToggle(g_pc98Items, s1_269, L"アナログ256色表示",
                L"pc98:9", "pc98analog256");
    VideoToggle(g_pc98Items, s1_269,
                L"ユーザ定義文字数(188以上)有効",
                L"pc98:10", "pc98188");
    MenuSep(s1_269);
    g_pc98ClearItems.push_back(MenuItem(
        s1_269, L"テキスト・レイヤーの消去", L"pc98:11"));
    g_pc98ClearItems.push_back(MenuItem(
        s1_269, L"グラフィックス・レイヤーの消去",
        L"pc98:12"));
    }
    { auto s1_287 = MenuSub(top, L"3dfxエミュレーション");
    MenuItem(s1_287, L"内部 Voodoo カード", nullptr);
    MenuItem(s1_287, L"Glide をパススルー", nullptr);
    }
    MenuSep(top);
    MenuItem(top, L"Direct3D ピクセルシェーダの選択...", nullptr);
    MenuItem(top, L"OpenGL(GLSL)シェーダの選択...", nullptr);
    MenuItem(top, L"TrueTypeフォント(TTF/OTF)の選択...", nullptr);
    MenuSep(top);
    /* UWP追加: machine / video memory / rotation.  Upstream has
     * no machine menu (config tool only); [dosbox] machine is
     * OnlyAtStart and [video] vmemsize is WhenIdle, so both
     * status-warn that a restart/reset is needed, matching the
     * config tool [要再起動]/[アイドル時に反映] marks.
     * patch66: PC-98 added (core files restored); FM Towns
     * remains omitted (excluded); the full list stays
     * editable in the config tool. */
    { auto s1_300 = MenuSub(top, L"マシン (要再起動)");
    g_machineItems.clear();
    VideoToggle(g_machineItems, s1_300, L"SVGA S3 (svga_s3)",
                L"machine:svga_s3", "svga_s3");
    VideoToggle(g_machineItems, s1_300, L"SVGA S3 Trio64",
                L"machine:svga_s3trio64", "svga_s3trio64");
    VideoToggle(g_machineItems, s1_300, L"SVGA ET4000",
                L"machine:svga_et4000", "svga_et4000");
    VideoToggle(g_machineItems, s1_300, L"SVGA Paradise",
                L"machine:svga_paradise", "svga_paradise");
    VideoToggle(g_machineItems, s1_300, L"VESA (no LFB)",
                L"machine:vesa_nolfb", "vesa_nolfb");
    VideoToggle(g_machineItems, s1_300, L"VGAのみ (vgaonly)",
                L"machine:vgaonly", "vgaonly");
    VideoToggle(g_machineItems, s1_300, L"EGA",
                L"machine:ega", "ega");
    VideoToggle(g_machineItems, s1_300, L"CGA",
                L"machine:cga", "cga");
    VideoToggle(g_machineItems, s1_300, L"Hercules",
                L"machine:hercules", "hercules");
    VideoToggle(g_machineItems, s1_300, L"Tandy",
                L"machine:tandy", "tandy");
    VideoToggle(g_machineItems, s1_300, L"PCjr",
                L"machine:pcjr", "pcjr");
    VideoToggle(g_machineItems, s1_300, L"Amstrad",
                L"machine:amstrad", "amstrad");
    VideoToggle(g_machineItems, s1_300, L"MDA",
                L"machine:mda", "mda");
    VideoToggle(g_machineItems, s1_300, L"PC-98 (pc98)",
                L"machine:pc98", "pc98");
    MenuSep(s1_300);
    MenuItem(s1_300, L"その他 (設定ツール)...", L"machineedit");
    }
    { auto s1_301 = MenuSub(top, L"ビデオメモリ");
    g_vmemItems.clear();
    VideoToggle(g_vmemItems, s1_301, L"自動 (-1)",
                L"vmemsize:-1", "-1");
    VideoToggle(g_vmemItems, s1_301, L"512 KB (0)",
                L"vmemsize:0", "0");
    VideoToggle(g_vmemItems, s1_301, L"1 MB",
                L"vmemsize:1", "1");
    VideoToggle(g_vmemItems, s1_301, L"2 MB",
                L"vmemsize:2", "2");
    VideoToggle(g_vmemItems, s1_301, L"4 MB",
                L"vmemsize:4", "4");
    VideoToggle(g_vmemItems, s1_301, L"8 MB",
                L"vmemsize:8", "8");
    VideoToggle(g_vmemItems, s1_301, L"16 MB",
                L"vmemsize:16", "16");
    VideoToggle(g_vmemItems, s1_301, L"32 MB",
                L"vmemsize:32", "32");
    }
    { auto s1_302 = MenuSub(top, L"画面回転 (UWP追加)");
    g_rotationItems.clear();
    VideoToggle(g_rotationItems, s1_302, L"0°",
                L"rotation:0", "0");
    VideoToggle(g_rotationItems, s1_302, L"90°",
                L"rotation:90", "90");
    VideoToggle(g_rotationItems, s1_302, L"180°",
                L"rotation:180", "180");
    VideoToggle(g_rotationItems, s1_302, L"270°",
                L"rotation:270", "270");
    for (auto& t : g_rotationItems)
        if (t.item)
            t.item->IsChecked =
                rotation_ == _wtoi(FromAnsi(t.value)->Data());
    }
    Host_VideoRequestState(); /* initial checks via OnTick poll */
    }
}

void MainPage::BuildMenuSound(Windows::Foundation::Collections::IVector<Windows::UI::Xaml::Controls::MenuFlyoutItemBase^>^ rootItems) {
    using namespace Windows::UI::Xaml::Controls;
    { auto top = MenuSub(rootItems, L"サウンド");
    /* patch54: upstream def_menu_sound wired (mixer volume/
     * mute/swap via Host_MenuAction 39-44, info dialogs as
     * the patch42 info panel kinds 4-6). */
    MenuItem(top, L"ボリューム:上", L"volup");
    MenuItem(top, L"ボリューム:下", L"voldown");
    MenuSep(top);
    MenuItem(top, L"録音レベル:上", L"recvolup");
    MenuItem(top, L"録音レベル:下", L"recvoldown");
    MenuSep(top);
    MenuItem(top, L"音量ミキサのボリュームの表示", L"mixerinfo");
    MenuItem(top, L"Sound Blaster設定の表示", L"sbinfo");
    MenuItem(top, L"MIDI/OPLデバイス設定の表示", L"midiinfo");
    MenuSep(top);
    muteItem_ = MenuToggle(top, L"ミュート", L"mute");
    swapStereoItem_ = MenuToggle(top, L"音声の左右入替", L"swapstereo");
      MenuSep(top);
      { auto sd = MenuSub(top, L"サウンドデバイス");
        soundSb16Item_ = MenuToggle(sd, L"SB16", L"sound:sb16");
        soundSbPro2Item_ = MenuToggle(sd, L"SB Pro 2", L"sound:sbpro2");
        soundSb15Item_ = MenuToggle(sd, L"SB1.5", L"sound:sb1.5");
        soundNoneItem_ = MenuToggle(sd, L"なし", L"sound:none"); }
    }
}

void MainPage::BuildMenuDos(Windows::Foundation::Collections::IVector<Windows::UI::Xaml::Controls::MenuFlyoutItemBase^>^ rootItems) {
    using namespace Windows::UI::Xaml::Controls;
    { auto top = MenuSub(rootItems, L"DOS");
    /* patch41: def_menu_dos wired.  ver/lfn/ems and the toggles
     * go through Host_MenuAction 18-35 because [dos] has no
     * onpropchange -- upstream menu writes the globals live
     * (dos.version, enablelfn/uselfn, EMS restart, ...). */
    auto DosToggle = [&](std::vector<CpuMenuToggle>& list,
                         Windows::Foundation::Collections::IVector<MenuFlyoutItemBase^>^ parent,
                         const wchar_t* text, const wchar_t* action,
                         const char* value) {
        auto item = MenuToggle(parent, text, action);
        CpuMenuToggle t; t.value = value; t.item = item;
        list.push_back(t);
        return item;
    };
    { auto s1_317 = MenuSub(top, L"DOS バージョン戻り値");
    g_dosVerItems.clear();
    DosToggle(g_dosVerItems, s1_317, L"3.30", L"dosver:330", "330");
    DosToggle(g_dosVerItems, s1_317, L"5.00", L"dosver:500", "500");
    DosToggle(g_dosVerItems, s1_317, L"6.22", L"dosver:622", "622");
    DosToggle(g_dosVerItems, s1_317, L"7.10", L"dosver:710", "710");
    MenuSep(s1_317);
    MenuItem(s1_317, L"編集", L"dosveredit");
    }
    { auto s1_325 = MenuSub(top, L"長いファイル名(LFN)のサポート");
    g_dosLfnItems.clear();
    DosToggle(g_dosLfnItems, s1_325, L"DOSのバージョンに応じて自動設定", L"doslfn:-1", "-1");
    MenuSep(s1_325);
    DosToggle(g_dosLfnItems, s1_325, L"長いファイル名 エミュレーション有効", L"doslfn:1", "1");
    DosToggle(g_dosLfnItems, s1_325, L"長いファイル名 エミュレーション無効", L"doslfn:0", "0");
    }
    { auto s1_331 = MenuSub(top, L"ホストシステムのアプリケーション");
    dosWinAutorunItem_ = MenuToggle(s1_331, L"Windows のホスト上で実行する", L"doswinautorun");
    dosWinTranspathItem_ = MenuToggle(s1_331, L"パスをホストシステムパスに変換します", L"doswintranspath");
    dosWinWaitItem_ = MenuToggle(s1_331, L"可能であればアプリケーションを待つ", L"doswinwait");
    dosWinQuietItem_ = MenuToggle(s1_331, L"非表示モード(スタート時のメッセージを非表示)", L"doswinquiet");
    }
    MenuSep(top);
    { auto s1_338 = MenuSub(top, L"マウス エミュレーション");
    dosMouseItem_ = MenuToggle(s1_338, L"内部エミュレーション", L"dosmouse");
    dosMouseYItem_ = MenuToggle(s1_338, L"Y軸反転", L"dosmousey");
    MenuSep(s1_338);
    MenuItem(s1_338, L"感度", L"dosmousesens");
    }
    { auto s1_344 = MenuSub(top, L"拡張メモリ (EMS)");
    g_dosEmsItems.clear();
    DosToggle(g_dosEmsItems, s1_344, L"EMS エミュレーション:有効", L"dosems:0", "true");
    DosToggle(g_dosEmsItems, s1_344, L"EMS ボード エミュレーション", L"dosems:1", "emsboard");
    DosToggle(g_dosEmsItems, s1_344, L"EMM386 エミュレーション", L"dosems:2", "emm386");
    DosToggle(g_dosEmsItems, s1_344, L"EMS エミュレーション:無効", L"dosems:3", "false");
    }
    { auto smem = MenuSub(top, L"メモリ (UWP追加)"); /* not in def_menu_dos */
    dosXmsItem_ = MenuToggle(smem, L"XMS エミュレーション", L"dosxms");
    dosUmbItem_ = MenuToggle(smem, L"UMB サポート", L"dosumb");
    }
    { auto skbd = MenuSub(top, L"キーボード/国 (UWP追加)");
    MenuItem(skbd, L"キーボードレイアウト", L"doskeyboardlayout");
    MenuItem(skbd, L"国/コードページ", L"doscountry");
    MenuItem(skbd, L"カスタムコードページ", L"doscustomcodepage");
    }
    { auto sdosv = MenuSub(top, L"DOS/Vモード (UWP追加)"); /* patch49 */
    g_dosvItems.clear();
    DosToggle(g_dosvItems, sdosv, L"オフ", L"dosv:off", "off");
    DosToggle(g_dosvItems, sdosv, L"日本語 (jp)", L"dosv:jp", "jp");
    DosToggle(g_dosvItems, sdosv, L"韓国語 (ko)", L"dosv:ko", "ko");
    DosToggle(g_dosvItems, sdosv, L"簡体字中国語 (chs)", L"dosv:chs", "chs");
    DosToggle(g_dosvItems, sdosv, L"繁体字中国語 (cht)", L"dosv:cht", "cht");
    MenuSep(sdosv);
    MenuItem(sdosv, L"今すぐ再起動して反映", L"dosvrestart");
    MenuItem(sdosv, L"設定ツールで編集", L"dosvedit");
    }
    { auto s1_350 = MenuSub(top, L"ディスク転送速度を制限する");
    dosHddRateItem_ = MenuToggle(s1_350, L"ハードディスクのデータレートを制限する", L"doshddrate");
    dosFloppyRateItem_ = MenuToggle(s1_350, L"フロッピーディスクのデータレートを制限する", L"dosfloppyrate");
    }
    MenuSep(top);
    dosA20Item_ = MenuToggle(top, L"A20ゲート有効", L"dosa20");
    dosQuickRebootItem_ = MenuToggle(top, L"高速再起動を有効化", L"dosquickreboot");
    dosSyncTimeItem_ = MenuToggle(top, L"ホストの日時と同期", L"dossynctime");
    dosShellCmdItem_ = MenuToggle(top, L"オプションをコマンドとして設定", L"dosshellcmd");
    MenuSep(top);
    MenuItem(top, L"フロッピーを入替", L"dosswapfd");
    MenuItem(top, L"CD ドライブを入替", L"dosswapcd");
    MenuItem(top, L"フロッピーイメージの入替...", L"swapfdpick"); /* patch42 */
    MenuItem(top, L"CDイメージの入替...", L"swapcdpick");
    MenuSep(top);
    MenuItem(top, L"空ディスクのイメージを作成...", L"createimage");
    MenuItem(top, L"マウントされたドライブ番号を表示", L"drivenumbers");
    MenuItem(top, L"IDE ディスク・CD の状態を表示", L"idestatus");
    MenuItem(top, L"すべてのドライブを再スキャン", L"dosrescan");
    MenuSep(top);
    MenuItem(top, L"DOS テキスト画面を印刷", L"g71:print");
    MenuItem(top, L"改ページ送信", L"g71:formfeed");
    }
}

void MainPage::BuildMenuDrive(Windows::Foundation::Collections::IVector<Windows::UI::Xaml::Controls::MenuFlyoutItemBase^>^ rootItems) {
    using namespace Windows::UI::Xaml::Controls;
    { auto top = MenuSub(rootItems, L"ドライブ");
    BuildMenuDriveAM(top);
    BuildMenuDriveNZ(top);
    }
}

void MainPage::BuildMenuDriveAM(Windows::Foundation::Collections::IVector<Windows::UI::Xaml::Controls::MenuFlyoutItemBase^>^ top) {
    using namespace Windows::UI::Xaml::Controls;
    { auto s1_374 = MenuSub(top, L"A:");
      MenuItem(s1_374, L"ディスク/CDイメージをマウント", L"drivemount:A");
      MenuItem(s1_374, L"ディスクイメージからブート", L"driveboot:A");
      MenuItem(s1_374, L"ドライブのマウント解除", L"driveunmount:A");
      MenuItem(s1_374, L"フォルダをHDDでマウント", L"drivefolderhdd:A");
      MenuItem(s1_374, L"フォルダをCDでマウント", L"drivefoldercd:A");
      MenuItem(s1_374, L"フォルダをFDDでマウント", L"drivefolderfd:A");
      driveFroItems_[0] = MenuToggle(s1_374, L"オプション: フォルダを読み取り専用でマウント", L"drivefro:A"); /* patch48 */
      MenuItem(s1_374, L"フォルダへ書き戻し", L"drivewriteback:A"); /* patch48 */
      MenuItem(s1_374, L"書庫(ZIP/7Z)をマウント", L"drivearc:A");
      MenuItem(s1_374, L"複数ディスク/CDイメージをマウント", L"drivemulti:A");
      driveIroItems_[0] = MenuToggle(s1_374, L"オプション: イメージを読み取り専用でマウント", L"driveiro:A"); /* patch48 */
      MenuItem(s1_374, L"ドライブの再スキャン", L"driverescan:A");
      MenuItem(s1_374, L"ディスクの入替", L"driveswap:A");
      MenuItem(s1_374, L"ドライブ情報", L"driveinfo:A");
      MenuItem(s1_374, L"ドライブからブート", L"drivebootdrv:A"); /* patch48 */
      MenuItem(s1_374, L"ディスクイメージに保存", L"drivesaveimg:A");
    }
    { auto s1_388 = MenuSub(top, L"B:");
      MenuItem(s1_388, L"ディスク/CDイメージをマウント", L"drivemount:B");
      MenuItem(s1_388, L"ディスクイメージからブート", L"driveboot:B");
      MenuItem(s1_388, L"ドライブのマウント解除", L"driveunmount:B");
      MenuItem(s1_388, L"フォルダをHDDでマウント", L"drivefolderhdd:B");
      MenuItem(s1_388, L"フォルダをCDでマウント", L"drivefoldercd:B");
      MenuItem(s1_388, L"フォルダをFDDでマウント", L"drivefolderfd:B");
      driveFroItems_[1] = MenuToggle(s1_388, L"オプション: フォルダを読み取り専用でマウント", L"drivefro:B"); /* patch48 */
      MenuItem(s1_388, L"フォルダへ書き戻し", L"drivewriteback:B"); /* patch48 */
      MenuItem(s1_388, L"書庫(ZIP/7Z)をマウント", L"drivearc:B");
      MenuItem(s1_388, L"複数ディスク/CDイメージをマウント", L"drivemulti:B");
      driveIroItems_[1] = MenuToggle(s1_388, L"オプション: イメージを読み取り専用でマウント", L"driveiro:B"); /* patch48 */
      MenuItem(s1_388, L"ドライブの再スキャン", L"driverescan:B");
      MenuItem(s1_388, L"ディスクの入替", L"driveswap:B");
      MenuItem(s1_388, L"ドライブ情報", L"driveinfo:B");
      MenuItem(s1_388, L"ドライブからブート", L"drivebootdrv:B"); /* patch48 */
      MenuItem(s1_388, L"ディスクイメージに保存", L"drivesaveimg:B");
    }
    { auto s1_402 = MenuSub(top, L"C:");
      MenuItem(s1_402, L"ディスク/CDイメージをマウント", L"drivemount:C");
      MenuItem(s1_402, L"ディスクイメージからブート", L"driveboot:C");
      MenuItem(s1_402, L"ドライブのマウント解除", L"driveunmount:C");
      MenuItem(s1_402, L"フォルダをHDDでマウント", L"drivefolderhdd:C");
      MenuItem(s1_402, L"フォルダをCDでマウント", L"drivefoldercd:C");
      MenuItem(s1_402, L"フォルダをFDDでマウント", L"drivefolderfd:C");
      driveFroItems_[2] = MenuToggle(s1_402, L"オプション: フォルダを読み取り専用でマウント", L"drivefro:C"); /* patch48 */
      MenuItem(s1_402, L"フォルダへ書き戻し", L"drivewriteback:C"); /* patch48 */
      MenuItem(s1_402, L"書庫(ZIP/7Z)をマウント", L"drivearc:C");
      MenuItem(s1_402, L"複数ディスク/CDイメージをマウント", L"drivemulti:C");
      driveIroItems_[2] = MenuToggle(s1_402, L"オプション: イメージを読み取り専用でマウント", L"driveiro:C"); /* patch48 */
      MenuItem(s1_402, L"ドライブの再スキャン", L"driverescan:C");
      MenuItem(s1_402, L"ディスクの入替", L"driveswap:C");
      MenuItem(s1_402, L"ドライブ情報", L"driveinfo:C");
      MenuItem(s1_402, L"ドライブからブート", L"drivebootdrv:C"); /* patch48 */
      MenuItem(s1_402, L"ディスクイメージに保存", L"drivesaveimg:C");
    }
    { auto s1_416 = MenuSub(top, L"D:");
      MenuItem(s1_416, L"ディスク/CDイメージをマウント", L"drivemount:D");
      MenuItem(s1_416, L"ディスクイメージからブート", L"driveboot:D");
      MenuItem(s1_416, L"ドライブのマウント解除", L"driveunmount:D");
      MenuItem(s1_416, L"フォルダをHDDでマウント", L"drivefolderhdd:D");
      MenuItem(s1_416, L"フォルダをCDでマウント", L"drivefoldercd:D");
      MenuItem(s1_416, L"フォルダをFDDでマウント", L"drivefolderfd:D");
      driveFroItems_[3] = MenuToggle(s1_416, L"オプション: フォルダを読み取り専用でマウント", L"drivefro:D"); /* patch48 */
      MenuItem(s1_416, L"フォルダへ書き戻し", L"drivewriteback:D"); /* patch48 */
      MenuItem(s1_416, L"書庫(ZIP/7Z)をマウント", L"drivearc:D");
      MenuItem(s1_416, L"複数ディスク/CDイメージをマウント", L"drivemulti:D");
      driveIroItems_[3] = MenuToggle(s1_416, L"オプション: イメージを読み取り専用でマウント", L"driveiro:D"); /* patch48 */
      MenuItem(s1_416, L"ドライブの再スキャン", L"driverescan:D");
      MenuItem(s1_416, L"ディスクの入替", L"driveswap:D");
      MenuItem(s1_416, L"ドライブ情報", L"driveinfo:D");
      MenuItem(s1_416, L"ドライブからブート", L"drivebootdrv:D"); /* patch48 */
      MenuItem(s1_416, L"ディスクイメージに保存", L"drivesaveimg:D");
    }
    { auto s1_430 = MenuSub(top, L"E:");
      MenuItem(s1_430, L"ディスク/CDイメージをマウント", L"drivemount:E");
      MenuItem(s1_430, L"ディスクイメージからブート", L"driveboot:E");
      MenuItem(s1_430, L"ドライブのマウント解除", L"driveunmount:E");
      MenuItem(s1_430, L"フォルダをHDDでマウント", L"drivefolderhdd:E");
      MenuItem(s1_430, L"フォルダをCDでマウント", L"drivefoldercd:E");
      MenuItem(s1_430, L"フォルダをFDDでマウント", L"drivefolderfd:E");
      driveFroItems_[4] = MenuToggle(s1_430, L"オプション: フォルダを読み取り専用でマウント", L"drivefro:E"); /* patch48 */
      MenuItem(s1_430, L"フォルダへ書き戻し", L"drivewriteback:E"); /* patch48 */
      MenuItem(s1_430, L"書庫(ZIP/7Z)をマウント", L"drivearc:E");
      MenuItem(s1_430, L"複数ディスク/CDイメージをマウント", L"drivemulti:E");
      driveIroItems_[4] = MenuToggle(s1_430, L"オプション: イメージを読み取り専用でマウント", L"driveiro:E"); /* patch48 */
      MenuItem(s1_430, L"ドライブの再スキャン", L"driverescan:E");
      MenuItem(s1_430, L"ディスクの入替", L"driveswap:E");
      MenuItem(s1_430, L"ドライブ情報", L"driveinfo:E");
      MenuItem(s1_430, L"ドライブからブート", L"drivebootdrv:E"); /* patch48 */
      MenuItem(s1_430, L"ディスクイメージに保存", L"drivesaveimg:E");
    }
    { auto s1_444 = MenuSub(top, L"F:");
      MenuItem(s1_444, L"ディスク/CDイメージをマウント", L"drivemount:F");
      MenuItem(s1_444, L"ディスクイメージからブート", L"driveboot:F");
      MenuItem(s1_444, L"ドライブのマウント解除", L"driveunmount:F");
      MenuItem(s1_444, L"フォルダをHDDでマウント", L"drivefolderhdd:F");
      MenuItem(s1_444, L"フォルダをCDでマウント", L"drivefoldercd:F");
      MenuItem(s1_444, L"フォルダをFDDでマウント", L"drivefolderfd:F");
      driveFroItems_[5] = MenuToggle(s1_444, L"オプション: フォルダを読み取り専用でマウント", L"drivefro:F"); /* patch48 */
      MenuItem(s1_444, L"フォルダへ書き戻し", L"drivewriteback:F"); /* patch48 */
      MenuItem(s1_444, L"書庫(ZIP/7Z)をマウント", L"drivearc:F");
      MenuItem(s1_444, L"複数ディスク/CDイメージをマウント", L"drivemulti:F");
      driveIroItems_[5] = MenuToggle(s1_444, L"オプション: イメージを読み取り専用でマウント", L"driveiro:F"); /* patch48 */
      MenuItem(s1_444, L"ドライブの再スキャン", L"driverescan:F");
      MenuItem(s1_444, L"ディスクの入替", L"driveswap:F");
      MenuItem(s1_444, L"ドライブ情報", L"driveinfo:F");
      MenuItem(s1_444, L"ドライブからブート", L"drivebootdrv:F"); /* patch48 */
      MenuItem(s1_444, L"ディスクイメージに保存", L"drivesaveimg:F");
    }
    { auto s1_458 = MenuSub(top, L"G:");
      MenuItem(s1_458, L"ディスク/CDイメージをマウント", L"drivemount:G");
      MenuItem(s1_458, L"ディスクイメージからブート", L"driveboot:G");
      MenuItem(s1_458, L"ドライブのマウント解除", L"driveunmount:G");
      MenuItem(s1_458, L"フォルダをHDDでマウント", L"drivefolderhdd:G");
      MenuItem(s1_458, L"フォルダをCDでマウント", L"drivefoldercd:G");
      MenuItem(s1_458, L"フォルダをFDDでマウント", L"drivefolderfd:G");
      driveFroItems_[6] = MenuToggle(s1_458, L"オプション: フォルダを読み取り専用でマウント", L"drivefro:G"); /* patch48 */
      MenuItem(s1_458, L"フォルダへ書き戻し", L"drivewriteback:G"); /* patch48 */
      MenuItem(s1_458, L"書庫(ZIP/7Z)をマウント", L"drivearc:G");
      MenuItem(s1_458, L"複数ディスク/CDイメージをマウント", L"drivemulti:G");
      driveIroItems_[6] = MenuToggle(s1_458, L"オプション: イメージを読み取り専用でマウント", L"driveiro:G"); /* patch48 */
      MenuItem(s1_458, L"ドライブの再スキャン", L"driverescan:G");
      MenuItem(s1_458, L"ディスクの入替", L"driveswap:G");
      MenuItem(s1_458, L"ドライブ情報", L"driveinfo:G");
      MenuItem(s1_458, L"ドライブからブート", L"drivebootdrv:G"); /* patch48 */
      MenuItem(s1_458, L"ディスクイメージに保存", L"drivesaveimg:G");
    }
    { auto s1_472 = MenuSub(top, L"H:");
      MenuItem(s1_472, L"ディスク/CDイメージをマウント", L"drivemount:H");
      MenuItem(s1_472, L"ディスクイメージからブート", L"driveboot:H");
      MenuItem(s1_472, L"ドライブのマウント解除", L"driveunmount:H");
      MenuItem(s1_472, L"フォルダをHDDでマウント", L"drivefolderhdd:H");
      MenuItem(s1_472, L"フォルダをCDでマウント", L"drivefoldercd:H");
      MenuItem(s1_472, L"フォルダをFDDでマウント", L"drivefolderfd:H");
      driveFroItems_[7] = MenuToggle(s1_472, L"オプション: フォルダを読み取り専用でマウント", L"drivefro:H"); /* patch48 */
      MenuItem(s1_472, L"フォルダへ書き戻し", L"drivewriteback:H"); /* patch48 */
      MenuItem(s1_472, L"書庫(ZIP/7Z)をマウント", L"drivearc:H");
      MenuItem(s1_472, L"複数ディスク/CDイメージをマウント", L"drivemulti:H");
      driveIroItems_[7] = MenuToggle(s1_472, L"オプション: イメージを読み取り専用でマウント", L"driveiro:H"); /* patch48 */
      MenuItem(s1_472, L"ドライブの再スキャン", L"driverescan:H");
      MenuItem(s1_472, L"ディスクの入替", L"driveswap:H");
      MenuItem(s1_472, L"ドライブ情報", L"driveinfo:H");
      MenuItem(s1_472, L"ドライブからブート", L"drivebootdrv:H"); /* patch48 */
      MenuItem(s1_472, L"ディスクイメージに保存", L"drivesaveimg:H");
    }
    { auto s1_486 = MenuSub(top, L"I:");
      MenuItem(s1_486, L"ディスク/CDイメージをマウント", L"drivemount:I");
      MenuItem(s1_486, L"ディスクイメージからブート", L"driveboot:I");
      MenuItem(s1_486, L"ドライブのマウント解除", L"driveunmount:I");
      MenuItem(s1_486, L"フォルダをHDDでマウント", L"drivefolderhdd:I");
      MenuItem(s1_486, L"フォルダをCDでマウント", L"drivefoldercd:I");
      MenuItem(s1_486, L"フォルダをFDDでマウント", L"drivefolderfd:I");
      driveFroItems_[8] = MenuToggle(s1_486, L"オプション: フォルダを読み取り専用でマウント", L"drivefro:I"); /* patch48 */
      MenuItem(s1_486, L"フォルダへ書き戻し", L"drivewriteback:I"); /* patch48 */
      MenuItem(s1_486, L"書庫(ZIP/7Z)をマウント", L"drivearc:I");
      MenuItem(s1_486, L"複数ディスク/CDイメージをマウント", L"drivemulti:I");
      driveIroItems_[8] = MenuToggle(s1_486, L"オプション: イメージを読み取り専用でマウント", L"driveiro:I"); /* patch48 */
      MenuItem(s1_486, L"ドライブの再スキャン", L"driverescan:I");
      MenuItem(s1_486, L"ディスクの入替", L"driveswap:I");
      MenuItem(s1_486, L"ドライブ情報", L"driveinfo:I");
      MenuItem(s1_486, L"ドライブからブート", L"drivebootdrv:I"); /* patch48 */
      MenuItem(s1_486, L"ディスクイメージに保存", L"drivesaveimg:I");
    }
    { auto s1_500 = MenuSub(top, L"J:");
      MenuItem(s1_500, L"ディスク/CDイメージをマウント", L"drivemount:J");
      MenuItem(s1_500, L"ディスクイメージからブート", L"driveboot:J");
      MenuItem(s1_500, L"ドライブのマウント解除", L"driveunmount:J");
      MenuItem(s1_500, L"フォルダをHDDでマウント", L"drivefolderhdd:J");
      MenuItem(s1_500, L"フォルダをCDでマウント", L"drivefoldercd:J");
      MenuItem(s1_500, L"フォルダをFDDでマウント", L"drivefolderfd:J");
      driveFroItems_[9] = MenuToggle(s1_500, L"オプション: フォルダを読み取り専用でマウント", L"drivefro:J"); /* patch48 */
      MenuItem(s1_500, L"フォルダへ書き戻し", L"drivewriteback:J"); /* patch48 */
      MenuItem(s1_500, L"書庫(ZIP/7Z)をマウント", L"drivearc:J");
      MenuItem(s1_500, L"複数ディスク/CDイメージをマウント", L"drivemulti:J");
      driveIroItems_[9] = MenuToggle(s1_500, L"オプション: イメージを読み取り専用でマウント", L"driveiro:J"); /* patch48 */
      MenuItem(s1_500, L"ドライブの再スキャン", L"driverescan:J");
      MenuItem(s1_500, L"ディスクの入替", L"driveswap:J");
      MenuItem(s1_500, L"ドライブ情報", L"driveinfo:J");
      MenuItem(s1_500, L"ドライブからブート", L"drivebootdrv:J"); /* patch48 */
      MenuItem(s1_500, L"ディスクイメージに保存", L"drivesaveimg:J");
    }
    { auto s1_514 = MenuSub(top, L"K:");
      MenuItem(s1_514, L"ディスク/CDイメージをマウント", L"drivemount:K");
      MenuItem(s1_514, L"ディスクイメージからブート", L"driveboot:K");
      MenuItem(s1_514, L"ドライブのマウント解除", L"driveunmount:K");
      MenuItem(s1_514, L"フォルダをHDDでマウント", L"drivefolderhdd:K");
      MenuItem(s1_514, L"フォルダをCDでマウント", L"drivefoldercd:K");
      MenuItem(s1_514, L"フォルダをFDDでマウント", L"drivefolderfd:K");
      driveFroItems_[10] = MenuToggle(s1_514, L"オプション: フォルダを読み取り専用でマウント", L"drivefro:K"); /* patch48 */
      MenuItem(s1_514, L"フォルダへ書き戻し", L"drivewriteback:K"); /* patch48 */
      MenuItem(s1_514, L"書庫(ZIP/7Z)をマウント", L"drivearc:K");
      MenuItem(s1_514, L"複数ディスク/CDイメージをマウント", L"drivemulti:K");
      driveIroItems_[10] = MenuToggle(s1_514, L"オプション: イメージを読み取り専用でマウント", L"driveiro:K"); /* patch48 */
      MenuItem(s1_514, L"ドライブの再スキャン", L"driverescan:K");
      MenuItem(s1_514, L"ディスクの入替", L"driveswap:K");
      MenuItem(s1_514, L"ドライブ情報", L"driveinfo:K");
      MenuItem(s1_514, L"ドライブからブート", L"drivebootdrv:K"); /* patch48 */
      MenuItem(s1_514, L"ディスクイメージに保存", L"drivesaveimg:K");
    }
    { auto s1_528 = MenuSub(top, L"L:");
      MenuItem(s1_528, L"ディスク/CDイメージをマウント", L"drivemount:L");
      MenuItem(s1_528, L"ディスクイメージからブート", L"driveboot:L");
      MenuItem(s1_528, L"ドライブのマウント解除", L"driveunmount:L");
      MenuItem(s1_528, L"フォルダをHDDでマウント", L"drivefolderhdd:L");
      MenuItem(s1_528, L"フォルダをCDでマウント", L"drivefoldercd:L");
      MenuItem(s1_528, L"フォルダをFDDでマウント", L"drivefolderfd:L");
      driveFroItems_[11] = MenuToggle(s1_528, L"オプション: フォルダを読み取り専用でマウント", L"drivefro:L"); /* patch48 */
      MenuItem(s1_528, L"フォルダへ書き戻し", L"drivewriteback:L"); /* patch48 */
      MenuItem(s1_528, L"書庫(ZIP/7Z)をマウント", L"drivearc:L");
      MenuItem(s1_528, L"複数ディスク/CDイメージをマウント", L"drivemulti:L");
      driveIroItems_[11] = MenuToggle(s1_528, L"オプション: イメージを読み取り専用でマウント", L"driveiro:L"); /* patch48 */
      MenuItem(s1_528, L"ドライブの再スキャン", L"driverescan:L");
      MenuItem(s1_528, L"ディスクの入替", L"driveswap:L");
      MenuItem(s1_528, L"ドライブ情報", L"driveinfo:L");
      MenuItem(s1_528, L"ドライブからブート", L"drivebootdrv:L"); /* patch48 */
      MenuItem(s1_528, L"ディスクイメージに保存", L"drivesaveimg:L");
    }
    { auto s1_542 = MenuSub(top, L"M:");
      MenuItem(s1_542, L"ディスク/CDイメージをマウント", L"drivemount:M");
      MenuItem(s1_542, L"ディスクイメージからブート", L"driveboot:M");
      MenuItem(s1_542, L"ドライブのマウント解除", L"driveunmount:M");
      MenuItem(s1_542, L"フォルダをHDDでマウント", L"drivefolderhdd:M");
      MenuItem(s1_542, L"フォルダをCDでマウント", L"drivefoldercd:M");
      MenuItem(s1_542, L"フォルダをFDDでマウント", L"drivefolderfd:M");
      driveFroItems_[12] = MenuToggle(s1_542, L"オプション: フォルダを読み取り専用でマウント", L"drivefro:M"); /* patch48 */
      MenuItem(s1_542, L"フォルダへ書き戻し", L"drivewriteback:M"); /* patch48 */
      MenuItem(s1_542, L"書庫(ZIP/7Z)をマウント", L"drivearc:M");
      MenuItem(s1_542, L"複数ディスク/CDイメージをマウント", L"drivemulti:M");
      driveIroItems_[12] = MenuToggle(s1_542, L"オプション: イメージを読み取り専用でマウント", L"driveiro:M"); /* patch48 */
      MenuItem(s1_542, L"ドライブの再スキャン", L"driverescan:M");
      MenuItem(s1_542, L"ディスクの入替", L"driveswap:M");
      MenuItem(s1_542, L"ドライブ情報", L"driveinfo:M");
      MenuItem(s1_542, L"ドライブからブート", L"drivebootdrv:M"); /* patch48 */
      MenuItem(s1_542, L"ディスクイメージに保存", L"drivesaveimg:M");
    }
    MenuSep(top);
}

void MainPage::BuildMenuDriveNZ(Windows::Foundation::Collections::IVector<Windows::UI::Xaml::Controls::MenuFlyoutItemBase^>^ top) {
    using namespace Windows::UI::Xaml::Controls;
    { auto s1_557 = MenuSub(top, L"N:");
      MenuItem(s1_557, L"ディスク/CDイメージをマウント", L"drivemount:N");
      MenuItem(s1_557, L"ディスクイメージからブート", L"driveboot:N");
      MenuItem(s1_557, L"ドライブのマウント解除", L"driveunmount:N");
      MenuItem(s1_557, L"フォルダをHDDでマウント", L"drivefolderhdd:N");
      MenuItem(s1_557, L"フォルダをCDでマウント", L"drivefoldercd:N");
      MenuItem(s1_557, L"フォルダをFDDでマウント", L"drivefolderfd:N");
      driveFroItems_[13] = MenuToggle(s1_557, L"オプション: フォルダを読み取り専用でマウント", L"drivefro:N"); /* patch48 */
      MenuItem(s1_557, L"フォルダへ書き戻し", L"drivewriteback:N"); /* patch48 */
      MenuItem(s1_557, L"書庫(ZIP/7Z)をマウント", L"drivearc:N");
      MenuItem(s1_557, L"複数ディスク/CDイメージをマウント", L"drivemulti:N");
      driveIroItems_[13] = MenuToggle(s1_557, L"オプション: イメージを読み取り専用でマウント", L"driveiro:N"); /* patch48 */
      MenuItem(s1_557, L"ドライブの再スキャン", L"driverescan:N");
      MenuItem(s1_557, L"ディスクの入替", L"driveswap:N");
      MenuItem(s1_557, L"ドライブ情報", L"driveinfo:N");
      MenuItem(s1_557, L"ドライブからブート", L"drivebootdrv:N"); /* patch48 */
      MenuItem(s1_557, L"ディスクイメージに保存", L"drivesaveimg:N");
    }
    { auto s1_571 = MenuSub(top, L"O:");
      MenuItem(s1_571, L"ディスク/CDイメージをマウント", L"drivemount:O");
      MenuItem(s1_571, L"ディスクイメージからブート", L"driveboot:O");
      MenuItem(s1_571, L"ドライブのマウント解除", L"driveunmount:O");
      MenuItem(s1_571, L"フォルダをHDDでマウント", L"drivefolderhdd:O");
      MenuItem(s1_571, L"フォルダをCDでマウント", L"drivefoldercd:O");
      MenuItem(s1_571, L"フォルダをFDDでマウント", L"drivefolderfd:O");
      driveFroItems_[14] = MenuToggle(s1_571, L"オプション: フォルダを読み取り専用でマウント", L"drivefro:O"); /* patch48 */
      MenuItem(s1_571, L"フォルダへ書き戻し", L"drivewriteback:O"); /* patch48 */
      MenuItem(s1_571, L"書庫(ZIP/7Z)をマウント", L"drivearc:O");
      MenuItem(s1_571, L"複数ディスク/CDイメージをマウント", L"drivemulti:O");
      driveIroItems_[14] = MenuToggle(s1_571, L"オプション: イメージを読み取り専用でマウント", L"driveiro:O"); /* patch48 */
      MenuItem(s1_571, L"ドライブの再スキャン", L"driverescan:O");
      MenuItem(s1_571, L"ディスクの入替", L"driveswap:O");
      MenuItem(s1_571, L"ドライブ情報", L"driveinfo:O");
      MenuItem(s1_571, L"ドライブからブート", L"drivebootdrv:O"); /* patch48 */
      MenuItem(s1_571, L"ディスクイメージに保存", L"drivesaveimg:O");
    }
    { auto s1_585 = MenuSub(top, L"P:");
      MenuItem(s1_585, L"ディスク/CDイメージをマウント", L"drivemount:P");
      MenuItem(s1_585, L"ディスクイメージからブート", L"driveboot:P");
      MenuItem(s1_585, L"ドライブのマウント解除", L"driveunmount:P");
      MenuItem(s1_585, L"フォルダをHDDでマウント", L"drivefolderhdd:P");
      MenuItem(s1_585, L"フォルダをCDでマウント", L"drivefoldercd:P");
      MenuItem(s1_585, L"フォルダをFDDでマウント", L"drivefolderfd:P");
      driveFroItems_[15] = MenuToggle(s1_585, L"オプション: フォルダを読み取り専用でマウント", L"drivefro:P"); /* patch48 */
      MenuItem(s1_585, L"フォルダへ書き戻し", L"drivewriteback:P"); /* patch48 */
      MenuItem(s1_585, L"書庫(ZIP/7Z)をマウント", L"drivearc:P");
      MenuItem(s1_585, L"複数ディスク/CDイメージをマウント", L"drivemulti:P");
      driveIroItems_[15] = MenuToggle(s1_585, L"オプション: イメージを読み取り専用でマウント", L"driveiro:P"); /* patch48 */
      MenuItem(s1_585, L"ドライブの再スキャン", L"driverescan:P");
      MenuItem(s1_585, L"ディスクの入替", L"driveswap:P");
      MenuItem(s1_585, L"ドライブ情報", L"driveinfo:P");
      MenuItem(s1_585, L"ドライブからブート", L"drivebootdrv:P"); /* patch48 */
      MenuItem(s1_585, L"ディスクイメージに保存", L"drivesaveimg:P");
    }
    { auto s1_599 = MenuSub(top, L"Q:");
      MenuItem(s1_599, L"ディスク/CDイメージをマウント", L"drivemount:Q");
      MenuItem(s1_599, L"ディスクイメージからブート", L"driveboot:Q");
      MenuItem(s1_599, L"ドライブのマウント解除", L"driveunmount:Q");
      MenuItem(s1_599, L"フォルダをHDDでマウント", L"drivefolderhdd:Q");
      MenuItem(s1_599, L"フォルダをCDでマウント", L"drivefoldercd:Q");
      MenuItem(s1_599, L"フォルダをFDDでマウント", L"drivefolderfd:Q");
      driveFroItems_[16] = MenuToggle(s1_599, L"オプション: フォルダを読み取り専用でマウント", L"drivefro:Q"); /* patch48 */
      MenuItem(s1_599, L"フォルダへ書き戻し", L"drivewriteback:Q"); /* patch48 */
      MenuItem(s1_599, L"書庫(ZIP/7Z)をマウント", L"drivearc:Q");
      MenuItem(s1_599, L"複数ディスク/CDイメージをマウント", L"drivemulti:Q");
      driveIroItems_[16] = MenuToggle(s1_599, L"オプション: イメージを読み取り専用でマウント", L"driveiro:Q"); /* patch48 */
      MenuItem(s1_599, L"ドライブの再スキャン", L"driverescan:Q");
      MenuItem(s1_599, L"ディスクの入替", L"driveswap:Q");
      MenuItem(s1_599, L"ドライブ情報", L"driveinfo:Q");
      MenuItem(s1_599, L"ドライブからブート", L"drivebootdrv:Q"); /* patch48 */
      MenuItem(s1_599, L"ディスクイメージに保存", L"drivesaveimg:Q");
    }
    { auto s1_613 = MenuSub(top, L"R:");
      MenuItem(s1_613, L"ディスク/CDイメージをマウント", L"drivemount:R");
      MenuItem(s1_613, L"ディスクイメージからブート", L"driveboot:R");
      MenuItem(s1_613, L"ドライブのマウント解除", L"driveunmount:R");
      MenuItem(s1_613, L"フォルダをHDDでマウント", L"drivefolderhdd:R");
      MenuItem(s1_613, L"フォルダをCDでマウント", L"drivefoldercd:R");
      MenuItem(s1_613, L"フォルダをFDDでマウント", L"drivefolderfd:R");
      driveFroItems_[17] = MenuToggle(s1_613, L"オプション: フォルダを読み取り専用でマウント", L"drivefro:R"); /* patch48 */
      MenuItem(s1_613, L"フォルダへ書き戻し", L"drivewriteback:R"); /* patch48 */
      MenuItem(s1_613, L"書庫(ZIP/7Z)をマウント", L"drivearc:R");
      MenuItem(s1_613, L"複数ディスク/CDイメージをマウント", L"drivemulti:R");
      driveIroItems_[17] = MenuToggle(s1_613, L"オプション: イメージを読み取り専用でマウント", L"driveiro:R"); /* patch48 */
      MenuItem(s1_613, L"ドライブの再スキャン", L"driverescan:R");
      MenuItem(s1_613, L"ディスクの入替", L"driveswap:R");
      MenuItem(s1_613, L"ドライブ情報", L"driveinfo:R");
      MenuItem(s1_613, L"ドライブからブート", L"drivebootdrv:R"); /* patch48 */
      MenuItem(s1_613, L"ディスクイメージに保存", L"drivesaveimg:R");
    }
    { auto s1_627 = MenuSub(top, L"S:");
      MenuItem(s1_627, L"ディスク/CDイメージをマウント", L"drivemount:S");
      MenuItem(s1_627, L"ディスクイメージからブート", L"driveboot:S");
      MenuItem(s1_627, L"ドライブのマウント解除", L"driveunmount:S");
      MenuItem(s1_627, L"フォルダをHDDでマウント", L"drivefolderhdd:S");
      MenuItem(s1_627, L"フォルダをCDでマウント", L"drivefoldercd:S");
      MenuItem(s1_627, L"フォルダをFDDでマウント", L"drivefolderfd:S");
      driveFroItems_[18] = MenuToggle(s1_627, L"オプション: フォルダを読み取り専用でマウント", L"drivefro:S"); /* patch48 */
      MenuItem(s1_627, L"フォルダへ書き戻し", L"drivewriteback:S"); /* patch48 */
      MenuItem(s1_627, L"書庫(ZIP/7Z)をマウント", L"drivearc:S");
      MenuItem(s1_627, L"複数ディスク/CDイメージをマウント", L"drivemulti:S");
      driveIroItems_[18] = MenuToggle(s1_627, L"オプション: イメージを読み取り専用でマウント", L"driveiro:S"); /* patch48 */
      MenuItem(s1_627, L"ドライブの再スキャン", L"driverescan:S");
      MenuItem(s1_627, L"ディスクの入替", L"driveswap:S");
      MenuItem(s1_627, L"ドライブ情報", L"driveinfo:S");
      MenuItem(s1_627, L"ドライブからブート", L"drivebootdrv:S"); /* patch48 */
      MenuItem(s1_627, L"ディスクイメージに保存", L"drivesaveimg:S");
    }
    { auto s1_641 = MenuSub(top, L"T:");
      MenuItem(s1_641, L"ディスク/CDイメージをマウント", L"drivemount:T");
      MenuItem(s1_641, L"ディスクイメージからブート", L"driveboot:T");
      MenuItem(s1_641, L"ドライブのマウント解除", L"driveunmount:T");
      MenuItem(s1_641, L"フォルダをHDDでマウント", L"drivefolderhdd:T");
      MenuItem(s1_641, L"フォルダをCDでマウント", L"drivefoldercd:T");
      MenuItem(s1_641, L"フォルダをFDDでマウント", L"drivefolderfd:T");
      driveFroItems_[19] = MenuToggle(s1_641, L"オプション: フォルダを読み取り専用でマウント", L"drivefro:T"); /* patch48 */
      MenuItem(s1_641, L"フォルダへ書き戻し", L"drivewriteback:T"); /* patch48 */
      MenuItem(s1_641, L"書庫(ZIP/7Z)をマウント", L"drivearc:T");
      MenuItem(s1_641, L"複数ディスク/CDイメージをマウント", L"drivemulti:T");
      driveIroItems_[19] = MenuToggle(s1_641, L"オプション: イメージを読み取り専用でマウント", L"driveiro:T"); /* patch48 */
      MenuItem(s1_641, L"ドライブの再スキャン", L"driverescan:T");
      MenuItem(s1_641, L"ディスクの入替", L"driveswap:T");
      MenuItem(s1_641, L"ドライブ情報", L"driveinfo:T");
      MenuItem(s1_641, L"ドライブからブート", L"drivebootdrv:T"); /* patch48 */
      MenuItem(s1_641, L"ディスクイメージに保存", L"drivesaveimg:T");
    }
    { auto s1_655 = MenuSub(top, L"U:");
      MenuItem(s1_655, L"ディスク/CDイメージをマウント", L"drivemount:U");
      MenuItem(s1_655, L"ディスクイメージからブート", L"driveboot:U");
      MenuItem(s1_655, L"ドライブのマウント解除", L"driveunmount:U");
      MenuItem(s1_655, L"フォルダをHDDでマウント", L"drivefolderhdd:U");
      MenuItem(s1_655, L"フォルダをCDでマウント", L"drivefoldercd:U");
      MenuItem(s1_655, L"フォルダをFDDでマウント", L"drivefolderfd:U");
      driveFroItems_[20] = MenuToggle(s1_655, L"オプション: フォルダを読み取り専用でマウント", L"drivefro:U"); /* patch48 */
      MenuItem(s1_655, L"フォルダへ書き戻し", L"drivewriteback:U"); /* patch48 */
      MenuItem(s1_655, L"書庫(ZIP/7Z)をマウント", L"drivearc:U");
      MenuItem(s1_655, L"複数ディスク/CDイメージをマウント", L"drivemulti:U");
      driveIroItems_[20] = MenuToggle(s1_655, L"オプション: イメージを読み取り専用でマウント", L"driveiro:U"); /* patch48 */
      MenuItem(s1_655, L"ドライブの再スキャン", L"driverescan:U");
      MenuItem(s1_655, L"ディスクの入替", L"driveswap:U");
      MenuItem(s1_655, L"ドライブ情報", L"driveinfo:U");
      MenuItem(s1_655, L"ドライブからブート", L"drivebootdrv:U"); /* patch48 */
      MenuItem(s1_655, L"ディスクイメージに保存", L"drivesaveimg:U");
    }
    { auto s1_669 = MenuSub(top, L"V:");
      MenuItem(s1_669, L"ディスク/CDイメージをマウント", L"drivemount:V");
      MenuItem(s1_669, L"ディスクイメージからブート", L"driveboot:V");
      MenuItem(s1_669, L"ドライブのマウント解除", L"driveunmount:V");
      MenuItem(s1_669, L"フォルダをHDDでマウント", L"drivefolderhdd:V");
      MenuItem(s1_669, L"フォルダをCDでマウント", L"drivefoldercd:V");
      MenuItem(s1_669, L"フォルダをFDDでマウント", L"drivefolderfd:V");
      driveFroItems_[21] = MenuToggle(s1_669, L"オプション: フォルダを読み取り専用でマウント", L"drivefro:V"); /* patch48 */
      MenuItem(s1_669, L"フォルダへ書き戻し", L"drivewriteback:V"); /* patch48 */
      MenuItem(s1_669, L"書庫(ZIP/7Z)をマウント", L"drivearc:V");
      MenuItem(s1_669, L"複数ディスク/CDイメージをマウント", L"drivemulti:V");
      driveIroItems_[21] = MenuToggle(s1_669, L"オプション: イメージを読み取り専用でマウント", L"driveiro:V"); /* patch48 */
      MenuItem(s1_669, L"ドライブの再スキャン", L"driverescan:V");
      MenuItem(s1_669, L"ディスクの入替", L"driveswap:V");
      MenuItem(s1_669, L"ドライブ情報", L"driveinfo:V");
      MenuItem(s1_669, L"ドライブからブート", L"drivebootdrv:V"); /* patch48 */
      MenuItem(s1_669, L"ディスクイメージに保存", L"drivesaveimg:V");
    }
    { auto s1_683 = MenuSub(top, L"W:");
      MenuItem(s1_683, L"ディスク/CDイメージをマウント", L"drivemount:W");
      MenuItem(s1_683, L"ディスクイメージからブート", L"driveboot:W");
      MenuItem(s1_683, L"ドライブのマウント解除", L"driveunmount:W");
      MenuItem(s1_683, L"フォルダをHDDでマウント", L"drivefolderhdd:W");
      MenuItem(s1_683, L"フォルダをCDでマウント", L"drivefoldercd:W");
      MenuItem(s1_683, L"フォルダをFDDでマウント", L"drivefolderfd:W");
      driveFroItems_[22] = MenuToggle(s1_683, L"オプション: フォルダを読み取り専用でマウント", L"drivefro:W"); /* patch48 */
      MenuItem(s1_683, L"フォルダへ書き戻し", L"drivewriteback:W"); /* patch48 */
      MenuItem(s1_683, L"書庫(ZIP/7Z)をマウント", L"drivearc:W");
      MenuItem(s1_683, L"複数ディスク/CDイメージをマウント", L"drivemulti:W");
      driveIroItems_[22] = MenuToggle(s1_683, L"オプション: イメージを読み取り専用でマウント", L"driveiro:W"); /* patch48 */
      MenuItem(s1_683, L"ドライブの再スキャン", L"driverescan:W");
      MenuItem(s1_683, L"ディスクの入替", L"driveswap:W");
      MenuItem(s1_683, L"ドライブ情報", L"driveinfo:W");
      MenuItem(s1_683, L"ドライブからブート", L"drivebootdrv:W"); /* patch48 */
      MenuItem(s1_683, L"ディスクイメージに保存", L"drivesaveimg:W");
    }
    { auto s1_697 = MenuSub(top, L"X:");
      MenuItem(s1_697, L"ディスク/CDイメージをマウント", L"drivemount:X");
      MenuItem(s1_697, L"ディスクイメージからブート", L"driveboot:X");
      MenuItem(s1_697, L"ドライブのマウント解除", L"driveunmount:X");
      MenuItem(s1_697, L"フォルダをHDDでマウント", L"drivefolderhdd:X");
      MenuItem(s1_697, L"フォルダをCDでマウント", L"drivefoldercd:X");
      MenuItem(s1_697, L"フォルダをFDDでマウント", L"drivefolderfd:X");
      driveFroItems_[23] = MenuToggle(s1_697, L"オプション: フォルダを読み取り専用でマウント", L"drivefro:X"); /* patch48 */
      MenuItem(s1_697, L"フォルダへ書き戻し", L"drivewriteback:X"); /* patch48 */
      MenuItem(s1_697, L"書庫(ZIP/7Z)をマウント", L"drivearc:X");
      MenuItem(s1_697, L"複数ディスク/CDイメージをマウント", L"drivemulti:X");
      driveIroItems_[23] = MenuToggle(s1_697, L"オプション: イメージを読み取り専用でマウント", L"driveiro:X"); /* patch48 */
      MenuItem(s1_697, L"ドライブの再スキャン", L"driverescan:X");
      MenuItem(s1_697, L"ディスクの入替", L"driveswap:X");
      MenuItem(s1_697, L"ドライブ情報", L"driveinfo:X");
      MenuItem(s1_697, L"ドライブからブート", L"drivebootdrv:X"); /* patch48 */
      MenuItem(s1_697, L"ディスクイメージに保存", L"drivesaveimg:X");
    }
    { auto s1_711 = MenuSub(top, L"Y:");
      MenuItem(s1_711, L"ディスク/CDイメージをマウント", L"drivemount:Y");
      MenuItem(s1_711, L"ディスクイメージからブート", L"driveboot:Y");
      MenuItem(s1_711, L"ドライブのマウント解除", L"driveunmount:Y");
      MenuItem(s1_711, L"フォルダをHDDでマウント", L"drivefolderhdd:Y");
      MenuItem(s1_711, L"フォルダをCDでマウント", L"drivefoldercd:Y");
      MenuItem(s1_711, L"フォルダをFDDでマウント", L"drivefolderfd:Y");
      driveFroItems_[24] = MenuToggle(s1_711, L"オプション: フォルダを読み取り専用でマウント", L"drivefro:Y"); /* patch48 */
      MenuItem(s1_711, L"フォルダへ書き戻し", L"drivewriteback:Y"); /* patch48 */
      MenuItem(s1_711, L"書庫(ZIP/7Z)をマウント", L"drivearc:Y");
      MenuItem(s1_711, L"複数ディスク/CDイメージをマウント", L"drivemulti:Y");
      driveIroItems_[24] = MenuToggle(s1_711, L"オプション: イメージを読み取り専用でマウント", L"driveiro:Y"); /* patch48 */
      MenuItem(s1_711, L"ドライブの再スキャン", L"driverescan:Y");
      MenuItem(s1_711, L"ディスクの入替", L"driveswap:Y");
      MenuItem(s1_711, L"ドライブ情報", L"driveinfo:Y");
      MenuItem(s1_711, L"ドライブからブート", L"drivebootdrv:Y"); /* patch48 */
      MenuItem(s1_711, L"ディスクイメージに保存", L"drivesaveimg:Y");
    }
    { auto s1_725 = MenuSub(top, L"Z:");
      MenuItem(s1_725, L"ディスク/CDイメージをマウント", L"drivemount:Z");
      MenuItem(s1_725, L"ディスクイメージからブート", L"driveboot:Z");
      MenuItem(s1_725, L"ドライブのマウント解除", L"driveunmount:Z");
      MenuItem(s1_725, L"フォルダをHDDでマウント", L"drivefolderhdd:Z");
      MenuItem(s1_725, L"フォルダをCDでマウント", L"drivefoldercd:Z");
      MenuItem(s1_725, L"フォルダをFDDでマウント", L"drivefolderfd:Z");
      driveFroItems_[25] = MenuToggle(s1_725, L"オプション: フォルダを読み取り専用でマウント", L"drivefro:Z"); /* patch48 */
      MenuItem(s1_725, L"フォルダへ書き戻し", L"drivewriteback:Z"); /* patch48 */
      MenuItem(s1_725, L"書庫(ZIP/7Z)をマウント", L"drivearc:Z");
      MenuItem(s1_725, L"複数ディスク/CDイメージをマウント", L"drivemulti:Z");
      driveIroItems_[25] = MenuToggle(s1_725, L"オプション: イメージを読み取り専用でマウント", L"driveiro:Z"); /* patch48 */
      MenuItem(s1_725, L"ドライブの再スキャン", L"driverescan:Z");
      MenuItem(s1_725, L"ディスクの入替", L"driveswap:Z");
      MenuItem(s1_725, L"ドライブ情報", L"driveinfo:Z");
      MenuItem(s1_725, L"ドライブからブート", L"drivebootdrv:Z"); /* patch48 */
      MenuItem(s1_725, L"ディスクイメージに保存", L"drivesaveimg:Z");
    }
    MenuSep(top);
      MenuSep(top);
      MenuItem(top, L"イメージを開く", L"openimage");
      MenuItem(top, L"イメージからBOOT", L"bootimage");
}

void MainPage::BuildMenuCapture(Windows::Foundation::Collections::IVector<Windows::UI::Xaml::Controls::MenuFlyoutItemBase^>^ rootItems) {
    using namespace Windows::UI::Xaml::Controls;
    { auto top = MenuSub(rootItems, L"キャプチャ");
    MenuItem(top, L"スクリーンショット", L"screenshot");
    MenuItem(top, L"raw スクリーンショット", L"g71:rawshot");
    MenuSep(top);
    { auto s1_748 = MenuSub(top, L"キャプチャのフォーマット");
    MenuToggle(s1_748, L"AVI + ZMBV", L"g71:capfmt:0");
    MenuToggle(s1_748, L"MPEG-TS + H.264", L"g71:capfmt:1");
    MenuToggle(s1_748, L"MPEG-TS + H.265", L"g71:capfmt:2");
    }
    MenuSep(top);
    MenuToggle(top, L"動画を AVI に保存", L"g71:avi");
    MenuToggle(top, L"音声を WAV に保存", L"g71:wav");
    MenuToggle(top, L"音声をmulti-track AVIに保存", L"g71:multiavi");
    MenuToggle(top, L"FM (OPL) 出力を保存", L"g71:wav");
    MenuToggle(top, L"MIDI 出力を保存", L"g71:midi");
    MenuToggle(top, L"ネットワーク入出力を記録", L"g71:netlog");
    MenuSep(top);
    MenuItem(top, L"状態保存", L"g71:save");
    MenuItem(top, L"状態読込", L"g71:load");
    { auto s1_763 = MenuSub(top, L"状態セーブ/ロード オプション");
    MenuToggle(s1_763, L"自動状態保存を有効化", L"g71:autosave");
    MenuToggle(s1_763, L"状態保存時に確認しない", L"g71:noremark");
    MenuToggle(s1_763, L"状態読込時に警告しない", L"g71:force");
    MenuToggle(s1_763, L"セーブスロットではなくセーブファイルを使用", L"g71:usefile");
    }
    { auto s1_769 = MenuSub(top, L"セーブスロットを選択");
    MenuItem(s1_769, L"現在のページ: 1/10", nullptr);
    MenuItem(s1_769, L"前のページへ", L"g71:page:-1");
    MenuItem(s1_769, L"次のページへ", L"g71:page:1");
    MenuSep(s1_769);
    MenuItem(s1_769, L"最初のページへ", L"g71:page:-2");
    MenuItem(s1_769, L"最後のページへ", L"g71:page:2");
    MenuSep(s1_769);
    MenuToggle(s1_769, L"slot0", L"g71:slot:0");
    MenuToggle(s1_769, L"slot1", L"g71:slot:1");
    MenuToggle(s1_769, L"slot2", L"g71:slot:2");
    MenuToggle(s1_769, L"slot3", L"g71:slot:3");
    MenuToggle(s1_769, L"slot4", L"g71:slot:4");
    MenuToggle(s1_769, L"slot5", L"g71:slot:5");
    MenuToggle(s1_769, L"slot6", L"g71:slot:6");
    MenuToggle(s1_769, L"slot7", L"g71:slot:7");
    MenuToggle(s1_769, L"slot8", L"g71:slot:8");
    MenuToggle(s1_769, L"slot9", L"g71:slot:9");
    MenuSep(s1_769);
    MenuItem(s1_769, L"最後にセーブした自動セーブスロットを選択", L"g71:lastauto");
    MenuItem(s1_769, L"前のスロットを選択", L"g71:prevslot");
    MenuItem(s1_769, L"次のスロットを選択", L"g71:nextslot");
    MenuSep(s1_769);
    MenuItem(s1_769, L"スロットに保存した状態を削除", L"g71:delslot");
    MenuSep(s1_769);
    MenuItem(s1_769, L"ディスプレイ情報を更新する", L"g71:refreshslots");
    }
    MenuItem(top, L"自動セーブの設定...", L"g71:autosaveset");
    MenuItem(top, L"セーブファイルの一覧...", L"g71:savefile");
    MenuItem(top, L"状態の情報表示", L"g71:stateinfo");
    }
}

void MainPage::BuildMenuDebug(Windows::Foundation::Collections::IVector<Windows::UI::Xaml::Controls::MenuFlyoutItemBase^>^ rootItems) {
    using namespace Windows::UI::Xaml::Controls;
    { auto top = MenuSub(rootItems, L"デバッグ");
    MenuItem(top, L"DOSBox-X デバッガの起動", nullptr);
    MenuSep(top);
    MenuToggle(top, L"デバッガオプション: デバッガを実行", L"g71:dbgopt:0");
    MenuToggle(top, L"デバッガオプション: 通常実行", L"g71:dbgopt:1");
    MenuToggle(top, L"デバッガオプション: Watchを実行", L"g71:dbgopt:2");
    MenuSep(top);
    MenuItem(top, L"リフレッシュのテスト (空白の画面)", L"g71:refreshtest");
    MenuItem(top, L"NMI 割り込みを発生", L"g71:nmi");
    MenuToggle(top, L"INT 2Fh コールをフック", L"g71:int2f");
    MenuToggle(top, L"デバッグ用ライン表示 (CRTCレジスタ書込み)", L"g71:crtc:0");
    MenuToggle(top, L"デバッグ用ライン表示 (CRTCステータス読取り)", L"g71:crtc:1");
    MenuSep(top);
    MenuItem(top, L"コードの概要を表示する", L"g71:codeinfo");
    MenuItem(top, L"ログテキストを表示する", L"g71:logshow");
    MenuItem(top, L"名前をつけてログを保存...", L"g71:logsave");
    MenuSep(top);
    MenuItem(top, L"ログ用コンソールを表示", L"g71:logshow");
    MenuItem(top, L"ログ用コンソールを消去", L"g71:logclear");
    MenuToggle(top, L"ログ出力を無効にする", L"g71:logdisable");
    MenuToggle(top, L"エラー時にコンソールを停止", L"g71:waiterr");
    MenuSep(top);
    MenuToggle(top, L"ビデオ出力デバッグ表示", L"g71:videodbg");
    MenuSep(top);
    MenuToggle(top, L"INT 21h コールを記録", L"g71:logint21");
    MenuToggle(top, L"ファイル I/Oを記録", L"g71:logfileio");
    }
}

void MainPage::BuildMenuHelp(Windows::Foundation::Collections::IVector<Windows::UI::Xaml::Controls::MenuFlyoutItemBase^>^ rootItems) {
    using namespace Windows::UI::Xaml::Controls;
    { auto top = MenuSub(rootItems, L"ヘルプ");
    MenuItem(top, L"DOSBox-X の紹介", L"g71:intro");
    MenuItem(top, L"DOSBox-X について", L"about");
    MenuSep(top);
    MenuItem(top, L"DOSBox-X ホームページ", L"url_home");
    MenuItem(top, L"DOSBox-X Wiki ガイド", L"url_wiki");
    MenuItem(top, L"DOSBox-X サポート", L"url_issue");
    MenuSep(top);
    MenuItem(top, L"ネットワークインターフェースの一覧", L"g71:netlist");
    MenuItem(top, L"プリンタデバイスの一覧", L"g71:printerlist");
    { auto s1_837 = MenuSub(top, L"ログ用コンソール");
    MenuItem(s1_837, L"ログ用コンソールを表示", L"g71:logshow");
    MenuToggle(s1_837, L"エラー時にコンソールを停止", L"g71:waiterr");
    MenuSep(s1_837);
    MenuToggle(s1_837, L"ビデオ出力デバッグ表示", L"g71:videodbg");
    }
    MenuSep(top);
    MenuSub(top, L"DOS コマンド"); /* DOSコマンド一覧は未再現 */
    }
}

void MainPage::UpdateFullscreenMenuCheck() {
    /* patch58: check follows the real view state, not the
     * toggle's auto-flipped value, so a failed
     * TryEnterFullScreenMode or a system-side exit (Esc /
     * swipe) does not leave a stale check. */
    if (!fullscreenItem_) return;
    auto view = Windows::UI::ViewManagement::ApplicationView::
        GetForCurrentView();
    fullscreenItem_->IsChecked = view->IsFullScreenMode;
}

void MainPage::BuildMenuExt(Windows::Foundation::Collections::IVector<Windows::UI::Xaml::Controls::MenuFlyoutItemBase^>^ rootItems) {
    using namespace Windows::UI::Xaml::Controls;
    { auto top = MenuSub(rootItems, L"拡張設定"); /* UWP追加 (yu 2026-12-20) */
    virtualKeyboardItem_ = MenuToggle(top, L"仮想キーボード", L"vkeyboard");
    touchpadItem_ = MenuToggle(top, L"タッチパッド", L"touchpad");
    /* patch58 (yu request): fullscreen toggle in 拡張設定 too,
     * reusing the existing "fullscreen" action (video menu
     * 全画面表示との切替).  Check = actual
     * ApplicationView.IsFullScreenMode, synced in
     * UpdateFullscreenMenuCheck (initial / after toggle /
     * OnTick ~2 s poll for system-side exits).  Not persisted,
     * same as the existing fullscreen item. */
    fullscreenItem_ = MenuToggle(top, L"フルスクリーン", L"fullscreen");
    UpdateFullscreenMenuCheck();
    /* patch59: panel docking (yu request).  Docked panels
     * reserve their strip and the guest screen shrinks to
     * fit (GuestArea Margin); float restores full area.
     * Choosing a dock side also shows the panel. */
    {
        static const wchar_t* kDockLabels[5] = {
            L"フローティング", L"下にドック", L"上にドック",
            L"左にドック", L"右にドック" };
        auto kbDockMenu = MenuSub(top, L"キーボード配置");
        for (int i = 0; i < 5; i++) {
            wchar_t action[24];
            swprintf(action, 24, L"dock:kb:%d", i);
            kbDockItems_[i] = MenuToggle(kbDockMenu,
                kDockLabels[i], action);
        }
        auto padDockMenu = MenuSub(top, L"タッチパッド配置");
        for (int i = 0; i < 5; i++) {
            wchar_t action[24];
            swprintf(action, 24, L"dock:pad:%d", i);
            padDockItems_[i] = MenuToggle(padDockMenu,
                kDockLabels[i], action);
        }
        UpdateDockMenuChecks();
    }
    { auto themeMenu = MenuSub(top, L"テーマ"); /* patch46/47 */
    themeDarkItem_ = MenuToggle(themeMenu, L"ダーク", L"theme:dark");
    themeLightItem_ = MenuToggle(themeMenu, L"ライト", L"theme:light");
    themeHighContrastItem_ =
        MenuToggle(themeMenu, L"ハイコントラスト", L"theme:highcontrast");
    }
    { auto langMenu = MenuSub(top, L"UI言語"); /* patch64 */
    langJaItem_ = MenuToggle(langMenu, L"日本語", L"uilang:ja");
    langEnItem_ = MenuToggle(langMenu, L"English", L"uilang:en");
    }
    { auto dataMenu = MenuSub(top, L"データフォルダ"); /* patch50 */
    dataFolderNameItem_ = MenuItem(dataMenu, L"現在: 未指定", nullptr);
    MenuItem(dataMenu, L"データフォルダを指定...", L"datafolder:pick");
    /* patch51: default OFF; files over 64MB are not synced. */
    dataFolderSyncLargeItem_ = MenuToggle(
        dataMenu, L"大容量イメージも同期（64MB超）",
        L"datafolder:synclarge");
    MenuItem(dataMenu, L"今すぐ同期（データフォルダへ書き戻し）",
         L"datafolder:sync");
    MenuItem(dataMenu, L"指定を解除", L"datafolder:clear");
    }
    }
}



/* patch64: UI language switch.  Rebuilds the menu flyout in
 * the new language and re-texts the XAML panels; check states
 * that BuildMenuBar does not restore itself (pause, CPU /
 * video / DOS / sound-clipboard state) are re-applied here.
 * The state generations are reset so the Update*MenuChecks
 * calls below (and the next OnTick poll) refresh the new
 * items even when the host state has not changed. */
void MainPage::UpdateLanguageMenuChecks() {
    if (langJaItem_) langJaItem_->IsChecked = uiLang_ == 0;
    if (langEnItem_) langEnItem_->IsChecked = uiLang_ == 1;
}

void MainPage::SetUiLanguage(int lang) {
    if (lang == uiLang_) {
        UpdateLanguageMenuChecks();
        return;
    }
    uiLang_ = lang;
    g_uiEnglish = lang == 1;
    ApplicationData::Current->LocalSettings->Values->Insert(
        L"UiLanguage", lang == 1 ? L"en" : L"ja");
    BuildMenuBar();
    if (pauseItem_) pauseItem_->IsChecked = paused_;
    cpuStateGen_ = -1;
    videoStateGen_ = -1;
    dosStateGen_ = -1;
    soundClipStateGen_ = -1;
    UpdateCpuMenuChecks();
    UpdateVideoMenuChecks();
    UpdateDosMenuChecks();
    UpdateSoundClipMenuChecks();
    Host_CpuRequestState();
    Host_VideoRequestState();
    Host_DosRequestState();
    Host_SoundClipRequestState();
    ApplyLanguageTexts();
    ApplyTheme(); /* rebuilds config rows if open */
    if (configOpen_)
        ConfigTitle->Text = Tr(L"設定ツール — ") +
            (configName_ ? configName_ : L"dosbox-x.conf");
    if (quickOpen_ && quickPath_)
        OpenQuickPanel(quickPath_, quickName_, quickKind_);
    Status->Text = lang == 1 ? L"Language: English"
                             : L"言語: 日本語";
}

/* patch64: static XAML panel texts in the current UI
 * language.  Dynamic texts (status, config title, quick
 * panel contents, dock handle labels) are set through Tr()
 * at their assignment sites; the dock handle/button texts
 * are also refreshed here because ApplyDockLayout may not
 * run until the canvas is sized. */
void MainPage::ApplyLanguageTexts() {
    MenuButton->Content = Tr(L"メニュー");
    if (Status->Text == L"起動中..." ||
        Status->Text == L"Starting...")
        Status->Text = Tr(L"起動中...");
    KeyboardHandleText->Text = kbDock_ != 0
        ? Tr(L"キーボード（ドラッグでサイズ変更）")
        : Tr(L"キーボード（ドラッグで移動）");
    TouchpadHandleText->Text = padDock_ != 0
        ? Tr(L"タッチパッド（ドラッグでサイズ変更）")
        : Tr(L"タッチパッド（ドラッグで移動）");
    KeyboardDockButton->Content =
        kbDock_ != 0 ? Tr(L"浮動") : Tr(L"ドック");
    TouchpadDockButton->Content =
        padDock_ != 0 ? Tr(L"浮動") : Tr(L"ドック");
    KeyboardGripText->Text = Tr(L"サイズ変更 ◢");
    TouchpadGripText->Text = Tr(L"サイズ変更 ◢");
    TouchpadHintText->Text = Tr(L"ドラッグ=移動　タップ=左　長押し=右");
    MouseLeftButton->Content = Tr(L"左");
    MouseRightButton->Content = Tr(L"右");
    MenuHintText->Text =
        Tr(L"メニューバーを隠しました — 画面上端をタップ／ホバーで再表示");
    CreateTitle->Text = Tr(L"空ディスクのイメージを作成");
    CreateCloseButton->Content = Tr(L"閉じる");
    CreateNameLabel->Text = Tr(L"ファイル名");
    CreateTypeLabel->Text = Tr(L"サイズ");
    CreateFormatBox->Content = Tr(L"FATフォーマットする");
    CreateMountBox->Content = Tr(L"作成後にマウント");
    CreateNote->Text = Tr(L"LocalFolder\\disks に作成します（既存ファイルは上書きしません）。フォーマットなしの場合はゲストで FDISK / FORMAT してください。");
    CreateOkButton->Content = Tr(L"作成");
    CreateCancelButton->Content = Tr(L"キャンセル");
    if (CreateDriveBox->Items->Size > 0) {
        auto autoItem = dynamic_cast<
            Windows::UI::Xaml::Controls::ComboBoxItem^>(
            CreateDriveBox->Items->GetAt(0));
        if (autoItem) autoItem->Content = Tr(L"自動");
    }
    InfoTitle->Text = Tr(L"ドライブ情報");
    InfoCloseButton->Content = Tr(L"閉じる");
    if (InfoText->Text == L"取得中..." ||
        InfoText->Text == L"Loading...")
        InfoText->Text = Tr(L"取得中...");
    QuickTitle->Text = Tr(L"クイック起動");
    QuickCloseButton->Content = Tr(L"閉じる");
    QuickMountButton->Content = Tr(L"マウントのみ");
    QuickCancelButton->Content = Tr(L"キャンセル");
    ConfigTitle->Text = Tr(L"設定ツール");
    ConfigCloseButton->Content = Tr(L"閉じる");
    ConfigSearchBox->PlaceholderText = Tr(L"プロパティ検索");
    ConfigNote->Text = Tr(L"注: メニューのサウンドデバイスは次回起動時に上書きされます。「要再起動」の項目は保存して再起動してください。");
    ConfigApplyButton->Content = Tr(L"適用");
    ConfigSaveButton->Content = Tr(L"保存");
    ConfigSaveAllBox->Content = Tr(L"全項目");
    ConfigOpenFileButton->Content = Tr(L"設定ファイルを開く");
}

void MainPage::SendSpecialKey(Platform::String^ name) {
    /* Down in order, up in reverse; Host_InputKey queues to the
     * emulator thread, so a rapid sequence is one chord. */
    struct Chord { const wchar_t* name; KBD_KEYS keys[3]; int n; };
    static const Chord chords[] = {
        { L"winlogo",   { KBD_lwindows, KBD_NONE, KBD_NONE }, 1 },
        { L"winmenu",   { KBD_rwinmenu, KBD_NONE, KBD_NONE }, 1 },
        { L"alttab",    { KBD_leftalt, KBD_tab, KBD_NONE }, 2 },
        { L"altsysrq",  { KBD_leftalt, KBD_printscreen, KBD_NONE }, 2 },
        { L"ctrlesc",   { KBD_leftctrl, KBD_esc, KBD_NONE }, 2 },
        { L"ctrlbreak", { KBD_leftctrl, KBD_pause, KBD_NONE }, 2 },
        { L"cad",       { KBD_leftctrl, KBD_leftalt, KBD_delete }, 3 },
    };
    for (auto& c : chords) {
        if (name != ref new Platform::String(c.name)) continue;
        for (int i = 0; i < c.n; i++) Host_InputKey((int)c.keys[i], 1);
        for (int i = c.n - 1; i >= 0; i--) Host_InputKey((int)c.keys[i], 0);
        return;
    }
}

void MainPage::SaveScreenshot() {
    Host_LockFramebuffer();
    int w = 0, h = 0, pitch = 0;
    uint64_t frame = 0;
    const uint32_t* fb = Host_GetFramebuffer(&w, &h, &pitch, &frame);
    if (!fb || w <= 0 || h <= 0) {
        Host_UnlockFramebuffer();
        Status->Text = Tr(L"スクリーンショット失敗（画面なし）");
        return;
    }
    std::vector<uint32_t> pixels((size_t)w * h);
    for (int y = 0; y < h; y++)
        memcpy(&pixels[(size_t)y * w],
               reinterpret_cast<const byte*>(fb) + (size_t)y * pitch,
               (size_t)w * 4);
    Host_UnlockFramebuffer();
    /* 32bpp BMP (BGRA framebuffer matches BMP byte order). */
    wchar_t name[64];
    SYSTEMTIME st; GetLocalTime(&st);
    swprintf(name, 64, L"screenshot-%04d%02d%02d-%02d%02d%02d.bmp",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    std::string path = ToAnsi(localPath_) + "\\" + ToAnsi(ref new Platform::String(name));
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) { Status->Text = Tr(L"スクリーンショット保存失敗"); return; }
    uint32_t dataSize = (uint32_t)pixels.size() * 4;
    uint8_t hdr[54] = {};
    hdr[0] = 'B'; hdr[1] = 'M';
    *(uint32_t*)(hdr + 2) = 54 + dataSize;
    *(uint32_t*)(hdr + 10) = 54;
    *(uint32_t*)(hdr + 14) = 40;
    *(int32_t*)(hdr + 18) = w;
    *(int32_t*)(hdr + 22) = -h; /* top-down */
    *(uint16_t*)(hdr + 26) = 1;
    *(uint16_t*)(hdr + 28) = 32;
    *(uint32_t*)(hdr + 34) = dataSize;
    fwrite(hdr, 1, 54, f);
    fwrite(pixels.data(), 1, dataSize, f);
    fclose(f);
    Status->Text = Tr(L"保存: ") + ref new Platform::String(name);
}

void MainPage::OnMenuAction(Object^ sender, RoutedEventArgs^ e) {
    auto fe = dynamic_cast<Windows::UI::Xaml::FrameworkElement^>(sender);
    auto action = fe ? dynamic_cast<Platform::String^>(fe->Tag) : nullptr;
    if (!action) return;
    /* patch54fix2: the dispatch chain had grown to 130
     * else-if branches and MSVC hit C1061 (block nesting
     * too deep) near its tail.  Split into three member
     * functions (44/43/43 branches), tried in the original
     * order; each returns true when it handled the action.
     * Branch conditions, bodies and order are unchanged. */
    /* patch59: dock actions handled here so the split
     * dispatch chains do not grow (C1061). */
    if (action->Length() > 5 &&
        wcsncmp(action->Data(), L"dock:", 5) == 0) {
        bool keyboard =
            wcsncmp(action->Data() + 5, L"kb:", 3) == 0;
        const wchar_t* num = action->Data() +
            (keyboard ? 8 : 9);
        SetDock(keyboard, _wtoi(num));
        return;
    }
    /* patch63: quick launch handled here, same reason. */
    if (action == L"quicklaunch") { PickQuickLaunch(); return; }
    /* patch66: PC-98 options, same reason. */
    if (action->Length() > 5 &&
        wcsncmp(action->Data(), L"pc98:", 5) == 0) {
        Host_MenuAction(59, _wtoi(action->Data() + 5));
        Host_VideoRequestState();
        return;
    }
    /* patch71: remaining grey items, same reason. */
    if (action->Length() > 4 &&
        wcsncmp(action->Data(), L"g71:", 4) == 0) {
        HandleGrey71(action);
        return;
    }
    /* patch64: UI language, same reason. */
    if (action == L"uilang:ja" || action == L"uilang:en") {
        SetUiLanguage(action == L"uilang:en" ? 1 : 0);
        return;
    }
    if (OnMenuActionPart1(action, sender, e)) return;
    if (OnMenuActionPart2(action, sender, e)) return;
    OnMenuActionPart3(action, sender, e);
}

bool MainPage::OnMenuActionPart1(Platform::String^ action, Object^ sender, RoutedEventArgs^ e) {
    auto starts = [&action](const wchar_t* prefix) {
        size_t n = wcslen(prefix);
        return action->Length() >= n &&
               wcsncmp(action->Data(), prefix, n) == 0;
    };
    if (action == L"config") { OpenConfigTool(); }
    else if (action == L"configfile") { OnOpenConfig(sender, e); }
    else if (action == L"openimage") { PickAndMount(false); }
    else if (action == L"bootimage") { PickAndMount(true); }
    else if (action == L"datafolder:pick") { PickDataFolder(); }
    else if (action == L"datafolder:sync") { SyncDataFolderOut(false); }
    else if (action == L"datafolder:clear") { ClearDataFolder(); }
    else if (action == L"datafolder:synclarge") {
        /* Toggle already flipped IsChecked (patch51). */
        bool on = dataFolderSyncLargeItem_
            ? dataFolderSyncLargeItem_->IsChecked
            : !DataSyncLargeEnabled();
        ApplicationData::Current->LocalSettings->Values->Insert(
            L"DataFolderSyncLarge", on ? L"1" : L"0");
        UpdateDataFolderMenu();
        Status->Text = on
            ? Tr(L"大容量イメージ（64MB超）も同期します")
            : Tr(L"大容量イメージ（64MB超）は同期しません");
    }
    else if (action == L"exit") {
        /* patch50: write back to the data folder first. */
        SyncDataFolderOut(true);
    } else if (action == L"pause") {
        paused_ = !paused_;
        Host_SetPaused(paused_ ? 1 : 0);
        if (pauseItem_) pauseItem_->IsChecked = paused_;
        Status->Text = paused_ ? Tr(L"一時停止中") : Tr(L"再開");
    } else if (action == L"touchpad") {
        /* Toggle already flipped IsChecked. */
        touchpadMode_ = touchpadItem_ ? touchpadItem_->IsChecked : !touchpadMode_;
        OnTouchpadToggle(sender, e);
    } else if (starts(L"theme:")) {
        /* patch46/47: three-way theme choice.  Persist the new
         * "Theme" key and keep patch46 "LightTheme" in sync
         * for downgrade compatibility. */
        theme_ = action == L"theme:light" ? 1
               : action == L"theme:highcontrast" ? 2 : 0;
        auto values = ApplicationData::Current->LocalSettings->Values;
        values->Insert(L"Theme", theme_ == 1 ? L"light"
                                 : theme_ == 2 ? L"highcontrast"
                                               : L"dark");
        values->Insert(L"LightTheme", theme_ == 1 ? L"1" : L"0");
        UpdateThemeMenuChecks();
        ApplyTheme();
        Status->Text = theme_ == 1 ? Tr(L"ライトテーマ")
                     : theme_ == 2 ? Tr(L"ハイコントラストテーマ")
                                   : Tr(L"ダークテーマ");
    } else if (action == L"vkeyboard") {
        virtualKeyboard_ = virtualKeyboardItem_
            ? virtualKeyboardItem_->IsChecked : !virtualKeyboard_;
        OnVirtualKeyboardToggle(sender, e);
    } else if (starts(L"sound:")) {
        OnSoundDevice(sender, e);
    } else if (action == L"vmreset" || action == L"guestreset" ||
               action == L"apmpower") {
        /* patch33: upstream ResetSystem/RebootGuest/GEN_PowerButton
         * on the emulator thread (host_disk queue).  Reset also
         * clears the pause flag there; mirror it in the UI. */
        if (action != L"apmpower") {
            paused_ = false;
            if (pauseItem_) pauseItem_->IsChecked = false;
        }
        Host_MenuAction(action == L"vmreset" ? 4
                        : action == L"guestreset" ? 5 : 6, 0);
        Status->Text = action == L"vmreset"
            ? Tr(L"仮想マシンをリセット中...")
            : action == L"guestreset" ? Tr(L"ゲストをリセット中...")
                                      : Tr(L"APM電源ボタン");
    } else if (action == L"restartinst") {
        RestartApp();
    } else if (action == L"restartconf") {
        PickConfigAndRestart();
    } else if (action == L"cycleup") {
        Host_MenuAction(1, 0); Status->Text = Tr(L"サイクル増加");
    } else if (action == L"cycledown") {
        Host_MenuAction(2, 0); Status->Text = Tr(L"サイクル減少");
    } else if (starts(L"cycles:")) {
        int cycles = _wtoi(action->Data() + 7);
        Host_MenuAction(3, cycles);
        Status->Text = L"cycles=" + cycles.ToString();
    } else if (action == L"turbo") {
        /* Toggle flipped IsChecked; host state re-syncs it. */
        Host_MenuAction(7, 0);
    } else if (action == L"speednorm") {
        Host_MenuAction(8, 0);
    } else if (action == L"speedup") {
        Host_MenuAction(9, 0);
    } else if (action == L"slowdown") {
        Host_MenuAction(10, 0);
    } else if (action == L"cycauto") {
        Host_MenuAction(11, 0);
    } else if (action == L"editcycles") {
        /* Upstream opens a cycles dialog (GUI_Shortcut 16);
         * here the config tool at [cpu] cycles. */
        OpenConfigToolAt(L"cpu", L"cycles");
        Status->Text = Tr(L"設定ツール: [cpu] cycles を編集");
    } else if (starts(L"core:")) {
        std::string value = ToAnsi(
            ref new Platform::String(action->Data() + 5));
        Host_ConfigApply("cpu", "core", value.c_str());
        Host_CpuRequestState();
        if (value == "auto" || value.rfind("dynamic", 0) == 0)
            Status->Text = Tr(L"JITテスト: core=") +
                FromAnsi(value.c_str()) +
                Tr(L" (UWP動的コード禁止で落ちる可能性あり)");
    } else if (starts(L"cputype:")) {
        std::string value = ToAnsi(
            ref new Platform::String(action->Data() + 8));
        Host_ConfigApply("cpu", "cputype", value.c_str());
        Host_CpuRequestState();
    } else if (starts(L"prevcap:")) {
        std::string value = ToAnsi(
            ref new Platform::String(action->Data() + 8));
        Host_ConfigApply("video", "prevent capture", value.c_str());
        Host_VideoRequestState();
        Status->Text = Tr(L"画面キャプチャ制御: ") +
            FromAnsi(value.c_str()) +
            Tr(L" (UWPではキャプチャ除外は効きません)");
    } else if (starts(L"ratio:")) {
        std::string value = ToAnsi(
            ref new Platform::String(action->Data() + 6));
        Host_ConfigApply("render", "aspect_ratio", value.c_str());
        Host_VideoRequestState();
        Status->Text = Tr(L"アスペクト比: ") + FromAnsi(value.c_str()) +
            (aspectOn_ ? L"" : Tr(L" (アスペクト比に合わせる がOFF)"));
    } else if (action == L"ratioset") {
        OpenConfigToolAt(L"render", L"aspect_ratio");
        Status->Text = Tr(L"設定ツール: [render] aspect_ratio を編集");
    } else if (action == L"aspect") {
        bool on = aspectItem_ ? aspectItem_->IsChecked : !aspectOn_;
        Host_ConfigApply("render", "aspect", on ? "true" : "false");
        Host_VideoRequestState();
    } else if (action == L"resetsize") {
        /* mapper_resetsize: window back to guest size (desktop).
         * TryResizeView is a no-op/fails in fullscreen and on
         * phones; status reports the result. */
        if (bmpW_ > 0 && bmpH_ > 0) {
            auto view = Windows::UI::ViewManagement::
                ApplicationView::GetForCurrentView();
            bool ok = view->TryResizeView(
                Windows::Foundation::Size((float)bmpW_,
                                          (float)(bmpH_ + 48)));
            Status->Text = ok ? Tr(L"ウィンドウサイズを初期化")
                              : Tr(L"ウィンドウサイズ変更不可 (全画面/携帯)");
        }
    } else if (action == L"hidemenu") {
        /* patch55: root-flyout toggle for [sdl] showmenu
         * (patch53 was hide-only).  The ToggleMenuFlyoutItem
         * has already flipped IsChecked when Click fires,
         * same convention as the video-menu "togmenu". */
        bool on = rootShowMenuItem_
                      ? rootShowMenuItem_->IsChecked
                      : !showMenu_;
        if (!on) {
            HideMenuBarWithHint();
        } else {
            Host_ConfigApply("sdl", "showmenu", "true");
            showMenu_ = true;
            showMenuApplied_ = true;
            if (showMenuItem_) showMenuItem_->IsChecked = true;
            MenuBarGrid->Visibility =
                Windows::UI::Xaml::Visibility::Visible;
            Host_VideoRequestState();
        }
    } else if (action == L"togmenu") {
        bool on = showMenuItem_ ? showMenuItem_->IsChecked
                                : !showMenu_;
        if (!on) {
            HideMenuBarWithHint();
        } else {
            Host_ConfigApply("sdl", "showmenu", "true");
            if (rootShowMenuItem_)
                rootShowMenuItem_->IsChecked = true;
            Host_VideoRequestState();
        }
    } else if (action == L"showdetails") {
        bool on = showDetailsItem_ ? showDetailsItem_->IsChecked
                                   : !showDetails_;
        Host_ConfigApply("sdl", "showdetails",
                         on ? "true" : "false");
        Host_VideoRequestState();
    } else if (action == L"titletext") {
        OpenConfigToolAt(L"sdl", L"titlebar");
        Status->Text = Tr(L"設定ツール: [sdl] titlebar を編集");
    } else if (action == L"transparency") {
        OpenConfigToolAt(L"sdl", L"transparency");
        Status->Text = Tr(L"設定ツール: [sdl] transparency (0-90)");
    } else if (starts(L"refreshrate:")) {
        int rate = _wtoi(action->Data() + 12);
        Host_MenuAction(17, rate);
    } else if (action == L"fscaler") {
        bool on = fscalerItem_ ? fscalerItem_->IsChecked
                               : !scalerForced_;
        std::string value = ToAnsi(scalerType_) +
                            (on ? " forced" : "");
        Host_ConfigApply("render", "scaler", value.c_str());
        scalerApplied_ = true;
        Host_VideoRequestState();
        Status->Text = on ? Tr(L"スケーラ強制使用: ON (整数倍率の上限なし)")
                          : Tr(L"スケーラ強制使用: OFF");
    } else if (starts(L"scaler:")) {
        std::string value = ToAnsi(
            ref new Platform::String(action->Data() + 7));
        std::string full = value + (scalerForced_ ? " forced" : "");
        Host_ConfigApply("render", "scaler", full.c_str());
        scalerApplied_ = true;
        Host_VideoRequestState();
        Status->Text = Tr(L"スケーラ: ") + FromAnsi(value.c_str()) +
            Tr(L" (整数スケーリング)");
    } else if (action == L"output:surface") {
        Host_ConfigApply("sdl", "output", "surface");
        Host_VideoRequestState();
        Status->Text = Tr(L"出力: Surface (UWP固定)");
    } else if (action == L"doublescan") {
        bool on = doublescanItem_ ? doublescanItem_->IsChecked
                                  : true;
        Host_ConfigApply("render", "doublescan",
                         on ? "true" : "false");
        Host_VideoRequestState();
    } else if (action == L"modeswitch") {
        bool on = modeswitchItem_ ? modeswitchItem_->IsChecked
                                  : false;
        Host_ConfigApply("render", "modeswitch",
                         on ? "true" : "false");
        Host_VideoRequestState();
    } else { return false; }
    return true;
}

bool MainPage::OnMenuActionPart2(Platform::String^ action, Object^ sender, RoutedEventArgs^ e) {
    (void)sender; (void)e; /* unused in this part */
    auto starts = [&action](const wchar_t* prefix) {
        size_t n = wcslen(prefix);
        return action->Length() >= n &&
               wcsncmp(action->Data(), prefix, n) == 0;
    };
    if (starts(L"vsync:")) {
        Host_MenuAction(16, _wtoi(action->Data() + 6));
        Host_VideoRequestState();
    } else if (action == L"vsyncrate") {
        OpenConfigToolAt(L"vsync", L"vsyncrate");
        Status->Text = Tr(L"設定ツール: [vsync] vsyncrate を編集");
    } else if (starts(L"overscan:")) {
        std::string value = ToAnsi(
            ref new Platform::String(action->Data() + 9));
        Host_ConfigApply("sdl", "overscan", value.c_str());
        Host_VideoRequestState();
    } else if (starts(L"frameskip:")) {
        std::string value = ToAnsi(
            ref new Platform::String(action->Data() + 10));
        Host_ConfigApply("render", "frameskip", value.c_str());
        Host_VideoRequestState();
    } else if (action == L"clearscreen") {
        Host_MenuAction(12, 0);
    } else if (action == L"char9") {
        bool on = char9Item_ ? char9Item_->IsChecked : true;
        Host_ConfigApply("render", "char9", on ? "true" : "false");
        Host_VideoRequestState();
    } else if (action == L"textbg") {
        Host_MenuAction(13, 0);
    } else if (action == L"textblink") {
        Host_MenuAction(14, 0);
    } else if (starts(L"lines:")) {
        Host_MenuAction(15, _wtoi(action->Data() + 6));
    } else if (starts(L"machine:")) {
        /* [dosbox] machine is OnlyAtStart: stored now, effective
         * after saving the config and restarting the app. */
        std::string value = ToAnsi(
            ref new Platform::String(action->Data() + 8));
        Host_ConfigApply("dosbox", "machine", value.c_str());
        Host_VideoRequestState();
        Status->Text = Tr(L"マシン: ") + FromAnsi(value.c_str()) +
            Tr(L" [要再起動] 設定を保存して再起動してください");
    } else if (action == L"machineedit") {
        OpenConfigToolAt(L"dosbox", L"machine");
        Status->Text = Tr(L"設定ツール: [dosbox] machine [要再起動]");
    } else if (starts(L"vmemsize:")) {
        /* [video] vmemsize is WhenIdle; read in VGA_Reset. */
        std::string value = ToAnsi(
            ref new Platform::String(action->Data() + 9));
        Host_ConfigApply("video", "vmemsize", value.c_str());
        Host_VideoRequestState();
        Status->Text = Tr(L"ビデオメモリ: ") +
            FromAnsi(value.c_str()) +
            Tr(L" (リセット/再起動で反映)");
    } else if (starts(L"rotation:")) {
        rotation_ = _wtoi(action->Data() + 9);
        ApplicationData::Current->LocalSettings->Values->Insert(
            L"VideoRotation", rotation_.ToString());
        for (auto& t : g_rotationItems)
            if (t.item)
                t.item->IsChecked =
                    rotation_ == _wtoi(FromAnsi(t.value)->Data());
        dispW_ = dispH_ = 0; /* force rect recompute */
        Status->Text = Tr(L"画面回転: ") + rotation_.ToString() + L"°";
    } else if (starts(L"dosver:")) {
        /* Live dos.version write on the emulator thread. */
        Host_MenuAction(18, _wtoi(action->Data() + 7));
        Host_DosRequestState();
    } else if (action == L"dosveredit") {
        OpenConfigToolAt(L"dos", L"ver");
        Status->Text = Tr(L"設定ツール: [dos] ver (保存→再起動、即時変更はプリセット) ");
    } else if (starts(L"doslfn:")) {
        Host_MenuAction(19, _wtoi(action->Data() + 7));
        Host_DosRequestState();
    } else if (starts(L"dosems:")) {
        Host_MenuAction(20, _wtoi(action->Data() + 7));
        Host_DosRequestState();
        Status->Text = Tr(L"EMS切替中...");
    } else if (action == L"dosmouse") {
        Host_MenuAction(21, 0); Host_DosRequestState();
    } else if (action == L"dosmousey") {
        Host_MenuAction(22, 0); Host_DosRequestState();
    } else if (action == L"dosmousesens") {
        OpenConfigToolAt(L"sdl", L"sensitivity");
        Status->Text = Tr(L"設定ツール: [sdl] sensitivity");
    } else if (action == L"dosxms") {
        /* [dos] xms is read at DOS/XMS startup: stored now,
         * effective after guest reset / app restart. */
        bool on = dosXmsItem_ ? dosXmsItem_->IsChecked : true;
        Host_ConfigApply("dos", "xms", on ? "true" : "false");
        Host_DosRequestState();
        Status->Text = on ? Tr(L"XMS: 有効 (リセット/再起動で反映)")
                          : Tr(L"XMS: 無効 (リセット/再起動で反映)");
    } else if (action == L"dosumb") {
        bool on = dosUmbItem_ ? dosUmbItem_->IsChecked : true;
        Host_ConfigApply("dos", "umb", on ? "true" : "false");
        Host_DosRequestState();
        Status->Text = on ? Tr(L"UMB: 有効 (リセット/再起動で反映)")
                          : Tr(L"UMB: 無効 (リセット/再起動で反映)");
    } else if (action == L"doskeyboardlayout") {
        OpenConfigToolAt(L"dos", L"keyboardlayout");
        Status->Text = Tr(L"設定ツール: [dos] keyboardlayout");
    } else if (action == L"doscountry") {
        OpenConfigToolAt(L"dos", L"country");
        Status->Text = Tr(L"設定ツール: [dos] country [要再起動]");
    } else if (action == L"doscustomcodepage") {
        OpenConfigToolAt(L"dos", L"customcodepage");
        Status->Text = Tr(L"設定ツール: [dos] customcodepage");
    } else if (starts(L"dosv:")) {
        /* patch49: [dosv] dosv is OnlyAtStart (read once in
         * DOSBOX_RealInit), so this only stores the choice:
         * LocalSettings for the next launch (host_main applies
         * it over the conf) plus the live config value so a
         * config-tool save persists it into the conf too.
         * VM/guest reset does not reflect it; use
         * 今すぐ再起動して反映 (app restart).  VGA machines
         * only -- other machines disable DOS/V at startup. */
        std::string value = ToAnsi(
            ref new Platform::String(action->Data() + 5));
        dosvMode_ = FromAnsi(value.c_str());
        ApplicationData::Current->LocalSettings->Values->Insert(
            L"DosvMode", dosvMode_);
        Host_SetDosvMode(value.c_str());
        Host_ConfigApply("dosv", "dosv", value.c_str());
        Host_DosRequestState();
        for (auto& t : g_dosvItems)
            if (t.item) t.item->IsChecked = value == t.value;
        Status->Text = Tr(L"DOS/Vモード: ") + dosvMode_ +
            Tr(L" [要アプリ再起動] DOS→DOS/Vモード→今すぐ再起動して反映");
    } else if (action == L"dosvrestart") {
        RestartApp();
    } else if (action == L"dosvedit") {
        OpenConfigToolAt(L"dosv", L"dosv");
        Status->Text = Tr(L"設定ツール: [dosv] dosv [要アプリ再起動]");
    } else if (action == L"doshddrate") {
        Host_MenuAction(23, 0); Host_DosRequestState();
    } else if (action == L"dosfloppyrate") {
        Host_MenuAction(24, 0); Host_DosRequestState();
    } else if (action == L"dosa20") {
        Host_MenuAction(25, 0); Host_DosRequestState();
    } else if (action == L"dosquickreboot") {
        Host_MenuAction(26, 0); Host_DosRequestState();
    } else if (action == L"dossynctime") {
        Host_MenuAction(27, 0); Host_DosRequestState();
    } else if (action == L"dosshellcmd") {
        Host_MenuAction(28, 0); Host_DosRequestState();
    } else if (action == L"doswinautorun") {
        Host_MenuAction(29, 0); Host_DosRequestState();
    } else if (action == L"doswintranspath") {
        Host_MenuAction(30, 0); Host_DosRequestState();
    } else if (action == L"doswinwait") {
        Host_MenuAction(31, 0); Host_DosRequestState();
    } else if (action == L"doswinquiet") {
        Host_MenuAction(32, 0); Host_DosRequestState();
    } else if (action == L"dosrescan") {
        Host_MenuAction(33, 0);
    } else if (action == L"dosswapfd") {
        Host_MenuAction(34, 0);
    } else if (action == L"dosswapcd") {
        Host_MenuAction(35, 0);
    } else if (action == L"fullscreen") {
        auto view = Windows::UI::ViewManagement::ApplicationView::GetForCurrentView();
        if (view->IsFullScreenMode) view->ExitFullScreenMode();
        else view->TryEnterFullScreenMode();
        UpdateFullscreenMenuCheck(); /* patch58 */
    } else if (action == L"screenshot") {
        SaveScreenshot();
    } else { return false; }
    return true;
}

bool MainPage::OnMenuActionPart3(Platform::String^ action, Object^ sender, RoutedEventArgs^ e) {
    (void)sender; (void)e; /* unused in this part */
    auto starts = [&action](const wchar_t* prefix) {
        size_t n = wcslen(prefix);
        return action->Length() >= n &&
               wcsncmp(action->Data(), prefix, n) == 0;
    };
    if (starts(L"sendkey:")) {
        SendSpecialKey(ref new Platform::String(action->Data() + 8));
    } else if (starts(L"drivemount:")) {
        PickAndMount(false, action->Data()[11]);
    } else if (starts(L"driveboot:")) {
        PickAndMount(true, action->Data()[10]);
    } else if (starts(L"driveunmount:")) {
        ClearFolderMountSetting(action->Data()[13]); /* patch48 */
        Host_UnmountDrive(action->Data()[13]);
        Status->Text = Tr(L"マウント解除要求");
    } else if (starts(L"drivemulti:")) { /* patch42 */
        PickAndMountMultiple(action->Data()[11]);
    } else if (starts(L"drivearc:")) {
        PickAndMountArchive(action->Data()[9]);
    } else if (starts(L"driveswap:")) {
        Host_MenuAction(36, action->Data()[10] - L'A');
    } else if (starts(L"driverescan:")) {
        Host_MenuAction(37, action->Data()[12] - L'A');
    } else if (starts(L"driveinfo:")) {
        wchar_t title[32];
        swprintf(title, 32, Tr(L"ドライブ情報 %c:")->Data(),
                 action->Data()[10]);
        OpenInfoPanel(ref new Platform::String(title), 3,
                      action->Data()[10]);
    } else if (starts(L"drivefolderhdd:")) { /* patch48 */
        PickAndMountFolder(action->Data()[15], 0);
    } else if (starts(L"drivefoldercd:")) {
        PickAndMountFolder(action->Data()[14], 1);
    } else if (starts(L"drivefolderfd:")) {
        PickAndMountFolder(action->Data()[14], 2);
    } else if (starts(L"drivewriteback:")) {
        WriteBackFolder(action->Data()[15]);
    } else if (starts(L"drivefro:") || starts(L"driveiro:")) {
        bool folder = starts(L"drivefro:");
        int drive = action->Data()[9];
        int d = drive - 'A';
        if (d >= 0 && d < 26) {
            bool on = folder
                ? (driveFroItems_[d] && driveFroItems_[d]->IsChecked)
                : (driveIroItems_[d] && driveIroItems_[d]->IsChecked);
            if (folder) driveFro_[d] = on; else driveIro_[d] = on;
            wchar_t key[16];
            swprintf(key, 16, folder ? L"DriveFro_%c" : L"DriveIro_%c",
                     (wchar_t)drive);
            ApplicationData::Current->LocalSettings->Values->Insert(
                ref new Platform::String(key), on ? L"1" : L"0");
            Host_SetMountReadOnly(drive, folder ? 0 : 1, on ? 1 : 0);
        }
    } else if (starts(L"drivebootdrv:")) {
        Host_MenuAction(38, action->Data()[13] - L'A');
        Status->Text = Tr(L"ブート要求");
    } else if (starts(L"drivesaveimg:")) {
        PickAndSaveDriveImage(action->Data()[13]);
    } else if (action == L"swapfdpick") {
        PickAndReplace(0);
    } else if (action == L"swapcdpick") {
        PickAndReplace(1);
    } else if (action == L"createimage") {
        OpenCreatePanel();
    } else if (action == L"drivenumbers") {
        OpenInfoPanel(Tr(L"マウントされたドライブ番号"), 1, 0);
    } else if (action == L"idestatus") {
        OpenInfoPanel(Tr(L"IDE ディスク・CD の状態"), 2, 0);
    } else if (action == L"url_home") {
        Windows::System::Launcher::LaunchUriAsync(
            ref new Windows::Foundation::Uri(L"https://dosbox-x.com/"));
    } else if (action == L"url_wiki") {
        Windows::System::Launcher::LaunchUriAsync(
            ref new Windows::Foundation::Uri(L"https://dosbox-x.com/wiki"));
    } else if (action == L"url_issue") {
        Windows::System::Launcher::LaunchUriAsync(
            ref new Windows::Foundation::Uri(
                L"https://github.com/joncampbell123/dosbox-x/issues"));
    } else if (action == L"volup") {
        Host_MenuAction(39, 0); Host_SoundClipRequestState();
    } else if (action == L"voldown") {
        Host_MenuAction(40, 0); Host_SoundClipRequestState();
    } else if (action == L"recvolup") {
        Host_MenuAction(41, 0); Host_SoundClipRequestState();
    } else if (action == L"recvoldown") {
        Host_MenuAction(42, 0); Host_SoundClipRequestState();
    } else if (action == L"mixerinfo") {
        OpenInfoPanel(Tr(L"音量ミキサのボリューム"), 4, 0);
    } else if (action == L"sbinfo") {
        OpenInfoPanel(Tr(L"Sound Blaster設定"), 5, 0);
    } else if (action == L"midiinfo") {
        OpenInfoPanel(Tr(L"MIDI/OPLデバイス設定"), 6, 0);
    } else if (action == L"mute") {
        Host_MenuAction(43, 0); Host_SoundClipRequestState();
    } else if (action == L"swapstereo") {
        Host_MenuAction(44, 0); Host_SoundClipRequestState();
    } else if (action == L"clip:quickedit") {
        Host_MenuAction(45, 0); Host_SoundClipRequestState();
    } else if (starts(L"clipbutton:")) {
        Host_MenuAction(46, _wtoi(action->Data() + 11));
        Host_SoundClipRequestState();
    } else if (action == L"clip:device") {
        Host_MenuAction(47, 0); Host_SoundClipRequestState();
    } else if (action == L"clip:dosapi") {
        Host_MenuAction(48, 0); Host_SoundClipRequestState();
    } else if (action == L"clip:bios") {
        Host_MenuAction(49, 0); Host_SoundClipRequestState();
    } else if (action == L"clip:copyall") {
        Host_MenuAction(50, 0);
    } else if (action == L"clip:paste") {
        /* Refresh the cache from the UWP clipboard first, so
         * paste uses the current host text even if a
         * ContentChanged was missed while backgrounded. */
        SyncClipboardFromUwp(true);
    } else if (action == L"clip:pastestop") {
        Host_MenuAction(52, 0); Host_SoundClipRequestState();
    } else if (starts(L"hostkey:")) {
        Host_MenuAction(53, _wtoi(action->Data() + 8));
        Host_SoundClipRequestState();
    } else if (action == L"about") {
        Status->Text = L"DOSBox-X W10M (UWP frontend)";
    }
    else { return false; }
    return true;
}

/* patch35: reflect Host_CpuState in the CPU menu checks.
 * Called from OnTick when the state generation changes. */
void MainPage::UpdateCpuMenuChecks() {
    char buf[256];
    int gen = Host_CpuState(buf, sizeof(buf));
    if (gen == cpuStateGen_) return;
    cpuStateGen_ = gen;
    std::string state(buf);
    auto field = [&state](const char* key) {
        std::string k = std::string(key) + "=";
        size_t pos = state.find(k);
        if (pos == std::string::npos) return std::string();
        pos += k.size();
        size_t end = state.find(';', pos);
        return state.substr(pos, end == std::string::npos
                                     ? std::string::npos
                                     : end - pos);
    };
    if (turboItem_) turboItem_->IsChecked = field("turbo") == "1";
    std::string autocycle = field("autocycle");
    if (autoCycleItem_) {
        autoCycleItem_->IsChecked = autocycle != "off" &&
                                    !autocycle.empty();
        autoCycleItem_->Text =
            autocycle == "max" ? Tr(L"自動サイクル設定 [最大]")
            : autocycle == "auto" ? Tr(L"自動サイクル設定 [自動]")
                                  : Tr(L"自動サイクル設定 [無効]");
    }
    std::string core = field("core");
    for (auto& t : g_cpuCoreItems)
        if (t.item) t.item->IsChecked = core == t.value;
    std::string cputype = field("cputype");
    for (auto& t : g_cpuTypeItems)
        if (t.item) t.item->IsChecked = cputype == t.value;
    cpuCycleMax_ = _atoi64(field("cyclemax").c_str());
}

/* patch39: reflect Host_VideoState in the video menu checks and
 * frontend display state.  Called from OnTick on generation
 * change; the state is re-queried with the CPU state (~2 s) so
 * config-tool edits show up too. */
void MainPage::UpdateVideoMenuChecks() {
    char buf[1536]; /* patch66: + pc98* fields */
    int gen = Host_VideoState(buf, sizeof(buf));
    if (gen == videoStateGen_) return;
    videoStateGen_ = gen;
    std::string state(buf);
    auto field = [&state](const char* key) {
        std::string k = std::string(key) + "=";
        size_t pos = state.find(k);
        if (pos == std::string::npos) return std::string();
        pos += k.size();
        size_t end = state.find(';', pos);
        return state.substr(pos, end == std::string::npos
                                     ? std::string::npos
                                     : end - pos);
    };
    auto syncList = [](std::vector<CpuMenuToggle>& list,
                       const std::string& value) {
        for (auto& t : list)
            if (t.item) t.item->IsChecked = value == t.value;
    };
    aspectOn_ = field("aspect") == "1";
    if (aspectItem_) aspectItem_->IsChecked = aspectOn_;
    /* aspect_ratio "x:y": 0:0 = default 4:3 (checks 4:3, like
     * upstream), -1:-1 = original pixel ratio. */
    std::string ratio = field("aspect_ratio");
    {
        int rx = 0, ry = 0;
        if (sscanf(ratio.c_str(), "%d:%d", &rx, &ry) == 2 &&
            rx > 0 && ry > 0)
            aspectRatio_ = (double)rx / ry;
        else if (rx == -1 && ry == -1)
            aspectRatio_ = -1;
        else
            aspectRatio_ = 0;
    }
    syncList(g_ratioItems,
             aspectRatio_ == 0 ? std::string("4:3") : ratio);
    std::string prevcap = field("preventcapture");
    syncList(g_prevcapItems,
             prevcap.empty() ? std::string("none") : prevcap);
    syncList(g_frameskipItems, field("frameskip"));
    syncList(g_overscanItems, field("overscan"));
    syncList(g_vsyncItems, field("vsyncmode"));
    syncList(g_machineItems, field("machine"));
    syncList(g_vmemItems, field("vmemsize"));
    std::string scaler = field("scaler");
    if (!scaler.empty()) scalerType_ = FromAnsi(scaler.c_str());
    scalerForced_ = field("scalerforce") == "1";
    syncList(g_scalerItems, scaler);
    if (fscalerItem_) fscalerItem_->IsChecked = scalerForced_;
    if (char9Item_) char9Item_->IsChecked = field("char9") == "1";
    if (doublescanItem_)
        doublescanItem_->IsChecked = field("doublescan") == "1";
    if (modeswitchItem_)
        modeswitchItem_->IsChecked = field("modeswitch") == "1";
    std::string output = field("output");
    if (surfaceItem_)
        surfaceItem_->IsChecked = output == "surface" ||
                                  output == "default" ||
                                  output == "auto" || output.empty();
    overscan_ = atoi(field("overscan").c_str());
    /* Overscan border color on the guest-area background. */
    {
        unsigned int rgb = 0;
        if (sscanf(field("overscancolor").c_str(), "%x", &rgb) == 1 &&
            overscan_ > 0)
            GuestArea->Background =
                ref new Windows::UI::Xaml::Media::SolidColorBrush(
                    Windows::UI::ColorHelper::FromArgb(
                        255, (byte)((rgb >> 16) & 0xFF),
                        (byte)((rgb >> 8) & 0xFF),
                        (byte)(rgb & 0xFF)));
        else
            GuestArea->Background =
                ref new Windows::UI::Xaml::Media::SolidColorBrush(
                    Windows::UI::Colors::Black);
    }
    showDetails_ = field("showdetails") == "1";
    if (showDetailsItem_) showDetailsItem_->IsChecked = showDetails_;
    showMenu_ = field("showmenu") == "1";
    if (showMenuItem_) showMenuItem_->IsChecked = showMenu_;
    if (rootShowMenuItem_)
        rootShowMenuItem_->IsChecked = showMenu_;
    /* Only on change: the top-edge reveal (OnPointerMoved) owns
     * visibility while showmenu is off. */
    if (showMenu_ != showMenuApplied_) {
        showMenuApplied_ = showMenu_;
        MenuBarGrid->Visibility = showMenu_
            ? Windows::UI::Xaml::Visibility::Visible
            : Windows::UI::Xaml::Visibility::Collapsed;
    }
    /* [sdl] transparency 0..90 -> guest image opacity.  The
     * window itself cannot be made transparent in UWP; this is
     * the closest frontend equivalent. */
    {
        int t = atoi(field("transparency").c_str());
        if (t < 0) t = 0;
        if (t > 90) t = 90;
        Screen->Opacity = 1.0; /* yu: no transparency (perf) */ (void)t;
    }
    /* [sdl] titlebar -> application view title. */
    {
        std::string title = field("titlebar");
        auto view = Windows::UI::ViewManagement::
            ApplicationView::GetForCurrentView();
        Platform::String^ want = FromAnsi(title.c_str());
        if (view->Title != want) view->Title = want;
    }
    /* patch66 PC-98 options: checks from the live globals,
     * whole submenu enabled only while PC-98 is running
     * (upstream .enable(IS_PC98_ARCH)).  The toggle click
     * flips IsChecked locally first; the next state poll
     * (queued by the action) corrects it. */
    {
        bool active = field("pc98active") == "1";
        for (auto& t : g_pc98Items) {
            if (!t.item) continue;
            t.item->IsChecked = field(t.value) == "1";
            t.item->IsEnabled = active;
        }
        syncList(g_pc98PitItems, field("pc98pit"));
        for (auto& t : g_pc98PitItems)
            if (t.item) t.item->IsEnabled = active;
        for (auto& item : g_pc98ClearItems)
            if (item) item->IsEnabled = active;
    }
    dispW_ = dispH_ = 0; /* force display rect recompute */
}

/* patch41: reflect Host_DosState in the DOS menu checks.
 * Called from OnTick on generation change; re-queried with the
 * CPU/video state (~2 s) so guest VER/LFN changes show too. */
void MainPage::UpdateDosMenuChecks() {
    char buf[768];
    int gen = Host_DosState(buf, sizeof(buf));
    if (gen == dosStateGen_) return;
    dosStateGen_ = gen;
    std::string state(buf);
    auto field = [&state](const char* key) {
        std::string k = std::string(key) + "=";
        size_t pos = state.find(k);
        if (pos == std::string::npos) return std::string();
        pos += k.size();
        size_t end = state.find(';', pos);
        return state.substr(pos, end == std::string::npos
                                     ? std::string::npos
                                     : end - pos);
    };
    auto syncList = [](std::vector<CpuMenuToggle>& list,
                       const std::string& value) {
        for (auto& t : list)
            if (t.item) t.item->IsChecked = value == t.value;
    };
    /* vermaj*100+vermin matches the preset values (330 etc.);
     * a custom version checks none, like upstream. */
    int ver = atoi(field("vermaj").c_str()) * 100 +
              atoi(field("vermin").c_str());
    char verbuf[16];
    _snprintf(verbuf, sizeof(verbuf), "%d", ver);
    syncList(g_dosVerItems, verbuf);
    /* lfn -2 (autostart) checks auto, like upstream dos.cpp
     * only checks -1/1/0 -- autostart shows none there; we
     * check auto since the behaviour is auto at start. */
    std::string lfn = field("lfn");
    syncList(g_dosLfnItems, lfn == "-2" ? std::string("-1") : lfn);
    std::string ems = field("ems");
    syncList(g_dosEmsItems,
             ems == "1" ? std::string("true")
             : ems == "0" ? std::string("false") : ems);
    if (dosXmsItem_) dosXmsItem_->IsChecked = field("xms") == "1";
    if (dosUmbItem_) dosUmbItem_->IsChecked = field("umb") == "1";
    if (dosMouseItem_)
        dosMouseItem_->IsChecked = field("mouseint33") == "1";
    if (dosMouseYItem_)
        dosMouseYItem_->IsChecked = field("mouseyrev") == "1";
    if (dosHddRateItem_)
        dosHddRateItem_->IsChecked = field("hddrate") != "0" &&
                                     !field("hddrate").empty();
    if (dosFloppyRateItem_)
        dosFloppyRateItem_->IsChecked =
            field("floppyrate") != "0" &&
            !field("floppyrate").empty();
    if (dosA20Item_) dosA20Item_->IsChecked = field("a20") == "1";
    if (dosQuickRebootItem_)
        dosQuickRebootItem_->IsChecked =
            field("quickreboot") == "1";
    if (dosSyncTimeItem_)
        dosSyncTimeItem_->IsChecked = field("synctime") == "1";
    if (dosShellCmdItem_)
        dosShellCmdItem_->IsChecked = field("shellcmd") == "1";
    if (dosWinAutorunItem_)
        dosWinAutorunItem_->IsChecked =
            field("winautorun") == "1";
    if (dosWinTranspathItem_)
        dosWinTranspathItem_->IsChecked =
            field("starttranspath") == "1";
    if (dosWinWaitItem_)
        dosWinWaitItem_->IsChecked = field("startwait") == "1";
    if (dosWinQuietItem_)
        dosWinQuietItem_->IsChecked = field("startquiet") == "1";
    /* patch49: DOS/V checks follow the configured [dosv] dosv
     * (pending value); dosvactive is what is actually running
     * until the next app launch.  cn/tw conf aliases map to
     * chs/cht menu values. */
    {
        std::string dosv = field("dosv");
        if (dosv == "cn") dosv = "chs";
        else if (dosv == "tw") dosv = "cht";
        else if (dosv.empty()) dosv = "off";
        syncList(g_dosvItems, dosv);
    }
}

/* patch54: reflect Host_SoundClipState in the sound/
 * clipboard menu checks (same pattern as CPU/video/DOS).
 * Also mirrors quickEdit_/clipMbutton_/hostKey_ for the
 * pointer/key handlers.  Called from OnTick. */
void MainPage::UpdateSoundClipMenuChecks() {
    char buf[384];
    int gen = Host_SoundClipState(buf, sizeof(buf));
    if (gen == soundClipStateGen_) return;
    soundClipStateGen_ = gen;
    std::string state(buf);
    auto field = [&state](const char* key) {
        std::string k = std::string(key) + "=";
        size_t pos = state.find(k);
        if (pos == std::string::npos) return std::string();
        pos += k.size();
        size_t end = state.find(';', pos);
        return state.substr(pos, end == std::string::npos
                                     ? std::string::npos
                                     : end - pos);
    };
    auto syncList = [](std::vector<CpuMenuToggle>& list,
                       const std::string& value) {
        for (auto& t : list)
            if (t.item) t.item->IsChecked = value == t.value;
    };
    if (muteItem_) muteItem_->IsChecked = field("mute") == "1";
    if (swapStereoItem_)
        swapStereoItem_->IsChecked = field("swap") == "1";
    quickEdit_ = field("quickedit") == "1";
    if (quickEditItem_) quickEditItem_->IsChecked = quickEdit_;
    clipMbutton_ = atoi(field("mbutton").c_str());
    if (clipMbutton_ == 0) clipMbutton_ = 3;
    syncList(g_clipButtonItems, field("mbutton"));
    hostKey_ = atoi(field("hostkey").c_str());
    syncList(g_hostKeyItems, field("hostkey"));
    /* Device access 4 = full (checked upstream); 1 = dummy
     * device without access; 0 = disabled in conf (device
     * never added, toggle cannot enable it until restart). */
    if (clipDeviceItem_)
        clipDeviceItem_->IsChecked = field("clipdevice") == "4";
    if (clipDosApiItem_)
        clipDosApiItem_->IsChecked = field("clipdosapi") == "1";
    if (clipBiosPasteItem_)
        clipBiosPasteItem_->IsChecked = field("clipbios") == "1";
}

/* patch54: push guest-side copies (host cache generation
 * changed) to the UWP clipboard.  Called from OnTick.
 * Square/opaque/theme rules do not apply (no UI here). */
void MainPage::SyncClipboardToUwp() {
    int gen = Host_ClipCacheGeneration();
    if (gen == clipCacheGen_) return;
    clipCacheGen_ = gen;
    int size = Host_ClipCacheSize();
    std::vector<wchar_t> buf((size_t)size + 1, L'\0');
    Host_ClipCacheCopy(buf.data(), size + 1);
    Platform::String^ text = ref new Platform::String(buf.data());
    if (text == clipUwpText_) return; /* our own mirror */
    clipUwpText_ = text;
    if (text->Length() == 0) return; /* never clear host clip */
    try {
        using namespace Windows::ApplicationModel::DataTransfer;
        auto package = ref new DataPackage();
        package->SetText(text);
        Clipboard::SetContent(package);
        Clipboard::Flush();
        UiLog(L"clipboard: guest copy pushed to UWP clipboard");
    } catch (...) {
        UiLog(L"clipboard: UWP SetContent failed");
    }
}

/* patch54: pull the UWP clipboard into the host cache.
 * thenPaste enqueues the paste action after the pull, so
 * the menu paste always uses current host text.  Async:
 * GetTextAsync; failures (not foreground, no text format)
 * leave the cache unchanged. */
void MainPage::SyncClipboardFromUwp(bool thenPaste) {
    using namespace Windows::ApplicationModel::DataTransfer;
    DataPackageView^ content = nullptr;
    try {
        content = Clipboard::GetContent();
    } catch (...) {
        content = nullptr;
    }
    if (!content || !content->Contains(StandardDataFormats::Text)) {
        if (thenPaste) {
            Host_MenuAction(51, 0);
            Host_SoundClipRequestState();
        }
        return;
    }
    create_task(content->GetTextAsync())
    .then([this, thenPaste](task<Platform::String^> prev) {
        Platform::String^ text = nullptr;
        try { text = prev.get(); } catch (...) {}
        if (text && text != clipUwpText_) {
            clipUwpText_ = text;
            Host_ClipCacheSet(text->Data());
            clipCacheGen_ = Host_ClipCacheGeneration();
        }
        if (thenPaste) {
            Host_MenuAction(51, 0);
            Host_SoundClipRequestState();
        }
    });
}

void MainPage::OnClipboardContentChanged(Platform::Object^,
                                         Platform::Object^) {
    SyncClipboardFromUwp(false);
}

/* patch39: single display-rect computation shared by the Screen
 * element, PointerToGuest and touchpad sensitivity.
 *  - aspect off: original pixel ratio letterbox (previous
 *    Stretch=Uniform behaviour).
 *  - aspect on: [render] aspect_ratio (0:0 -> 4:3, -1:-1 ->
 *    original) letterbox.
 *  - overscan: border of overscan_ DIP on every side.
 *  - scaler normal/hardware Nx (once picked this session):
 *    integer scale, capped at N unless forced; downscale stays
 *    fractional so small windows/NEO portrait still fit.
 *  - rotation 90/270 swaps the fit box; the element itself is
 *    rotated with a RenderTransform around its center. */
void MainPage::UpdateScreenRect() {
    if (bmpW_ <= 0 || bmpH_ <= 0) return;
    double aw = GuestArea->ActualWidth;
    double ah = GuestArea->ActualHeight;
    if (aw <= 0 || ah <= 0) return;
    double availW = aw - 2.0 * overscan_;
    double availH = ah - 2.0 * overscan_;
    if (availW < 50) availW = 50;
    if (availH < 50) availH = 50;
    double ratio = aspectOn_
        ? (aspectRatio_ > 0 ? aspectRatio_
           : aspectRatio_ < 0 ? (double)bmpW_ / bmpH_
                              : 4.0 / 3.0)
        : (double)bmpW_ / bmpH_;
    bool swapped = rotation_ == 90 || rotation_ == 270;
    double dh = swapped
        ? (availW < availH / ratio ? availW : availH / ratio)
        : (availH < availW / ratio ? availH : availW / ratio);
    if (scalerApplied_ && scalerType_ != L"none") {
        int cap = 0;
        std::string type = ToAnsi(scalerType_);
        for (size_t i = 0; i < type.size(); i++)
            if (type[i] >= '2' && type[i] <= '5')
                cap = type[i] - '0';
        double scale = dh / bmpH_;
        double iscale = (double)(int)scale; /* floor, scale > 0 */
        if (iscale >= 1) {
            if (!scalerForced_ && cap > 0 && iscale > cap)
                iscale = cap;
            dh = iscale * bmpH_;
        }
    }
    double dw = ratio * dh;
    /* patch59 (yu): in portrait the guest screen sits at the
     * top of GuestArea and all letterbox slack collects at
     * the bottom, next to the docked keyboard/touchpad.
     * Landscape keeps the previous centering.  Set before
     * the early return so an orientation flip applies even
     * when the rect size itself is unchanged. */
    Screen->VerticalAlignment = IsPortraitLayout()
        ? Windows::UI::Xaml::VerticalAlignment::Top
        : Windows::UI::Xaml::VerticalAlignment::Center;
    if (dw == dispW_ && dh == dispH_) return;
    dispW_ = dw; dispH_ = dh;
    Screen->Width = dw;
    Screen->Height = dh;
    auto rotate = ref new Windows::UI::Xaml::Media::RotateTransform();
    rotate->Angle = rotation_;
    rotate->CenterX = dw / 2;
    rotate->CenterY = dh / 2;
    Screen->RenderTransform = rotate;
}

void MainPage::OnSoundDevice(Object^ sender, RoutedEventArgs^) {
    Platform::String^ value = nullptr;
    Platform::String^ label = nullptr;
    if (sender == soundSb16Item_)       { value = L"sb16";   label = L"SB16"; }
    else if (sender == soundSbPro2Item_){ value = L"sbpro2"; label = L"SB Pro 2"; }
    else if (sender == soundSb15Item_)  { value = L"sb1.5";  label = L"SB1.5"; }
    else if (sender == soundNoneItem_)  { value = L"none";   label = Tr(L"なし"); }
    if (!value) return;
    soundDevice_ = value;
    ApplicationData::Current->LocalSettings->Values->Insert(
        L"SoundDevice", value);
    /* ToggleMenuFlyoutItem flips its own IsChecked on click; set
     * all four explicitly so exactly one stays checked. */
    UpdateSoundMenuChecks();
    Status->Text = Tr(L"サウンドデバイス: ") + label + Tr(L"（次回起動時に反映）");
}

/* ---- M2 disk mount helpers ---------------------------------------------
 * The core fopen()s image paths directly, and UWP only allows that
 * inside the app container.  So images live in LocalFolder\disks
 * (picker copies them there), a plain folder LocalFolder\c is the
 * default C: drive, and at startup every image already in disks\
 * is auto-mounted via autoexec lines (Host_SetAutoexec).  Hot
 * mounting after picking goes through host_disk's queue instead.
 * Classification/drive assignment here mirrors host_disk.cpp. */
static std::string ToAnsi(Platform::String^ s) {
    /* Core TUs are built without UNICODE: fopen/CreateFileA take
     * ANSI-codepage bytes.  ASCII paths are unaffected. */
    const wchar_t* w = s->Data();
    int n = WideCharToMultiByte(CP_ACP, 0, w, -1, NULL, 0, NULL, NULL);
    if (n <= 1) return std::string();
    std::string out((size_t)n - 1, '\0');
    WideCharToMultiByte(CP_ACP, 0, w, -1, &out[0], n, NULL, NULL);
    return out;
}

static Platform::String^ FromAnsi(const char* s) {
    /* Core strings (config help etc.) are UTF-8; converting via
     * CP_ACP produced invalid surrogates and ComboBox::Append
     * threw InvalidArgument (2026-12-20 config tool crash).
     * Try UTF-8 first, fall back to ACP for legacy paths. */
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                s, -1, NULL, 0);
    UINT cp = CP_UTF8;
    if (n <= 0) {
        cp = CP_ACP;
        n = MultiByteToWideChar(cp, 0, s, -1, NULL, 0);
    }
    if (n <= 1) return ref new Platform::String();
    std::wstring w((size_t)n - 1, L'\0');
    MultiByteToWideChar(cp, cp == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0,
                        s, -1, &w[0], n);
    /* Strip control chars / lone surrogates: ComboBox::Append
     * threw InvalidArgument on some suggested value
     * (2026-12-20 config tool crash). */
    std::wstring clean;
    for (size_t i = 0; i < w.size(); i++) {
        wchar_t c = w[i];
        if (c >= 0xD800 && c <= 0xDBFF) {
            if (i + 1 < w.size() && w[i+1] >= 0xDC00 && w[i+1] <= 0xDFFF) {
                clean += c; clean += w[++i];
            }
            continue;
        }
        if (c >= 0xDC00 && c <= 0xDFFF) continue;
        if (c < 0x20 && c != L'\n' && c != L'\t') continue;
        if (c == 0x7F) continue;
        clean += c;
    }
    return ref new Platform::String(clean.c_str());
}

enum ImgKind { KindFloppy, KindHdd, KindCd };
struct DiskItem { std::string name; unsigned long long size; };

static ImgKind ClassifyImage(const std::string& name, unsigned long long size) {
    std::string ext;
    size_t dot = name.find_last_of('.');
    if (dot != std::string::npos) ext = name.substr(dot);
    for (size_t i = 0; i < ext.size(); i++)
        if (ext[i] >= 'A' && ext[i] <= 'Z') ext[i] += 'a' - 'A';
    if (ext == ".iso" || ext == ".cue" || ext == ".bin" ||
        ext == ".chd" || ext == ".mdf" || ext == ".gog" ||
        ext == ".ins" || ext == ".inst" || ext == ".ccd")
        return KindCd;
    if (ext == ".vhd" || ext == ".hdi" || ext == ".nhd" ||
        ext == ".qcow2")
        return KindHdd;
    if (ext == ".ima" || ext == ".fdi" || ext == ".d88" ||
        ext == ".xdf" || ext == ".hdm" || ext == ".nfd" ||
        ext == ".td0")
        return KindFloppy;
    if (size <= 2880ULL * 1024) return KindFloppy;
    return KindHdd;
}

/* ---- patch50: user data folder sync -------------------------------
 * yu: the UWP app folder (LocalState) is awkward to reach, so let
 * the user pick a folder for dosbox-x.conf and related files.
 * The core fopen()s host paths and cannot reach outside the
 * container (patch48), so this is a sync, not a relocation:
 *
 *   startup:  data folder -> LocalFolder (import, before the
 *             emulator starts, so conf/disks/c edits apply)
 *   menu/exit/suspend/restart:
 *             LocalFolder -> data folder (write-back)
 *   first pick: merge both ways (existing LocalFolder content
 *             initializes the picked folder; newer external
 *             files are imported)
 *
 * Rules: newer modification time wins per file; deletions are
 * never synced (safe side); equal size+mtime is skipped.
 * Scope: root *.conf/*.cfg/*.lng/*.map plus the disks\ and c\
 * trees.  folders\ (already copies of picked folders) and
 * exports\ (transient) are excluded.
 *
 * broadFileSystemAccess was considered and rejected: it is a
 * restricted capability needing user consent in Settings, it
 * grants Windows.Storage access rather than plain fopen()
 * access for the core, and its availability on W10M/NEO
 * sideloads is doubtful.  Sync works everywhere the picker does.
 *
 * patch51: files over 64MiB are excluded from sync in both
 * directions unless 大容量イメージも同期 is enabled (yu:
 * duplicating big HDD images wastes capacity); skipped
 * files are counted and shown in the sync result status.
 *
 * Runtime import (first pick while the guest runs) never
 * overwrites existing disks\/c\ files (the guest may have them
 * open); only missing files are added there.  Conf files still
 * follow newer-wins.  Write-back while the guest writes a disk
 * image can copy an inconsistent image or fail on sharing;
 * pausing first is recommended (status text says so). */
static bool DataRootFileWanted(Platform::String^ name) {
    std::wstring n(name->Data());
    for (auto& c : n) if (c >= L'A' && c <= L'Z') c += 32;
    auto ends = [&n](const wchar_t* ext) {
        size_t m = wcslen(ext);
        return n.size() > m && n.compare(n.size() - m, m, ext) == 0;
    };
    return ends(L".conf") || ends(L".cfg") || ends(L".lng") ||
           ends(L".map");
}

/* patch51: files larger than this are excluded from sync
 * unless the user enables 大容量イメージも同期.  64MiB keeps
 * floppies, small HDD images and all conf/text files syncing
 * while big HDD/CD images stay only where they already are
 * (no duplicate capacity on the other side).  The check is
 * on the source file being copied, in both directions, and
 * applies inside c\ as well as disks\. */
static const unsigned long long kDataSyncLargeThreshold =
    64ULL * 1024 * 1024;

/* Copy src->dst for files where src is newer (or dst missing).
 * root=true applies the data-folder scope filter.  runtimeImport
 * = only add missing files below root (see above).  syncLarge
 * = also copy files over kDataSyncLargeThreshold (patch51);
 * otherwise a large file that would have been copied is
 * counted in skippedLarge instead.  Failures are skipped. */
static task<DataSyncResult> SyncDataTree(
        StorageFolder^ src, StorageFolder^ dst, bool root,
        bool runtimeImport, bool syncLarge) {
    return create_task(src->GetItemsAsync())
    .then([dst, root, runtimeImport, syncLarge](
              Windows::Foundation::Collections::IVectorView<
                  IStorageItem^>^ items) {
        task<DataSyncResult> chain(
            [] { return DataSyncResult{}; });
        for (unsigned int i = 0; i < items->Size; i++) {
            IStorageItem^ item = items->GetAt(i);
            chain = chain.then(
                [item, dst, root, runtimeImport, syncLarge](
                    DataSyncResult acc) -> task<DataSyncResult> {
                if (item->IsOfType(StorageItemTypes::Folder)) {
                    if (root && item->Name != L"disks" &&
                        item->Name != L"c")
                        return task<DataSyncResult>(
                            [acc] { return acc; });
                    StorageFolder^ sub =
                        safe_cast<StorageFolder^>(item);
                    return create_task(dst->CreateFolderAsync(
                            sub->Name,
                            CreationCollisionOption::OpenIfExists))
                    .then([sub, runtimeImport, syncLarge](
                              StorageFolder^ subDst) {
                        return SyncDataTree(sub, subDst, false,
                                            runtimeImport,
                                            syncLarge);
                    })
                    .then([acc](task<DataSyncResult> prev) {
                        DataSyncResult r, total = acc;
                        try { r = prev.get(); } catch (...) {}
                        total.copied += r.copied;
                        total.skippedLarge += r.skippedLarge;
                        return total;
                    });
                }
                StorageFile^ file = safe_cast<StorageFile^>(item);
                if (root && !DataRootFileWanted(file->Name))
                    return task<DataSyncResult>(
                        [acc] { return acc; });
                return create_task(file->GetBasicPropertiesAsync())
                .then([file, dst, root, runtimeImport, syncLarge,
                       acc](task<Windows::Storage::FileProperties::
                                BasicProperties^> prevProps)
                          -> task<DataSyncResult> {
                    Windows::Storage::FileProperties::
                        BasicProperties^ srcProps = nullptr;
                    try { srcProps = prevProps.get(); }
                    catch (...) {}
                    if (!srcProps)
                        return task<DataSyncResult>(
                            [acc] { return acc; });
                    bool large =
                        srcProps->Size > kDataSyncLargeThreshold;
                    return create_task(
                               dst->TryGetItemAsync(file->Name))
                    .then([file, dst, root, runtimeImport,
                           syncLarge, acc, srcProps, large](
                              IStorageItem^ existing)
                              -> task<DataSyncResult> {
                        if (!existing) {
                            if (large && !syncLarge) {
                                DataSyncResult total = acc;
                                total.skippedLarge++;
                                return task<DataSyncResult>(
                                    [total] { return total; });
                            }
                            return create_task(file->CopyAsync(
                                    dst, file->Name,
                                    NameCollisionOption::
                                        FailIfExists))
                            .then([acc](task<StorageFile^> prev) {
                                DataSyncResult total = acc;
                                try {
                                    if (prev.get()) total.copied++;
                                } catch (...) {}
                                return total;
                            });
                        }
                        if (runtimeImport && !root)
                            return task<DataSyncResult>(
                                [acc] { return acc; });
                        StorageFile^ dstFile =
                            safe_cast<StorageFile^>(existing);
                        return create_task(
                                   dstFile->GetBasicPropertiesAsync())
                        .then([file, dst, acc, srcProps, large,
                               syncLarge](Windows::Storage::
                                   FileProperties::BasicProperties^
                                       dstProps)
                                  -> task<DataSyncResult> {
                            /* Newer wins; 1s tolerance so a
                             * just-copied file (mtime rounding)
                             * is not copied straight back. */
                            long long srcT =
                                srcProps->DateModified.UniversalTime;
                            long long dstT =
                                dstProps->DateModified.UniversalTime;
                            bool newer =
                                srcT > dstT + 10000000LL ||
                                (srcT > dstT &&
                                 srcProps->Size != dstProps->Size);
                            if (!newer)
                                return task<DataSyncResult>(
                                    [acc] { return acc; });
                            if (large && !syncLarge) {
                                DataSyncResult total = acc;
                                total.skippedLarge++;
                                return task<DataSyncResult>(
                                    [total] { return total; });
                            }
                            return create_task(file->CopyAsync(
                                    dst, file->Name,
                                    NameCollisionOption::
                                        ReplaceExisting))
                            .then([acc](task<StorageFile^> prev) {
                                DataSyncResult total = acc;
                                try {
                                    if (prev.get()) total.copied++;
                                } catch (...) {}
                                return total;
                            });
                        });
                    });
                });
            });
        }
        return chain;
    });
}

static Platform::String^ DataFolderSetting(const wchar_t* key) {
    auto values = ApplicationData::Current->LocalSettings->Values;
    Platform::String^ k = ref new Platform::String(key);
    if (!values->HasKey(k)) return nullptr;
    return dynamic_cast<Platform::String^>(values->Lookup(k));
}

/* patch51: 大容量イメージも同期 toggle (default OFF). */
static bool DataSyncLargeEnabled() {
    Platform::String^ v =
        DataFolderSetting(L"DataFolderSyncLarge");
    return v && v == L"1";
}

/* Import at startup.  No data folder / inaccessible folder is
 * not an error: the emulator starts with LocalFolder as-is. */
static task<DataSyncResult> ImportDataFolderAtStartup() {
    Platform::String^ token = DataFolderSetting(L"DataFolderToken");
    if (!token || token->Length() == 0)
        return task<DataSyncResult>(
            [] { return DataSyncResult{}; });
    return create_task(Windows::Storage::AccessCache::
        StorageApplicationPermissions::FutureAccessList->
            GetFolderAsync(token))
    .then([](StorageFolder^ external) {
        return SyncDataTree(external,
                            ApplicationData::Current->LocalFolder,
                            true, false, DataSyncLargeEnabled());
    })
    .then([](task<DataSyncResult> prev) {
        DataSyncResult r;
        try { r = prev.get(); } catch (...) {}
        UiLog(L"data folder import files=" +
              r.copied.ToString() + L" skippedLarge=" +
              r.skippedLarge.ToString());
        return r;
    });
}

void MainPage::UpdateDataFolderMenu() {
    if (dataFolderSyncLargeItem_)
        dataFolderSyncLargeItem_->IsChecked =
            DataSyncLargeEnabled(); /* patch51 */
    if (!dataFolderNameItem_) return;
    Platform::String^ path = DataFolderSetting(L"DataFolderPath");
    Platform::String^ name = DataFolderSetting(L"DataFolderName");
    Platform::String^ text = Tr(L"現在: 未指定");
    if (path && path->Length() > 0) text = Tr(L"現在: ") + path;
    else if (name && name->Length() > 0) text = Tr(L"現在: ") + name;
    if (!DataSyncLargeEnabled())
        text += Tr(L"（64MB超は同期除外）"); /* patch51 */
    dataFolderNameItem_->Text = text;
}

void MainPage::PickDataFolder() {
    if (dataSyncBusy_) {
        Status->Text = Tr(L"同期中です");
        return;
    }
    FolderPicker^ picker = ref new FolderPicker();
    picker->SuggestedStartLocation = PickerLocationId::DocumentsLibrary;
    picker->ViewMode = PickerViewMode::List;
    picker->FileTypeFilter->Append(L"*");
    create_task(picker->PickSingleFolderAsync())
    .then([this](task<StorageFolder^> prev) {
        StorageFolder^ picked = nullptr;
        try { picked = prev.get(); } catch (...) {}
        if (!picked) return; /* picker cancelled */
        Platform::String^ token = Windows::Storage::AccessCache::
            StorageApplicationPermissions::FutureAccessList->Add(
                picked);
        auto values = ApplicationData::Current->LocalSettings->Values;
        values->Insert(L"DataFolderToken", token);
        values->Insert(L"DataFolderName", picked->Name);
        values->Insert(L"DataFolderPath", picked->Path);
        UpdateDataFolderMenu();
        /* Initialize/merge: write LocalFolder out first (so an
         * empty picked folder receives conf/disks/c), then
         * import newer external files.  Runtime import never
         * overwrites existing disks\/c\ files. */
        dataSyncBusy_ = true;
        Status->Text = Tr(L"データフォルダ同期中... ") + picked->Path;
        StorageFolder^ local = ApplicationData::Current->LocalFolder;
        bool syncLarge = DataSyncLargeEnabled(); /* patch51 */
        SyncDataTree(local, picked, true, false, syncLarge)
        .then([picked, local, syncLarge](
                  task<DataSyncResult> prev2) {
            DataSyncResult out;
            try { out = prev2.get(); } catch (...) {}
            return SyncDataTree(picked, local, true, true,
                                syncLarge)
            .then([out](task<DataSyncResult> prev3) {
                DataSyncResult in, total = out;
                try { in = prev3.get(); } catch (...) {}
                total.copied += in.copied;
                total.skippedLarge += in.skippedLarge;
                return total;
            });
        })
        .then([this, picked](task<DataSyncResult> prev4) {
            dataSyncBusy_ = false;
            DataSyncResult r;
            try { r = prev4.get(); } catch (...) {}
            Platform::String^ msg =
                Tr(L"データフォルダ指定: ") + picked->Path +
                Tr(L"（同期 ") + r.copied.ToString() + Tr(L" ファイル");
            if (r.skippedLarge > 0)
                msg += Tr(L"、大容量のため除外 ") +
                       r.skippedLarge.ToString() + Tr(L" ファイル");
            msg += Tr(L"、confは次回起動から反映）");
            Status->Text = msg;
        }, task_continuation_context::use_current());
    }, task_continuation_context::use_current());
}

void MainPage::SyncDataFolderOut(bool thenExit) {
    Platform::String^ token = DataFolderSetting(L"DataFolderToken");
    if (!token || token->Length() == 0) {
        if (thenExit)
            Windows::UI::Xaml::Application::Current->Exit();
        else
            Status->Text =
                Tr(L"データフォルダ未指定（拡張設定から指定）");
        return;
    }
    if (dataSyncBusy_) {
        Status->Text = Tr(L"同期中です");
        if (thenExit)
            Windows::UI::Xaml::Application::Current->Exit();
        return;
    }
    dataSyncBusy_ = true;
    Status->Text = Tr(L"データフォルダへ同期中...") +
                   Tr(L"（ゲスト書き込み中は一時停止推奨）");
    create_task(Windows::Storage::AccessCache::
        StorageApplicationPermissions::FutureAccessList->
            GetFolderAsync(token))
    .then([](StorageFolder^ external) {
        return SyncDataTree(ApplicationData::Current->LocalFolder,
                            external, true, false,
                            DataSyncLargeEnabled());
    })
    .then([this, thenExit](task<DataSyncResult> prev) {
        dataSyncBusy_ = false;
        DataSyncResult r;
        r.copied = -1; /* failure sentinel */
        try { r = prev.get(); } catch (...) {}
        if (r.copied >= 0) {
            Platform::String^ msg =
                Tr(L"データフォルダ同期完了: ") +
                r.copied.ToString() + Tr(L" ファイル");
            if (r.skippedLarge > 0)
                msg += Tr(L"（大容量のため除外 ") +
                       r.skippedLarge.ToString() +
                       Tr(L" ファイル）");
            Status->Text = msg;
        } else {
            Status->Text =
                Tr(L"データフォルダ同期失敗（アクセス不可）");
        }
        if (thenExit)
            Windows::UI::Xaml::Application::Current->Exit();
    }, task_continuation_context::use_current());
}

void MainPage::ClearDataFolder() {
    Platform::String^ token = DataFolderSetting(L"DataFolderToken");
    auto values = ApplicationData::Current->LocalSettings->Values;
    const wchar_t* keys[] = { L"DataFolderToken",
                              L"DataFolderName",
                              L"DataFolderPath" };
    for (auto key : keys) {
        Platform::String^ k = ref new Platform::String(key);
        if (values->HasKey(k)) values->Remove(k);
    }
    if (token && token->Length() > 0) {
        auto list = Windows::Storage::AccessCache::
            StorageApplicationPermissions::FutureAccessList;
        if (list->ContainsItem(token)) list->Remove(token);
    }
    UpdateDataFolderMenu();
    Status->Text = Tr(L"データフォルダ指定を解除（ファイルは残ります）");
}

void MainPage::OnLoaded(Object^ sender, RoutedEventArgs^ e) {
    if (started_) return;
    started_ = true;
    StorageFolder^ local = ApplicationData::Current->LocalFolder;
    localPath_ = local->Path;
    /* patch71: save-state folder (Get_Custom_SaveDir) */
    create_task(local->CreateFolderAsync(
        L"save", CreationCollisionOption::OpenIfExists))
    .then([](task<StorageFolder^> prev) {
        try { prev.get(); } catch (...) {}
    });
    /* patch50: import the user data folder first (conf edits
     * there must apply to this launch; disks\c\ must be in
     * place before the scan/mount below).  Failure or no data
     * folder still starts the emulator (M1 path). */
    ImportDataFolderAtStartup()
    .then([this, local](task<DataSyncResult> prev) {
        DataSyncResult r; /* patch51 */
        try { r = prev.get(); } catch (...) {}
        if (r.skippedLarge > 0)
            Status->Text =
                Tr(L"データフォルダ取り込み: 大容量のため除外 ") +
                r.skippedLarge.ToString() +
                Tr(L" ファイル（64MB超）");
        return create_task(local->CreateFolderAsync(
                "disks", CreationCollisionOption::OpenIfExists));
    })
    /* Create disks\ and c\, scan disks\, build autoexec, then
     * start the emulator.  Any failure still starts it (M1 path). */
    .then([this, local](StorageFolder^ disks) {
        return create_task(local->CreateFolderAsync(
                "c", CreationCollisionOption::OpenIfExists))
        .then([disks](StorageFolder^) {
            return create_task(disks->GetFilesAsync());
        });
    })
    .then([](Windows::Foundation::Collections::IVectorView<StorageFile^>^ files) {
        std::vector<task<DiskItem>> tasks;
        for (unsigned int i = 0; i < files->Size; i++) {
            StorageFile^ f = files->GetAt(i);
            std::string name = ToAnsi(f->Name);
            tasks.push_back(create_task(f->GetBasicPropertiesAsync())
                .then([name](Windows::Storage::FileProperties::BasicProperties^ props) {
                    return DiskItem{ name, (unsigned long long)props->Size };
                }));
        }
        return when_all(tasks.begin(), tasks.end());
    })
    .then([this](std::vector<DiskItem> items) {
        std::sort(items.begin(), items.end(),
                  [](const DiskItem& a, const DiskItem& b) { return a.name < b.name; });
        std::string localAnsi = ToAnsi(localPath_);
        bool used[26] = {};
        used[25] = true; /* Z: internal */
        std::string lines;
        bool hddMounted = false;
        for (size_t i = 0; i < items.size(); i++) {
            ImgKind kind = ClassifyImage(items[i].name, items[i].size);
            int first = kind == KindFloppy ? 0 : kind == KindHdd ? 2 : 3;
            int last = kind == KindFloppy ? 1 : 24;
            int drive = -1;
            for (int d = first; d <= last; d++)
                if (!used[d]) { drive = d; break; }
            if (drive < 0) continue;
            used[drive] = true;
            if (kind == KindHdd) hddMounted = true;
            /* Queue a hot mount instead of an autoexec line
             * (patch16).  control->auto_bat_additional is NOT a
             * general command list: shell.cpp RunAdditional()
             * treats each entry as a .BAT file to run (mounting
             * its folder as C:), special-casing only entries that
             * start with "@mount c: ".  Our "@imgmount A \"...\""
             * and "@mount c \"...\"" lines therefore ran as
             * Bad command with triple-quoted IMGMAKE.IMG / c and never
             * mounted anything.  The host_disk queue is drained
             * in GFX_Events once the emulator is up, which is
             * exactly the proven picker-mount path. */
            std::string imgPath = localAnsi + "\\disks\\" + items[i].name;
            UiLog(L"queue startup mount " +
                  FromAnsi(std::string(1, (char)('A' + drive)).c_str()) +
                  L": " + FromAnsi(imgPath.c_str()));
            Host_MountImage(imgPath.c_str(), 'A' + drive);
        }
        /* patch48: restore folder mounts saved by
         * PickAndMountFolder (LocalSettings FolderDest_X /
         * FolderType_X / FolderLabel_X).  Queued after the
         * disks\ images so an explicit folder choice wins its
         * drive; picking an image for the drive clears the
         * setting (ClearFolderMountSetting).  A missing folder
         * just reports mount failed on the host side. */
        {
            auto values =
                ApplicationData::Current->LocalSettings->Values;
            for (int d = 0; d < 25; d++) {
                wchar_t key[20];
                swprintf(key, 20, L"FolderDest_%c", L'A' + d);
                Platform::String^ k = ref new Platform::String(key);
                if (!values->HasKey(k)) continue;
                Platform::String^ dest =
                    dynamic_cast<Platform::String^>(values->Lookup(k));
                if (!dest || dest->Length() == 0) continue;
                swprintf(key, 20, L"FolderType_%c", L'A' + d);
                k = ref new Platform::String(key);
                int type = 0;
                if (values->HasKey(k)) {
                    Platform::String^ t =
                        dynamic_cast<Platform::String^>(
                            values->Lookup(k));
                    if (t == L"1") type = 1;
                    else if (t == L"2") type = 2;
                }
                swprintf(key, 20, L"FolderLabel_%c", L'A' + d);
                k = ref new Platform::String(key);
                std::string label;
                if (values->HasKey(k)) {
                    Platform::String^ lb =
                        dynamic_cast<Platform::String^>(
                            values->Lookup(k));
                    if (lb) label = ToAnsi(lb);
                }
                std::string path = localAnsi + "\\folders\\" +
                                   ToAnsi(dest);
                UiLog(L"queue startup folder mount " + dest);
                Host_MountFolder(path.c_str(), 'A' + d, type,
                                 driveFro_[d] ? 1 : 0,
                                 label.c_str());
            }
        }
        if (!hddMounted) {
            /* Default C: is a plain folder (file exchange area).
             * With an HDD image present, C: is the image instead.
             * NOTE the colon: RunAdditional() only passes through
             * lines starting with "@mount c: " verbatim. */
            lines += "@mount c: \"" + localAnsi + "\\c\" -nl\n";
        }
        UiLog(L"LocalFolder=" + localPath_);
        UiLog(L"autoexec lines:\n" + FromAnsi(lines.c_str()));
        Host_SetLocalFolder(localAnsi.c_str());
        Host_SetAutoexec(lines.c_str());
    })
    .then([this](task<void> prev) {
        try { prev.get(); } catch (...) { /* start anyway */ }
        /* patch31: read LocalFolder\\dosbox-x.conf.  Create a
         * starter file on first run so it can be edited (menu:
         * 設定ファイルを開く).  core=normal and the menu sound
         * device override the file (host_main.cpp). */
        /* patch33: 設定ファイルを用いて再起動で選んだconf
         * (LocalFolderへコピー済み、ファイル名をLocalSettings
         * "ConfigFile"に保存) があればそれを読む。 */
        std::string confName = "dosbox-x.conf";
        {
            auto values = ApplicationData::Current->LocalSettings->Values;
            if (values->HasKey(L"ConfigFile")) {
                auto v = dynamic_cast<Platform::String^>(
                    values->Lookup(L"ConfigFile"));
                if (v && v->Length() > 0) confName = ToAnsi(v);
            }
        }
        configName_ = FromAnsi(confName.c_str());
        std::string confPath = ToAnsi(localPath_) + "\\" + confName;
        FILE *probe = fopen(confPath.c_str(), "rb");
        if (probe) {
            fclose(probe);
        } else if (confName == "dosbox-x.conf") {
            if (FILE *f = fopen(confPath.c_str(), "wb")) {
            static const char tmpl[] =
                "# DOSBox-X W10M configuration\r\n"
                "# The menu sound device and DOS/V mode override this file.\r\n"
                "[dosbox]\r\n"
                "machine=svga_s3\r\n"
                "memsize=64\r\n"
                "[cpu]\r\n"
                /* patch62: cycles=max auto-adjust collapsed to a
                 * tiny estimate on PC (yu measured: fixed 40000
                 * dramatically faster), so the starter template
                 * uses fixed cycles.  40000 ~= Pentium 66MHz on
                 * x86/x64; ARM (NEO, SD617) gets 20000 so the
                 * dynrec core + audio/render threads are not
                 * saturated by default.  Existing conf files are
                 * never rewritten; edit this line to taste. */
#if defined(_M_ARM) || defined(_M_ARM64)
                "cycles=fixed 20000\r\n"
#else
                "cycles=fixed 40000\r\n"
#endif
                "[sblaster]\r\n"
                "sbtype=sb1.5\r\n"
                "# DOS/V: uncomment for Japanese DOS/V (menu: DOS -> DOS/Vモード;\r\n"
                "# the menu choice overrides this file, app restart required).\r\n"
                "#[dosv]\r\n"
                "#dosv=jp\r\n"
                "[autoexec]\r\n";
            fwrite(tmpl, 1, sizeof(tmpl) - 1, f);
            fclose(f);
            }
        }
        UiLog(L"config=" + FromAnsi(confPath.c_str()));
        std::thread([confPath] { Host_RunEmulator(confPath.c_str()); }).detach();
        timer_ = ref new DispatcherTimer();
        timer_->Interval = Windows::Foundation::TimeSpan{ 330000 }; // 33ms
        timer_->Tick += ref new Windows::Foundation::EventHandler<Object^>(this, &MainPage::OnTick);
        timer_->Start();
    }, task_continuation_context::use_current());
}

void MainPage::OnOpenImage(Object^, RoutedEventArgs^) { PickAndMount(false); }
void MainPage::OnBootImage(Object^, RoutedEventArgs^) { PickAndMount(true); }

/* Open the selected conf in LocalFolder in the default editor
 * (patch34: was always dosbox-x.conf; now the ConfigFile chosen
 * via 設定ファイルを用いて再起動, default dosbox-x.conf).
 * Changes apply on next launch. */
void MainPage::OnOpenConfig(Object^, RoutedEventArgs^) {
    auto local = ApplicationData::Current->LocalFolder;
    Platform::String^ name = configName_ ? configName_ : L"dosbox-x.conf";
    create_task(local->GetFileAsync(name))
    .then([](StorageFile^ file) {
        return Windows::System::Launcher::LaunchFileAsync(file);
    })
    .then([this](task<bool> prev) {
        bool ok = false;
        try { ok = prev.get(); } catch (...) {}
        Status->Text = ok
            ? Tr(L"設定ファイル: 編集は次回起動時に反映")
            : Tr(L"設定ファイルを開けなかった");
    }, task_continuation_context::use_current());
}

/* ---- patch34: configuration tool -------------------------------------
 * UWP equivalent of upstream src/gui/sdl_gui.cpp Configuration
 * Tool.  The emulator thread serializes all sections/properties
 * (host_disk.cpp ExecuteConfigSnapshot); this UI only parses the
 * snapshot text and enqueues applies/saves, so control is never
 * touched from the UI thread.  Edits are kept in a pending map
 * keyed "section\nname" so switching sections/searching does not
 * lose them; 適用 sends only values that differ from the snapshot,
 * then re-requests a snapshot (queue order: applies first). */
namespace {
struct ConfigProp {
    std::string section, name, value, def, help;
    int type = 4;   /* Value::Etype; 0 = free-form @data */
    int change = 0; /* Property::Changeable::Value */
    std::vector<std::string> suggested;
};
struct ConfigEditor {
    std::string section, name;
    Windows::UI::Xaml::Controls::ComboBox^ combo = nullptr;
    Windows::UI::Xaml::Controls::TextBox^ text = nullptr;
};
std::vector<std::string> g_cfgSections;
std::vector<ConfigProp> g_cfgProps;
std::map<std::string, std::string> g_cfgPending; /* edited values */
std::vector<ConfigEditor> g_cfgEditors;

std::string ConfigUnescape(const std::string& in) {
    std::string out;
    for (size_t i = 0; i < in.size(); i++) {
        if (in[i] == '\\' && i + 1 < in.size()) {
            char c = in[++i];
            out += c == 't' ? '\t' : c == 'n' ? '\n'
                 : c == 'r' ? '\r' : c;
        } else out += in[i];
    }
    return out;
}
std::vector<std::string> SplitFields(const std::string& line, char sep) {
    std::vector<std::string> out;
    size_t pos = 0;
    for (;;) {
        size_t next = line.find(sep, pos);
        out.push_back(line.substr(pos, next == std::string::npos
                                           ? std::string::npos
                                           : next - pos));
        if (next == std::string::npos) break;
        pos = next + 1;
    }
    return out;
}
std::string CfgKey(const std::string& sec, const std::string& name) {
    return sec + "\n" + name;
}
} /* namespace */

void MainPage::OpenConfigTool() {
    configOpen_ = true;
    ConfigPanel->Visibility = ::Windows::UI::Xaml::Visibility::Visible;
    ConfigTitle->Text = Tr(L"設定ツール — ") +
        (configName_ ? configName_ : L"dosbox-x.conf");
    Status->Text = Tr(L"設定を読み込み中...");
    configSnapshotGen_ = Host_ConfigSnapshotGeneration();
    Host_ConfigRequestSnapshot();
    configTimer_->Start();
}

void MainPage::OpenConfigToolAt(Platform::String^ section,
                                Platform::String^ search) {
    configPendingSection_ = section;
    configPendingSearch_ = search;
    OpenConfigTool();
}

void MainPage::CloseConfigTool() {
    HarvestConfigEditors();
    configOpen_ = false;
    configTimer_->Stop();
    ConfigPanel->Visibility = ::Windows::UI::Xaml::Visibility::Collapsed;
}

void MainPage::OnConfigTimer(Object^, Object^) {
    if (!configOpen_) { configTimer_->Stop(); return; }
    int gen = Host_ConfigSnapshotGeneration();
    if (gen == configSnapshotGen_) return;
    configSnapshotGen_ = gen;
    int size = Host_ConfigSnapshotSize();
    if (size <= 0) {
        Status->Text = Tr(L"設定の読み込みに失敗（エミュレータ未起動？）");
        return;
    }
    std::vector<char> buf((size_t)size + 1);
    Host_ConfigSnapshotCopy(buf.data(), size + 1);
    g_cfgSections.clear();
    g_cfgProps.clear();
    std::string text(buf.data());
    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find('\n', pos);
        std::string line = text.substr(
            pos, eol == std::string::npos ? std::string::npos
                                          : eol - pos);
        pos = eol == std::string::npos ? text.size() : eol + 1;
        if (line.empty()) continue;
        std::vector<std::string> f = SplitFields(line, '\t');
        if (f[0] == "S" && f.size() >= 2) {
            g_cfgSections.push_back(ConfigUnescape(f[1]));
        } else if (f[0] == "P" && f.size() >= 9) {
            ConfigProp p;
            p.section = ConfigUnescape(f[1]);
            p.name = ConfigUnescape(f[2]);
            p.type = atoi(f[3].c_str());
            p.change = atoi(f[4].c_str());
            p.value = ConfigUnescape(f[5]);
            p.def = ConfigUnescape(f[6]);
            p.help = ConfigUnescape(f[7]);
            if (!f[8].empty()) {
                std::vector<std::string> vals = SplitFields(f[8], '\x1f');
                for (auto& v : vals)
                    p.suggested.push_back(ConfigUnescape(v));
            }
            g_cfgProps.push_back(p);
            /* Pending edits that now match the snapshot are done. */
            auto it = g_cfgPending.find(CfgKey(p.section, p.name));
            if (it != g_cfgPending.end() && it->second == p.value)
                g_cfgPending.erase(it);
        }
    }
    /* Refill the section list, keeping the current selection
     * (patch35: a pending section/search from サイクルを編集
     * wins once). */
    Platform::String^ current = configSection_;
    if (configPendingSection_) {
        current = configPendingSection_;
        configPendingSection_ = nullptr;
    }
    configSection_ = nullptr;
    for (size_t i = 0; i < g_cfgSections.size(); i++) {
        Platform::String^ name = FromAnsi(g_cfgSections[i].c_str());
        if (current && name == current) configSection_ = name;
        else if (!current && g_cfgSections[i] == "dosbox")
            configSection_ = name;
    }
    if (!configSection_ && !g_cfgSections.empty())
        configSection_ = FromAnsi(g_cfgSections[0].c_str());
    BuildConfigSections();
    if (configPendingSearch_) {
        /* TextChanged rebuilds props with the new query. */
        Platform::String^ q = configPendingSearch_;
        configPendingSearch_ = nullptr;
        if (ConfigSearchBox->Text != q) ConfigSearchBox->Text = q;
        else BuildConfigProps();
    } else {
        BuildConfigProps();
    }
    Status->Text = Tr(L"設定ツール: ") +
        ((int)g_cfgSections.size()).ToString() + Tr(L" セクション");
}

/* patch44: section buttons (yu: セクションをボタン式に).
 * Square and fully opaque (yu: no rounded corners/transparency). */
void MainPage::BuildConfigSections() {
    using namespace Windows::UI::Xaml::Controls;
    using namespace Windows::UI::Xaml::Media;
    ConfigSectionPanel->Children->Clear();
    for (auto& sec : g_cfgSections) {
        Platform::String^ name = FromAnsi(sec.c_str());
        auto b = ref new Button();
        b->Content = name;
        b->Tag = name;
        b->FontSize = 17;
        b->Padding = Thickness(12, 10, 12, 10);
        b->Margin = Thickness(0, 0, 0, 4);
        b->IsTabStop = false;
        b->HorizontalAlignment =
            ::Windows::UI::Xaml::HorizontalAlignment::Stretch;
        b->HorizontalContentAlignment =
            ::Windows::UI::Xaml::HorizontalAlignment::Left;
        bool selected = (configSection_ && name == configSection_);
        /* patch46/47: accent + accent text when selected
         * (blue/white, yellow/black in high contrast), theme
         * button colors otherwise; explicit border so the
         * button list stays readable in every theme. */
        b->Background = ThemeBrush(selected ? kAccent : kBtnBg);
        b->Foreground = ThemeBrush(selected ? kAccentText : kText);
        b->BorderBrush = ThemeBrush(kBorder);
        b->BorderThickness = Thickness(theme_ == 2 ? 2.0 : 1.0);
        b->Click += ref new RoutedEventHandler(
            this, &MainPage::OnConfigSectionButton);
        ConfigSectionPanel->Children->Append(b);
    }
}

void MainPage::OnConfigSectionButton(Object^ sender, RoutedEventArgs^) {
    if (!configOpen_) return;
    auto b = dynamic_cast<Windows::UI::Xaml::Controls::Button^>(sender);
    if (!b) return;
    HarvestConfigEditors();
    configSection_ = dynamic_cast<Platform::String^>(b->Tag);
    BuildConfigSections();
    BuildConfigProps();
}

void MainPage::OnConfigSearchChanged(
        Object^, Windows::UI::Xaml::Controls::TextChangedEventArgs^) {
    if (!configOpen_) return;
    HarvestConfigEditors();
    BuildConfigProps();
}

void MainPage::HarvestConfigEditors() {
    for (auto& ed : g_cfgEditors) {
        Platform::String^ v = nullptr;
        /* patch57: free-input TextBox (below the ComboBox)
         * wins when present, so values like "fixed 20000"
         * that are not in the suggested list can be entered.
         * Selecting a ComboBox item copies it into the
         * TextBox, so the two never fight. */
        if (ed.text) {
            v = ed.text->Text;
        } else if (ed.combo) {
            auto item = dynamic_cast<Windows::UI::Xaml::Controls::ComboBoxItem^>(
                ed.combo->SelectedItem);
            if (item)
                v = dynamic_cast<Platform::String^>(item->Content);
            else
                v = dynamic_cast<Platform::String^>(
                    ed.combo->SelectedItem);
        } else if (ed.text) {
            v = ed.text->Text;
        }
        if (v) g_cfgPending[CfgKey(ed.section, ed.name)] = ToAnsi(v);
    }
}

void MainPage::BuildConfigProps() {
    using namespace Windows::UI::Xaml::Controls;
    using namespace Windows::UI::Xaml::Media;
    ConfigPropsPanel->Children->Clear();
    g_cfgEditors.clear();
    Platform::String^ secItem = configSection_;
    if (!secItem) return;
    std::string section = ToAnsi(secItem);
    std::string query = ToAnsi(ConfigSearchBox->Text);
    for (auto& c : query)
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    /* patch46: colors via ThemeBrush roles. */
    for (auto& p : g_cfgProps) {
        if (p.section != section) continue;
        if (!query.empty()) {
            std::string hay = p.name + " " + p.help;
            for (auto& c : hay)
                if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
            if (hay.find(query) == std::string::npos) continue;
        }
        auto pending = g_cfgPending.find(CfgKey(p.section, p.name));
        std::string current =
            pending != g_cfgPending.end() ? pending->second : p.value;
        auto row = ref new StackPanel();
        row->Margin = Thickness(0, 0, 0, 14);
        auto label = ref new TextBlock();
        Platform::String^ labelText =
            p.name == "@data" ? Tr(L"(追加コンテンツ)")
                              : FromAnsi(p.name.c_str());
        if (p.change == 2) labelText += Tr(L"  [要再起動]");
        else if (p.change == 1) labelText += Tr(L"  [アイドル時に反映]");
        if (pending != g_cfgPending.end() &&
            pending->second != p.value)
            labelText += L"  *";
        label->Text = labelText;
        label->Foreground = ThemeBrush(kText); /* patch46 */
        label->FontSize = 17;
        label->FontWeight = Windows::UI::Text::FontWeights::SemiBold;
        row->Children->Append(label);
        ConfigEditor ed;
        ed.section = p.section;
        ed.name = p.name;
        std::vector<std::string> choices = p.suggested;
        if (p.type == 2 && choices.empty()) {
            choices.push_back("true");
            choices.push_back("false");
        }
        if (choices.size() > 1) {
            auto combo = ref new ComboBox();
            combo->FontSize = 17;
            combo->MinHeight = 44;
            /* patch47: explicit editor colors (default style
             * text was hard to read in the config tool). */
            combo->Background = ThemeBrush(kEditorBg);
            combo->Foreground = ThemeBrush(kEditorText);
            combo->BorderBrush = ThemeBrush(kEditorBorder);
            combo->BorderThickness =
                Thickness(theme_ == 2 ? 2.0 : 1.0);
            combo->HorizontalAlignment =
                ::Windows::UI::Xaml::HorizontalAlignment::Stretch;
            /* ComboBox.IsEditable is post-10586; instead a
             * current value outside the suggested list is added
             * as an extra item so it is not lost. */
            int sel = -1;
            for (size_t i = 0; i < choices.size(); i++) {
                try {
                    auto item = ref new ComboBoxItem();
                    item->FontSize = 17;
                    item->Foreground = ThemeBrush(kEditorText);
                    item->Content = FromAnsi(choices[i].c_str());
                    combo->Items->Append(item);
                } catch (...) {
                    UiLog(L"config: bad choice for " +
                          FromAnsi(p.name.c_str()));
                    combo->Items->Append(ref new Platform::String(L"(invalid)"));
                }
                if (choices[i] == current) sel = (int)i;
            }
            if (sel < 0) {
                try {
                    auto item = ref new ComboBoxItem();
                    item->FontSize = 17;
                    item->Foreground = ThemeBrush(kEditorText);
                    item->Content = FromAnsi(current.c_str());
                    combo->Items->Append(item);
                } catch (...) {
                    combo->Items->Append(ref new Platform::String(L"(invalid)"));
                }
                sel = (int)choices.size();
            }
            combo->SelectedIndex = sel;
            ed.combo = combo;
            row->Children->Append(combo);
            /* patch57: ComboBox.IsEditable is post-10586, so
             * suggested-value properties (except bool) also get
             * a free-input TextBox prefilled with the current
             * value.  Harvest reads the TextBox; picking a
             * ComboBox item copies it in.  This makes e.g.
             * cycles="fixed 20000" enterable. */
            if (p.type != 2) {
                auto text = ref new TextBox();
                text->FontSize = 17;
                text->MinHeight = 44;
                text->Margin = Thickness(0, 4, 0, 0);
                text->Background = ThemeBrush(kEditorBg);
                text->Foreground = ThemeBrush(kEditorText);
                text->BorderBrush = ThemeBrush(kEditorBorder);
                text->BorderThickness =
                    Thickness(theme_ == 2 ? 2.0 : 1.0);
                text->PlaceholderText =
                    Tr(L"自由入力（例: fixed 20000）");
                text->Text = FromAnsi(current.c_str());
                combo->SelectionChanged +=
                    ref new SelectionChangedEventHandler(
                        [text](Object^ sender,
                               SelectionChangedEventArgs^) {
                            auto cb = dynamic_cast<ComboBox^>(sender);
                            if (!cb) return;
                            auto it =
                                dynamic_cast<ComboBoxItem^>(
                                    cb->SelectedItem);
                            if (it)
                                text->Text = dynamic_cast<
                                    Platform::String^>(it->Content);
                        });
                ed.text = text;
                row->Children->Append(text);
            }
        } else {
            auto text = ref new TextBox();
            text->FontSize = 17;
            text->MinHeight = 44;
            text->Background = ThemeBrush(kEditorBg);
            text->Foreground = ThemeBrush(kEditorText);
            text->BorderBrush = ThemeBrush(kEditorBorder);
            text->BorderThickness =
                Thickness(theme_ == 2 ? 2.0 : 1.0);
            text->Text = FromAnsi(current.c_str());
            if (p.type == 0) { /* free-form section text */
                text->AcceptsReturn = true;
                text->TextWrapping =
                    ::Windows::UI::Xaml::TextWrapping::Wrap;
                text->MinHeight = 120;
            }
            ed.text = text;
            row->Children->Append(text);
        }
        g_cfgEditors.push_back(ed);
        if (!p.help.empty() || !p.def.empty()) {
            auto help = ref new TextBlock();
            Platform::String^ helpText = FromAnsi(p.help.c_str());
            if (!p.def.empty())
                helpText += Tr(L"（既定: ") + FromAnsi(p.def.c_str()) + Tr(L"）");
            help->Text = helpText;
            help->Foreground = ThemeBrush(kMuted); /* patch46/47 */
            help->FontSize = 15; /* patch47: was 14, hard to read */
            help->TextWrapping = ::Windows::UI::Xaml::TextWrapping::Wrap;
            row->Children->Append(help);
        }
        ConfigPropsPanel->Children->Append(row);
    }
    if (ConfigPropsPanel->Children->Size == 0) {
        auto empty = ref new TextBlock();
        empty->Text = Tr(L"（該当するプロパティなし）");
        empty->Foreground = ThemeBrush(kMuted); /* patch46 */
        empty->FontSize = 16;
        ConfigPropsPanel->Children->Append(empty);
    }
}

void MainPage::ApplyConfigEdits(bool saveAfter) {
    HarvestConfigEditors();
    int applied = 0;
    for (auto& p : g_cfgProps) {
        auto it = g_cfgPending.find(CfgKey(p.section, p.name));
        if (it == g_cfgPending.end() || it->second == p.value)
            continue;
        Host_ConfigApply(p.section.c_str(), p.name.c_str(),
                         it->second.c_str());
        applied++;
    }
    if (saveAfter) {
        std::string confPath = ToAnsi(localPath_) + "\\" +
            ToAnsi(configName_ ? configName_ : L"dosbox-x.conf");
        Host_ConfigSave(confPath.c_str(),
                        ConfigSaveAllBox->IsChecked->Value ? 1 : -1);
    }
    Status->Text = saveAfter
        ? Tr(L"設定を適用して保存中...")
        : Tr(L"設定を適用中... (") + applied.ToString() + Tr(L" 件)");
    /* Refresh from the emulator after the queued applies/save. */
    Host_ConfigRequestSnapshot();
}

/* patch33: DOSBox-X インスタンスを再起動.  Upstream relaunches
 * its own process (RebootLanguage in gui/sdl_gui.cpp); the UWP
 * equivalent is CoreApplication::RequestRestartAsync, added in
 * Windows 10 1703 -- after our min 10.0.10586, so guard with
 * ApiInformation and fall back to a status message (the setting
 * still applies on the next manual launch).  LocalSettings
 * (sound device, ConfigFile, keyboard rect...) and LocalFolder
 * disks survive the restart, and startup re-mounts disks\\. */
void MainPage::RestartApp() {
    using namespace Windows::ApplicationModel::Core;
    if (!Windows::Foundation::Metadata::ApiInformation::IsMethodPresent(
            L"Windows.ApplicationModel.Core.CoreApplication",
            L"RequestRestartAsync")) {
        Status->Text = Tr(L"このWindowsでは自動再起動不可（手動で再起動して）");
        return;
    }
    /* patch50: write back to the data folder before restarting
     * (the restart import would otherwise see stale files and
     * the newer-wins rule keeps LocalFolder, but the external
     * copy should still be current for direct editing). */
    Platform::String^ token = DataFolderSetting(L"DataFolderToken");
    if (token && token->Length() > 0 && !dataSyncBusy_ &&
        !restartSynced_) {
        dataSyncBusy_ = true;
        Status->Text = Tr(L"データフォルダへ同期してから再起動...");
        create_task(Windows::Storage::AccessCache::
            StorageApplicationPermissions::FutureAccessList->
                GetFolderAsync(token))
        .then([](StorageFolder^ external) {
            return SyncDataTree(
                ApplicationData::Current->LocalFolder, external,
                true, false, DataSyncLargeEnabled());
        })
        .then([this](task<DataSyncResult> prev) {
            try { prev.get(); } catch (...) {}
            dataSyncBusy_ = false;
            restartSynced_ = true;
            RestartApp();
        }, task_continuation_context::use_current());
        return;
    }
    Status->Text = Tr(L"再起動中...");
    create_task(CoreApplication::RequestRestartAsync(L""))
    .then([this](task<AppRestartFailureReason> prev) {
        /* Only reached on failure; success restarts the process. */
        try {
            if (prev.get() != AppRestartFailureReason::NotInForeground)
                Status->Text = Tr(L"再起動できなかった");
            else
                Status->Text = Tr(L"再起動できなかった（前面でない）");
        } catch (...) {
            Status->Text = Tr(L"再起動できなかった");
        }
    }, task_continuation_context::use_current());
}

/* patch33: 設定ファイルを用いて DOSBox-X を再起動 ...
 * Pick a .conf/.cfg, copy it into LocalFolder (core fopen can
 * only reach the container), remember its file name in
 * LocalSettings "ConfigFile" (OnLoaded reads it), then restart
 * the app.  If auto-restart is unavailable it applies on the
 * next launch, which the status text says. */
void MainPage::PickConfigAndRestart() {
    FileOpenPicker^ picker = ref new FileOpenPicker();
    picker->SuggestedStartLocation = PickerLocationId::DocumentsLibrary;
    picker->ViewMode = PickerViewMode::List;
    picker->FileTypeFilter->Append(L".conf");
    picker->FileTypeFilter->Append(L".cfg");
    create_task(picker->PickSingleFileAsync())
    .then([this](StorageFile^ file) {
        if (!file) return task<StorageFile^>([] { return (StorageFile^)nullptr; });
        StorageFolder^ local = ApplicationData::Current->LocalFolder;
        return create_task(file->CopyAsync(
            local, file->Name, NameCollisionOption::ReplaceExisting));
    })
    .then([this](task<StorageFile^> prev) {
        StorageFile^ copied = nullptr;
        try { copied = prev.get(); } catch (...) {}
        if (!copied) return; /* picker cancelled or copy failed */
        ApplicationData::Current->LocalSettings->Values->Insert(
            L"ConfigFile", copied->Name);
        Status->Text = Tr(L"設定ファイル: ") + copied->Name +
                       Tr(L"（再起動して反映）");
        RestartApp();
    }, task_continuation_context::use_current());
}

void MainPage::PickAndMount(bool boot, int drive) {
    if (drive) ClearFolderMountSetting(drive); /* patch48 */
    FileOpenPicker^ picker = ref new FileOpenPicker();
    picker->SuggestedStartLocation = PickerLocationId::DocumentsLibrary;
    picker->ViewMode = PickerViewMode::List;
    const wchar_t* exts[] = {
        L".img", L".ima", L".vhd", L".iso", L".cue", L".bin",
        L".chd", L".hdi", L".nhd", L".fdi", L".d88", L".xdf",
        L".hdm", L".nfd", L".td0", L".mdf", L".gog", L".ins",
        L".inst", L".ccd", L".qcow2"
    };
    for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); i++)
        picker->FileTypeFilter->Append(ref new Platform::String(exts[i]));
    create_task(picker->PickSingleFileAsync())
    .then([this, boot, drive](StorageFile^ file) {
        if (!file) return task<StorageFile^>([] { return (StorageFile^)nullptr; });
        Status->Text = Tr(L"コピー中... ") + file->Name;
        StorageFolder^ local = ApplicationData::Current->LocalFolder;
        return create_task(local->CreateFolderAsync(
                "disks", CreationCollisionOption::OpenIfExists))
        .then([file](StorageFolder^ disks) {
            /* Copy into the container: the core cannot fopen the
             * original picker path.  Guest writes go to the copy,
             * so NEVER ReplaceExisting (patch16): re-picking the
             * original IMGMAKE.IMG used to overwrite the copy in
             * disks\ that the guest had formatted/written,
             * resurrecting the blank image -- "formatted FD still
             * says No FAT".  If a copy already exists, mount that
             * one; delete it from LocalState\disks manually to
             * start over from the original. */
            return create_task(disks->TryGetItemAsync(file->Name))
            .then([file, disks](IStorageItem^ existing) {
                if (existing) {
                    UiLog(L"reusing existing copy in disks\\: " +
                          existing->Path);
                    return task<StorageFile^>(
                        [existing] {
                            return safe_cast<StorageFile^>(existing);
                        });
                }
                return create_task(file->CopyAsync(
                    disks, file->Name,
                    NameCollisionOption::FailIfExists));
            });
        });
    })
    .then([this, boot, drive](task<StorageFile^> prev) {
        StorageFile^ copied = nullptr;
        try { copied = prev.get(); }
        catch (Platform::Exception^ ex) {
            UiLog(L"copy failed HRESULT=" +
                  ex->HResult.ToString() + L" " + ex->Message);
            Status->Text = Tr(L"コピー失敗（使用中のイメージ？）");
            return;
        }
        catch (...) {
            UiLog(L"copy failed (unknown exception)");
            Status->Text = Tr(L"コピー失敗（使用中のイメージ？）");
            return;
        }
        if (!copied) return; /* picker cancelled */
        UiLog(L"picked+copied to " + copied->Path);
        std::string path = ToAnsi(copied->Path);
        UiLog(L"ANSI path for core: " + FromAnsi(path.c_str()));
        if (boot) Host_BootImage(path.c_str(), drive);
        else Host_MountImage(path.c_str(), drive);
        Status->Text = boot ? Tr(L"BOOT要求: ") : Tr(L"マウント要求: ");
        Status->Text += copied->Name;
    }, task_continuation_context::use_current());
}


/* ---- patch42: image swapping / creation / drive info ---------------
 * CopyPickedToDisks is the PickAndMount copy step factored out:
 * copy into LocalFolder\disks, never ReplaceExisting (patch16:
 * re-picking the original must not overwrite the guest-written
 * copy); an existing copy is reused. */
static task<StorageFile^> CopyPickedToDisks(StorageFile^ file) {
    StorageFolder^ local = ApplicationData::Current->LocalFolder;
    return create_task(local->CreateFolderAsync(
            "disks", CreationCollisionOption::OpenIfExists))
    .then([file](StorageFolder^ disks) {
        return create_task(disks->TryGetItemAsync(file->Name))
        .then([file, disks](IStorageItem^ existing) {
            if (existing)
                return task<StorageFile^>([existing] {
                    return safe_cast<StorageFile^>(existing);
                });
            return create_task(file->CopyAsync(
                disks, file->Name, NameCollisionOption::FailIfExists));
        });
    });
}

static FileOpenPicker^ MakeImagePicker(bool cdOnly, bool archive) {
    FileOpenPicker^ picker = ref new FileOpenPicker();
    picker->SuggestedStartLocation = PickerLocationId::DocumentsLibrary;
    picker->ViewMode = PickerViewMode::List;
    const wchar_t* extsCd[] = {
        L".iso", L".cue", L".bin", L".chd", L".mdf", L".gog",
        L".ins", L".inst", L".ccd" };
    const wchar_t* extsFd[] = {
        L".img", L".ima", L".fdi", L".d88", L".xdf", L".hdm",
        L".nfd", L".td0" };
    const wchar_t* extsArc[] = { L".zip", L".7z" };
    const wchar_t* extsAll[] = {
        L".img", L".ima", L".vhd", L".iso", L".cue", L".bin",
        L".chd", L".hdi", L".nhd", L".fdi", L".d88", L".xdf",
        L".hdm", L".nfd", L".td0", L".mdf", L".gog", L".ins",
        L".inst", L".ccd", L".qcow2" };
    const wchar_t** exts = archive ? extsArc
                           : cdOnly ? extsCd : extsAll;
    size_t n = archive ? sizeof(extsArc) / sizeof(extsArc[0])
               : cdOnly ? sizeof(extsCd) / sizeof(extsCd[0])
                        : sizeof(extsAll) / sizeof(extsAll[0]);
    (void)extsFd;
    for (size_t i = 0; i < n; i++)
        picker->FileTypeFilter->Append(
            ref new Platform::String(exts[i]));
    return picker;
}

/* 複数ディスク/CDイメージをマウント: pick several images, copy
 * them into disks\, register as one swap chain on the drive
 * (Host_MountImages -> IMGMOUNT/runImgmountISO with all paths).
 * ディスクの入替 / フロッピーを入替 / CDを入替 then cycles. */
void MainPage::PickAndMountMultiple(int drive) {
    if (drive) ClearFolderMountSetting(drive); /* patch48 */
    FileOpenPicker^ picker = MakeImagePicker(false, false);
    create_task(picker->PickMultipleFilesAsync())
    .then([this](Windows::Foundation::Collections::IVectorView<StorageFile^>^ files) {
        std::vector<task<StorageFile^>> tasks;
        if (files)
            for (unsigned int i = 0; i < files->Size; i++)
                tasks.push_back(CopyPickedToDisks(files->GetAt(i)));
        return when_all(tasks.begin(), tasks.end());
    })
    .then([this, drive](task<std::vector<StorageFile^>> prev) {
        std::vector<StorageFile^> copied;
        try { copied = prev.get(); }
        catch (...) {
            Status->Text = Tr(L"コピー失敗（使用中のイメージ？）");
            return;
        }
        if (copied.empty()) return; /* picker cancelled */
        std::string paths;
        for (size_t i = 0; i < copied.size(); i++) {
            if (i) paths += "\n";
            paths += ToAnsi(copied[i]->Path);
        }
        UiLog(L"mount multiple x" +
              ((int)copied.size()).ToString() + L" drive=" +
              FromAnsi(std::string(1, (char)drive).c_str()));
        Host_MountImages(paths.c_str(), drive);
        Status->Text = Tr(L"複数マウント要求: ") +
            ((int)copied.size()).ToString() + Tr(L" イメージ");
    }, task_continuation_context::use_current());
}

/* フロッピー/CDイメージの入替...: pick one image and replace
 * the current floppy (kind 0) / CD (kind 1) drive's image
 * (Host_ReplaceImage picks the drive, upstream
 * MenuBrowseFDImage/MenuBrowseCDImage equivalent). */
void MainPage::PickAndReplace(int kind) {
    FileOpenPicker^ picker = MakeImagePicker(kind == 1, false);
    create_task(picker->PickSingleFileAsync())
    .then([](StorageFile^ file) {
        if (!file)
            return task<StorageFile^>(
                [] { return (StorageFile^)nullptr; });
        return CopyPickedToDisks(file);
    })
    .then([this, kind](task<StorageFile^> prev) {
        StorageFile^ copied = nullptr;
        try { copied = prev.get(); } catch (...) {}
        if (!copied) return;
        Host_ReplaceImage(ToAnsi(copied->Path).c_str(), kind);
        Status->Text = (kind == 1 ? Tr(L"CD入替要求: ")
                                  : Tr(L"フロッピー入替要求: ")) +
                       copied->Name;
    }, task_continuation_context::use_current());
}

/* 書庫(ZIP/7Z)をマウント (upstream physfs archive mount). */
void MainPage::PickAndMountArchive(int drive) {
    if (drive) ClearFolderMountSetting(drive); /* patch48 */
    FileOpenPicker^ picker = MakeImagePicker(false, true);
    create_task(picker->PickSingleFileAsync())
    .then([](StorageFile^ file) {
        if (!file)
            return task<StorageFile^>(
                [] { return (StorageFile^)nullptr; });
        return CopyPickedToDisks(file);
    })
    .then([this, drive](task<StorageFile^> prev) {
        StorageFile^ copied = nullptr;
        try { copied = prev.get(); } catch (...) {}
        if (!copied) return;
        Host_MountArchive(ToAnsi(copied->Path).c_str(), drive);
        Status->Text = Tr(L"書庫マウント要求: ") + copied->Name;
    }, task_continuation_context::use_current());
}

/* ---- patch63: quick launch (メイン > クイック起動...) -----------
 * yu request: pick exe/zip/iso/img etc. in one place and run
 * it.  The picked file is copied into the container first
 * (core fopen cannot reach the picker path): programs into
 * LocalFolder\quick\<name>\<name> so the mounted folder holds
 * just that program, archives/images into disks\ like the
 * other pickers.  Copies are never overwritten (patch16
 * lesson); re-picking reuses the existing copy, so guest
 * writes/settings next to the program survive.  A
 * confirmation panel then offers the primary action
 * (run / mount+DIR / mount+SETUP / boot) or mount-only;
 * Host_QuickLaunch (host_disk.cpp) does the work on the
 * emulator thread and refuses unsafe states (paused, guest
 * OS running except CD swap, another program in front). */
static Platform::String^ QuickExtension(Platform::String^ name) {
    const wchar_t* d = name->Data();
    const wchar_t* dot = nullptr;
    for (const wchar_t* q = d; *q; q++)
        if (*q == L'.') dot = q;
    if (!dot) return L"";
    wchar_t buf[16];
    size_t i = 0;
    for (const wchar_t* q = dot; *q && i < 15; q++, i++) {
        wchar_t c = *q;
        if (c >= L'A' && c <= L'Z') c += L'a' - L'A';
        buf[i] = c;
    }
    buf[i] = 0;
    return ref new Platform::String(buf);
}

/* 0 program, 1 archive, 2 CD, 3 floppy/HDD image.  Mirrors
 * the host-side classification in ExecuteQuickLaunch. */
static int QuickKindOf(Platform::String^ name) {
    Platform::String^ ext = QuickExtension(name);
    if (ext == L".exe" || ext == L".com" || ext == L".bat")
        return 0;
    if (ext == L".zip" || ext == L".7z") return 1;
    if (ext == L".iso" || ext == L".cue" || ext == L".bin" ||
        ext == L".chd" || ext == L".mdf" || ext == L".gog" ||
        ext == L".ins" || ext == L".inst" || ext == L".ccd")
        return 2;
    return 3;
}

static task<StorageFile^> CopyPickedToQuick(StorageFile^ file) {
    StorageFolder^ local = ApplicationData::Current->LocalFolder;
    return create_task(local->CreateFolderAsync(
            "quick", CreationCollisionOption::OpenIfExists))
    .then([file](StorageFolder^ quick) {
        return create_task(quick->CreateFolderAsync(
            file->Name, CreationCollisionOption::OpenIfExists));
    })
    .then([file](StorageFolder^ dir) {
        return create_task(dir->TryGetItemAsync(file->Name))
        .then([file, dir](IStorageItem^ existing) {
            if (existing)
                return task<StorageFile^>([existing] {
                    return safe_cast<StorageFile^>(existing);
                });
            return create_task(file->CopyAsync(
                dir, file->Name,
                NameCollisionOption::FailIfExists));
        });
    });
}

void MainPage::PickQuickLaunch() {
    FileOpenPicker^ picker = ref new FileOpenPicker();
    picker->SuggestedStartLocation = PickerLocationId::DocumentsLibrary;
    picker->ViewMode = PickerViewMode::List;
    const wchar_t* exts[] = {
        L".exe", L".com", L".bat", L".zip", L".7z",
        L".iso", L".cue", L".bin", L".chd", L".mdf", L".gog",
        L".ins", L".inst", L".ccd",
        L".img", L".ima", L".vhd", L".hdi", L".nhd", L".qcow2",
        L".fdi", L".d88", L".xdf", L".hdm", L".nfd", L".td0" };
    for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); i++)
        picker->FileTypeFilter->Append(
            ref new Platform::String(exts[i]));
    create_task(picker->PickSingleFileAsync())
    .then([](StorageFile^ file) {
        if (!file)
            return task<StorageFile^>(
                [] { return (StorageFile^)nullptr; });
        return QuickKindOf(file->Name) == 0
                   ? CopyPickedToQuick(file)
                   : CopyPickedToDisks(file);
    })
    .then([this](task<StorageFile^> prev) {
        StorageFile^ copied = nullptr;
        try { copied = prev.get(); }
        catch (Platform::Exception^ ex) {
            UiLog(L"quick launch copy failed HRESULT=" +
                  ex->HResult.ToString() + L" " + ex->Message);
            Status->Text = Tr(L"コピー失敗（使用中のファイル？）");
            return;
        }
        catch (...) {
            Status->Text = Tr(L"コピー失敗（使用中のファイル？）");
            return;
        }
        if (!copied) return; /* picker cancelled */
        UiLog(L"quick launch picked+copied to " + copied->Path);
        OpenQuickPanel(copied->Path, copied->Name,
                       QuickKindOf(copied->Name));
    }, task_continuation_context::use_current());
}

void MainPage::OpenQuickPanel(Platform::String^ path,
                              Platform::String^ name, int kind) {
    quickPath_ = path;
    quickName_ = name; /* patch64 */
    quickKind_ = kind;
    static const wchar_t* kKindLabel[] = {
        L"実行ファイル", L"書庫", L"CDイメージ",
        L"ディスクイメージ" };
    static const wchar_t* kPrimaryLabel[] = {
        L"実行", L"マウントしてDIR表示",
        L"マウントしてSETUP実行", L"ブート" };
    static const wchar_t* kNote[] = {
        L"配置フォルダを空きドライブにマウントして実行します。"
        L"DOSプロンプトで使ってください（ゲストOS実行中・"
        L"別プログラム実行中は拒否されます）。単体ファイルのみ"
        L"コピーするため、データファイルが別に必要なソフトは"
        L"動きません。終了後もドライブはマウントされたままです。",
        L"書庫を空きドライブにマウントします。中身の実行は"
        L"そのドライブへ移動して手動でどうぞ。"
        L"ゲストOS実行中は拒否されます。",
        L"D:（使えなければ空きドライブ）にCDマウントし、"
        L"SETUP/INSTALLがあれば実行、なければDIR表示します。"
        L"ゲストOS実行中はCD入替のみ行います。",
        L"フロッピー/HDDイメージです。ブートはDOSプロンプトで"
        L"使ってください（ゲストOS実行中は拒否されます）。"
        L"マウントのみなら空きドライブに割り当てます"
        L"（FATが無い場合はBIOSディスクとして接続）。" };
    QuickFileText->Text = name + Tr(L"（") +
        Tr(kKindLabel[kind]) + Tr(L"）");
    QuickPrimaryButton->Content = Tr(kPrimaryLabel[kind]);
    QuickNote->Text = Tr(kNote[kind]);
    quickOpen_ = true;
    QuickPanel->Visibility =
        ::Windows::UI::Xaml::Visibility::Visible;
}

void MainPage::CloseQuickPanel() {
    quickOpen_ = false;
    QuickPanel->Visibility =
        ::Windows::UI::Xaml::Visibility::Collapsed;
}

void MainPage::OnQuickPrimary(Object^, RoutedEventArgs^) {
    if (!quickPath_) { CloseQuickPanel(); return; }
    Host_QuickLaunch(ToAnsi(quickPath_).c_str(), 1);
    Status->Text = Tr(L"クイック起動要求: ") + QuickFileText->Text;
    CloseQuickPanel();
}

void MainPage::OnQuickMountOnly(Object^, RoutedEventArgs^) {
    if (!quickPath_) { CloseQuickPanel(); return; }
    Host_QuickLaunch(ToAnsi(quickPath_).c_str(), 0);
    Status->Text = Tr(L"マウント要求: ") + QuickFileText->Text;
    CloseQuickPanel();
}

/* ---- patch48: drive options (folder mount etc.) -------------------
 * Folder mount reality check: the core fopen()s host paths
 * (localDrive), and UWP only allows that inside the container.
 * FutureAccessList gives brokered WinRT access, which plain
 * fopen/CreateFileA does not use, so a picked folder outside
 * the container can never be mounted in place.  Like images
 * (patch12), the folder is copied into LocalFolder\folders\
 * and mounted from there; guest writes land in the copy.
 * Differences from images: the copy is a whole tree, and
 * 「フォルダへ書き戻し」 copies it back to the original folder
 * (token kept in FutureAccessList + LocalSettings), so the
 * round trip is manual but complete.  Re-picking the same
 * folder reuses the existing copy (guest writes are never
 * overwritten by a re-pick, patch16 lesson); delete the copy
 * under LocalState\folders to re-import from the original. */
static Platform::String^ SettingKey(const wchar_t* prefix, int drive) {
    wchar_t key[32];
    swprintf(key, 32, L"%s_%c", prefix, (wchar_t)drive);
    return ref new Platform::String(key);
}
static Platform::String^ GetSetting(const wchar_t* prefix, int drive) {
    auto values = ApplicationData::Current->LocalSettings->Values;
    Platform::String^ k = SettingKey(prefix, drive);
    if (!values->HasKey(k)) return nullptr;
    return dynamic_cast<Platform::String^>(values->Lookup(k));
}
static void SetSetting(const wchar_t* prefix, int drive,
                       Platform::String^ value) {
    auto values = ApplicationData::Current->LocalSettings->Values;
    Platform::String^ k = SettingKey(prefix, drive);
    if (value) values->Insert(k, value);
    else if (values->HasKey(k)) values->Remove(k);
}

void MainPage::ClearFolderMountSetting(int drive) {
    if (drive < 'A' || drive > 'Z') return;
    SetSetting(L"FolderDest", drive, nullptr);
    SetSetting(L"FolderType", drive, nullptr);
    SetSetting(L"FolderLabel", drive, nullptr);
    /* FolderToken stays: write-back may still be wanted. */
}

/* Recursive copy; returns file count.  replace=false never
 * overwrites (import), replace=true overwrites (write-back).
 * Individual failures are skipped and counted as 0. */
static task<int> CopyFolderRecursive(StorageFolder^ src,
                                     StorageFolder^ dst,
                                     bool replace) {
    return create_task(src->GetItemsAsync())
    .then([dst, replace](
              Windows::Foundation::Collections::IVectorView<
                  IStorageItem^>^ items) {
        task<int> chain([] { return 0; });
        for (unsigned int i = 0; i < items->Size; i++) {
            IStorageItem^ item = items->GetAt(i);
            chain = chain.then([item, dst, replace](int count) {
                if (item->IsOfType(StorageItemTypes::Folder)) {
                    StorageFolder^ sub =
                        safe_cast<StorageFolder^>(item);
                    return create_task(dst->CreateFolderAsync(
                            sub->Name,
                            CreationCollisionOption::OpenIfExists))
                    .then([sub, replace](StorageFolder^ subDst) {
                        return CopyFolderRecursive(sub, subDst,
                                                   replace);
                    })
                    .then([count](task<int> prev) {
                        int n = 0;
                        try { n = prev.get(); } catch (...) {}
                        return count + n;
                    });
                }
                StorageFile^ file = safe_cast<StorageFile^>(item);
                return create_task(file->CopyAsync(
                        dst, file->Name,
                        replace ? NameCollisionOption::ReplaceExisting
                                : NameCollisionOption::FailIfExists))
                .then([count](task<StorageFile^> prev) {
                    try {
                        return prev.get() ? count + 1 : count;
                    } catch (...) { return count; }
                });
            });
        }
        return chain;
    });
}

static std::string SanitizeLabel(Platform::String^ name) {
    std::string out;
    std::string ansi = ToAnsi(name);
    for (size_t i = 0; i < ansi.size() && out.size() < 11; i++) {
        char c = ansi[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '_' || c == '-')
            out += c;
    }
    return out;
}

void MainPage::PickAndMountFolder(int drive, int type) {
    FolderPicker^ picker = ref new FolderPicker();
    picker->SuggestedStartLocation = PickerLocationId::DocumentsLibrary;
    picker->ViewMode = PickerViewMode::List;
    picker->FileTypeFilter->Append(L"*");
    create_task(picker->PickSingleFolderAsync())
    .then([this, drive, type](task<StorageFolder^> prev) {
        StorageFolder^ picked = nullptr;
        try { picked = prev.get(); } catch (...) {}
        if (!picked) return; /* picker cancelled */
        /* Keep write-back access to the original folder. */
        Platform::String^ token = Windows::Storage::AccessCache::
            StorageApplicationPermissions::FutureAccessList->Add(
                picked);
        Platform::String^ destName =
            ref new Platform::String(
                std::wstring(1, (wchar_t)drive).c_str()) +
            L"_" + picked->Name;
        Status->Text = Tr(L"フォルダコピー中... ") + picked->Name;
        StorageFolder^ local = ApplicationData::Current->LocalFolder;
        create_task(local->CreateFolderAsync(
                L"folders", CreationCollisionOption::OpenIfExists))
        .then([picked, destName](StorageFolder^ folders) {
            return create_task(folders->TryGetItemAsync(destName))
            .then([picked, folders, destName](IStorageItem^ existing) {
                if (existing) {
                    /* Reuse the copy: guest writes in it must
                     * not be overwritten by re-importing. */
                    return task<StorageFolder^>([existing] {
                        return safe_cast<StorageFolder^>(existing);
                    });
                }
                return create_task(folders->CreateFolderAsync(
                        destName,
                        CreationCollisionOption::FailIfExists))
                .then([picked](StorageFolder^ dest) {
                    return CopyFolderRecursive(picked, dest, false)
                    .then([dest](task<int> prev2) {
                        int n = 0;
                        try { n = prev2.get(); } catch (...) {}
                        UiLog(L"folder copied files=" +
                              n.ToString() + L" -> " + dest->Path);
                        return dest;
                    });
                });
            });
        })
        .then([this, drive, type, token, destName, picked](
                  task<StorageFolder^> prev3) {
            StorageFolder^ dest = nullptr;
            try { dest = prev3.get(); } catch (...) {}
            if (!dest) {
                Status->Text = Tr(L"フォルダコピー失敗");
                return;
            }
            std::string label = SanitizeLabel(picked->Name);
            SetSetting(L"FolderDest", drive, destName);
            SetSetting(L"FolderType", drive,
                       type == 1 ? L"1" : type == 2 ? L"2" : L"0");
            SetSetting(L"FolderLabel", drive,
                       FromAnsi(label.c_str()));
            SetSetting(L"FolderToken", drive, token);
            Host_MountFolder(ToAnsi(dest->Path).c_str(), drive,
                             type, driveFro_[drive - 'A'] ? 1 : 0,
                             label.c_str());
            Status->Text = Tr(L"フォルダマウント要求: ") + picked->Name +
                Tr(L"（コピーをマウント、書き戻しはメニューから）");
        }, task_continuation_context::use_current());
    }, task_continuation_context::use_current());
}

/* フォルダへ書き戻し: copy LocalFolder\folders\<dest> back to
 * the original picked folder (FutureAccessList token).  Files
 * deleted in the guest are not deleted in the original. */
void MainPage::WriteBackFolder(int drive) {
    Platform::String^ destName = GetSetting(L"FolderDest", drive);
    Platform::String^ token = GetSetting(L"FolderToken", drive);
    if (!destName || !token) {
        Status->Text = Tr(L"書き戻し先がありません（先にフォルダをマウント）");
        return;
    }
    Status->Text = Tr(L"書き戻し中...");
    StorageFolder^ local = ApplicationData::Current->LocalFolder;
    create_task(local->GetFolderAsync(L"folders"))
    .then([destName](StorageFolder^ folders) {
        return create_task(folders->GetFolderAsync(destName));
    })
    .then([this, token](task<StorageFolder^> prev) {
        StorageFolder^ src = nullptr;
        try { src = prev.get(); } catch (...) {}
        if (!src) {
            Status->Text = Tr(L"書き戻し失敗（コピーが見つかりません）");
            return;
        }
        create_task(Windows::Storage::AccessCache::
            StorageApplicationPermissions::FutureAccessList->
                GetFolderAsync(token))
        .then([src](StorageFolder^ original) {
            return CopyFolderRecursive(src, original, true);
        })
        .then([this](task<int> prev2) {
            int n = -1;
            try { n = prev2.get(); } catch (...) {}
            Status->Text = n >= 0
                ? Tr(L"書き戻し完了: ") + n.ToString() + Tr(L" ファイル")
                : Tr(L"書き戻し失敗（元のフォルダへアクセス不可）");
        }, task_continuation_context::use_current());
    }, task_continuation_context::use_current());
}

/* ディスクイメージに保存: pick the destination file first,
 * then the host converts the drive into LocalFolder\exports\
 * (core cannot write the picked path) and OnTick copies it
 * out when the host reports Saved. */
void MainPage::PickAndSaveDriveImage(int drive) {
    FileSavePicker^ picker = ref new FileSavePicker();
    picker->SuggestedStartLocation = PickerLocationId::DocumentsLibrary;
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t name[64];
    swprintf(name, 64, L"%c_%04d%02d%02d_%02d%02d%02d",
             (wchar_t)drive, st.wYear, st.wMonth, st.wDay,
             st.wHour, st.wMinute, st.wSecond);
    picker->SuggestedFileName = ref new Platform::String(name);
    auto exts = ref new Platform::Collections::Vector<Platform::String^>();
    exts->Append(L".img");
    picker->FileTypeChoices->Insert(L"Disk image", exts);
    picker->DefaultFileExtension = L".img";
    create_task(picker->PickSaveFileAsync())
    .then([this, drive](task<StorageFile^> prev) {
        StorageFile^ file = nullptr;
        try { file = prev.get(); } catch (...) {}
        if (!file) return; /* picker cancelled */
        pendingExportName_ = file->Name;
        pendingExportFile_ = file;
        Host_SaveDriveImage(drive, ToAnsi(file->Name).c_str());
        Status->Text = Tr(L"イメージ保存要求: ") + file->Name;
    }, task_continuation_context::use_current());
}

void MainPage::OpenCreatePanel() {
    createOpen_ = true;
    CreatePanel->Visibility = ::Windows::UI::Xaml::Visibility::Visible;
}
void MainPage::CloseCreatePanel() {
    createOpen_ = false;
    CreatePanel->Visibility = ::Windows::UI::Xaml::Visibility::Collapsed;
}

/* 空ディスクのイメージを作成: type list mirrors the ctor
 * ComboBox order; creation itself is upstream runImgmake on
 * the emulator thread (Host_CreateImage), into disks\, never
 * overwriting, optionally mounted right away. */
void MainPage::OnCreateOk(Object^, RoutedEventArgs^) {
    static const char* kTypes[] = {
        "fd_360", "fd_400", "fd_720", "fd_1200", "fd_1440",
        "fd_2880", "hd10", "hd20", "hd50", "hd100", "hd_250",
        "hd512", "hd_520", "hd_1gig", "hd_2gig", "hd_4gig",
        "hd_8gig" };
    int idx = CreateTypeBox->SelectedIndex;
    if (idx < 0 ||
        idx >= (int)(sizeof(kTypes) / sizeof(kTypes[0])))
        idx = 4;
    Platform::String^ name = CreateNameBox->Text;
    if (!name || name->Length() == 0) name = L"IMGMAKE.IMG";
    bool format = CreateFormatBox->IsChecked->Value;
    bool mount = CreateMountBox->IsChecked->Value;
    int drive = -1;
    if (mount) {
        int di = CreateDriveBox->SelectedIndex;
        drive = di <= 0 ? 0 : 'A' + di - 1;
    }
    Host_CreateImage(ToAnsi(name).c_str(), kTypes[idx],
                     format ? 1 : 0, drive);
    Status->Text = Tr(L"イメージ作成要求: ") + name;
    CloseCreatePanel();
}

void MainPage::OpenInfoPanel(Platform::String^ title, int kind,
                             int drive) {
    infoOpen_ = true;
    infoGen_ = Host_InfoGeneration();
    InfoTitle->Text = title;
    InfoText->Text = Tr(L"取得中...");
    InfoPanel->Visibility = ::Windows::UI::Xaml::Visibility::Visible;
    Host_InfoRequest(kind, drive);
}
void MainPage::CloseInfoPanel() {
    infoOpen_ = false;
    InfoPanel->Visibility = ::Windows::UI::Xaml::Visibility::Collapsed;
}

void MainPage::OnTick(Object^ sender, Object^ e) {
    /* patch53: expire the menu-bar reveal hint. */
    if (menuHintUntilTick_ &&
        GetTickCount64() >= menuHintUntilTick_) {
        menuHintUntilTick_ = 0;
        MenuHint->Visibility =
            Windows::UI::Xaml::Visibility::Collapsed;
    }
    /* patch35 CPU menu checks: poll state, re-query every
     * ~2 s (33 ms tick) so guest/config-tool changes show. */
    UpdateCpuMenuChecks();
    UpdateVideoMenuChecks(); /* patch39 */
    UpdateDosMenuChecks();   /* patch41 */
    UpdateSoundClipMenuChecks(); /* patch54 */
    SyncClipboardToUwp();        /* patch54 guest copy -> host */
    if (++cpuTick_ >= 60) {
        cpuTick_ = 0;
        Host_CpuRequestState();
        Host_VideoRequestState(); /* patch39 */
        Host_DosRequestState();   /* patch41 */
        Host_SoundClipRequestState(); /* patch54 */
        UpdateFullscreenMenuCheck(); /* patch58 */
    }
    AviFrame71(); /* patch71 video capture */
    UpdateScreenRect(); /* patch39: aspect/overscan/scaler/rotation */
    char msg[256];
    int gen = Host_DiskStatus(msg, sizeof(msg));
    if (gen != diskStatusGen_) {
        diskStatusGen_ = gen;
        if (msg[0]) Status->Text = FromAnsi(msg);
        /* patch48: save-image copy-out.  The host saved into
         * LocalFolder\exports\ (core cannot write the picked
         * path); copy to the FileSavePicker file now. */
        if (pendingExportFile_ && pendingExportName_) {
            std::string m(msg);
            if (m.rfind("Saved ", 0) == 0) {
                StorageFile^ dest = pendingExportFile_;
                Platform::String^ name = pendingExportName_;
                pendingExportFile_ = nullptr;
                pendingExportName_ = nullptr;
                StorageFolder^ local =
                    ApplicationData::Current->LocalFolder;
                create_task(local->GetFolderAsync(L"exports"))
                .then([name](StorageFolder^ exports) {
                    return create_task(exports->GetFileAsync(name));
                })
                .then([this, dest](task<StorageFile^> prev) {
                    StorageFile^ src = nullptr;
                    try { src = prev.get(); } catch (...) {}
                    if (!src) {
                        Status->Text = Tr(L"保存ファイルが見つかりません");
                        return task<void>([] {});
                    }
                    return create_task(src->CopyAndReplaceAsync(dest))
                    .then([this, dest](task<void> prev2) {
                        try {
                            prev2.get();
                            Status->Text = Tr(L"保存: ") + dest->Name;
                        } catch (...) {
                            Status->Text = Tr(L"保存先へのコピー失敗");
                        }
                    }, task_continuation_context::use_current());
                }, task_continuation_context::use_current());
            } else if (m.rfind("Save image failed", 0) == 0 ||
                       m.rfind("Save image:", 0) == 0 ||
                       m.rfind("Guest OS running: save", 0) == 0) {
                pendingExportFile_ = nullptr;
                pendingExportName_ = nullptr;
            }
        }
    }
    /* patch42: drive/IDE info panel text (Host_InfoCopy). */
    if (infoOpen_) {
        int igen = Host_InfoGeneration();
        if (igen != infoGen_) {
            infoGen_ = igen;
            int size = Host_InfoSize();
            std::vector<char> buf((size_t)size + 1, 0);
            Host_InfoCopy(&buf[0], size + 1);
            InfoText->Text = FromAnsi(&buf[0]);
        }
    }
    Host_LockFramebuffer();
    int w = 0, h = 0, pitch = 0;
    uint64_t frame = 0;
    const uint32_t* fb = Host_GetFramebuffer(&w, &h, &pitch, &frame);
    /* patch39 showdetails: FPS from the frame counter, refreshed
     * about once a second (also re-asserts the status text). */
    if (showDetails_) {
        unsigned long long now = GetTickCount64();
        if (fpsTickBase_ == 0) {
            fpsTickBase_ = now;
            fpsFrameBase_ = frame;
        } else if (now - fpsTickBase_ >= 1000) {
            double fps = (double)(frame - fpsFrameBase_) * 1000.0 /
                         (double)(now - fpsTickBase_);
            fpsTickBase_ = now;
            fpsFrameBase_ = frame;
            wchar_t buf[128];
            swprintf(buf, 128, L"FPS %.1f  %dx%d  cycles=%lld",
                     fps, bmpW_, bmpH_, cpuCycleMax_);
            Status->Text = ref new Platform::String(buf);
        }
    }
    if (!fb || w <= 0 || h <= 0 || frame == lastFrame_) {
        Host_UnlockFramebuffer();
        return;
    }
    lastFrame_ = frame;
    if (!bitmap_ || bmpW_ != w || bmpH_ != h) {
        bitmap_ = ref new WriteableBitmap(w, h);
        bmpW_ = w; bmpH_ = h;
        dispW_ = dispH_ = 0; /* patch39: recompute display rect */
        Screen->Source = bitmap_;
        Status->Text = Tr(L"実行中 ") + w.ToString() + L"x" + h.ToString();
    }
    ComPtr<IBufferByteAccess> access;
    reinterpret_cast<IInspectable*>(bitmap_->PixelBuffer)->QueryInterface(IID_PPV_ARGS(&access));
    byte* dst = nullptr;
    access->Buffer(&dst);
    const byte* src = reinterpret_cast<const byte*>(fb);
    for (int y = 0; y < h; y++)
        memcpy(dst + y * w * 4, src + y * pitch, w * 4);
    Host_UnlockFramebuffer();
    bitmap_->Invalidate();
}

/* ---- M2 keyboard -------------------------------------------------------
 * VirtualKey values are the Win32 VK codes.  Letters/digits/F-keys are
 * ranges; punctuation is mapped by VK code at US-layout positions
 * (WinRT VirtualKey has no Oem* names), same approach as Tiny8086W10M.
 * The guest sees a US keyboard; on a JP physical keyboard the printed
 * legends differ for punctuation, but positions match a US board.
 * Left/right modifiers: CoreWindow reports the generic VK, so the
 * scan code (Shift: 0x2A left / 0x36 right) and the extended flag
 * (right Ctrl/Alt, numpad Enter) disambiguate. */
static KBD_KEYS MapVirtualKey(int vk, bool ext, int scanCode) {
    if (vk >= 'A' && vk <= 'Z') {
        static const KBD_KEYS letters[26] = {
            KBD_a, KBD_b, KBD_c, KBD_d, KBD_e, KBD_f, KBD_g, KBD_h,
            KBD_i, KBD_j, KBD_k, KBD_l, KBD_m, KBD_n, KBD_o, KBD_p,
            KBD_q, KBD_r, KBD_s, KBD_t, KBD_u, KBD_v, KBD_w, KBD_x,
            KBD_y, KBD_z
        };
        return letters[vk - 'A'];
    }
    if (vk >= '0' && vk <= '9') {
        static const KBD_KEYS digits[10] = {
            KBD_0, KBD_1, KBD_2, KBD_3, KBD_4,
            KBD_5, KBD_6, KBD_7, KBD_8, KBD_9
        };
        return digits[vk - '0'];
    }
    if (vk >= 0x70 && vk <= 0x87) { /* F1..F24 */
        static const KBD_KEYS fkeys[24] = {
            KBD_f1, KBD_f2, KBD_f3, KBD_f4, KBD_f5, KBD_f6,
            KBD_f7, KBD_f8, KBD_f9, KBD_f10, KBD_f11, KBD_f12,
            KBD_f13, KBD_f14, KBD_f15, KBD_f16, KBD_f17, KBD_f18,
            KBD_f19, KBD_f20, KBD_f21, KBD_f22, KBD_f23, KBD_f24
        };
        return fkeys[vk - 0x70];
    }
    if (vk >= 0x60 && vk <= 0x69) { /* numpad 0..9 */
        static const KBD_KEYS kp[10] = {
            KBD_kp0, KBD_kp1, KBD_kp2, KBD_kp3, KBD_kp4,
            KBD_kp5, KBD_kp6, KBD_kp7, KBD_kp8, KBD_kp9
        };
        return kp[vk - 0x60];
    }
    switch (vk) {
    case 0x08: return KBD_backspace;
    case 0x09: return KBD_tab;
    case 0x0D: return ext ? KBD_kpenter : KBD_enter;
    case 0x10: return scanCode == 0x36 ? KBD_rightshift
                                                    : KBD_leftshift;
    case 0xA0: return KBD_leftshift;
    case 0xA1: return KBD_rightshift;
    case 0x11: return ext ? KBD_rightctrl : KBD_leftctrl;
    case 0xA2: return KBD_leftctrl;
    case 0xA3: return KBD_rightctrl;
    case 0x12: return ext ? KBD_rightalt : KBD_leftalt; /* Menu */
    case 0xA4: return KBD_leftalt;
    case 0xA5: return KBD_rightalt;
    case 0x13: return KBD_pause;
    case 0x14: return KBD_capslock;
    case 0x1B: return KBD_esc;
    case 0x20: return KBD_space;
    case 0x21: return KBD_pageup;
    case 0x22: return KBD_pagedown;
    case 0x23: return KBD_end;
    case 0x24: return KBD_home;
    case 0x25: return KBD_left;
    case 0x26: return KBD_up;
    case 0x27: return KBD_right;
    case 0x28: return KBD_down;
    case 0x2C: return KBD_printscreen; /* Snapshot */
    case 0x2D: return KBD_insert;
    case 0x2E: return KBD_delete;
    case 0x5B: return KBD_lwindows;
    case 0x5C: return KBD_rwindows;
    case 0x5D: return KBD_rwinmenu;    /* Apps */
    case 0x6A: return KBD_kpmultiply;
    case 0x6B: return KBD_kpplus;
    case 0x6D: return KBD_kpminus;
    case 0x6E: return KBD_kpperiod;
    case 0x6F: return KBD_kpdivide;
    case 0x90: return KBD_numlock;
    case 0x91: return KBD_scrolllock;
    /* Punctuation at US-layout positions (VK_OEM_*). */
    case 0xBA: return KBD_semicolon;    /* ; : */
    case 0xBB: return KBD_equals;       /* = + */
    case 0xBC: return KBD_comma;        /* , < */
    case 0xBD: return KBD_minus;        /* - _ */
    case 0xBE: return KBD_period;       /* . > */
    case 0xBF: return KBD_slash;        /* / ? */
    case 0xC0: return KBD_grave;        /* ` ~ */
    case 0xDB: return KBD_leftbracket;  /* [ { */
    case 0xDC: return KBD_backslash;    /* \ | */
    case 0xDD: return KBD_rightbracket; /* ] } */
    case 0xDE: return KBD_quote;        /* ' " */
    case 0xE2: return KBD_extra_lt_gt;  /* OEM_102: \ | / < > */
    /* Japanese keys (best effort; guest layout stays US in M2). */
    case 0x15: return KBD_jp_hiragana;  /* KanaMode */
    case 0x1C: return KBD_jp_henkan;    /* Convert */
    case 0x1D: return KBD_jp_muhenkan;  /* NonConvert */
    default:   return KBD_NONE;
    }
}

/* ---- Japanese physical keyboard ---------------------------------------
 * The guest layout is US, so punctuation is mapped by the character
 * printed on the JP key, not by US position: JP ':' (VK_OEM_1 0xBA)
 * must produce ':' in the guest, which is Shift+KBD_semicolon there.
 * patch11 mapped 0xBA -> KBD_semicolon unshifted, so yu typing
 * "c:" got just "c" / ';' (2026-12-20).  We synthesize/release
 * Shift around the key as needed and remember what we did per VK
 * so KeyUp undoes exactly that.
 *
 * Only applied when the current input language is Japanese
 * (Language::CurrentInputMethodLanguageTag starts with "ja");
 * US-layout users keep the patch11 position mapping untouched.
 *
 * JP VK -> (unshifted char, shifted char), JIS layout:
 *   0xBD - =    0xDE ^ ~    0xDC \u00a5 |    0xC0 @ `
 *   0xDB [ {    0xBB ; +    0xBA : *    0xDD ] }
 *   0xBC , <    0xBE . >    0xBF / ?    0xE2 \ _
 *   digits: shift+2=" 6=& 7=' 8=( 9=)  (0 has no shifted symbol)
 * Char -> US guest key (+shift?) is the standard US layout. */
struct JpKeyState {
    int vk;
    KBD_KEYS key;
    int shiftAction; /* +1 we pressed Shift, -1 we released it, 0 none */
};
static JpKeyState jpHeld_[16];
static int jpHeldCount_ = 0;
static bool physShiftDown_ = false;
/* patch54: Ctrl/Alt tracking for host-key combos and the
 * clipboard modifier (upstream isModifierApplied). */
static bool physCtrlDown_ = false;
static bool physAltDown_ = false;

static bool IsJapaneseInput() {
    Platform::String^ tag =
        Windows::Globalization::Language::CurrentInputMethodLanguageTag;
    return tag != nullptr && tag->Length() >= 2 &&
           (tag->Data()[0] == L'j' || tag->Data()[0] == L'J') &&
           (tag->Data()[1] == L'a' || tag->Data()[1] == L'A');
}

/* Character -> US-layout guest key; *needShift set accordingly.
 * Returns KBD_NONE for characters with no US key. */
static KBD_KEYS UsKeyForChar(wchar_t ch, bool* needShift) {
    *needShift = false;
    switch (ch) {
    case L'-': return KBD_minus;
    case L'=': return KBD_equals;
    case L'^': *needShift = true; return KBD_6;
    case L'~': *needShift = true; return KBD_grave;
    case 0x00A5: /* yen sign = backslash in DOS */ return KBD_backslash;
    case L'|': *needShift = true; return KBD_backslash;
    case L'@': *needShift = true; return KBD_2;
    case L'`': return KBD_grave;
    case L'[': return KBD_leftbracket;
    case L'{': *needShift = true; return KBD_leftbracket;
    case L';': return KBD_semicolon;
    case L'+': *needShift = true; return KBD_equals;
    case L':': *needShift = true; return KBD_semicolon;
    case L'*': *needShift = true; return KBD_8;
    case L']': return KBD_rightbracket;
    case L'}': *needShift = true; return KBD_rightbracket;
    case L',': return KBD_comma;
    case L'<': *needShift = true; return KBD_comma;
    case L'.': return KBD_period;
    case L'>': *needShift = true; return KBD_period;
    case L'/': return KBD_slash;
    case L'?': *needShift = true; return KBD_slash;
    case L'\\': return KBD_backslash;
    case L'_': *needShift = true; return KBD_minus;
    case L'"': *needShift = true; return KBD_quote;
    case L'&': *needShift = true; return KBD_7;
    case L'\'': return KBD_quote;
    case L'(': *needShift = true; return KBD_9;
    case L')': *needShift = true; return KBD_0;
    default: return KBD_NONE;
    }
}

/* JP punctuation/digit VK + physical shift -> guest key.
 * Returns false if this VK is not JP-remapped (use MapVirtualKey). */
static bool MapJapaneseKey(int vk, bool shifted,
                           KBD_KEYS* outKey, bool* outNeedShift) {
    wchar_t unshifted = 0, shiftedCh = 0;
    switch (vk) {
    case 0xBD: unshifted = L'-'; shiftedCh = L'='; break;
    case 0xDE: unshifted = L'^'; shiftedCh = L'~'; break;
    case 0xDC: unshifted = 0x00A5; shiftedCh = L'|'; break;
    case 0xC0: unshifted = L'@'; shiftedCh = L'`'; break;
    case 0xDB: unshifted = L'['; shiftedCh = L'{'; break;
    case 0xBB: unshifted = L';'; shiftedCh = L'+'; break;
    case 0xBA: unshifted = L':'; shiftedCh = L'*'; break;
    case 0xDD: unshifted = L']'; shiftedCh = L'}'; break;
    case 0xBC: unshifted = L','; shiftedCh = L'<'; break;
    case 0xBE: unshifted = L'.'; shiftedCh = L'>'; break;
    case 0xBF: unshifted = L'/'; shiftedCh = L'?'; break;
    case 0xE2: unshifted = L'\\'; shiftedCh = L'_'; break;
    case '2': if (shifted) { unshifted = L'2'; shiftedCh = L'"'; } break;
    case '6': if (shifted) { unshifted = L'6'; shiftedCh = L'&'; } break;
    case '7': if (shifted) { unshifted = L'7'; shiftedCh = L'\''; } break;
    case '8': if (shifted) { unshifted = L'8'; shiftedCh = L'('; } break;
    case '9': if (shifted) { unshifted = L'9'; shiftedCh = L')'; } break;
    default: return false;
    }
    if (!unshifted) return false; /* unshifted digit: normal path */
    KBD_KEYS key = UsKeyForChar(shifted ? shiftedCh : unshifted,
                                outNeedShift);
    if (key == KBD_NONE) return false;
    *outKey = key;
    return true;
}

/* patch68: physical key held-set.  CoreWindow KeyUp and
 * AcceleratorKeyActivated KeyUp both fire for ordinary keys, so
 * every release was sent to the guest twice (double break code);
 * in PC-98 mode break codes 0x82-0x9B coincide with Shift/Ctrl+F
 * scan codes.  Dedup down/up per VK+extended here. */
static bool physHeld_[512] = {};
static int PhysHeldIndex(int vk, bool ext) {
    return (vk & 0xFF) | (ext ? 0x100 : 0);
}
static void HandleKeyDown(int vk, bool ext, int scanCode, bool wasKeyDown) {
    if (!wasKeyDown) {
        int hi = PhysHeldIndex(vk, ext);
        if (physHeld_[hi]) return; /* duplicate down */
        physHeld_[hi] = true;
    }
    if (vk == 0x10 || vk == 0xA0 || vk == 0xA1) physShiftDown_ = true;
    if (vk == 0x11 || vk == 0xA2 || vk == 0xA3) physCtrlDown_ = true;
    if (vk == 0x12 || vk == 0xA4 || vk == 0xA5) physAltDown_ = true;
    /* Host auto-repeat is dropped: the guest keyboard controller
     * does its own typematic repeat (keyb.repeat in keyboard.cpp),
     * and re-sending "pressed" would keep resetting its delay. */
    if (wasKeyDown) return;
    if (IsJapaneseInput()) {
        KBD_KEYS key; bool needShift;
        if (MapJapaneseKey(vk, physShiftDown_, &key, &needShift)) {
            int shiftAction = 0;
            if (needShift && !physShiftDown_) {
                Host_InputKey((int)KBD_leftshift, 1);
                shiftAction = +1;
            } else if (!needShift && physShiftDown_) {
                Host_InputKey((int)KBD_leftshift, 0);
                shiftAction = -1;
            }
            Host_InputKey((int)key, 1);
            if (jpHeldCount_ < 16) {
                jpHeld_[jpHeldCount_].vk = vk;
                jpHeld_[jpHeldCount_].key = key;
                jpHeld_[jpHeldCount_].shiftAction = shiftAction;
                jpHeldCount_++;
            }
            return;
        }
    }
    KBD_KEYS key = MapVirtualKey(vk, ext, scanCode);
    if (key != KBD_NONE) Host_InputKey((int)key, 1);
}

/* patch54: frontend clipboard keys.  Returns true when the
 * key was consumed and must not reach the guest.
 *  - Host key (hostkeyalt 1/2/3) + F5 = copy all screen text,
 *    + F6 = paste (upstream mapper defaults copyall=Mod1+F5,
 *    paste=Mod1+F6; the mapper editor is excluded, so these
 *    are the frontend bindings).  Mapper-defined (0) binds
 *    nothing.
 *  - Arrow-key selection (clip_mouse_button=arrows) with
 *    quick edit on or Shift held: Home/End/Esc/arrows go to
 *    ClipKeySelect (upstream HandleKeyPress calls it before
 *    the guest sees the key; the selection keys are consumed
 *    here so the guest cursor does not also move). */
bool MainPage::HandleClipKeys(int vk) {
    if (vk == 0x10 || vk == 0xA0 || vk == 0xA1) physShiftDown_ = true;
    if (vk == 0x11 || vk == 0xA2 || vk == 0xA3) physCtrlDown_ = true;
    if (vk == 0x12 || vk == 0xA4 || vk == 0xA5) physAltDown_ = true;
    bool hostHeld =
        (hostKey_ == 1 && physCtrlDown_ && physAltDown_) ||
        (hostKey_ == 2 && physCtrlDown_ && physShiftDown_) ||
        (hostKey_ == 3 && physAltDown_ && physShiftDown_);
    if (hostHeld && vk == 0x74) { /* F5 */
        Host_MenuAction(50, 0);
        return true;
    }
    if (hostHeld && vk == 0x75) { /* F6 */
        SyncClipboardFromUwp(true);
        return true;
    }
    if (clipMbutton_ == 4 && (quickEdit_ || physShiftDown_)) {
        int arg = -1;
        switch (vk) {
        case 0x1B: arg = 0; break; /* Esc */
        case 0x24: arg = 1; break; /* Home */
        case 0x23: arg = 2; break; /* End */
        case 0x25: arg = 3; break; /* Left */
        case 0x27: arg = 4; break; /* Right */
        case 0x26: arg = 5; break; /* Up */
        case 0x28: arg = 6; break; /* Down */
        default: break;
        }
        if (arg >= 0) {
            Host_MenuAction(57, arg);
            return true;
        }
    }
    return false;
}

void MainPage::OnKeyDown(CoreWindow^, KeyEventArgs^ e) {
    if (configOpen_ || createOpen_ || infoOpen_ || quickOpen_) return; /* patch34/42: editing, not guest input */
    if (!e->KeyStatus.WasKeyDown && HandleClipKeys((int)e->VirtualKey)) {
        e->Handled = true;
        return;
    }
    HandleKeyDown((int)e->VirtualKey, e->KeyStatus.IsExtendedKey,
                  e->KeyStatus.ScanCode, e->KeyStatus.WasKeyDown);
    e->Handled = true;
}

static void HandleKeyUp(int vk, bool ext, int scanCode) {
    {
        int hi = PhysHeldIndex(vk, ext);
        if (!physHeld_[hi]) return; /* duplicate up (accelerator) */
        physHeld_[hi] = false;
    }
    if (vk == 0x10 || vk == 0xA0 || vk == 0xA1) physShiftDown_ = false;
    if (vk == 0x11 || vk == 0xA2 || vk == 0xA3) physCtrlDown_ = false;
    if (vk == 0x12 || vk == 0xA4 || vk == 0xA5) physAltDown_ = false;
    for (int i = 0; i < jpHeldCount_; i++) {
        if (jpHeld_[i].vk == vk) {
            Host_InputKey((int)jpHeld_[i].key, 0);
            if (jpHeld_[i].shiftAction == +1)
                Host_InputKey((int)KBD_leftshift, 0);
            else if (jpHeld_[i].shiftAction == -1 && physShiftDown_)
                Host_InputKey((int)KBD_leftshift, 1);
            jpHeld_[i] = jpHeld_[--jpHeldCount_];
            return;
        }
    }
    KBD_KEYS key = MapVirtualKey(vk, ext, scanCode);
    if (key != KBD_NONE) Host_InputKey((int)key, 0);
}

void MainPage::OnKeyUp(CoreWindow^, KeyEventArgs^ e) {
    if (configOpen_ || createOpen_ || infoOpen_ || quickOpen_) return;
    HandleKeyUp((int)e->VirtualKey, e->KeyStatus.IsExtendedKey,
                e->KeyStatus.ScanCode);
    e->Handled = true; /* also stops Space/Enter re-clicking UI */
}

void MainPage::OnAcceleratorKey(
        Windows::UI::Core::CoreDispatcher^,
        Windows::UI::Core::AcceleratorKeyEventArgs^ e) {
    /* Alt+key never reaches CoreWindow KeyDown: XAML accelerator
     * handling eats it and only SystemKeyDown/SystemKeyUp arrive
     * here (verified 2026-12-20: Alt+X produced no KeyDown at
     * all).  Forward those; plain KeyDown/KeyUp types also fire
     * here but CoreWindow already handles them, so forwarding
     * them would double-send. */
    using Windows::UI::Core::CoreAcceleratorKeyEventType;
    if (configOpen_ || createOpen_ || infoOpen_ || quickOpen_) return; /* patch34/42: editing, not guest input */
    if (e->EventType == CoreAcceleratorKeyEventType::SystemKeyDown) {
        if (!e->KeyStatus.WasKeyDown &&
            HandleClipKeys((int)e->VirtualKey)) {
            e->Handled = true;
            return;
        }
        HandleKeyDown((int)e->VirtualKey, e->KeyStatus.IsExtendedKey,
                      e->KeyStatus.ScanCode, e->KeyStatus.WasKeyDown);
        e->Handled = true;
    } else if (e->EventType == CoreAcceleratorKeyEventType::SystemKeyUp ||
               e->EventType == CoreAcceleratorKeyEventType::KeyUp) {
        /* Alt release arrives only as Accelerator KeyUp (no
         * CoreWindow KeyUp, verified 2026-12-20), so without this
         * the guest Alt stays pressed forever and plain typing
         * turns into Alt+key.  Double releases for ordinary keys
         * are harmless break codes. */
        HandleKeyUp((int)e->VirtualKey, e->KeyStatus.IsExtendedKey,
                    e->KeyStatus.ScanCode);
        e->Handled = true;
    }
}

/* ---- patch28: virtual keyboard + touchpad mode ------------------------
 * For the NEO (720x1280 portrait, touch only).  Layout follows
 * Tiny8086W10M's on-screen keyboard, but keys go to
 * Host_InputKey(KBD_KEYS) and rows are star-weighted Grids so they
 * fit any width (no fixed px widths).
 *
 * Sticky Shift/Ctrl/Alt: tap to hold (key-down sent immediately,
 * button highlighted), tap again to cancel; after the next normal
 * key is released, all stickies are released.  Normal keys send
 * down on PointerPressed and up on PointerReleased, so holding a
 * key (e.g. an arrow) repeats via the guest typematic, same as a
 * physical keyboard. */
void MainPage::OnVirtualKeyboardToggle(Object^, RoutedEventArgs^) {
    virtualKeyboard_ = virtualKeyboardItem_->IsChecked;
    ApplicationData::Current->LocalSettings->Values->Insert(
        L"VirtualKeyboard", virtualKeyboard_ ? L"1" : L"0");
    if (!virtualKeyboard_) ReleaseStickyKeys();
    ApplyVirtualKeyboardVisibility();
}

void MainPage::OnTouchpadToggle(Object^, RoutedEventArgs^) {
    touchpadMode_ = touchpadItem_->IsChecked;
    ApplicationData::Current->LocalSettings->Values->Insert(
        L"TouchpadMode", touchpadMode_ ? L"1" : L"0");
    if (!touchpadMode_) {
        CancelTouchpadGesture();
        padDragMode_ = 0;
    }
    ApplyTouchpadVisibility();
    Status->Text = touchpadMode_
        ? Tr(L"タッチパッド: パネル内ドラッグ=移動 タップ=左 長押し=右 ボタン=押しっぱなし")
        : Tr(L"マウス: 絶対位置");
}

/* ---- patch29: floating virtual keyboard ------------------------------
 * The panel floats over the guest (Canvas overlay).  Drag the
 * title bar to move, drag the bottom-right grip to resize; the
 * star-weighted key rows/columns follow the panel size.  Rect is
 * persisted in LocalSettings and restored next launch.  First-run
 * default matches patch28: near full width at the bottom, ~1/3 of
 * the height. */
void MainPage::PlaceKeyboardPanel(bool fitInside) {
    /* patch59: docked placement is computed centrally
     * (both panels + GuestArea Margin). */
    if (kbDock_ != 0 && virtualKeyboard_) {
        ApplyDockLayout();
        return;
    }
    double cw = KeyboardCanvas->ActualWidth;
    double ch = KeyboardCanvas->ActualHeight;
    if (cw <= 0 || ch <= 0) return;
    if (!kbPlaced_) {
        kbW_ = cw * 0.85;
        kbH_ = ch / 3.0;
        kbX_ = (cw - kbW_) / 2;
        kbY_ = ch - kbH_ - 24;
        kbPlaced_ = true;
        fitInside = true;
    }
    /* Size: at least 320x160 DIP (or the whole canvas if smaller),
     * at most the canvas. */
    double minW = cw < 320 ? cw : 320;
    double minH = ch < 160 ? ch : 160;
    if (kbW_ < minW) kbW_ = minW;
    if (kbW_ > cw) kbW_ = cw;
    if (kbH_ < minH) kbH_ = minH;
    if (kbH_ > ch) kbH_ = ch;
    if (fitInside) {
        /* Default placement / canvas resize: pull fully inside. */
        if (kbX_ + kbW_ > cw) kbX_ = cw - kbW_;
        if (kbY_ + kbH_ > ch) kbY_ = ch - kbH_;
        if (kbX_ < 0) kbX_ = 0;
        if (kbY_ < 0) kbY_ = 0;
    } else {
        /* While dragging: may hang off the sides, but keep at
         * least 80 DIP of the handle reachable horizontally and
         * the whole 28 DIP handle visible vertically. */
        if (kbX_ < -(kbW_ - 80)) kbX_ = -(kbW_ - 80);
        if (kbX_ > cw - 80) kbX_ = cw - 80;
        if (kbY_ < 0) kbY_ = 0;
        if (kbY_ > ch - 28) kbY_ = ch - 28;
    }
    KeyboardFloat->Width = kbW_;
    KeyboardFloat->Height = kbH_;
    Windows::UI::Xaml::Controls::Canvas::SetLeft(KeyboardFloat, kbX_);
    Windows::UI::Xaml::Controls::Canvas::SetTop(KeyboardFloat, kbY_);
}

void MainPage::SaveKeyboardRect() {
    auto values = ApplicationData::Current->LocalSettings->Values;
    auto save = [&values](const wchar_t* key, double v) {
        wchar_t buf[32];
        swprintf(buf, 32, L"%.1f", v);
        values->Insert(ref new Platform::String(key),
                       ref new Platform::String(buf));
    };
    save(L"VirtualKeyboardX", kbX_);
    save(L"VirtualKeyboardY", kbY_);
    save(L"VirtualKeyboardWidth", kbW_);
    save(L"VirtualKeyboardHeight", kbH_);
}

void MainPage::OnKeyboardCanvasSizeChanged(Object^, SizeChangedEventArgs^) {
    /* First layout places the panels (default rect, or the saved
     * one as-is); later resizes clamp them back inside the
     * canvas.  patch38: the touchpad shares this canvas. */
    PlaceKeyboardPanel(kbCanvasSized_);
    PlaceTouchpadPanel(kbCanvasSized_);
    ApplyDockLayout(); /* patch59: re-reserve on resize/rotate */
    kbCanvasSized_ = true;
}

void MainPage::ApplyVirtualKeyboardVisibility() {
    KeyboardFloat->Visibility = virtualKeyboard_
        ? ::Windows::UI::Xaml::Visibility::Visible
        : ::Windows::UI::Xaml::Visibility::Collapsed;
    if (virtualKeyboard_) PlaceKeyboardPanel(false);
    ApplyDockLayout(); /* patch59: reserve/release dock strip */
}

void MainPage::OnKeyboardDragPressed(
        Object^ sender, Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e) {
    e->Handled = true; /* never leak into the guest mouse */
    if (kbDragMode_ != 0) return;
    auto fe = dynamic_cast<Windows::UI::Xaml::FrameworkElement^>(sender);
    auto tag = fe ? dynamic_cast<Platform::String^>(fe->Tag) : nullptr;
    if (tag == nullptr) {
        auto os = dynamic_cast<Windows::UI::Xaml::FrameworkElement^>(
            e->OriginalSource);
        if (os) tag = dynamic_cast<Platform::String^>(os->Tag);
    }
    kbDragMode_ = (tag != nullptr && tag == L"resize") ? 2 : 1;
    kbPointerId_ = e->Pointer->PointerId;
    Windows::Foundation::Point pt =
        e->GetCurrentPoint(KeyboardCanvas)->Position;
    kbDragStartX_ = pt.X;
    kbDragStartY_ = pt.Y;
    kbDragRectX_ = kbX_;
    kbDragRectY_ = kbY_;
    kbDragRectW_ = kbDock_ != 0 ? kbDockSize_ : kbW_; /* patch59 */
    kbDragRectH_ = kbH_;
    ((Windows::UI::Xaml::UIElement^)sender)->CapturePointer(e->Pointer);
    wchar_t buf[128];
    swprintf(buf, 128, L"kb drag mode=%d x=%.0f y=%.0f w=%.0f h=%.0f",
             kbDragMode_, kbX_, kbY_, kbW_, kbH_);
    Status->Text = ref new Platform::String(buf);
}

void MainPage::OnKeyboardDragMoved(
        Object^, Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e) {
    if (kbDragMode_ == 0 || e->Pointer->PointerId != kbPointerId_)
        return;
    e->Handled = true;
    Windows::Foundation::Point pt =
        e->GetCurrentPoint(KeyboardCanvas)->Position;
    double dx = pt.X - kbDragStartX_;
    double dy = pt.Y - kbDragStartY_;
    if (kbDock_ != 0) {
        /* patch59: docked panels do not move; dragging the
         * handle/grip resizes the dock strip.  Dragging away
         * from the docked edge grows it. */
        double delta = kbDock_ == 1 ? -dy
                     : kbDock_ == 2 ? dy
                     : kbDock_ == 3 ? dx : -dx;
        kbDockSize_ = kbDragRectW_ + delta;
        ApplyDockLayout();
        return;
    }
    if (kbDragMode_ == 1) {
        kbX_ = kbDragRectX_ + dx;
        kbY_ = kbDragRectY_ + dy;
    } else {
        kbW_ = kbDragRectW_ + dx;
        kbH_ = kbDragRectH_ + dy;
        /* Growing past the canvas edge shifts the panel left/up
         * instead of stopping, so resize works even when the
         * panel starts near full width at the bottom. */
        double cw = KeyboardCanvas->ActualWidth;
        double ch = KeyboardCanvas->ActualHeight;
        if (kbW_ > cw) kbW_ = cw;
        if (kbH_ > ch) kbH_ = ch;
        if (kbX_ + kbW_ > cw) kbX_ = cw - kbW_;
        if (kbY_ + kbH_ > ch) kbY_ = ch - kbH_;
        if (kbX_ < 0) kbX_ = 0;
        if (kbY_ < 0) kbY_ = 0;
    }
    PlaceKeyboardPanel(false);
    wchar_t buf[128];
    swprintf(buf, 128, L"kb drag mode=%d dx=%.0f dy=%.0f w=%.0f h=%.0f",
             kbDragMode_, dx, dy, kbW_, kbH_);
    Status->Text = ref new Platform::String(buf);
}

void MainPage::OnKeyboardDragReleased(
        Object^ sender, Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e) {
    if (kbDragMode_ == 0 || e->Pointer->PointerId != kbPointerId_)
        return;
    e->Handled = true;
    kbDragMode_ = 0;
    ((Windows::UI::Xaml::UIElement^)sender)
        ->ReleasePointerCapture(e->Pointer);
    if (kbDock_ != 0) SaveDockSettings(); /* patch59 */
    else SaveKeyboardRect();
}

/* ---- patch38: floating touchpad panel --------------------------------
 * Same scheme as the patch29/30 keyboard panel: drag the title
 * bar to move, drag the bottom-right grip to resize (Tag
 * "move"/"resize" on the element and its inner TextBlock,
 * sender Tag first, then OriginalSource), rect persisted in
 * LocalSettings.  First-run default: bottom-right, ~70% width
 * (max 560 DIP) x ~32% height (220-420 DIP), so it does not
 * fully cover a bottom-centered keyboard panel. */
void MainPage::PlaceTouchpadPanel(bool fitInside) {
    if (padDock_ != 0 && touchpadMode_) { /* patch59 */
        ApplyDockLayout();
        return;
    }
    double cw = KeyboardCanvas->ActualWidth;
    double ch = KeyboardCanvas->ActualHeight;
    if (cw <= 0 || ch <= 0) return;
    if (!padPlaced_) {
        padW_ = cw * 0.7;
        if (padW_ > 560) padW_ = 560;
        padH_ = ch * 0.32;
        if (padH_ < 220) padH_ = 220;
        if (padH_ > 420) padH_ = 420;
        padX_ = cw - padW_ - 12;
        padY_ = ch - padH_ - 24;
        padPlaced_ = true;
        fitInside = true;
    }
    /* Size: at least 260x200 DIP (handle + surface + button row
     * stay usable; or the whole canvas if smaller), at most the
     * canvas. */
    double minW = cw < 260 ? cw : 260;
    double minH = ch < 200 ? ch : 200;
    if (padW_ < minW) padW_ = minW;
    if (padW_ > cw) padW_ = cw;
    if (padH_ < minH) padH_ = minH;
    if (padH_ > ch) padH_ = ch;
    if (fitInside) {
        if (padX_ + padW_ > cw) padX_ = cw - padW_;
        if (padY_ + padH_ > ch) padY_ = ch - padH_;
        if (padX_ < 0) padX_ = 0;
        if (padY_ < 0) padY_ = 0;
    } else {
        /* While dragging: keep at least 80 DIP of the handle
         * reachable horizontally and the whole 28 DIP handle
         * visible vertically (same as keyboard). */
        if (padX_ < -(padW_ - 80)) padX_ = -(padW_ - 80);
        if (padX_ > cw - 80) padX_ = cw - 80;
        if (padY_ < 0) padY_ = 0;
        if (padY_ > ch - 28) padY_ = ch - 28;
    }
    TouchpadFloat->Width = padW_;
    TouchpadFloat->Height = padH_;
    Windows::UI::Xaml::Controls::Canvas::SetLeft(TouchpadFloat, padX_);
    Windows::UI::Xaml::Controls::Canvas::SetTop(TouchpadFloat, padY_);
}

void MainPage::SaveTouchpadRect() {
    auto values = ApplicationData::Current->LocalSettings->Values;
    auto save = [&values](const wchar_t* key, double v) {
        wchar_t buf[32];
        swprintf(buf, 32, L"%.1f", v);
        values->Insert(ref new Platform::String(key),
                       ref new Platform::String(buf));
    };
    save(L"TouchpadX", padX_);
    save(L"TouchpadY", padY_);
    save(L"TouchpadWidth", padW_);
    save(L"TouchpadHeight", padH_);
}

void MainPage::ApplyTouchpadVisibility() {
    TouchpadFloat->Visibility = touchpadMode_
        ? ::Windows::UI::Xaml::Visibility::Visible
        : ::Windows::UI::Xaml::Visibility::Collapsed;
    if (touchpadMode_) PlaceTouchpadPanel(false);
    ApplyDockLayout(); /* patch59 */
}

/* Abort an in-progress surface gesture (mode toggled off):
 * never leave a guest button stuck down. */
void MainPage::CancelTouchpadGesture() {
    if (touchpadTimer_) touchpadTimer_->Stop();
    if (tpDragButtonDown_) Host_InputMouseButton(0, 0);
    if (tpPassthroughButton_) {
        Host_InputMouseButton(1, 0);
        Host_InputMouseButton(2, 0);
    }
    tpDown_ = false;
    tpDragButtonDown_ = false;
    tpPassthroughButton_ = false;
}

void MainPage::OnTouchpadDragPressed(
        Object^ sender, Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e) {
    e->Handled = true; /* never a touchpad gesture / guest mouse */
    if (padDragMode_ != 0) return;
    auto fe = dynamic_cast<Windows::UI::Xaml::FrameworkElement^>(sender);
    auto tag = fe ? dynamic_cast<Platform::String^>(fe->Tag) : nullptr;
    if (tag == nullptr) {
        auto os = dynamic_cast<Windows::UI::Xaml::FrameworkElement^>(
            e->OriginalSource);
        if (os) tag = dynamic_cast<Platform::String^>(os->Tag);
    }
    padDragMode_ = (tag != nullptr && tag == L"resize") ? 2 : 1;
    padPointerId_ = e->Pointer->PointerId;
    Windows::Foundation::Point pt =
        e->GetCurrentPoint(KeyboardCanvas)->Position;
    padDragStartX_ = pt.X;
    padDragStartY_ = pt.Y;
    padDragRectX_ = padX_;
    padDragRectY_ = padY_;
    padDragRectW_ = padDock_ != 0 ? padDockSize_ : padW_; /* patch59 */
    padDragRectH_ = padH_;
    ((Windows::UI::Xaml::UIElement^)sender)->CapturePointer(e->Pointer);
}

void MainPage::OnTouchpadDragMoved(
        Object^, Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e) {
    if (padDragMode_ == 0 || e->Pointer->PointerId != padPointerId_)
        return;
    e->Handled = true;
    Windows::Foundation::Point pt =
        e->GetCurrentPoint(KeyboardCanvas)->Position;
    double dx = pt.X - padDragStartX_;
    double dy = pt.Y - padDragStartY_;
    if (padDock_ != 0) { /* patch59: resize dock strip */
        double delta = padDock_ == 1 ? -dy
                     : padDock_ == 2 ? dy
                     : padDock_ == 3 ? dx : -dx;
        padDockSize_ = padDragRectW_ + delta;
        ApplyDockLayout();
        return;
    }
    if (padDragMode_ == 1) {
        padX_ = padDragRectX_ + dx;
        padY_ = padDragRectY_ + dy;
    } else {
        padW_ = padDragRectW_ + dx;
        padH_ = padDragRectH_ + dy;
        /* Growing past the canvas edge shifts the panel left/up
         * instead of stopping (same as keyboard, patch30). */
        double cw = KeyboardCanvas->ActualWidth;
        double ch = KeyboardCanvas->ActualHeight;
        if (padW_ > cw) padW_ = cw;
        if (padH_ > ch) padH_ = ch;
        if (padX_ + padW_ > cw) padX_ = cw - padW_;
        if (padY_ + padH_ > ch) padY_ = ch - padH_;
        if (padX_ < 0) padX_ = 0;
        if (padY_ < 0) padY_ = 0;
    }
    PlaceTouchpadPanel(false);
}

void MainPage::OnTouchpadDragReleased(
        Object^ sender, Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e) {
    if (padDragMode_ == 0 || e->Pointer->PointerId != padPointerId_)
        return;
    e->Handled = true;
    padDragMode_ = 0;
    ((Windows::UI::Xaml::UIElement^)sender)
        ->ReleasePointerCapture(e->Pointer);
    if (padDock_ != 0) SaveDockSettings(); /* patch59 */
    else SaveTouchpadRect();
}

void MainPage::UpdateStickyVisuals() {
    /* patch46/47: accent when held (accent-text label:
     * white on blue, black on yellow), theme colors else. */
    auto on = ThemeBrush(kAccent);
    auto off = ThemeBrush(kBtnBg);
    auto onFg = ThemeBrush(kAccentText);
    auto offFg = ThemeBrush(kText);
    auto apply = [&](Windows::UI::Xaml::Controls::Button^ b, bool held) {
        if (!b) return;
        b->Background = held ? on : off;
        b->Foreground = held ? onFg : offFg;
    };
    apply(shiftKeyButton_, stickyShift_);
    apply(ctrlKeyButton_, stickyCtrl_);
    apply(altKeyButton_, stickyAlt_);
}

void MainPage::ReleaseStickyKeys() {
    if (stickyShift_) Host_InputKey((int)KBD_leftshift, 0);
    if (stickyCtrl_)  Host_InputKey((int)KBD_leftctrl, 0);
    if (stickyAlt_)   Host_InputKey((int)KBD_leftalt, 0);
    stickyShift_ = stickyCtrl_ = stickyAlt_ = false;
    UpdateStickyVisuals();
}


/* ---- patch59: keyboard/touchpad docking ------------------------------
 * yu: 仮想キーボード、タッチパッドをドッキングできるようにして
 * 画面もそれに合わせて / 縦のときは画面を上に移動させてあわせて.
 *
 * A docked panel reserves a strip along one edge: GuestArea
 * gets a Margin of that size, so the guest letterbox
 * (UpdateScreenRect), absolute pointer conversion
 * (PointerToGuest) and touchpad sensitivity (dispH_-based)
 * all shrink/follow with no extra math.  The panels stay in
 * the full-area KeyboardCanvas and are positioned into the
 * reserved strip; floating rects (kbX_/padX_...) are not
 * touched while docked, so undocking restores them exactly.
 *
 * Layout order: top/bottom docks span the full width and
 * stack from the edge (keyboard first, touchpad next);
 * left/right docks fill the remaining vertical span.
 * Sizes are clamped so the guest keeps at least 200 DIP in
 * each dimension (NEO portrait 720x1280 included).
 *
 * Portrait: the guest screen is top-aligned in GuestArea
 * (UpdateScreenRect) with all letterbox slack at the
 * bottom, beside the docked panels; PointerToGuest uses
 * the same center.  Landscape stays centered. */

bool MainPage::IsPortraitLayout() {
    /* Full row area (canvas), not GuestArea: a bottom dock
     * shrinking GuestArea must not flip the decision. */
    double cw = KeyboardCanvas->ActualWidth;
    double ch = KeyboardCanvas->ActualHeight;
    return cw > 0 && ch > cw;
}

void MainPage::UpdateDockMenuChecks() {
    for (int i = 0; i < 5; i++) {
        if (kbDockItems_[i])
            kbDockItems_[i]->IsChecked = kbDock_ == i;
        if (padDockItems_[i])
            padDockItems_[i]->IsChecked = padDock_ == i;
    }
}

void MainPage::SaveDockSettings() {
    static const wchar_t* kNames[5] = {
        L"float", L"bottom", L"top", L"left", L"right" };
    auto values = ApplicationData::Current->LocalSettings->Values;
    values->Insert(L"VirtualKeyboardDock",
        ref new Platform::String(kNames[kbDock_]));
    values->Insert(L"TouchpadDock",
        ref new Platform::String(kNames[padDock_]));
    wchar_t buf[32];
    swprintf(buf, 32, L"%.1f", kbDockSize_);
    values->Insert(L"VirtualKeyboardDockSize",
        ref new Platform::String(buf));
    swprintf(buf, 32, L"%.1f", padDockSize_);
    values->Insert(L"TouchpadDockSize",
        ref new Platform::String(buf));
}

void MainPage::SetDock(bool keyboard, int dock) {
    if (dock < 0 || dock > 4) dock = 0;
    if (keyboard) {
        kbDock_ = dock;
        /* Choosing a dock side shows the panel. */
        if (dock != 0 && !virtualKeyboard_) {
            virtualKeyboard_ = true;
            if (virtualKeyboardItem_)
                virtualKeyboardItem_->IsChecked = true;
            ApplicationData::Current->LocalSettings->Values->Insert(
                L"VirtualKeyboard", L"1");
            ApplyVirtualKeyboardVisibility();
        }
    } else {
        padDock_ = dock;
        if (dock != 0 && !touchpadMode_) {
            touchpadMode_ = true;
            if (touchpadItem_) touchpadItem_->IsChecked = true;
            ApplicationData::Current->LocalSettings->Values->Insert(
                L"TouchpadMode", L"1");
            ApplyTouchpadVisibility();
        }
    }
    SaveDockSettings();
    UpdateDockMenuChecks();
    if (dock == 0) {
        /* Back to the saved floating rect. */
        if (keyboard) PlaceKeyboardPanel(true);
        else PlaceTouchpadPanel(true);
    }
    ApplyDockLayout();
    static const wchar_t* kLabels[5] = {
        L"フローティング", L"下にドック", L"上にドック",
        L"左にドック", L"右にドック" };
    Status->Text = (keyboard ? Tr(L"キーボード: ") : Tr(L"タッチパッド: ")) +
        Tr(kLabels[dock]);
}

void MainPage::ApplyDockLayout() {
    double cw = KeyboardCanvas->ActualWidth;
    double ch = KeyboardCanvas->ActualHeight;
    if (cw <= 0 || ch <= 0) return;
    bool kbDocked = kbDock_ != 0 && virtualKeyboard_;
    bool padDocked = padDock_ != 0 && touchpadMode_;
    /* Clamp requested sizes: usable minimum, at most 55% of
     * the canvas dimension, guest keeps >= 200 DIP. */
    auto clampSize = [](double v, double total) {
        double hi = total * 0.55;
        if (hi < 140) hi = total < 140 ? total : 140;
        if (v < 140) v = 140;
        if (v > hi) v = hi;
        return v;
    };
    double kbSize = kbDocked
        ? clampSize(kbDockSize_,
                    kbDock_ <= 2 ? ch : cw) : 0;
    double padSize = padDocked
        ? clampSize(padDockSize_,
                    padDock_ <= 2 ? ch : cw) : 0;
    if (kbDocked) kbDockSize_ = kbSize;
    if (padDocked) padDockSize_ = padSize;
    /* Both panels on horizontal/vertical sides together
     * must still leave the guest 200 DIP; shrink
     * proportionally (floor 120 each). */
    double horiz = (kbDocked && kbDock_ <= 2 ? kbSize : 0) +
                   (padDocked && padDock_ <= 2 ? padSize : 0);
    if (horiz > ch - 200 && horiz > 0) {
        double scale = (ch - 200 < 240 ? 240 : ch - 200) / horiz;
        if (scale < 1) {
            if (kbDocked && kbDock_ <= 2) kbSize *= scale;
            if (padDocked && padDock_ <= 2) padSize *= scale;
        }
    }
    double vert = (kbDocked && kbDock_ >= 3 ? kbSize : 0) +
                  (padDocked && padDock_ >= 3 ? padSize : 0);
    if (vert > cw - 200 && vert > 0) {
        double scale = (cw - 200 < 240 ? 240 : cw - 200) / vert;
        if (scale < 1) {
            if (kbDocked && kbDock_ >= 3) kbSize *= scale;
            if (padDocked && padDock_ >= 3) padSize *= scale;
        }
    }
    double inL = 0, inT = 0, inR = 0, inB = 0;
    double kbRect[4] = { 0, 0, 0, 0 };
    double padRect[4] = { 0, 0, 0, 0 };
    /* Top/bottom first (full width, keyboard at the edge,
     * touchpad stacked inward), then left/right in the
     * remaining vertical span. */
    for (int pass = 0; pass < 2; pass++) {
        for (int which = 0; which < 2; which++) {
            bool isKb = which == 0;
            int dock = isKb ? kbDock_ : padDock_;
            bool docked = isKb ? kbDocked : padDocked;
            double size = isKb ? kbSize : padSize;
            double* rect = isKb ? kbRect : padRect;
            if (!docked) continue;
            if (pass == 0 && dock == 1) { /* bottom */
                rect[0] = 0; rect[1] = ch - inB - size;
                rect[2] = cw; rect[3] = size;
                inB += size;
            } else if (pass == 0 && dock == 2) { /* top */
                rect[0] = 0; rect[1] = inT;
                rect[2] = cw; rect[3] = size;
                inT += size;
            } else if (pass == 1 && dock == 3) { /* left */
                rect[0] = inL; rect[1] = inT;
                rect[2] = size; rect[3] = ch - inT - inB;
                inL += size;
            } else if (pass == 1 && dock == 4) { /* right */
                rect[0] = cw - inR - size; rect[1] = inT;
                rect[2] = size; rect[3] = ch - inT - inB;
                inR += size;
            }
        }
    }
    if (kbDocked) {
        KeyboardFloat->Width = kbRect[2];
        KeyboardFloat->Height = kbRect[3];
        Windows::UI::Xaml::Controls::Canvas::SetLeft(
            KeyboardFloat, kbRect[0]);
        Windows::UI::Xaml::Controls::Canvas::SetTop(
            KeyboardFloat, kbRect[1]);
    }
    if (padDocked) {
        TouchpadFloat->Width = padRect[2];
        TouchpadFloat->Height = padRect[3];
        Windows::UI::Xaml::Controls::Canvas::SetLeft(
            TouchpadFloat, padRect[0]);
        Windows::UI::Xaml::Controls::Canvas::SetTop(
            TouchpadFloat, padRect[1]);
    }
    /* Reserve the strips: guest letterbox/pointer math all
     * derive from GuestArea size + position. */
    GuestArea->Margin = Thickness(inL, inT, inR, inB);
    /* Handle labels + dock buttons follow the state. */
    KeyboardHandleText->Text = kbDock_ != 0
        ? Tr(L"キーボード（ドラッグでサイズ変更）")
        : Tr(L"キーボード（ドラッグで移動）");
    TouchpadHandleText->Text = padDock_ != 0
        ? Tr(L"タッチパッド（ドラッグでサイズ変更）")
        : Tr(L"タッチパッド（ドラッグで移動）");
    KeyboardDockButton->Content = kbDock_ != 0
        ? Tr(L"浮動") : Tr(L"ドック");
    TouchpadDockButton->Content = padDock_ != 0
        ? Tr(L"浮動") : Tr(L"ドック");
    /* Force letterbox recompute on the next tick (GuestArea
     * size changes asynchronously after the Margin). */
    dispW_ = dispH_ = 0;
    UpdateScreenRect();
}

void MainPage::BuildVirtualKeyboard() {
    using namespace Windows::UI::Xaml::Controls;
    struct KeyDef {
        const wchar_t* label;
        KBD_KEYS key;
        double weight;
        int sticky; /* 0 none, 1 shift, 2 ctrl, 3 alt */
    };
    static const KeyDef rows[][14] = {
        { {L"Esc",KBD_esc,1.2,0},{L"F1",KBD_f1,1,0},{L"F2",KBD_f2,1,0},
          {L"F3",KBD_f3,1,0},{L"F4",KBD_f4,1,0},{L"F5",KBD_f5,1,0},
          {L"F6",KBD_f6,1,0},{L"F7",KBD_f7,1,0},{L"F8",KBD_f8,1,0},
          {L"F9",KBD_f9,1,0},{L"F10",KBD_f10,1,0},{L"F11",KBD_f11,1,0},
          {L"F12",KBD_f12,1,0} },
        { {L"1",KBD_1,1,0},{L"2",KBD_2,1,0},{L"3",KBD_3,1,0},
          {L"4",KBD_4,1,0},{L"5",KBD_5,1,0},{L"6",KBD_6,1,0},
          {L"7",KBD_7,1,0},{L"8",KBD_8,1,0},{L"9",KBD_9,1,0},
          {L"0",KBD_0,1,0},{L"-",KBD_minus,1,0},{L"=",KBD_equals,1,0},
          {L"BS",KBD_backspace,1.4,0} },
        { {L"Tab",KBD_tab,1.4,0},{L"q",KBD_q,1,0},{L"w",KBD_w,1,0},
          {L"e",KBD_e,1,0},{L"r",KBD_r,1,0},{L"t",KBD_t,1,0},
          {L"y",KBD_y,1,0},{L"u",KBD_u,1,0},{L"i",KBD_i,1,0},
          {L"o",KBD_o,1,0},{L"p",KBD_p,1,0},{L"[",KBD_leftbracket,1,0},
          {L"]",KBD_rightbracket,1,0} },
        { {L"Caps",KBD_capslock,1.6,0},{L"a",KBD_a,1,0},{L"s",KBD_s,1,0},
          {L"d",KBD_d,1,0},{L"f",KBD_f,1,0},{L"g",KBD_g,1,0},
          {L"h",KBD_h,1,0},{L"j",KBD_j,1,0},{L"k",KBD_k,1,0},
          {L"l",KBD_l,1,0},{L";",KBD_semicolon,1,0},{L"'",KBD_quote,1,0},
          {L"Enter",KBD_enter,1.8,0} },
        { {L"Shift",KBD_leftshift,1.8,1},{L"z",KBD_z,1,0},{L"x",KBD_x,1,0},
          {L"c",KBD_c,1,0},{L"v",KBD_v,1,0},{L"b",KBD_b,1,0},
          {L"n",KBD_n,1,0},{L"m",KBD_m,1,0},{L",",KBD_comma,1,0},
          {L".",KBD_period,1,0},{L"/",KBD_slash,1,0},
          {L"\\",KBD_backslash,1,0},{L"↑",KBD_up,1.2,0} },
        { {L"Ctrl",KBD_leftctrl,1.4,2},{L"Alt",KBD_leftalt,1.4,3},
          {L"Space",KBD_space,5,0},{L"←",KBD_left,1.2,0},
          {L"↓",KBD_down,1.2,0},{L"→",KBD_right,1.2,0} },
    };
    static const int rowCounts[] = { 13, 13, 13, 13, 13, 6 };
    for (int r = 0; r < 6; r++) {
        auto rd = ref new RowDefinition();
        rd->Height = GridLength(1, GridUnitType::Star);
        KeyboardPanel->RowDefinitions->Append(rd);
        auto rowGrid = ref new Grid();
        Grid::SetRow(rowGrid, r);
        for (int i = 0; i < rowCounts[r]; i++) {
            const KeyDef& k = rows[r][i];
            auto cd = ref new ColumnDefinition();
            cd->Width = GridLength(k.weight, GridUnitType::Star);
            rowGrid->ColumnDefinitions->Append(cd);
            auto b = ref new Button();
            b->Content = ref new Platform::String(k.label);
            b->Margin = Thickness(1);
            b->Padding = Thickness(0);
            b->FontSize = 13;
            b->IsTabStop = false; /* never steal guest key focus */
            b->HorizontalAlignment =
                ::Windows::UI::Xaml::HorizontalAlignment::Stretch;
            b->VerticalAlignment =
                ::Windows::UI::Xaml::VerticalAlignment::Stretch;
            b->Foreground = ThemeBrush(kText); /* patch46/47 */
            b->Background = ThemeBrush(kBtnBg);
            b->BorderBrush = ThemeBrush(kBorder);
            b->BorderThickness = Thickness(theme_ == 2 ? 2.0 : 1.0);
            Grid::SetColumn(b, i);
            if (k.sticky == 1) shiftKeyButton_ = b;
            if (k.sticky == 2) ctrlKeyButton_ = b;
            if (k.sticky == 3) altKeyButton_ = b;
            KBD_KEYS key = k.key;
            int sticky = k.sticky;
            b->AddHandler(Windows::UI::Xaml::UIElement::PointerPressedEvent,
                ref new Windows::UI::Xaml::Input::PointerEventHandler(
                [this, key, sticky](Object^,
                    Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e) {
                    e->Handled = true;
                    if (sticky) {
                        bool* state = sticky == 1 ? &stickyShift_
                                    : sticky == 2 ? &stickyCtrl_
                                                  : &stickyAlt_;
                        *state = !*state;
                        Host_InputKey((int)key, *state ? 1 : 0);
                        UpdateStickyVisuals();
                    } else {
                        Host_InputKey((int)key, 1);
                    }
                }), true);
            b->AddHandler(Windows::UI::Xaml::UIElement::PointerReleasedEvent,
                ref new Windows::UI::Xaml::Input::PointerEventHandler(
                [this, key, sticky](Object^,
                    Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e) {
                    e->Handled = true;
                    if (!sticky) {
                        Host_InputKey((int)key, 0);
                        /* One-shot modifiers: released after the
                         * key they modified (Tiny8086方式). */
                        ReleaseStickyKeys();
                    }
                }), true);
            b->AddHandler(Windows::UI::Xaml::UIElement::PointerCanceledEvent,
                ref new Windows::UI::Xaml::Input::PointerEventHandler(
                [this, key, sticky](Object^,
                    Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e) {
                    e->Handled = true;
                    if (!sticky) {
                        Host_InputKey((int)key, 0);
                        ReleaseStickyKeys();
                    }
                }), true);
            rowGrid->Children->Append(b);
        }
        KeyboardPanel->Children->Append(rowGrid);
    }
}

/* Touchpad long-press: 500ms nearly still -> right click. */
void MainPage::OnTouchpadLongPress(Object^, Object^) {
    touchpadTimer_->Stop();
    if (!tpDown_ || tpMoved_ || tpLongFired_ || tpDragButtonDown_) return;
    tpLongFired_ = true;
    Host_InputMouseButton(1, 1);
    Host_InputMouseButton(1, 0);
}

/* ---- M2 mouse ----------------------------------------------------------
 * patch39: the guest image box is dispW_ x dispH_ (UpdateScreenRect:
 * aspect/overscan/scaler), centered in GuestArea and rotated by
 * rotation_.  Normalize the pointer position into 0..1 guest
 * coordinates -- the same normalization upstream sdlmain.cpp
 * applies with sdl.clip before Mouse_CursorMoved().  Relative
 * deltas are expressed in guest pixels.  No mouse capture:
 * absolute positioning only (emulate=false in host_input.cpp). */
bool MainPage::PointerToGuest(
        Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e,
        float* nx, float* ny) {
    if (bmpW_ <= 0 || bmpH_ <= 0) return false;
    double aw = GuestArea->ActualWidth, ah = GuestArea->ActualHeight;
    if (aw <= 0 || ah <= 0 || dispW_ <= 0 || dispH_ <= 0)
        return false;
    Windows::Foundation::Point pt =
        e->GetCurrentPoint(GuestArea)->Position;
    /* patch59: portrait top-aligns the screen (see
     * UpdateScreenRect), so its center is dispH_/2 from the
     * top instead of ah/2.  Horizontal stays centered. */
    double vx = pt.X - aw / 2;
    double vy = pt.Y - (IsPortraitLayout() ? dispH_ / 2 : ah / 2);
    /* Inverse of the clockwise RenderTransform rotation. */
    double lx, ly;
    switch (rotation_) {
    case 90:  lx = vy;  ly = -vx; break;
    case 180: lx = -vx; ly = -vy; break;
    case 270: lx = -vy; ly = vx;  break;
    default:  lx = vx;  ly = vy;  break;
    }
    double x = lx / dispW_ + 0.5, y = ly / dispH_ + 0.5;
    if (x < 0) x = 0; if (x > 1) x = 1;
    if (y < 0) y = 0; if (y > 1) y = 1;
    *nx = (float)x; *ny = (float)y;
    return true;
}

static void SendMouseMove(float nx, float ny,
                          bool* seen, float* lastX, float* lastY,
                          int bmpW, int bmpH) {
    float xrel = *seen ? (nx - *lastX) * bmpW : 0;
    float yrel = *seen ? (ny - *lastY) * bmpH : 0;
    *seen = true; *lastX = nx; *lastY = ny;
    Host_InputMouseMove(xrel, yrel, nx, ny);
}

/* patch38: touchpad gestures run on the floating panel surface
 * only.  Coordinates are surface-local DIP; sensitivity is the
 * patch28 formula (delta x 2.0 / letterbox scale), which does
 * not depend on the panel size. */
void MainPage::OnTouchpadSurfaceMoved(Object^,
        Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e) {
    /* Relative drag: finger delta -> guest pixels.  Sensitivity
     * 2.0 host px -> guest px before letterbox scale, so a
     * full-width swipe crosses the guest screen about twice
     * on the NEO (scale 1) and less on a large PC window. */
    if (!tpDown_ || e->Pointer->PointerId != tpPointerId_) return;
    Windows::Foundation::Point pt =
        e->GetCurrentPoint(TouchpadSurface)->Position;
    double dx = pt.X - tpLastX_, dy = pt.Y - tpLastY_;
    tpLastX_ = pt.X; tpLastY_ = pt.Y;
    if (dx * dx + dy * dy > 0 &&
        (pt.X - tpStartX_) * (pt.X - tpStartX_) +
        (pt.Y - tpStartY_) * (pt.Y - tpStartY_) > 100) { /* >10 DIP */
        tpMoved_ = true;
        touchpadTimer_->Stop(); /* no long-press while dragging */
    }
    if (bmpW_ <= 0 || bmpH_ <= 0) return;
    /* patch39: sensitivity from the actual display rect, and the
     * finger delta rotated into guest orientation. */
    double scale = dispH_ > 0 ? dispH_ / bmpH_ : 1.0;
    if (scale <= 0) scale = 1.0;
    double gx, gy;
    switch (rotation_) {
    case 90:  gx = dy;  gy = -dx; break;
    case 180: gx = -dx; gy = -dy; break;
    case 270: gx = -dy; gy = dx;  break;
    default:  gx = dx;  gy = dy;  break;
    }
    float xrel = (float)(gx * 2.0 / scale);
    float yrel = (float)(gy * 2.0 / scale);
    mouseX_ += xrel / bmpW_;
    mouseY_ += yrel / bmpH_;
    if (mouseX_ < 0) mouseX_ = 0; if (mouseX_ > 1) mouseX_ = 1;
    if (mouseY_ < 0) mouseY_ = 0; if (mouseY_ > 1) mouseY_ = 1;
    mouseSeen_ = true;
    Host_InputMouseMove(xrel, yrel, mouseX_, mouseY_);
    e->Handled = true;
}

/* Guest-area pointer.  patch38: while touchpad mode is on,
 * touch/pen outside the floating panel is ignored (mis-touch
 * prevention); a physical mouse keeps the conventional
 * absolute positioning so PC use is unchanged. */
static bool IsPhysicalMouse(
        Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e) {
    return e->Pointer->PointerDeviceType ==
        Windows::Devices::Input::PointerDeviceType::Mouse;
}

/* patch52: touch reveal for the hidden menu bar.  Touch has
 * no hover, so the patch39 PointerMoved reveal alone leaves
 * the bar unreachable on the NEO (and touchpad mode ignores
 * panel-external touch entirely).  A press in the top 24 DIP
 * of the guest area reveals the bar and is consumed, so it
 * does not also click the guest; a press lower down hides a
 * temporarily revealed bar again and then proceeds normally.
 * No-op while showmenu is on. */
bool MainPage::RevealMenuBarForPointer(
        Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e) {
    if (showMenu_) return false;
    double y = e->GetCurrentPoint(GuestArea)->Position.Y;
    if (y < 24 &&
        MenuBarGrid->Visibility ==
            Windows::UI::Xaml::Visibility::Collapsed) {
        MenuBarGrid->Visibility =
            Windows::UI::Xaml::Visibility::Visible;
        return true;
    }
    if (y > 64)
        MenuBarGrid->Visibility =
            Windows::UI::Xaml::Visibility::Collapsed;
    return false;
}

void MainPage::OnPointerMoved(Object^,
        Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e) {
    /* patch39 showmenu off: pointer at the top edge reveals the
     * menu bar, moving away hides it again.  patch52: the
     * reveal band is 24 DIP (touch drags included), and only a
     * physical mouse auto-hides on move-away -- a touch drag
     * away from the top must not hide the bar before the
     * メニュー button can be tapped. */
    if (!showMenu_) {
        double y = e->GetCurrentPoint(GuestArea)->Position.Y;
        if (y < 24)
            MenuBarGrid->Visibility =
                Windows::UI::Xaml::Visibility::Visible;
        else if (y > 64 && IsPhysicalMouse(e))
            MenuBarGrid->Visibility =
                Windows::UI::Xaml::Visibility::Collapsed;
    }
    if (touchpadMode_ && !IsPhysicalMouse(e)) return;
    float nx, ny;
    if (!PointerToGuest(e, &nx, &ny)) return;
    /* patch54 quick-edit selection drag: highlight follows
     * the pointer (guest pixels); the guest mouse itself
     * does not move during selection (upstream). */
    if (clipSelectId_ != 0 &&
        e->Pointer->PointerId == clipSelectId_) {
        int gx = (int)(nx * bmpW_), gy = (int)(ny * bmpH_);
        if (gx != clipSelectX_ || gy != clipSelectY_) {
            clipSelectX_ = gx;
            clipSelectY_ = gy;
            Host_MenuAction(55, (gx & 0xFFFF) | ((gy & 0xFFFF) << 16));
        }
        return;
    }
    SendMouseMove(nx, ny, &mouseSeen_, &mouseX_, &mouseY_,
                  bmpW_, bmpH_);
}

void MainPage::OnTouchpadSurfacePressed(Object^,
        Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e) {
    /* Gestures: tap = left click, long-press (500ms still) =
     * right click, drag = move, double-tap then drag = left
     * button held while moving (drag & drop).  Physical
     * right/middle buttons pass through immediately so PC
     * testing still works.  A second finger on the surface is
     * ignored while a gesture is active (the left/right hold
     * buttons are separate elements and still work). */
    if (tpDown_) { e->Handled = true; return; }
    auto props = e->GetCurrentPoint(TouchpadSurface)->Properties;
    Windows::Foundation::Point pt =
        e->GetCurrentPoint(TouchpadSurface)->Position;
    tpDown_ = true;
    tpMoved_ = false;
    tpLongFired_ = false;
    tpDragButtonDown_ = false;
    tpPassthroughButton_ = false;
    tpPointerId_ = e->Pointer->PointerId;
    tpStartX_ = tpLastX_ = pt.X;
    tpStartY_ = tpLastY_ = pt.Y;
    tpDownTick_ = GetTickCount64();
    TouchpadSurface->CapturePointer(e->Pointer);
    if (props->IsRightButtonPressed || props->IsMiddleButtonPressed) {
        tpPassthroughButton_ = true;
        if (props->IsRightButtonPressed)  Host_InputMouseButton(1, 1);
        if (props->IsMiddleButtonPressed) Host_InputMouseButton(2, 1);
    } else if (tpDownTick_ - tpLastTapTick_ < 350 &&
               (pt.X - tpLastTapX_) * (pt.X - tpLastTapX_) +
               (pt.Y - tpLastTapY_) * (pt.Y - tpLastTapY_) < 900) {
        /* Second tap quickly after the first: hold left. */
        tpDragButtonDown_ = true;
        Host_InputMouseButton(0, 1);
    } else {
        touchpadTimer_->Start(); /* long-press -> right click */
    }
    e->Handled = true;
}

void MainPage::OnPointerPressed(Object^,
        Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e) {
    /* patch52: top-edge press reveals the hidden bar before
     * the touchpad-mode panel-external ignore, so the menu
     * stays reachable by touch in every mode. */
    if (RevealMenuBarForPointer(e)) {
        e->Handled = true;
        return;
    }
    if (touchpadMode_ && !IsPhysicalMouse(e)) {
        e->Handled = true; /* panel-external touch: ignore */
        return;
    }
    float nx, ny;
    bool inGuest = PointerToGuest(e, &nx, &ny);
    if (inGuest)
        SendMouseMove(nx, ny, &mouseSeen_, &mouseX_, &mouseY_,
                      bmpW_, bmpH_);
    auto props = e->GetCurrentPoint(Screen)->Properties;
    /* patch54 quick edit (upstream HandleMouseButton): with
     * quick edit on or Shift held, pressing the configured
     * clipboard button (right/middle) starts a text
     * selection instead of reaching the guest; drag copies,
     * click pastes (see OnPointerReleased).  Physical mouse
     * only -- touch goes through the touchpad panel, whose
     * gestures would conflict.  Left press with the modifier
     * clears an existing selection highlight. */
    if (IsPhysicalMouse(e) && inGuest &&
        (quickEdit_ || physShiftDown_)) {
        int gx = (int)(nx * bmpW_), gy = (int)(ny * bmpH_);
        bool clipButton =
            (clipMbutton_ == 3 && props->IsRightButtonPressed) ||
            (clipMbutton_ == 2 && props->IsMiddleButtonPressed);
        if (clipButton && clipSelectId_ == 0) {
            clipSelectId_ = e->Pointer->PointerId;
            clipSelectX_ = gx;
            clipSelectY_ = gy;
            GuestArea->CapturePointer(e->Pointer);
            Host_MenuAction(54, (gx & 0xFFFF) | ((gy & 0xFFFF) << 16));
            e->Handled = true;
            return;
        }
        if (props->IsLeftButtonPressed)
            Host_MenuAction(58, 0);
    }
    /* Button numbering matches upstream sdlmain.cpp:
     * 0=left, 1=right, 2=middle. */
    if (props->IsLeftButtonPressed)   Host_InputMouseButton(0, 1);
    if (props->IsRightButtonPressed)  Host_InputMouseButton(1, 1);
    if (props->IsMiddleButtonPressed) Host_InputMouseButton(2, 1);
    e->Handled = true;
}

void MainPage::OnTouchpadSurfaceReleased(Object^,
        Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e) {
    if (!tpDown_ || e->Pointer->PointerId != tpPointerId_) return;
    touchpadTimer_->Stop();
    TouchpadSurface->ReleasePointerCapture(e->Pointer);
    unsigned long long now = GetTickCount64();
    if (tpPassthroughButton_) {
        using Windows::UI::Input::PointerUpdateKind;
        switch (e->GetCurrentPoint(TouchpadSurface)->Properties->PointerUpdateKind) {
        case PointerUpdateKind::RightButtonReleased:
            Host_InputMouseButton(1, 0); break;
        case PointerUpdateKind::MiddleButtonReleased:
            Host_InputMouseButton(2, 0); break;
        default: break;
        }
    } else if (tpDragButtonDown_) {
        Host_InputMouseButton(0, 0);
    } else if (!tpLongFired_ && !tpMoved_ &&
               now - tpDownTick_ < 400) {
        /* Tap: left click, and remember for double-tap-drag.
         * tpStart is surface-local; if the panel moved between
         * taps the double-tap window may miss, harmless. */
        Host_InputMouseButton(0, 1);
        Host_InputMouseButton(0, 0);
        tpLastTapTick_ = now;
        tpLastTapX_ = tpStartX_;
        tpLastTapY_ = tpStartY_;
    }
    tpDown_ = false;
    tpDragButtonDown_ = false;
    tpPassthroughButton_ = false;
    e->Handled = true;
}

void MainPage::OnPointerReleased(Object^,
        Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e) {
    /* patch54 quick-edit selection end: drag copies the
     * selection, click (no drag) pastes -- decided on the
     * emulator thread (action 56, upstream threshold).
     * Refresh the cache from the UWP clipboard first so a
     * click-paste uses current host text; the refresh is
     * async, so enqueue the end after it via thenPaste only
     * when it is a click... simpler: pull now (usually the
     * ContentChanged mirror already has it) and end the
     * selection immediately. */
    if (clipSelectId_ != 0 &&
        e->Pointer->PointerId == clipSelectId_) {
        clipSelectId_ = 0;
        GuestArea->ReleasePointerCapture(e->Pointer);
        SyncClipboardFromUwp(false);
        float nx, ny;
        int gx = clipSelectX_, gy = clipSelectY_;
        if (PointerToGuest(e, &nx, &ny)) {
            gx = (int)(nx * bmpW_);
            gy = (int)(ny * bmpH_);
        }
        Host_MenuAction(56, (gx & 0xFFFF) | ((gy & 0xFFFF) << 16));
        e->Handled = true;
        return;
    }
    if (touchpadMode_ && !IsPhysicalMouse(e)) {
        e->Handled = true;
        return;
    }
    /* PointerPointProperties on release no longer reports the released
     * button as pressed; PointerUpdateKind says which one went up. */
    using Windows::UI::Input::PointerUpdateKind;
    switch (e->GetCurrentPoint(Screen)->Properties->PointerUpdateKind) {
    case PointerUpdateKind::LeftButtonReleased:
        Host_InputMouseButton(0, 0); break;
    case PointerUpdateKind::RightButtonReleased:
        Host_InputMouseButton(1, 0); break;
    case PointerUpdateKind::MiddleButtonReleased:
        Host_InputMouseButton(2, 0); break;
    default: break;
    }
    e->Handled = true;
}

void MainPage::OnPointerWheelChanged(Object^,
        Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e) {
    /* WinRT delta: +120 per notch up.  Mouse_WheelMoved wants
     * negative for up (upstream HandleMouseWheel). */
    int delta = e->GetCurrentPoint(Screen)->Properties->MouseWheelDelta;
    int notches = delta / 120;
    if (notches == 0 && delta != 0) notches = delta > 0 ? 1 : -1;
    /* patch71 wheel conversion (upstream wheel_key 1..7) */
    if (wheelKey71_ != 0 && !wheelGuest71_) {
        int k = 0; bool ctrl = false;
        switch (wheelKey71_) {
        case 1: k = KBD_up; break;
        case 2: k = KBD_left; break;
        case 3: k = KBD_pageup; break;
        case 4: k = KBD_up; ctrl = true; break;
        case 5: k = KBD_left; ctrl = true; break;
        case 6: k = KBD_pageup; ctrl = true; break;
        case 7: k = KBD_w; ctrl = true; break;
        }
        int downKey = k;
        if (wheelKey71_ == 1 || wheelKey71_ == 4) downKey = KBD_down;
        if (wheelKey71_ == 2 || wheelKey71_ == 5) downKey = KBD_right;
        if (wheelKey71_ == 3 || wheelKey71_ == 6) downKey = KBD_pagedown;
        if (wheelKey71_ == 7) downKey = KBD_z;
        int n = notches < 0 ? -notches : notches;
        if (ctrl) Host_InputKey((int)KBD_leftctrl, 1);
        for (int i = 0; i < n; i++) {
            int key = notches > 0 ? k : downKey;
            Host_InputKey(key, 1);
            Host_InputKey(key, 0);
        }
        if (ctrl) Host_InputKey((int)KBD_leftctrl, 0);
    } else {
        Host_InputMouseWheel(-notches);
    }
    e->Handled = true;
}

void MainPage::OnTouchpadSurfaceCanceled(Object^,
        Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e) {
    /* System took the pointer (gesture, window switch): never
     * leave a guest button stuck down.  Only the gesture
     * pointer cancels the gesture; other pointers (hold
     * buttons) release through their own handlers. */
    if (tpDown_ && e->Pointer->PointerId != tpPointerId_) return;
    CancelTouchpadGesture();
    e->Handled = true;
}

void MainPage::OnPointerCanceled(Object^,
        Windows::UI::Xaml::Input::PointerRoutedEventArgs^ e) {
    /* Guest-area pointer canceled: release physical-mouse
     * buttons so nothing sticks.  Touchpad gestures are
     * captured by the panel surface and cancel there. */
    if (clipSelectId_ != 0 &&
        e->Pointer->PointerId == clipSelectId_) {
        /* patch54: canceled selection clears the highlight
         * without copying/pasting. */
        clipSelectId_ = 0;
        Host_MenuAction(58, 0);
    }
    if (!tpDown_) {
        Host_InputMouseButton(0, 0);
        Host_InputMouseButton(1, 0);
        Host_InputMouseButton(2, 0);
    }
    e->Handled = true;
}

/* ---- patch71 remaining grey menu items ---- */
void MainPage::PickLanguageFile71() {
    FileOpenPicker^ picker = ref new FileOpenPicker();
    picker->SuggestedStartLocation = PickerLocationId::DocumentsLibrary;
    picker->ViewMode = PickerViewMode::List;
    picker->FileTypeFilter->Append(L".lng");
    picker->FileTypeFilter->Append(L".txt");
    create_task(picker->PickSingleFileAsync())
    .then([this](StorageFile^ file) {
        if (!file) return task<StorageFile^>([] { return (StorageFile^)nullptr; });
        return create_task(file->CopyAsync(
            ApplicationData::Current->LocalFolder, file->Name,
            NameCollisionOption::ReplaceExisting));
    })
    .then([this](task<StorageFile^> prev) {
        StorageFile^ copied = nullptr;
        try { copied = prev.get(); } catch (...) {}
        if (!copied) return;
        Host_LoadLanguageFile(ToAnsi(copied->Path).c_str());
        Status->Text = Tr(L"言語ファイル: ") + copied->Name;
    }, task_continuation_context::use_current());
}
void MainPage::PickSaveFile71() {
    FileOpenPicker^ picker = ref new FileOpenPicker();
    picker->SuggestedStartLocation = PickerLocationId::DocumentsLibrary;
    picker->ViewMode = PickerViewMode::List;
    picker->FileTypeFilter->Append(L".sav");
    create_task(picker->PickSingleFileAsync())
    .then([this](StorageFile^ file) {
        if (!file) return task<StorageFile^>([] { return (StorageFile^)nullptr; });
        return create_task(ApplicationData::Current->LocalFolder
            ->CreateFolderAsync(L"save", CreationCollisionOption::OpenIfExists))
        .then([file](StorageFolder^ save) {
            return create_task(file->CopyAsync(
                save, file->Name, NameCollisionOption::ReplaceExisting));
        });
    })
    .then([this](task<StorageFile^> prev) {
        StorageFile^ copied = nullptr;
        try { copied = prev.get(); } catch (...) {}
        if (!copied) return;
        Host_SetSaveFile(ToAnsi(copied->Path).c_str());
        Status->Text = Tr(L"セーブファイル: ") + copied->Name;
    }, task_continuation_context::use_current());
}
void MainPage::SaveScreenshotRaw71() {
    /* Raw framebuffer dump (BGRA, no BMP header) + size in name. */
    Host_LockFramebuffer();
    int w = 0, h = 0, pitch = 0; uint64_t frame = 0;
    const uint32_t* fb = Host_GetFramebuffer(&w, &h, &pitch, &frame);
    if (!fb || w <= 0 || h <= 0) {
        Host_UnlockFramebuffer();
        Status->Text = Tr(L"スクリーンショット失敗（画面なし）");
        return;
    }
    std::vector<uint32_t> pixels((size_t)w * h);
    for (int y = 0; y < h; y++)
        memcpy(&pixels[(size_t)y * w],
               reinterpret_cast<const byte*>(fb) + (size_t)y * pitch,
               (size_t)w * 4);
    Host_UnlockFramebuffer();
    wchar_t name[96]; SYSTEMTIME st; GetLocalTime(&st);
    swprintf(name, 96, L"raw-%04d%02d%02d-%02d%02d%02d-%dx%d.bgra",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute,
             st.wSecond, w, h);
    std::string path = ToAnsi(localPath_) + "\\" +
                       ToAnsi(ref new Platform::String(name));
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) { Status->Text = Tr(L"スクリーンショット保存失敗"); return; }
    fwrite(pixels.data(), 4, pixels.size(), f);
    fclose(f);
    Status->Text = Tr(L"保存: ") + ref new Platform::String(name);
}
void MainPage::ToggleAvi71() {
    if (aviFile71_) {
        FILE* f = (FILE*)aviFile71_; aviFile71_ = nullptr;
        /* Patch RIFF/AVI sizes in the header written at start. */
        long total = ftell(f);
        fseek(f, 4, SEEK_SET);
        uint32_t riff = (uint32_t)(total - 8); fwrite(&riff, 4, 1, f);
        fseek(f, 48, SEEK_SET);
        uint32_t frames = (uint32_t)aviFrames71_; fwrite(&frames, 4, 1, f);
        fseek(f, 140, SEEK_SET);
        uint32_t len = (uint32_t)aviFrames71_; fwrite(&len, 4, 1, f);
        fclose(f);
        Status->Text = Tr(L"動画保存終了");
        return;
    }
    Host_LockFramebuffer();
    int w = 0, h = 0, pitch = 0; uint64_t frame = 0;
    const uint32_t* fb = Host_GetFramebuffer(&w, &h, &pitch, &frame);
    Host_UnlockFramebuffer();
    if (!fb || w <= 0 || h <= 0) {
        Status->Text = Tr(L"スクリーンショット失敗（画面なし）");
        return;
    }
    aviW71_ = w; aviH71_ = h; aviFrames71_ = 0; aviLast71_ = 0;
    wchar_t name[64]; SYSTEMTIME st; GetLocalTime(&st);
    swprintf(name, 64, L"capture-%04d%02d%02d-%02d%02d%02d.avi",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    std::string path = ToAnsi(localPath_) + "\\" +
                       ToAnsi(ref new Platform::String(name));
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) { Status->Text = Tr(L"スクリーンショット保存失敗"); return; }
    /* Uncompressed AVI (DIB frames), 15 fps sampling. */
    uint8_t hdr[224] = {};
    auto put32 = [&](int off, uint32_t v) { memcpy(hdr + off, &v, 4); };
    auto put16 = [&](int off, uint16_t v) { memcpy(hdr + off, &v, 2); };
    memcpy(hdr, "RIFF", 4); memcpy(hdr + 8, "AVI ", 4);
    memcpy(hdr + 12, "LIST", 4); put32(16, 192);
    memcpy(hdr + 20, "hdrlavih", 8); put32(28, 56);
    put32(32, 66667); /* usec/frame */
    put32(36, (uint32_t)(w * h * 4 * 15));
    put32(44, 0x10); put32(48, 0); /* total frames patched */
    put32(56, 1); put32(60, (uint32_t)(w * h * 4));
    put32(64, (uint32_t)w); put32(68, (uint32_t)h);
    memcpy(hdr + 88, "LIST", 4); put32(92, 116);
    memcpy(hdr + 96, "strlstrh", 8); put32(104, 56);
    memcpy(hdr + 108, "vidsDIB ", 8);
    put32(128, 1); put32(132, 15); put32(136, 0);
    put32(140, 0); /* length patched */
    put32(144, (uint32_t)(w * h * 4));
    put32(152, 0xFFFFFFFFu);
    put16(160, 0); put16(162, 0);
    put16(164, (uint16_t)w); put16(166, (uint16_t)h);
    memcpy(hdr + 168, "strf", 4); put32(172, 40);
    put32(176, 40); put32(180, (uint32_t)w);
    put32(184, (uint32_t)(-(int32_t)h));
    put16(188, 1); put16(190, 32);
    put32(196, (uint32_t)(w * h * 4));
    memcpy(hdr + 216, "LIST", 4);
    memcpy(hdr + 224 - 4, "movi", 4);
    /* movi size at 220 patched loosely (players tolerate 0) */
    fwrite(hdr, 1, 224, f);
    aviFile71_ = f;
    Status->Text = Tr(L"動画保存中: ") + ref new Platform::String(name);
}
void MainPage::AviFrame71() {
    if (!aviFile71_) return;
    unsigned long long now = GetTickCount64();
    if (now - aviLast71_ < 66) return;
    aviLast71_ = now;
    Host_LockFramebuffer();
    int w = 0, h = 0, pitch = 0; uint64_t frame = 0;
    const uint32_t* fb = Host_GetFramebuffer(&w, &h, &pitch, &frame);
    if (!fb || w != aviW71_ || h != aviH71_) {
        Host_UnlockFramebuffer(); return;
    }
    std::vector<uint32_t> pixels((size_t)w * h);
    for (int y = 0; y < h; y++)
        memcpy(&pixels[(size_t)y * w],
               reinterpret_cast<const byte*>(fb) + (size_t)y * pitch,
               (size_t)w * 4);
    Host_UnlockFramebuffer();
    FILE* f = (FILE*)aviFile71_;
    uint32_t size = (uint32_t)pixels.size() * 4;
    fwrite("00db", 1, 4, f); fwrite(&size, 4, 1, f);
    fwrite(pixels.data(), 1, size, f);
    if (size & 1) fputc(0, f);
    aviFrames71_++;
}
void MainPage::HandleGrey71(Platform::String^ action) {
    std::wstring a(action->Data());
    std::wstring key = a.substr(4);
    auto arg = [&]() {
        size_t c = key.rfind(L':');
        return c == std::wstring::npos ? 0 : _wtoi(key.c_str() + c + 1);
    };
    if (key == L"lang") { PickLanguageFile71(); return; }
    if (key == L"savefile") { PickSaveFile71(); return; }
    if (key == L"rawshot") { SaveScreenshotRaw71(); return; }
    if (key == L"avi" || key == L"multiavi") { ToggleAvi71(); return; }
    if (key == L"capkb") {
        capKeyboard71_ = !capKeyboard71_;
        Status->Text = capKeyboard71_ ? Tr(L"キーボードキャプチャ ON")
                                      : Tr(L"キーボードキャプチャ OFF");
        return;
    }
    if (key == L"capmouse") {
        mouseCapture71_ = !mouseCapture71_;
        if (mouseCapture71_ && !touchpadMode_) OnTouchpadToggle(nullptr, nullptr);
        Status->Text = mouseCapture71_ ? Tr(L"マウスキャプチャ ON（相対移動）")
                                       : Tr(L"マウスキャプチャ OFF");
        return;
    }
    if (key == L"autolock") {
        mouseAutolock71_ = !mouseAutolock71_;
        Status->Text = mouseAutolock71_ ? Tr(L"マウス自動ロック ON")
                                         : Tr(L"マウス自動ロック OFF");
        return;
    }
    if (key.rfind(L"wheel:", 0) == 0) {
        wheelKey71_ = arg();
        Status->Text = Tr(L"ホイール変換を設定");
        return;
    }
    if (key == L"wheelguest") {
        wheelGuest71_ = !wheelGuest71_;
        Status->Text = wheelGuest71_ ? Tr(L"ホイールはゲストに直接送信")
                                      : Tr(L"ホイール変換を適用");
        return;
    }
    if (key == L"ontop") {
        using namespace Windows::UI::ViewManagement;
        auto view = ApplicationView::GetForCurrentView();
        auto mode = view->ViewMode == ApplicationViewMode::CompactOverlay
                        ? ApplicationViewMode::Default
                        : ApplicationViewMode::CompactOverlay;
        create_task(view->TryEnterViewModeAsync(mode))
        .then([this](task<bool> prev) {
            bool ok = false;
            try { ok = prev.get(); } catch (...) {}
            Status->Text = ok ? Tr(L"常に手前を切替")
                              : Tr(L"常に手前はこの環境では使えません");
        }, task_continuation_context::use_current());
        return;
    }
    if (key == L"pauseints") {
        pauseInts71_ = !pauseInts71_;
        Host_SetPauseInterrupts(pauseInts71_ ? 1 : 0);
        Status->Text = pauseInts71_ ? Tr(L"一時停止中（割込みは有効）")
                                    : Tr(L"再開");
        return;
    }
    if (key == L"center") {
        using namespace Windows::UI::ViewManagement;
        using namespace Windows::Foundation;
        auto view = ApplicationView::GetForCurrentView();
        Rect vb = view->VisibleBounds;
        Size cur(vb.Width, vb.Height);
        bool ok = false;
        try { ok = view->TryResizeView(cur); } catch (...) {}
        Status->Text = ok ? Tr(L"ウィンドウを中央に配置")
                          : Tr(L"ウィンドウ位置は変更できません");
        return;
    }
    if (key == L"print" || key == L"formfeed") {
        Status->Text = Tr(L"プリンタ未接続（印刷はスクリーンショットで代用）");
        if (key == L"print") SaveScreenshot();
        return;
    }
    if (key == L"wav") {
        std::string path = ToAnsi(localPath_) + "\\capture.wav";
        int r = Host_WavCaptureToggle(path.c_str());
        wav71_ = r == 1;
        Status->Text = r == 1 ? Tr(L"WAV 保存中: capture.wav")
                     : r == 0 ? Tr(L"WAV 保存終了: capture.wav")
                              : Tr(L"WAV 保存失敗");
        return;
    }
    if (key == L"midi") {
        std::string path = ToAnsi(localPath_) + "\\capture.mid";
        int r = Host_MidiCaptureToggle(path.c_str());
        midi71_ = r == 1;
        Status->Text = r == 1 ? Tr(L"MIDI 保存中: capture.mid")
                     : r == 0 ? Tr(L"MIDI 保存終了: capture.mid")
                              : Tr(L"MIDI 保存失敗");
        return;
    }
    if (key == L"netlog") {
        netLog71_ = !netLog71_;
        Host_LogSetEnabled(netLog71_ ? 1 : 0);
        Status->Text = netLog71_ ? Tr(L"ネットワーク記録 ON（ログへ）")
                                 : Tr(L"ネットワーク記録 OFF");
        return;
    }
    if (key == L"logshow") { OpenInfoPanel(Tr(L"ログ"), 7, 0); return; }
    if (key == L"logsave") {
        std::vector<char> buf(262144);
        int n = Host_LogCopyText(&buf[0], (int)buf.size());
        std::string path = ToAnsi(localPath_) + "\\dosbox-x.log";
        FILE* f = fopen(path.c_str(), "wb");
        if (f) { if (n > 0) fwrite(&buf[0], 1, n, f); fclose(f); }
        Status->Text = f ? Tr(L"保存: dosbox-x.log")
                         : Tr(L"ログ保存失敗");
        return;
    }
    if (key == L"logclear") { Host_LogClear(); Status->Text = Tr(L"ログ消去"); return; }
    if (key == L"autosaveset") { OpenConfigToolAt(L"dosbox", L"autosave"); return; }
    if (key == L"codeinfo") { OpenInfoPanel(Tr(L"コードの概要"), 7, 0); return; }
    if (key == L"stateinfo") {
        Host_MenuAction(73, 0);
        OpenInfoPanel(Tr(L"状態の情報"), 8, 0);
        return;
    }
    /* host actions 60..88 */
    static const std::map<std::wstring, int> hostMap = {
        {L"save",60},{L"load",61},{L"autosave",62},{L"noremark",63},
        {L"force",64},{L"usefile",65},{L"lastauto",68},
        {L"prevslot",69},{L"nextslot",70},{L"delslot",71},
        {L"refreshslots",72},{L"nmi",74},{L"extcharset",75},
        {L"logint21",76},{L"logfileio",77},{L"logdisable",78},
        {L"waiterr",79},{L"videodbg",80},{L"refreshtest",81},
        {L"speedlock",82},{L"int2f",85},{L"intro",86},
        {L"printerlist",87},{L"netlist",88},
    };
    auto it = hostMap.find(key);
    if (it != hostMap.end()) {
        if (it->second >= 86) OpenInfoPanel(Tr(L"情報"), 8, 0);
        Host_MenuAction(it->second, 0);
        return;
    }
    if (key.rfind(L"page:", 0) == 0) { Host_MenuAction(66, arg()); return; }
    if (key.rfind(L"slot:", 0) == 0) { Host_MenuAction(67, arg()); return; }
    if (key.rfind(L"capfmt:", 0) == 0) { Host_MenuAction(83, arg()); return; }
    if (key.rfind(L"cjk:", 0) == 0) { Host_MenuAction(84, arg()); return; }
    if (key.rfind(L"crtc:", 0) == 0 || key.rfind(L"dbgopt:", 0) == 0) {
        Host_LogSetEnabled(1);
        Status->Text = Tr(L"デバッグログ有効（ログ表示で確認）");
        return;
    }
    Status->Text = Tr(L"未実装");
}
