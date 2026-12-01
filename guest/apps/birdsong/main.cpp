// SPDX-License-Identifier: Apache-2.0
#include <algorithm>
#include <array>
#include <optional>
#include <utility>

#include "birdsong_assets.hpp"
#include "sdk/micropixel.hpp"
#include "syrinx.hpp"

namespace birdsong {
namespace {

using namespace micropixel;
using namespace micropixel::literals;
namespace assets = birdsong_assets;

constexpr Color kBackground = Color::Rgb(18, 28, 25);
constexpr Color kPanel = Color::Rgb(31, 47, 41);
constexpr Color kText = Color::Rgb(245, 239, 222);
constexpr Color kMuted = Color::Rgb(161, 176, 162);
constexpr Color kTrack = Color::Rgb(61, 82, 69);
constexpr uint16_t kBarCount = 36U;
constexpr uint32_t kPoseSheetCount = 3U;
constexpr uint32_t kPosesPerSheet = 2U;
constexpr uint32_t kPoseCount = kPoseSheetCount * kPosesPerSheet;
constexpr auto kAnimationPeriod = 48_ms;
constexpr uint32_t kLeadMs = 48U;
constexpr uint32_t kDrainMs = 72U;
// Keep over two seconds of 24 kHz PCM queued through board display and radio stalls.
constexpr uint32_t kStreamFrames = 65536U;

constexpr Syllable kRobinNotes[] = {
    {0, 183, 2390, 3370, 2970, 63},    {222, 116, 2780, 3670, 3200, 58},  {375, 208, 3300, 2960, 2290, 70},
    {657, 102, 3050, 3900, 3530, 56},  {802, 149, 3770, 3370, 2760, 67},  {1004, 246, 2820, 3150, 2350, 70},
    {1455, 118, 3170, 3890, 3720, 54}, {1608, 113, 3770, 3150, 2670, 66}, {1760, 266, 2880, 3030, 1970, 72},
};
constexpr Syllable kTitNotes[] = {
    {0, 151, 3380, 3620, 3440, 76},    {180, 188, 2450, 2310, 2220, 70},  {526, 144, 3430, 3690, 3490, 78},
    {697, 177, 2510, 2340, 2190, 69},  {1066, 155, 3480, 3750, 3510, 77}, {1250, 183, 2480, 2360, 2180, 73},
    {1638, 136, 3430, 3670, 3440, 72}, {1801, 237, 2420, 2280, 2060, 68},
};

struct Bird final {
    const char* short_name;
    const char* name;
    const char* latin_name;
    std::span<const AssetId, kPoseSheetCount> poses;
    Rect head_crop;
    Color accent;
    Call call;
};

constexpr std::array kBirds{
    Bird{"知更鸟",
         "欧洲知更鸟",
         "Erithacus rubecula",
         assets::robin_poses,
         {103, 0, 156, 120},
         Color::Rgb(246, 174, 113),
         {kRobinNotes, 12.0F, 0.12F, 0.019F, 3.6F}},
    Bird{"大山雀",
         "大山雀",
         "Parus major",
         assets::tit_poses,
         {105, 9, 149, 115},
         Color::Rgb(222, 218, 125),
         {kTitNotes, 9.0F, 0.09F, 0.009F, 4.4F}},
};

struct Layout final {
    Rect photo;
    Rect details;
    Rect tabs;
    bool compact;
    bool inline_play;
};

Layout MakeLayout(Rect safe) {
    const int32_t edge = math::Min(safe.width, safe.height);
    const Rect body = safe.inset(math::Clamp(edge / 30, 8, 24));
    const bool compact = edge < 375;
    const bool side_by_side = body.width * 5 >= body.height * 6 || (edge < 300 && body.width >= body.height);
    const int32_t gap = compact ? 9 : 12;
    const int32_t tab_height = math::Clamp(body.height / 10, 36, 52);
    const Rect tabs{body.x, body.y + body.height - tab_height, body.width, tab_height};
    const int32_t top = body.y;
    const int32_t height = tabs.y - gap - top;
    if (side_by_side) {
        const int32_t photo_width = (body.width - gap) * (compact ? 51 : 62) / 100;
        const int32_t details_height = math::Min(height, compact ? 130 : 158);
        return {{body.x, top, photo_width, height},
                {body.x + photo_width + gap, top + (height - details_height) / 2, body.width - photo_width - gap,
                 details_height},
                tabs,
                compact,
                false};
    }
    const bool inline_play = body.width >= 335;
    const int32_t details_height = inline_play ? 80 : 112;
    return {{body.x, top, body.width, height - details_height - gap},
            {body.x, tabs.y - gap - details_height, body.width, details_height},
            tabs,
            compact,
            inline_play};
}

float BeakOpenness(const Call& call, float time_ms) {
    // Begin opening ahead of each sound and close more slowly to show the intermediate poses.
    float openness = 0.0F;
    for (const Syllable& note : call.notes) {
        const float elapsed = time_ms - note.start_ms;
        if (elapsed < -static_cast<float>(kLeadMs)) break;
        if (elapsed >= note.duration_ms + 108.0F) continue;
        const float opening = math::SmoothStep((elapsed + kLeadMs) / 112.0F);
        const float closing = math::SmoothStep((note.duration_ms + 108.0F - elapsed) / 150.0F);
        openness = math::Max(openness, opening * closing);
    }
    const float phase = math::Max(time_ms, 0.0F) * 0.001F * math::kTwoPi;
    const float breath = 0.50F + 0.35F * math::Sin(phase * 0.76F) + 0.15F * math::Sin(phase * 1.13F);
    const float fade_in = math::SmoothStep((time_ms + kLeadMs) / 150.0F);
    return math::Lerp((0.035F + 0.115F * breath) * fade_in, 0.86F + 0.14F * breath, openness);
}

uint32_t SelectSampleRate(const Audio& audio) {
    const auto info = audio.info();
    if (!info || !info->supports_pcm_stream || info->max_pcm_streams == 0U) return 0U;
    const uint32_t rate = info->sample_rate;
    if (rate < 12000U) return 0U;
    return rate >= 32000U && rate % 2U == 0U ? rate / 2U : rate;
}

class CallPlayer final {
   public:
    bool Start(const Audio& audio, const Call& voice, uint32_t rate, uint32_t seed) {
        Stop();
        song_.Compose(voice, seed);
        auto opened = audio.OpenPcmStream(
            {.sample_rate = rate, .capacity_frames = kStreamFrames, .low_water_frames = kStreamFrames / 2U});
        if (!opened) return false;
        stream_ = std::move(*opened);
        syrinx_.Start(song_.call(), rate);
        lead_frames_ = rate * kLeadMs / 1000U;
        length_ = lead_frames_ + rate * (Song::kDurationMs + kDrainMs) / 1000U;
        return Update();
    }

