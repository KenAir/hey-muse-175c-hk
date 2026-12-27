# Hey Muse HK — Cloudflare Worker 免費雲端粵語 TTS 中繼（出街熱點通用）

**完全免費（每日 100,000 次免費請求）、免信用卡！**
部署後會得到一條公開 `https://hey-muse-hk-tts-relay.<你的子網域>.workers.dev/v1/audio/speech` 網址，帶 Hey Muse 出街連手機 4G/5G 熱點都隨時發聲，並自動按模型名稱切換 **Edge Neural（免費）** 或 **MiniMax `t2a_v2` 串流**。

---

## 方法 A：Cloudflare 網頁後台直接貼上部署（免安裝任何指令工具・60 秒完成）

1. 免費註冊 Cloudflare 帳號（https://dash.cloudflare.com/sign-up，**毋須填信用卡**）。
2. 在左側選單打開 **Workers & Pages** → **Create** → **Create Worker**。
3. 取一個名字（例如 `hey-muse-hk-tts-relay`），按 **Deploy**。
4. 按 **Edit code**，全選刪除原本範例程式碼，把本資料夾的 [`worker_standalone.js`](./worker_standalone.js) 完整內容複製貼上。
5. 按右上角 **Deploy** 即完成！
6. 打開你的網址 `https://<你的 Worker 名稱>.<你的子網域>.workers.dev/health`，見到 `{"ok":true,...}` 即代表部署成功。

---

## 方法 B：使用 Wrangler CLI 部署（進階／開發者）

1. 在 PowerShell 進入本目錄並登入＋部署：
   ```powershell
   cd tools\hk_tts_worker
   npx wrangler login
   npx wrangler deploy
   ```
2. 部署完成後終端機會顯示你的專屬網址，例如：
   `https://hey-muse-hk-tts-relay.<your-subdomain>.workers.dev`
   用瀏覽器打開 `https://.../health`，見到 `{"ok":true,...}` 即成功！

---

## 在 Hey Muse Web Flasher 步驟 3 填入設定

### 用免費 Edge Neural（免信用卡・工作坊推薦）
在「廣東話發聲引擎（TTS）」選 **「Cloudflare Edge TTS（免費・免信用卡・工作坊推薦）」**：
- **聲線**：直接從下拉選單揀 `曉佳・活潑女聲` / `曉曼・自然女聲` / `雲龍・沉穩男聲`
- **Cloudflare Worker 網址**：`https://<你的 Worker 名稱>.<你的子網域>.workers.dev/v1/audio/speech`
- **API Key**：留空（如欲鎖定密碼，於 Worker Settings → Variables and Secrets 新增 `RELAY_API_KEY`）

### 用 MiniMax Global（個人日常推薦・最自然廣東話）
**推薦直接原生連線**：新版韌體已支援最長 **512 字元** 的 MiniMax Global API Key，在步驟 3 直接選 **「MiniMax Global（推薦，極自然廣東話）」** 並從下拉選單揀模型及聲線即可，無須經過 Worker！

**如仍想經 Cloudflare Worker 中繼**（例如使用中國區 `api.minimaxi.com` `@cn` 端點，或想把 Key 存於雲端加密 Secret），請選 **「OpenAI 相容 / 自訂中繼（進階）」**：
- **若你唔想把 MiniMax Key 存入裝置（或超過 512 字元）**：請把 Key 存為 Worker 加密 Secret（不受長度限制、不經裝置傳輸），並同時設定一條短密碼作 `RELAY_API_KEY` 保護你的額度：
  ```powershell
  npx wrangler secret put MINIMAX_API_KEY
  npx wrangler secret put RELAY_API_KEY
  ```
  然後在 Web Flasher 步驟 3 的 **TTS API Key** 填入你剛設定的短密碼（`RELAY_API_KEY`）即可。
- **若直接轉發**：可把 MiniMax Key（≤ 512 字元）貼到 Web Flasher 步驟 3 的 **TTS API Key**（Worker 直接轉發給 MiniMax，不儲存金鑰）。
- **模型（Model）**：`speech-2.8-turbo`（或 `speech-2.6-turbo` / `speech-02-turbo`；如屬中國區 `api.minimaxi.com` 帳號請填 `speech-2.8-turbo@cn`）
- **語音（Voice）**：`Cantonese_CuteGirl` / `Cantonese_GentleLady` / `Cantonese_KindWoman` / `Cantonese_PlayfulMan` / `Cantonese_ProfessionalHost（F）` / `Cantonese_ProfessionalHost（M）`（或簡寫 `cute` / `gentle` / `kind` / `playful` / `hostf` / `hostm`，或自訂克隆聲 ID）

> 如想限制只給自己用 Edge 路由，可執行 `npx wrangler secret put RELAY_API_KEY` 設定自訂密碼，再將密碼填到 Web Flasher 的 TTS API Key。
> 如某個 Cloudflare 邊緣節點 IP 偶爾被微軟 Edge 端點限流（回 502），MiniMax 路由完全不受影響，或可於家中使用 `tools/hk_edge_tts_relay/start_relay.ps1`。
