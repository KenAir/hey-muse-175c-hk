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

import assert from "node:assert/strict";
import test from "node:test";

import { bindPack, encodeMspix01 } from "../avatar-pack.js";
import { AvatarUploadSession, CHUNK_BYTES, bytesToBase64 } from "../avatar-upload.js";
import { LocalizedError } from "../i18n.js";

const PAIRING_KEY = "a1b2c3d4e5f60718293a4b5c6d7e8f90112233445566778899aabbccddeeff00";

function makeSamplePack(edge = 32) {
  const rgba = new Uint8ClampedArray(edge * edge * 4);
  for (let i = 0; i < edge * edge; i++) {
    rgba[i * 4] = (i * 17) & 255;
    rgba[i * 4 + 1] = (i * 31) & 255;
    rgba[i * 4 + 2] = (i * 7) & 255;
    rgba[i * 4 + 3] = i % 5 === 0 ? 0 : 255;
  }
  return encodeMspix01({ width: edge, height: edge, rgba, maxColors: 16 });
}

class FakeAvatarPort {
  constructor({ pairingKey = PAIRING_KEY, onCommand } = {}) {
    this.pairingKey = pairingKey;
    this.onCommand = onCommand;
    this.commands = [];
    this.pending = "";
    this.closed = false;
    this.opened = false;
    this.options = null;
    this.signals = null;
    this.expectedSize = null;
    this.expectedKey = null;
    this.received = [];
    this.committed = false;
    this.aborted = false;
    this._readable = new ReadableStream({ start: (c) => { this.controller = c; } });
    this._writable = new WritableStream({
      write: (bytes) => {
        this.pending += new TextDecoder().decode(bytes);
        let nl;
        while ((nl = this.pending.indexOf("\n")) >= 0) {
          const line = this.pending.slice(0, nl).trim();
          this.pending = this.pending.slice(nl + 1);
          if (line) this.handle(line);
        }
      },
    });
  }
  get readable() { return this._readable; }
  get writable() { return this._writable; }
  async open(options) {
    this.opened = true;
    this.options = options;
  }
  async setSignals(signals) {
    this.signals = signals;
  }
  async close() {
    if (this._readable.locked || this._writable.locked) throw new TypeError("locked stream");
    this.closed = true;
  }
  emit(text) {
    // Emit in small fragments to verify streaming line assembly and ANSI stripping.
    const bytes = new TextEncoder().encode(text);
    for (let i = 0; i < bytes.length; i += 7) {
      this.controller.enqueue(bytes.slice(i, i + 7));
    }
  }
  handle(line) {
    this.commands.push(line);
    if (this.onCommand && this.onCommand(line, this) === true) return;
    if (line === ">pixel.local.assets") {
      this.emit(`\x1b[0;32m@pixel_local_assets {"pairing_key":"${this.pairingKey}"}\x1b[0m\r\n`);
      return;
    }
    if (line.startsWith(">pixel.local.begin=")) {
      const rest = line.slice(">pixel.local.begin=".length);
      const [sizeText, key] = rest.split(",");
      this.expectedSize = Number(sizeText);
      this.expectedKey = key;
      this.received = [];
      this.emit("@pixel_install ok\r\n");
      return;
    }
    if (line.startsWith(">pixel.chunk=")) {
      const rest = line.slice(">pixel.chunk=".length);
      const sep = rest.indexOf(":");
      const offset = Number(rest.slice(0, sep));
      const b64 = rest.slice(sep + 1);
      const raw = Buffer.from(b64, "base64");
      assert.equal(offset, this.received.length);
      this.received.push(...raw);
      this.emit("@pixel_install ok\r\n");
      return;
    }
    if (line === ">pixel.commit") {
      this.committed = true;
      this.emit("@pixel_install ok\r\n");
      return;
    }
    if (line === ">pixel.abort") {
      this.aborted = true;
      this.emit("@pixel_install ok\r\n");
      return;
    }
    if (line === ">pixel.source=local" || line === ">pixel.source=avatar") {
      this.emit("@pixel_source ok\r\n");
      return;
    }
    if (line === ">pixel.on" || line === ">pixel.off") {
      this.emit("@pixel_setting ok\r\n");
    }
  }
}

