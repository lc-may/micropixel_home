// SPDX-License-Identifier: Apache-2.0
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "FreeRTOS.h"
#include "conn.h"
#include "platform/wireless/classic_bluetooth.h"
#include "rfcomm.h"
#include "shell.h"
#include "spp.h"
#include "task.h"

namespace {
struct Counters {
    uint32_t bytes;
    uint32_t callbacks;
    uint32_t invalid_bytes;
    unsigned max_chunk;
    char peer[18];
};

bt_conn* active;
Counters counters;

void Connected(bt_conn* conn) {
    bt_conn_info info{};
    if (bt_conn_get_info(conn, &info) || info.type != BT_CONN_TYPE_BR) return;
    taskENTER_CRITICAL();
    if (!active) {
        active = conn;
        counters = {};
        bt_addr_to_str(info.br.dst, counters.peer, sizeof(counters.peer));
    }
    taskEXIT_CRITICAL();
}

void Disconnected(bt_conn* conn) {
    taskENTER_CRITICAL();
    if (active == conn) active = nullptr;
    taskEXIT_CRITICAL();
}

void Receive(bt_conn* conn, uint8_t* data, uint16_t length) {
    taskENTER_CRITICAL();
    if (active == conn) {
        for (unsigned i = 0; i < length; ++i) {
            const auto expected = static_cast<uint8_t>(counters.bytes + i);
            if (data[i] != expected) ++counters.invalid_bytes;
        }
        counters.bytes += length;
        ++counters.callbacks;
        if (length > counters.max_chunk) counters.max_chunk = length;
    }
    taskEXIT_CRITICAL();
}

spp_callback_t callbacks{.connected = Connected, .disconnected = Disconnected, .bt_spp_recv = Receive};

void Benchmark(int argc, char** argv) {
    using namespace micropixel::bouffalo::classic;
    if (argc == 2) {
        int result = -1;
        if (std::strcmp(argv[1], "show") == 0) {
            static bool registered;
            if (!registered) {
                spp_cb_register(&callbacks);
                registered = true;
            }
            result = Command(MICROPIXEL_BT_SET_VISIBLE, 1);
        } else if (std::strcmp(argv[1], "hide") == 0) {
            result = Command(MICROPIXEL_BT_SET_VISIBLE, 0);
        } else if (std::strcmp(argv[1], "disconnect") == 0) {
            result = Command(MICROPIXEL_BT_DISCONNECT);
        }
        std::printf("SPP BENCH command=%s rc=%d\n", argv[1], result);
        return;
    }
    taskENTER_CRITICAL();
    const bool connected = active != nullptr;
    const auto snapshot = counters;
    taskEXIT_CRITICAL();
    const auto status = Status();
    std::printf(
        "SPP BENCH connected=%u channel=%u peer=%s rx_bytes=%lu rx_callbacks=%lu invalid=%lu "
        "max_chunk=%u bt_state=%u bt_visible=%u bt_pending=%u audio_stream=%u\n",
        unsigned(connected), unsigned(BT_RFCOMM_CHAN_SPP), snapshot.peer[0] ? snapshot.peer : "-",
        static_cast<unsigned long>(snapshot.bytes), static_cast<unsigned long>(snapshot.callbacks),
        static_cast<unsigned long>(snapshot.invalid_bytes), snapshot.max_chunk, status.state, status.visible,
        status.pending, status.stream);
}

SHELL_CMD_EXPORT_ALIAS(Benchmark, spp_bench, Orion Classic SPP receiver benchmark);
}  // namespace
