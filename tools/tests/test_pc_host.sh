#!/usr/bin/env bash
set -euo pipefail
pc_test_root="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$pc_test_root"
pc_test_binary="${MICROPIXEL_PC_BINARY:-$pc_test_root/build/pc/micropixel-pc}"
mkdir -p build/pc-test-results
if [[ "${1:-}" == "--news" ]]; then
    shift
    news_backend=native
    for news_argument in "$@"; do
        if [[ "$news_argument" == "--rv32" ]]; then news_backend=rv32; fi
    done
    bash tools/pc.sh build > build/pc-test-results/news-host.build.log 2>&1
    if [[ "$news_backend" == rv32 ]]; then bash tools/pc.sh rv32-build > build/pc-test-results/news-runner.build.log 2>&1; fi
    for news_app in weather clock-alarm netease-music news; do
        python3 tools/pc.py "guest/apps/$news_app" --backend "$news_backend"
    done
    for news_argument in "$@"; do
        if [[ "$news_argument" == "--content" ]]; then
            exec python3 tools/tests/test_pc_news_content.py "$@"
        fi
    done
    exec python3 tools/tests/test_pc_news.py "$@"
fi
if [[ "${1:-}" == "--panel" ]]; then
    shift
    panel_backend=native
    for panel_argument in "$@"; do
        if [[ "$panel_argument" == "--rv32" ]]; then panel_backend=rv32; fi
    done
    bash tools/pc.sh build > build/pc-test-results/panel-host.build.log 2>&1
    if [[ "$panel_backend" == rv32 ]]; then bash tools/pc.sh rv32-build > build/pc-test-results/panel-runner.build.log 2>&1; fi
    for panel_app in weather clock-alarm netease-music; do
        python3 tools/pc.py "guest/apps/$panel_app" --backend "$panel_backend"
    done
    exec python3 tools/tests/test_pc_panel.py "$@"
fi
if [[ "${1:-}" == "--rv32-suite" ]]; then
    bash tools/tests/test_firmware_host.sh --app-framework
    bash tools/tests/test_firmware_host.sh --pc --rv32-multi
    for rv32_app in weather clock-alarm netease-music; do
        python3 tools/pc.py "guest/apps/$rv32_app" --backend rv32
    done
    python3 tools/tests/build_pc_rv32_fixtures.py
    for native_app in netease-music weather clock-alarm; do
        python3 tools/pc.py "guest/apps/$native_app"
    done
    python3 tools/pc.py guest/tests/conformance/auth_contract.cpp
    python3 tools/pc.py guest/tests/conformance/network_media.cpp --extra-source guest/apps/netease-music/weapi.cpp
    python3 tools/tests/test_pc_rv32_services.py
    python3 tools/tests/test_pc_jobs.py --rv32
    python3 tools/tests/test_pc_alarm_store.py --rv32
    python3 tools/tests/test_pc_three_apps.py --rv32
    python3 tools/tests/test_pc_music.py --rv32
    python3 tools/tests/test_pc_login.py --rv32
    python3 tools/tests/test_pc_home.py --rv32
    python3 tools/tests/test_pc_home.py --rv32 --interactive
    python3 tools/tests/test_pc_feed.py --rv32
    python3 tools/tests/test_pc_feed.py --rv32 --refresh
    python3 tools/tests/test_pc_playback_service.py --mixed
    python3 tools/tests/test_pc_playback_service.py --rv32 --mixed
    python3 tools/tests/test_pc_rv32_launch.py
    python3 tools/tests/test_pc_rv32.py
    python3 tools/tests/test_pc_rv32.py --interactive
    exec python3 tools/tests/test_pc_rv32.py --multi-home
