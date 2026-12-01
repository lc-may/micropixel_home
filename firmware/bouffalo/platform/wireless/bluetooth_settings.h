// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <stdbool.h>
#include <stddef.h>

bool mpx_bt_settings_init(void);
int mpx_bt_settings_read(const char* key, void* out, size_t capacity, size_t* length);
int mpx_bt_settings_write(const char* key, const void* value, size_t length);
int mpx_bt_settings_remove(const char* key);
