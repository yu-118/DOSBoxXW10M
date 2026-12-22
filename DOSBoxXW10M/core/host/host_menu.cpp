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
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License along
 *  with this program; if not, write to the Free Software Foundation, Inc.,
 *  51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
 */

/*
 * host_menu.cpp -- DOSBox-X UWP (Windows 10 Mobile) ホスト用メニュースタブ
 *
 * 上流 src/gui/menu.cpp（3670行）の置き換え。UWP には HMENU メニューバーが
 * 無いため描画・Win32 メニュー操作は一切行わず、コアが参照する
 * DOSBoxMenu / mainMenu / MENU_Block menu の状態保持だけを実装する。
 * include/menu.h は改変しない（宣言はすべてヘッダ通り）。
 * item の check/enable/hide/set_text 等は menu.h 内インライン実装が
 * そのまま状態を保持するので、ここでは非インラインのメンバだけを書く。
 *
 * 前提（M1-NOTES.md）:
 *  - config-uwp.h を config.h としてインクルードパス先頭に配置
 *  - WIN32 / __WIN32__ / C_SDL2=1 をプリプロセッサ定義
 *    （このため DOSBOXMENU_TYPE は DOSBOXMENU_HMENU になる）
 *  - vs/sdl2/include をインクルードパスに入れる（menu.h が SDL_video.h を読む）
 *  - このファイルは C++/CX ではなく素の C++ としてコンパイルする
 *    （CompileAsWinRT=false）
 *
 * 上流 menu.cpp からの意図的な相違点:
 *  1. get_item(name): 未登録名は E_Exit せず item_type_id で自動確保する。
 *     上流のメニュー構築（AllocCallback1/2 等の alloc_item 群）はホストでは
 *     実行されないため、コアの get_item 229回はほぼ全て未登録名への参照に
 *     なる。自動確保しないと最初の refresh で落ちる。
 *     名前ごとに同じ item を返す（name_map で保持）。
 *  2. alloc_item(type,name): 登録済み名は E_Exit せず既存 item を返す
 *     （type が違えば更新。ただし既存が実 type で新規が item_type_id の
 *     場合は上書きしない）。get_item で先に自動確保された名前への
 *     alloc_item と、再初期化時の再確保に備える。
 *  3. get_item(handle): 無効ハンドルは E_Exit せず永続ダミー item を返す
 *     （menu.h の item::hide() が親 item を引くため）。
 *     delete_item / deallocate も無効対象では何もしない。
 *  4. HMENU 操作（winMenuInit / winAppendMenu / refresh_item の実描画等）は
 *     no-op。winMenu は常に NULL。UWP で使えない Win32 メニューAPI
 *     （CreateMenu / SetMenu / DestroyMenu 等）は呼ばない。
 *  5. dispatchItemCommand: callback_func のみ呼ぶ。mapper_event の
 *     MAPPER_TriggerEventByName への転送は省略（マッパースタブ側の担当）。
 *  6. dump_log_debug / dump_log_displaylist: no-op
 *     （LOG_MSG = DEBUG_ShowMsg への依存を持ち込まないため）。
 *  7. allocate() で item の状態を全リセットする。上流はスロット再利用時に
 *     checked/enabled/callback 等が残るが、ホストでは残さない。
 *     clear_all_menu_items() は display_list もクリアする（上流はしない）。
 *     displaylist_clear() は in_use フラグも戻す（上流は戻さない）。
 *  8. DOSBoxMenu コンストラクタで master_list を master_list_limit 分
 *     reserve する。vector 再確保で item& / item*（MAPPER_AddHandler の
 *     ret_menuitem 等）が無効化されるのを防ぐため。
 *  9. SetVal: control が NULL の場合は何もしない（ホスト初期化順序対策）。
 *     keyboardlayout 変更時の MCB ガードは上流通り。LOG_MSG は省略。
 * 10. DOSBox_CheckOS: Windows 10 固定値（id=VER_PLATFORM_WIN32_NT,
 *     major=10, minor=0）を返す。GetVersionEx は UWP で使えないため。
 *     コアはこの値で CDROM_USE_IOCTL_DX 経路を選ぶ点に注意。
 * 11. DOSBox_Kor: 常に false（ロケール判定省略）。
 * 12. ToggleMenu: フルスクリーン／GFX_GetPreventFullscreen 判定を省略。
 *     表示可否はホスト側で判断すること。
 * 13. UnMount / Mount_* / BrowseFolder 等のドライブ操作系は no-op
 *     （実機能は未実装。特に UnMount はコアから13回呼ばれるため、
 *     MOUNT -u 相当は M1 では効かない）。
 * 14. GetHWND / GetSurfaceHWND: NULL を返す（コアの GetHWND 呼び出し12回が
 *     NULL 前提で安全かは未検証）。
 *
 * このファイルで定義するもの:
 *  - DOSBoxMenu / DOSBoxMenu::item / DOSBoxMenu::displaylist の全メンバ
 *    （HMENU / NSMENU / SDLDRAW 各分岐の宣言も含む）
 *  - DOSBoxMenu mainMenu、MENU_Block menu（include/menudef.h、
 *    上流では menu.cpp:102 で定義）、hdd_defsize / hdd_size
 *  - menu.h 宣言の自由関数のうち上流 menu.cpp / menu_callback.cpp 定義分:
 *    SetVal / MENU_SetBool / DOSBox_SetMenu（両オーバーロード）/
 *    DOSBox_NoMenu / DOSBox_RefreshMenu / ToggleMenu / Reflect_Menu /
 *    DOSBox_CheckOS / DOSBox_Kor / GetDefaultSize / SDL1_hax_SetMenu /
 *    GetHWND / GetSurfaceHWND / mem_conf / UnMount / BrowseFolder /
 *    Mount_Img / Mount_Img_Floppy / Mount_Img_HDD / MountDrive /
 *    MountDrive_2 / MENU_Check_Drive / MENU_swapstereo / GetSetSDLValue /
 *    change_output / res_input / res_init
 *
 * このファイルで定義しないもの（重複定義注意）:
 *  - GFX_SetTitle / GUI_Shortcut / DOSBox_SetSysMenu（host_stubs.cpp 定義）
 *  - MENU_get_mute / MENU_get_swapstereo（コア mixer.cpp 定義）
 */

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "dosbox.h"     /* config.h を先に読む（上流の慣習）。Bits / E_Exit / control 宣言 */
#include "control.h"    /* Config / Section / Section_prop（SetVal / MENU_SetBool 用） */

