// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <array>

#include "host/controller/app_manager.hpp"
#include "host/ui/lvgl/home_shell_style.hpp"

namespace micropixel::host {
class HomeLauncher final {
   public:
    using Action = void (*)(void*, uint32_t);
    using Icon = void (*)(void*, lv_obj_t*, int, int, int, unsigned);

    void Create(lv_obj_t* page, int extent, const lv_font_t* font, Action action, Icon icon, void* context) {
        style_ = {extent, font};
        action_ = action;
        icon_ = icon;
        context_ = context;
        grid_ = lv_obj_create(page);
        style_.Panel(grid_, home_layout::kLauncherGrid, home_layout::kBg, 0);
        lv_obj_add_flag(grid_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_scroll_dir(grid_, LV_DIR_VER);
    }

    void Forget() {
        grid_ = nullptr;
        states_.fill(nullptr);
        count_ = 0;
        revision_ = UINT64_MAX;
    }

    void Clear() {
        lv_obj_clean(grid_);
        states_.fill(nullptr);
        count_ = 0;
        revision_ = UINT64_MAX;
    }

    void Add(uint32_t app, const char* title, unsigned icon) {
        if (app >= states_.size() || states_[app]) return;
        revision_ = UINT64_MAX;
        auto* tile = lv_button_create(grid_);
        style_.Panel(tile, home_layout::LauncherTile(count_++), home_layout::kSurface, 22);
        lv_obj_set_style_bg_color(tile, lv_color_hex(home_layout::kRaised), LV_STATE_PRESSED);
        lv_obj_set_user_data(tile, reinterpret_cast<void*>(static_cast<uintptr_t>(app)));
        lv_obj_add_event_cb(tile, OpenApp, LV_EVENT_SHORT_CLICKED, this);
        auto* badge = lv_obj_create(tile);
        style_.Panel(badge, {48, 8, 54, 54}, home_layout::kRaised, 27);
        lv_obj_remove_flag(badge, LV_OBJ_FLAG_CLICKABLE);
        icon_(context_, tile, 58, 18, 34, icon);
        auto* name = style_.Label(tile, {5, 63, 140, 0}, title, home_layout::kText, LV_TEXT_ALIGN_CENTER);
        lv_obj_set_height(name, lv_font_get_line_height(lv_obj_get_style_text_font(name, LV_PART_MAIN)));
        states_[app] = style_.Label(tile, {5, 92, 140, 0}, "点击打开", home_layout::kMuted, LV_TEXT_ALIGN_CENTER);
    }

    void Update(const ManagerSnapshot& snapshot) {
        if (revision_ == snapshot.revision) return;
        revision_ = snapshot.revision;
        for (uint32_t app = 0; app < snapshot.count && app < states_.size(); ++app) {
            if (!states_[app]) continue;
            const auto state = snapshot.apps[app].state;
            const bool active = state == AppState::kRunning || state == AppState::kSuspended;
            const char* text = state == AppState::kStarting   ? "正在打开"
                               : state == AppState::kStopping ? "正在关闭"
                               : active ? (snapshot.foreground == static_cast<int32_t>(app) ? "运行中" : "返回应用")
                                        : "点击打开";
            lv_label_set_text_static(states_[app], text);
        }
    }

    uint32_t Count() const { return count_; }
    int32_t ScrollY() const { return lv_obj_get_scroll_y(grid_); }
    void ScrollTo(int32_t y) {
        lv_obj_update_layout(grid_);
        lv_obj_scroll_to_y(grid_, y, LV_ANIM_OFF);
    }

   private:
    static void OpenApp(lv_event_t* event) {
        auto& launcher = *static_cast<HomeLauncher*>(lv_event_get_user_data(event));
        const auto app = reinterpret_cast<uintptr_t>(lv_obj_get_user_data(lv_event_get_target_obj(event)));
        launcher.action_(launcher.context_, static_cast<uint32_t>(app));
    }

    HomeShellStyle style_;
    lv_obj_t* grid_{};
    std::array<lv_obj_t*, AppManager::kMaxApps> states_{};
    Action action_{};
    Icon icon_{};
    void* context_{};
    uint32_t count_{};
    uint64_t revision_{UINT64_MAX};
};
}  // namespace micropixel::host
