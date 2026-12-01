// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <array>

#include "host/controller/app_manager.hpp"
#include "host/ui/lvgl/home_layout.hpp"
#include "lvgl.h"

namespace micropixel::host {
class HomeLauncher final {
   public:
    using Action = void (*)(void*, uint32_t);
    using Icon = void (*)(void*, lv_obj_t*, int, int, int, unsigned);

    void Create(lv_obj_t* page, int extent, const lv_font_t* font, Action action, Icon icon, void* context) {
        extent_ = extent;
        font_ = font;
        action_ = action;
        icon_ = icon;
        context_ = context;
        grid_ = lv_obj_create(page);
        Panel(grid_, home_layout::kCatalog, home_layout::kBg, 0);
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
        Panel(tile, home_layout::LauncherTile(count_++), home_layout::kSurface, 22);
        lv_obj_set_style_bg_color(tile, lv_color_hex(home_layout::kRaised), LV_STATE_PRESSED);
        lv_obj_set_user_data(tile, reinterpret_cast<void*>(static_cast<uintptr_t>(app)));
        lv_obj_add_event_cb(tile, OpenApp, LV_EVENT_SHORT_CLICKED, this);
        auto* badge = lv_obj_create(tile);
        Panel(badge, {48, 10, 54, 54}, home_layout::kRaised, 27);
        lv_obj_remove_flag(badge, LV_OBJ_FLAG_CLICKABLE);
        icon_(context_, tile, 58, 20, 34, icon);
        Label(tile, {5, 68, 140, 0}, title, home_layout::kText);
        states_[app] = Label(tile, {5, 94, 140, 0}, "点击打开", home_layout::kMuted);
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

    int Px(int units) const { return units * extent_ / home_layout::kExtent; }

    void Panel(lv_obj_t* object, home_layout::Bounds bounds, uint32_t color, int radius) const {
        lv_obj_set_pos(object, Px(bounds.x), Px(bounds.y));
        lv_obj_set_size(object, Px(bounds.width), Px(bounds.height));
        lv_obj_set_style_bg_color(object, lv_color_hex(color), 0);
        lv_obj_set_style_bg_opa(object, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(object, 0, 0);
        lv_obj_set_style_radius(object, Px(radius), 0);
        lv_obj_set_style_pad_all(object, 0, 0);
        lv_obj_set_style_shadow_width(object, 0, 0);
        lv_obj_remove_flag(object, LV_OBJ_FLAG_SCROLLABLE);
    }

    lv_obj_t* Label(lv_obj_t* parent, home_layout::Bounds bounds, const char* text, uint32_t color) const {
        auto* label = lv_label_create(parent);
        lv_obj_set_pos(label, Px(bounds.x), Px(bounds.y));
        lv_obj_set_width(label, Px(bounds.width));
        lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
        lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
        if (font_) lv_obj_set_style_text_font(label, font_, 0);
        lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
        lv_label_set_text(label, text);
        return label;
    }

    lv_obj_t* grid_{};
    std::array<lv_obj_t*, AppManager::kMaxApps> states_{};
    const lv_font_t* font_{};
    Action action_{};
    Icon icon_{};
    void* context_{};
    int extent_{};
    uint32_t count_{};
    uint64_t revision_{UINT64_MAX};
};
}  // namespace micropixel::host