test("bytesToBase64 encodes edge lengths and large 64 KiB buffers identically to Node Buffer", () => {
  assert.equal(bytesToBase64(new Uint8Array(0)), "");
  for (const len of [1, 2, 3, 4, 5, 599, 600, 601, 65536]) {
    const sample = new Uint8Array(len);
    for (let i = 0; i < len; i++) sample[i] = (i * 73 + 19) & 255;
    assert.equal(bytesToBase64(sample), Buffer.from(sample).toString("base64"), `len=${len}`);
  }
});

test("CHUNK_BYTES matches firmware 600-byte chunk limit", () => {
  assert.equal(CHUNK_BYTES, 600);
});

test("installLocalPack binds pack, streams 600B base64 chunks, commits, switches source, enables, and reports progress", async () => {
  const rawPack = makeSamplePack(32);
  const expectedBound = bindPack(rawPack, PAIRING_KEY);
  const port = new FakeAvatarPort();
  const logs = [];
  const progress = [];
  const session = new AvatarUploadSession(port, {
    timeout: 500,
    commitTimeout: 1000,
    onLog: (line) => logs.push(line),
    bootSettleMs: 0,
  });

  await session.connect();
  assert.deepEqual(port.options, { baudRate: 115200 });
  assert.deepEqual(port.signals, { dataTerminalReady: false, requestToSend: false });

  const result = await session.installLocalPack(rawPack, {
    onProgress: (sent, total) => progress.push([sent, total]),
  });

  assert.deepEqual(result, {
    bytes: expectedBound.byteLength,
    pairingKeyPrefix: PAIRING_KEY.slice(0, 8),
  });
  assert.equal(port.committed, true);
  assert.equal(port.aborted, false);
  assert.equal(port.expectedSize, expectedBound.byteLength);
  assert.equal(port.expectedKey, PAIRING_KEY);
  assert.deepEqual(new Uint8Array(port.received), expectedBound);

  const expectedChunks = Math.ceil(expectedBound.byteLength / CHUNK_BYTES);
  assert.ok(expectedChunks > 1, "sample pack must span multiple chunks");
  assert.equal(progress.length, expectedChunks);
  assert.deepEqual(progress[0], [CHUNK_BYTES, expectedBound.byteLength]);
  assert.deepEqual(progress.at(-1), [expectedBound.byteLength, expectedBound.byteLength]);

  assert.equal(port.commands[0], ">pixel.local.assets");
  assert.equal(port.commands[1], `>pixel.local.begin=${expectedBound.byteLength},${PAIRING_KEY}`);
  assert.equal(port.commands.at(-3), ">pixel.commit");
  assert.equal(port.commands.at(-2), ">pixel.source=local");
  assert.equal(port.commands.at(-1), ">pixel.on");

  assert.ok(!logs.some((line) => line.includes(PAIRING_KEY)), "pairing key must be masked in logs");
  assert.ok(!logs.some((line) => line.startsWith(">pixel.chunk=")), "base64 chunks must not spam logs");

  await session.close();
  assert.equal(port.closed, true);
});

test("installLocalPack waits for muse: ready: after seeing a boot reset banner", async () => {
  const rawPack = makeSamplePack(16);
  const events = [];
  const port = new FakeAvatarPort({
    onCommand: (line) => {
      events.push(line);
      return false;
    },
  });
  const session = new AvatarUploadSession(port, {
    timeout: 500,
    bootSettleMs: 100,
    bootReadyTimeoutMs: 500,
  });

  await session.connect();
  setTimeout(() => {
    events.push("boot");
    port.emit("ESP-ROM:esp32s3-20210327\r\nrst:0x15 (USB_UART_CHIP_RESET)\r\n");
  }, 15);
  setTimeout(() => {
    events.push("ready");
    port.emit("I (250) muse: ready: console active\r\n");
  }, 60);

  await session.installLocalPack(rawPack);
  assert.ok(events.indexOf("ready") < events.indexOf(">pixel.local.assets"));
  await session.close();
});

