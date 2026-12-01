// SPDX-License-Identifier: Apache-2.0
#include "orion_home.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

#include "bflb_common.h"
#include "bflb_mtimer.h"
#include "bflb_uart.h"
#include "display/orion_font.hpp"
#include "freertos/task.h"
#include "host/controller/media_widgets.hpp"
#include "host/ui/lvgl/home_app_icons.hpp"
#include "host/ui/lvgl/home_layout.hpp"
#include "lv_port_disp.h"
#include "mm.h"
#include "runtime/abi/weather_endpoint.hpp"
#include "runtime/graphics/guest_panel.hpp"
#include "sdk/calendar.hpp"
#include "sdk/ui/material_icons_data.hpp"

extern "C" {
#include "lcd.h"
}

static_assert(LCD_INTERFACE_TYPE == LCD_INTERFACE_DSI, "An Orion LCD config must select a MIPI DSI panel");
static_assert(LCD_W == 480 && LCD_H == 480, "An Orion LCD config must select a 480 x 480 panel");
static_assert(LCD_COLOR_DEPTH == LV_COLOR_DEPTH, "The panel framebuffer format must match LVGL");

LV_FONT_DECLARE(font_orion_clock)
LV_FONT_DECLARE(font_orion_temperature)
LV_FONT_DECLARE(font_orion_home)

namespace micropixel::bouffalo {
namespace art = ui::material_art;

namespace {

constexpr uint32_t kWeatherSymbols = unsigned(art::Symbol::Unavailable) + 1;
constexpr unsigned kSmallIcon = 22, kWeatherIcon = 36, kControlIcon = 18;

template <unsigned Size>
struct IconTile final {
    std::array<uint8_t, Size * Size * 4> pixels;
    lv_image_dsc_t image;

