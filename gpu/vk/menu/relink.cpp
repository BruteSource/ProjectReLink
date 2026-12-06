// (relink) The renderer's side of ReLink's own features. Their settings are game/mods/relink/mod.toml's (the item wheel,
// Cycle items, the Screenshot and Fullscreen keys, each stick's own dead zone, the upscalers' Sharpness), read from the
// settings snapshot where they are used. Here: the Screenshot key's tick (menu_tick) and its writer, the game side's item
// counts and Link's age for the item wheel (menu_option_set's first look), and the Travel pictures' side of the menu
// (vk_replay.cpp teleport_capture), none taken until that page is back.
#include "vk_internal.h"
#include "settings/options.h"
#include "vk_paths.h"
#include "vk_screenshot.h"
#include "oot_cheat_items.h"

#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

namespace mkwvk {

namespace {
// The keys ReLink's own keyboard actions can take, by index: mod.toml's screenshot_key and fullscreen_key choices keep these
// indexes, so the list must not change (None is its length)
const int kHotkeys[] = {VK_F1, VK_F2, VK_F3, VK_F4, VK_F5, VK_F6, VK_F7, VK_F8, VK_F9, VK_F10, VK_F11, VK_F12, VK_INSERT, VK_PAUSE,
                        VK_SCROLL};
constexpr int kHotkeyNone = (int)(sizeof kHotkeys / sizeof kHotkeys[0]);
std::atomic<bool> screenshot_want{false};
// the game side's inventory counts (oot_cheat_items.h's items, -1 until it reports) and Link's age
#define RELINK_ITEM_ONE(label, name, kind) +1
#define RELINK_NO_SECTION(name)
constexpr int kItems = 0 OOT_CHEAT_ITEMS(RELINK_NO_SECTION, RELINK_ITEM_ONE);
#undef RELINK_ITEM_ONE
#undef RELINK_NO_SECTION
std::atomic<int> item_counts[kItems];   // (the count + 1: 0, the zero they start at, is unknown)
std::atomic<int> link_age{-1};
} // namespace

int hotkey_vk(int index) { return index >= 0 && index < kHotkeyNone ? kHotkeys[index] : 0; }

/// The Screenshot key (menu_tick, once a present): the next present's picture is kept, menu open or not (the picture is the
/// game's; the menu is drawn over it afterwards)
void relink_menu_tick(bool focused) {
    const int key = hotkey_vk(settings_now().screenshot_key);
    if (key && host && host->take_key_press && host->take_key_press(key) && focused)
        screenshot_want.store(true, std::memory_order_relaxed);
}
bool menu_take_screenshot_request() { return screenshot_want.exchange(false, std::memory_order_relaxed); }
void menu_store_screenshot(std::vector<uint8_t>&& rgba, uint32_t w, uint32_t h) {
    // (a thread of its own: compressing and writing a 3840x2160 picture takes a few hundred ms, never the replay's)
    std::thread([px = std::move(rgba), w, h] {
        const std::string path = screenshot_path(game_folder_path() + "screenshots");
        const auto t0 = std::chrono::steady_clock::now();
        const bool saved = screenshot_write(path, px.data(), w, h);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        logf("menu: screenshot %ux%u %s%s (%.0f ms)", w, h, saved ? "written to " : "NOT written: ",
             path.empty() ? "no game folder" : path.c_str(), ms);
    }).detach();
}

bool relink_option_set(int id, int value) {
    if (id == OOT_CHEAT_AGE_ID) {
        link_age.store(value, std::memory_order_relaxed);
        return true;
    }
    if (id >= OOT_CHEAT_ITEM_BASE && id < OOT_CHEAT_ITEM_BASE + kItems) {
        item_counts[id - OOT_CHEAT_ITEM_BASE].store(value < 0 ? 0 : value + 1, std::memory_order_relaxed);
        return true;
    }
    return false;
}
int menu_item_count(int i) {
    return i >= 0 && i < kItems ? item_counts[i].load(std::memory_order_relaxed) - 1 : -1;
}
int menu_link_age() { return link_age.load(std::memory_order_relaxed); }

// The Travel page's pictures: none taken until that page is in this menu again (oot_teleport_capture.h)
int menu_take_capture_request() { return -1; }
void menu_store_capture(int, const uint8_t*, uint32_t, uint32_t) {}
bool menu_teleport_captures_on() { return false; }

} // namespace mkwvk
