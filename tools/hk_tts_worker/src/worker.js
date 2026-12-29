// Hey Muse 1.75C HK — Zero-credit-card Cloudflare Worker Cantonese TTS Relay.
// Supports both Microsoft Edge Neural TTS (free) and MiniMax t2a_v2 streaming
// (speech-2.8-turbo / speech-2.6-turbo / speech-02-turbo) via OpenAI-compatible
// POST /v1/audio/speech (MP3 streaming).

import {
  CHROMIUM_MAJOR_VERSION,
  EDGE_WSS_BASE,
  SEC_MS_GEC_VERSION,
  generateSecMsGecV2,
  randomHex,
} from "./edge_drm.js";

const DEFAULT_EDGE_VOICE = "zh-HK-HiuMaanNeural";
const DEFAULT_EDGE_PITCH = "+0Hz";
const DEFAULT_MINIMAX_MODEL = "speech-2.8-turbo";
const DEFAULT_MINIMAX_VOICE = "Cantonese_CuteGirl";
const MINIMAX_IO_URL = "https://api.minimax.io/v1/t2a_v2";
const MINIMAX_CN_URL = "https://api.minimaxi.com/v1/t2a_v2";
const MAX_TEXT_CHARS = 1200;

const EDGE_VOICE_ALIASES = {
  "": DEFAULT_EDGE_VOICE,
  alloy: DEFAULT_EDGE_VOICE,
  hiumaan: "zh-HK-HiuMaanNeural",
  female: "zh-HK-HiuMaanNeural",
  hiugaai: "zh-HK-HiuGaaiNeural",
  lively: "zh-HK-HiuGaaiNeural",
  cute: "zh-HK-HiuGaaiNeural",
  wanlung: "zh-HK-WanLungNeural",
  male: "zh-HK-WanLungNeural",
};

const MINIMAX_VOICE_ALIASES = {
  "": DEFAULT_MINIMAX_VOICE,
  alloy: DEFAULT_MINIMAX_VOICE,
  cutegirl: "Cantonese_CuteGirl",
  cute: "Cantonese_CuteGirl",
  gentle: "Cantonese_GentleLady",
  gentlelady: "Cantonese_GentleLady",
  kind: "Cantonese_KindWoman",
  kindwoman: "Cantonese_KindWoman",
  hostf: "Cantonese_ProfessionalHost (F)",
  hostm: "Cantonese_ProfessionalHost (M)",
  "cantonese_professionalhost（f）": "Cantonese_ProfessionalHost (F)",
  "cantonese_professionalhost（f)": "Cantonese_ProfessionalHost (F)",
  "cantonese_professionalhost(f)": "Cantonese_ProfessionalHost (F)",
  "cantonese_professionalhost（m）": "Cantonese_ProfessionalHost (M)",
  "cantonese_professionalhost（m)": "Cantonese_ProfessionalHost (M)",
  "cantonese_professionalhost(m)": "Cantonese_ProfessionalHost (M)",
  playful: "Cantonese_PlayfulMan",
  playfulman: "Cantonese_PlayfulMan",
};

const ALLOWED_EMOTIONS = new Set([
  "happy",
  "sad",
  "angry",
  "fearful",
  "disgusted",
  "surprised",
  "calm",
  "fluent",
  "neutral",
]);

export function resolveEdgeVoice(raw, fallback = DEFAULT_EDGE_VOICE) {
  if (typeof raw !== "string") return fallback;
  const v = raw.trim();
  const mapped = EDGE_VOICE_ALIASES[v.toLowerCase()];
  if (mapped) return mapped;
  return /^[A-Za-z0-9_-]{3,64}$/.test(v) ? v : fallback;
}

export function resolveMinimaxVoice(raw, fallback = DEFAULT_MINIMAX_VOICE) {
  if (typeof raw !== "string") return fallback;
  const v = raw.trim();
  const mapped = MINIMAX_VOICE_ALIASES[v.toLowerCase()];
  if (mapped) return mapped;
  if (v && v.length <= 96 && !/[\r\n]/.test(v)) return v;
  return fallback;
}

export function clampSpeed(raw) {
  const n = Number(raw);
  if (!Number.isFinite(n)) return 1.0;
  return Math.max(0.5, Math.min(2.0, n));
}

export function speedToRate(raw) {
  const pct = Math.round((clampSpeed(raw) - 1.0) * 100);
  return `${pct >= 0 ? "+" : ""}${pct}%`;
}

