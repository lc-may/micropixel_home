// SPDX-License-Identifier: Apache-2.0
#include "bluetooth_settings.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "mm.h"
#include "platform/storage/file_store.h"
#include "semphr.h"

enum { FILE_CAPACITY = 8192, KEY_CAPACITY = 35, RECORD_HEADER_SIZE = 3 };
static const char kFile[] = "settings.bt.v1";
static const uint8_t kMagic[] = {'M', 'P', 'B', '1'};

struct settings_image {
    size_t length;
    uint8_t data[FILE_CAPACITY];
};

struct settings_record {
    size_t offset, key_length, value_length;
};

static StaticSemaphore_t lock_storage;
static SemaphoreHandle_t lock;
static struct settings_image *saved, *next;

static size_t record_size(struct settings_record record) {
    return RECORD_HEADER_SIZE + record.key_length + record.value_length;
}

static struct settings_record record_at(const struct settings_image* image, size_t offset) {
    const uint8_t* header = image->data + offset;
    return (struct settings_record){offset, header[0], header[1] | ((unsigned)header[2] << 8)};
}

static bool valid_image(const struct settings_image* image) {
    if (image->length < sizeof(kMagic) || image->length > sizeof(image->data) ||
        memcmp(image->data, kMagic, sizeof(kMagic)))
        return false;
    for (size_t offset = sizeof(kMagic); offset < image->length;) {
        const size_t remaining = image->length - offset;
        if (remaining < RECORD_HEADER_SIZE) return false;
        const struct settings_record record = record_at(image, offset);
        if (!record.key_length || record.key_length > KEY_CAPACITY || !record.value_length ||
            record_size(record) > remaining || memchr(image->data + offset + RECORD_HEADER_SIZE, 0, record.key_length))
            return false;
        offset += record_size(record);
    }
    return true;
}

static struct settings_record find_record(const char* key, size_t key_length) {
    for (size_t offset = sizeof(kMagic); offset < saved->length;) {
        const struct settings_record record = record_at(saved, offset);
        if (record.key_length == key_length && !memcmp(saved->data + offset + RECORD_HEADER_SIZE, key, key_length))
            return record;
        offset += record_size(record);
    }
    return (struct settings_record){.offset = saved->length};
}

bool mpx_bt_settings_init(void) {
    if (lock) return true;
    struct settings_image* images = kmalloc(2 * sizeof(*images), MM_FLAG_HEAP_PSRAM_0 | MM_FLAG_ALIGN_8BYTE);
    if (!images) return false;

    int result = mpx_file_read(kFile, images->data, sizeof(images->data), &images->length);
    if (result == -ENOENT) {
        memcpy(images->data, kMagic, sizeof(kMagic));
        images->length = sizeof(kMagic);
        result = 0;
    }
    if (result || !valid_image(images) || !(lock = xSemaphoreCreateMutexStatic(&lock_storage))) {
        kfree(images);
        return false;
    }
    saved = images;
    next = images + 1;
    return true;
}

int mpx_bt_settings_read(const char* key, void* out, size_t capacity, size_t* length) {
    if (length) *length = 0;
    if (!key) return -EINVAL;
    const size_t key_length = strnlen(key, KEY_CAPACITY + 1);
    if (!key_length || key_length > KEY_CAPACITY) return -EINVAL;
    if (!lock) return -EIO;

    xSemaphoreTake(lock, portMAX_DELAY);
    const struct settings_record record = find_record(key, key_length);
    int result = 0;
    if (out && record.value_length > capacity) {
        result = -ENOSPC;
    } else if (record.value_length) {
        if (out) memcpy(out, saved->data + record.offset + RECORD_HEADER_SIZE + key_length, record.value_length);
        if (length) *length = record.value_length;
    }
    xSemaphoreGive(lock);
    return result;
}

static int update(const char* key, size_t key_length, const void* value, size_t length) {
    const struct settings_record record = find_record(key, key_length);
    if (!length && !record.value_length) return 0;
    if (length && length == record.value_length &&
        !memcmp(saved->data + record.offset + RECORD_HEADER_SIZE + key_length, value, length))
        return 0;

    const size_t removed = record.value_length ? record_size(record) : 0;
    const size_t inserted = length ? RECORD_HEADER_SIZE + key_length + length : 0;
    const size_t new_length = saved->length - removed + inserted;
    if (new_length > sizeof(next->data)) return -ENOSPC;
    memcpy(next->data, saved->data, record.offset);
    uint8_t* entry = next->data + record.offset;
    if (inserted) {
        entry[0] = (uint8_t)key_length;
        entry[1] = (uint8_t)length;
        entry[2] = (uint8_t)(length >> 8);
        memcpy(entry + RECORD_HEADER_SIZE, key, key_length);
        memcpy(entry + RECORD_HEADER_SIZE + key_length, value, length);
    }
    memcpy(entry + inserted, saved->data + record.offset + removed, saved->length - record.offset - removed);

    const int result = mpx_file_write(kFile, next->data, new_length);
    if (result) {
        puts("MicroPixel Bluetooth settings write failed");
        return result;
    }
    next->length = new_length;
    struct settings_image* old = saved;
    saved = next;
    next = old;
    return 0;
}

static int change(const char* key, const void* value, size_t length) {
    if (!key) return -EINVAL;
    const size_t key_length = strnlen(key, KEY_CAPACITY + 1);
    if (!key_length || key_length > KEY_CAPACITY || length > FILE_CAPACITY) return -EINVAL;
    if (!lock) return -EIO;

    xSemaphoreTake(lock, portMAX_DELAY);
    const int result = update(key, key_length, value, length);
    xSemaphoreGive(lock);
    return result;
}

int mpx_bt_settings_write(const char* key, const void* value, size_t length) {
    return value && length ? change(key, value, length) : -EINVAL;
}

int mpx_bt_settings_remove(const char* key) { return change(key, NULL, 0); }
