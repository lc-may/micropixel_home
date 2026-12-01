// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <algorithm>
#include <cstdio>

#include "abi/micropixel_abi.h"
#include "host/ui/lvgl/home_shell_style.hpp"

namespace micropixel::host {
class HomeOverlay final {
   public:
    using SetVolume = void (*)(void*, uint8_t);
    using OpenSettings = void (*)(void*);

    HomeOverlay() = default;
    HomeOverlay(const HomeOverlay&) = delete;
    HomeOverlay& operator=(const HomeOverlay&) = delete;
    ~HomeOverlay() {
        if (scrim_) lv_obj_delete(scrim_);
        if (bar_) lv_obj_delete(bar_);
    }

    void Create(lv_obj_t* parent, int width, int height, const lv_font_t* font, uint8_t volume, SetVolume set_volume,
                void* context, OpenSettings open_settings = nullptr) {
        style_ = {std::min(width, height), font};
        set_volume_ = set_volume;
        open_settings_ = open_settings;
        context_ = context;
        const int x = (width - style_.extent) / 2;
        const int y = (height - style_.extent) / 2;
        bar_ = style_.Button(parent, {24, 8, 568, 55}, "", Toggle, this);
        lv_obj_set_pos(bar_, x + style_.Px(24), y + style_.Px(8));
        style_.Label(bar_, {18, 14, 154, 0}, "MicroPixel", home_layout::kText);
        status_ = style_.Label(bar_, {177, 14, 157, 0}, "", home_layout::kMuted, LV_TEXT_ALIGN_RIGHT);
        clock_ = style_.Label(bar_, {342, 14, 72, 0}, "--:--", home_layout::kText, LV_TEXT_ALIGN_RIGHT);
        style_.Label(bar_, {426, 14, 126, 0}, "系统控制", home_layout::kAmber, LV_TEXT_ALIGN_CENTER);

        scrim_ = lv_obj_create(parent);
        style_.Panel(scrim_, {0, 0, 720, 720}, 0, 0);
        lv_obj_set_size(scrim_, width, height);
        lv_obj_set_style_bg_opa(scrim_, LV_OPA_60, 0);
        lv_obj_add_flag(scrim_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(scrim_, Toggle, LV_EVENT_SHORT_CLICKED, this);

        auto* panel = lv_obj_create(scrim_);
        style_.Panel(panel, {24, 72, 672, open_settings_ ? 296 : 214}, home_layout::kRaised, 28);
        lv_obj_set_pos(panel, x + style_.Px(24), y + style_.Px(72));
        lv_obj_add_flag(panel, LV_OBJ_FLAG_CLICKABLE);
        style_.Label(panel, {26, 28, 420, 0}, "系统控制", home_layout::kText);
        style_.Button(panel, {538, 14, 108, 61}, "关闭", Toggle, this);
        style_.Label(panel, {26, 108, 156, 0}, "系统音量", home_layout::kText);
        volume_value_ = style_.Label(panel, {534, 108, 108, 0}, "", home_layout::kAmber, LV_TEXT_ALIGN_RIGHT);
        auto* slider = lv_slider_create(panel);
        lv_obj_set_pos(slider, style_.Px(32), style_.Px(159));
        lv_obj_set_size(slider, style_.Px(608), style_.Px(12));
        lv_obj_set_ext_click_area(slider, style_.Px(24));
        lv_obj_set_style_bg_color(slider, lv_color_hex(home_layout::kSurface), LV_PART_MAIN);
        lv_obj_set_style_bg_color(slider, lv_color_hex(home_layout::kAmber), LV_PART_INDICATOR);
        lv_obj_set_style_bg_color(slider, lv_color_hex(home_layout::kText), LV_PART_KNOB);
        lv_slider_set_range(slider, 0, 100);
        lv_slider_set_value(slider, volume, LV_ANIM_OFF);
        lv_label_set_text_fmt(volume_value_, "%u%%", unsigned(volume));
        lv_obj_add_event_cb(slider, Volume, LV_EVENT_VALUE_CHANGED, this);
        if (open_settings_) settings_ = style_.Button(panel, {26, 207, 620, 64}, "网络和设备设置", Settings, this);
        lv_obj_add_flag(bar_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(scrim_, LV_OBJ_FLAG_HIDDEN);
    }

    void Update(bool show_bar, const micropixel_wall_time_t& wall, const char* status) {
        lv_obj_set_flag(bar_, LV_OBJ_FLAG_HIDDEN, !show_bar);
        if (show_bar && !Visible()) lv_obj_move_foreground(bar_);
        if (Visible()) lv_obj_move_foreground(scrim_);
        const int local = static_cast<int>(wall.utc / 60 % 1440) + wall.offset_minutes;
        const int minute = wall.valid ? (local % 1440 + 1440) % 1440 : -1;
        if (minute != minute_) {
            minute_ = minute;
            if (minute < 0)
                lv_label_set_text_static(clock_, "--:--");
            else
                lv_label_set_text_fmt(clock_, "%02d:%02d", minute / 60, minute % 60);
        }
        if (status != status_text_) {
            status_text_ = status;
            lv_label_set_text_static(status_, status);
        }
    }

    void SetSettingsAvailable(bool available) {
        if (settings_) lv_obj_set_state(settings_, LV_STATE_DISABLED, !available);
    }

    bool Visible() const { return scrim_ && !lv_obj_has_flag(scrim_, LV_OBJ_FLAG_HIDDEN); }
    void Show(bool show) {
        if (Visible() == show) return;
        lv_obj_set_flag(scrim_, LV_OBJ_FLAG_HIDDEN, !show);
        if (show) lv_obj_move_foreground(scrim_);
    }

   private:
    static void Toggle(lv_event_t* event) {
        auto& self = *static_cast<HomeOverlay*>(lv_event_get_user_data(event));
        self.Show(!self.Visible());
    }
    static void Volume(lv_event_t* event) {
        auto& self = *static_cast<HomeOverlay*>(lv_event_get_user_data(event));
        const auto volume = static_cast<uint8_t>(lv_slider_get_value(lv_event_get_target_obj(event)));
        lv_label_set_text_fmt(self.volume_value_, "%u%%", unsigned(volume));
        self.set_volume_(self.context_, volume);
    }
    static void Settings(lv_event_t* event) {
        auto& self = *static_cast<HomeOverlay*>(lv_event_get_user_data(event));
        self.Show(false);
        self.open_settings_(self.context_);
    }

    HomeShellStyle style_;
    lv_obj_t *bar_{}, *scrim_{}, *clock_{}, *status_{}, *volume_value_{}, *settings_{};
    SetVolume set_volume_{};
    OpenSettings open_settings_{};
    void* context_{};
    const char* status_text_{};
    int minute_{-2};
};
}  // namespace micropixel::host