/* menu.h は HMENU / HWND を前提とするため、windows.h を先に読む。
 * menudef.h が __WIN32__ で windows.h / windowsx.h / resource.h を読む。 */
#if defined(WIN32) && !defined(WIN32_LEAN_AND_MEAN)
#define WIN32_LEAN_AND_MEAN     /* cross.h と同じ流儀 */
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "menudef.h"    /* MENU_Block / extern MENU_Block menu */

#include "menu.h"       /* DOSBoxMenu / extern DOSBoxMenu mainMenu */

/* ------------------------------------------------------------------ */
/* グローバル定義（上流 menu.cpp:86,102,104-105 相当）                  */
/* ------------------------------------------------------------------ */

const DOSBoxMenu::mapper_event_t DOSBoxMenu::unassigned_mapper_event; /* empty std::string */

/* this is THE menu */
DOSBoxMenu mainMenu;

MENU_Block menu;

#ifdef __WIN32__
unsigned int hdd_defsize = 16000;
char hdd_size[20] = "";
#endif

/* static constexpr メンバの実体定義。C++17 では暗黙 inline になるため不要だが、
 * VS2019 既定の C++14 では odr-use されると実体が要る。 */
#if (defined(_MSVC_LANG) && _MSVC_LANG < 201703L) || (!defined(_MSVC_LANG) && __cplusplus < 201703L)
constexpr DOSBoxMenu::item_handle_t DOSBoxMenu::unassigned_item_handle;
constexpr DOSBoxMenu::callback_t DOSBoxMenu::unassigned_callback;
constexpr unsigned int DOSBoxMenu::winMenuMinimumID;
constexpr size_t DOSBoxMenu::master_list_limit;
#if DOSBOXMENU_TYPE == DOSBOXMENU_NSMENU
constexpr unsigned int DOSBoxMenu::nsMenuMinimumID;
#endif
#if DOSBOXMENU_TYPE == DOSBOXMENU_SDLDRAW
constexpr size_t DOSBoxMenu::menuBarHeightBase;
constexpr size_t DOSBoxMenu::fontCharWidthBase;
constexpr size_t DOSBoxMenu::fontCharHeightBase;
constexpr size_t DOSBoxMenu::dropshadowX;
constexpr size_t DOSBoxMenu::dropshadowY;
#endif
#endif