    void Stop() {
        stream_.Reset();
        submitted_ = consumed_ = offset_ = block_length_ = 0U;
    }

    [[nodiscard]] bool active() const { return stream_.valid(); }
    [[nodiscard]] const Call& call() const { return song_.call(); }
    [[nodiscard]] bool NeedsRefill(const Event& event) const { return event.LowWaterFrom(stream_) != nullptr; }
    [[nodiscard]] float position_ms() const {
        return 1000.0F * (static_cast<float>(consumed_) - lead_frames_) / stream_.sample_rate();
    }

    bool Update() {
        // Retry any unwritten suffix before generating the next block. Once the phrase is queued,
        // a one-frame silence write lets us read the Host's actual drain position.
        const uint32_t limit = submitted_ + stream_.capacity_frames();
        do {
            if (offset_ == block_length_) FillBlock();
            const auto written = stream_.Write(block_.data() + offset_, block_length_ - offset_);
            if (!written) {
                Stop();
                return false;
            }
            offset_ += *written;
            submitted_ += *written;
            consumed_ = submitted_ - (stream_.capacity_frames() - stream_.free_frames());
            if (consumed_ >= length_) {
                Stop();
                return true;
            }
        } while (submitted_ < length_ && submitted_ < limit && stream_.free_frames() != 0U);
        return true;
    }