    void Load(std::span<const uint8_t> original, unsigned symbol) {
        const unsigned top = symbol / art::Columns * art::Cell;
        const unsigned left = symbol % art::Columns * art::Cell;
        for (unsigned y = 0; y < Size; ++y) {
            const unsigned source_y = top + (2 * y + 1) * art::Cell / (2 * Size);
            for (unsigned x = 0; x < Size; ++x) {
                const unsigned source_x = left + (2 * x + 1) * art::Cell / (2 * Size);
                std::memcpy(pixels.data() + (y * Size + x) * 4,
                            original.data() + (source_y * art::Width + source_x) * 4, 4);
            }
        }
        image = {.header = {.magic = LV_IMAGE_HEADER_MAGIC,
                            .cf = LV_COLOR_FORMAT_ARGB8888,
                            .w = Size,
                            .h = Size,
                            .stride = Size * 4},
                 .data_size = pixels.size(),
                 .data = pixels.data()};
    }
};

}  // namespace

struct OrionHome::IconStorage final {
    std::array<IconTile<kSmallIcon>, art::SymbolCount> small;
    std::array<IconTile<kWeatherIcon>, kWeatherSymbols> weather;
    IconTile<kControlIcon> play, pause, next;
};

namespace {

namespace layout = host::home_layout;
std::atomic<uint32_t> scanout_frames;
void FrameReceived() { scanout_frames.fetch_add(1U, std::memory_order_relaxed); }

constexpr int Scale(int value) { return value * LCD_W / layout::kExtent; }
constexpr int DesignPixels(int value) { return value * layout::kExtent / LCD_W; }

void Panel(lv_obj_t* object, layout::Bounds bounds, uint32_t color, int radius = 20) {
    host::HomeShellStyle{LCD_W}.Panel(object, bounds, color, radius);
}

lv_obj_t* Label(lv_obj_t* parent, int x, int y, int width, const char* text, uint32_t color = layout::kText,
                const lv_font_t* font = nullptr) {
    return host::HomeShellStyle{LCD_W, font ? font : &font_orion_home}.Label(parent, {x, y, width, 0}, text, color);
}

lv_obj_t* Card(lv_obj_t* parent, layout::Bounds bounds, const char* title) {
    auto* card = lv_button_create(parent);
    Panel(card, bounds, layout::kSurface, 27);
    if (*title) Label(card, 24, 21, 279, title, layout::kMuted);
    return card;
}

lv_obj_t* Label(lv_obj_t* parent, layout::Bounds bounds, const char* text, uint32_t color,
                const lv_font_t* font = nullptr) {
    return Label(parent, bounds.x, bounds.y, bounds.width, text, color, font);
}

void TimeLabel(lv_obj_t* label, uint64_t utc, int32_t offset) {
    const auto minutes = utc ? calendar::LocalSeconds(utc, offset) / 60 % 1440 : 0;
    if (utc) {
        lv_label_set_text_fmt(label, "%02u:%02u", static_cast<unsigned>(minutes / 60),
                              static_cast<unsigned>(minutes % 60));
    } else {
        lv_label_set_text_static(label, "--:--");
    }
}

}  // namespace

bool OrionHome::InitializeIcons() {
    auto* storage = static_cast<IconStorage*>(kmalloc(sizeof(IconStorage), MM_FLAG_HEAP_PSRAM_0 | MM_FLAG_ALIGN_8BYTE));
    if (!storage) return false;
    constexpr size_t bytes = art::Width * art::Height * 4;
    auto* original = static_cast<uint8_t*>(kmalloc(bytes, MM_FLAG_HEAP_PSRAM_0 | MM_FLAG_ALIGN_8BYTE));
    if (!original || !art::Expand({original, bytes})) {
        kfree(original);
        kfree(storage);
        return false;
    }
    icons_ = std::construct_at(storage);
    const std::span<const uint8_t> atlas(original, bytes);
    for (unsigned i = 0; i < icons_->small.size(); ++i) icons_->small[i].Load(atlas, i);
    for (unsigned i = 0; i < icons_->weather.size(); ++i) icons_->weather[i].Load(atlas, i);
    icons_->play.Load(atlas, unsigned(art::Symbol::Play));
    icons_->pause.Load(atlas, unsigned(art::Symbol::Pause));
    icons_->next.Load(atlas, unsigned(art::Symbol::Next));
    kfree(original);
    return true;
}

lv_obj_t* OrionHome::Icon(lv_obj_t* parent, int x, int y, int size, unsigned index) {
    auto* image = lv_image_create(parent);
    const lv_image_dsc_t* source = &icons_->small[index].image;
    if (Scale(size) == kWeatherIcon)
        source = &icons_->weather[index].image;
    else if (Scale(size) == kControlIcon) {
        if (index == unsigned(art::Symbol::Play)) source = &icons_->play.image;
        if (index == unsigned(art::Symbol::Pause)) source = &icons_->pause.image;
        if (index == unsigned(art::Symbol::Next)) source = &icons_->next.image;
    }
    lv_image_set_src(image, source);
    lv_obj_set_pos(image, Scale(x), Scale(y));
    lv_obj_remove_flag(image, LV_OBJ_FLAG_CLICKABLE);
    return image;
}

bool OrionHome::Initialize(Callbacks callbacks) {
    callbacks_ = callbacks;
    lv_init();
    lv_tick_set_cb([] { return static_cast<uint32_t>(bflb_mtimer_get_time_ms()); });
    display_ = lv_port_disp_init();
    if (!display_) return false;
    lcd_frame_callback_register(FRAME_INT_TYPE_CYCLE, FrameReceived);
    const uint64_t deadline = bflb_mtimer_get_time_ms() + 250U;
    while (!Frames() && bflb_mtimer_get_time_ms() < deadline) vTaskDelay(pdMS_TO_TICKS(5));
    if (!Frames()) {
        std::puts("Orion display scanout did not start");
        return false;
    }

    if (touch_.Initialize(LCD_W, LCD_H)) {
        auto* pointer = lv_indev_create();
        lv_indev_set_display(pointer, display_);
        lv_indev_set_type(pointer, LV_INDEV_TYPE_POINTER);
        lv_indev_set_user_data(pointer, this);
        lv_indev_set_read_cb(pointer, ReadTouch);
    } else {
        std::puts("Orion touch initialization failed");
    }

    if (!InitializeIcons()) return false;
    home_ = lv_display_get_screen_active(display_);
    guest_ = lv_obj_create(nullptr);
    lv_obj_remove_style_all(guest_);
    lv_obj_set_flag(guest_, LV_OBJ_FLAG_SCROLLABLE, false);
    lv_obj_set_style_bg_color(guest_, lv_color_hex(layout::kBg), 0);
    lv_obj_set_style_bg_opa(guest_, LV_OPA_COVER, 0);
    auto* back = lv_label_create(guest_);
    Panel(back,
          {0, DesignPixels(GuestPanel::kContentHeight), layout::kExtent, DesignPixels(GuestPanel::kNavigationHeight)},
          layout::kSurface, 0);
    lv_obj_add_flag(back, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(back, lv_color_hex(layout::kRaised), LV_STATE_PRESSED);
    const auto* font = GuestPanel::Font(MICROPIXEL_SYSTEM_FONT_SMALL);
    lv_obj_set_style_pad_top(back, (GuestPanel::kNavigationHeight - font->line_height) / 2, 0);
    lv_obj_set_style_text_align(back, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(back, lv_color_hex(layout::kAmber), 0);
    lv_obj_set_style_text_font(back, font, 0);
    lv_label_set_text_static(back, LV_SYMBOL_LEFT "  返回上一页");
    lv_obj_add_event_cb(back, Back, LV_EVENT_CLICKED, this);

    Panel(home_, {0, 0, layout::kExtent, layout::kExtent}, layout::kBg, 0);
    lv_obj_set_style_text_font(home_, &font_orion_home, 0);

    auto* hero = lv_obj_create(home_);
    Panel(hero, layout::kHero, layout::kHeroStart, 30);
    lv_obj_set_style_bg_grad_color(hero, lv_color_hex(layout::kHeroEnd), 0);
    lv_obj_set_style_bg_grad_dir(hero, LV_GRAD_DIR_HOR, 0);

    clock_card_ = Card(home_, layout::kClock, "");
    lv_obj_set_style_bg_opa(clock_card_, LV_OPA_TRANSP, 0);
    time_ = Label(home_, 54, 122, 430, "--:--", layout::kText, &font_orion_clock);
    date_ = Label(home_, layout::kClockDate, "请同步时间", layout::kMuted);

    weather_card_ = Card(home_, layout::kWeather, "");
    lv_obj_set_style_bg_opa(weather_card_, LV_OPA_TRANSP, 0);
    weather_city_ = Label(home_, layout::kWeatherCity, "天气", layout::kMuted);
    weather_value_ = Label(home_, 504, 163, 180, "--°", layout::kText, &font_orion_temperature);
    weather_condition_ = Label(home_, layout::kWeatherCondition, "等待天气更新", layout::kMuted);
    weather_icon_ = Icon(home_, layout::kWeatherIcon.x, layout::kWeatherIcon.y, layout::kWeatherIcon.width,
                         unsigned(art::Symbol::Unavailable));
    weather_button_ = Card(home_, layout::kRefresh, "");
    lv_obj_set_style_bg_opa(weather_button_, LV_OPA_TRANSP, 0);
    Icon(weather_button_, 25, 20, 34, unsigned(art::Symbol::Refresh));

    const auto& icon = layout::kCardIcon;
    const auto* card_font = &OrionFontFallback();
    const auto make_shortcut = [&](layout::Bounds bounds, const char* category, const char* title,
                                   std::string_view app_id) {
        auto* card = Card(home_, bounds, "");
        Label(card, 24, 21, 220, category, layout::kMuted, card_font);
        Icon(card, icon.x, icon.y, icon.width, unsigned(host::HomeAppIcon(app_id)));
        Label(card, 24, 69, 279, title, layout::kText, card_font);
        auto* status = Label(card, 24, 137, 279, "未安装", layout::kMuted, card_font);
        lv_obj_add_state(card, LV_STATE_DISABLED);
        return Shortcut{card, status};
    };
    light_shortcut_ = make_shortcut(layout::kAlarm, "灯光", "全屋灯光", "micropixel.light-sequence");
    ac_shortcut_ = make_shortcut(layout::kAgenda, "空调", "中央空调控制器", "micropixel.central-ac");

    music_card_ = Card(home_, layout::kMusic, "");
    Label(music_card_, 24, 17, 279, "音乐", layout::kMuted, card_font);
    music_title_ = Label(music_card_, 24, 51, 279, "网易云音乐", layout::kText, card_font);
    lv_obj_set_height(music_title_, Scale(36));
    music_status_ = Label(music_card_, 24, 127, 106, "选择音乐", layout::kMuted);
    auto* transport = lv_obj_create(music_card_);
    Panel(transport, layout::kTransport, layout::kRaised, 20);
    lv_obj_remove_flag(transport, LV_OBJ_FLAG_CLICKABLE);
    music_play_ = Card(music_card_, {135, 84, 84, 84}, "");
    music_next_ = Card(music_card_, {219, 84, 84, 84}, "");
    for (auto* button : {music_play_, music_next_}) {
        lv_obj_set_style_bg_opa(button, LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_opa(button, LV_OPA_TRANSP, LV_STATE_DISABLED);
        lv_obj_add_state(button, LV_STATE_DISABLED);
    }
    music_play_background_ = lv_obj_create(music_play_);
    Panel(music_play_background_, {10, 18, 64, 48}, 0x78695c, 16);
    lv_obj_remove_flag(music_play_background_, LV_OBJ_FLAG_CLICKABLE);
    music_play_icon_ = Icon(music_play_, 28, 28, 28, unsigned(art::Symbol::Play));
    lv_obj_set_style_image_recolor(music_play_icon_, lv_color_hex(0x1a1305), 0);
    lv_obj_set_style_image_recolor_opa(music_play_icon_, LV_OPA_COVER, 0);
    lv_obj_set_style_image_opa(music_play_icon_, LV_OPA_40, 0);
    music_next_icon_ = Icon(music_next_, 28, 28, 28, unsigned(art::Symbol::Next));
    lv_obj_set_style_image_opa(music_next_icon_, LV_OPA_40, 0);
    lv_obj_add_event_cb(music_play_, TogglePlayback, LV_EVENT_SHORT_CLICKED, this);
    lv_obj_add_event_cb(music_next_, NextTrack, LV_EVENT_SHORT_CLICKED, this);
    auto* apps_card = Card(home_, layout::kApps, "应用");
    Icon(apps_card, icon.x, icon.y, icon.width, unsigned(art::Symbol::Apps));
    count_ = Label(apps_card, 24, 68, 279, "0", layout::kText, &lv_font_montserrat_32);
    Label(apps_card, 24, 137, 279, "全部应用", layout::kMuted);
    lv_obj_add_event_cb(apps_card, ToggleCatalog, LV_EVENT_SHORT_CLICKED, this);
    Panel(lv_obj_create(home_), layout::kPageIndicator, layout::kAmber, 5);
    auto* catalog_page = lv_obj_create(home_);
    Panel(catalog_page, layout::kCatalogIndicator, 0x3a4248, 4);
    lv_obj_set_ext_click_area(catalog_page, Scale(23));
    lv_obj_add_event_cb(catalog_page, ToggleCatalog, LV_EVENT_SHORT_CLICKED, this);
    catalog_overlay_ = lv_obj_create(home_);
    Panel(catalog_overlay_, {0, 0, layout::kExtent, layout::kExtent}, layout::kBg, 0);
    Label(catalog_overlay_, layout::kLauncherTitle, "全部应用", layout::kText);
    auto* back_to_home = Card(catalog_overlay_, layout::kLauncherBack, "");
    Icon(back_to_home, 25, 18, 34, unsigned(art::Symbol::Close));
    lv_obj_add_event_cb(back_to_home, ToggleCatalog, LV_EVENT_SHORT_CLICKED, this);

    launcher_.Create(
        catalog_overlay_, LCD_W, &OrionFontFallback(),
        [](void* context, uint32_t app) { static_cast<OrionHome*>(context)->OpenApp(app); },
        [](void* context, lv_obj_t* parent, int x, int y, int size, unsigned symbol) {
            static_cast<OrionHome*>(context)->Icon(parent, x, y, size, symbol);
        },
        this);
    const host::HomeShellStyle style{LCD_W, &OrionFontFallback()};
    close_ = style.Button(catalog_overlay_, layout::kLauncherCloseApp, "关闭当前应用", CloseApp, this);
    lv_obj_set_flag(catalog_overlay_, LV_OBJ_FLAG_HIDDEN, true);
    if (callbacks_.manage) InitializeManagement();

    auto* top = lv_display_get_layer_top(display_);
    controls_.Create(top, LCD_W, LCD_H, &OrionFontFallback(), 70, callbacks_.volume, callbacks_.context,
                     callbacks_.settings);
    launch_feedback_.Create(top, LCD_W, LCD_H, &OrionFontFallback());
    InitializeAlarm();

    lv_timer_handler();
#if defined(LCD_BACKLIGHT_EN) && LCD_BACKLIGHT_EN
    lcd_backlight_toggle(true);
#endif
    std::puts("MicroPixel Orion Home configured for 480 x 480");
    return true;
}

void OrionHome::InitializeManagement() {
    const host::HomeShellStyle style{LCD_W, &OrionFontFallback()};
    style.Button(catalog_overlay_, layout::kLauncherAction, "应用管理", OpenManagement, this);

    manage_ = lv_obj_create(home_);
    Panel(manage_, {0, 0, layout::kExtent, layout::kExtent}, layout::kBg, 0);
    Label(manage_, layout::kLauncherTitle, "应用管理", layout::kText, &OrionFontFallback());
    auto* close = Card(manage_, layout::kLauncherBack, "");
    Icon(close, 25, 18, 34, unsigned(art::Symbol::Close));
    lv_obj_add_event_cb(close, CloseManagement, LV_EVENT_SHORT_CLICKED, this);
    manage_space_ = Label(manage_, 24, 135, 580, "", layout::kMuted, &OrionFontFallback());
    manage_status_ = Label(manage_, 24, 183, 672, "", layout::kText, &OrionFontFallback());
    confirm_ = Card(manage_, {24, 219, 142, 60}, "");
    Label(confirm_, 19, 15, 110, "确认", layout::kText, &OrionFontFallback());
    lv_obj_add_event_cb(confirm_, ConfirmManagement, LV_EVENT_SHORT_CLICKED, this);
    cancel_ = Card(manage_, {182, 219, 142, 60}, "");
    Label(cancel_, 19, 15, 110, "取消", layout::kText, &OrionFontFallback());
    lv_obj_add_event_cb(cancel_, CancelManagement, LV_EVENT_SHORT_CLICKED, this);

    managed_apps_ = lv_obj_create(manage_);
    Panel(managed_apps_, {24, 294, 672, 401}, layout::kBg, 0);
    lv_obj_add_flag(managed_apps_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(managed_apps_, LV_DIR_VER);
    lv_obj_add_flag(manage_, LV_OBJ_FLAG_HIDDEN);
    ManageStatus("通过 UART 导入 Bundle 以安装或升级", false, false);
}

void OrionHome::ClearApps() {
    if (!catalog_overlay_) return;
    launcher_.Clear();
    for (auto* card : {clock_card_, weather_card_, weather_button_, music_card_}) lv_obj_remove_event_cb(card, Launch);
    for (const auto& shortcut : {light_shortcut_, ac_shortcut_}) {
        lv_obj_remove_event_cb(shortcut.card, Launch);
        lv_obj_add_state(shortcut.card, LV_STATE_DISABLED);
        lv_obj_remove_flag(shortcut.status, LV_OBJ_FLAG_HIDDEN);
    }
    lv_label_set_text_static(count_, "0");
    if (managed_apps_) lv_obj_clean(managed_apps_);
    managed_count_ = 0;
}

void OrionHome::AddManagedApp(uint32_t index, const char* title, const char* version) {
    if (!managed_apps_) return;
    auto* row = lv_obj_create(managed_apps_);
    Panel(row, {0, static_cast<int>(managed_count_++ * 94), 672, 85}, layout::kSurface, 16);
    Label(row, 18, 10, 483, title, layout::kText, &OrionFontFallback());
    Label(row, 18, 44, 483, version, layout::kMuted);
    auto* remove = Card(row, {515, 12, 140, 62}, "");
    Label(remove, 22, 16, 96, "卸载", layout::kText, &OrionFontFallback());
    lv_obj_add_event_cb(remove, RemoveManagedApp, LV_EVENT_SHORT_CLICKED, &apps_[index]);
}

void OrionHome::ManageStatus(const char* text, bool confirm, bool cancel) {
    if (!manage_status_) return;
    lv_label_set_text(manage_status_, text);
    lv_obj_set_flag(confirm_, LV_OBJ_FLAG_HIDDEN, !confirm);
    lv_obj_set_flag(cancel_, LV_OBJ_FLAG_HIDDEN, !cancel);
}

void OrionHome::ManageSpace(uint32_t count, uint32_t limit, size_t free_bytes) {
    if (manage_space_)
        lv_label_set_text_fmt(manage_space_, "%lu / %lu 个应用  ·  剩余约 %lu KiB", static_cast<unsigned long>(count),
                              static_cast<unsigned long>(limit), static_cast<unsigned long>(free_bytes / 1024));
}

void OrionHome::OpenManagement(lv_event_t* event) {
    auto& home = *static_cast<OrionHome*>(lv_event_get_user_data(event));
    lv_obj_remove_flag(home.manage_, LV_OBJ_FLAG_HIDDEN);
    home.callbacks_.manage(home.callbacks_.context, ManageAction::kOpen, 0);
}

void OrionHome::CloseManagement(lv_event_t* event) {
    auto& home = *static_cast<OrionHome*>(lv_event_get_user_data(event));
    lv_obj_add_flag(home.manage_, LV_OBJ_FLAG_HIDDEN);
}

void OrionHome::RemoveManagedApp(lv_event_t* event) {
    auto& tile = *static_cast<AppTile*>(lv_event_get_user_data(event));
    const auto& callbacks = tile.owner->callbacks_;
    callbacks.manage(callbacks.context, ManageAction::kRemove, tile.app);
}

void OrionHome::ConfirmManagement(lv_event_t* event) {
    const auto& callbacks = static_cast<OrionHome*>(lv_event_get_user_data(event))->callbacks_;
    callbacks.manage(callbacks.context, ManageAction::kConfirm, 0);
}

void OrionHome::CancelManagement(lv_event_t* event) {
    const auto& callbacks = static_cast<OrionHome*>(lv_event_get_user_data(event))->callbacks_;
    callbacks.manage(callbacks.context, ManageAction::kCancel, 0);
}

void OrionHome::Bind(lv_obj_t* object, AppTile& app) {
    lv_obj_add_event_cb(object, Launch, LV_EVENT_SHORT_CLICKED, &app);
}

void OrionHome::BindShortcut(const Shortcut& shortcut, AppTile& app) {
    Bind(shortcut.card, app);
    lv_obj_remove_state(shortcut.card, LV_STATE_DISABLED);
    lv_obj_add_flag(shortcut.status, LV_OBJ_FLAG_HIDDEN);
}

void OrionHome::AddApp(uint32_t index, const char* title, std::string_view app_id, HomeAppRole role) {
    if (!catalog_overlay_ || index >= apps_.size()) return;
    auto& entry = apps_[index];
    entry = {this, index};
    launcher_.Add(index, title, unsigned(host::HomeAppIcon(app_id)));
    lv_label_set_text_fmt(count_, "%u", static_cast<unsigned>(launcher_.Count()));

    switch (role) {
        case HomeAppRole::kClock:
            Bind(clock_card_, entry);
            break;
        case HomeAppRole::kWeather:
            Bind(weather_card_, entry);
            Bind(weather_button_, entry);
            break;
        case HomeAppRole::kMusic:
            Bind(music_card_, entry);
            break;
        case HomeAppRole::kLightSequence:
            BindShortcut(light_shortcut_, entry);
            break;
        case HomeAppRole::kCentralAc:
            BindShortcut(ac_shortcut_, entry);
            break;
        default:
            break;
    }
}

void OrionHome::Update(const micropixel_wall_time_t& wall, const host::ManagerSnapshot& snapshot, bool launch_queued,
                       bool wifi_online, bool settings_available, bool ringing) {
    launcher_.Update(snapshot);
    if (snapshot.foreground >= 0) last_app_ = snapshot.foreground;
    const bool can_close = last_app_ >= 0 && (snapshot.apps[last_app_].state == host::AppState::kRunning ||
                                              snapshot.apps[last_app_].state == host::AppState::kSuspended);
    lv_obj_set_state(close_, LV_STATE_DISABLED, !can_close);
    launch_feedback_.Update(snapshot, launch_queued);
    if (ringing || launch_feedback_.Visible()) controls_.Show(false);
    controls_.Update(snapshot.foreground < 0 && !ringing, wall, wifi_online ? "Wi-Fi 在线" : "Wi-Fi 离线");
    controls_.SetSettingsAvailable(settings_available);
    if (!ringing) launch_feedback_.Raise();
    if ((ringing || launch_feedback_.Visible()) && front_pressed_ && touch_route_ == TouchRoute::kGuest) {
        callbacks_.cancel_touch(callbacks_.context);
        touch_route_ = TouchRoute::kIgnored;
    }
    lv_obj_set_flag(alarm_, LV_OBJ_FLAG_HIDDEN, !ringing);
    if (ringing) {
        lv_obj_move_foreground(alarm_);
        lv_obj_set_state(alarm_pause_, LV_STATE_DISABLED,
                         !music_online_ || !(music_.data.flags & MICROPIXEL_WIDGET_PLAYING) || music_pending_);
    }
    const uint64_t minute = wall.valid ? wall.utc / 60 : 0;
    if (last_minute_ != minute || last_offset_ != wall.offset_minutes) {
        last_minute_ = minute;
        last_offset_ = wall.offset_minutes;
        TimeLabel(time_, wall.utc, wall.offset_minutes);
        if (wall.valid) {
            const auto day = calendar::LocalDate(wall.utc, wall.offset_minutes);
            constexpr const char* kWeekday[] = {"周一", "周二", "周三", "周四", "周五", "周六", "周日"};
            lv_label_set_text_fmt(date_, "%u月%u日  %s", day.month, day.day, kWeekday[calendar::Weekday(day)]);
        } else {
            lv_label_set_text_static(date_, "请同步时间");
        }
    }
}

void OrionHome::UpdateWeather(const WeatherState& state) {
    if (!state.Read(weather_, weather_revision_)) return;
    lv_label_set_text(weather_city_, weather_.title);
    if (weather_.updated_utc) {
        const auto tenths = std::abs(weather_.value % 10);
        if (tenths)
            lv_label_set_text_fmt(weather_value_, "%s%d.%d°", weather_.value < 0 && weather_.value > -10 ? "-" : "",
                                  weather_.value / 10, tenths);
        else
            lv_label_set_text_fmt(weather_value_, "%d°", weather_.value / 10);
    } else {
        lv_label_set_text_static(weather_value_, "--°");
    }
    const char* separator = std::strstr(weather_.subtitle, "·");
    lv_label_set_text(weather_condition_, (weather_.flags & MICROPIXEL_WIDGET_ERROR) ? "刷新失败 · 显示上次天气"
                                          : !weather_.updated_utc ? "等待天气更新"
                                          : separator             ? separator + sizeof("·") - 1
                                                                  : weather_.subtitle);
    const unsigned icon = weather_.updated_utc ? art::Index(weather_.auxiliary) : unsigned(art::Symbol::Unavailable);
    lv_image_set_src(weather_icon_, &icons_->weather[icon].image);
}

void OrionHome::UpdateMusic(MediaWidgets& widgets) {
    bool pending{};
    if (!widgets.Read(music_, pending)) return;
    if (music_revision_ == music_.revision && music_online_ == music_.online && music_pending_ == pending) return;
    music_revision_ = music_.revision;
    music_online_ = music_.online;
    music_pending_ = pending;
    const bool has_track = music_.data.value != 0 || music_.data.auxiliary != 0;
    const bool playing = music_online_ && (music_.data.flags & MICROPIXEL_WIDGET_PLAYING);
    const bool active = music_online_ && has_track && !pending;
    lv_label_set_text(music_title_, music_.data.title);
    lv_label_set_text_static(music_status_, !music_online_ ? "应用已停止"
                                            : playing      ? "正在播放"
                                            : has_track    ? "已暂停"
                                                           : "选择音乐");
    lv_image_set_src(music_play_icon_, playing ? &icons_->pause.image : &icons_->play.image);
    lv_obj_set_state(music_play_, LV_STATE_DISABLED, !active);
    lv_obj_set_state(music_next_, LV_STATE_DISABLED, !active);
    lv_obj_set_style_bg_color(music_play_background_, lv_color_hex(active ? layout::kAmber : 0x78695c), 0);
    lv_obj_set_style_image_opa(music_play_icon_, active ? LV_OPA_COVER : LV_OPA_40, 0);
    lv_obj_set_style_image_opa(music_next_icon_, active ? LV_OPA_COVER : LV_OPA_40, 0);
}

void OrionHome::TogglePlayback(lv_event_t* event) {
    auto& home = *static_cast<OrionHome*>(lv_event_get_user_data(event));
    home.callbacks_.media_action(home.callbacks_.context, home.music_, MICROPIXEL_ACTION_SET_PLAYING,
                                 !(home.music_.data.flags & MICROPIXEL_WIDGET_PLAYING));
}

void OrionHome::NextTrack(lv_event_t* event) {
    auto& home = *static_cast<OrionHome*>(lv_event_get_user_data(event));
    home.callbacks_.media_action(home.callbacks_.context, home.music_, MICROPIXEL_ACTION_NEXT_TRACK, 0);
}

void OrionHome::OpenApp(uint32_t app) {
    if (!launch_feedback_.Pending()) callbacks_.launch(callbacks_.context, app);
}

void OrionHome::Launch(lv_event_t* event) {
    auto& tile = *static_cast<AppTile*>(lv_event_get_user_data(event));
    tile.owner->OpenApp(tile.app);
}

void OrionHome::Back(lv_event_t* event) {
    auto& home = *static_cast<OrionHome*>(lv_event_get_user_data(event));
    home.callbacks_.back(home.callbacks_.context);
}

void OrionHome::ToggleCatalog(lv_event_t* event) {
    auto& home = *static_cast<OrionHome*>(lv_event_get_user_data(event));
    lv_obj_set_flag(home.catalog_overlay_, LV_OBJ_FLAG_HIDDEN,
                    !lv_obj_has_flag(home.catalog_overlay_, LV_OBJ_FLAG_HIDDEN));
}

void OrionHome::CloseApp(lv_event_t* event) {
    auto& home = *static_cast<OrionHome*>(lv_event_get_user_data(event));
    if (home.last_app_ >= 0) home.callbacks_.stop(home.callbacks_.context, home.last_app_);
}

void OrionHome::InitializeAlarm() {
    const host::HomeShellStyle style{LCD_W, &OrionFontFallback()};
    alarm_ = lv_obj_create(lv_display_get_layer_top(display_));
    style.Panel(alarm_, {0, 0, layout::kExtent, layout::kExtent}, 0x292017, 0);
    lv_obj_set_flag(alarm_, LV_OBJ_FLAG_CLICKABLE, true);
    style.Label(alarm_, {24, 180, 672, 0}, "闹钟提醒", layout::kAmber, LV_TEXT_ALIGN_CENTER);
    style.Label(alarm_, {24, 262, 672, 0}, "到时间了", layout::kText, LV_TEXT_ALIGN_CENTER);
    style.Button(alarm_, {24, 568, 324, 100}, "停止响铃", StopAlarm, this);
    alarm_pause_ = style.Button(alarm_, {372, 568, 324, 100}, "暂停音乐", TogglePlayback, this);
    lv_obj_set_flag(alarm_, LV_OBJ_FLAG_HIDDEN, true);
}

void OrionHome::StopAlarm(lv_event_t* event) {
    auto& home = *static_cast<OrionHome*>(lv_event_get_user_data(event));
    home.callbacks_.stop_alarm(home.callbacks_.context);
}

void OrionHome::ReadTouch(lv_indev_t* pointer, lv_indev_data_t* data) {
    auto& home = *static_cast<OrionHome*>(lv_indev_get_user_data(pointer));
    const auto touch = home.touch_.Poll();
    const bool showing_guest = lv_display_get_screen_active(home.display_) == home.guest_;
    const bool modal = home.controls_.Visible() || home.launch_feedback_.Visible() ||
                       !lv_obj_has_flag(home.alarm_, LV_OBJ_FLAG_HIDDEN);
    if (touch.pressed && !home.front_pressed_) {
        const bool keyboard =
            showing_guest && home.text_panel_ && !lv_obj_has_flag(home.text_panel_, LV_OBJ_FLAG_HIDDEN);
        if (modal) {
            home.touch_route_ = TouchRoute::kModal;
        } else if ((!keyboard || touch.y >= static_cast<int32_t>(GuestPanel::kContentHeight)) &&
                   home.gesture_.Begin(touch.x, touch.y, LCD_W, LCD_H, showing_guest)) {
            home.touch_route_ = TouchRoute::kReserved;
        } else if (!showing_guest) {
            home.touch_route_ = TouchRoute::kHome;
        } else if (touch.y >= static_cast<int32_t>(GuestPanel::kContentHeight)) {
            home.touch_route_ = TouchRoute::kNavigation;
        } else {
            home.touch_route_ = keyboard ? TouchRoute::kKeyboard : TouchRoute::kGuest;
        }
    }
    if (home.touch_route_ == TouchRoute::kReserved && touch.pressed) {
        const auto action = home.gesture_.Move(touch.x, touch.y);
        if (action == host::HomeGesture::Action::kControls) home.controls_.Show(true);
        if (action == host::HomeGesture::Action::kHome) home.callbacks_.home(home.callbacks_.context);
    }
    if (!touch.pressed) home.gesture_.End();

    if (showing_guest && !modal && home.touch_route_ == TouchRoute::kGuest && (touch.pressed || home.front_pressed_)) {
        const int32_t y = std::min(touch.y, static_cast<int32_t>(GuestPanel::kContentHeight - 1));
        home.callbacks_.touch(home.callbacks_.context, touch.x, y, touch.pressed);
    }
    const bool host_pressed =
        touch.pressed &&
        (modal ? home.touch_route_ == TouchRoute::kModal
               : home.touch_route_ == TouchRoute::kKeyboard ||
                     home.touch_route_ == (showing_guest ? TouchRoute::kNavigation : TouchRoute::kHome));
    home.front_pressed_ = touch.pressed;
    data->point = {touch.x, touch.y};
    data->state = host_pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

void OrionHome::KeyboardAction(lv_event_t* event) {
    auto& home = *static_cast<OrionHome*>(lv_event_get_user_data(event));
    if (lv_event_get_code(event) == LV_EVENT_CANCEL) {
        home.callbacks_.back(home.callbacks_.context);
        return;
    }
    const char* text = lv_textarea_get_text(home.text_area_);
    if (home.callbacks_.submit_text(home.callbacks_.context, text)) home.ShowKeyboard(false);
}

void OrionHome::ShowKeyboard(bool visible) {
    if (!visible) {
        if (text_panel_) lv_obj_add_flag(text_panel_, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    if (!text_panel_) {
        text_panel_ = lv_obj_create(guest_);
        const int height = 242;
        Panel(text_panel_,
              {0, DesignPixels(GuestPanel::kContentHeight - height), layout::kExtent, DesignPixels(height)},
              layout::kSurface, 0);
        text_area_ = lv_textarea_create(text_panel_);
        lv_obj_set_pos(text_area_, 8, 4);
        lv_obj_set_size(text_area_, LCD_W - 16, 41);
        lv_textarea_set_one_line(text_area_, true);
        lv_textarea_set_max_length(text_area_, 128);
        lv_obj_set_style_text_font(text_area_, &font_orion_home, 0);
        auto* keyboard = lv_keyboard_create(text_panel_);
        lv_obj_set_size(keyboard, LCD_W, height - 49);
        lv_obj_align(keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
        lv_keyboard_set_textarea(keyboard, text_area_);
        lv_obj_add_event_cb(text_area_, KeyboardAction, LV_EVENT_READY, this);
        lv_obj_add_event_cb(text_area_, KeyboardAction, LV_EVENT_CANCEL, this);
        lv_obj_add_flag(text_panel_, LV_OBJ_FLAG_HIDDEN);
    }
    if (lv_obj_has_flag(text_panel_, LV_OBJ_FLAG_HIDDEN)) {
        lv_textarea_set_text(text_area_, "");
        lv_obj_move_foreground(text_panel_);
        lv_obj_remove_flag(text_panel_, LV_OBJ_FLAG_HIDDEN);
    }
}

lv_obj_t* OrionHome::GuestSurface(bool visible) {
    auto* requested = visible ? guest_ : home_;
    if (lv_display_get_screen_active(display_) != requested) {
        if (visible) lv_obj_set_flag(catalog_overlay_, LV_OBJ_FLAG_HIDDEN, true);
        controls_.Show(false);
        lv_screen_load(requested);
    }
    return visible ? guest_ : nullptr;
}

uint32_t OrionHome::Frames() const { return scanout_frames.load(std::memory_order_relaxed); }

// Keep the UART encoding buffer off the LVGL render path under LTO.
[[gnu::noinline]] bool OrionHome::CaptureFrame() const {
    auto* uart = bflb_device_get_by_name("uart0");
    auto* framebuffer = lcd_get_screen_using();
    if (!uart || !framebuffer || !Frames()) return false;
    constexpr uint32_t kBytes = LCD_W * LCD_H * sizeof(lcd_color_t);
    constexpr uint32_t kChunkBytes = 256;
    static_assert(kBytes % kChunkBytes == 0);
    constexpr char kHex[] = "0123456789abcdef";
    char line[17 + 2 * kChunkBytes + 1];
    auto send = [uart, &line](uint32_t length) {
        return bflb_uart_put_block(uart, reinterpret_cast<uint8_t*>(line), length) == 0;
    };
    const auto crc = bflb_soft_crc32(framebuffer, kBytes);
    const int header = std::snprintf(line, sizeof(line), "\nMPXFB RGB565LE %u %u %08lx\n", LCD_W, LCD_H,
                                     static_cast<unsigned long>(crc));
    if (header <= 0 || header >= static_cast<int>(sizeof(line)) || !send(header)) return false;
    const auto* pixels = reinterpret_cast<const uint8_t*>(framebuffer);
    for (uint32_t offset = 0; offset < kBytes; offset += kChunkBytes) {
        const int prefix =
            std::snprintf(line, sizeof(line), "MPXFB %04lx ", static_cast<unsigned long>(offset / kChunkBytes));
        if (prefix != 11) return false;
        auto* hex = line + prefix;
        for (uint32_t i = 0; i < kChunkBytes; ++i) {
            const auto byte = pixels[offset + i];
            hex[2 * i] = kHex[byte >> 4];
            hex[2 * i + 1] = kHex[byte & 15];
        }
        hex[2 * kChunkBytes] = '\n';
        if (!send(prefix + 2 * kChunkBytes + 1)) return false;
        if ((offset / kChunkBytes) % 16 == 15) vTaskDelay(1);
    }
    return true;
}

void OrionHome::Refresh() { lv_timer_handler(); }

}  // namespace micropixel::bouffalo