/* ------------------------------------------------------------------ */
/* DOSBoxMenu::displaylist                                             */
/* ------------------------------------------------------------------ */

DOSBoxMenu::displaylist::displaylist() {
}

DOSBoxMenu::displaylist::~displaylist() {
}

#if DOSBOXMENU_TYPE == DOSBOXMENU_SDLDRAW
void DOSBoxMenu::displaylist::DrawDisplayList(DOSBoxMenu &menu,bool updateScreen) {
    (void)menu;         /* ホストは SDL 描画メニューを持たない */
    (void)updateScreen;
}

DOSBoxMenu::item_handle_t DOSBoxMenu::displaylist::itemFromPoint(DOSBoxMenu &menu,int x,int y) {
    (void)menu;
    (void)x;
    (void)y;
    return unassigned_item_handle;
}
#endif

/* ------------------------------------------------------------------ */
/* DOSBoxMenu::item                                                    */
/* ------------------------------------------------------------------ */

DOSBoxMenu::item::item() {
}

DOSBoxMenu::item::~item() {
}

DOSBoxMenu::item &DOSBoxMenu::item::allocate(const item_handle_t id,const enum item_type_t new_type,const std::string &new_name,DOSBoxMenu *_topMenu) {
    /* スロット再利用時に前任者の状態を引き継がないよう全リセットする */
    status = decltype(status)();
    status.allocated = 1;
    topMenu = _topMenu;
    name = new_name;
    text.clear();
    shortcut_text.clear();
    description.clear();
    accelerator = decltype(accelerator)();
    parent_id = unassigned_item_handle;
    type = new_type;
    master_id = id;
    callback_func = unassigned_callback;
    mapper_event = unassigned_mapper_event;
    display_list.disp_list.clear();
#if DOSBOXMENU_TYPE == DOSBOXMENU_SDLDRAW
    display_list.needLayout = false;
#endif
    user_defined = 0;
#if DOSBOXMENU_TYPE == DOSBOXMENU_HMENU
    winMenu = NULL;
    menuInParent = false;
#endif
#if DOSBOXMENU_TYPE == DOSBOXMENU_NSMENU
    nsMenuItem = NULL;
    nsMenu = NULL;
#endif
#if DOSBOXMENU_TYPE == DOSBOXMENU_SDLDRAW
    screenBox = {0,0,0,0};
    checkBox = {0,0,0,0};
    textBox = {0,0,0,0};
    shortBox = {0,0,0,0};
    popupBox = {0,0,0,0};
    boxInit = false;
    itemHover = false;
    needRedraw = false;
    itemHilight = false;
    itemVisible = false;
    itemHoverDrawn = false;
    itemHilightDrawn = false;
    borderTop = false;
#endif
    return *this;
}

void DOSBoxMenu::item::deallocate(void) {
    topMenu = NULL;
    master_id = unassigned_item_handle;
    parent_id = unassigned_item_handle;
    status = decltype(status)();
    status.changed = 1;
    shortcut_text.clear();
    description.clear();
    text.clear();
    name.clear();
    callback_func = unassigned_callback;
    mapper_event = unassigned_mapper_event;
    display_list.disp_list.clear();
#if DOSBOXMENU_TYPE == DOSBOXMENU_HMENU
    winMenu = NULL;             /* 実 HMENU は作っていないので DestroyMenu 不要 */
    menuInParent = false;
#endif
#if DOSBOXMENU_TYPE == DOSBOXMENU_NSMENU
    nsMenuItem = NULL;
    nsMenu = NULL;
#endif
}

void DOSBoxMenu::item::check_layout(void) {
#if DOSBOXMENU_TYPE == DOSBOXMENU_SDLDRAW
    if (display_list.needLayout && topMenu) layoutSubmenu(*topMenu,/*toplevel*/(parent_id == unassigned_item_handle));
#endif
}

