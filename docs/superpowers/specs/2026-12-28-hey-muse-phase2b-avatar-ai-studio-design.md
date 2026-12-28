# Hey-Muse Phase 2B — Muse 造型工坊升級設計（AI 咒語產生器、3×2 自動切格、單格上傳與 `.mspix` 匯入預覽）

> **日期**：2026-12-28  
> **範圍**：`repo/web-flasher/` 純前端升級（零韌體改動、零後端依賴、嚴格維持 CSP 與本機隱私保證）

---

## 1. 背景與目標

Phase 2 讓使用者能在瀏覽器步驟 5「Muse 造型工坊」換裝 5 款內建電子寵物（`MSPIX02`）或上傳單張靜態圖片（`MSPIX01`）。然而實際使用上有三個明顯門檻：

1. **DIY 圖片格式模糊**：無美術／設計軟件背景的使用者不清楚該上傳什麼圖，也不容易做出能隨裝置狀態切換表情的多動作造型。
2. **缺乏多動作 DIY 流程**：裝置與 `avatar-pack.js` 原生已支援 64 KB 內的 `MSPIX02` 多動作封包，但 DIY 介面只開放單張靜態圖。
3. **`.mspix` 只出不進**：下載的 `.mspix` 檔無法拖回網頁預覽或直接重新寫入裝置。

本次升級在不增加任何後端服務或修改韌體的前提下，達成以下四個目標：
1. **內建 AI 咒語產生器**（以實測驗證通過的 3×2 六動作範本為藍本）：輸入角色主題、選擇畫風、自由微調 Prompt，提供「複製並開啟 Gemini」、「一鍵帶入 ChatGPT」、「複製咒語」三個按鈕。
2. **整合 6 動作 DIY 流程（`MSPIX02`）**：支援整張 3×2 表情圖紙一鍵智慧切格，同時保留 6 個動作格子獨立點擊／拖放逐張上傳與單格替換，並保留原有「單張靜態圖（`MSPIX01`）」模式。
3. **高解析去白底與選配封閉白縫清理**：於原圖高解析度階段先去白底再縮放至目標像素，並新增可勾選的「清除封閉白縫（例：尾巴／手臂間隙）」選項，兼顧保留眼中高光與白色角色安全。
4. **原生 `.mspix` 匯入預覽與寫入**：純前端解碼與 CRC32 校驗 `MSPIX01` / `MSPIX02`，即時在右側圓屏預覽並一鍵經 USB 寫入裝置。

---

## 2. 模組架構與邊界

為避免 `page.js` 過度膨脹，採清楚的純函式模組分離：

| 檔案 | 職責 | 依賴 |
|---|---|---|
| `web-flasher/avatar-pack.js` | 原有 `MSPIX01`/`MSPIX02` 編碼器 + **新增 `decodeMspix(bytes)`** 解碼與完整校驗 | 零 DOM 依賴 |
| `web-flasher/avatar-studio.js`（新增） | AI 咒語範本產生與同步、ChatGPT/Gemini 啟動 URL、智慧 3×2 白縫切格、高解析去白底與選配封閉白縫清理、確定性盒式縮放（Box Downsample） | 零 DOM 依賴 |
| `web-flasher/index.html` | 步驟 5 DIY 區塊 UI（模式切換、AI 咒語產生器、3×2 拖放區、6 動作縮圖上傳格、去白縫選項、`.mspix` 匯入按鈕、第 6 顆「開心」預覽按鈕） | 維持現有嚴格 CSP |
| `web-flasher/page.js` | 狀態機串接（Pet / DIY 6-action / DIY single / Imported `.mspix`）、6 格縮圖渲染、右側圓屏即時動畫／多動作預覽與 USB 寫入 | 依賴上述模組 |
| `web-flasher/i18n.js` | `zh-HK` / `en` / `ja` 三語完整對齊 | 無 |
| `web-flasher/tests/avatar-pack.test.mjs` | 補充 `decodeMspix()` 雙版本往返與損毀封包拒收測試 | `node:test` |
| `web-flasher/tests/avatar-studio.test.mjs`（新增） | Prompt 同步、1:1 與 3:2 智慧切格、高解析去背／封閉白縫清理、6 動作編譯跨驗 Python `validate_pack` | `node:test` |

---

## 3. 詳細設計

### 3.1 AI 咒語產生器（範本 A 藍本）

