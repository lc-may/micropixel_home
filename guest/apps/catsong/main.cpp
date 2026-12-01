// SPDX-License-Identifier: Apache-2.0
#include <array>
#include <optional>
#include <utility>

#include "cat_voice.hpp"
#include "catsong_assets.hpp"
#include "sdk/micropixel.hpp"

namespace catsong {
namespace {

using namespace micropixel;
using namespace micropixel::literals;

constexpr Color kBackground = Color::Rgb(34, 23, 18);
constexpr Color kPanel = Color::Rgb(59, 40, 29);
constexpr Color kLine = Color::Rgb(86, 57, 40);
constexpr Color kText = Color::Rgb(255, 239, 215);
constexpr Color kMuted = Color::Rgb(212, 177, 150);
constexpr Color kAccent = Color::Rgb(247, 170, 105);
constexpr Color kSelected = Color::Rgb(111, 66, 38);
constexpr auto kRefresh = 36_ms;
constexpr uint32_t kLeadMs = 24U;
constexpr uint32_t kStreamFrames = 32768U;
constexpr int32_t kWaveBars = 21;
constexpr Rect kMuzzleRegion{208, 112, 96, 80};

struct Layout final {
    Rect photo;
    Rect panel;
    bool compact;
};

Layout MakeLayout(Rect safe) {
    const bool compact = safe.width < 360 || safe.height < 340;
    const Rect content = safe.inset(compact ? 9 : 16);
    const int32_t gap = compact ? 8 : 12;
    if (content.width >= content.height * 5 / 4 && content.width >= 400) {
        const int32_t photo_width = content.width * 54 / 100;
        return {{content.x, content.y, photo_width, content.height},
                {content.x + photo_width + gap, content.y, content.width - photo_width - gap, content.height},
                compact};
    }
    const int32_t panel_height = compact ? 123 : 165;
    const int32_t photo_height = content.height - panel_height - gap;
    return {{content.x, content.y, content.width, photo_height},
            {content.x, content.y + photo_height + gap, content.width, panel_height},
            compact};
}

uint32_t SampleRate(const Audio& audio) {
    const auto info = audio.info();
    if (!info || !info->supports_pcm_stream || info->max_pcm_streams == 0U || info->sample_rate < 16000U) return 0U;
    return info->sample_rate;
}

class Player final {
   public:
    bool Start(const Audio& audio, Voice voice, uint32_t rate, uint32_t seed) {
        Stop();
        auto stream = audio.OpenPcmStream(
            {.sample_rate = rate, .capacity_frames = kStreamFrames, .low_water_frames = kStreamFrames / 2U});
        if (!stream) return false;
        stream_ = std::move(*stream);
        lead_frames_ = rate * kLeadMs / 1000U;
        end_ = voice == Voice::kMeow ? lead_frames_ + (rate * kMeowMs + 999U) / 1000U : 0U;
        synth_.Start(voice, rate, seed);
        return Update(6U);
    }

    void Stop() {
        stream_.Reset();
        submitted_ = consumed_ = 0U;
        offset_ = block_frames_ = 0U;
    }

    [[nodiscard]] bool active() const { return stream_.valid(); }
    [[nodiscard]] bool needs_refill(const Event& event) const { return event.LowWaterFrom(stream_) != nullptr; }
    [[nodiscard]] uint32_t elapsed_ms() const {
        if (consumed_ <= lead_frames_) return 0U;
        const uint64_t elapsed = (consumed_ - lead_frames_) * 1000U / stream_.sample_rate();
        return elapsed <= UINT32_MAX ? static_cast<uint32_t>(elapsed)
                                     : kBreathMs + static_cast<uint32_t>(elapsed % kBreathMs);
    }

    bool Update(uint32_t budget = 4U) {
        for (uint32_t block = 0U; block < budget; ++block) {
            if (offset_ == block_frames_) FillBlock();
            const auto written = stream_.Write(samples_.data() + offset_, block_frames_ - offset_);
            if (!written) {
                Stop();
                return false;
            }
            offset_ += *written;
            submitted_ += *written;
            consumed_ = submitted_ - (stream_.capacity_frames() - stream_.free_frames());
            if (end_ != 0U && consumed_ >= end_) {
                Stop();
                break;
            }
            if (stream_.free_frames() == 0U || (end_ != 0U && submitted_ >= end_)) break;
        }
        return true;
    }

   private:
    void FillBlock() {
        offset_ = 0U;
        block_frames_ = samples_.size();
        if (submitted_ < lead_frames_) {
            block_frames_ = math::Min(block_frames_, static_cast<uint32_t>(lead_frames_ - submitted_));
        } else if (end_ == 0U || submitted_ < end_) {
            if (end_ != 0U) block_frames_ = math::Min(block_frames_, static_cast<uint32_t>(end_ - submitted_));
            synth_.Render(std::span{samples_}.first(block_frames_));
            return;
        } else {
            // Write one silent frame to poll the Host's drain position.
            block_frames_ = 1U;
        }
        for (int16_t& sample : std::span{samples_}.first(block_frames_)) sample = 0;
    }