void DOSBoxMenu::item::refresh_item(DOSBoxMenu &menu) {
    (void)menu;                 /* 描画先が無いので変更フラグを落とすだけ */
    status.changed_layout = false;
    status.changed = false;
}

#if DOSBOXMENU_TYPE == DOSBOXMENU_HMENU /* Windows menu handle */
std::string DOSBoxMenu::item::winConstructMenuText(void) {
    std::string r;

    /* copy text, converting '&' to '&&' for Windows.
     * TODO: Use accelerator to place '&' for underline */
    for (auto i=text.begin();i!=text.end();i++) {
        const char c = *i;

        if (c == '&') {
            r += "&&";
        }
        else {
            r += c;
        }
    }

    /* then the shortcut text */
    if (!shortcut_text.empty()) {
        r += "\t";

        for (auto i=shortcut_text.begin();i!=shortcut_text.end();i++) {
            const char c = *i;

            if (c == '&') {
                r += "&&";
            }
            else {
                r += c;
            }
        }
    }

    return r;
}

void DOSBoxMenu::item::winAppendMenu(HMENU handle,int where) {
    (void)handle;               /* UWP に HMENU は無い */
    (void)where;
}

bool DOSBoxMenu::item::winLocateItem(HMENU handle, UINT& item, BOOL& fByPosition) {
    (void)handle;
    item = 0;
    fByPosition = FALSE;
    return false;
}
#endif

#if DOSBOXMENU_TYPE == DOSBOXMENU_NSMENU /* Mac OS X menu handle */
void DOSBoxMenu::item::nsAppendMenu(void *nsMenu) {
    (void)nsMenu;
}
#endif

#if DOSBOXMENU_TYPE == DOSBOXMENU_SDLDRAW
void DOSBoxMenu::item::removeFocus(DOSBoxMenu &menu) {
    if (menu.menuUserAttentionAt == master_id) {
        menu.menuUserAttentionAt = unassigned_item_handle;
        setHilight(menu,false);
    }
}

void DOSBoxMenu::item::removeHover(DOSBoxMenu &menu) {
    if (menu.menuUserHoverAt == master_id) {
        menu.menuUserHoverAt = unassigned_item_handle;
        setHover(menu,false);
    }
}

void DOSBoxMenu::item::drawMenuItem(DOSBoxMenu &menu) {
    (void)menu;
}

void DOSBoxMenu::item::showItem(DOSBoxMenu &menu,bool show) {
    (void)menu;//UNUSED
    if (itemVisible != show) {
        itemVisible = show;
        needRedraw = true;
    }
}

DOSBoxMenu::item &DOSBoxMenu::item::setHover(DOSBoxMenu &menu,bool ho) {
    (void)menu;//UNUSED
    itemHover = ho;

    return *this;
}

DOSBoxMenu::item &DOSBoxMenu::item::setHilight(DOSBoxMenu &menu,bool hi) {
    (void)menu;//UNUSED
    itemHilight = hi;

    return *this;
}

void DOSBoxMenu::item::placeItem(DOSBoxMenu &menu,int x,int y,bool isTopLevel) {
    (void)menu;
    (void)x;
    (void)y;
    (void)isTopLevel;
}

void DOSBoxMenu::item::placeItemFinal(DOSBoxMenu &menu,int finalwidth,bool isTopLevel) {
    (void)menu;
    (void)finalwidth;
    (void)isTopLevel;
}

void DOSBoxMenu::item::layoutSubmenu(DOSBoxMenu &menu, bool isTopLevel) {
    (void)menu;
    (void)isTopLevel;
    display_list.needLayout = false;
}

void DOSBoxMenu::item::updateScreenFromPopup(DOSBoxMenu &menu) {
    (void)menu;
}

void DOSBoxMenu::item::updateScreenFromItem(DOSBoxMenu &menu) {
    (void)menu;
}

void DOSBoxMenu::item::drawBackground(DOSBoxMenu &menu) {
    (void)menu;
}
#endif

/* ------------------------------------------------------------------ */
/* DOSBoxMenu                                                          */
/* ------------------------------------------------------------------ */

DOSBoxMenu::DOSBoxMenu() {
    /* item& / item* の無効化防止（冒頭コメント相違点8） */
    master_list.reserve(master_list_limit);
}

DOSBoxMenu::~DOSBoxMenu() {
    unbuild();
    clear_all_menu_items();
}