export function resolvePitch(raw, fallback = DEFAULT_EDGE_PITCH) {
  if (typeof raw === "string" && /^[+-]\d{1,2}Hz$/.test(raw.trim())) {
    return raw.trim();
  }
  return fallback;
}

export function isMinimaxModel(model) {
  const m = String(model || "").trim().toLowerCase();
  return m.startsWith("speech-") || m.startsWith("minimax");
}

export function parseMinimaxModel(rawModel, forceCn = false, fallback = DEFAULT_MINIMAX_MODEL) {
  let model = String(rawModel || "").trim();
  let cn = Boolean(forceCn);
  if (model.toLowerCase().endsWith("@cn")) {
    cn = true;
    model = model.slice(0, -3).trim();
  } else if (model.toLowerCase().endsWith("@io")) {
    cn = false;
    model = model.slice(0, -3).trim();
  }
  if (!model || ["minimax", "minimax-cn", "tts-1"].includes(model.toLowerCase())) {
    model = fallback;
  }
  return { model, endpoint: cn ? MINIMAX_CN_URL : MINIMAX_IO_URL };
}

export function formatEdgeVoiceName(shortOrFull) {
  const v = String(shortOrFull || DEFAULT_EDGE_VOICE).trim();
  const m = v.match(/^([a-z]{2,}(?:-[A-Z][a-z]{3})?)-([A-Z]{2,})-(.+Neural)$/);
  if (!m) return v;
  let [, lang, region, name] = m;
  const dash = name.indexOf("-");
  if (dash !== -1) {
    region = `${region}-${name.slice(0, dash)}`;
    name = name.slice(dash + 1);
  }
  return `Microsoft Server Speech Text to Speech Voice (${lang}-${region}, ${name})`;
}

export function formatEdgeDate(d = new Date()) {
  const days = ["Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"];
  const months = ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"];
  const pad2 = (n) => String(n).padStart(2, "0");
  return (
    `${days[d.getUTCDay()]} ${months[d.getUTCMonth()]} ` +
    `${pad2(d.getUTCDate())} ${d.getUTCFullYear()} ` +
    `${pad2(d.getUTCHours())}:${pad2(d.getUTCMinutes())}:${pad2(d.getUTCSeconds())} ` +
    `GMT+0000 (Coordinated Universal Time)`
  );
}

export function escapeXml(s) {
  return String(s)
    .replaceAll("&", "&amp;")
    .replaceAll("<", "&lt;")
    .replaceAll(">", "&gt;")
    .replaceAll('"', "&quot;")
    .replaceAll("'", "&apos;");
}

export function hexToBytes(hex) {
  const clean = hex.trim();
  if (!clean || clean.length % 2 !== 0) return new Uint8Array(0);
  const out = new Uint8Array(clean.length / 2);
  for (let i = 0; i < out.length; i++) {
    out[i] = parseInt(clean.slice(i * 2, i * 2 + 2), 16);
  }
  return out;
}

export function extractEdgeAudioPayload(buf) {
  const bytes = buf instanceof Uint8Array ? buf : new Uint8Array(buf);
  if (bytes.byteLength < 2) return null;
  const headerLen = (bytes[0] << 8) | bytes[1];
  if (2 + headerLen > bytes.byteLength) return null;
  const headerText = new TextDecoder().decode(bytes.subarray(2, 2 + headerLen));
  if (!/(?:^|\r\n)Path:audio(?:\r\n|$)/.test(headerText)) return null;
  return bytes.subarray(2 + headerLen);
}

function jsonResp(obj, status = 200) {
  return new Response(JSON.stringify(obj), {
    status,
    headers: { "Content-Type": "application/json; charset=utf-8", "Cache-Control": "no-store" },
  });
}

function extractBearer(request) {
  const auth = (request.headers.get("Authorization") || "").trim();
  if (auth.toLowerCase().startsWith("bearer ")) return auth.slice(7).trim();
  return "";
}

function timingSafeEqualStr(a, b) {
  const enc = new TextEncoder();
  const ba = enc.encode(a);
  const bb = enc.encode(b);
  if (ba.length !== bb.length) return false;
  let diff = 0;
  for (let i = 0; i < ba.length; i++) diff |= ba[i] ^ bb[i];
  return diff === 0;
}

