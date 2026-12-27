# Hey Muse HK — 廣東話 TTS 中繼（Edge Neural 免費 ＋ MiniMax 串流）

單一輕量中繼同時支援：
1. **Microsoft Edge Neural TTS**（完全免費、免信用卡、免 API Key）
2. **MiniMax `t2a_v2` 串流**（`speech-2.8-turbo` / `speech-2.6-turbo` / `speech-02-turbo`，自動帶 `language_boost: "Chinese,Yue"` 並即時將 SSE hex 解碼為 MP3 串流）

## 快速啟動（Windows PowerShell）
```powershell
.\tools\hk_edge_tts_relay\start_relay.ps1
```

## 在 Web Flasher 步驟 3 填入設定（選「OpenAI 相容 / 自訂中繼」）
- **中繼網址（URL）**：`http://<本機內網IP>:5050/v1/audio/speech`（自動按模型切換後端）

### 模式 A：Microsoft Edge（免費・工作坊推薦）
- **API Key**：留空
- **模型（Model）**：`tts-1`
- **語音（Voice）**：`zh-HK-HiuMaanNeural`（曉曼女聲） / `zh-HK-HiuGaaiNeural`（曉佳活潑女聲） / `zh-HK-WanLungNeural`（雲龍男聲）

### 模式 B：MiniMax（高自然度粵語・支援克隆聲）
- **API Key**：貼上你的 MiniMax API Key（中繼只透過 HTTPS 轉發，不會寫入日誌）
- **模型（Model）**：
  - 國際版（`api.minimax.io`）：`speech-2.8-turbo`、`speech-2.6-turbo` 或 `speech-02-turbo`
  - 中國版帳號（`api.minimaxi.com`）：在模型後加 `@cn`（例如 `speech-2.8-turbo@cn`），或改用 URL `/minimax-cn/v1/audio/speech`
- **語音（Voice）**：
  - `Cantonese_CuteGirl`（可愛女孩，簡寫 `cute`）
  - `Cantonese_GentleLady`（溫柔女聲，簡寫 `gentle`）
  - `Cantonese_KindWoman`（親切女聲，簡寫 `kind`）
  - `Cantonese_ProfessionalHost（F）`（專業女主持，簡寫 `hostf`）
  - `Cantonese_PlayfulMan`（活潑男聲，簡寫 `playful`）
  - `Cantonese_ProfessionalHost（M）`（專業男主持，簡寫 `hostm`）
  - 或貼上你帳號內自訂克隆的 `voice_id`
