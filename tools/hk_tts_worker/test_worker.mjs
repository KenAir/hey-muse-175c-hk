import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import test from "node:test";

import { readFileSync } from "node:fs";
import { generateSecMsGecV2 } from "./src/edge_drm.js";
import {
  buildTranslatorSsml,
  createMinimaxSseToMp3Stream,
  extractEdgeAudioPayload,
  formatEdgeDate,
  formatEdgeVoiceName,
  hexToBytes,
  isMinimaxModel,
  parseMinimaxModel,
  resolveEdgeVoice,
  resolveMinimaxVoice,
  signTranslatorEndpoint,
  speedToRate,
} from "./src/worker.js";
import standaloneWorker, {
  generateSecMsGecV2 as standaloneGenerateSecMsGecV2,
} from "./worker_standalone.js";

test("generateSecMsGecV2 matches Python edge-tts v7.4.3 bit-for-bit", () => {
  const timestamps = [1700000000, 1735280000, 1766830000, 1798370000, 1800000123];
  const pyOut = execFileSync(
    "python",
    [
      "-c",
      "import json, sys; from edge_tts.drm import generate_sec_ms_gec_v2; " +
        "ts = [int(x) for x in sys.argv[1:]]; " +
        "print(json.dumps([generate_sec_ms_gec_v2(t) for t in ts]))",
      ...timestamps.map(String),
    ],
    { encoding: "utf-8" }
  );
  const expected = JSON.parse(pyOut);
  timestamps.forEach((ts, idx) => {
    const actual = generateSecMsGecV2(ts);
    assert.equal(actual, expected[idx], `mismatch for timestamp ${ts}`);
  });
});

test("model and voice routing helpers", () => {
  assert.equal(isMinimaxModel("speech-2.8-turbo"), true);
  assert.equal(isMinimaxModel("speech-02-turbo@cn"), true);
  assert.equal(isMinimaxModel("tts-1"), false);

  assert.deepEqual(parseMinimaxModel("speech-2.8-turbo", false), {
    model: "speech-2.8-turbo",
    endpoint: "https://api.minimax.io/v1/t2a_v2",
  });
  assert.deepEqual(parseMinimaxModel("speech-2.6-turbo@cn", false), {
    model: "speech-2.6-turbo",
    endpoint: "https://api.minimaxi.com/v1/t2a_v2",
  });

  assert.equal(resolveEdgeVoice("hiugaai"), "zh-HK-HiuGaaiNeural");
  assert.equal(resolveEdgeVoice("alloy"), "zh-HK-HiuMaanNeural");
  assert.equal(
    formatEdgeVoiceName("zh-HK-HiuGaaiNeural"),
    "Microsoft Server Speech Text to Speech Voice (zh-HK, HiuGaaiNeural)"
  );
  assert.equal(
    formatEdgeVoiceName("zh-HK-HiuMaanNeural"),
    "Microsoft Server Speech Text to Speech Voice (zh-HK, HiuMaanNeural)"
  );
  assert.equal(
    formatEdgeDate(new Date("2026-12-27T12:25:05Z")),
    "Sun Dec 27 2026 12:25:05 GMT+0000 (Coordinated Universal Time)"
  );
  assert.equal(resolveMinimaxVoice("cute"), "Cantonese_CuteGirl");
  assert.equal(resolveMinimaxVoice("my_cloned_voice_01"), "my_cloned_voice_01");
  assert.equal(speedToRate(1.15), "+15%");
  assert.equal(speedToRate(0.85), "-15%");
  assert.equal(speedToRate(1.0), "+0%");

  const ssml = buildTranslatorSsml("你好 <Muse>", "zh-HK-HiuGaaiNeural", "+5%", "+0%");
  assert.match(ssml, /zh-HK-HiuGaaiNeural/);
  assert.match(ssml, /你好 &lt;Muse&gt;/);
});

test("signTranslatorEndpoint generates valid MSTranslatorAndroidApp HMAC header", async () => {
  const sig = await signTranslatorEndpoint(
    "https://dev.microsofttranslator.com/apps/endpoint?api-version=1.0",
    new Date("2026-12-27T12:57:00Z")
  );
  assert.match(sig, /^MSTranslatorAndroidApp::[A-Za-z0-9+/=]{44}::sun, 27 dec 2026 12:57:00 gmt::[0-9a-f]{32}$/);
});

test("MiniMax SSE stream decodes hex status=1 chunks and skips duplicate status=2", async () => {
  const sseLines = [
    'data: {"data":{"audio":"fff364c4","status":1},"base_resp":{"status_code":0}}\n\n',
    'data: {"data":{"audio":"01020304","status":1},"base_resp":{"status_code":0}}\n\n',
    'data: {"data":{"audio":"fff364c401020304","status":2},"base_resp":{"status_code":0}}\n\n',
  ];
  const encoder = new TextEncoder();
  const upstream = new ReadableStream({
    start(controller) {
      for (const line of sseLines) controller.enqueue(encoder.encode(line));
      controller.close();
    },
  });

  const outStream = createMinimaxSseToMp3Stream(upstream);
  const reader = outStream.getReader();
  const parts = [];
  while (true) {
    const { value, done } = await reader.read();
    if (done) break;
    parts.push(...value);
  }
  assert.deepEqual(new Uint8Array(parts), hexToBytes("fff364c401020304"));
});

test("extractEdgeAudioPayload strips binary header and ignores non-audio frames", () => {
  const hdr = new TextEncoder().encode("X-RequestId:abc\r\nContent-Type:audio/mpeg\r\nPath:audio\r\n");
  const payload = new Uint8Array([0xff, 0xf3, 0x64, 0xc4]);
  const frame = new Uint8Array(2 + hdr.length + payload.length);
  frame[0] = (hdr.length >> 8) & 0xff;
  frame[1] = hdr.length & 0xff;
  frame.set(hdr, 2);
  frame.set(payload, 2 + hdr.length);
  assert.deepEqual(extractEdgeAudioPayload(frame), payload);

  const nonAudioHdr = new TextEncoder().encode("Path:audio.metadata\r\n");
  const frame2 = new Uint8Array(2 + nonAudioHdr.length + 2);
  frame2[0] = 0;
  frame2[1] = nonAudioHdr.length;
  frame2.set(nonAudioHdr, 2);
  assert.equal(extractEdgeAudioPayload(frame2), null);
});

test("worker_standalone.js is self-contained and matches src/worker.js", async () => {
  const src = readFileSync(new URL("./worker_standalone.js", import.meta.url), "utf8");
  assert.doesNotMatch(src, /^\s*import\s+/m);

  for (const ts of [1700000000, 1766830000, 1800000123]) {
    assert.equal(standaloneGenerateSecMsGecV2(ts), generateSecMsGecV2(ts));
  }

  const resp = await standaloneWorker.fetch(new Request("https://example.workers.dev/health"), {});
  assert.equal(resp.status, 200);
  const body = await resp.json();
  assert.equal(body.ok, true);
  assert.equal(body.service, "hey-muse-hk-tts-worker");
  assert.deepEqual(body.backends, ["edge", "minimax"]);
  assert.ok(body.edge_voices.includes("zh-HK-HiuGaaiNeural"));
});