bool DOSBoxMenu::item_exists(const std::string &name) {
    const auto i = name_map.find(name);

    if (i == name_map.end())
       return false;

    return item_exists(i->second);
}

bool DOSBoxMenu::item_exists(const item_handle_t i) {
    if (i == unassigned_item_handle)
        return false;
    else if (i >= master_list.size())
        return false;

    item &ret = master_list[(size_t)i];

    if (!ret.status.allocated || ret.master_id == unassigned_item_handle)
        return false;
    else if (ret.master_id != i)
        return false;

    return true;
}

DOSBoxMenu::item_handle_t DOSBoxMenu::get_item_id_by_name(const std::string &name) {
    const auto i = name_map.find(name);

    if (i == name_map.end())
        return unassigned_item_handle;

    return i->second;
}

DOSBoxMenu::item& DOSBoxMenu::get_item(const std::string &name) {
    const item_handle_t handle = get_item_id_by_name(name);

    if (handle == unassigned_item_handle || !item_exists(handle))
        /* 上流は E_Exit。ホストではメニュー構築が走らないため自動確保する
         * （冒頭コメント相違点1） */
        return alloc_item(item_type_id,name);

    return master_list[(size_t)handle];
}

DOSBoxMenu::item& DOSBoxMenu::get_item(const item_handle_t i) {
    if (item_exists(i))
        return master_list[(size_t)i];

    /* 上流は E_Exit。item::hide() の親参照等で落ちないようダミーを返す
     * （冒頭コメント相違点3） */
    static item dummy;
    return dummy;
}

DOSBoxMenu::item& DOSBoxMenu::alloc_item(const enum item_type_t type,const std::string &name) {
    if (type >= MAX_id)
        E_Exit("DOSBoxMenu::alloc_item() illegal menu type value");

    /* 上流は同名で E_Exit。ホストでは既存 item を返す（冒頭コメント相違点2） */
    const auto existing = name_map.find(name);
    if (existing != name_map.end() && item_exists(existing->second)) {
        item &ret = master_list[(size_t)existing->second];
        if (ret.type != type && type != item_type_id)
            ret.type = type;
        return ret;
    }

    while (master_list_alloc < master_list.size()) {
        if (!master_list[master_list_alloc].status.allocated) {
            name_map[name] = master_list_alloc;
            return master_list[master_list_alloc].allocate(master_list_alloc,type,name,this);
        }

        master_list_alloc++;
    }

    if (master_list_alloc >= master_list_limit)
        E_Exit("DOSBoxMenu::alloc_item() no slots are free");

    master_list.resize(master_list_alloc + 1);

    assert(master_list_alloc < master_list.size());

    name_map[name] = master_list_alloc;
    return master_list[master_list_alloc].allocate(master_list_alloc,type,name,this);
}

void DOSBoxMenu::delete_item(const item_handle_t i) {
    if (!item_exists(i))
        return;

    const auto it = name_map.find(master_list[(size_t)i].name);
    if (it != name_map.end() && it->second == i)
        name_map.erase(it);

    master_list[(size_t)i].deallocate();
    if (i < master_list_alloc)
        master_list_alloc = i;
}

const char *DOSBoxMenu::TypeToString(const enum item_type_t type) {
    switch (type) {
        case item_type_id:              return "Item";
        case submenu_type_id:           return "Submenu";
        case separator_type_id:         return "Separator";
        case vseparator_type_id:        return "VSeparator";
        default:                        break;
    }

    return "";
}

void DOSBoxMenu::dump_log_displaylist(DOSBoxMenu::displaylist &ls, unsigned int indent) {
    (void)ls;                   /* デバッグ出力のみ。LOG_MSG 依存を持ち込まない */
    (void)indent;
}

void DOSBoxMenu::dump_log_debug(void) {
}

std::vector<DOSBoxMenu::item> DOSBoxMenu::get_master_list(void) {
    return master_list;
}

void DOSBoxMenu::clear_all_menu_items(void) {
    for (auto &id : master_list) {
        if (id.is_allocated())
            id.deallocate();
    }
    master_list_alloc = 0;
    master_list.clear();
    name_map.clear();
    display_list.disp_list.clear();
#if DOSBOXMENU_TYPE == DOSBOXMENU_SDLDRAW
    display_list.needLayout = false;
#endif
}

