// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <algorithm>

#include "host/controller/app_manager.hpp"
#include "host/ui/lvgl/home_shell_style.hpp"

namespace micropixel::host {
class HomeLaunchFeedback final {
   public:
    HomeLaunchFeedback() = default;
    HomeLaunchFeedback(const HomeLaunchFeedback&) = delete;
    HomeLaunchFeedback& operator=(const HomeLaunchFeedback&) = delete;
    ~HomeLaunchFeedback() {
        if (root_) lv_obj_delete(root_);
    }

    void Create(lv_obj_t* parent, int width, int height, const lv_font_t* font) {
        HomeShellStyle style{std::min(width, height), font};
        root_ = lv_obj_create(parent);
        style.Panel(root_, {0, 0, 720, 720}, 0, 0);
        lv_obj_set_size(root_, width, height);
        lv_obj_set_style_bg_opa(root_, LV_OPA_60, 0);
        lv_obj_set_flag(root_, LV_OBJ_FLAG_CLICKABLE, true);
        card_ = lv_obj_create(root_);
        style.Panel(card_, {0, 0, 516, 228}, home_layout::kRaised, 28);
        lv_obj_center(card_);
        lv_obj_set_flag(card_, LV_OBJ_FLAG_CLICKABLE, true);
        title_ = style.Label(card_, {24, 30, 468, 0}, "", home_layout::kText, LV_TEXT_ALIGN_CENTER);
        detail_ = style.Label(card_, {24, 83, 468, 0}, "", home_layout::kMuted, LV_TEXT_ALIGN_CENTER);
        button_ = style.Button(card_, {141, 132, 234, 68}, "", Dismiss, this);
        lv_obj_set_flag(root_, LV_OBJ_FLAG_HIDDEN, true);
    }

    void Start(int app, const char* title) {
        if (!root_) return;
        app_ = app;
        pending_ = true;
        cancelled_ = false;
        lv_label_set_text(title_, title);
        lv_label_set_text_static(detail_, "正在打开应用…");
        SetButton("返回");
        lv_obj_set_flag(root_, LV_OBJ_FLAG_HIDDEN, false);
        Raise();
        lv_obj_fade_in(card_, 150, 0);
    }

    void Update(const ManagerSnapshot& snapshot, bool queued = false) {
        if (!pending_ || !Visible()) return;
        if (snapshot.foreground == app_) {
            Clear();
            return;
        }
        if (queued || snapshot.pending == app_) return;
        const auto& app = snapshot.apps[app_];
        if (app.last_result != ManagerResult::kAccepted || app.result != 0)
            Fail(app.last_result == ManagerResult::kNoCapacity ? "应用槽已满" : "应用启动失败，请重试");
        else
            Clear();
    }

    void Fail(const char* text) {
        if (!root_) return;
        pending_ = false;
        lv_label_set_text_static(detail_, text);
        SetButton("关闭");
    }

    bool Visible() const { return root_ && !lv_obj_has_flag(root_, LV_OBJ_FLAG_HIDDEN); }
    bool Pending() const { return pending_; }
    bool TakeCancel() {
        const bool cancelled = cancelled_;
        cancelled_ = false;
        return cancelled;
    }

    void Raise() const {
        if (Visible()) lv_obj_move_foreground(root_);
    }

    void Clear() {
        pending_ = cancelled_ = false;
        if (root_) lv_obj_set_flag(root_, LV_OBJ_FLAG_HIDDEN, true);
    }

   private:
    static void Dismiss(lv_event_t* event) {
        auto& self = *static_cast<HomeLaunchFeedback*>(lv_event_get_user_data(event));
        const bool pending = self.Pending();
        self.Clear();
        self.cancelled_ = pending;
    }

    void SetButton(const char* text) { lv_label_set_text_static(lv_obj_get_child(button_, 0), text); }

    lv_obj_t *root_{}, *card_{}, *title_{}, *detail_{}, *button_{};
    int app_{-1};
    bool pending_{}, cancelled_{};
};
}  // namespace micropixel::host
