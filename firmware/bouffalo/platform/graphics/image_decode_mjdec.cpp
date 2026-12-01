// SPDX-License-Identifier: Apache-2.0
#include "image_decode.h"

#if defined(MICROPIXEL_ORION_HOST) && !defined(CPU_MODEL_A0)

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <memory>
#include <span>

#include "abi/micropixel_abi.h"

extern "C" {
#include "bflb_l1c.h"
#include "bflb_mjdec.h"
#include "bflb_mtimer.h"
#include "bl618dg_glb.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mm.h"
}

namespace {

struct HuffmanTable {
    uint8_t* counts{};
    uint8_t* values{};
    uint16_t count{};
};

struct JpegFrame {
    uint16_t width{}, height{}, scan_offset{};
    uint8_t chroma_rows{};
    size_t scan_size{};
    size_t stream_size{};
    std::array<uint8_t*, 2> quantization{};
    std::array<HuffmanTable, 4> huffman{};
};

uint16_t BigEndian16(const uint8_t* bytes) { return (uint16_t(bytes[0]) << 8U) | bytes[1]; }

bool ReadDimensions(std::span<const uint8_t> segment, JpegFrame& frame) {
    constexpr uint8_t kChromaComponents[]{2, 0x11, 1, 3, 0x11, 1};
    if (frame.width || segment.size() != 15U || segment[0] != 8U || segment[5] != 3U || segment[6] != 1U ||
        segment[8] != 0U || std::memcmp(segment.data() + 9U, kChromaComponents, sizeof(kChromaComponents)) != 0 ||
        (segment[7] != 0x22U && segment[7] != 0x21U))
        return false;
    frame.width = BigEndian16(segment.data() + 3U);
    frame.height = BigEndian16(segment.data() + 1U);
    frame.chroma_rows = segment[7] & 0x0fU;
    constexpr auto kMax = MICROPIXEL_ENCODED_TEXTURE_MAX_EDGE;
    return frame.width && frame.height && frame.width <= kMax && frame.height <= kMax && frame.width % 16U == 0U &&
           frame.height % (8U * frame.chroma_rows) == 0U;
}

bool ReadQuantization(std::span<const uint8_t> segment, JpegFrame& frame) {
    constexpr size_t kLength = 65U;
    if (segment.empty() || segment.size() % kLength != 0U) return false;
    while (!segment.empty()) {
        const uint8_t id = segment[0];
        if (id >= frame.quantization.size() || frame.quantization[id] ||
            std::find(segment.begin() + 1, segment.begin() + kLength, 0U) != segment.begin() + kLength)
            return false;
        frame.quantization[id] = const_cast<uint8_t*>(segment.data() + 1U);
        segment = segment.subspan(kLength);
    }
    return true;
}

bool ReadHuffman(std::span<const uint8_t> segment, JpegFrame& frame) {
    if (segment.empty()) return false;
    while (!segment.empty()) {
        constexpr size_t kPrefix = 17U;
        if (segment.size() < kPrefix) return false;
        const uint8_t id = segment[0] & 0x0fU;
        const uint8_t type = segment[0] >> 4U;
        if (id > 1U || type > 1U) return false;
        HuffmanTable& table = frame.huffman[id * 2U + type];
        if (table.counts) return false;
        uint16_t value_count = 0;
        int32_t available = 1;
        for (const auto length : segment.subspan(1U, 16U)) {
            available = 2 * available - length;
            if (available <= 0) return false;
            value_count += length;
        }
        if (!value_count || value_count > (type == 0U ? 12U : 162U) || segment.size() < kPrefix + value_count)
            return false;
        for (const auto value : segment.subspan(kPrefix, value_count)) {
            if (type == 0U) {
                if (value > 11U) return false;
            } else {
                const uint8_t bits = value & 0x0fU;
                if (bits > 10U || (bits == 0U && value != 0U && value != 0xf0U)) return false;
            }
        }
        table = {const_cast<uint8_t*>(segment.data() + 1U), const_cast<uint8_t*>(segment.data() + kPrefix),
                 value_count};
        segment = segment.subspan(kPrefix + value_count);
    }
    return true;
}

bool ReadScan(std::span<const uint8_t> bytes, JpegFrame& frame) {
    for (size_t i = frame.scan_offset; i + 1U < bytes.size(); ++i) {
        if (bytes[i] != 0xffU) continue;
        const size_t end = i;
        while (i + 1U < bytes.size() && bytes[i + 1U] == 0xffU) ++i;
        if (i + 1U >= bytes.size()) return false;
        const uint8_t marker = bytes[++i];
        if (marker == 0x00U) continue;
        if (marker != 0xd9U || end <= frame.scan_offset) return false;
        frame.scan_size = end - frame.scan_offset;
        frame.stream_size = i + 1U;
        return true;
    }
    return false;
}

bool InspectJpeg(std::span<const uint8_t> bytes, JpegFrame& frame) {
    if (bytes.size() < 4U || BigEndian16(bytes.data()) != 0xffd8U) return false;
    for (size_t pos = 2U; pos + 4U <= bytes.size();) {
        if (bytes[pos] != 0xffU) return false;
        while (pos + 4U <= bytes.size() && bytes[pos + 1U] == 0xffU) ++pos;
        if (pos + 4U > bytes.size()) return false;
        const uint8_t marker = bytes[pos + 1U];
        const size_t length = BigEndian16(bytes.data() + pos + 2U);
        if (length < 2U || length > bytes.size() - pos - 2U) return false;
        const auto segment = bytes.subspan(pos + 4U, length - 2U);
        pos += length + 2U;
        switch (marker) {
            case 0xc0:
                if (!ReadDimensions(segment, frame)) return false;
                break;
            case 0xdb:
                if (!ReadQuantization(segment, frame)) return false;
                break;
            case 0xc4:
                if (!ReadHuffman(segment, frame)) return false;
                break;
            case 0xda: {
                constexpr uint8_t kScan[]{3, 1, 0x00, 2, 0x11, 3, 0x11, 0, 63, 0};
                if (!frame.width || !frame.quantization[0] || !frame.quantization[1] ||
                    std::any_of(frame.huffman.begin(), frame.huffman.end(),
                                [](const HuffmanTable& table) { return !table.counts; }) ||
                    segment.size() != sizeof(kScan) || std::memcmp(segment.data(), kScan, sizeof(kScan)) != 0 ||
                    pos > UINT16_MAX)
                    return false;
                frame.scan_offset = static_cast<uint16_t>(pos);
                return ReadScan(bytes, frame);
            }
            default:
                if ((marker < 0xe0U || marker > 0xefU) && marker != 0xfeU) return false;
                break;
        }
    }
    return false;
}

struct FreeBuffer {
    void operator()(uint8_t* bytes) const { kfree(bytes); }
};

using Buffer = std::unique_ptr<uint8_t, FreeBuffer>;

Buffer Allocate(size_t size) {
    return Buffer(static_cast<uint8_t*>(kmalloc(size, MM_FLAG_HEAP_PSRAM_0 | MM_FLAG_ALIGN_CACHE)));
}

// MJDEC receives a DMA address without a byte count. Verify all blocks before
// passing the copied stream and final read padding to the device.
class EntropyScan {
   public:
    explicit EntropyScan(std::span<const uint8_t> bytes) : bytes_(bytes) {}