void DOSBoxMenu::displaylist_append(const DOSBoxMenu::item_handle_t parent_id,const DOSBoxMenu::item_handle_t item_id) {
    displaylist &ls = (parent_id == DOSBoxMenu::unassigned_item_handle) ? display_list : get_item(parent_id).display_list;
    DOSBoxMenu::item &item = get_item(item_id);

    if (item.status.in_use)
        E_Exit("DOSBoxMenu::displaylist_append() item already in use");

    ls.disp_list.push_back(item_id);
    item.parent_id = parent_id;
    item.status.in_use = true;
#if DOSBOXMENU_TYPE == DOSBOXMENU_SDLDRAW
    ls.needLayout = true;
#endif
}

void DOSBoxMenu::displaylist_clear(const DOSBoxMenu::item_handle_t parent_id) {
    displaylist &ls = (parent_id == DOSBoxMenu::unassigned_item_handle) ? display_list : get_item(parent_id).display_list;

    for (auto &id : ls.disp_list) {
        if (id != DOSBoxMenu::unassigned_item_handle && item_exists(id)) {
            DOSBoxMenu::item &item = get_item(id);
            item.parent_id = DOSBoxMenu::unassigned_item_handle;
            item.status.in_use = false;
        }
        id = DOSBoxMenu::unassigned_item_handle;
    }

    ls.disp_list.clear();
#if DOSBOXMENU_TYPE == DOSBOXMENU_SDLDRAW
    ls.needLayout = true;
#endif
}

void DOSBoxMenu::check_layout(void) {
#if DOSBOXMENU_TYPE == DOSBOXMENU_SDLDRAW
    if (display_list.needLayout) layoutMenu();
#endif
}

void DOSBoxMenu::rebuild(void) {
    /* HMENU / NSMenu は作らない。状態は master_list に保持済み */
#if DOSBOXMENU_TYPE == DOSBOXMENU_SDLDRAW
    layoutMenu();
#endif
}

void DOSBoxMenu::unbuild(void) {
#if DOSBOXMENU_TYPE == DOSBOXMENU_HMENU
    winMenuDestroy();
#endif
#if DOSBOXMENU_TYPE == DOSBOXMENU_NSMENU
    nsMenuDestroy();
#endif
}

void DOSBoxMenu::dispatchItemCommand(item &item) {
    if (item.callback_func)
        item.callback_func(this,&item);

    /* mapper_event の転送（上流 MAPPER_TriggerEventByName）は省略。
     * 冒頭コメント相違点5 */
}

#if DOSBOXMENU_TYPE == DOSBOXMENU_HMENU /* Windows menu handle */
bool DOSBoxMenu::winMenuSubInit(DOSBoxMenu::item &item) {
    (void)item;                 /* CreatePopupMenu は UWP で使えない */
    return false;
}

bool DOSBoxMenu::winMenuInit(void) {
    return false;               /* CreateMenu は UWP で使えない。winMenu は NULL のまま */
}

void DOSBoxMenu::winMenuDestroy(void) {
    for (auto& id : master_list) {
        id.menuInParent = false;
        id.winMenu = NULL;      /* 実ハンドルは無いので DestroyMenu 不要 */
    }
    winMenu = NULL;
}

HMENU DOSBoxMenu::getWinMenu(void) const {
    return winMenu;
}

/* call this from WM_COMMAND */
bool DOSBoxMenu::mainMenuWM_COMMAND(unsigned int id) {
    if (id < winMenuMinimumID) return false;
    id -= winMenuMinimumID;

    if (id >= master_list.size()) return false;

    item &item = master_list[id];
    if (!item.status.allocated || item.master_id == unassigned_item_handle) return false;

    dispatchItemCommand(item);
    return true;
}
#endif

#if DOSBOXMENU_TYPE == DOSBOXMENU_NSMENU /* Mac OS X menu handle */
bool DOSBoxMenu::nsMenuSubInit(DOSBoxMenu::item &item) {
    (void)item;
    return false;
}

bool DOSBoxMenu::nsMenuInit(void) {
    return false;
}

void DOSBoxMenu::nsMenuDestroy(void) {
    nsMenu = NULL;
}