   private:
    void FillBlock() {
        offset_ = 0U;
        if (submitted_ >= lead_frames_) {
            block_length_ = syrinx_.Render(block_);
            if (block_length_ != 0U) return;
        }
        const uint32_t silence_until = submitted_ < lead_frames_ ? lead_frames_ : length_;
        block_length_ =
            submitted_ < silence_until ? math::Min<uint32_t>(silence_until - submitted_, block_.size()) : 1U;
        std::fill_n(block_.begin(), block_length_, int16_t{0});
    }

    PcmStream stream_;
    Song song_;
    Syrinx syrinx_;
    std::array<int16_t, 1024> block_{};
    uint32_t lead_frames_{};
    uint32_t length_{};
    uint32_t submitted_{};
    uint32_t consumed_{};
    uint32_t offset_{};
    uint32_t block_length_{};
};

class Gallery final {
   public:
    Gallery(const Application& app, const RendererInfo& screen)
        : app_(app),
          layout_(MakeLayout(screen.safe_area())),
          sample_rate_(SelectSampleRate(app.audio())),
          scene_(app.renderer().CreateScene(kBackground).value()) {
        const Rect photo = layout_.photo;
        (void)scene_.CreateShape(photo.inset(-1), kTrack).value();
        photo_ = scene_.CreateContainer({.clip = photo}).value();
        (void)photo_.CreateShape(photo, kPanel).value();
        photo_error_ =
            photo_.CreateLabel({photo.center_x(), photo.center_y()}, "照片不可用", kMuted, SystemFont::kSmall, true)
                .value();

        const Rect details = layout_.details;
        const bool narrow = details.width < 215;
        name_ = scene_
                    .CreateLabel({details.x, details.y}, kBirds[0].name, kText,
                                 narrow ? SystemFont::kMedium : SystemFont::kLarge)
                    .value();
        // On the smallest display the selector and common-name label still fit beside the photo.
        if (details.width >= 156) {
            latin_ = scene_
                         .CreateLabel({details.x, details.y + (narrow ? 24 : 33)}, kBirds[0].latin_name, kMuted,
                                      SystemFont::kSmall)
                         .value();
        }

        const int32_t play_height = layout_.compact ? 38 : 44;
        const int32_t play_width = narrow ? details.width : math::Clamp(details.width / 3, 120, 168);
        const int32_t play_x = layout_.inline_play ? details.x + details.width - play_width : details.x;
        const int32_t play_y = layout_.inline_play ? details.y + 4 : details.y + details.height - play_height;
        play_ = scene_.CreateTextButton({.bounds = {play_x, play_y, play_width, play_height},
                                         .text = "播放鸣叫",
                                         .style = PlayStyle(),
                                         .enabled = sample_rate_ != 0U});
        wave_ = scene_.CreateSpriteBatch(kBarCount).value();
        const int32_t wave_top = details.y + (latin_.valid() ? (narrow ? 44 : 54) : 26);
        const int32_t wave_bottom = layout_.inline_play ? details.y + details.height : play_y - 6;
        wave_bounds_ = {details.x, wave_top, details.width, math::Max(6, wave_bottom - wave_top)};

        constexpr int32_t kTabGap = 6;
        const Rect tabs = layout_.tabs;
        const int32_t count = static_cast<int32_t>(kBirds.size());
        const int32_t available = tabs.width - (count - 1) * kTabGap;
        for (int32_t i = 0; i < count; ++i) {
            const int32_t x = tabs.x + i * kTabGap + available * i / count;
            const int32_t w = available * (i + 1) / count - available * i / count;
            tabs_[i] = scene_.CreateTextButton(
                {.bounds = {x, tabs.y, w, tabs.height}, .text = kBirds[i].short_name, .style = TabStyle(i)});
        }
        Select(0U);
        Present();
    }

