// (relink) ReLink's own rows of the Insert menu: the item wheel and Cycle items (host/oot_wheel.c, vk_wheel.cpp), the
// Screenshot and Fullscreen keys (vk_screenshot.cpp, host/display.c) and each stick's own dead zone (host/hos_stick.h). Their
// option numbers are relink_option_ids.h's block (110 on). Also the screenshot key's tick (menu_tick) and the Travel
// pictures' side of the menu (vk_replay.cpp teleport_capture).
#include "menu_module.h"
#include "vk_internal.h"
#include "vk_paths.h"
#include "vk_screenshot.h"

#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

namespace mkwvk {

namespace {
// The keys ReLink's own keyboard actions can take, by index: kept in the options file as these indexes, so the list must not
// change (None is its length)
const int kHotkeys[] = {VK_F1, VK_F2, VK_F3, VK_F4, VK_F5, VK_F6, VK_F7, VK_F8, VK_F9, VK_F10, VK_F11, VK_F12, VK_INSERT, VK_PAUSE,
                        VK_SCROLL};
constexpr int kHotkeyNone = (int)(sizeof kHotkeys / sizeof kHotkeys[0]);
std::string tx_hotkey(int v) {
    if (v < 0 || v >= kHotkeyNone) return "None";
    if (kHotkeys[v] == VK_INSERT) return "Insert";
    if (kHotkeys[v] == VK_PAUSE) return "Pause";
    if (kHotkeys[v] == VK_SCROLL) return "Scroll Lock";
    char b[8];
    snprintf(b, sizeof b, "F%d", kHotkeys[v] - VK_F1 + 1);
    return b;
}
const char* tx_cycle_items(int v) {
    static const char* t[] = {"Off", "Last used", "Basic", "+Bombs", "+Tools"};
    return t[(unsigned)v < 5 ? v : 0];
}
MODULE_HINTS(hn_item_wheel, 0, "R and L scroll the game's own item row.",
             "Hold R or L for the wheel; point with either stick, let go to equip.")
MODULE_HINTS(hn_cycle_items, 0, "R and L open the item row (or the wheel) only.",
             "A tap puts back the item ZR had before this one.", "A tap changes the arrows, the bottles and the spells.",
             "As Basic, and the bombs.", "As +Bombs, and the hookshot and the hammer.")
std::string tx_own_dead_zone(int v) { return v < 0 ? std::string("As Stick dead zone") : menu_text::percent(v); }
std::atomic<bool> screenshot_want{false};
} // namespace

int hotkey_vk(int index) { return index >= 0 && index < kHotkeyNone ? kHotkeys[index] : 0; }

/// (relink) The Screenshot key (menu_tick, once a present): the next present's picture is kept, menu open or not (the
/// picture is the game's; the menu is drawn over it afterwards)
void relink_menu_tick(bool focused) {
    const int key = hotkey_vk(opts.key_shot);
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

// (relink) The Travel page's pictures: none taken until that page is in this menu again (oot_teleport_capture.h)
int menu_take_capture_request() { return -1; }
void menu_store_capture(int, const uint8_t*, uint32_t, uint32_t) {}
bool menu_teleport_captures_on() { return false; }

MENU_MODULE(relink) {
    menu::tab("gameplay")
        .row({.key = "item_wheel",
              .label = "Item wheel",
              .help = "Hold R or L for a wheel of your items: point at one with either stick and let go to equip it.",
              .kind = menu::Kind::Toggle,
              .value = &opts.item_wheel,
              .lo = 0, .hi = 1,
              .preset_exempt = true,
              .hint = hn_item_wheel}, menu::before("bug_report").order(350))
        .row({.key = "cycle_items",
              .label = "Cycle items",
              .help = "Changes the item on ZR with a tap of R or L, within its group. Holding R or L still opens the row.",
              .value = &opts.cycle_items,
              .lo = 0, .hi = 4,
              .preset_exempt = true,
              .text = [](int v) { return std::string(tx_cycle_items(v)); },
              .hint = hn_cycle_items}, menu::before("bug_report").order(360))
        .row({.key = "screenshot_key",
              .label = "Screenshot key",
              .help = "Saves a picture of the game, without this menu, in the game folder's screenshots folder.",
              .value = &opts.key_shot,
              .lo = 0, .hi = kHotkeyNone,
              .preset_exempt = true,
              .text = tx_hotkey}, menu::before("bug_report").order(370))
        .row({.key = "fullscreen_key",
              .label = "Fullscreen key",
              .help = "Switches between the window and fullscreen. Alt+Enter does too.",
              .value = &opts.key_full,
              .lo = 0, .hi = kHotkeyNone,
              .preset_exempt = true,
              .text = tx_hotkey}, menu::before("bug_report").order(380));
    menu::tab("controls")
        .row({.key = "left_stick_dead_zone",
              .label = "Left stick dead zone",
              .help = "How far the left stick must move before Link walks, when it should differ from Stick dead zone. Raise it if "
                      "Link moves on his own (stick drift).",
              .value = &opts.deadzone_l,
              .lo = -1, .hi = 50,
              .preset_exempt = true,
              .stops_at_ends = true,
              .text = tx_own_dead_zone,
              .step_fn = [](int v, int dir) { return v < 0 ? (dir > 0 ? 0 : -1) : v == 0 && dir < 0 ? -1 : std::min(v + 2 * dir, 50); }},
             menu::before("@Controls").order(191))
        .row({.key = "right_stick_dead_zone",
              .label = "Right stick dead zone",
              .help = "How far the right stick must move before the camera turns, when it should differ from Stick dead zone. Raise "
                      "it if the camera drifts on its own.",
              .value = &opts.deadzone_r,
              .lo = -1, .hi = 50,
              .preset_exempt = true,
              .stops_at_ends = true,
              .text = tx_own_dead_zone,
              .step_fn = [](int v, int dir) { return v < 0 ? (dir > 0 ? 0 : -1) : v == 0 && dir < 0 ? -1 : std::min(v + 2 * dir, 50); }},
             menu::before("@Controls").order(192));
}

} // namespace mkwvk