- **介面欄位**：
  - `角色主題`（`<input id="avatar-ai-subject">`）：placeholder 使用無版權疑慮的中性範例（`例如：可愛柴犬、戴漁夫帽的橘貓、香港菠蘿包精靈`），使用者可自由輸入任意角色名稱。
  - `畫風`（`<select id="avatar-ai-style">`）：
    - `sticker`（預設）：可愛貼圖風（粗深色外框、飽和平塗賽璐珞、64×64 極清晰）
    - `pixel`：復古像素風（32-bit 像素精靈、俐落深色外框、有限鮮明調色盤）
    - `clay`：Q 版 3D 盲盒公仔風（霧面公仔質感、清晰外輪廓對比、無地面陰影）
  - `Prompt 模板（可自由修改）`（`<textarea id="avatar-ai-prompt">`）：
    - 預設載入經驗證的英文 3×2 六動作指令，開頭明確帶 `Generate an image:` 提高 Gemini 自動觸發生圖機率；嚴格要求 `#FFFFFF` 純白背景、無陰影、無格線、無文字標籤、封閉深色外框與 6 個動作順序（`Idle / Listening / Thinking / Speaking / Happy / Tapped`）。
    - 使用者修改「角色主題」或「畫風」時，僅精準更新 `Subject:` 行或 `- Visual style:` 行，保留使用者對其他動作描述的手動調整。
    - 附「重設預設模板」小按鈕（`#avatar-ai-reset`）。
- **三個發送／複製按鈕**：
  1. **✨ 複製咒語並開 Gemini**（主力按鈕）：透過 `navigator.clipboard.writeText(prompt)` 複製完整 Prompt，並以 `window.open("https://gemini.google.com/app", "_blank", "noopener,noreferrer")` 開啟 Gemini 新分頁；畫面顯示明確步驟提示（*「已複製咒語！請在 Gemini 分頁按 Ctrl+V 貼上並點選『建立圖片』，完成後下載圖片拖入下方即可自動切格。」*）。
     - *技術說明*：`gemini.google.com` 原生不支援 URL 參數預填，且瀏覽器同源安全機制禁止跨分頁注入或點擊「建立圖片」，故採一鍵複製＋開啟分頁並輔以 `Generate an image:` 提示為最佳可靠實作。
  2. **🚀 一鍵帶入 ChatGPT**：複製完整 Prompt 作為備援，並開啟 `https://chatgpt.com/?q=<encodeURIComponent(prompt)>`（ChatGPT 原生支援 `?q=` 預填）。
  3. **📋 複製咒語**：純複製完整 Prompt，供其他生圖工具使用。

### 3.2 智慧 3×2 自動切格＋6 動作獨立上傳整合

在「DIY 自訂造型」分頁提供兩種製作子模式（按鈕切換），並支援隨時匯入 `.mspix`：

1. **6 動作互動（`MSPIX02`，推薦預設）**：
   - **上方：3×2 表情圖紙／`.mspix` 一鍵拖放區**：
     - 拖入 PNG / JPEG / WebP → 執行 `sliceSpriteSheet3x2()`：
       1. 計算前景像素遮罩（非純白 `min(r,g,b) < 230 || spread > 22`）。
       2. 在垂直中段 `35%–65%` 尋找前景像素數最少的最寬連續白縫中點作為橫向切線 `ySplit`。
       3. **上下兩列各自獨立**在 `22%–45%` 與 `55%–78%` 尋找兩條最寬白縫中點 `xSplit1`、`xSplit2`（相容 1:1 正方形與 3:2 橫向圖，並容許每列角色尾巴／手勢左右偏移）。
       4. 於 6 個格子內各抓緊密前景邊界框（向外各留 4px 安全邊），以 6 格最大邊長作為統一縮放基準、水平置中並底邊對齊（`padRatio = 0.08`），避免角色切換動作時忽大忽小或上下跳動。
       5. 切格結果直接填入下方 6 個動作槽並即時編譯為 `MSPIX02`。
     - 若拖入的檔案副檔名為 `.mspix`（或具有 `MSPIX01`/`MSPIX02` magic bytes），自動切換進入 `.mspix` 匯入預覽狀態。
   - **下方：6 個動作縮圖格（3 欄 × 2 列）**：
     - 固定對應 `idle`（待機）、`listening`（聆聽）、`thinking`（思考）、`speaking`（說話）、`happy`（開心）、`tap`（輕拍）。
     - 每格顯示黑底圓形微縮預覽、動作名稱、點擊／拖放單獨上傳或替換該動作圖片，以及單格清除按鈕（`×`）。
     - **零 3×2 也能玩**：使用者可直接點選格子逐一上傳 1–6 張普通圖片／貼圖。只要 `idle` 有圖即可編譯打包；未填入的其他動作在打包時可省略（由韌體依 `PIXEL_AVATAR.md` 規則自動回退至 `idle`）。
   - **容量與畫質預設**：
     - 解析度：`64×64`（預設，6 動作 48 色約 **48.7 KB / 64 KB**）或 `48×48`（約 **28 KB / 64 KB**）。
     - 色彩數：`48 色（推薦）` / `64 色（約 49 KB）` / `24 色（復古）`。