test("installLocalPack maps identity_unavailable to avatar.error.notPaired", async () => {
  const port = new FakeAvatarPort({
    onCommand: (line, p) => {
      if (line === ">pixel.local.assets") {
        p.emit("@pixel_export_error identity_unavailable\r\n");
        return true;
      }
      return false;
    },
  });
  const session = new AvatarUploadSession(port, { timeout: 500, bootSettleMs: 0 });
  await session.connect();
  await assert.rejects(
    session.installLocalPack(makeSamplePack(16)),
    (err) => err instanceof LocalizedError && err.i18n?.key === "avatar.error.notPaired",
  );
  assert.deepEqual(port.commands, [">pixel.local.assets"]);
  await session.close();
});

test("installLocalPack maps other @pixel_export_error and invalid pairing_key to avatar.error.device", async () => {
  const errPort = new FakeAvatarPort({
    onCommand: (line, p) => {
      if (line === ">pixel.local.assets") {
        p.emit("@pixel_export_error busy\r\n");
        return true;
      }
      return false;
    },
  });
  const s1 = new AvatarUploadSession(errPort, { timeout: 500, bootSettleMs: 0 });
  await s1.connect();
  await assert.rejects(
    s1.installLocalPack(makeSamplePack(16)),
    (err) =>
      err instanceof LocalizedError &&
      err.i18n?.key === "avatar.error.device" &&
      err.i18n?.params?.detail === "busy",
  );
  await s1.close();

  const badKeyPort = new FakeAvatarPort({ pairingKey: "deadbeef" });
  const s2 = new AvatarUploadSession(badKeyPort, { timeout: 500, bootSettleMs: 0 });
  await s2.connect();
  await assert.rejects(
    s2.installLocalPack(makeSamplePack(16)),
    (err) => err instanceof LocalizedError && err.i18n?.key === "avatar.error.device",
  );
  await s2.close();
});

test("installLocalPack aborts cleanly when a mid-transfer chunk is rejected", async () => {
  let chunksSeen = 0;
  const port = new FakeAvatarPort({
    onCommand: (line, p) => {
      if (line.startsWith(">pixel.chunk=")) {
        chunksSeen++;
        if (chunksSeen === 2) {
          p.emit("@pixel_install error\r\n");
          return true;
        }
      }
      return false;
    },
  });
  const session = new AvatarUploadSession(port, { timeout: 500, bootSettleMs: 0 });
  await session.connect();
  await assert.rejects(
    session.installLocalPack(makeSamplePack(32)),
    (err) => err instanceof LocalizedError && err.i18n?.key === "avatar.error.rejected",
  );
  assert.equal(chunksSeen, 2);
  assert.equal(port.aborted, true);
  assert.equal(port.committed, false);
  assert.equal(port.commands.at(-1), ">pixel.abort");
  await session.close();
});

test("restoreBuiltIn sends >pixel.source=avatar and >pixel.off", async () => {
  const port = new FakeAvatarPort();
  const session = new AvatarUploadSession(port, { timeout: 500, bootSettleMs: 0 });
  await session.connect();
  await session.restoreBuiltIn();
  assert.deepEqual(port.commands, [">pixel.source=avatar", ">pixel.off"]);
  await session.close();
  assert.equal(port.closed, true);
});

test("close() rolls back safely when open() or getReader() fails", async () => {
  let openFailCloses = 0;
  const openFailPort = {
    readable: null,
    writable: null,
    async open() { throw new Error("busy"); },
    async close() { openFailCloses++; },
  };
  const s1 = new AvatarUploadSession(openFailPort, { timeout: 100 });
  await assert.rejects(s1.connect({ openTimeoutMs: 0 }), /busy/);
  await s1.close();
  assert.equal(openFailCloses, 0);

  let readerFailCloses = 0;
  const readerFailPort = {
    readable: { getReader() { throw new Error("locked"); } },
    writable: { getWriter() { return { releaseLock() {} }; } },
    async open() {},
    async setSignals() {},
    async close() { readerFailCloses++; },
  };
  const s2 = new AvatarUploadSession(readerFailPort, { timeout: 100 });
  await assert.rejects(s2.connect({ openTimeoutMs: 0 }), /locked/);
  await s2.close();
  assert.equal(readerFailCloses, 1);
});
