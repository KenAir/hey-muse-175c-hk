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

// Pure Hong Kong transit search, browser-local Haversine nearby-stop lookup,
// MTR origin->destination resolver, and wired-USB Web Serial transport for Step 6.

import { LocalizedError } from "./i18n.js";

export const TRANSIT_PROFILES = 2;
export const TRANSIT_SLOTS_PER_PROFILE = 4;
export const TRANSIT_TOTAL_SLOTS = TRANSIT_PROFILES * TRANSIT_SLOTS_PER_PROFILE;

const BOOT_BANNER = /rst:0x|ESP-ROM:/;
// eslint-disable-next-line no-control-regex
const ESCAPES = /\x1b\[[0-?]*[ -/]*[@-~]/g;
const MAX_LINE = 65536;
const SAFE_ASCII_RE = /^[A-Za-z0-9_-]+$/;
const SAFE_ASCII_OPT_RE = /^[A-Za-z0-9_-]*$/;
const EARTH_RADIUS_M = 6371000;

const utf8Bytes = (s) => new TextEncoder().encode(String(s ?? "")).length;
const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
const isBootLine = (line) => BOOT_BANNER.test(line);
const isReadyLine = (line) => line.includes("muse: ready:") || line.includes("link.heartbeat:");
const isDeviceReplyLine = (line) =>
  line.includes("@transit ") || line.includes("muse_ble: cmd ") || line.includes("cmd transit.");

// Matches muse_ble.c report(): "cmd <name>=<val> -> <result>" (or "cmd <name> -> <result>").
export function parseTransitCommandReply(line, cmdName, val = "") {
  const clean = String(line ?? "").replace(ESCAPES, "").replace(/\r$/, "");
  const prefixes = [`cmd ${cmdName}=${val} -> `, `cmd ${cmdName} -> `];
  for (const prefix of prefixes) {
    const at = clean.indexOf(prefix);
    if (at < 0) continue;
    const result = clean.slice(at + prefix.length).trim();
    if (result === "ok" || result === "(null)") return { ok: true };
    return { ok: false, error: result };
  }
  return null;
}

export function defaultTransitConfig() {
  return {
    profile: 0,
    slots: [
      { op: "kmb", route: "1A", dir: "O", svc: "1", stop_id: "6AB438AD3AE100DD", dest_code: "", stop_name: "旺角奶路臣街", dest_name: "尖沙咀碼頭" },
      { op: "mtr", route: "KTL", dir: "UP", svc: "", stop_id: "MOK", dest_code: "", stop_name: "旺角", dest_name: "調景嶺" },
      { op: "mtr", route: "TWL", dir: "DOWN", svc: "", stop_id: "MOK", dest_code: "", stop_name: "旺角", dest_name: "中環" },
      { op: "ctb", route: "A21", dir: "O", svc: "", stop_id: "001553", dest_code: "", stop_name: "雅蘭中心", dest_name: "機場" },
      { op: "kmb", route: "1A", dir: "I", svc: "1", stop_id: "8D804CFD9C7B9042", dest_code: "", stop_name: "尖沙咀碼頭", dest_name: "中秀茂坪" },
      { op: "mtr", route: "KTL", dir: "DOWN", svc: "", stop_id: "KWT", dest_code: "", stop_name: "觀塘", dest_name: "黃埔" },
      { op: "mtr", route: "ISL", dir: "UP", svc: "", stop_id: "CEN", dest_code: "", stop_name: "中環", dest_name: "柴灣" },
      { op: "ctb", route: "A21", dir: "I", svc: "", stop_id: "001775", dest_code: "", stop_name: "旺角中心", dest_name: "紅磡站" },
    ],
  };
}

export function emptySlot() {
  return { op: "empty", route: "", dir: "", svc: "", stop_id: "", dest_code: "", stop_name: "", dest_name: "" };
}

/**
 * Truncate a UTF-8 string cleanly at character boundaries so its byte length <= maxBytes,
 * also stripping '|' and control characters disallowed by the firmware wire codec.
 */
export function sanitizeLabel(text, maxBytes = 47) {
  // eslint-disable-next-line no-control-regex
  const clean = String(text ?? "").replace(/[\x00-\x1f\x7f|]/g, " ").replace(/\s+/g, " ").trim();
  if (utf8Bytes(clean) <= maxBytes) return clean;
  let out = "";
  for (const ch of clean) {
    if (utf8Bytes(out + ch) > maxBytes) break;
    out += ch;
  }
  return out;
}

export function normalizeSlot(slot) {
  if (!slot || !slot.op || slot.op === "empty") return emptySlot();
  const op = String(slot.op).toLowerCase();
  return {
    op,
    route: String(slot.route ?? "").trim().toUpperCase(),
    dir: String(slot.dir ?? "").trim().toUpperCase(),
    svc: String(slot.svc ?? (op === "kmb" ? "1" : "")).trim(),
    stop_id: String(slot.stop_id ?? "").trim(),
    dest_code: String(slot.dest_code ?? "").trim().toUpperCase(),
    stop_name: sanitizeLabel(slot.stop_name, 47),
    dest_name: sanitizeLabel(slot.dest_name, 47),
  };
}

export function formatTransitSlotCmd(idx, rawSlot) {
  if (!Number.isInteger(idx) || idx < 0 || idx >= TRANSIT_TOTAL_SLOTS) {
    throw new RangeError(`Invalid transit slot index: ${idx}`);
  }
  const s = normalizeSlot(rawSlot);
  if (s.op === "empty") {
    return `>transit.slot=${idx}|empty|||||||`;
  }
  if (!["kmb", "ctb", "mtr"].includes(s.op)) {
    throw new LocalizedError("transit.error.slot", { slot: idx + 1 });
  }
  if (!SAFE_ASCII_RE.test(s.route) || s.route.length >= 12 ||
      !SAFE_ASCII_RE.test(s.stop_id) || s.stop_id.length >= 20 ||
      !SAFE_ASCII_OPT_RE.test(s.svc) || s.svc.length >= 4 ||
      !SAFE_ASCII_OPT_RE.test(s.dest_code) || s.dest_code.length >= 8) {
    throw new LocalizedError("transit.error.slot", { slot: idx + 1 });
  }
  if (s.op === "mtr" ? (s.dir !== "UP" && s.dir !== "DOWN") : (s.dir !== "O" && s.dir !== "I")) {
    throw new LocalizedError("transit.error.slot", { slot: idx + 1 });
  }
  return `>transit.slot=${idx}|${s.op}|${s.route}|${s.dir}|${s.svc}|${s.stop_id}|${s.dest_code}|${s.stop_name}|${s.dest_name}`;
}

export function parseTransitStatusLine(line) {
  const at = String(line ?? "").indexOf("@transit ");
  if (at < 0) return null;
  const raw = line.slice(at + "@transit ".length).trim();
  const parsed = JSON.parse(raw);
  const profile = parsed.profile === 1 ? 1 : 0;
  const slots = [];
  for (let i = 0; i < TRANSIT_TOTAL_SLOTS; i++) {
    slots.push(normalizeSlot(parsed.slots?.[i]));
  }
  return { profile, slots };
}

/**
 * Great-circle distance in meters between two WGS-84 points.
 */
export function haversineMeters(lat1, lng1, lat2, lng2) {
  const toRad = (deg) => (deg * Math.PI) / 180;
  const dLat = toRad(lat2 - lat1);
  const dLng = toRad(lng2 - lng1);
  const a =
    Math.sin(dLat / 2) ** 2 +
    Math.cos(toRad(lat1)) * Math.cos(toRad(lat2)) * Math.sin(dLng / 2) ** 2;
  return 2 * EARTH_RADIUS_M * Math.asin(Math.min(1, Math.sqrt(a)));
}

/**
 * Resolve MTR direction ("UP" / "DOWN"), optional branch filter ("LHP" / "POA" / "LOW" / "LMC" / ""),
 * and destination TC name from origin & destination station codes on an MTR line entry from transit-index.json.
 */
export function resolveMtrDirection(mtrLine, origCode, destCode) {
  if (!mtrLine || !Array.isArray(mtrLine.stations)) return null;
  const oi = mtrLine.stations.findIndex((s) => s[0] === origCode);
  const di = mtrLine.stations.findIndex((s) => s[0] === destCode);
  if (oi < 0 || di < 0 || oi === di) return null;

  let dir = "UP";
  let dest_code = "";
  const dest_name = mtrLine.stations[di][1];
  const stop_name = mtrLine.stations[oi][1];

  if (mtrLine.code === "TKL") {
    if (oi === 7) {
      dir = "DOWN";
    } else if (di === 7) {
      if (oi <= 4) {
        dir = "UP";
        dest_code = "LHP";
      } else {
        dir = "DOWN";
      }
    } else if (di > oi) {
      dir = "UP";
      if (oi <= 4 && di >= 5) dest_code = "POA";
    } else {
      dir = "DOWN";
    }
  } else if (mtrLine.code === "EAL") {
    if (oi === 13 || oi === 14) {
      dir = "DOWN";
    } else if (di === 13) {
      dir = "UP";
      dest_code = "LOW";
    } else if (di === 14) {
      dir = "UP";
      dest_code = "LMC";
    } else {
      dir = di > oi ? "UP" : "DOWN";
    }
  } else {
    dir = di > oi ? "UP" : "DOWN";
  }

  return {
    op: "mtr",
    route: mtrLine.code,
    dir,
    svc: "",
    stop_id: origCode,
    dest_code,
    stop_name: sanitizeLabel(stop_name, 47),
    dest_name: sanitizeLabel(dest_name, 47),
  };
}

// WeakMap cache from transit-index.json object -> Map<stopId, routeEntries[]>
const stopRoutesCache = new WeakMap();

function getStopRoutesMap(index) {
  let map = stopRoutesCache.get(index);
  if (map) return map;
  map = new Map();
  for (const row of index.routes || []) {
    const [opCode, route, dir, svc, origTc, destTc, sids] = row;
    const op = opCode === "K" ? "kmb" : "ctb";
    for (const sid of sids || []) {
      let arr = map.get(sid);
      if (!arr) {
        arr = [];
        map.set(sid, arr);
      }
      arr.push({ op, route, dir, svc, origTc, destTc });
    }
  }
  stopRoutesCache.set(index, map);
  return map;
}

/**
 * Pure browser-local nearby-stop finder scanning all HK KMB, Citybus, and MTR stops.
 */
export function findNearbyStops(index, lat, lng, { radiusMeters = 500, limit = 15 } = {}) {
  if (!index || !Number.isFinite(lat) || !Number.isFinite(lng)) return [];
  const stopRoutes = getStopRoutesMap(index);
  const results = [];

  // 1. MTR stations (group multiple lines at the same interchange station code)
  const mtrBySta = new Map();
  for (const line of index.mtr || []) {
    const stations = line.stations || [];
    for (let i = 0; i < stations.length; i++) {
      const [staCode, staName, sLat, sLng] = stations[i];
      const dist = haversineMeters(lat, lng, sLat, sLng);
      if (dist > radiusMeters) continue;

      let entry = mtrBySta.get(staCode);
      if (!entry) {
        entry = {
          kind: "mtr",
          stopId: staCode,
          name: staName,
          distanceM: Math.round(dist),
          options: [],
        };
        mtrBySta.set(staCode, entry);
      }

      // Add UP and DOWN terminal options valid from this station
      const first = stations[0];
      const last = stations[stations.length - 1];
      if (line.code === "TKL") {
        if (i <= 4) {
          entry.options.push(resolveMtrDirection(line, staCode, "POA"));
          entry.options.push(resolveMtrDirection(line, staCode, "LHP"));
        } else if (i < 6) {
          entry.options.push(resolveMtrDirection(line, staCode, "POA"));
        }
        if (i > 0) entry.options.push(resolveMtrDirection(line, staCode, "NOP"));
      } else if (line.code === "EAL") {
        if (i <= 12) {
          entry.options.push(resolveMtrDirection(line, staCode, "LOW"));
          entry.options.push(resolveMtrDirection(line, staCode, "LMC"));
        }
        if (i > 0) entry.options.push(resolveMtrDirection(line, staCode, "ADM"));
      } else {
        if (i < stations.length - 1) entry.options.push(resolveMtrDirection(line, staCode, last[0]));
        if (i > 0) entry.options.push(resolveMtrDirection(line, staCode, first[0]));
      }
    }
  }
  for (const m of mtrBySta.values()) {
    m.options = m.options.filter(Boolean);
    if (m.options.length) results.push(m);
  }

  // 2. Bus stops (KMB & Citybus)
  for (const [sid, info] of Object.entries(index.stops || {})) {
    const [nameTc, sLat, sLng] = info;
    const dist = haversineMeters(lat, lng, sLat, sLng);
    if (dist > radiusMeters) continue;
    const rts = stopRoutes.get(sid);
    if (!rts || !rts.length) continue;

    // Deduplicate route+dir+op at the same stop
    const seen = new Set();
    const options = [];
    for (const r of rts) {
      const key = `${r.op}:${r.route}:${r.dir}`;
      if (seen.has(key)) continue;
      seen.add(key);
      options.push({
        op: r.op,
        route: r.route,
        dir: r.dir,
        svc: r.svc,
        stop_id: sid,
        dest_code: "",
        stop_name: sanitizeLabel(nameTc, 47),
        dest_name: sanitizeLabel(r.destTc, 47),
      });
    }
    options.sort((a, b) => a.route.localeCompare(b.route, undefined, { numeric: true }));
    results.push({
      kind: "bus",
      op: options[0].op,
      stopId: sid,
      name: nameTc,
      distanceM: Math.round(dist),
      options: options.slice(0, 14),
    });
  }

  results.sort((a, b) => a.distanceM - b.distanceM);
  return results.slice(0, limit);
}

/**
 * Search KMB / Citybus routes by route number, destination, origin, or stop name.
 */
export function searchBusRoutes(index, { op = "all", query = "", limit = 40 } = {}) {
  if (!index || !Array.isArray(index.routes)) return [];
  const q = String(query ?? "").trim().toUpperCase();
  const qRaw = String(query ?? "").trim();
  const exact = [];
  const prefix = [];
  const partial = [];

  for (const row of index.routes) {
    const [opCode, route, dir, svc, origTc, destTc, sids] = row;
    const normOp = opCode === "K" ? "kmb" : "ctb";
    if (op !== "all" && op !== normOp) continue;

    const rUp = route.toUpperCase();
    let bucket = null;
    if (!q) {
      bucket = partial;
    } else if (rUp === q) {
      bucket = exact;
    } else if (rUp.startsWith(q)) {
      bucket = prefix;
    } else if (
      rUp.includes(q) ||
      origTc.includes(qRaw) ||
      destTc.includes(qRaw) ||
      (qRaw.length >= 2 && sids.some((sid) => index.stops[sid]?.[0]?.includes(qRaw)))
    ) {
      bucket = partial;
    }
    if (!bucket) continue;
    bucket.push({ op: normOp, route, dir, svc, origTc, destTc, stops: sids });
    if (!q && partial.length >= limit) break;
  }

  return [...exact, ...prefix, ...partial].slice(0, limit);
}

let cachedIndexPromise = null;

export function loadTransitIndex(url = "./transit-index.json") {
  if (!cachedIndexPromise) {
    cachedIndexPromise = fetch(url, { cache: "no-cache" }).then((r) => {
      if (!r.ok) throw new LocalizedError("transit.error.indexLoad");
      return r.json();
    }).catch((err) => {
      cachedIndexPromise = null;
      throw err;
    });
  }
  return cachedIndexPromise;
}

export class TransitConfigSession {
  constructor(
    port,
    {
      timeout = 8000,
      onLog = () => {},
      bootSettleMs = 350,
      bootReadyTimeoutMs = 6500,
    } = {},
  ) {
    this.port = port;
    this.timeout = timeout;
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

  async open() {
    await this.port.open({ baudRate: 115200 });
    this.opened = true;
    this.online = true;
    this.writer = this.port.writable.getWriter();
    this.reader = this.port.readable.getReader();
    this.reading = this._readLoop();
    await this._waitForBootIfReset();
  }

  async _waitForBootIfReset() {
    if (this.bootSettleMs > 0) await sleep(this.bootSettleMs);
    if (!this.booting || this.readySeen) return;
    await new Promise((resolve) => {
      let done = false;
      const finish = () => {
        if (done) return;
        done = true;
        clearTimeout(timer);
        this.waiters.delete(waiter);
        resolve();
      };
      const timer = setTimeout(finish, this.bootReadyTimeoutMs);
      const waiter = {
        match: (line) => isReadyLine(line),
        resolve: finish,
        reject: finish,
        timer,
      };
      this.waiters.add(waiter);
    });
  }

  async _readLoop() {
    try {
      while (true) {
        const { value, done } = await this.reader.read();
        if (done) break;
        this._feed(this.decoder.decode(value, { stream: true }));
      }
    } catch {
      // Closing or unplugging stops the read loop.
    } finally {
      this.online = false;
      const err = new LocalizedError("transit.error.disconnected");
      for (const w of [...this.waiters]) {
        clearTimeout(w.timer);
        this.waiters.delete(w);
        w.reject(err);
      }
    }
  }

  _feed(chunk) {
    this.buffer += chunk;
    let nl;
    while ((nl = this.buffer.indexOf("\n")) >= 0) {
      const line = this.buffer.slice(0, nl).replace(/\r$/, "").replace(ESCAPES, "");
      this.buffer = this.buffer.slice(nl + 1);
      if (line) this._handleLine(line);
    }
    if (this.buffer.length > MAX_LINE) {
      this.buffer = this.buffer.slice(-MAX_LINE);
    }
  }

  _handleLine(line) {
    this.onLog(line);
    if (isBootLine(line)) {
      this.booting = true;
      this.readySeen = false;
    }
    if (isReadyLine(line)) {
      this.booting = false;
      this.readySeen = true;
    }
    if (isDeviceReplyLine(line)) {
      this.sawDeviceResponse = true;
    }
    for (const w of [...this.waiters]) {
      if (w.match(line)) {
        clearTimeout(w.timer);
        this.waiters.delete(w);
        w.resolve(line);
      }
    }
  }

  _waitFor(match, timeoutMs = this.timeout) {
    if (!this.online) return Promise.reject(new LocalizedError("transit.error.disconnected"));
    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => {
        this.waiters.delete(waiter);
        reject(new LocalizedError(this.sawDeviceResponse ? "transit.error.timeout" : "transit.error.noReply"));
      }, timeoutMs);
      const waiter = { match, resolve, reject, timer };
      this.waiters.add(waiter);
    });
  }

  _sendRaw(line) {
    const run = async () => {
      if (!this.online || !this.writer) throw new LocalizedError("transit.error.disconnected");
      await this.writer.write(this.encoder.encode(`${line}\n`));
    };
    const next = this.writing.then(run, run);
    this.writing = next.catch(() => {});
    return next;
  }

  async _sendCmd(cmdName, wireLine, expectPrefix = null) {
    const eq = wireLine.indexOf("=");
    const val = eq >= 0 ? wireLine.slice(eq + 1) : "";
    const pCmd = this._waitFor((line) => parseTransitCommandReply(line, cmdName, val) !== null);
    const pData = expectPrefix ? this._waitFor((line) => line.includes(expectPrefix)) : null;
    this.onLog(`TX: ${wireLine}`);
    await this._sendRaw(wireLine);
    const [cmdLine, dataLine] = await Promise.all([pCmd, pData]);
    const parsed = parseTransitCommandReply(cmdLine, cmdName, val);
    if (!parsed?.ok) {
      throw new LocalizedError("transit.error.rejected", { cmd: cmdName, detail: parsed?.error || "error" });
    }
    return dataLine;
  }

  async readConfig() {
    const line = await this._sendCmd("transit.status", ">transit.status", "@transit ");
    const parsed = parseTransitStatusLine(line);
    if (!parsed) throw new LocalizedError("transit.error.badStatus");
    return parsed;
  }

  async writeConfig(cfg) {
    const profile = cfg.profile === 1 ? 1 : 0;
    await this._sendCmd("transit.profile", `>transit.profile=${profile}`);
    for (let i = 0; i < TRANSIT_TOTAL_SLOTS; i++) {
      const cmdLine = formatTransitSlotCmd(i, cfg.slots?.[i]);
      await this._sendCmd("transit.slot", cmdLine);
    }
    return this.readConfig();
  }

  async speakTest(slotIdx = -1) {
    await this._sendCmd("transit.goto", ">transit.goto");
    const wire = slotIdx >= 0 && slotIdx < TRANSIT_TOTAL_SLOTS
      ? `>transit.speak=${slotIdx}`
      : ">transit.speak";
    await this._sendCmd("transit.speak", wire);
  }

  async resetDefaults() {
    await this._sendCmd("transit.reset", ">transit.reset");
    return this.readConfig();
  }

  async close() {
    if (this.closed) return this.closed;
    this.closed = (async () => {
      this.online = false;
      try { await this.writing; } catch {}
      try { await this.reader?.cancel(); } catch {}
      try { await this.reading; } catch {}
      try { this.reader?.releaseLock(); } catch {}
      try { this.writer?.releaseLock(); } catch {}
      if (this.opened) {
        try { await this.port.close(); } catch {}
        this.opened = false;
      }
    })();
    return this.closed;
  }
}