2. **單張靜態圖（`MSPIX01`）**：
   - 完整保留既有 Phase 2 單張上傳體驗（`96×96` 約 18 KB / `64×64` 約 8 KB、完整置中／填滿圓屏、去白底、抖動漸層），亦支援在此區拖入 `.mspix`。

### 3.3 高解析去白底與選配「清除封閉白縫」

- **高解析階段去背（`removeWhiteHighRes`）**：
  - 在縮放至 `64×64`／`96×96` **之前**先於原圖執行四連通外框 BFS 去白底（若原圖已含透明背景則直接保留原 Alpha），避免縮圖後細窄間隙被抗鋸齒黏合。
  - 對緊鄰透明背景的 1 像素偏白抗鋸齒邊緣做柔化降權，確保黑色 AMOLED 螢幕上無白毛邊。
- **選配「清除封閉白縫（例：尾巴／手臂間隙）」**（`#avatar-remove-holes`，預設關閉）：
  - 勾選時，掃描未被外框 BFS 碰到的內部純白連通塊（種子門檻 `minC >= 240 && spread <= 16`，擴展門檻 `minC >= 225 && spread <= 26`）；僅當該連通塊面積 `>= Math.max(450, Math.round(w * h * 0.0008))` 且不超過角色前景面積 18% 時轉為透明，既能清掉尾巴與身體間的封閉背景三角，又不會誤刪小面積眼中高光（約 170–270 px），且預設關閉以避免傷到熊貓、白貓等大面積白色毛皮。

### 3.4 `.mspix` 匯入解碼與圓屏預覽

- 在 `avatar-pack.js` 新增 `decodeMspix(bytes)`：
  - 嚴格驗證 magic（`MSPIX01\0` 或 `MSPIX02\0`）、長度上限 `<= 65,536`、`total_size === bytes.length`、寬高 `16..128`、`flags === 0`、`capabilities === 15`、`header_crc`、`payload_crc`，以及每幀的 `frame_crc`、調色盤索引界線與至少一個不透明像素。
  - 解碼為標準 RGBA 幀陣列，直接送入右側圓屏預覽（`MSPIX02` 支援 6 個動作按鈕即時切換與動畫播放；`MSPIX01` 顯示靜態預覽）。
  - 匯入後直接點擊「寫入造型到裝置」即可沿用既有 `AvatarUploadSession.installPack()`（內部自動 `bindPack` 綁定當前配對金鑰）。
- 在 DIY 面板按鈕區新增 **「📂 匯入 `.mspix`」** 按鈕（與拖放區雙入口），並在右側動作預覽列補上第 6 顆 **「開心（`happy`）」** 按鈕。

---

## 4. 錯誤處理與邊界情況

| 情境 | 處理方式 |
|---|---|
| 剪貼簿 API 失敗（例如非 HTTPS 或瀏覽器權限受限） | 退回選取 `<textarea>` 並提示手動複製，仍開啟目標分頁不中斷流程 |
| 3×2 圖紙全白或某一格空白（切格失敗） | 顯示明確本地化錯誤訊息（提示改用純白背景 3×2 圖或改用下方單格手動上傳），不覆蓋既有有效造型 |
| 6 動作檔案超過 65,536 bytes（極端情況） | 顯示明確錯誤並提示切換為 `48×48` 或減少色彩數 |
| 匯入損毀／竄改／非法的 `.mspix` 檔 | `decodeMspix()` 拋出固定錯誤碼，UI 顯示本地化錯誤並保持原本狀態不受影響 |
| 6 動作模式未放 `idle` 僅放其他動作 | 自動提示「至少需要上傳『待機』圖片」並暫時停用寫入與下載按鈕 |
| 裝置 USB 埠被步驟 3/4/6 佔用 | 完全沿用現有 `portBlocked()` 互斥鎖 |

---

## 5. 驗證與測試計畫

1. **自動化單元測試（`node --test web-flasher/tests/*.test.mjs`）**：
   - `avatar-pack.test.mjs`：`decodeMspix()` 驗證 `MSPIX01` 與 `MSPIX02` 像素與動作往返無損，並測遍 6 種損毀封包拒收案例。
   - `avatar-studio.test.mjs`：Prompt 範本產生與自訂編輯保留、ChatGPT URL 編碼、1:1 與 3:2 合成圖紙智慧切格零裁切、高解析去白底與 `removeEnclosedHoles` 保留眼中高光驗證，以及編譯 6 動作 `MSPIX02` 送入上游 Python `avatar_pixel.validate_pack()` 零錯誤驗證。
   - `i18n.test.mjs`：確認 `zh-HK` / `en` / `ja` 所有新增鍵名 100% 對齊零遺漏。
2. **推送與 CI 驗證**：
   - 推送至 `KenAir/hey-muse-175c-hk` 後確認 GitHub Actions `waveshare-175c.yml`（全套測試 + Pages 部署）全綠。