    bool Block(const HuffmanTable& dc, const HuffmanTable& ac) {
        uint8_t symbol;
        if (!Symbol(dc, symbol) || !Skip(symbol)) return false;
        for (uint32_t coefficient = 1U; coefficient < 64U;) {
            if (!Symbol(ac, symbol)) return false;
            if (symbol == 0U) return true;
            coefficient += (symbol >> 4U) + 1U;
            if (coefficient > 64U || !Skip(symbol & 0x0fU)) return false;
        }
        return true;
    }

    [[nodiscard]] bool Finished() const {
        const uint32_t padding = (1U << remaining_) - 1U;
        return pos_ == bytes_.size() && (byte_ & padding) == padding;
    }

   private:
    bool Fill() {
        if (pos_ == bytes_.size()) return false;
        byte_ = bytes_[pos_++];
        if (byte_ == 0xffU && (pos_ == bytes_.size() || bytes_[pos_++] != 0U)) return false;
        remaining_ = 8U;
        return true;
    }

    bool Skip(uint32_t bits) {
        while (bits > remaining_) {
            bits -= remaining_;
            if (!Fill()) return false;
        }
        remaining_ -= bits;
        return true;
    }

    bool Symbol(const HuffmanTable& table, uint8_t& value) {
        uint32_t code = 0U, first = 0U, offset = 0U;
        for (uint32_t length = 0U; length < 16U; ++length) {
            if (remaining_ == 0U && !Fill()) return false;
            code = (code << 1U) | ((byte_ >> --remaining_) & 1U);
            const uint32_t count = table.counts[length];
            if (code >= first && code - first < count) {
                value = table.values[offset + code - first];
                return true;
            }
            first = (first + count) << 1U;
            offset += count;
        }
        return false;
    }

