// Copyright (c) 2026 Hey-Muse Workshop contributors.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

// Wired-USB Web Serial uploader for local MSPIX01/MSPIX02 pixel avatar packs,
// matching esp32/main/pixel_avatar.c and esp32/tools/muse/pixel_avatar.py.

import { bindPack } from "./avatar-pack.js";
import { LocalizedError } from "./i18n.js";

export const CHUNK_BYTES = 600;

const BASE64_ALPHABET = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
const HEX_KEY_RE = /^[0-9a-fA-F]{64}$/;
const BOOT_BANNER = /rst:0x|ESP-ROM:/;
// eslint-disable-next-line no-control-regex
const ESCAPES = /\x1b\[[0-?]*[ -/]*[@-~]/g;
const MAX_LINE = 65536;
const ABORT_TIMEOUT_MS = 2000;
const LOG_CHUNK_INTERVAL = 16;

const isBootLine = (line) => BOOT_BANNER.test(line);
const isReadyLine = (line) => line.includes("muse: ready:");
const isDeviceReplyLine = (line) =>
  line.includes("@pixel_") || line.includes("@pixel ") || line.includes("cmd ");

const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

const sanitizeLogLine = (line) =>
  String(line ?? "")
    .replace(/"pairing_key"\s*:\s*"([0-9a-fA-F]{8})[0-9a-fA-F]{56}"/, '"pairing_key":"$1…"')
    .replace(/(>pixel\.local\.begin=\d+,)([0-9a-fA-F]{8})[0-9a-fA-F]{56}/, "$1$2…")
    .replace(/(>pixel\.chunk=\d+:)[A-Za-z0-9+/=]+/, "$1<base64>");

/**
 * Encode arbitrary Uint8Array bytes to standard Base64 without call-stack spread overflow.
 * @param {Uint8Array} bytes
 * @returns {string}
 */
export function bytesToBase64(bytes) {
  const len = bytes.length;
  if (len === 0) return "";
  const parts = [];
  let i = 0;
  for (; i + 2 < len; i += 3) {
    const n = (bytes[i] << 16) | (bytes[i + 1] << 8) | bytes[i + 2];
    parts.push(
      BASE64_ALPHABET[(n >> 18) & 63],
      BASE64_ALPHABET[(n >> 12) & 63],
      BASE64_ALPHABET[(n >> 6) & 63],
      BASE64_ALPHABET[n & 63],
    );
  }
  const rem = len - i;
  if (rem === 1) {
    const n = bytes[i] << 16;
    parts.push(
      BASE64_ALPHABET[(n >> 18) & 63],
      BASE64_ALPHABET[(n >> 12) & 63],
      "==",
    );
  } else if (rem === 2) {
    const n = (bytes[i] << 16) | (bytes[i + 1] << 8);
    parts.push(
      BASE64_ALPHABET[(n >> 18) & 63],
      BASE64_ALPHABET[(n >> 12) & 63],
      BASE64_ALPHABET[(n >> 6) & 63],
      "=",
    );
  }
  return parts.join("");
}

const matchPrefixValue = (line, prefix) => {
  const at = line.indexOf(prefix);
  if (at < 0) return null;
  return line.slice(at + prefix.length).trim();
};

export class AvatarUploadSession {
  constructor(
    port,
    {
      timeout = 10000,
      commitTimeout = 30000,
      onLog = () => {},
      bootSettleMs = 350,
      bootReadyTimeoutMs = 6500,
    } = {},
  ) {
    this.port = port;
    this.timeout = timeout;
    this.commitTimeout = commitTimeout;
    this.onLog = onLog;
    this.bootSettleMs = bootSettleMs;
    this.bootReadyTimeoutMs = bootReadyTimeoutMs;
    this.online = false;
    this.opened = false;
    this.booting = false;
    this.readySeen = false;
    this.sawDeviceResponse = false;
    this.waiters = new Set();
    this.buffer = "";
    this.decoder = new TextDecoder();
    this.encoder = new TextEncoder();
    this.writing = Promise.resolve();
    this.reading = null;
    this.reader = null;
    this.writer = null;
    this.closed = null;
  }

  async connect({ openTimeoutMs = 3000, openRetryMs = 100 } = {}) {
    const deadline = Date.now() + openTimeoutMs;
    for (;;) {
      try {
        await this.port.open({ baudRate: 115200 });
        this.opened = true;
        break;
      } catch (e) {
        const remaining = deadline - Date.now();
        if (e?.name === "InvalidStateError" && !this.port.readable && !this.port.writable && remaining > 0) {
          await sleep(Math.min(openRetryMs, remaining));
          continue;
        }
        throw new LocalizedError("error.OPEN", { error: e?.message || e?.name || String(e) });
      }
    }
    await this.port.setSignals?.({ dataTerminalReady: false, requestToSend: false }).catch(() => {});
    try {
      this.reader = this.port.readable.getReader();
      this.writer = this.port.writable.getWriter();
    } catch (e) {
      this.reader?.releaseLock();
      this.reader = null;
      await this.port.close().then(() => { this.opened = false; }, () => {});
      throw new LocalizedError("error.OPEN", { error: e?.message || e?.name || String(e) });
    }
    this.online = true;
    this.reading = this.readLoop();
  }

  async readLoop() {
    try {
      while (this.online) {
        const { value, done } = await this.reader.read();
        if (done) break;
        this.feed(value);
      }
      if (this.online) this.fail(new LocalizedError("error.DISCONNECTED"));
    } catch (error) {
      if (this.online) this.fail(error);
    } finally {
      this.reader?.releaseLock();
    }
  }

  feed(bytes) {
    this.buffer += this.decoder.decode(bytes, { stream: true });
    let nl;
    while ((nl = this.buffer.indexOf("\n")) >= 0) {
      const line = this.buffer.slice(0, nl).replace(ESCAPES, "").replace(/\r$/, "");
      this.buffer = this.buffer.slice(nl + 1);
      if (line) this.onLog(sanitizeLogLine(line));
      if (isBootLine(line)) {
        this.booting = true;
        this.readySeen = false;
      } else if (isReadyLine(line)) {
        this.booting = false;
        this.readySeen = true;
        this.sawDeviceResponse = true;
      } else if (isDeviceReplyLine(line)) {
        this.sawDeviceResponse = true;
      }
      for (const waiter of [...this.waiters]) {
        try {
          const hit = waiter.match(line);
          if (hit !== null) waiter.resolve(hit);
        } catch (error) {
          waiter.reject(error);
        }
      }
    }
    if (this.buffer.length > MAX_LINE) this.buffer = "";
  }

  fail(error) {
    this.online = false;
    for (const waiter of [...this.waiters]) waiter.reject(error);
  }

  waitForLine(match, maxMs) {
    if (!this.online || maxMs <= 0) return Promise.resolve(false);
    return new Promise((resolve, reject) => {
      const finish = (fn, value) => {
        clearTimeout(waiter.timer);
        this.waiters.delete(waiter);
        fn(value);
      };
      const waiter = {
        match: (line) => (match(line) ? true : null),
        resolve: (v) => finish(resolve, v),
        reject: (e) => finish(reject, e),
      };
      waiter.timer = setTimeout(() => finish(resolve, false), maxMs);
      this.waiters.add(waiter);
    });
  }

  async waitForBootIfNeeded() {
    if (!this.booting && !this.sawDeviceResponse && this.bootSettleMs > 0) {
      await this.waitForLine(
        (line) => isBootLine(line) || isReadyLine(line) || isDeviceReplyLine(line),
        this.bootSettleMs,
      );
    }
    if (this.booting && !this.readySeen && this.bootReadyTimeoutMs > 0) {
      this.onLog("device resetting; waiting for muse: ready:");
      await this.waitForLine(isReadyLine, this.bootReadyTimeoutMs);
    }
  }

  sendLine(rawLine, match, timeout = this.timeout, { log = true } = {}) {
    if (!this.online) return Promise.reject(new LocalizedError("error.NOT_CONNECTED"));
    if (log) this.onLog(sanitizeLogLine(rawLine));
    let waiter;
    const response = new Promise((resolve, reject) => {
      const finish = (fn, result) => {
        clearTimeout(waiter.timer);
        this.waiters.delete(waiter);
        fn(result);
      };
      waiter = { match, resolve: (v) => finish(resolve, v), reject: (e) => finish(reject, e) };
      waiter.timer = setTimeout(() => waiter.reject(new LocalizedError("error.TIMEOUT")), timeout);
      this.waiters.add(waiter);
    });
    const write = this.writer.write(this.encoder.encode(`\n${rawLine}\n`));
    write.catch((e) => waiter.reject(e));
    this.writing = write.catch(() => {});
    return response;
  }

  async sendExpectOk(rawLine, prefix, timeout = this.timeout, { log = true } = {}) {
    const reply = await this.sendLine(rawLine, (line) => matchPrefixValue(line, prefix), timeout, { log });
    if (reply !== "ok") {
      throw new LocalizedError("avatar.error.rejected");
    }
  }

  async queryLocalPairingKey() {
    const reply = await this.sendLine(
      ">pixel.local.assets",
      (line) => {
        const errDetail = matchPrefixValue(line, "@pixel_export_error ");
        if (errDetail !== null) return { error: errDetail };
        const jsonText = matchPrefixValue(line, "@pixel_local_assets ");
        if (jsonText !== null) return { json: jsonText };
        return null;
      },
      this.timeout,
    );
    if ("error" in reply) {
      if (reply.error === "identity_unavailable") {
        throw new LocalizedError("avatar.error.notPaired");
      }
      throw new LocalizedError("avatar.error.device", { detail: reply.error });
    }
    let parsed;
    try {
      parsed = JSON.parse(reply.json);
    } catch {
      throw new LocalizedError("avatar.error.device", { detail: "invalid_json" });
    }
    const pairingKey = parsed?.pairing_key;
    if (typeof pairingKey !== "string" || !HEX_KEY_RE.test(pairingKey)) {
      throw new LocalizedError("avatar.error.device", { detail: "invalid_pairing_key" });
    }
    return pairingKey;
  }

  async installLocalPack(packBytes, { onProgress = () => {} } = {}) {
    await this.waitForBootIfNeeded();
    const pairingKey = await this.queryLocalPairingKey();
    const bound = bindPack(packBytes, pairingKey);
    const total = bound.byteLength;
    const totalChunks = Math.ceil(total / CHUNK_BYTES);

    await this.sendExpectOk(`>pixel.local.begin=${total},${pairingKey}`, "@pixel_install ", this.timeout);
    try {
      let chunkIndex = 0;
      for (let offset = 0; offset < total; offset += CHUNK_BYTES) {
        const chunk = bound.subarray(offset, offset + CHUNK_BYTES);
        await this.sendExpectOk(
          `>pixel.chunk=${offset}:${bytesToBase64(chunk)}`,
          "@pixel_install ",
          this.timeout,
          { log: false },
        );
        chunkIndex++;
        const sent = Math.min(offset + chunk.byteLength, total);
        if (chunkIndex === 1 || chunkIndex === totalChunks || chunkIndex % LOG_CHUNK_INTERVAL === 0) {
          this.onLog(`uploaded chunk ${chunkIndex}/${totalChunks} (${sent}/${total} bytes)`);
        }
        onProgress(sent, total);
      }
      await this.sendExpectOk(">pixel.commit", "@pixel_install ", this.commitTimeout);
    } catch (err) {
      if (this.online) {
        try {
          await this.sendLine(">pixel.abort", (line) => matchPrefixValue(line, "@pixel_install "), ABORT_TIMEOUT_MS);
        } catch {
          // Best-effort abort; preserve the original failure.
        }
      }
      throw err;
    }

    await this.sendExpectOk(">pixel.source=local", "@pixel_source ", this.timeout);
    await this.sendExpectOk(">pixel.on", "@pixel_setting ", this.timeout);
    return { bytes: total, pairingKeyPrefix: pairingKey.slice(0, 8) };
  }

  async restoreBuiltIn() {
    await this.waitForBootIfNeeded();
    await this.sendExpectOk(">pixel.source=avatar", "@pixel_source ", this.timeout);
    await this.sendExpectOk(">pixel.off", "@pixel_setting ", this.timeout);
  }

  close() {
    if (this.closed) return this.closed;
    this.online = false;
    for (const waiter of [...this.waiters]) {
      waiter.reject(new LocalizedError("error.CLOSED"));
    }
    this.closed = (async () => {
      await this.reader?.cancel().catch(() => {});
      if (this.reading) await this.reading;
      else this.reader?.releaseLock();
      let timer;
      await Promise.race([this.writing, new Promise((resolve) => { timer = setTimeout(resolve, this.timeout); })]);
      clearTimeout(timer);
      this.writer?.releaseLock();
      if (!this.opened) return;
      await this.port.close().then(
        () => { this.opened = false; },
        (e) => {
          throw new LocalizedError("error.CLOSE", { error: e?.message || e?.name || String(e) });
        },
      );
    })();
    return this.closed;
  }
}