void* DOSBoxMenu::getNsMenu(void) const {
    return nsMenu;
}

bool DOSBoxMenu::mainMenuAction(unsigned int id) {
    if (id < nsMenuMinimumID) return false;
    id -= nsMenuMinimumID;

    if (id >= master_list.size()) return false;

    item &item = master_list[id];
    if (!item.status.allocated || item.master_id == unassigned_item_handle) return false;

    dispatchItemCommand(item);
    return true;
}
#endif

#if DOSBOXMENU_TYPE == DOSBOXMENU_SDLDRAW
void DOSBoxMenu::showMenu(bool show) {
    if (menuVisible != show) {
        menuVisible = show;
        needRedraw = true;
        removeFocus();
        updateRect();
    }
}

void DOSBoxMenu::setScale(size_t s) {
    if (s == 0) s = 1;
    if (s > 2) s = 2;

    if (fontCharScale != s) {
        fontCharScale = s;
        menuBarHeight = menuBarHeightBase * fontCharScale;
        fontCharWidth = fontCharWidthBase * fontCharScale;
        fontCharHeight = fontCharHeightBase * fontCharScale;
        updateRect();
        layoutMenu();
    }
}

void DOSBoxMenu::removeHover(void) {
    if (menuUserHoverAt != unassigned_item_handle) {
        if (item_exists(menuUserHoverAt))
            get_item(menuUserHoverAt).removeHover(*this);
        menuUserHoverAt = unassigned_item_handle;
        needRedraw = true;
    }
}

void DOSBoxMenu::removeFocus(void) {
    if (menuUserAttentionAt != unassigned_item_handle) {
        for (auto &id : master_list) {
            id.removeFocus(*this);
            id.showItem(*this,false);
        }
        menuUserAttentionAt = unassigned_item_handle;
        needRedraw = true;
    }
}

void DOSBoxMenu::updateRect(void) {
    menuBox.x = 0;
    menuBox.y = 0;
    menuBox.w = menuVisible ? (int)screenWidth : 0;
    menuBox.h = menuVisible ? (int)menuBarHeight : 0;
    layoutMenu();
}

void DOSBoxMenu::layoutMenu(void) {
    display_list.needLayout = false;
    needRedraw = true;
}
#endif

/* ------------------------------------------------------------------ */
/* 自由関数（上流 menu.cpp / menu_callback.cpp 定義分）                 */
/* ------------------------------------------------------------------ */

void SetVal(const std::string & secname, const std::string & preval, const std::string & val) {
    if (preval == "keyboardlayout" && !dos_kernel_disabled) {
        DOS_MCB mcb(dos.psp()-1);
        std::string name = mcb.GetFileName();
        if (!name.empty()) {
            /* 上流は LOG_MSG で通知して戻る（通知は省略） */
            return;
        }
    }
    Section* sec = (control != NULL) ? control->GetSection(secname) : NULL;
    if (sec) {
        std::string real_val = preval + "=" + val;
        sec->HandleInputline(real_val);
    }
}

int Reflect_Menu(void);         /* menu.h の宣言は __WIN32__ 分岐のみ */

void DOSBox_SetMenu(DOSBoxMenu &altMenu) {
    (void)altMenu;              /* HMENU をウィンドウに付けない */
}

void DOSBox_SetMenu(void) {
    if (!menu.gui) return;

    menu.toggle = true;
#if DOSBOXMENU_TYPE == DOSBOXMENU_SDLDRAW
    mainMenu.showMenu(true);
    mainMenu.setRedraw();
#endif
    mainMenu.get_item("mapper_togmenu").check(!menu.toggle).refresh_item(mainMenu);
    Reflect_Menu();
}

void DOSBox_NoMenu(void) {
    if (!menu.gui) return;

    menu.toggle = false;
#if DOSBOXMENU_TYPE == DOSBOXMENU_SDLDRAW
    mainMenu.showMenu(false);
    mainMenu.setRedraw();
#endif
    mainMenu.get_item("mapper_togmenu").check(!menu.toggle).refresh_item(mainMenu);
}

void ToggleMenu(bool pressed) {
    if (!menu.gui || !pressed) return;
    if (!menu.toggle)
        DOSBox_SetMenu();
    else
        DOSBox_NoMenu();
}

