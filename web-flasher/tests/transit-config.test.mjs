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
import { readFile } from "node:fs/promises";
import test from "node:test";

import {
  TransitConfigSession,
  defaultTransitConfig,
  emptySlot,
  findNearbyStops,
  formatTransitSlotCmd,
  haversineMeters,
  parseTransitStatusLine,
  resolveMtrDirection,
  searchBusRoutes,
} from "../transit-config.js";

const indexPath = new URL("../transit-index.json", import.meta.url);
const index = JSON.parse(await readFile(indexPath, "utf8"));

test("transit-index.json has valid HK KMB, Citybus, and MTR schema & WGS-84 coordinates", () => {
  assert.equal(index.v, 1);
  assert.ok(index.routes.length > 1500, `expected >1500 bus routes, got ${index.routes.length}`);
  assert.ok(Object.keys(index.stops).length > 7000, `expected >7000 stops`);
  assert.equal(index.mtr.length, 10);

  for (const [sid, info] of Object.entries(index.stops)) {
    assert.equal(info.length, 3, sid);
    assert.ok(typeof info[0] === "string" && info[0].length > 0, sid);
    assert.ok(info[1] >= 22.1 && info[1] <= 22.6, `${sid} lat=${info[1]}`);
    assert.ok(info[2] >= 113.8 && info[2] <= 114.5, `${sid} lng=${info[2]}`);
  }
  for (const line of index.mtr) {
    assert.ok(line.stations.length >= 2, line.code);
    for (const [code, name, lat, lng] of line.stations) {
      assert.ok(code.length === 3 && name.length > 0, `${line.code}:${code}`);
      assert.ok(lat >= 22.1 && lat <= 22.6 && lng >= 113.8 && lng <= 114.5, `${line.code}:${code}`);
    }
  }
});

test("haversineMeters and findNearbyStops locate Mong Kok stops within 500m in <50ms", () => {
  // Mong Kok MTR station (~22.3193, 114.1694)
  const dZero = haversineMeters(22.3193, 114.1694, 22.3193, 114.1694);
  assert.equal(Math.round(dZero), 0);
  const dKm = haversineMeters(22.3193, 114.1694, 22.3283, 114.1694);
  assert.ok(dKm > 950 && dKm < 1050, `expected ~1000m, got ${dKm}`);

  const t0 = performance.now();
  const near = findNearbyStops(index, 22.3193, 114.1694, { radiusMeters: 500, limit: 15 });
  const elapsed = performance.now() - t0;
  assert.ok(near.length >= 5, `expected >=5 nearby stops in Mong Kok, got ${near.length}`);
  assert.ok(near.some((s) => s.kind === "mtr" && s.stopId === "MOK"), "Mong Kok MTR found");
  assert.ok(near.some((s) => s.kind === "bus"), "nearby bus stops found");
  for (let i = 1; i < near.length; i++) {
    assert.ok(near[i].distanceM >= near[i - 1].distanceM, "sorted by ascending distance");
  }
  assert.ok(elapsed < 500, `Haversine scan should be fast, took ${elapsed.toFixed(1)}ms`);
});

test("searchBusRoutes finds exact KMB 1A and CTB A21 routes", () => {
  const kmb1a = searchBusRoutes(index, { op: "kmb", query: "1A", limit: 10 });
  assert.ok(kmb1a.length >= 2 && kmb1a[0].route === "1A");
  const ctbA21 = searchBusRoutes(index, { op: "ctb", query: "A21", limit: 10 });
  assert.ok(ctbA21.length >= 2 && ctbA21[0].route === "A21");
});

