// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <algorithm>
#include <cstdint>

namespace micropixel::host {
// A reserved edge contact belongs to the Host until release, including cancellation.
class HomeGesture final {
   public:
    enum class Action : uint8_t { kNone, kControls, kHome };

    bool Begin(int x, int y, int width, int height, bool allow_home) {
        const int extent = std::min(width, height);
        start_x_ = x;
        start_y_ = y;
        threshold_ = std::max(16, extent / 12);
        action_ = y < std::max(10, extent / 30) ? Action::kControls : Action::kNone;
        if (allow_home && y >= height - std::max(12, extent / 22) && x >= width / 3 && x < width - width / 3)
            action_ = Action::kHome;
        reserved_ = action_ != Action::kNone;
        return reserved_;
    }

    Action Move(int x, int y) {
        if (action_ == Action::kNone) return Action::kNone;
        const int delta = action_ == Action::kControls ? y - start_y_ : start_y_ - y;
        const int lateral = std::max(x - start_x_, start_x_ - x);
        if (delta >= threshold_ && delta >= lateral) {
            const auto action = action_;
            action_ = Action::kNone;
            return action;
        }
        if (delta < -threshold_ / 2 || lateral > threshold_) action_ = Action::kNone;
        return Action::kNone;
    }

    bool Reserved() const { return reserved_; }
    void End() {
        action_ = Action::kNone;
        reserved_ = false;
    }

   private:
    Action action_{};
    int start_x_{}, start_y_{}, threshold_{};
    bool reserved_{};
};
}  // namespace micropixel::host