export function createMinimaxSseToMp3Stream(upstreamBody) {
  const decoder = new TextDecoder();
  let buffer = "";
  let gotStreamChunk = false;

  return new ReadableStream({
    async start(controller) {
      const reader = upstreamBody.getReader();
      try {
        while (true) {
          const { value, done } = await reader.read();
          if (done) break;
          buffer += decoder.decode(value, { stream: true });
          let nl;
          while ((nl = buffer.indexOf("\n")) !== -1) {
            const line = buffer.slice(0, nl).trim();
            buffer = buffer.slice(nl + 1);
            if (!line.startsWith("data:")) continue;
            const dataStr = line.slice(5).trim();
            if (!dataStr || dataStr === "[DONE]") continue;
            const evt = JSON.parse(dataStr);
            const code = evt?.base_resp?.status_code;
            if (code !== undefined && code !== null && code !== 0) {
              throw new Error(`minimax error ${code}: ${evt?.base_resp?.status_msg || "unknown"}`);
            }
            const hexAudio = evt?.data?.audio;
            const status = evt?.data?.status;
            if (!hexAudio) continue;
            if (status === 1) {
              gotStreamChunk = true;
              const chunk = hexToBytes(hexAudio);
              if (chunk.byteLength > 0) controller.enqueue(chunk);
            } else if (!gotStreamChunk) {
              const chunk = hexToBytes(hexAudio);
              if (chunk.byteLength > 0) controller.enqueue(chunk);
            }
          }
        }
        controller.close();
      } catch (err) {
        controller.error(err);
      } finally {
        reader.releaseLock();
      }
    },
  });
}

async function handleMinimax(request, payload, text, env, forceCn = false) {
  const serverKey = String(env?.MINIMAX_API_KEY || "").trim();
  const relayKey = String(env?.RELAY_API_KEY || "").trim();
  const bearer = extractBearer(request);
  let key = "";
  if (serverKey) {
    if (relayKey && !timingSafeEqualStr(bearer, relayKey)) {
      return jsonResp({ error: "unauthorized" }, 401);
    }
    key = serverKey;
  } else {
    key = bearer;
  }
  if (!key) {
    return jsonResp(
      { error: "missing MiniMax API key in Authorization header or MINIMAX_API_KEY secret" },
      401
    );
  }

  const { model, endpoint } = parseMinimaxModel(
    payload.model,
    forceCn || env?.MINIMAX_CN === "1",
    env?.DEFAULT_MINIMAX_MODEL || DEFAULT_MINIMAX_MODEL
  );
  const voice = resolveMinimaxVoice(
    payload.voice,
    env?.DEFAULT_MINIMAX_VOICE || DEFAULT_MINIMAX_VOICE
  );
  const speed = clampSpeed(payload.speed ?? 1.0);

  const voiceSetting = { voice_id: voice, speed, vol: 1.0, pitch: 0 };
  if (typeof payload.emotion === "string" && ALLOWED_EMOTIONS.has(payload.emotion.trim())) {
    voiceSetting.emotion = payload.emotion.trim();
  }

  const mmBody = {
    model,
    text,
    stream: true,
    stream_options: { exclude_aggregated_audio: true },
    language_boost: "Chinese,Yue",
    voice_setting: voiceSetting,
    audio_setting: {
      sample_rate: 32000,
      bitrate: 64000,
      format: "mp3",
      channel: 1,
    },
    output_format: "hex",
  };

  const upstream = await fetch(endpoint, {
    method: "POST",
    headers: {
      Authorization: `Bearer ${key}`,
      "Content-Type": "application/json",
    },
    body: JSON.stringify(mmBody),
  });

  if (!upstream.ok) {
    return jsonResp({ error: `minimax http ${upstream.status}` }, 502);
  }

  const ct = (upstream.headers.get("Content-Type") || "").toLowerCase();
  if (ct.includes("text/event-stream") && upstream.body) {
    const mp3Stream = createMinimaxSseToMp3Stream(upstream.body);
    return new Response(mp3Stream, {
      status: 200,
      headers: {
        "Content-Type": "audio/mpeg",
        "Cache-Control": "no-store",
      },
    });
  }

  // Non-streaming JSON fallback
  const obj = await upstream.json();
  const code = obj?.base_resp?.status_code;
  if (code !== undefined && code !== null && code !== 0) {
    return jsonResp(
      { error: `minimax error ${code}: ${obj?.base_resp?.status_msg || "unknown"}` },
      502
    );
  }
  const hexAudio = obj?.data?.audio;
  if (!hexAudio) return jsonResp({ error: "empty minimax audio" }, 502);
  return new Response(hexToBytes(hexAudio), {
    status: 200,
    headers: {
      "Content-Type": "audio/mpeg",
      "Cache-Control": "no-store",
    },
  });
}