    PcmStream stream_;
    CatVoice synth_;
    std::array<int16_t, 1024> samples_{};
    uint64_t submitted_{}, consumed_{};
    uint32_t lead_frames_{}, end_{}, offset_{}, block_frames_{};
};

Rect SourceRect(const Texture& texture, Rect destination) {
    const int32_t width = texture.width();
    const int32_t height = texture.height();
    const int32_t crop_width = math::Min(width, height * destination.width / destination.height);
    const int32_t crop_height = math::Min(height, width * destination.height / destination.width);
    // Give the ears priority when the layout uses a wide, shallow photo.
    return {(width - crop_width) / 2, (height - crop_height) / 5, crop_width, crop_height};
}

Rect ImageRegion(Rect source, Rect destination, Rect region) {
    const auto x = [&](int32_t value) { return destination.x + (value - source.x) * destination.width / source.width; };
    const auto y = [&](int32_t value) {
        return destination.y + (value - source.y) * destination.height / source.height;
    };
    const int32_t left = x(region.x);
    const int32_t top = y(region.y);
    return {left, top, x(region.x + region.width) - left, y(region.y + region.height) - top};
}

class Gallery final {
   public:
    Gallery(const Application& app, Rect safe)
        : app_(app),
          layout_(MakeLayout(safe)),
          sample_rate_(SampleRate(app.audio())),
          scene_(app.renderer().CreateScene(kBackground).value()) {
        CreatePhoto();
        CreateControls();
        RefreshControls();
        DrawPlayback(0U);
        Present();
    }

    EventResult OnEvent(const Event& event) {
        if (event.type() == EventType::kStop || event.type() == EventType::kNavigateBack) return EventResult::kExit;
        if (event.type() == EventType::kResume) Present();

        if (const auto* key = event.key(); key && key->phase() == KeyPhase::kDown) {
            switch (key->code()) {
                case KeyCode::kLeft:
                    Choose(0U);
                    break;
                case KeyCode::kRight:
                    Choose(1U);
                    break;
                case KeyCode::kConfirm:
                case KeyCode::kSouth:
                    TogglePlayback();
                    break;
                case KeyCode::kBack:
                    return EventResult::kExit;
                default:
                    break;
            }
        }
        if (const auto* touch = event.touch(); touch && !event.gamepad_handled()) OnTouch(*touch);

        const bool tick = timer_ && event.TimerFrom(*timer_);
        if (player_.active() && (tick || player_.needs_refill(event))) {
            playback_error_ = !player_.Update();
            if (!player_.active()) {
                timer_.reset();
                RefreshControls();
                DrawPlayback(0U);
                Present();
            } else if (tick) {
                DrawPlayback(player_.elapsed_ms());
                Present();
            }
        }
        return EventResult::kContinue;
    }

   private:
    [[nodiscard]] Voice selected_voice() const { return modes_.selected() == 0U ? Voice::kMeow : Voice::kPurr; }

    void CreatePhoto() {
        const Rect bounds = layout_.photo;
        (void)scene_.CreateShape(bounds.inset(-1), kLine).value();
        auto photo = scene_.CreateContainer({.clip = bounds}).value();
        auto rest = app_.resources().LoadTexture(catsong_assets::orange_cat, TextureScale::kNative);
        if (!rest) {
            (void)photo.CreateShape(bounds, kPanel).value();
            (void)photo
                .CreateLabel({bounds.center_x(), bounds.center_y()}, "照片不可用", kMuted, SystemFont::kSmall, true)
                .value();
            return;
        }
        photo_texture_ = std::move(*rest);
        const Rect source = SourceRect(photo_texture_, bounds);
        (void)photo.CreateSprite(photo_texture_, bounds, source).value();

        auto open = app_.resources().LoadTexture(catsong_assets::orange_cat_meow, TextureScale::kNative);
        if (!open || open->width() != kMuzzleRegion.width || open->height() != kMuzzleRegion.height) return;
        meow_texture_ = std::move(*open);
        const Rect muzzle = ImageRegion(source, bounds, kMuzzleRegion);
        mouth_ =
            photo.CreateSprite(meow_texture_, muzzle, {0, 0, kMuzzleRegion.width, kMuzzleRegion.height}, 0U).value();
        mouth_.SetVisible(false);
    }

