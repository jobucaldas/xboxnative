#pragma once
// SPDX-License-Identifier: GPL-3.0-or-later
// UWP-safe menu and system-menu state store (no OS HMENU or modal popup loop)
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace u32c_menu {

constexpr std::uint32_t mf_bycommand = 0x00000000u;
constexpr std::uint32_t mf_byposition = 0x00000400u;
constexpr std::uint32_t mf_enabled = 0x00000000u;
constexpr std::uint32_t mf_grayed = 0x00000001u;
constexpr std::uint32_t mf_disabled = 0x00000002u;
constexpr std::uint32_t mf_checked = 0x00000008u;
constexpr std::uint32_t mf_popup = 0x00000010u;
constexpr std::uint32_t mf_separator = 0x00000800u;
constexpr std::uint32_t mf_default = 0x00001000u;
constexpr std::uint32_t mf_bitmap = 0x00000004u;
constexpr std::uint32_t mf_ownerdraw = 0x00000100u;
constexpr std::uint32_t mfs_grayed = 0x00000003u;
constexpr std::uint32_t mfs_default = 0x00001000u;

constexpr std::uint32_t miim_state = 0x00000001u;
constexpr std::uint32_t miim_id = 0x00000002u;
constexpr std::uint32_t miim_submenu = 0x00000004u;
constexpr std::uint32_t miim_checkmarks = 0x00000008u;
constexpr std::uint32_t miim_type = 0x00000010u;
constexpr std::uint32_t miim_data = 0x00000020u;
constexpr std::uint32_t miim_string = 0x00000040u;
constexpr std::uint32_t miim_bitmap = 0x00000080u;
constexpr std::uint32_t miim_ftype = 0x00000100u;

constexpr std::uint32_t sc_size = 0xF000u;
constexpr std::uint32_t sc_move = 0xF010u;
constexpr std::uint32_t sc_minimize = 0xF020u;
constexpr std::uint32_t sc_maximize = 0xF030u;
constexpr std::uint32_t sc_close = 0xF060u;
constexpr std::uint32_t sc_restore = 0xF120u;

constexpr std::uint32_t err_invalid_parameter = 87u;
constexpr std::uint32_t err_not_enough_memory = 8u;
constexpr std::uint32_t err_invalid_menu_handle = 1401u;
constexpr std::uint32_t err_menu_item_not_found = 1456u;

struct MenuItemInfoW {
    std::uint32_t cbSize;
    std::uint32_t fMask;
    std::uint32_t fType;
    std::uint32_t fState;
    std::uint32_t wID;
    std::uintptr_t hSubMenu;
    std::uintptr_t hbmpChecked;
    std::uintptr_t hbmpUnchecked;
    std::uintptr_t dwItemData;
    std::uintptr_t dwTypeData;
    std::uint32_t cch;
    std::uintptr_t hbmpItem;
};

static_assert(sizeof(MenuItemInfoW) == 80, "Win64 MENUITEMINFOW layout");

struct Item {
    std::uint32_t id = 0;
    std::uint32_t type = 0;
    std::uint32_t state = 0;
    std::uintptr_t subMenu = 0;
    std::uintptr_t checkedBmp = 0;
    std::uintptr_t uncheckedBmp = 0;
    std::uintptr_t itemBmp = 0;
    std::uintptr_t itemData = 0;
    std::u16string text;
};

struct State {
    static constexpr std::size_t max_menus = 4096;
    std::map<std::uintptr_t, std::vector<Item>> menus;
    std::map<std::uintptr_t, std::uintptr_t> systemMenus;
    std::uintptr_t nextHandle = 0x10001u;

    bool is_menu(std::uintptr_t handle) const {
        return handle && menus.count(handle) != 0;
    }

    std::uintptr_t create_popup(std::uint32_t& err) {
        if (menus.size() >= max_menus) {
            err = err_not_enough_memory;
            return 0;
        }
        while (!nextHandle || menus.count(nextHandle)) ++nextHandle;
        const std::uintptr_t handle = nextHandle++;
        menus.emplace(handle, std::vector<Item>{});
        return handle;
    }

    std::uintptr_t get_system_menu(std::uintptr_t windowKey, bool hasSysMenu, bool isChild, bool revert, std::uint32_t& err) {
        if (!hasSysMenu || isChild) {
            if (revert) {
                auto it = systemMenus.find(windowKey);
                if (it != systemMenus.end()) {
                    const std::uintptr_t h = it->second;
                    systemMenus.erase(it);
                    std::uint32_t ignored = 0;
                    destroy_menu(h, ignored);
                }
            }
            return 0;
        }
        auto existing = systemMenus.find(windowKey);
        if (revert) {
            if (existing != systemMenus.end()) {
                const std::uintptr_t h = existing->second;
                systemMenus.erase(existing);
                std::uint32_t ignored = 0;
                destroy_menu(h, ignored);
            }
            return 0;
        }
        if (existing != systemMenus.end() && is_menu(existing->second)) return existing->second;
        const std::uintptr_t h = create_popup(err);
        if (!h) return 0;
        std::vector<Item>& items = menus[h];
        auto add = [&](std::uint32_t id, const char16_t* text, std::uint32_t state = 0) {
            Item item{};
            item.id = id;
            item.state = state;
            item.text = text;
            items.push_back(std::move(item));
        };
        add(sc_restore, u"Restore");
        add(sc_move, u"Move");
        add(sc_size, u"Size");
        add(sc_minimize, u"Minimize");
        add(sc_maximize, u"Maximize");
        Item sep{};
        sep.type = mf_separator;
        sep.state = mfs_grayed;
        items.push_back(std::move(sep));
        add(sc_close, u"Close", mfs_default);
        systemMenus[windowKey] = h;
        return h;
    }

    void on_destroy_window(std::uintptr_t windowKey) {
        auto it = systemMenus.find(windowKey);
        if (it == systemMenus.end()) return;
        const std::uintptr_t h = it->second;
        systemMenus.erase(it);
        std::uint32_t ignored = 0;
        destroy_menu(h, ignored);
    }

    bool destroy_menu(std::uintptr_t handle, std::uint32_t& err) {
        if (!is_menu(handle)) {
            err = err_invalid_menu_handle;
            return false;
        }
        std::set<std::uintptr_t> visited;
        destroy_recursive(handle, visited);
        return true;
    }

    bool find_item(std::uintptr_t handle, std::uint32_t itemOrPos, bool byPosition,
                   std::uintptr_t& owner, std::size_t& index) const {
        auto it = menus.find(handle);
        if (it == menus.end()) return false;
        if (byPosition) {
            if (itemOrPos >= it->second.size()) return false;
            owner = handle;
            index = itemOrPos;
            return true;
        }
        std::set<std::uintptr_t> visited;
        return find_by_command(handle, itemOrPos, owner, index, visited);
    }

    bool insert_menu(std::uintptr_t handle, std::uint32_t position, std::uint32_t flags,
                     std::uintptr_t newId, const std::u16string& text, std::uint32_t& err) {
        if (!is_menu(handle)) {
            err = err_invalid_menu_handle;
            return false;
        }
        if ((flags & mf_popup) && !is_menu(newId)) {
            err = err_invalid_menu_handle;
            return false;
        }
        std::uintptr_t targetMenu = handle;
        std::size_t insertAt = 0;
        const bool byPos = (flags & mf_byposition) != 0;
        if (byPos) {
            const auto& items = menus[handle];
            insertAt = (std::min)(std::size_t(position), items.size());
        } else {
            if (!find_item(handle, position, false, targetMenu, insertAt)) {
                err = err_menu_item_not_found;
                return false;
            }
        }
        Item item{};
        if (flags & mf_separator) {
            item.type = mf_separator;
            item.state = mfs_grayed;
        } else {
            item.type = flags & (mf_bitmap | mf_ownerdraw | 0x00000260u | 0x00004000u);
            item.state = flags & (mf_grayed | mf_disabled | mf_checked | mf_default);
            if (flags & mf_popup) {
                item.subMenu = newId;
                item.id = static_cast<std::uint32_t>(newId);
            } else {
                item.id = static_cast<std::uint32_t>(newId);
            }
            if (!(flags & (mf_bitmap | mf_ownerdraw))) item.text = text;
        }
        auto& targetItems = menus[targetMenu];
        targetItems.insert(targetItems.begin() + std::ptrdiff_t(insertAt), std::move(item));
        return true;
    }

    bool delete_menu(std::uintptr_t handle, std::uint32_t itemOrPos, std::uint32_t flags, std::uint32_t& err) {
        if (!is_menu(handle)) {
            err = err_invalid_menu_handle;
            return false;
        }
        std::uintptr_t owner = 0;
        std::size_t index = 0;
        if (!find_item(handle, itemOrPos, (flags & mf_byposition) != 0, owner, index)) {
            err = err_menu_item_not_found;
            return false;
        }
        auto& items = menus[owner];
        const std::uintptr_t sub = items[index].subMenu;
        items.erase(items.begin() + std::ptrdiff_t(index));
        if (sub && is_menu(sub)) {
            std::uint32_t ignored = 0;
            destroy_menu(sub, ignored);
        }
        return true;
    }

    std::uint32_t check_menu_item(std::uintptr_t handle, std::uint32_t itemOrPos, std::uint32_t flags, std::uint32_t& err) {
        if (!is_menu(handle)) {
            err = err_invalid_menu_handle;
            return std::uint32_t(-1);
        }
        std::uintptr_t owner = 0;
        std::size_t index = 0;
        if (!find_item(handle, itemOrPos, (flags & mf_byposition) != 0, owner, index)) {
            err = err_menu_item_not_found;
            return std::uint32_t(-1);
        }
        Item& item = menus[owner][index];
        const std::uint32_t prev = item.state & mf_checked;
        if (flags & mf_checked) item.state |= mf_checked;
        else item.state &= ~mf_checked;
        return prev;
    }

    std::uint32_t enable_menu_item(std::uintptr_t handle, std::uint32_t itemOrPos, std::uint32_t flags, std::uint32_t& err) {
        if (!is_menu(handle)) {
            err = err_invalid_menu_handle;
            return std::uint32_t(-1);
        }
        std::uintptr_t owner = 0;
        std::size_t index = 0;
        if (!find_item(handle, itemOrPos, (flags & mf_byposition) != 0, owner, index)) {
            err = err_menu_item_not_found;
            return std::uint32_t(-1);
        }
        Item& item = menus[owner][index];
        const std::uint32_t prev = item.state & mfs_grayed;
        item.state = (item.state & ~mfs_grayed) | (flags & mfs_grayed);
        return prev;
    }

    template <class WriteText>
    bool get_menu_item_info(std::uintptr_t handle, std::uint32_t itemOrPos, bool byPosition,
                            MenuItemInfoW* info, std::uint32_t& err, WriteText writeText) const {
        if (!is_menu(handle)) {
            err = err_invalid_menu_handle;
            return false;
        }
        if (!info || (info->cbSize != 80u && info->cbSize != 72u)) {
            err = err_invalid_parameter;
            return false;
        }
        std::uintptr_t owner = 0;
        std::size_t index = 0;
        if (!find_item(handle, itemOrPos, byPosition, owner, index)) {
            err = err_menu_item_not_found;
            return false;
        }
        const Item& item = menus.at(owner)[index];
        const std::uint32_t mask = info->fMask;
        if (mask & miim_ftype) info->fType = item.type;
        if (mask & miim_state) info->fState = item.state;
        if (mask & miim_id) info->wID = item.id;
        if (mask & miim_submenu) info->hSubMenu = item.subMenu;
        if (mask & miim_checkmarks) {
            info->hbmpChecked = item.checkedBmp;
            info->hbmpUnchecked = item.uncheckedBmp;
        }
        if (mask & miim_data) info->dwItemData = item.itemData;
        if ((mask & miim_bitmap) && info->cbSize == 80u) info->hbmpItem = item.itemBmp;
        if (mask & miim_type) {
            info->fType = item.type;
            if (item.type & (mf_separator | mf_bitmap | mf_ownerdraw)) {
                if (item.type & mf_bitmap) info->dwTypeData = item.itemBmp;
                else info->dwTypeData = 0;
                info->cch = 0;
            }
        }
        if (!(item.type & (mf_separator | mf_bitmap | mf_ownerdraw)) &&
            ((mask & miim_string) || (mask & miim_type))) {
            if (!info->dwTypeData || !info->cch) {
                info->cch = static_cast<std::uint32_t>(item.text.size());
            } else {
                info->cch = writeText(info->dwTypeData, info->cch, item.text);
            }
        } else if ((mask & miim_string) && !(mask & miim_type)) {
            if (info->dwTypeData && info->cch) writeText(info->dwTypeData, info->cch, std::u16string());
            info->cch = 0;
        }
        return true;
    }

    template <class ReadText>
    bool set_menu_item_info(std::uintptr_t handle, std::uint32_t itemOrPos, bool byPosition,
                            const MenuItemInfoW* info, std::uint32_t& err, ReadText readText) {
        if (!is_menu(handle)) {
            err = err_invalid_menu_handle;
            return false;
        }
        if (!info || (info->cbSize != 80u && info->cbSize != 72u)) {
            err = err_invalid_parameter;
            return false;
        }
        std::uintptr_t owner = 0;
        std::size_t index = 0;
        if (!find_item(handle, itemOrPos, byPosition, owner, index)) {
            err = err_menu_item_not_found;
            return false;
        }
        Item& item = menus[owner][index];
        const std::uint32_t mask = info->fMask;
        if (mask & miim_ftype) item.type = info->fType;
        if (mask & miim_state) item.state = info->fState;
        if (mask & miim_id) item.id = info->wID;
        if (mask & miim_submenu) item.subMenu = info->hSubMenu;
        if (mask & miim_checkmarks) {
            item.checkedBmp = info->hbmpChecked;
            item.uncheckedBmp = info->hbmpUnchecked;
        }
        if (mask & miim_data) item.itemData = info->dwItemData;
        if ((mask & miim_bitmap) && info->cbSize == 80u) item.itemBmp = info->hbmpItem;
        if (mask & miim_type) {
            item.type = info->fType;
            if (item.type & mf_bitmap) item.itemBmp = info->dwTypeData;
            else if (item.type & (mf_separator | mf_ownerdraw)) item.text.clear();
            else item.text = readText(info->dwTypeData);
        }
        if (mask & miim_string) item.text = readText(info->dwTypeData);
        return true;
    }

private:
    bool find_by_command(std::uintptr_t handle, std::uint32_t id,
                         std::uintptr_t& owner, std::size_t& index,
                         std::set<std::uintptr_t>& visited) const {
        if (!visited.insert(handle).second) return false;
        auto it = menus.find(handle);
        if (it == menus.end()) return false;
        const auto& items = it->second;
        for (std::size_t i = 0; i < items.size(); ++i) {
            const Item& item = items[i];
            if (item.subMenu) {
                if (item.id == id || item.subMenu == id) {
                    owner = handle;
                    index = i;
                    return true;
                }
                if (find_by_command(item.subMenu, id, owner, index, visited)) return true;
            } else if (item.id == id && (!(item.type & mf_separator) || id)) {
                owner = handle;
                index = i;
                return true;
            }
        }
        return false;
    }

    void destroy_recursive(std::uintptr_t handle, std::set<std::uintptr_t>& visited) {
        if (!visited.insert(handle).second) return;
        for (auto sit = systemMenus.begin(); sit != systemMenus.end();) {
            if (sit->second == handle) sit = systemMenus.erase(sit);
            else ++sit;
        }
        auto it = menus.find(handle);
        if (it == menus.end()) return;
        std::vector<std::uintptr_t> subs;
        for (const auto& item : it->second) {
            if (item.subMenu) subs.push_back(item.subMenu);
        }
        menus.erase(it);
        for (std::uintptr_t sub : subs) destroy_recursive(sub, visited);
    }
};

} // namespace u32c_menu