    EventResult OnEvent(const Event& event) {
        if (event.type() == EventType::kStop || event.type() == EventType::kNavigateBack) return EventResult::kExit;
        if (event.type() == EventType::kResume) Present();
        if (const auto* key = event.key(); key && key->phase() == KeyPhase::kDown) {
            switch (key->code()) {
                case KeyCode::kLeft:
                    Choose((selected_ + kBirds.size() - 1U) % kBirds.size());
                    break;
                case KeyCode::kRight:
                    Choose((selected_ + 1U) % kBirds.size());
                    break;
                case KeyCode::kConfirm:
                case KeyCode::kSouth:
                    TogglePlayback();
                    Present();
                    break;
                case KeyCode::kBack:
                    return EventResult::kExit;
                default:
                    break;
            }
        }
        if (const auto* touch = event.touch(); touch && !event.gamepad_handled()) OnTouch(*touch);
        const bool tick = tick_ && event.TimerFrom(*tick_);
        if (player_.active() && (tick || player_.NeedsRefill(event))) {
            playback_error_ = !player_.Update();
            if (!player_.active()) {
                StopPlayback();
                Present();
            } else if (tick) {
                if (DrawPlayback(player_.position_ms())) Present();
            }
        }
        return EventResult::kContinue;
    }

   private:
    [[nodiscard]] const Bird& bird() const { return kBirds[selected_]; }

    [[nodiscard]] ui::TextButtonStyle PlayStyle() const {
        return {.background = sample_rate_ == 0U ? kPanel : bird().accent,
                .text = sample_rate_ == 0U ? kMuted : kBackground,
                .font = layout_.compact ? SystemFont::kSmall : SystemFont::kMedium,
                .corner_radius = 14U};
    }

    [[nodiscard]] ui::TextButtonStyle TabStyle(size_t i) const {
        const bool active = selected_ == i;
        return {.background = active ? Color::Mix(bird().accent, kBackground, 61U) : kPanel,
                .text = active ? bird().accent : kText,
                .font = layout_.compact ? SystemFont::kSmall : SystemFont::kMedium,
                .corner_radius = layout_.compact ? 10U : 14U};
    }

    void OnTouch(const TouchEvent& touch) {
        const auto play_update = play_.OnTouch(touch);
        bool redraw = play_update.visual_changed;
        for (size_t i = 0U; i < tabs_.size(); ++i) {
            const auto tab_update = tabs_[i].OnTouch(touch);
            if (tab_update.clicked) {
                Choose(i);
                return;
            }
            redraw |= tab_update.visual_changed;
        }
        if (play_update.clicked) TogglePlayback();
        if (redraw || play_update.clicked) Present();
    }

    void Choose(size_t i) {
        StopPlayback();
        Select(i);
        StartPlayback();
        Present();
    }

    void Select(size_t i) {
        if (i != selected_ || !base_pose_.valid()) {
            selected_ = i;
            LoadPhotos();
        }
        name_.SetText(bird().name);
        if (latin_.valid()) latin_.SetText(bird().latin_name);
        play_.SetStyle(PlayStyle()).value();
        for (size_t j = 0U; j < tabs_.size(); ++j) tabs_[j].SetStyle(TabStyle(j)).value();
        SetWaveform(bird().call, bird().call.duration_ms());
        RefreshPlayButton();
        DrawPlayback(-static_cast<float>(kLeadMs));
    }