    void CreateControls() {
        const Rect panel = layout_.panel;
        const bool compact = layout_.compact;
        const Rect inner = panel.inset(compact ? 10 : 16);
        const auto font = compact ? SystemFont::kSmall : SystemFont::kMedium;
        const int32_t button_height = compact ? 32 : 42;
        const int32_t row_y = inner.y + inner.height - button_height;
        const int32_t gap = compact ? 6 : 10;
        const int32_t play_width = inner.width * 2 / 5;
        (void)scene_.CreateRoundedRect(panel, {.fill = kPanel, .radius = 14U}).value();
        (void)scene_
            .CreateLabel({inner.x, inner.y}, "大橘猫", kText, compact ? SystemFont::kMedium : SystemFont::kLarge)
            .value();
        status_ = scene_.CreateLabel({inner.x, inner.y + (compact ? 24 : 37)}, "", kMuted, SystemFont::kSmall).value();

        const Rect mode_bounds{inner.x, row_y, inner.width - play_width - gap, button_height};
        constexpr std::array<const char*, 2> kModes{"喵叫", "呼噜"};
        modes_ = ui::SegmentedControl<2>::Create(
                     scene_, mode_bounds, kModes,
                     {.normal = {.background = kBackground, .text = kText, .font = font, .corner_radius = 10U},
                      .selected = {.background = kSelected, .text = kText, .font = font, .corner_radius = 10U},
                      .gap = gap})
                     .value();
        play_ = scene_.CreateTextButton(
            {.bounds = {inner.x + inner.width - play_width, row_y, play_width, button_height},
             .text = "播放",
             .style = {.background = kAccent, .text = kBackground, .font = font, .corner_radius = 10U},
             .enabled = sample_rate_ != 0U});
        const int32_t wave_top = inner.y + (compact ? 43 : 59);
        wave_bounds_ = {inner.x, wave_top, inner.width, math::Min(row_y - wave_top - 5, compact ? 22 : 36)};
        wave_ = scene_.CreateSpriteBatch(kWaveBars).value();
    }

    void OnTouch(const TouchEvent& touch) {
        const auto selection = modes_.OnTouch(touch);
        const auto play = play_.OnTouch(touch);
        if (selection.action) {
            Choose(*selection.action);
        } else if (play.clicked) {
            TogglePlayback();
        } else if (selection.changed || play.visual_changed) {
            Present();
        }
    }

    void Choose(uint32_t index) {
        modes_.SetSelected(index);
        StartPlayback();
    }

    void TogglePlayback() {
        if (!player_.active()) {
            StartPlayback();
            return;
        }
        timer_.reset();
        player_.Stop();
        RefreshControls();
        DrawPlayback(0U);
        Present();
    }

    void StartPlayback() {
        if (sample_rate_ == 0U) {
            Present();
            return;
        }
        timer_.reset();
        const uint32_t seed = ++play_count_ * 0x9e3779b9U;
        playback_error_ = !player_.Start(app_.audio(), selected_voice(), sample_rate_, seed);
        if (player_.active()) {
            auto timer = app_.timers().Every(kRefresh);
            if (timer) {
                timer_.emplace(std::move(*timer));
            } else {
                player_.Stop();
                playback_error_ = true;
            }
        }
        RefreshControls();
        DrawPlayback(0U);
        Present();
    }

    void RefreshControls() {
        play_.SetText(player_.active() ? "停止" : "播放").value();
        if (sample_rate_ == 0U || playback_error_) {
            status_.SetText("声音不可用");
        } else if (player_.active()) {
            status_.SetText(selected_voice() == Voice::kMeow ? "正在喵叫" : "正在呼噜");
        } else {
            status_.SetText("实时合成");
        }
    }

    void DrawPlayback(uint32_t elapsed_ms) {
        const Voice voice = selected_voice();
        const bool playing = player_.active();
        if (mouth_.valid()) {
            const float openness = playing ? VoiceExpression(voice, elapsed_ms).mouth : 0.0F;
            const uint8_t opacity = static_cast<uint8_t>(math::RoundToInt(255.0F * openness));
            mouth_.SetVisible(opacity != 0U);
            if (opacity != 0U) mouth_.SetOpacity(opacity);
        }

        const Rect bounds = wave_bounds_;
        for (uint16_t i = 0; i < kWaveBars; ++i) {
            const uint32_t offset_ms = (kWaveBars - 1U - i) * 25U;
            const float level =
                playing && elapsed_ms >= offset_ms ? VoiceExpression(voice, elapsed_ms - offset_ms).level : 0.0F;
            const int32_t height = 2 + math::RoundToInt(level * (bounds.height - 2));
            const int32_t left = bounds.x + bounds.width * i / kWaveBars;
            const int32_t right = bounds.x + bounds.width * (i + 1) / kWaveBars;
            wave_.SetInstance(
                i, {.destination = {left, bounds.center_y() - height / 2, math::Max(1, right - left - 3), height},
                    .color = level > 0.01F ? kAccent : kLine});
        }
    }

    void Present() { app_.renderer().Present(scene_).value(); }

    const Application& app_;
    Layout layout_;
    uint32_t sample_rate_;
    Texture photo_texture_, meow_texture_;
    Scene scene_;
    SpriteNode mouth_;
    LabelNode status_;
    SpriteBatch wave_;
    Rect wave_bounds_{};
    ui::SegmentedControl<2> modes_;
    ui::TextButton play_;
    Player player_;
    std::optional<Timer> timer_;
    uint32_t play_count_{};
    bool playback_error_{};
};

}  // namespace
}  // namespace catsong

int main() {
    micropixel::Application app;
    catsong::Gallery gallery(app, app.renderer().info().safe_area());
    app.Run([&](const micropixel::Event& event) { return gallery.OnEvent(event); });
    return 0;
}
