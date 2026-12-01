// SPDX-License-Identifier: Apache-2.0
#include "cat_voice.hpp"

#include "sdk/math.hpp"

namespace catsong {
namespace {

namespace math = micropixel::math;

constexpr uint32_t kTractRate = 96000U;
constexpr uint32_t kControlFrames = 32U;

// Relative tube areas, from glottis to lips. The open shape has two wide
// cavities. The rounded shape narrows the lip opening and shifts the modes.
constexpr std::array kOpenArea{2.3F,  2.7F, 3.0F,  3.0F, 2.55F, 1.75F, 1.0F, 0.65F,
                               1.12F, 2.5F, 3.86F, 4.2F, 3.52F, 2.58F, 0.75F};
constexpr std::array kRoundArea{1.3F,  1.65F, 2.15F, 2.65F, 2.9F, 2.85F, 2.3F, 1.28F,
                                0.94F, 1.6F,  2.9F,  3.3F,  2.3F, 1.2F,  0.24F};

template <size_t N>
constexpr auto Reflections(const std::array<float, N>& area) {
    std::array<float, N - 1U> result{};
    for (size_t i = 0; i < result.size(); ++i) {
        result[i] = (area[i] - area[i + 1U]) / (area[i] + area[i + 1U]);
    }
    return result;
}

constexpr auto kOpenReflection = Reflections(kOpenArea);
constexpr auto kRoundReflection = Reflections(kRoundArea);

// One Liljencrants–Fant flow-derivative cycle. Normalized Tp=0.36, Te=0.52,
// and return time constant=0.043. The open-phase exponential balances the
// positive and negative areas. The table includes the endpoint for interpolation.
constexpr std::array kMeowPulse{
    0.000000F,  0.057580F,  0.117223F,  0.177862F,  0.238350F,  0.297479F,  0.354001F,  0.406650F,  0.454166F,
    0.495323F,  0.528950F,  0.553961F,  0.569380F,  0.574368F,  0.568246F,  0.550516F,  0.520883F,  0.479274F,
    0.425845F,  0.361000F,  0.285386F,  0.199905F,  0.105703F,  0.004160F,  -0.103117F, -0.214322F, -0.327467F,
    -0.440419F, -0.550925F, -0.656660F, -0.755262F, -0.844377F, -0.921712F, -0.985078F, -0.769830F, -0.535290F,
    -0.372208F, -0.258812F, -0.179965F, -0.125140F, -0.087019F, -0.060512F, -0.042080F, -0.029264F, -0.020352F,
    -0.014155F, -0.009846F, -0.006849F, -0.004765F, -0.003315F, -0.002307F, -0.001605F, -0.001117F, -0.000777F,
    -0.000540F, -0.000375F, -0.000259F, -0.000178F, -0.000122F, -0.000082F, -0.000053F, -0.000033F, -0.000019F,
    -0.000008F, 0.000000F,
};

float MeowLevel(float t) {
    const float attack = math::SmoothStep(t / 0.16F);
    const float body = 1.0F - 0.31F * math::SmoothStep((t - 0.19F) / 0.24F);
    const float release = 1.0F - math::SmoothStep((t - 0.36F) / 0.47F);
    return attack * body * release;
}

float MeowPulse(float phase) {
    constexpr size_t kLastSegment = kMeowPulse.size() - 2U;
    const float index = phase * static_cast<float>(kMeowPulse.size() - 1U);
    const size_t segment = math::Min(kLastSegment, static_cast<size_t>(index));
    return math::Lerp(kMeowPulse[segment], kMeowPulse[segment + 1U], index - static_cast<float>(segment));
}

float Mouth(float t) { return math::SmoothStep(t / 0.13F) * (1.0F - math::SmoothStep((t - 0.29F) / 0.44F)); }

float Breath(float phase) {
    constexpr float kExhale = 0.58F;
    const bool exhaling = phase < kExhale;
    const float segment = exhaling ? phase / kExhale : (phase - kExhale) / (1.0F - kExhale);
    const float arch = 0.5F - 0.5F * math::Cos(math::kTwoPi * segment);
    return 0.30F + (exhaling ? 0.70F : 0.34F) * arch;
}

// Derivative of a raised-cosine glottal flow pulse. The shorter closing
// interval gives a sharper excitation while retaining a continuous waveform.
float GlottalPulse(float phase, float opening, float closing) {
    if (phase < opening) return (closing / opening) * math::Sin(math::kPi * phase / opening);
    const float t = (phase - opening) / closing;
    return t < 1.0F ? -math::Sin(math::kPi * t) : 0.0F;
}

}  // namespace

Expression VoiceExpression(Voice voice, uint32_t elapsed_ms) {
    if (voice == Voice::kPurr) {
        return {Breath(static_cast<float>(elapsed_ms % kBreathMs) / kBreathMs) *
                    math::SmoothStep(static_cast<float>(elapsed_ms) / 65.0F),
                0.0F};
    }
    const float t = static_cast<float>(elapsed_ms) * 0.001F;
    return {MeowLevel(t), Mouth(t)};
}

void CatVoice::Start(Voice voice, uint32_t sample_rate, uint32_t seed) {
    voice_ = voice;
    sample_rate_ = sample_rate;
    passes_ = math::Max(1U, (kTractRate + sample_rate / 2U) / sample_rate);
    breath_frames_ = sample_rate * kBreathMs / 1000U;
    seconds_per_frame_ = 1.0F / static_cast<float>(sample_rate);
    purr_smoothing_ = math::Min(1.0F, 3800.0F * seconds_per_frame_);
    noise_.Seed(seed);
    pitch_scale_ = noise_.Range(0.97F, 1.03F);
    cycle_scale_ = 1.0F;
    forward_.fill(0.0F);
    backward_.fill(0.0F);
    reflection_ = kRoundReflection;
    frame_ = breath_frame_ = control_left_ = 0U;
    phase_ = level_ = purr_filter_ = previous_output_ = dc_ = 0.0F;
}

void CatVoice::UpdateControls() {
    const float elapsed = static_cast<float>(frame_) * seconds_per_frame_;
    if (voice_ == Voice::kPurr) {
        const float phase = static_cast<float>(breath_frame_) / breath_frames_;
        level_ = Breath(phase) * math::SmoothStep(elapsed / 0.065F);
        pitch_step_ = (27.0F + (phase < 0.58F ? 0.6F : -0.6F)) * seconds_per_frame_;
        return;
    }

    const float rising = math::SmoothStep(elapsed / 0.16F);
    const float falling = math::SmoothStep((elapsed - 0.16F) / 0.63F);
    pitch_step_ = (525.0F + 170.0F * rising - 265.0F * falling) * pitch_scale_ * seconds_per_frame_;
    level_ = MeowLevel(elapsed);
    const float voiced = math::SmoothStep(elapsed / 0.14F) * (1.0F - math::SmoothStep((elapsed - 0.59F) / 0.19F));
    aspiration_ = math::Lerp(0.055F, 0.015F, voiced);
    const float rounding = 0.17F * (1.0F - Mouth(elapsed)) + 0.83F * math::SmoothStep((elapsed - 0.27F) / 0.47F);
    for (size_t i = 0; i < reflection_.size(); ++i) {
        reflection_[i] = math::Lerp(kOpenReflection[i], kRoundReflection[i], rounding);
    }
}

float CatVoice::Scatter(float input) {
    // Update each pressure junction using the old incoming waves on both sides.
    constexpr float kDamping = 0.997F;
    float incoming = forward_.front();
    forward_.front() = input + 0.72F * backward_.front();
    for (size_t i = 0; i < reflection_.size(); ++i) {
        const float from_lips = backward_[i + 1U];
        const float scatter = reflection_[i] * (incoming - from_lips);
        backward_[i] = kDamping * (from_lips + scatter);
        const float previous = forward_[i + 1U];
        forward_[i + 1U] = kDamping * (incoming + scatter);
        incoming = previous;
    }
    backward_.back() = -0.80F * incoming;
    return forward_.back();
}

void CatVoice::Render(std::span<int16_t> output) {
    const bool purring = voice_ == Voice::kPurr;
    const uint32_t meow_frames = (sample_rate_ * kMeowMs + 999U) / 1000U;
    for (int16_t& frame : output) {
        if (!purring && frame_ >= meow_frames) {
            frame = 0;
            continue;
        }
        if (control_left_ == 0U) {
            UpdateControls();
            control_left_ = kControlFrames;
        }
        --control_left_;

        const float pulse = purring ? GlottalPulse(phase_, 0.36F, 0.11F) : MeowPulse(phase_);
        const float air = noise_.Range(-1.0F, 1.0F);
        const float excitation = level_ * (pulse + (purring ? 0.021F : aspiration_) * air);
        phase_ += pitch_step_ * cycle_scale_;
        if (phase_ >= 1.0F) {
            phase_ -= 1.0F;
            cycle_scale_ = noise_.Range(purring ? 0.965F : 0.99F, purring ? 1.035F : 1.01F);
        }

        float lips = 0.0F;
        for (uint32_t pass = 0; pass < passes_; ++pass) lips += Scatter(excitation);
        float sample = lips / static_cast<float>(passes_);
        if (purring) {
            // A near-field component carries the low pulse and its lower harmonics.
            purr_filter_ += purr_smoothing_ * (excitation - purr_filter_);
            sample = 0.25F * sample + purr_filter_;
            if (++breath_frame_ == breath_frames_) breath_frame_ = 0U;
        }

        const float high_pass = sample - previous_output_ + 0.99925F * dc_;
        previous_output_ = sample;
        dc_ = high_pass;
        const float scaled = high_pass * (purring ? 0.67F : 0.83F);
        frame = static_cast<int16_t>(30000.0F * scaled / (1.0F + math::Abs(scaled)));
        if (!purring || frame_ < sample_rate_) ++frame_;
    }
}

}  // namespace catsong