const MT_ENDPOINT_URL = "https://dev.microsofttranslator.com/apps/endpoint?api-version=1.0";
const MT_SECRET_B64 =
  "oik6PdDdMnOXemTbwvMn9de/h9lFnfBaCWbGMMZqqoSaQaqUOqjVGm5NqsmjcBI1x+sS9ugjB55HEJWRiFXYFw==";
const MT_REFRESH_MARGIN_SEC = 300;
let mtTokenCache = { endpoint: null, expiredAt: 0 };

function b64ToBytes(b64) {
  const bin = atob(b64);
  const out = new Uint8Array(bin.length);
  for (let i = 0; i < bin.length; i++) out[i] = bin.charCodeAt(i);
  return out;
}

function bytesToB64(bytes) {
  let s = "";
  for (let i = 0; i < bytes.length; i++) s += String.fromCharCode(bytes[i]);
  return btoa(s);
}

function formatRfc1123Lower(d = new Date()) {
  return d.toUTCString().toLowerCase();
}

export async function signTranslatorEndpoint(urlStr = MT_ENDPOINT_URL, now = new Date()) {
  const hostPath = urlStr.split("://")[1];
  const encodedUrl = encodeURIComponent(hostPath);
  const uid = randomHex(16).toLowerCase();
  const formattedDate = formatRfc1123Lower(now);
  const toSign = `MSTranslatorAndroidApp${encodedUrl}${formattedDate}${uid}`.toLowerCase();
  const cryptoKey = await crypto.subtle.importKey(
    "raw",
    b64ToBytes(MT_SECRET_B64),
    { name: "HMAC", hash: { name: "SHA-256" } },
    false,
    ["sign"]
  );
  const sigBuf = await crypto.subtle.sign("HMAC", cryptoKey, new TextEncoder().encode(toSign));
  const sigB64 = bytesToB64(new Uint8Array(sigBuf));
  return `MSTranslatorAndroidApp::${sigB64}::${formattedDate}::${uid}`;
}

async function getTranslatorEndpoint() {
  const nowSec = Date.now() / 1000;
  if (mtTokenCache.endpoint && mtTokenCache.expiredAt > nowSec + MT_REFRESH_MARGIN_SEC) {
    return mtTokenCache.endpoint;
  }
  const resp = await fetch(MT_ENDPOINT_URL, {
    method: "POST",
    headers: {
      "Accept-Language": "zh-HK",
      "X-ClientVersion": "4.0.530a 5fe1dc6c",
      "X-UserId": "0f04d16a175c411e",
      "X-HomeGeographicRegion": "zh-HK",
      "X-ClientTraceId": randomHex(16).toLowerCase(),
      "X-MT-Signature": await signTranslatorEndpoint(MT_ENDPOINT_URL),
      "User-Agent": "okhttp/4.5.0",
      "Content-Type": "application/json; charset=utf-8",
      "Content-Length": "0",
    },
  });
  if (!resp.ok) {
    throw new Error(`mt endpoint http ${resp.status}`);
  }
  const data = await resp.json();
  if (!data?.r || !data?.t) {
    throw new Error("mt endpoint missing region or token");
  }
  let exp = nowSec + 540;
  try {
    const payloadB64 = data.t.split(".")[1].replaceAll("-", "+").replaceAll("_", "/");
    const pad = "=".repeat((4 - (payloadB64.length % 4)) % 4);
    const jwt = JSON.parse(atob(payloadB64 + pad));
    if (typeof jwt?.exp === "number") exp = jwt.exp;
  } catch {}
  mtTokenCache = { endpoint: data, expiredAt: exp };
  return data;
}

export function buildTranslatorSsml(text, voice, rate, pitch) {
  const prosodyPitch = /^[+-]\d{1,2}%$/.test(String(pitch || "")) ? pitch : "+0%";
  return (
    `<speak version='1.0' xmlns='http://www.w3.org/2001/10/synthesis' xml:lang='zh-HK'>` +
    `<voice name='${escapeXml(voice)}'>` +
    `<prosody rate='${escapeXml(rate)}' pitch='${escapeXml(prosodyPitch)}'>` +
    `${escapeXml(text)}` +
    `</prosody></voice></speak>`
  );
}

