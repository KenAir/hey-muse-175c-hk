# Hey Muse Waveshare 1.75C 港式繁中工作坊版 — Phase 1 設計規格書

- **日期**：2026-12-27
- **目標硬體**：Waveshare ESP32-S3-Touch-AMOLED-1.75C（ESP32-S3, 32 MB Flash, 8 MB Octal PSRAM, USB Serial/JTAG `303a:1001`）
- **上游基準**：`meta/muse-gadget-sdk`（`main`，ESP-IDF `v6.0.3`）
- **適用場景**：個人日常使用 ＋ Unwire 10 人 2 小時實作工作坊（[workshop.pdf](file:///v:/MCP/Cursor/Hey-Muse/workshop.pdf)）
- **涵蓋範圍**：Phase 1（個人 Web Flasher ＋ 統一 1.75C 韌體 ＋ 港式繁中／英文即時切換 UI ＋ 廣東話 STT / TTS 多引擎 NVS 動態配置）
- **延後至後續階段（不在 Phase 1 實作）**：Phase 2（瀏覽器端 MSPIX02 動態公仔換裝工坊）、Phase 3（香港交通 KMB / Citybus / MTR 即時到站版面）

---

## 1. 硬體零變磚安全鐵律（Hardware Anti-Brick Invariants）

由於目前只有一部備用實機且攸關工作坊排程，Phase 1 所有程式碼、編譯設定與燒錄工具必須遵守以下**不可違反的硬體安全約束**，並透過自動化檢查在每次 CI 建置強制把關：

### 1.1 絕對禁止不可逆硬體操作（Zero eFuse / Zero Bootloader Risk）
1. **嚴禁任何 eFuse 寫入**：完全停用並禁止啟用以下選項（與舊版社群 fork 不同，絕不要求 `espefuse.py` 燒錄 `HMAC_UP`）：
   - `CONFIG_SECURE_BOOT`：必須為未啟用（not set）
   - `CONFIG_SECURE_FLASH_ENC_ENABLED`：必須為未啟用（not set）
   - `CONFIG_NVS_ENCRYPTION`：必須為未啟用（not set）
2. **嚴禁修改硬體底層驅動與電源管理**：
   - 不改動 Waveshare 1.75C 的板級驅動（AXP2101 PMU 供電與充電電壓、AMOLED 螢幕時序、GPIO 腳位對映、I2S 音訊腳位、Bootloader）。
   - `CONFIG_MUSE_BOARD_WAVESHARE_S3_175C=y`、`CONFIG_IDF_TARGET="esp32s3"`、`CONFIG_ESPTOOLPY_FLASHSIZE="32MB"` 與上游 `devices/sdkconfig.muse-waveshare-s3-175c` 完全一致。
3. **嚴禁改動分區表偏移**：
   - 沿用上游 `esp32/partitions_muse.csv` 原檔不變（`nvs` 48 KB @ `0x11000`、`ota_0` 4 MB @ `0x20000`、`ota_1` 4 MB @ `0x420000`、`apps` 2 MB、`files` 4 MB）。
   - Web Flasher 延用官方 `make_manifest.py` 分區獨立燒錄機制（絕不產生覆寫 NVS 區段的單一合併映像，且預設 `erase: false`），既保留既有的 Wi-Fi 與配對資料，也確保隨時可無縫刷回官方 [Meta Web Flasher](https://meta.github.io/muse-gadget-sdk/)。

### 1.2 記憶體與連線安全邊界（保護 1.75C Internal DMA RAM）
上游 `sdkconfig.muse-waveshare-s3-175c` 明確指出 1.75C 開機與配對階段的 Internal DMA RAM 相當吃緊（Home Link 需至少 16 KB 連續 DMA RAM 才能完成 `link.register` 開啟通道）。因此 `muse_hk_voice` 元件必須強制遵守：
- 語音錄音緩衝區（16 kHz 16-bit mono WAV，最長上限 **15 秒 ≈ 480 KB**）、TTS MP3 環形緩衝區（**64 KB**）、HTTP 請求／回應緩衝區與 cJSON 物件，**全部從 PSRAM 分配（`heap_caps_malloc(..., MALLOC_CAP_SPIRAM)`）**。
- TTS／STT 背景工作者 Task 使用 PSRAM Stack（`xTaskCreateWithCaps(..., MALLOC_CAP_SPIRAM)`）並於 `sdkconfig.muse-hk-workshop` 確保 mbedTLS 動態緩衝優先走外部 PSRAM（`CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC=y` 與既有 `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=512`），避免與 Muse VM 主連線並行開啟第二條 HTTPS TLS 連線時耗盡 Internal DMA RAM。
- **不常駐額外 TLS 連線**：只有在發起單次 STT 或 TTS 請求時建立短生命週期 HTTPS 連線，結束或取消後立刻釋放 TLS Context。
- 裝置開機在 `wifi_mgr` 與 `muse_link` 尚未進入 idle 前不發起任何外部 TTS/STT 連線。

### 1.3 四道實機前驗證關卡（驗證全綠才准上實機）
1. **Gate 1 — 主機端單元測試**：C/C++ Host 測試覆蓋 `hk_voice_config`、`hk_console` 指令解析與金鑰遮罩、`hk_tts_router` 狀態機／取消／無效回應降級、`hk_stt_gemini` WAV 封裝與 JSON 解析；Python 測試覆蓋 `muse_lang` 字串完整度、格式符一致度（`%d%%`/`%.1fs`）與 Noto Sans TC 字型覆蓋率；Node.js 測試覆蓋 Web Flasher 指令編碼與遮罩。
2. **Gate 2 — CI 編譯與安全審計腳本**：GitHub Actions 使用上游鎖定版本 `espressif/idf:v6.0.3` 編譯 1.75C 統一韌體，並執行 `tools/verify_175c_safety.py` 強制校驗：
   - 確認 `sdkconfig` 無任何 Secure Boot / Flash Encryption / NVS Encryption 旗標；
   - 確認產出的 `app.bin` 大小嚴格小於 `ota_0` 上限（4,194,304 bytes，留出至少 256 KB 裕度）；
   - 確認 `flasher_args.json` 未包含 NVS 分區寫入偏移。
3. **Gate 3 — 首次實機前強制備份**：透過 Web Flasher 內建的 `flash-backup.js` 先將使用者目前已可運作的實機 Flash 完整備份至本機檔案。
4. **Gate 4 — 可逆救磚預案**：因未更動 eFuse 與 ROM，即使軟體異常重啟（Bootloop），隨時按住機身下載鍵（BOOT）接上 USB 進入 ESP32-S3 ROM USB Download Mode，打開官方 `meta.github.io/muse-gadget-sdk/` 30 秒內即可完整還原。

---

## 2. Repo 結構與 GitHub Actions / Pages 部署

### 2.1 Upstream Fork 目錄規劃
本機專案根目錄建立於 `v:\MCP\Cursor\Hey-Muse\repo\`（保留 `v:\MCP\Cursor\Hey-Muse\workshop.pdf` 與 `docs/` 在專案外層或同步納入 Repo 的 `docs/`），以 `meta/muse-gadget-sdk` 為 `upstream` remote，使用者個人公開 GitHub Repo 為 `origin`：

```text
Hey-Muse/
├── workshop.pdf                                # Unwire 活動建議書（不納入公開 Repo）
├── docs/superpowers/specs/                     # 本設計規格書
└── repo/                                       # Fork 自 meta/muse-gadget-sdk 的個人公開 Repo
    ├── .github/workflows/
    │   └── waveshare-175c.yml                  # 專屬精簡 CI：只編 1.75C + 跑安全審計 + 部署 Pages
    ├── esp32/
    │   ├── components/
    │   │   ├── muse/                           # 僅 5 處最小化掛鉤（Hook）
    │   │   └── muse_hk_voice/                  # 新增獨立元件（Config/Console/STT/TTS/Preset）
    │   ├── devices/
    │   │   └── sdkconfig.muse-hk-workshop      # 統一韌體設定檔片段
    │   └── tools/hk_l10n/                      # LocAI 抽取、審校與生成 .inc 腳本
    └── web-flasher/                            # 精簡改版：鎖定 1.75C + 4 步工作坊燒錄與設定引導
```

### 2.2 統一韌體編譯疊加順序（`sdkconfig.muse-hk-workshop`）
CI 單一建置任務疊加下列官方與自訂片段（順序固定）：
1. `sdkconfig.defaults`
2. `devices/sdkconfig.muse`
3. `devices/sdkconfig.muse-waveshare-s3-175c`
4. `devices/sdkconfig.muse-waveshare-s3-175c-wifi-portal`（手機 Wi-Fi 配網支援）
5. `devices/sdkconfig.muse-wakeword`（官方原生 ExecuTorch「Hey Muse」英文喚醒詞）
6. `devices/sdkconfig.muse-cjk-noto-tc`（官方原生 Noto Sans TC 16px 繁中字型）
7. `devices/sdkconfig.muse-hk-workshop`（啟用 `CONFIG_MUSE_HK_VOICE=y`、`CONFIG_MUSE_UI_LANG_BILINGUAL_HK=y`、`CONFIG_MUSE_TAP_TO_INTERRUPT=y`；同時顯式確認不啟用任何 eFuse/加密項目）

> **Phase 2 / Phase 3 預留接縫**：Phase 1 不啟用 `CONFIG_MUSE_PIXEL_AVATAR`（保留空間與穩定度），待 Phase 2 驗收時只需在 `sdkconfig.muse-hk-workshop` 追加選項並在 Web Flasher 增加「換裝工坊」分頁即可無痛升級，不破壞 Phase 1 NVS 格式。

### 2.3 GitHub Actions 流程（`waveshare-175c.yml`）
觸發條件：`push` 至 `main` 或手動 `workflow_dispatch`。
1. **Job 1 — `host-tests-and-flasher-tests`**：
   - 執行 `muse_hk_voice` C/C++ Host 單元測試；
   - 執行 `test_muse_lang_hk.py`（檢查每條繁中字串的 `%` 格式符與 Noto Sans TC 字型覆蓋）；
   - 執行 `web-flasher` Node.js 單元測試。
2. **Job 2 — `build-175c`**：
   - 於 `espressif/idf:v6.0.3` 容器建置 `waveshare-s3-175c` 統一韌體（開啟 ccache 加速，首次約 5–7 分鐘、後續增量約 2–3 分鐘）；
   - 執行 `verify_175c_safety.py` 強制執行第 1 節所有安全與大小斷言；
   - 使用官方 `web-flasher/make_manifest.py` 產出分區 `.bin` 與 `manifest.json`。
3. **Job 3 — `deploy-pages`**：
   - 組合精簡版 `web-flasher/` 與編譯產物，透過 `actions/deploy-pages` 發布至使用者個人 GitHub Pages（HTTPS，免設定網域即可在 Win / Mac Chrome 與 Edge 使用 Web Serial）。

---

## 3. 韌體架構設計（`muse_hk_voice` 與最小上游掛鉤）

### 3.1 獨立元件 `esp32/components/muse_hk_voice/` 職責劃分

| 檔案 | 單一職責 | 依賴介面 |
| :--- | :--- | :--- |
| `hk_voice_config.c/.h` | 讀寫 NVS namespace `hk_voice`，提供線程安全設定快照、預設值與「是否存在金鑰」查詢（絕不對外列印明文金鑰） | `nvs_flash`, `freertos` |
| `hk_tts_router.c/.h` | 實作官方 `muse_tts_provider_t` (`start`/`read`/`state`/`cancel`)，啟動獨立 PSRAM Task 依目前供應商發送 HTTPS 請求，將回應 MP3 寫入 64 KB PSRAM Ring Buffer；內建 `hk_tts_test_speak()` 支援現場測試發聲 | `muse_tts.h`, `esp_http_client`, `esp_crt_bundle` |
| `hk_stt_gemini.c/.h` | 實作 `muse_stt_provider_t` (`enabled`/`begin`/`audio`/`finish`/`cancel`)，錄音期間將 16 kHz PCM16 寫入 PSRAM WAV Buffer（上限 15s），放開按鍵後 Base64 串流或組裝請求呼叫 Gemini `generateContent`，解析純文字轉錄結果並釋放緩衝 | `esp_http_client`, `esp_crt_bundle`, `cJSON` |
| `hk_console.c/.h` | 處理 USB Wired Console 的 `ui_lang`、`voice.*` 設定指令與 `voice.status` / `voice.test`，並輸出標準 `@voice {...}` 回應 | `hk_voice_config.h`, `muse_console.h` |
| `hk_voice_presets.h` | 定義內建預設廣東話聲線清單（Fish Audio 公開廣東話男女聲 `reference_id`——實施階段實測驗證後填入並允許使用者自訂覆寫；Azure `zh-HK-HiuMaanNeural` / `zh-HK-WanLungNeural`）供機身設定切換 | 無 |

### 3.2 NVS 儲存結構（Namespace: `hk_voice`）

| NVS Key | 型別 | 預設值 | 說明 |
| :--- | :--- | :--- | :--- |
| `ui_lang` | `u8` | `1` (`zh_hk`) | `0` = English，`1` = 繁體中文（香港） |
| `stt_mode` | `u8` | `1` (`gemini`) | `0` = Muse 原生，`1` = Gemini 廣東話（無 Key 時自動降級至 `0`） |
| `stt_key` | `str` (≤ 128B) | `""` | Gemini API Key（僅有線 USB 可寫，永不回傳明文） |
| `stt_model` | `str` (≤ 48B) | `"gemini-2.5-flash-lite"` | Gemini 模型名稱（可由 Flasher 改為 `gemini-2.5-flash`） |
| `tts_mode` | `u8` | `1` (`fish`) | `0` = 靜音純字幕，`1` = Fish Audio，`2` = Azure Speech，`3` = OpenAI 相容 / 自訂 Relay |
| `tts_key` | `str` (≤ 128B) | `""` | TTS API Key（Azure 亦支援 `key` + `tts_region`） |
| `tts_voice` | `str` (≤ 96B) | 預設香港女聲 ID | Fish Audio `reference_id` / Azure voice name / OpenAI `voice` |
| `tts_region` | `str` (≤ 24B) | `"eastasia"` | Azure Speech 區域（香港預設 `eastasia`） |
| `tts_url` | `str` (≤ 192B) | `""` | 自訂 Relay URL 或 OpenAI 相容端點（僅允許 `https://` 或本機測試 `http://192.168.`/`10.`/`172.16.`） |
| `cantonese_hint` | `u8` | `1` | 當使用 Gemini STT 時，在送給 Muse 的轉錄前綴或提示規則控制回覆語境（可開關） |

> **防呆設計**：若使用者選擇 `fish` / `azure` / `relay` 但未填寫對應的 `tts_key`（`relay` 允許無 Key 若使用者自建免密內網服務，但必須有合法 URL），`hk_tts_router.start()` 會立即回傳 `false`，由官方 `muse_chat_session.cpp` 自動平穩降級為「靜音顯示繁中字幕」，**絕不卡死或當機**。

### 3.3 廣東話語音資料流（端到端）

```text
[使用者喊 "Hey Muse" 或按住上鍵說話]
        │
        ▼ (16 kHz mono PCM16)
  ┌──────────────────────────────────────────────────────────┐
  │ STT 分流 (muse_chat_session.cpp -> muse_stt.h)            │
  │  ├─ [stt_mode == gemini && stt_key 非空]                  │
  │  │     → PSRAM WAV 緩衝 (≤15s)                            │
  │  │     → HTTPS POST Gemini generateContent                │
  │  │        (Prompt: 精準轉錄香港廣東話口語為繁體中文，保留英文專有名詞) │
  │  │     → 取得純文字轉錄 → 送入 Muse POST /chat/stream      │
  │  │     (若網路失敗或逾時 10s：顯示明確錯誤字幕並結束本輪，不崩潰) │
  │  └─ [stt_mode == muse 或未設 Gemini Key]                  │
  │        → 維持官方原生語音上傳路徑（零改動）                  │
  └──────────────────────────────────────────────────────────┘
        │
        ▼ (Muse 處理一般問答 / 翻譯 / 文案 / Gmail 工具查詢)
  [Muse 回傳繁體中文回覆文字 delta -> message_done]
        │
        ▼ (官方 muse_tts.h Hook)
  ┌──────────────────────────────────────────────────────────┐
  │ TTS Router (hk_tts_router.c, PSRAM Task + 64KB RingBuf)  │
  │  ├─ fish  : POST https://api.fish.audio/v1/tts            │
  │  │          Header: Authorization: Bearer <key>, model: s1│
  │  │          Body: {"text":..., "reference_id":...,        │
  │  │                 "format":"mp3", "mp3_bitrate":64}      │
  │  ├─ azure : POST https://<region>.tts.speech.microsoft.com│
  │  │               /cognitiveservices/v1                    │
  │  │          Header: Ocp-Apim-Subscription-Key: <key>      │
  │  │                  X-Microsoft-OutputFormat:             │
  │  │                    audio-24khz-48kbitrate-mono-mp3     │
  │  │          Body: SSML (<voice name="zh-HK-HiuMaanNeural">)│
  │  ├─ relay : POST <tts_url>                                │
  │  │          Header: Authorization: Bearer <key> (若有)     │
  │  │          Body: {"model":"tts-1","voice":<tts_voice>,   │
  │  │                 "input":<text>,"response_format":"mp3"}│
  │  └─ off   : start() 回傳 false → 靜音純字幕                 │
  └──────────────────────────────────────────────────────────┘
        │
        ▼ (MP3 串流讀取 read() → 官方 minimp3 解碼 → 喇叭播放 + 繁中字幕同步)
  [輕觸螢幕或按鍵中斷 → 官方呼叫 cancel() → 中止 HTTPS 並清空緩衝]
```

* **MP3 位元率選擇**：刻意要求 `48–64 kbps mono MP3`（語音清晰且每秒僅 6–8 KB），在場地 10 人共用 2.4 GHz Wi-Fi 時大幅降低頻寬擁擠與斷音風險。
* **喚醒詞與按鍵雙路徑統一支援**：因 `muse_wakeword_glue.c` 偵測到「Hey Muse」後同樣透過 `muse_voice.c` 呼叫 `muse_chat_turn_begin/audio/end`，將 `muse_stt.h` 掛載在 `muse_chat_session.cpp` 內即可同時支援免按鍵喚醒與按住上鍵對話，無需改動喚醒詞引擎。
* **文字清理**：送入 TTS 前自動過濾 Markdown 符號（`**`、`#`、`` ` ``、URL），並對超過 400 UTF-8 bytes 的長回覆（例如 Gmail 摘要）按標點分段請求或截斷保護，避免單次請求超時。

### 3.4 上游檔案最小掛鉤（5 個檔案）
1. **`esp32/components/muse/muse_stt.h`**（新增）＋ **`muse_chat_session.cpp`**：
   - 新增對稱於 `muse_tts.h` 的 4 函式 `muse_stt_provider_t` 註冊介面；
   - 在 `turn_begin` / `turn_audio` / `turn_end` / `turn_cancel` 入口判斷是否已註冊且 `enabled()` 為真；若是則走 `stt_provider` 轉錄並將文字交由既有 `POST /chat/stream`（保留語音輪次的 TTS 播放狀態，不像 `muse_chat_text_turn` 跳過 TTS）；否則 100% 走原碼。
2. **`esp32/components/muse/muse_app.c`**：
   - 啟動時呼叫 `hk_voice_init()`，註冊 `muse_tts_set_provider()` 與 `muse_stt_set_provider()`，並將 NVS 中的 `ui_lang` 套用到 `muse_lang_set_runtime()`。
3. **`esp32/components/muse/muse_lang.c` / `muse_lang.h`**：
   - 在 `CONFIG_MUSE_UI_LANG_BILINGUAL_HK` 啟用時，載入 `muse_lang_zh_hk.inc`（`STATUS`、`MESSAGES`、`MENU` 三張對照表）；
   - 新增 `muse_lang_set_zh_hk(bool on)` 與 `muse_lang_is_zh_hk(void)`：關閉時直接回傳原始英文鍵值，開啟時回傳港式繁中譯文；
   - 更新 `muse_lang_montserrat(font)`：為 Montserrat 14/16/20/28 靜態副本掛上 `.fallback = &muse_font_cjk_noto_tc_16`，讓所有設定頁與選單在繁體模式下正確顯示中英混排字體。
4. **`esp32/components/muse/muse_settings_ui.c`**：
   - 在設定首頁加入「**語言與語音 / Language & Voice**」入口（緊鄰 Sound），點擊後提供 4 個觸控項目：
     - **介面語言 / UI Language**：`繁體中文` ↔ `English`（即時更新並存 NVS，重繪設定頁即刻生效）
     - **廣東話朗讀 / Voice TTS**：`Fish Audio` → `Azure` → `Relay` → `關閉 (靜音)` 循環切換（旁註已設 Key / 未設 Key 狀態）
     - **廣東話識別 / Speech STT**：`Gemini 廣東話` ↔ `Muse 原生`
     - **測試發聲 / Test Voice**：點擊立刻播放測試句（需 Wi-Fi 連線）
5. **`esp32/components/muse/muse_ble.c`**：
   - 在 `run_command()` 中，當 `origin == MUSE_LINE_WIRED` 且指令前綴為 `ui_lang` 或 `voice.` 時交給 `hk_console_handle()`；無線 BLE 來源一律回傳 `error: wired USB only`；
   - 在 `report()` 的 `secret` 判定加入 `voice.stt_key`、`voice.tts_key`，杜絕明文印在 Serial Log。

---

## 4. 港式繁中翻譯管線（整合 `GameLocalization_Framework`）

1. **自動化抽取與回寫腳本（`esp32/tools/hk_l10n/`）**：
   - `extract_strings.py`：解析 `muse_lang.c`（參考 `PT_BR` 完整覆蓋範圍）與 `muse_settings_ui.c` 內的 UI 字串，產出標準 `strings_en.json`；同時抽取 `web-flasher/i18n.js` 的英文表。
   - 專屬風格檔 `hk_gadget_ui.yaml`（供 [GameLocalization_Framework](file:///V:/MCP/Cursor/GameLocalization_Framework/README.md) 的 `LocAI` 使用）：
     - 語氣：香港日常科技介面繁體中文（如「電量」「喚醒詞」「配對碼」「咪高峰」「廣東話朗讀」「重新連線」；禁用大陸用語如「麥克風」「連接埠」「固件升級中」等或依香港習慣統一）。
     - 長度約束：配合 466×466 圓形 AMOLED 螢幕邊緣裁切，狀態標題 ≤ 6 中文字、選單項 ≤ 8 中文字。
     - 佔位符鎖定：所有 `printf` 轉換碼（`%d%%`、`%.1fs`、`%s`）嚴格保持順序與型別一致。
   - `build_lang_inc.py` + `verify_zh_hk_glyphs.py`：
     - 驗證 `LocAI` 產出之每一條譯文格式符 100% 匹配；
     - 實際解析 `esp32/components/muse/fonts/muse_font_cjk_noto_tc_16.c` 內的 Unicode 碼點表，**驗證每一個中文字元都在 Noto Sans TC 字型檔內存在**（若出現任何缺字如罕見粵語口語字，立刻報錯並提示替換或確認），確保實機螢幕絕不出現「口口」豆腐字；
     - 生成乾淨的 `muse_lang_zh_hk.inc` 與 `web-flasher/i18n.js` 的 `zh-HK` 區塊。

---

## 5. 個人 Web Flasher 設計（Win / Mac 零預裝，4 步工作坊流程）

複刻官方 `web-flasher/`（保留 `vendor/esp-web-tools` 10.4.0、CSP `script-src 'self'`、本機 Flash 備份、寫入後讀回 `>version` 校驗），改為專攻 `Waveshare ESP32-S3-Touch-AMOLED-1.75C` 的 **港式繁中／英文雙語單頁工作坊引導介面**：

### 5.1 頁面結構（4 步驟進度卡片）
* **頂部狀態列**：語系切換（預設 `繁體中文（香港）` / `English`）＋ 瀏覽器相容檢查（非 Chrome/Edge 桌面版即顯示明確中文提示）＋ 進階折疊「備份目前裝置 Flash（建議首次測試使用）」。
* **Step 1 — 一鍵燒錄 1.75C 統一韌體**：
  - 鎖定唯一目標板：`Waveshare ESP32-S3-Touch-AMOLED-1.75C（港式廣東話工作坊版）`。
  - 提供燒後預設語言勾選（預設勾選 `繁體中文（香港）`；取消則維持 `English`）。
  - 點擊「連接並燒錄」→ 自動完成分區燒錄（不清除 NVS）→ 讀回 `@version` 確認版本吻合 → 自動寫入 `>ui_lang=...`。
* **Step 2 — 寫入 Muse SDK Token**：
  - 複用官方 `sdk-token.js`，格式預檢 `mgst_` 前綴。
  - **公用電腦保護（專為 Unwire 12 部 MacBook 設計）**：預設不勾選「在此電腦記住 Token」，並於頁面頂部與按鈕旁提供「一鍵清除本頁所有輸入的金鑰」按鈕，避免下一場或公用電腦外洩。
* **Step 3 — 廣東話語音精靈（STT & TTS 設定）**：
  - 連接後自動發送 `>voice.status` 顯示目前狀態（例如「Gemini Key：已設定 ✓」「Fish Audio Key：已設定 ✓」）。
  - **語音輸入（STT）區塊**：選擇 `Gemini 廣東話`（預設）或 `Muse 原生`；填寫個人 Gemini API Key（支援切換顯示/隱藏，可選填模型 `gemini-2.5-flash-lite` / `gemini-2.5-flash`）。
  - **廣東話朗讀（TTS）區塊**：下拉選擇引擎：
    - `Fish Audio`：填個人 API Key ＋ 預設香港廣東話聲線下拉選單（附自訂 Voice ID 輸入欄）。
    - `Azure Speech`：填 Key ＋ 區域（預設 `eastasia`）＋ 聲線選單（`曉曼 HiuMaan` 女聲 / `雲龍 WanLung` 男聲）。
    - `OpenAI 相容 / 自訂 Relay URL`：填端點 URL ＋ 選填 Bearer Token ＋ 聲線名（方便工作坊萬一需要切換臨時中轉站，或日後接 MiniMax / ElevenLabs）。
    - `靜音純字幕`：不需任何 TTS Key。
  - **雙按鈕驗收**：
    1. 「寫入語音設定到裝置」→ 透過有線 USB 逐條發送 `>voice.*` 並讀回 `@voice` 確認全部成功。
    2. 「測試廣東話發聲（需已連 Wi-Fi）」→ 發送 `>voice.test`，開發板現場朗讀測試句，即時驗證金鑰與喇叭！
* **Step 4 — 機身微調 & 配對清單**：
  - 複用官方 `device-settings.js`（音量、亮度、喚醒詞 `Hey Muse` 開關、螢幕自動休眠）。
  - 內嵌精簡工作坊完成清單：① 手機 Muse App 開啟 Developer mode 配對 → ② 連上 2.4 GHz Wi-Fi → ③ 授權個人 Gmail Connector → ④ 講「Hey Muse」提問廣東話問題或查詢電郵。

### 5.2 安全與日誌防洩漏
- 所有 `voice.stt_key`、`voice.tts_key` 與 `sdk_token` 在前端 `flasher-core.js` 的 `SECRET_KEY_PATTERN` 強制遮罩，點「儲存除錯日誌」時只記錄 `***(len=N, sha256=xxxx)`，絕不寫入明文金鑰。
- 除 ESP Web Tools 燒錄與 Web Serial 外，網頁前端預設維持 `connect-src 'self'`（不把參加者的 API Key 經由瀏覽器傳到任何第三方伺服器；金鑰只經本地 USB 線直接送進參加者手上的 ESP32-S3！）。

---

## 6. 工作坊準備時間評估（對應 `workshop.pdf` 待 Ken 確認事項）

供你回覆 Unwire 參考的務實估計（以保守預留實機反覆測試與緩衝計算）：
1. **程式整合、個人 Web Flasher 上線與安全驗證**：約 **2–3 個工作日**（含 CI 自動建置、LocAI 港式繁中審校、STT/TTS 實機調試）。
2. **與 Unwire 示範機聯測（含公司 Android 輪流切換配對 + 場地 2.4 GHz Wi-Fi 壓力測試）**：建議安排於活動前 **至少 5–7 天**。
3. **10 人 2 小時現場流程優化建議**：
   - 因改用個人 Web Flasher，Unwire 的 12 部 MacBook **只需預裝最新版 Chrome，完全不需安裝 ESP-IDF / Python / 燒錄工具**。
   - 現場 19:00–19:40（40 分鐘）燒錄＋輸入 Token/Key＋配對流程會大幅縮短至約 20 分鐘；建議把省下來的 15–20 分鐘用來確保 Gmail 授權順利，或留作展示進階 DIY 玩法預告。

---

## 7. 驗證與驗收清單（Phase 1 完成定義）

- [ ] `tools/verify_175c_safety.py` 在 CI 強制檢查 `sdkconfig`（零 eFuse / 零 Secure Boot / 零 Flash Encryption / 正確 1.75C 板型與分區表 / `app.bin` < 3.75 MB）。
- [ ] `muse_hk_voice` Host C 測試全綠（含 NVS 讀寫、指令遮罩、無 Key 優雅降級、中斷取消、WAV 封裝、Gemini JSON 解析）。
- [ ] `verify_zh_hk_glyphs.py` 確認 100% 港式繁中 UI 字串皆覆蓋於 `muse_font_cjk_noto_tc_16.c` 且 `printf` 佔位符完全一致。
- [ ] Web Flasher Node.js 單元測試全綠，且 GitHub Pages 公開 URL 可在 Windows 與 macOS Chrome 正常載入並識別 1.75C 串口。
- [ ] 實機驗收（先完成 Flash 備份再刷入）：
  - [ ] 經 Web Flasher 一鍵燒錄並自動讀回版本號、寫入 Token 與語音設定。
  - [ ] 裝置機身「設定 → 語言與語音」可即時切換 繁體中文 / English 並正常顯示繁中選單與字幕（無豆腐字）。
  - [ ] 喊「Hey Muse」喚醒 → 講廣東話提問 → Gemini 正確轉錄 → Muse 回覆繁中字幕 → Fish Audio 朗讀廣東話 → 輕觸螢幕可即時打斷。
  - [ ] 切換 TTS 至 Azure / Relay / 靜音，以及切換 STT 至 Muse 原生皆即時生效且無需重刷。
  - [ ] 實測 Gmail 查詢與整理重點正常運作。
  - [ ] 實測從異常狀態／任意狀態均可透過官方 Web Flasher 或備份檔完整還原。