    void SetWaveform(const Call& call, uint32_t duration_ms) {
        heights_.fill(0.0F);
        for (const Syllable& note : call.notes) {
            const uint32_t peak_ms = note.start_ms + note.duration_ms / 2U;
            const uint32_t i = math::Min<uint32_t>(peak_ms * kBarCount / duration_ms, kBarCount - 1U);
            heights_[i] = math::Max(heights_[i], note.level / 100.0F);
        }
        lit_bars_.reset();
    }

    void LoadPhotos() {
        if (base_pose_.valid()) {
            base_pose_.Destroy();
            head_.Destroy().value();
            // Commit the removals before dropping the last handles to the old
            // atlases. Orion may have room to decode only one bird at a time.
            photo_error_.SetText("正在加载照片");
            photo_error_.SetVisible(true);
            Present();
            for (Texture& sheet : sheets_) sheet.Reset();
        }
        displayed_pose_.reset();
        std::array<Texture, kPoseSheetCount> loaded;
        for (uint32_t i = 0U; i < kPoseSheetCount; ++i) {
            auto texture = app_.resources().LoadTexture(bird().poses[i], TextureScale::kNative);
            if (!texture || texture->height() % kPosesPerSheet != 0U) {
                photo_error_.SetText("照片不可用");
                photo_error_.SetVisible(true);
                return;
            }
            loaded[i] = std::move(*texture);
        }
        sheets_ = std::move(loaded);
        photo_error_.SetVisible(false);
        photo_source_ = PhotoSource();
        base_pose_ = photo_.CreateSprite(sheets_[0], layout_.photo, photo_source_).value();
        head_ = photo_.CreateContainer({.clip = HeadClip()}).value();
        lower_pose_ = head_.CreateSprite(sheets_[0], layout_.photo, photo_source_, 0U).value();
        upper_pose_ = head_.CreateSprite(sheets_[0], layout_.photo, photo_source_, 0U).value();
    }

    [[nodiscard]] Rect PhotoSource() const {
        const Rect photo = layout_.photo;
        const auto& sheet = sheets_[0];
        const int32_t w = static_cast<int32_t>(sheet.width());
        const int32_t h = static_cast<int32_t>(sheet.height() / kPosesPerSheet);
        const int32_t width = math::Min(w, h * photo.width / photo.height);
        const int32_t height = math::Min(h, w * photo.height / photo.width);
        return {(w - width) / 2, (h - height) * 33 / 100, width, height};
    }

    [[nodiscard]] Rect HeadClip() const {
        const Rect photo = layout_.photo;
        const Rect head = bird().head_crop;
        const auto x = [&](int32_t px) { return photo.x + (px - photo_source_.x) * photo.width / photo_source_.width; };
        const auto y = [&](int32_t py) {
            return photo.y + (py - photo_source_.y) * photo.height / photo_source_.height;
        };
        const int32_t left = x(head.x), top = y(head.y);
        return {left, top, x(head.x + head.width) - left, y(head.y + head.height) - top};
    }

    void SetPose(SpriteNode& sprite, uint32_t pose, uint8_t opacity) {
        sprite.SetVisible(opacity != 0U);
        if (opacity == 0U) return;
        const Texture& sheet = sheets_[pose / kPosesPerSheet];
        const int32_t row = static_cast<int32_t>((pose % kPosesPerSheet) * (sheet.height() / kPosesPerSheet));
        sprite.SetTexture(sheet);
        sprite.SetSource(photo_source_.translated(0, row));
        sprite.SetOpacity(opacity);
    }

    struct PoseFrame {
        uint32_t index;
        uint8_t blend;
        friend bool operator==(const PoseFrame&, const PoseFrame&) = default;
    };

