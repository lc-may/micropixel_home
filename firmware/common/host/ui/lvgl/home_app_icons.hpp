// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string_view>

#include "sdk/ui/material_icons_data.hpp"

namespace micropixel::host {

constexpr ui::material_art::Symbol HomeAppIcon(std::string_view app_id) {
    using ui::material_art::Symbol;
    if (app_id == "micropixel.settings") return Symbol::Settings;
    if (app_id == "micropixel.clock-alarm") return Symbol::Calendar;
    if (app_id == "micropixel.weather") return Symbol::PartlyCloudy;
    if (app_id == "micropixel.netease-music") return Symbol::Music;
    if (app_id == "micropixel.news") return Symbol::News;
    if (app_id == "micropixel.light-sequence") return Symbol::LightBulb;
    if (app_id == "micropixel.central-ac") return Symbol::AirConditioner;
    if (app_id == "micropixel.bluetooth-speaker") return Symbol::BluetoothSpeaker;
    if (app_id == "micropixel.sdk_hello") return Symbol::Terminal;
    if (app_id == "micropixel.timer_counter") return Symbol::Timer;
    if (app_id == "micropixel.audio_pcm_stream") return Symbol::Volume;
    if (app_id == "micropixel.main_failure") return Symbol::BugReport;
    return Symbol::Apps;
}

}  // namespace micropixel::host