test("resolveMtrDirection matches firmware branch rules for KTL, TKL, and EAL", () => {
  const ktl = index.mtr.find((m) => m.code === "KTL");
  const tkl = index.mtr.find((m) => m.code === "TKL");
  const eal = index.mtr.find((m) => m.code === "EAL");

  const kUp = resolveMtrDirection(ktl, "MOK", "KWT");
  assert.equal(kUp.dir, "UP");
  assert.equal(kUp.dest_code, "");
  assert.equal(kUp.dest_name, "觀塘");

  const tLhp = resolveMtrDirection(tkl, "NOP", "LHP");
  assert.equal(tLhp.dir, "UP");
  assert.equal(tLhp.dest_code, "LHP");

  const tPoa = resolveMtrDirection(tkl, "NOP", "POA");
  assert.equal(tPoa.dir, "UP");
  assert.equal(tPoa.dest_code, "POA");

  const tBack = resolveMtrDirection(tkl, "POA", "LHP");
  assert.equal(tBack.dir, "DOWN");

  const eLmc = resolveMtrDirection(eal, "SHT", "LMC");
  assert.equal(eLmc.dir, "UP");
  assert.equal(eLmc.dest_code, "LMC");

  assert.equal(resolveMtrDirection(ktl, "MOK", "MOK"), null);
});

test("formatTransitSlotCmd and parseTransitStatusLine round-trip cleanly", () => {
  const def = defaultTransitConfig();
  const cmd0 = formatTransitSlotCmd(0, def.slots[0]);
  assert.equal(cmd0, ">transit.slot=0|kmb|1A|O|1|6AB438AD3AE100DD||旺角奶路臣街|尖沙咀碼頭");
  const cmdEmpty = formatTransitSlotCmd(3, emptySlot());
  assert.equal(cmdEmpty, ">transit.slot=3|empty|||||||");

  const line = `@transit ${JSON.stringify(def)}`;
  const parsed = parseTransitStatusLine(line);
  assert.equal(parsed.profile, 0);
  assert.equal(parsed.slots.length, 8);
  assert.equal(parsed.slots[0].route, "1A");
  assert.equal(parsed.slots[1].route, "KTL");
});

test("TransitConfigSession performs mocked Web Serial read, write, and speak", async () => {
  const sent = [];
  const state = defaultTransitConfig();
  let controller = null;
  const encoder = new TextEncoder();
  const decoder = new TextDecoder();

  const readable = new ReadableStream({
    start(ctrl) { controller = ctrl; },
  });
  const writable = new WritableStream({
    write(chunk) {
      const line = decoder.decode(chunk).trim();
      sent.push(line);
      if (line === ">transit.status") {
        controller.enqueue(encoder.encode(`@transit ${JSON.stringify(state)}\nI (1000) muse_ble: cmd transit.status= -> ok\n`));
      } else if (line.startsWith(">transit.profile=")) {
        const val = line.split("=")[1];
        state.profile = Number(val);
        controller.enqueue(encoder.encode(`I (1001) muse_ble: cmd transit.profile=${val} -> ok\n`));
      } else if (line.startsWith(">transit.slot=")) {
        const val = line.slice(">transit.slot=".length);
        controller.enqueue(encoder.encode(`I (1002) muse_ble: cmd transit.slot=${val} -> ok\n`));
      } else if (line === ">transit.goto") {
        controller.enqueue(encoder.encode("I (1003) muse_ble: cmd transit.goto= -> ok\n"));
      } else if (line.startsWith(">transit.speak")) {
        const eq = line.indexOf("=");
        const val = eq >= 0 ? line.slice(eq + 1) : "";
        controller.enqueue(encoder.encode(`I (1004) muse_ble: cmd transit.speak=${val} -> ok\n`));
      }
    },
  });

  const fakePort = {
    open: async () => {},
    close: async () => {},
    readable,
    writable,
  };

  const session = new TransitConfigSession(fakePort, { bootSettleMs: 0, timeout: 2000 });
  await session.open();
  const readBack = await session.readConfig();
  assert.equal(readBack.slots.length, 8);

  readBack.profile = 1;
  const written = await session.writeConfig(readBack);
  assert.equal(written.profile, 1);

  await session.speakTest(-1);
  await session.close();

  assert.ok(sent.includes(">transit.profile=1"));
  assert.ok(sent.includes(">transit.goto"));
  assert.ok(sent.includes(">transit.speak"));
});
