// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "host/ui/lvgl/home_layout.hpp"
#include "lvgl.h"

namespace micropixel::host {
struct HomeShellStyle final {
    int extent{home_layout::kExtent};
    const lv_font_t* font{};

    int Px(int units) const { return units * extent / home_layout::kExtent; }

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

    lv_obj_t* Label(lv_obj_t* parent, home_layout::Bounds bounds, const char* text, uint32_t color,
                    lv_text_align_t align = LV_TEXT_ALIGN_LEFT) const {
        auto* label = lv_label_create(parent);
        lv_obj_set_pos(label, Px(bounds.x), Px(bounds.y));
        lv_obj_set_width(label, Px(bounds.width));
        lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
        lv_obj_set_style_text_align(label, align, 0);
        if (font) lv_obj_set_style_text_font(label, font, 0);
        lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
        lv_label_set_text(label, text);
        return label;
    }

    lv_obj_t* Button(lv_obj_t* parent, home_layout::Bounds bounds, const char* text, lv_event_cb_t action,
                     void* context) const {
        auto* button = lv_button_create(parent);
        Panel(button, bounds, home_layout::kSurface, 20);
        lv_obj_set_style_bg_color(button, lv_color_hex(home_layout::kRaised), LV_STATE_PRESSED);
        auto* label = Label(button, {0, 0, bounds.width - 12, 0}, text, home_layout::kText, LV_TEXT_ALIGN_CENTER);
        lv_obj_center(label);
        lv_obj_add_event_cb(button, action, LV_EVENT_SHORT_CLICKED, context);
        return button;
    }
};
}  // namespace micropixel::host