    std::span<const uint8_t> bytes_;
    size_t pos_{};
    uint32_t remaining_{};
    uint8_t byte_{};
};

bool ValidateEntropy(const uint8_t* bytes, const JpegFrame& frame) {
    EntropyScan scan({bytes + frame.scan_offset, frame.scan_size});
    const auto& table = frame.huffman;
    const uint32_t units = (frame.width / 16U) * (frame.height / (8U * frame.chroma_rows));
    for (uint32_t unit = 0U; unit < units; ++unit) {
        for (uint32_t block = 0U; block < 2U * frame.chroma_rows; ++block) {
            if (!scan.Block(table[0], table[1])) return false;
        }
        if (!scan.Block(table[2], table[3]) || !scan.Block(table[2], table[3])) return false;
    }
    return scan.Finished();
}

bool Decode(const uint8_t* bytes, const JpegFrame& frame, uint8_t* yuv, uint32_t yuv_size) {
    constexpr uint32_t kBurst = 64U;
    const uint32_t pixels = uint32_t(frame.width) * frame.height;
    const uint32_t input_size = (frame.stream_size + 2U * kBurst - 1U) & ~(kBurst - 1U);
    auto input = Allocate(input_size);
    if (!input) return false;
    std::memcpy(input.get(), bytes, frame.stream_size);
    // The table pointers passed to the driver must refer to our private copy.
    JpegFrame snapshot{};
    if (!InspectJpeg({input.get(), frame.stream_size}, snapshot) || snapshot.width != frame.width ||
        snapshot.height != frame.height || snapshot.chroma_rows != frame.chroma_rows ||
        snapshot.stream_size != frame.stream_size || !ValidateEntropy(input.get(), snapshot))
        return false;
    std::memset(input.get() + frame.stream_size, 0, input_size - frame.stream_size);
    bflb_l1c_dcache_clean_range(input.get(), input_size);
    bflb_l1c_dcache_clean_invalidate_range(yuv, yuv_size);

    static StaticSemaphore_t lock_storage;
    static const auto lock = xSemaphoreCreateMutexStatic(&lock_storage);
    auto* device = bflb_device_get_by_name("mjdec");
    if (!device || !lock || xSemaphoreTake(lock, pdMS_TO_TICKS(100U)) != pdTRUE) return false;

    const auto& h = snapshot.huffman;
    bflb_mjdec_dht_s tables{
        .yy_dc_cnt = h[0].counts,
        .yy_dc_val = h[0].values,
        .yy_ac_cnt = h[1].counts,
        .yy_ac_val = h[1].values,
        .uv_dc_cnt = h[2].counts,
        .uv_dc_val = h[2].values,
        .uv_ac_cnt = h[3].counts,
        .uv_ac_val = h[3].values,
        .yy_dc_bytes = h[0].count,
        .yy_ac_bytes = h[1].count,
        .uv_dc_bytes = h[2].count,
        .uv_ac_bytes = h[3].count,
    };
    const bflb_mjdec_config_s config{
        .format =
            static_cast<uint8_t>(frame.chroma_rows == 2U ? MJDEC_FORMAT_YUV420SP_NV12 : MJDEC_FORMAT_YUV422SP_NV16),
        .swap_enable = true,
        .resolution_x = frame.width,
        .resolution_y = frame.height,
        .head_size = snapshot.scan_offset,
        .output_bufaddr0 = reinterpret_cast<uintptr_t>(yuv),
        .output_bufaddr1 = reinterpret_cast<uintptr_t>(yuv + pixels),
    };
    bflb_mjdec_init(device, &config);
    bflb_mjdec_tcint_mask(device, true);
    bflb_mjdec_int_clear(device, MJDEC_INTCLR_ONE_FRAME);
    bflb_mjdec_set_dqt_from_zigzag(device, snapshot.quantization[0], snapshot.quantization[1]);
    bool done = false;
    const auto status = bflb_mjdec_set_dht_from_spec(device, &tables);
    if (status == MJDEC_OK) {
        bflb_mjdec_start(device);
        bflb_mjdec_push_jpeg(device, input.get());
        const uint64_t deadline = bflb_mtimer_get_time_us() + 80000U;
        while (bflb_mjdec_get_frame_count(device) == 0U && bflb_mtimer_get_time_us() < deadline) vTaskDelay(1);
        done = bflb_mjdec_get_frame_count(device) != 0U;
        if (done) {
            bflb_mjdec_int_clear(device, MJDEC_INTCLR_ONE_FRAME);
            bflb_mjdec_pop_one_frame(device);
        }
        bflb_mjdec_stop(device);
        if (!done) {
            (void)GLB_MM_Software_Reset(GLB_MM_SW_MJDEC);
            std::puts("Orion MJDEC timed out");
        }
    } else {
        std::printf("Orion MJDEC rejected Huffman tables (%u)\n", unsigned(status));
    }
    (void)xSemaphoreGive(lock);
    if (done) bflb_l1c_dcache_invalidate_range(yuv, yuv_size);
    return done;
}

void ToBgra(const JpegFrame& frame, const uint8_t* yuv, uint8_t* output) {
    const uint32_t width = frame.width;
    const auto* chroma = yuv + width * frame.height;
    for (uint32_t y = 0; y < frame.height; ++y) {
        const auto* uv = chroma + y / frame.chroma_rows * width;
        for (uint32_t x = 0; x < width; x += 2U) {
            const int cb = int(uv[x]) - 128, cr = int(uv[x + 1U]) - 128;
            const int blue = (454 * cb + 128) >> 8;
            const int green = (-88 * cb - 183 * cr + 128) >> 8;
            const int red = (359 * cr + 128) >> 8;
            for (const int luminance : {int(yuv[x]), int(yuv[x + 1U])}) {
                *output++ = static_cast<uint8_t>(std::clamp(luminance + blue, 0, 255));
                *output++ = static_cast<uint8_t>(std::clamp(luminance + green, 0, 255));
                *output++ = static_cast<uint8_t>(std::clamp(luminance + red, 0, 255));
                *output++ = 255U;
            }
        }
        yuv += width;
    }
}

}  // namespace

uint8_t* mpx_decode_jpeg_mjdec(const uint8_t* bytes, uint32_t length, int* width, int* height) {
    JpegFrame frame{};
    if (!InspectJpeg({bytes, length}, frame)) return nullptr;
    const uint64_t started = bflb_mtimer_get_time_us();
    const uint32_t pixels = uint32_t(frame.width) * frame.height;
    const uint32_t yuv_size = pixels + pixels / frame.chroma_rows;
    auto yuv = Allocate(yuv_size);
    if (!yuv || !Decode(bytes, frame, yuv.get(), yuv_size)) return nullptr;
    auto output = Allocate(pixels * 4U);
    if (!output) return nullptr;
    ToBgra(frame, yuv.get(), output.get());
    *width = frame.width;
    *height = frame.height;
    std::printf("Orion MJDEC %ux%u in %lu us\n", unsigned(frame.width), unsigned(frame.height),
                static_cast<unsigned long>(bflb_mtimer_get_time_us() - started));
    return output.release();
}

#endif
