# Copyright (c) 2026 Hey-Muse Workshop contributors.
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

set(srcs)
if(CONFIG_MUSE_HK_VOICE)
    list(APPEND srcs
        "hk_voice_config.c"
        "hk_console.c"
        "hk_tts_format.c"
        "hk_tts_router.c"
        "hk_stt_format.c"
        "hk_stt_gemini.c"
        "hk_voice.c"
    )
endif()

idf_component_register(
    SRCS ${srcs}
    INCLUDE_DIRS "include"
    REQUIRES nvs_flash cjson freertos muse
    PRIV_REQUIRES log heap esp_http_client mbedtls esp-tls esp_timer
)