int Reflect_Menu(void) {
#if defined(WIN32) && !defined(HX_DOS)
    return 1;                   /* 上流 Win32 版と同じ。チェック状態は item 側に保持済み */
#else
    return 0;
#endif
}

void DOSBox_RefreshMenu(void) {
    if (!menu.gui) return;
    if (menu.toggle)
        DOSBox_SetMenu();
    else
        DOSBox_NoMenu();
}

void DOSBox_CheckOS(int &id, int &major, int &minor) {
#ifdef __WIN32__
    /* Windows 10 Mobile / UWP 前提の固定値（冒頭コメント相違点10） */
#ifdef VER_PLATFORM_WIN32_NT
    id = VER_PLATFORM_WIN32_NT;
#else
    id = 2;                     /* VER_PLATFORM_WIN32_NT */
#endif
    major = 10;
    minor = 0;
#else
    id = major = minor = 0;
#endif
}

#if defined(WIN32) && !defined(C_SDL2)
extern "C" void SDL1_hax_SetMenu(HMENU handle) {
    (void)handle;               /* 付けるウィンドウが無い */
}
#elif defined(WIN32) && DOSBOXMENU_TYPE == DOSBOXMENU_HMENU
void SDL1_hax_SetMenu(HMENU handle) {
    (void)handle;               /* 付けるウィンドウが無い */
}
#endif

#ifdef __WIN32__
bool DOSBox_Kor(void) {
    if (menu.compatible) return false;
    return false;               /* ロケール判定省略（冒頭コメント相違点11） */
}

void GetDefaultSize(void) {
    snprintf(hdd_size,sizeof(hdd_size),"512,32,32765,%u",hdd_defsize);
}

HWND GetHWND(void) {
    return NULL;                /* 冒頭コメント相違点14 */
}

HWND GetSurfaceHWND(void) {
    return NULL;
}

/* 以下はフロントエンド操作（ファイルダイアログ／メニューからのマウント等）。
 * M1 では no-op（冒頭コメント相違点13）。MENU_SetBool だけは設定変更を
 * 伴いコアが依存するため実働させる。 */
void mem_conf(std::string memtype, int option) {
    (void)memtype;
    (void)option;
}

void UnMount(int i_drive) {
    (void)i_drive;
}

void BrowseFolder(char drive, std::string drive_type) {
    (void)drive;
    (void)drive_type;
}

void Mount_Img(char drive, std::string realpath) {
    (void)drive;
    (void)realpath;
}

void Mount_Img_Floppy(char drive, std::string realpath) {
    (void)drive;
    (void)realpath;
}

void Mount_Img_HDD(char drive, std::string realpath) {
    (void)drive;
    (void)realpath;
}

void MountDrive(char drive, const char drive2[DOS_PATHLENGTH]) {
    (void)drive;
    (void)drive2;
}

void MountDrive_2(char drive, const char drive2[DOS_PATHLENGTH], std::string drive_type) {
    (void)drive;
    (void)drive2;
    (void)drive_type;
}

void MENU_Check_Drive(HMENU handle, int cdrom, int floppy, int local, int image, int automount, int umount, char drive) {
    (void)handle;
    (void)cdrom;
    (void)floppy;
    (void)local;
    (void)image;
    (void)automount;
    (void)umount;
    (void)drive;
}

bool MENU_SetBool(std::string secname, std::string value) {
    /* 上流 menu.cpp:2021 と同じく対象 bool プロパティを反転し、新状態を返す。
     * 上流は sec が NULL だと落ちるので、ここではガードする。 */
    if (control == NULL) return false;
    Section_prop *sec = static_cast<Section_prop *>(control->GetSection(secname));
    if (sec == NULL) return false;
    SetVal(secname, value, sec->Get_bool(value) ? "false" : "true");
    return sec->Get_bool(value);
}

/* MENU_swapstereo はコア側 src/hardware/mixer.cpp:1028 が定義するため
 * ここでは定義しない（二重定義回避）。 */

void* GetSetSDLValue(int isget, std::string& target, void* setval) {
    (void)isget;
    (void)target;
    (void)setval;
    return NULL;
}

void change_output(int output) {
    (void)output;
}

void res_input(bool type, const char * res) {
    (void)type;
    (void)res;
}

void res_init(void) {
}
#endif /* __WIN32__ */