async function synthesizeViaTranslatorHttps(text, voice, rate, pitch) {
  const ep = await getTranslatorEndpoint();
  const url = `https://${ep.r}.tts.speech.microsoft.com/cognitiveservices/v1`;
  const ssml = buildTranslatorSsml(text, voice, rate, pitch);
  const resp = await fetch(url, {
    method: "POST",
    headers: {
      Authorization: ep.t,
      "Content-Type": "application/ssml+xml",
      "User-Agent": "okhttp/4.5.0",
      "X-Microsoft-OutputFormat": "audio-24khz-48kbitrate-mono-mp3",
    },
    body: ssml,
  });
  if (!resp.ok) {
    if (resp.status === 401 || resp.status === 403) {
      mtTokenCache = { endpoint: null, expiredAt: 0 };
    }
    throw new Error(`mt tts http ${resp.status}`);
  }
  const buf = new Uint8Array(await resp.arrayBuffer());
  if (buf.byteLength === 0) {
    throw new Error("mt tts returned 0 bytes");
  }
  return buf;
}

async function handleEdge(request, payload, text, env) {
  const relayKey = String(env?.RELAY_API_KEY || "").trim();
  if (relayKey) {
    const token = extractBearer(request);
    if (!timingSafeEqualStr(token, relayKey)) {
      return jsonResp({ error: "unauthorized" }, 401);
    }
  }

  const voice = resolveEdgeVoice(payload.voice, env?.DEFAULT_EDGE_VOICE || DEFAULT_EDGE_VOICE);
  const rate = speedToRate(payload.speed ?? 1.0);
  const pitch = resolvePitch(payload.pitch, env?.DEFAULT_EDGE_PITCH || DEFAULT_EDGE_PITCH);

  // Primary path on Cloudflare Workers: pure HTTPS POST to Microsoft Speech (no WS ASN block).
  let httpsErr = "";
  try {
    const mp3 = await synthesizeViaTranslatorHttps(text, voice, rate, payload.pitch);
    return new Response(mp3, {
      status: 200,
      headers: {
        "Content-Type": "audio/mpeg",
        "Content-Length": String(mp3.byteLength),
        "Cache-Control": "no-store",
      },
    });
  } catch (err) {
    httpsErr = err instanceof Error ? err.message : String(err);
  }

  // Fallback path: Edge ReadAloud WebSocket.
  const connId = randomHex(16).toLowerCase();
  const secMsGec = generateSecMsGecV2();
  const wsUrl =
    `${EDGE_WSS_BASE}&ConnectionId=${connId}` +
    `&Sec-MS-GEC=${secMsGec}&Sec-MS-GEC-Version=${SEC_MS_GEC_VERSION}`;

  const wsResp = await fetch(wsUrl, {
    headers: {
      Upgrade: "websocket",
      Pragma: "no-cache",
      "Cache-Control": "no-cache",
      Origin: "chrome-extension://jdiccldimpdaibmpdkjnbmckianbfold",
      "User-Agent":
        `Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 ` +
        `(KHTML, like Gecko) Chrome/${CHROMIUM_MAJOR_VERSION}.0.0.0 Safari/537.36 ` +
        `Edg/${CHROMIUM_MAJOR_VERSION}.0.0.0`,
      "Accept-Language": "en-US,en;q=0.9",
      Cookie: `muid=${randomHex(16)};`,
    },
  });

  const ws = wsResp.webSocket;
  if (!ws) {
    return jsonResp(
      { error: `edge websocket upgrade failed (status ${wsResp.status})` },
      502
    );
  }
  ws.accept();

  const dateStr = formatEdgeDate();
  const fullVoice = formatEdgeVoiceName(voice);
  const configMsg =
    `X-Timestamp:${dateStr}\r\n` +
    `Content-Type:application/json; charset=utf-8\r\n` +
    `Path:speech.config\r\n\r\n` +
    `{"context":{"synthesis":{"audio":{"metadataoptions":{"sentenceBoundaryEnabled":"true","wordBoundaryEnabled":"false"},"outputFormat":"audio-24khz-48kbitrate-mono-mp3"}}}}\r\n`;

  const ssml =
    `<speak version='1.0' xmlns='http://www.w3.org/2001/10/synthesis' xml:lang='en-US'>` +
    `<voice name='${escapeXml(fullVoice)}'>` +
    `<prosody pitch='${escapeXml(pitch)}' rate='${escapeXml(rate)}' volume='+0%'>` +
    `${escapeXml(text)}` +
    `</prosody></voice></speak>`;

  const ssmlMsg =
    `X-RequestId:${randomHex(16).toLowerCase()}\r\n` +
    `Content-Type:application/ssml+xml\r\n` +
    `X-Timestamp:${dateStr}Z\r\n` +
    `Path:ssml\r\n\r\n` +
    ssml;

  const { audioBytes, diag } = await new Promise((resolve) => {
    const chunks = [];
    let totalLen = 0;
    let settled = false;
    const txtPaths = [];
    let binCount = 0;
    let closeCode = null;
    let closeReason = "";
    let errMsg = "";

    const finish = () => {
      if (settled) return;
      settled = true;
      clearTimeout(timer);
      try {
        ws.close();
      } catch {}
      const merged = new Uint8Array(totalLen);
      let off = 0;
      for (const c of chunks) {
        merged.set(c, off);
        off += c.byteLength;
      }
      resolve({
        audioBytes: merged,
        diag: { closeCode, closeReason, txtPaths, binCount, errMsg, fullVoice, rate, pitch },
      });
    };

    const timer = setTimeout(() => {
      errMsg = "timeout";
      finish();
    }, 20000);

    ws.addEventListener("message", (event) => {
      if (settled) return;
      if (typeof event.data === "string") {
        const m = event.data.match(/Path:([^\r\n]+)/);
        if (m && txtPaths.length < 10) txtPaths.push(m[1].trim());
        if (event.data.includes("Path:turn.end")) {
          finish();
        }
        return;
      }
      binCount++;
      const audio = extractEdgeAudioPayload(event.data);
      if (audio && audio.byteLength > 0) {
        const copy = new Uint8Array(audio);
        chunks.push(copy);
        totalLen += copy.byteLength;
      }
    });

    ws.addEventListener("close", (ev) => {
      closeCode = ev?.code ?? null;
      closeReason = String(ev?.reason || "");
      finish();
    });

    ws.addEventListener("error", () => {
      errMsg = "ws_error";
      finish();
    });

    ws.send(configMsg);
    ws.send(ssmlMsg);
  });

  if (audioBytes.byteLength === 0) {
    return jsonResp({ error: "edge returned 0 audio bytes", httpsErr, diag }, 502);
  }

  return new Response(audioBytes, {
    status: 200,
    headers: {
      "Content-Type": "audio/mpeg",
      "Content-Length": String(audioBytes.byteLength),
      "Cache-Control": "no-store",
    },
  });
}