fi
if [[ "${1:-}" == "--rv32-multi" ]]; then
    bash tools/pc.sh build > build/pc-test-results/rv32-multi-host.build.log 2>&1
    bash tools/pc.sh rv32-build > build/pc-test-results/rv32-runner.build.log 2>&1
    python3 tools/pc.py guest/apps/components-demo
    python3 tools/pc.py guest/apps/components-demo --backend rv32
    rv32_data_dir="$(mktemp -d "$pc_test_root/build/pc-test-results/rv32-data.XXXXXX")"
    trap 'rm -rf "$rv32_data_dir"' EXIT
    MICROPIXEL_PC_DATA_DIR="$rv32_data_dir" timeout -k 2s 180s \
        "$(dirname "$pc_test_binary")/pc-rv32-multi-test" \
        "$pc_test_root/build/pc-rv32-apps/components-demo/components-demo.pc.json" \
        "$pc_test_root/build/pc-apps/components-demo/components-demo.pc.json" \
        > build/pc-test-results/rv32-multi.log 2>&1
    rg '^PASS' build/pc-test-results/rv32-multi.log
    exit
fi
if [[ "${1:-}" == "--alarm-store" ]]; then
    bash tools/pc.sh build > build/pc-test-results/alarm-store-host.build.log 2>&1
    python3 tools/pc.py guest/apps/clock-alarm
    exec python3 tools/tests/test_pc_alarm_store.py
fi
if [[ "${1:-}" == "--alarms" ]]; then
    shift
    bash tools/pc.sh build > build/pc-test-results/alarms-host.build.log 2>&1
    python3 tools/pc.py guest/apps/clock-alarm
    python3 tools/pc.py guest/apps/weather
    python3 tools/pc.py guest/apps/netease-music
    exec python3 tools/tests/test_pc_three_apps.py "$@"
fi
if [[ "${1:-}" == "--jobs" ]]; then
    bash tools/pc.sh build > build/pc-test-results/jobs-host.build.log 2>&1
    python3 tools/pc.py guest/apps/weather
    python3 tools/pc.py guest/apps/components-demo
    python3 tools/pc.py guest/tests/conformance/cold_endpoint.cpp
    exec python3 tools/tests/test_pc_jobs.py
fi
if [[ "${1:-}" == "--home-widgets" ]]; then
    bash tools/pc.sh build > build/pc-test-results/widgets-host.build.log 2>&1
    python3 tools/pc.py guest/apps/netease-music
    python3 tools/pc.py guest/tests/conformance/widget_weather.cpp
    python3 tools/pc.py guest/tests/conformance/widget_clock.cpp
    python3 tools/pc.py guest/tests/conformance/app_services_contract.cpp
    exec python3 tools/tests/test_pc_home_widgets.py
fi
if [[ "${1:-}" == "--playback-service" ]]; then
    bash tools/pc.sh build > build/pc-test-results/playback-host.build.log 2>&1
    python3 tools/pc.py guest/apps/netease-music
    python3 tools/pc.py guest/apps/components-demo
    exec python3 tools/tests/test_pc_playback_service.py
fi
if [[ "${1:-}" == "--render" ]]; then
    exec python3 tools/tests/test_pc_render.py
fi
if [[ "${1:-}" == "--components" ]]; then
    bash tools/pc.sh build > build/pc-test-results/components-host.build.log 2>&1
    python3 tools/pc.py guest/apps/components-demo
    python3 tools/pc.py guest/tests/conformance/components_contract.cpp
    python3 tools/pc.py guest/tests/conformance/legacy_heartbeat.cpp
    exec python3 tools/tests/test_pc_components.py
fi
if [[ "${1:-}" == "--multi-app" ]]; then
    python3 tools/pc.py guest/apps/components-demo > build/pc-test-results/components-demo.build.log 2>&1
    bash tools/pc.sh build > build/pc-test-results/components-host.build.log 2>&1
    framework_data_dir="$(mktemp -d "$pc_test_root/build/pc-test-results/framework-data.XXXXXX")"
    trap 'rm -rf "$framework_data_dir"' EXIT
    MICROPIXEL_PC_DATA_DIR="$framework_data_dir" timeout -k 2s 90s \
        "$(dirname "$pc_test_binary")/pc-app-framework-test" \
        "$pc_test_root/build/pc-apps/components-demo/components-demo.pc.json" \
        > build/pc-test-results/app-framework.log 2>&1
    rg '^PASS' build/pc-test-results/app-framework.log
    exit
