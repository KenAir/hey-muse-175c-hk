/*
 * Copyright (c) 2026 Hey-Muse Workshop contributors.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#pragma once

static inline void hk_fake_log_sink(const char *tag, const char *fmt, ...)
{
    (void)tag;
    (void)fmt;
}

#define ESP_LOGE(tag, ...) hk_fake_log_sink((tag), __VA_ARGS__)
#define ESP_LOGW(tag, ...) hk_fake_log_sink((tag), __VA_ARGS__)
#define ESP_LOGI(tag, ...) hk_fake_log_sink((tag), __VA_ARGS__)
#define ESP_LOGD(tag, ...) hk_fake_log_sink((tag), __VA_ARGS__)
#define ESP_LOGV(tag, ...) hk_fake_log_sink((tag), __VA_ARGS__)
