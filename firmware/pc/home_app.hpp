// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <array>
#include <memory>
#include <vector>

#include "host/controller/app_hub.hpp"
#include "host/ui/lvgl/home_launcher.hpp"
#include "lvgl.h"
#include "media.hpp"
#include "portable_app.hpp"

namespace micropixel::pc {
class AppSessions;
struct HomeFonts {
    const lv_font_t *clock{}, *temperature{}, *body{}, *value{};
};
// Host system application. All methods run on the UI thread under the LVGL lock.
class HomeApp final {
   public:
    HomeApp(std::vector<std::unique_ptr<PortableApp>>& apps, MediaPlayer& media, SdlAudio& audio,
            AppSessions* sessions = nullptr, HomeFonts fonts = {});
    ~HomeApp();
    void Show(int width, int height);
    void Hide();
    void Update();
    void Back();
    void ShowLauncher(bool show);
    bool LauncherVisible() const;
    void SetRunning(const PortableApp* app);
    void SetMedia(MediaPlayer& media) { media_ = &media; }
    bool Visible() const { return root_ != nullptr; }
    int requested{-1};
    int stop_requested{-1};
    bool market_requested{}, music_requested{}, resume_requested{}, close_requested{};

   private:
    static void Action(lv_event_t*);
    static void WidgetEvent(lv_event_t*);
    void UpdateWidgets();
    void SendWidget(const host::WidgetSnapshot&, uint16_t type, uint32_t value);
    std::vector<std::unique_ptr<PortableApp>>& apps_;
    MediaPlayer* media_;
    SdlAudio& audio_;
    AppSessions* sessions_{};
    const PortableApp* running_{};
    HomeFonts fonts_{};
    host::HomeLauncher launcher_;
    lv_obj_t *root_{}, *running_title_{}, *status_{}, *resume_{}, *pause_{}, *close_{};
    int32_t scroll_y_{};
    int64_t updated_at_{};
    int width_{}, height_{};
    lv_obj_t *catalog_overlay_{}, *weather_city_{}, *weather_value_{}, *weather_condition_{}, *date_{}, *time_{},
        *alarm_time_{}, *agenda_title_{}, *agenda_subtitle_{}, *weather_refresh_{}, *next_{}, *weather_icon_{};
    std::vector<uint8_t> weather_pixels_;
    lv_image_dsc_t weather_image_{};
    lv_obj_t *alarm_subtitle_{}, *apps_count_{}, *pause_icon_{};
    lv_obj_t* Icon(lv_obj_t* parent, int x, int y, int size, unsigned symbol);
    uint64_t clock_second_{UINT64_MAX};
    std::array<host::WidgetSnapshot, 8> widgets_{};
    std::array<bool, 8> widget_valid_{};
    std::array<uint32_t, 8> logged_revision_{};
    std::array<bool, 8> logged_online_{};
    uint32_t media_widget_{UINT32_MAX}, weather_widget_{UINT32_MAX}, clock_widget_{UINT32_MAX}, widget_ticket_{},
        pending_value_{};
    uint16_t pending_type_{};
    void OpenClock(uint32_t page);
    void UpdateClock();
};
}  // namespace micropixel::pc