export default {
  async fetch(request, env) {
    const url = new URL(request.url);
    const path = url.pathname;

    if (request.method === "GET" && (path === "/" || path === "/health")) {
      return jsonResp({
        ok: true,
        service: "hey-muse-hk-tts-worker",
        version: "2026-12-27-v4",
        backends: ["edge", "minimax"],
        edge_voices: [
          "zh-HK-HiuMaanNeural",
          "zh-HK-HiuGaaiNeural",
          "zh-HK-WanLungNeural",
        ],
        minimax_voices: [
          "Cantonese_CuteGirl",
          "Cantonese_GentleLady",
          "Cantonese_KindWoman",
          "Cantonese_ProfessionalHost (F)",
          "Cantonese_PlayfulMan",
          "Cantonese_ProfessionalHost (M)",
        ],
      });
    }

    if (request.method !== "POST") {
      return jsonResp({ error: "method not allowed" }, 405);
    }

    const routes = {
      "/v1/audio/speech": "auto",
      "/edge/v1/audio/speech": "edge",
      "/minimax/v1/audio/speech": "minimax",
      "/minimax-cn/v1/audio/speech": "minimax-cn",
    };
    const forced = routes[path];
    if (!forced) {
      return jsonResp({ error: "not found" }, 404);
    }

    let payload;
    try {
      payload = await request.json();
    } catch {
      return jsonResp({ error: "invalid json" }, 400);
    }
    if (!payload || typeof payload !== "object") {
      return jsonResp({ error: "json body must be an object" }, 400);
    }
    if (typeof payload.input !== "string" || !payload.input.trim()) {
      return jsonResp({ error: "missing input text" }, 400);
    }
    const text = payload.input.trim().slice(0, MAX_TEXT_CHARS);

    if (forced === "minimax") return handleMinimax(request, payload, text, env, false);
    if (forced === "minimax-cn") return handleMinimax(request, payload, text, env, true);
    if (forced === "edge") return handleEdge(request, payload, text, env);
    if (isMinimaxModel(payload.model)) return handleMinimax(request, payload, text, env, false);
    return handleEdge(request, payload, text, env);
  },
};
