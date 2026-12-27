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

/*
 * Speech-to-text hook for optional cloud transcription providers.
 *
 * With no provider registered (the default), Muse handles STT through its
 * built-in pipeline. An app registers a provider once at startup before the
 * voice session begins; `provider` must stay valid for the life of the program.
 *
 * Calls from the session task must not block: buffer PCM in audio(), run
 * network I/O on a worker task after finish(), and guard state transitions
 * with a generation counter so cancel() prevents stale transcripts.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    MUSE_STT_IDLE,
    MUSE_STT_RECORDING,
    MUSE_STT_RUNNING,
    MUSE_STT_DONE,
    MUSE_STT_FAILED,
} muse_stt_state_t;

typedef struct {
    bool (*enabled)(void);
    bool (*begin)(void);
    void (*audio)(const int16_t *pcm, size_t frames);
    bool (*finish)(void);
    muse_stt_state_t (*state)(void);
    size_t (*take_text)(char *out, size_t cap);
    void (*cancel)(void);
} muse_stt_provider_t;

void muse_stt_set_provider(const muse_stt_provider_t *provider);

#ifdef __cplusplus
}
#endif