    bool DrawPlayback(float elapsed_ms) {
        const float progress = math::Clamp(elapsed_ms / Song::kDurationMs, 0.0F, 1.0F);
        const uint16_t lit = static_cast<uint16_t>(progress * kBarCount);
        bool changed = false;
        if (base_pose_.valid()) {
            const float pose = (player_.active() ? BeakOpenness(player_.call(), elapsed_ms) : 0.0F) * (kPoseCount - 1U);
            const uint32_t first = static_cast<uint32_t>(pose);
            const uint8_t blend = static_cast<uint8_t>(math::RoundToInt(255.0F * (pose - first)));
            const PoseFrame frame{first, blend};
            if (displayed_pose_ != frame) {
                displayed_pose_ = frame;
                SetPose(lower_pose_, first, first != 0U ? 255U : 0U);
                SetPose(upper_pose_, first + 1U, blend);
                changed = true;
            }
        }
        if (lit_bars_ == lit) return changed;
        lit_bars_ = lit;
        const Rect wave = wave_bounds_;
        for (uint16_t i = 0U; i < kBarCount; ++i) {
            const int32_t height = 2 + math::RoundToInt(heights_[i] * (wave.height - 2));
            const int32_t x = wave.x + wave.width * i / kBarCount;
            const int32_t width = math::Max(1, wave.width * (i + 1) / kBarCount - wave.width * i / kBarCount - 2);
            wave_.SetInstance(i, {.destination = {x, wave.center_y() - height / 2, width, height},
                                  .color = i < lit ? bird().accent : kTrack});
        }
        return true;
    }

    void StartPlayback() {
        if (sample_rate_ == 0U) return;
        const uint32_t seed = 0x9e3779b9U * (static_cast<uint32_t>(selected_) + 1U) + play_counts_[selected_];
        playback_error_ = !player_.Start(app_.audio(), bird().call, sample_rate_, seed);
        if (player_.active()) {
            auto timer = app_.timers().Every(kAnimationPeriod);
            if (timer) {
                tick_.emplace(std::move(*timer));
                ++play_counts_[selected_];
                SetWaveform(player_.call(), Song::kDurationMs);
                DrawPlayback(-static_cast<float>(kLeadMs));
            } else {
                playback_error_ = true;
                player_.Stop();
            }
        }
        RefreshPlayButton();
    }

    void StopPlayback() {
        tick_.reset();
        player_.Stop();
        SetWaveform(bird().call, bird().call.duration_ms());
        RefreshPlayButton();
        DrawPlayback(-static_cast<float>(kLeadMs));
    }

    void TogglePlayback() {
        if (player_.active()) {
            StopPlayback();
        } else {
            StartPlayback();
        }
    }

    void RefreshPlayButton() {
        const char* text = "播放鸣叫";
        if (sample_rate_ == 0U)
            text = "音频不可用";
        else if (player_.active())
            text = "停止鸣叫";
        else if (playback_error_)
            text = "重试播放";
        play_.SetText(text).value();
    }

    void Present() { app_.renderer().Present(scene_).value(); }

    const Application& app_;
    Layout layout_;
    uint32_t sample_rate_;
    std::array<Texture, kPoseSheetCount> sheets_;
    Scene scene_;
    ContainerNode photo_;
    ContainerNode head_;
    Rect photo_source_;
    LabelNode photo_error_;
    SpriteNode base_pose_;
    SpriteNode lower_pose_;
    SpriteNode upper_pose_;
    LabelNode name_;
    LabelNode latin_;
    SpriteBatch wave_;
    Rect wave_bounds_;
    std::array<float, kBarCount> heights_{};
    std::optional<PoseFrame> displayed_pose_;
    std::optional<uint16_t> lit_bars_;
    ui::TextButton play_;
    std::array<ui::TextButton, kBirds.size()> tabs_;
    size_t selected_{};
    std::array<uint32_t, kBirds.size()> play_counts_{};
    CallPlayer player_;
    std::optional<Timer> tick_;
    bool playback_error_{};
};

}  // namespace
}  // namespace birdsong

int main() {
    micropixel::Application app;
    const auto screen = app.renderer().info();
    birdsong::Gallery gallery(app, screen);
    app.Run([&](const micropixel::Event& event) { return gallery.OnEvent(event); });
    return 0;
}