fi
if [[ "${1:-}" == "--run" ]]; then
    shift
    exec timeout -k 2s 30s "$pc_test_binary" "$@"
fi
if [[ "${1:-}" == "--network" ]]; then
    shift
    exec python3 tools/tests/test_pc_network.py "$@"
fi
if [[ "${1:-}" == "--market" ]]; then
    shift
    exec python3 tools/tests/test_pc_market.py "$@"
fi
if [[ "${1:-}" == "--rv32" ]]; then
    shift
    exec python3 tools/tests/test_pc_rv32.py "$@"
fi
if [[ "${1:-}" == "--login" ]]; then
    shift
    python3 tools/pc.py guest/apps/netease-music
    python3 tools/pc.py guest/tests/conformance/auth_contract.cpp
    exec python3 tools/tests/test_pc_login.py "$@"
fi
if [[ "${1:-}" == "--ui-components" ]]; then
    shift
    bash tools/pc.sh build > build/pc-test-results/ui-components-host.build.log 2>&1
    python3 tools/pc.py guest/tests/conformance/ui_components.cpp
    exec python3 tools/tests/test_pc_ui_components.py "$@"
fi
if [[ "${1:-}" == "--widgets" ]]; then
    shift
    python3 tools/pc.py guest/tests/conformance/music_widgets.cpp
    exec python3 tools/tests/test_pc_widgets.py "$@"
fi
if [[ "${1:-}" == "--launcher" ]]; then
    shift
    bash tools/pc.sh build > build/pc-test-results/launcher-host.build.log 2>&1
    python3 tools/pc.py guest/tests/conformance/main_failure.cpp
    python3 tools/pc.py guest/apps/netease-music
    python3 tools/pc.py guest/tests/conformance/timer_counter.cpp
    exec python3 tools/tests/test_pc_launcher.py "$@"
fi
if [[ "${1:-}" == "--feed" ]]; then
    shift
    python3 tools/pc.py guest/apps/netease-music
    exec python3 tools/tests/test_pc_feed.py "$@"
fi
if [[ "${1:-}" == "--home" ]]; then
    shift
    python3 tools/pc.py guest/apps/netease-music
    exec python3 tools/tests/test_pc_home.py "$@"
fi
if [[ "${1:-}" == "--music" ]]; then
    shift
    python3 tools/pc.py guest/apps/netease-music
    python3 tools/pc.py guest/tests/conformance/network_media.cpp --extra-source guest/apps/netease-music/weapi.cpp
    exec python3 tools/tests/test_pc_music.py "$@"
fi
for pc_test_app in sdk_hello audio_synth audio_pcm_stream timer_counter graphics_protocol direct_surface_present; do
    python3 tools/pc.py "guest/tests/conformance/$pc_test_app.cpp" > "build/pc-test-results/$pc_test_app.build.log" 2>&1
    timeout -k 2s 20s "$pc_test_binary" --headless --autostart --exit-on-app-complete --seconds 8 \
        "build/pc-apps/$pc_test_app/$pc_test_app.pc.json" > "build/pc-test-results/$pc_test_app.log" 2>&1
    rg -q 'Guest completed: result=0' "build/pc-test-results/$pc_test_app.log"
    echo "PASS PC Guest: $pc_test_app"
done
python3 tools/tests/test_pc_render.py
python3 tools/tests/test_pc_network.py
python3 tools/tests/test_pc_market.py
python3 tools/pc.py guest/apps/netease-music
python3 tools/pc.py guest/tests/conformance/network_media.cpp --extra-source guest/apps/netease-music/weapi.cpp
python3 tools/tests/test_pc_music.py

python3 tools/pc.py guest/tests/conformance/auth_contract.cpp
python3 tools/tests/test_pc_login.py
