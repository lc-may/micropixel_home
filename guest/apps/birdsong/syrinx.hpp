// SPDX-License-Identifier: Apache-2.0
#ifndef BIRDSONG_SYRINX_HPP
#define BIRDSONG_SYRINX_HPP

#include <stdint.h>

#include <array>
#include <span>

namespace birdsong {

struct Syllable final {
    uint16_t start_ms;
    uint16_t duration_ms;
    uint16_t start_hz;
    uint16_t middle_hz;
    uint16_t end_hz;
    uint8_t level;
};

struct Call final {
    std::span<const Syllable> notes;
    float tremolo_hz;
    float tremolo_depth;
    float pitch_flutter;
    float tract_q;

    [[nodiscard]] constexpr uint32_t duration_ms() const { return notes.back().start_ms + notes.back().duration_ms; }
};

class Song final {
   public:
    static constexpr uint32_t kDurationMs = 60000U;

    void Compose(const Call& voice, uint32_t seed);
    [[nodiscard]] const Call& call() const { return call_; }

   private:
    std::array<Syllable, 512> notes_{};
    Call call_{};
};

class Syrinx final {
   public:
    void Start(const Call& call, uint32_t sample_rate);
    // Generates up to output.size() samples and returns their count, excluding the transport's drain silence.
    [[nodiscard]] uint32_t Render(std::span<int16_t> output);
    [[nodiscard]] uint32_t length_frames() const { return length_frames_; }

   private:
    void Retune(const Syllable& note, float elapsed_ms);
    [[nodiscard]] float Sample(float pressure);

    const Call* call_{};
    uint32_t sample_rate_{};
    uint32_t length_frames_{};
    uint32_t frame_{};
    uint32_t note_index_{};
    float milliseconds_per_frame_{};
    float displacement_{0.08F};
    float velocity_{};
    float integration_step_{};
    float filter_b_{};
    float filter_a1_{};
    float filter_a2_{};
    float filter_delay1_{};
    float filter_delay2_{};
    float modulation_{1.0F};
    float previous_noise_{};
    uint32_t noise_{0x8cce6063U};
};

}  // namespace birdsong

#endif
