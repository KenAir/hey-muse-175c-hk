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

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HK_TRANSIT_PROFILES        2
#define HK_TRANSIT_SLOTS_PER_PROF  4
#define HK_TRANSIT_TOTAL_SLOTS     (HK_TRANSIT_PROFILES * HK_TRANSIT_SLOTS_PER_PROF)
#define HK_TRANSIT_MAX_ETAS        3

#define HK_TRANSIT_ROUTE_MAX       12
#define HK_TRANSIT_DIR_MAX         8
#define HK_TRANSIT_SVC_MAX         4
#define HK_TRANSIT_STOP_ID_MAX     20
#define HK_TRANSIT_DEST_CODE_MAX   8
#define HK_TRANSIT_NAME_MAX        48
#define HK_TRANSIT_REMARK_MAX      48
#define HK_TRANSIT_PLAT_MAX        8

typedef enum {
    HK_OP_EMPTY = 0,
    HK_OP_KMB   = 1,
    HK_OP_CTB   = 2,
    HK_OP_MTR   = 3,
} hk_transit_op_t;

typedef struct {
    hk_transit_op_t op;
    char route[HK_TRANSIT_ROUTE_MAX];
    char dir[HK_TRANSIT_DIR_MAX];
    char service_type[HK_TRANSIT_SVC_MAX];
    char stop_id[HK_TRANSIT_STOP_ID_MAX];
    char dest_code[HK_TRANSIT_DEST_CODE_MAX];
    char stop_name[HK_TRANSIT_NAME_MAX];
    char dest_name[HK_TRANSIT_NAME_MAX];
} hk_transit_slot_t;

typedef enum {
    HK_ETA_IDLE = 0,
    HK_ETA_LOADING = 1,
    HK_ETA_OK = 2,
    HK_ETA_NO_SERVICE = 3,
    HK_ETA_ERROR = 4,
} hk_transit_eta_status_t;

typedef struct {
    hk_transit_eta_status_t status;
    uint8_t count;
    int16_t eta_min[HK_TRANSIT_MAX_ETAS]; /* 0 = arriving (<=1 min), >=1 = minutes */
    char plat[HK_TRANSIT_PLAT_MAX];       /* MTR platform number, e.g. "1" */
    char dest_live[HK_TRANSIT_NAME_MAX];  /* Live destination label if returned */
    char remark[HK_TRANSIT_REMARK_MAX];   /* Optional remark / error short label */
    int64_t updated_ms;                   /* Monotonic timestamp (ms) */
} hk_transit_eta_t;

/* Route direction info returned by live KMB/CTB lookup during on-device editing. */
typedef struct {
    bool valid;
    char dir[HK_TRANSIT_DIR_MAX];         /* "O" or "I" */
    char service_type[HK_TRANSIT_SVC_MAX];
    char orig_tc[HK_TRANSIT_NAME_MAX];
    char dest_tc[HK_TRANSIT_NAME_MAX];
} hk_transit_dir_info_t;

typedef struct {
    char stop_id[HK_TRANSIT_STOP_ID_MAX];
    char name_tc[HK_TRANSIT_NAME_MAX];
} hk_transit_stop_item_t;

#ifdef __cplusplus
}
#endif
