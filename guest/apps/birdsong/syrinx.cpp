// SPDX-License-Identifier: Apache-2.0
#include "syrinx.hpp"

#include "sdk/math.hpp"

namespace birdsong {
namespace {

namespace math = micropixel::math;

constexpr uint32_t kSubsteps = 4U;
constexpr uint32_t kControlFrames = 16U;

uint32_t NextRandom(uint32_t& state) {
    state ^= state << 13U;
    state ^= state >> 17U;
    state ^= state << 5U;
    return state;
}

float Envelope(const Syllable& note, float elapsed_ms) {
    const float attack_ms = math::Min(17.0F, note.duration_ms * 0.22F);
    const float release_ms = math::Min(46.0F, note.duration_ms * 0.39F);
    const float fall = 1.0F - 0.14F * elapsed_ms / note.duration_ms;
    return math::SmoothStep(elapsed_ms / attack_ms) * math::SmoothStep((note.duration_ms - elapsed_ms) / release_ms) *
           fall * note.level / 100.0F;
}

}  // namespace

void Song::Compose(const Call& voice, uint32_t seed) {
    uint32_t random = seed != 0U ? seed : 1U;
    const auto draw = [&random](uint32_t range) { return NextRandom(random) % range; };
    const uint32_t motifs = static_cast<uint32_t>(voice.notes.size());
    uint32_t time = 0U;
    size_t written = 0U;
    uint32_t previous = motifs;
    while (time < kDurationMs && written < notes_.size()) {
        uint32_t first = draw(motifs);
        if (first == previous) first = (first + 1U) % motifs;
        previous = first;
        const uint32_t count = 3U + draw(motifs - 2U);
        const uint32_t tempo = 86U + draw(32U);
        const uint32_t pitch = 945U + draw(111U);
        const uint32_t emphasis = 85U + draw(27U);
        for (uint32_t i = 0U; i < count && written < notes_.size(); ++i) {
            const uint32_t index = (first + i) % motifs;
            const Syllable& shape = voice.notes[index];
            const uint32_t duration = shape.duration_ms * (tempo + draw(15U)) / 100U;
            if (time + duration > kDurationMs) break;
            const uint32_t tuning = pitch + draw(41U);
            const uint16_t high = static_cast<uint16_t>(shape.middle_hz * (tuning + draw(53U)) / 1000U);
            const uint32_t level = shape.level * (emphasis + draw(14U)) / 100U;
            const uint32_t end_tuning = i + 1U == count ? tuning - 45U : tuning;
            notes_[written++] = {static_cast<uint16_t>(time),
                                 static_cast<uint16_t>(duration),
                                 static_cast<uint16_t>(shape.start_hz * tuning / 1000U),
                                 high,
                                 static_cast<uint16_t>(shape.end_hz * end_tuning / 1000U),
                                 static_cast<uint8_t>(math::Min(89U, level))};
            const uint32_t gap =
                index + 1U < motifs ? voice.notes[index + 1U].start_ms - shape.start_ms - shape.duration_ms : 55U;
            time += duration + gap * tempo / 100U + draw(37U);
        }
        time += 355U + draw(880U);
    }
    call_ = voice;
    call_.notes = std::span(notes_).first(written);
}

void Syrinx::Start(const Call& call, uint32_t sample_rate) {
    *this = Syrinx{};
    call_ = &call;
    sample_rate_ = sample_rate;
    milliseconds_per_frame_ = 1000.0F / static_cast<float>(sample_rate);
    length_frames_ = (call.duration_ms() * sample_rate + 999U) / 1000U;
}

void Syrinx::Retune(const Syllable& note, float elapsed_ms) {
    const float progress = elapsed_ms / note.duration_ms;
    const float pitch = progress < 0.5F
                            ? math::Lerp(note.start_hz, note.middle_hz, math::SmoothStep(2.0F * progress))
                            : math::Lerp(note.middle_hz, note.end_hz, math::SmoothStep(2.0F * progress - 1.0F));
    const float phase = math::kTwoPi * call_->tremolo_hz * elapsed_ms / 1000.0F + (note_index_ % 7U) * 0.74F;
    const float oscillation = math::Sin(phase);
    modulation_ = 1.0F - call_->tremolo_depth * (1.0F - oscillation) * 0.5F;
    const float flutter = math::Sin(phase + progress * 2.5F + 0.86F);
    const float angular_step = math::kTwoPi * pitch * (1.0F + call_->pitch_flutter * flutter) / sample_rate_;
    integration_step_ = angular_step / kSubsteps;

    // A band-pass tracks the pitch, with Q controlling how much of the nonlinear source comes through.
    const float damping = math::Sin(angular_step) / (2.0F * call_->tract_q * (0.86F + 0.28F * progress));
    const float normalizer = 1.0F / (1.0F + damping);
    filter_b_ = damping * normalizer;
    filter_a1_ = -2.0F * math::Cos(angular_step) * normalizer;
    filter_a2_ = (1.0F - damping) * normalizer;
}

float Syrinx::Sample(float pressure) {
    // Dimensionless form of the pressure-driven labial oscillator (Laje et al., 2002, Eq. 1).
    // Pressure adds energy, displacement-dependent friction limits it, and the bias breaks symmetry.
    const float drive = (0.09F + 0.42F * pressure) * modulation_;
    const float bias = 0.18F * pressure;
    for (uint32_t step = 0U; step < kSubsteps; ++step) {
        const float friction = drive - 0.73F * displacement_ * displacement_;
        velocity_ += integration_step_ * ((friction * velocity_) - displacement_ - bias);
        displacement_ += integration_step_ * velocity_;
    }

    const float flow = velocity_ * (1.0F + 0.32F * displacement_);
    const float filtered = filter_b_ * flow + filter_delay1_;
    filter_delay1_ = filter_delay2_ - filter_a1_ * filtered;
    filter_delay2_ = -filter_b_ * flow - filter_a2_ * filtered;
    const float noise = static_cast<float>(NextRandom(noise_) >> 16U) / 65536.0F;
    const float breath = (noise - previous_noise_) * (0.013F - 0.011F * pressure);
    previous_noise_ = noise;
    return (0.82F * filtered + 0.18F * flow + breath) * pressure * modulation_;
}

uint32_t Syrinx::Render(std::span<int16_t> output) {
    const uint32_t count = math::Min(length_frames_ - frame_, static_cast<uint32_t>(output.size()));
    for (uint32_t i = 0U; i < count; ++i, ++frame_) {
        const float time_ms = static_cast<float>(frame_) * milliseconds_per_frame_;
        const Syllable* note = &call_->notes[note_index_];
        if (time_ms >= note->start_ms + note->duration_ms && note_index_ + 1U < call_->notes.size()) {
            note = &call_->notes[++note_index_];
            displacement_ = 0.055F + (note_index_ % 9U) * 0.004F;
            velocity_ = filter_delay1_ = filter_delay2_ = 0.0F;
        }
        const float elapsed_ms = time_ms - note->start_ms;
        if (elapsed_ms < 0.0F || elapsed_ms >= note->duration_ms) {
            output[i] = 0;
            continue;
        }
        if ((frame_ % kControlFrames) == 0U || elapsed_ms < milliseconds_per_frame_) Retune(*note, elapsed_ms);
        const float sample = Sample(Envelope(*note, elapsed_ms));
        // Soft saturation leaves headroom in the Host mixer, which owns listening volume.
        output[i] = static_cast<int16_t>(24000.0F * sample / (1.0F + math::Abs(sample)));
    }
    return count;
}

}  // namespace birdsong
