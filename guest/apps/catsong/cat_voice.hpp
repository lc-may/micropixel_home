// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <array>
#include <cstdint>
#include <span>

#include "sdk/random.hpp"

namespace catsong {

enum class Voice { kMeow, kPurr };

inline constexpr uint32_t kMeowMs = 880U;
inline constexpr uint32_t kBreathMs = 1200U;

struct Expression final {
    float level;
    float mouth;
};

[[nodiscard]] Expression VoiceExpression(Voice voice, uint32_t elapsed_ms);

class CatVoice final {
   public:
    void Start(Voice voice, uint32_t sample_rate, uint32_t seed);
    void Render(std::span<int16_t> output);

   private:
    static constexpr size_t kSections = 15U;
    void UpdateControls();
    [[nodiscard]] float Scatter(float input);

    std::array<float, kSections> forward_{};
    std::array<float, kSections> backward_{};
    std::array<float, kSections - 1U> reflection_{};
    Voice voice_{Voice::kMeow};
    micropixel::XorShift32 noise_;
    uint32_t sample_rate_{};
    uint32_t passes_{};
    uint32_t frame_{};
    uint32_t breath_frame_{};
    uint32_t breath_frames_{};
    uint32_t control_left_{};
    float seconds_per_frame_{};
    float pitch_scale_{};
    float cycle_scale_{};
    float phase_{};
    float pitch_step_{};
    float level_{};
    float aspiration_{};
    float purr_filter_{};
    float purr_smoothing_{};
    float previous_output_{};
    float dc_{};
};

}  // namespace catsong
