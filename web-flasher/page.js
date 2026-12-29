// Copyright (c) Meta Platforms, Inc. and affiliates.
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

// The web flasher page's own script (index.html), kept in a file of its own:
// the page's Content-Security-Policy runs only scripts from this site.

import {
  createSessionLog, fileStamp, fingerprint, logFileName, stopMessage, transferLines, versionsMatch,
} from "./flasher-core.js";
import { saveBackup } from "./flash-backup.js";
import { flashMinimum, installFlasherHooks } from "./flasher-hooks.js";
import { installPacedSerial } from "./paced-serial.js";
import { isSdkToken, sendSdkToken } from "./sdk-token.js";
import { createTokenMemory } from "./token-memory.js";
import { readGadgetVersion } from "./version-read.js";
import { DeviceSettingsSession, SETTINGS, brightnessMin, settingValue, statusRows } from "./device-settings.js";
import {
  AZURE_DEFAULT_REGION, AZURE_REGIONS, AZURE_VOICES,
  EDGE_DEFAULT_URL, EDGE_DEFAULT_VOICE, EDGE_VOICES,
  GEMINI_TTS_DEFAULT_MODEL, GEMINI_TTS_DEFAULT_VOICE, GEMINI_TTS_MODELS, GEMINI_TTS_VOICES,
  LOCAL_STT_DEFAULT_MODEL, LOCAL_STT_PRESETS, LOCAL_TTS_PRESETS,
  MINIMAX_DEFAULT_MODEL, MINIMAX_VOICES,
  RELAY_DEFAULT_MODEL,
  TTS_DEFAULT_TONE, TTS_PITCH_DEFAULT, TTS_SPEED_DEFAULT,
  VoiceConfigSession, buildVoiceCommands, detectUiTtsMode,
  formatTtsPitch, formatTtsSpeed, isTtsKeyMissing,
} from "./voice-config.js";
import {
  LocalizedError, hasString, initLanguage, language, message, render, renderRich, setLanguage, t, translatePage,
} from "./i18n.js";
import { decodeMspix, encodeMspix01, quantizeFrame } from "./avatar-pack.js";
import { compilePetPack } from "./avatar-pets.js";
import {
  GEMINI_URL,
  SHEET_ACTIONS,
  buildAvatarPrompt,
  buildChatGptUrl,
  compileActionSlots,
  isMspixBytes,
  prepareFrameRgba,
  sliceSpriteSheet3x2,
  syncStyleInPrompt,
  syncSubjectInPrompt,
} from "./avatar-studio.js";
import { AvatarUploadSession } from "./avatar-upload.js";
import {
  TRANSIT_SLOTS_PER_PROFILE,
  TransitConfigSession,
  defaultTransitConfig,
  emptySlot,
  findNearbyStops,
  loadTransitIndex,
  resolveMtrDirection,
  searchBusRoutes,
} from "./transit-config.js";

// The whole session's log, for the Save log button: ESP Web Tools'
// and esptool-js's console output, the install's states, the version
// reads and the token step, every line masked as esp32/tools/redact.py
// masks secrets. Status lines go in as shown, in the page's language.
const log = createSessionLog();
log.teeConsole();
log.add("page", `Muse Gadget Web Flasher, ${navigator.userAgent}`);

const $ = (id) => document.getElementById(id);

// This browser's local storage, or null where it's blocked: then the
// page keeps nothing (no language choice, no token).
let storage = null;
try {
  storage = window.localStorage;
} catch {
  // Storage blocked.
}

// The page's language: the visitor's choice, kept in this browser, else
// the browser's own until they choose. Switching redraws every text,
// the status lines included, so they keep what they show as messages.
const statuses = new Map();   // status element -> [message, kind]
const redraws = [];
initLanguage({ storage, languages: navigator.languages ?? [navigator.language] });
const redraw = () => {
  translatePage(document);
  for (const [el, [text]] of statuses) el.textContent = render(text);
  for (const fn of redraws) fn();
};
for (const button of document.querySelectorAll("[data-lang]")) {
  button.addEventListener("click", () => {
    setLanguage(button.dataset.lang, { storage });
    log.add("page", `language ${language()}`);
    redraw();
  });
}
redraw();
log.add("page", `language ${language()}`);

const select = $("board");
const button = $("install");
const tokenInput = $("token");
const allPorts = $("all-ports");
const pacing = "SerialPort" in window ? installPacedSerial(SerialPort) : null;
// Without Web Serial the token, voice, settings and avatar buttons stay off: these notes say why.
for (const id of ["token-unsupported", "voice-unsupported", "settings-unsupported", "avatar-unsupported", "transit-unsupported"]) {
  const note = $(id);   // absent from an older cached index.html
  if (!note || pacing) continue;
  note.dataset.i18n = window.isSecureContext === false ? "install.notAllowed" : "install.unsupported";
  note.textContent = t(note.dataset.i18n);
  note.hidden = false;
}
// text: a message(), an Error, text from elsewhere (shown as it is), or a
// list of them. A new status also goes to the session log.
const showStatus = (el, text, kind = "") => {
  statuses.set(el, [text, kind]);
  const shown = render(text);
  // Each text write to a live region can be announced again, so unchanged text is left alone.
  if (el.textContent !== shown) {
    el.textContent = shown;
    if (shown) log.add("status", shown);
  }
  el.className = kind ? `status ${kind}` : "status";
};
const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

// A board list or build commit that hasn't come in by then fails like a missing one.
const STARTUP_WAIT_MS = 20000;
const errorText = (e) => e?.message || e?.name || String(e);

// build.json only names the footer's commit, so startup doesn't wait for it.
let buildState = "loading";   // then "loaded" or "unknown"
const showUnknownBuild = () => {
  if (buildState === "unknown") $("commit").textContent = t("footer.built.unknown");
};
redraws.push(showUnknownBuild);
const loadBuild = async () => {
  const r = await fetch("build.json", { cache: "no-cache", signal: AbortSignal.timeout(STARTUP_WAIT_MS) });
  if (!r.ok) throw new Error(`HTTP ${r.status}`);
  const commit = (await r.json())?.commit;
  if (typeof commit !== "string" || !/^[0-9a-f]{7,40}$/i.test(commit)) throw new Error("no commit id");
  return commit;
};
loadBuild().then(
  (commit) => {
    buildState = "loaded";
    log.add("page", `built from ${commit}`);
    const link = $("commit");
    link.href += `/commit/${commit}`;
    link.textContent = commit.slice(0, 7);
  },
  (e) => {
    buildState = "unknown";
    log.add("page", `built from an unknown commit (build.json: ${errorText(e)})`);
    showUnknownBuild();
  },
);

// Without a board list the page can't install, but the token step, Check
// version and Device settings still run: with no port filter and no
// board-specific write pacing.
const loadBoards = async () => {
  const r = await fetch("boards.json", { cache: "no-cache", signal: AbortSignal.timeout(STARTUP_WAIT_MS) });
  if (!r.ok) throw new Error(`HTTP ${r.status}`);
  const list = await r.json();
  const named = (value) => typeof value === "string" && value !== "";
  if (!Array.isArray(list) || !list.length || !list.every((b) => named(b?.board) && named(b.name))) {
    throw new Error("not a list of boards");
  }
  return list;
};
const boards = await loadBoards().catch((e) => {
  log.add("page", `boards.json failed to load (${errorText(e)})`);
  return [];
});
for (const { board, name } of boards) {
  select.add(new Option(name, board));
}

// The selected board and its build's manifest: the version it installs
// and how much flash it needs.
let board;
let manifest = null;
// The manifest's min_flash_bytes; null until a manifest that has one is in.
// Until then the installer stays off and ESP Web Tools has no manifest to
// install, so the flash check never runs without the build's minimum.
let minFlashBytes = null;
let manifestRequest = 0;
let manifestFailed = false;
// A manifest that hasn't come in by then fails like a missing one.
const MANIFEST_WAIT_MS = 20000;
// Redraws the page's buttons once they are set up (renderSettings, below).
let renderControls = () => {};

// Resolves to whether this was still the newest selection when its
// manifest came in; false at once when no board matches the selection.
const update = async () => {
  const request = ++manifestRequest;
  board = boards.find((b) => b.board === select.value);
  button.removeAttribute("manifest");
  manifest = null;
  minFlashBytes = null;
  renderControls();
  // Boards whose USB bridge drops bytes get their writes paced.
  pacing?.set(board?.pacing ?? null);
  showBoardNote();
  // Wrist-worn products (boards.json "worn"): a wake can stall the update.
  $("worn-note").hidden = !board?.worn;
  $("all-ports-row").hidden = !board?.usb;
  if (!board) {
    manifestFailed = true;
    showStatus($("install-status"), message("install.noBoards"), "error");
    return false;
  }
  const manifestPath = `firmware/${board.board}/manifest.json`;
  const loaded = await fetch(manifestPath, { cache: "no-cache", signal: AbortSignal.timeout(MANIFEST_WAIT_MS) })
    .then((r) => r.json()).catch(() => null);
  // The selection may have changed while this request was pending.
  if (request !== manifestRequest) return false;
  manifest = loaded;
  minFlashBytes = flashMinimum(loaded?.min_flash_bytes);
  if (minFlashBytes) {
    button.setAttribute("manifest", manifestPath);
    if (manifestFailed) showStatus($("install-status"), "");
  } else {
    showStatus($("install-status"), message("install.noManifest"), "error");
  }
  manifestFailed = !minFlashBytes;
  renderControls();
  return true;
};
// A board's note is "note.<board>" in i18n.js, if it has one.
const showBoardNote = () => {
  const key = board ? `note.${board.board}` : null;
  renderRich($("board-note"), key && hasString(key) ? t(key) : "");
};
redraws.push(() => board && showBoardNote());

// A folder lives only in this tab and is consumed by one install run's backup,
// which goes into a new file there. A save-file picker isn't used: it truncates
// an existing file it is given before the page could refuse it.
// Leave the choice on after use: continuing without a backup is explicit.
const backupOpt = $("backup-opt");
let backupFolder = null;
let choosingBackup = false;
let backupProgress = null;
if (backupOpt && window.showDirectoryPicker) {
  $("backup-panel").hidden = false;
  backupOpt.addEventListener("change", () => {
    backupFolder = null;
    $("backup-choice").hidden = !backupOpt.checked;
    showStatus($("backup-status"), "");
    renderControls();
  });
  $("backup-pick").addEventListener("click", async () => {
    choosingBackup = true;
    backupFolder = null;
    renderControls();
    try {
      backupFolder = await window.showDirectoryPicker({ mode: "readwrite" });
    } catch { /* cancellation leaves install disabled until the user decides */ }
    choosingBackup = false;
    showStatus($("backup-status"), message(backupFolder ? "backup.ready" : "backup.empty"), backupFolder ? "ok" : "error");
    renderControls();
  });
}

const selectBoard = async () => {
  if (await update()) log.add("page", `board ${board.board}: this page installs ${manifest?.version ?? "(no manifest)"}`);
};
select.addEventListener("change", selectBoard);
await selectBoard();

// The token: kept in this page only, unless the user ticks "Remember
// this token on this computer" (token-memory.js). Once
// entered, step 1 folds to its first 12 characters (the hint
// gadgets.muse.ai shows; this page only, never a log) and step 2 takes
// the focus.
const memory = createTokenMemory(storage, isSdkToken);
const token = () => memory.token();
const remember = $("token-remember");
const showRemember = () => {
  remember.checked = memory.remember();
  $("token-forget").hidden = !memory.saved();
};
const showToken = (entering = false) => {
  const saved = token();
  const done = Boolean(saved) && !entering;
  $("step-install").className = "card step active";
  $("step-token").className = `card step ${done ? "done" : "active"}`;
  $("token-badge").textContent = done ? "✓" : "2";
  $("token-saved").hidden = !done;
  $("token-entry").hidden = done;
  $("token-hint").textContent = saved ? `${saved.slice(0, 12)}…` : "";
  $("token-warning").hidden = Boolean(saved);
  showRemember();
};
if (token()) log.add("token", `remembered on this computer (${fingerprint(token())})`);
tokenInput.addEventListener("input", () => {
  const value = tokenInput.value.trim();
  if (memory.enter(value)) {
    tokenInput.value = "";
    showStatus($("token-check"), "");
    log.add("token", `entered (${fingerprint(value)})`);
    showToken();
    select.focus();
  } else {
    showStatus($("token-check"), value ? message("token.invalid") : "", value ? "error" : "");
  }
});
tokenInput.addEventListener("blur", () => {
  if (!tokenInput.value.trim()) showToken();   // changed their mind
});
$("change-token").addEventListener("click", (e) => {
  e.preventDefault();
  showToken(true);
  tokenInput.focus();
});
$("clear-token").addEventListener("click", (e) => {
  e.preventDefault();
  memory.clear();
  log.add("token", "cleared (and any saved copy deleted)");
  showToken();
  tokenInput.focus();
});
remember.addEventListener("change", () => {
  memory.setRemember(remember.checked);
  log.add("token", remember.checked ? `remember on (${memory.saved() ? "saved" : "saved once it reaches a gadget"})` : "remember off (saved copy deleted)");
  showRemember();
});
$("token-forget").addEventListener("click", () => {
  memory.forget();
  log.add("token", "saved copy forgotten");
  showRemember();
});
showToken();
if (token()) select.focus();

// While the token goes out, Device settings can't take a port.
let tokenSending = false;
let voiceRunning = false;
let activeVoiceSession = null;
let avatarRunning = false;
let activeAvatarSession = null;
let avatarPack = null;
let transitRunning = false;
let activeTransitSession = null;
// Sends the token over `port`, the one picked for this send and no other,
// saying how it goes in statusEl. `says` gives what to say while sending,
// once the gadget stored it and on a failure (the install step names the
// version it checked). `hintOtherPort`: a silent port gets the hint to
// pick the board's other port (a CH342 bridge shows two, #556).
const send = async (port, statusEl, says = {}, { hintOtherPort = false } = {}) => {
  if (tokenSending) return;
  const value = token();
  showStatus(statusEl, says.sending ?? message("token.sending"));
  log.add("token", `sending the SDK token (${fingerprint(value)})`);
  tokenSending = true;
  renderSettings();
  const failed = (e) => showStatus(statusEl, says.failed?.(e) ?? e, "error");
  let stored = false;
  const storedIt = () => {
    if (!stored) {
      stored = true;
      memory.sent(value);
      log.add("token", `the gadget stored it and restarts with it${memory.saved() ? "; saved on this computer" : ""}`);
      showRemember();
    }
    showStatus(statusEl, says.sent ?? message("token.sent"), "ok");
  };
  let retries = 0;
  try {
    await sendSdkToken(port, value, {
      // Said at once; the port controls stay off until the send ends.
      onAnswered: (error) => (error ? failed(error) : storedIt()),
      onWriteTimeout: (error) => (stored ? showStatus(statusEl, error, "error") : failed(error)),
      onReadError: failed,
      onReadRetry: (e) => {
        if (++retries <= 3) log.add("token", `read error, reading on: ${e?.name}${e?.message ? ` (${e.message})` : ""}`);
      },
    });
    storedIt();
  } catch (e) {
    log.add("token", `failed: ${e.message}`);
    const shown = hintOtherPort && e?.i18n?.key === "token.noAnswer"
      ? message("token.noAnswerTryOther")
      : e;
    showStatus(statusEl, says.failed?.(e) ?? shown, "error");
  } finally {
    const more = retries - 3;
    if (more > 0) log.add("token", `${more} more read error${more === 1 ? "" : "s"}, read on the same way`);
    tokenSending = false;
    renderSettings();
  }
};

// Reads the gadget's version; resolves to { version, source } or null, and
// onFailed(error) hears why this read failed, if it did (a failed read at once,
// though a stuck write may keep the port a while longer).
// A read that opens the port holds it: the installer, the token step and
// Device settings wait for it.
let versionReading = false;
const readVersion = async (port, what, { onFailed, ...options } = {}) => {
  const holds = options.open !== false;
  if (holds) {
    versionReading = true;
    renderSettings();
  }
  try {
    const found = await readGadgetVersion(port, { ...options, onReadError: onFailed, onLine: (line) => log.add("gadget", line) });
    log.add("version", found ? `${what}: ${found.version} (${found.source === "answer" ? "asked" : "boot log"})` : `${what}: the gadget didn't say`);
    return found;
  } catch (e) {
    log.add("version", `${what}: ${e.message}`);
    onFailed?.(e);
    return null;
  } finally {
    if (holds) {
      versionReading = false;
      renderSettings();
    }
  }
};
const portName = (port) => {
  const { usbVendorId: v, usbProductId: p } = port?.getInfo?.() ?? {};
  return v === undefined ? "a serial port" : `USB ${v.toString(16).padStart(4, "0")}:${p.toString(16).padStart(4, "0")}`;
};

// One run of the installer, from the dialog opening its port to it closing.
let installRun = null;
// What keeps the board put for the installer, whose port filter, manifest, erase
// policy and pacing come from it: each { port } from its picker (null while it's
// open) until the page is done with the dialog that used the port.
const portHolds = new Set();
const takeHold = () => {
  const hold = { port: null };
  portHolds.add(hold);
  renderControls();
  return hold;
};
const releaseHold = (hold) => {
  portHolds.delete(hold);
  renderControls();
};
const releasePort = (port) => {
  for (const hold of portHolds) if (hold.port === port) portHolds.delete(hold);
  renderControls();
};
// The hold of a pick whose port hasn't been asked to open yet: only that next open is the
// pick's, so only its failure (which gets no dialog) gives the hold back.
const awaitingOpen = new WeakMap();
// Each picked port's last close() as { closing, pending }: it can still be settling after Web
// Serial has cleared both streams, and a second close() meanwhile fails at once.
const lastClose = new WeakMap();
// What `promise` resolves to, or undefined once `ms` have passed.
const within = (promise, ms) => {
  let timer;
  return Promise.race([promise, new Promise((resolve) => { timer = setTimeout(resolve, ms); })])
    .finally(() => clearTimeout(timer));
};
// Ports whose aborted version read got stuck on a write the gadget didn't take, each to its
// quarantine: no picker hands them out until a close of the port succeeds or it's unplugged.
const stuckPorts = new WeakMap();
const quarantine = (port, readDone) => {
  const q = {};
  stuckPorts.set(port, q);
  log.add("install", `the version read is stuck writing to ${portName(port)}; that port stays out of use until it closes or is unplugged`);
  // An unplugged port can come back as the same object, opened by something else: from then on
  // this quarantine neither closes nor frees it.
  const live = () => stuckPorts.get(port) === q;
  const release = () => {
    if (!live()) return;
    stuckPorts.delete(port);
    port.removeEventListener?.("disconnect", release);
    log.add("install", `${portName(port)} is free again`);
  };
  port.addEventListener?.("disconnect", release);
  readDone.then(() => live() && portClosed(port, live)).then(async (closed) => {
    const last = lastClose.get(port);
    if (!closed && live() && last?.pending) closed = await last.closing.then(() => live() && !(port.readable || port.writable), () => false);
    if (closed) release();
  }).catch(() => {});
};
// Each port's unplugs, counted from when an install run first connects to it: a run keeps its port out
// of use only while the connection it had is still there, since an unplugged port can come back as the
// same object, opened by something else.
const unplugs = new WeakMap();
const pickedAt = new WeakMap();   // a port's unplugs when the installer last picked it
const unplugsOf = (port) => {
  if (!unplugs.has(port)) {
    unplugs.set(port, 0);
    port.addEventListener?.("disconnect", () => unplugs.set(port, unplugs.get(port) + 1));
  }
  return unplugs.get(port);
};
// Stops the version read the dialog's connection started. A write the gadget doesn't take outlives
// the abort, so the read gets 2 s, then its port is kept out of use, if the wait is still `wanted()`
// and the port hasn't been unplugged since the run connected; resolves to whether the read ended.
const oldReadStopped = async (s, wanted = () => true) => {
  if (!s.oldRead) return true;
  s.oldRead.abort.abort();
  if (!stuckPorts.has(s.port) && await within(s.oldRead.done.then(() => true), 2000)) return true;
  if (!stuckPorts.has(s.port) && wanted() && unplugsOf(s.port) === s.unplugs) quarantine(s.port, s.oldRead.done);
  return false;
};
// Dialogs the user or the page has started closing: nothing installs from them.
const closingDialogs = new WeakSet();
// The run's pending Install click, if any: a newer screen in its dialog (Back) drops it.
const dropAttempt = (dialog) => {
  if (installRun?.dialog === dialog) installRun.attempt = null;
};
// While the gadget mustn't be touched, leaving the page asks first.
let busy = false;
window.addEventListener("beforeunload", (e) => {
  if (busy) e.preventDefault();
});

// The installer dialog's module didn't load: Connect & install stays off, and a note says why.
let dialogFailed = false;

// The page's own pickers skip the installer's hold below: Send token and Check
// version hold the board with their own flags, and Device settings closes its
// port when the board changes.
let pickPort = () => navigator.serial.requestPort();

if (pacing) {
  let lastLogged = "";
  // The install dialog's module, loaded with the page: an open page never needs it from
  // the site again (a later deploy or rollback may have removed it), and the button opens
  // the port before it loads the dialog, which is what closes the port.
  import("./vendor/esp-web-tools/install-dialog-im156JnI.js").catch((e) => {
    log.add("install", `installer dialog failed to load (${e?.message ?? e})`);
    dialogFailed = true;
    renderControls();
  });
  customElements.whenDefined("ewt-install-dialog").then(() => renderControls());
  installFlasherHooks({
    getSelection: () => ({ usb: allPorts.checked ? null : board?.usb ?? null, minFlashBytes, erase: board?.erase ?? true }),
    beforeChange: async (loader, size, dialog) => {
      if (!backupOpt?.checked) return;
      const run = installRun;
      // A retry from the same dialog (Back, then Install) after a failed erase or
      // write: the flash from before is in this run's verified backup.
      if (run?.backedUp && run.dialog === dialog) return;
      const folder = backupFolder;
      backupFolder = null;
      const check = () => {
        if (!folder || !run || !run.started || run.dialog !== dialog || run !== installRun ||
            closingDialogs.has(dialog) || unplugsOf(run.port) !== run.unplugs) throw new LocalizedError("backup.failed");
      };
      // The dialog draws its lines (transferLines below) again for each percent.
      const showProgress = (percent) => {
        backupProgress = percent;
        dialog.requestUpdate?.();
      };
      showProgress(0);
      try {
        const file = await saveBackup(loader, size, folder, `gadget-private-${fileStamp(new Date())}`, check, (fraction) => {
          const percent = Math.floor(100 * fraction);
          if (backupProgress !== percent) showProgress(percent);
        });
        run.backedUp = true;
        showStatus($("backup-status"), message("backup.saved", { file }), "ok");
      } catch {
        showStatus($("backup-status"), message("backup.failed"), "error");
        throw new LocalizedError("backup.failed");
      } finally {
        showProgress(null);
        renderControls();
      }
    },
    onErase: () => {
      if (installRun) installRun.erased = true;
      log.add("install", "erasing the flash");
    },
    onWrite: () => {
      if (installRun) installRun.writeStarted = true;
      log.add("install", "writing the firmware");
    },
    onInstalled: (port) => {
      if (installRun) installRun.installed = true;
      log.add("install", `written over ${portName(port)}`);
    },
    log: (text) => log.add("page", text),
    dialog: {
      // The dialog has the port open: read the version the gadget runs
      // now, so a stop can say what it still runs.
      // The dialog also starts over after a failed install (its Back):
      // the same run, keeping what the gadget went through.
      onConnected: (dialog) => {
        if (installRun?.dialog === dialog) {
          if (installRun.erased || installRun.writeStarted) return;
        } else {
          installRun = {
            dialog, board, manifest, port: dialog.port, started: false, erased: false, writeStarted: false,
            installed: false, backedUp: false, oldVersion: null, unplugs: pickedAt.get(dialog.port) ?? unplugsOf(dialog.port),
          };
          log.add("install", `connected to ${portName(dialog.port)} for ${board.name}; this page installs ${manifest?.version ?? "?"}`);
          showStatus($("install-status"), "");
          renderControls();
        }
        const s = installRun;
        if (s.oldRead) return;
        const abort = new AbortController();
        s.oldRead = {
          abort,
          done: readVersion(s.port, "before", { open: false, timeoutMs: 4500, askEveryMs: 1500, signal: abort.signal })
            .then((found) => (s.oldVersion = found?.version ?? null)),
        };
      },
      // The install takes the port: stop the read first, then install only if this Install click is
      // still the run's one pending click, on the same screen of a dialog that is still up. A read
      // that won't stop means the install couldn't take the port either, and so does an unplug since
      // the dialog connected: close the dialog. A click dropped meanwhile (Back) leaves the dialog as
      // the user left it.
      beforeInstall: async (dialog) => {
        const s = installRun;
        if (!s) return !closingDialogs.has(dialog);
        if (s.dialog !== dialog || s.attempt || closingDialogs.has(dialog)) return false;
        const attempt = (s.attempt = {});
        const stopped = await oldReadStopped(s, () => s.attempt === attempt);
        const current = s.attempt === attempt;
        if (current) s.attempt = null;
        if (!current || installRun !== s) return false;
        if (!stopped || unplugsOf(s.port) !== s.unplugs) {
          if (!closingDialogs.has(dialog)) {
            closingDialogs.add(dialog);
            dialog._closeDialog?.();
          }
          return false;
        }
        if (closingDialogs.has(dialog)) return false;
        s.started = true;
        busy = true;
        log.add("install", "install confirmed");
        return true;
      },
      onDialogState: dropAttempt,
      onClosing: (dialog) => {
        closingDialogs.add(dialog);
        dropAttempt(dialog);
      },
      onState: (state) => {
        // Every install state carries the manifest the dialog installs: the
        // version read back afterwards must be that one, even if the page
        // loaded an older manifest before a new build was published.
        if (installRun && state.manifest) installRun.manifest = state.manifest;
        const pct = state.state === "writing" ? Math.floor((state.details?.percentage ?? 0) / 10) * 10 : null;
        const line = pct === null ? `${state.state}: ${state.message}` : `writing: ${pct}%`;
        if (line !== lastLogged) {
          lastLogged = line;
          log.add("install", line);
          if (state.state === "error") log.add("install", `error ${state.details?.error ?? ""}`, state.details?.details ?? "");
        }
        if (state.state === "erasing" || state.state === "writing") {
          showStatus($("install-status"), transferLines(board));
        }
      },
      // Drawn into the dialog, in the page's language.
      transferLines: () => backupProgress === null ? transferLines(board)
        : [message("backup.progress", { percent: backupProgress }), ...transferLines(board)],
      onFinished: () => log.add("install", "written; closing the installer to check the version"),
    },
  });

  // ESP Web Tools' button, and its Try Again after a cancel, ask for a port here
  // and open it before they make the dialog: a failed open gets no dialog.
  const requestPort = navigator.serial.requestPort.bind(navigator.serial);
  pickPort = requestPort;
  navigator.serial.requestPort = async (...args) => {
    // The "No port selected" dialog loads after the cancel, so its Try Again can come while
    // Connect & install is off: then it gets no port, which the button takes as no pick.
    if ($("install-activate").disabled) {
      log.add("install", "Try Again while Connect & install is off: no port asked for");
      return null;
    }
    const hold = takeHold();
    let port;
    try {
      port = hold.port = await requestPort(...args);
    } catch (e) {
      releaseHold(hold);
      throw e;
    }
    if (stuckPorts.has(port)) {
      releaseHold(hold);
      showStatus($("install-status"), message("port.stuck"), "error");
      return null;
    }
    awaitingOpen.set(port, hold);
    pickedAt.set(port, unplugsOf(port));   // an unplug before the dialog connects counts too
    if (!lastClose.has(port)) {
      lastClose.set(port, null);
      const { open, close } = port;
      port.open = async (...options) => {
        const hold = awaitingOpen.get(port);
        awaitingOpen.delete(port);
        try {
          return await open.apply(port, options);
        } catch (e) {
          if (hold) releaseHold(hold);
          throw e;
        }
      };
      port.close = (...options) => {
        const pending = lastClose.get(port)?.pending;
        const closing = close.apply(port, options);
        if (!pending) {
          const last = { closing, pending: true };
          const settled = () => { last.pending = false; };
          closing.then(settled, settled);
          lastClose.set(port, last);
        }
        return closing;
      };
    }
    return port;
  };
}

// A best-effort wait for the port to close, about 4 s (longer when a throttled tab's timers run late):
// up to 2 s for its streams to go, then it closes the port unless a close is pending, the rest for the
// close; once `live()` is false it leaves the port alone. Resolves to whether a close succeeded.
const portClosed = async (port, live = () => true) => {
  const start = performance.now();
  const open = () => Boolean(port.readable || port.writable);
  while (live() && open() && performance.now() - start < 2000) await sleep(100);
  if (!live()) return false;
  const last = lastClose.get(port);
  const closing = last?.pending || !open() ? last?.closing : port.close();
  if (!closing) return !open();
  const closed = closing.then(() => live() && !open(), () => false);
  return (await within(closed, Math.max(0, start + 4000 - performance.now()))) === true;
};

// After an install the installer closes, and the page reads the version
// back before it sends the token and says Done. A stop before the
// end says what state the gadget is in.
const afterInstall = async (s) => {
  const status = $("install-status");
  const stopped = () => stopMessage({
    erased: s.erased, writeStarted: s.writeStarted, cancelled: !s.started, oldVersion: s.oldVersion,
  });
  if (!(await oldReadStopped(s))) {
    busy = false;
    showStatus(status, [stopped(), message("port.stuck")], "error");
    return;
  }
  const closed = await portClosed(s.port);

  if (!s.installed) {
    busy = false;
    showStatus(status, stopped(), s.started || s.erased ? "error" : "");
    return;
  }
  // The port is still the installer's: the read-back can't open it.
  if (!closed) {
    busy = false;
    showStatus(status, message("install.portNotClosed"), "error");
    return;
  }

  showStatus(status, [message("install.checking"), ...transferLines(s.board)]);
  const expected = s.manifest?.version ?? null;
  let stalled = false;
  let failed = false;
  const found = await readVersion(s.port, "after", {
    onWriteTimeout: (error) => { stalled = true; showStatus(status, error, "error"); },
    onFailed: (error) => {
      failed = true;
      if (!stalled) showStatus(status, message("install.noVersionBecause", { error: error.reason ?? error }), "error");
    },
    afterFound: async ({ version: foundVersion, sendCommand }) => {
      if (!versionsMatch(expected, foundVersion)) return;
      const uiLangEl = $("post-flash-zh-hk");
      if (!uiLangEl) return;
      const uiLang = uiLangEl.checked ? "zh_hk" : "en";
      const ok = await sendCommand(
        `ui_lang=${uiLang}`,
        (line) => line.includes(`cmd ui_lang=${uiLang} -> ok`),
        600,
      );
      log.add("voice", ok ? `post-flash ui_lang=${uiLang} confirmed` : `post-flash ui_lang=${uiLang} unconfirmed (continues)`);
    },
  });
  busy = false;
  if (!found) {
    if (!stalled && !failed) showStatus(status, message("install.noVersion"), "error");
    return;
  }
  const { version } = found;
  if (!versionsMatch(expected, found.version)) {
    showStatus(
      status,
      expected ? message("install.wrongVersion", { version, expected }) : message("install.wrongVersionUnknown", { version }),
      "error",
    );
    return;
  }
  log.add("version", `matches the manifest's ${expected}`);
  if (!token()) {
    showStatus(status, message("install.needToken", { version }), "error");
    tokenInput.focus();
    return;
  }
  await send(s.port, status, {
    sending: message("install.sendingToken", { version }),
    sent: message("install.done", { version }),
    failed: (error) => message("install.tokenFailed", { version, error }),
  });
};
document.addEventListener("closed", async (e) => {
  if (e.target.localName !== "ewt-install-dialog") return;
  // Only the run on the port this dialog used.
  const port = e.target.port ?? installRun?.port;
  const s = installRun?.port === port ? installRun : null;
  if (s) installRun = null;
  const hold = takeHold();
  try {
    if (s) await afterInstall(s);
    else if (port) await portClosed(port);
  } finally {
    // The board comes back even if the port couldn't be closed.
    if (port) releasePort(port);
    releaseHold(hold);
  }
});

const askForPort = async (statusEl) => {
  try {
    const port = await pickPort();
    if (!stuckPorts.has(port)) return port;
    showStatus(statusEl, message("port.stuck"), "error");
    return null;
  } catch (e) {
    // Cancelling the picker says nothing; any other rejection is shown in statusEl.
    if (e?.name !== "NotFoundError") {
      showStatus(statusEl, message("port.pickFailed", { error: e?.message || e?.name || String(e) }), "error");
    }
    return null;   // no port picked
  }
};

$("send-token").disabled = !pacing;
$("send-token").addEventListener("click", async () => {
  if (!token()) {
    showStatus($("token-status"), message("already.needToken"), "error");
    tokenInput.focus();
    return;
  }
  const port = await askForPort($("token-status"));
  if (port) await send(port, $("token-status"), {}, { hintOtherPort: true });
});

$("check-version").disabled = !pacing;
$("check-version").addEventListener("click", async () => {
  const port = await askForPort($("token-status"));
  if (!port) return;
  const status = $("token-status");
  showStatus(status, message("version.asking"));
  let stalled = false;
  let failed = false;
  const found = await readVersion(port, "check", {
    onWriteTimeout: (error) => { stalled = true; showStatus(status, error, "error"); },
    onFailed: (error) => {
      failed = true;
      if (!stalled) showStatus(status, error, "error");
    },
  });
  const expected = manifest?.version;
  if (!found) {
    if (!stalled && !failed) showStatus(status, message("version.none"), "error");
    return;
  }
  if (!board) {
    showStatus(status, message("version.noBoards", { version: found.version }));
    return;
  }
  const params = { version: found.version, board: board.name };
  if (versionsMatch(expected, found.version)) {
    showStatus(status, message("version.current", params), "ok");
  } else if (expected) {
    showStatus(status, message("version.other", { ...params, expected }));
  } else {
    showStatus(status, message("version.noBuild", params));
  }
});

const saveLog = () => {
  if (buildState === "loading") log.add("page", "build.json still loading, so the commit isn't known yet");
  log.add("page", "log saved");
  const link = document.createElement("a");
  link.href = URL.createObjectURL(new Blob([log.text()], { type: "text/plain" }));
  link.download = logFileName(board?.board, new Date());
  link.click();
  setTimeout(() => URL.revokeObjectURL(link.href), 1000);
};
for (const id of ["save-log", "save-log-voice", "save-log-footer"]) {
  $(id)?.addEventListener("click", saveLog);
}

// Device settings: reads ">status" and changes the settings
// device-settings.js allows that the gadget reports, each confirmed by the
// gadget and read back.
const field = (key) => $(`set-${key}`);
// The settings this page has a control for: an older index.html (cached) has
// no Wake word row.
const SETTING_KEYS = Object.keys(SETTINGS).filter((key) => field(key));
let settings = null;   // the open DeviceSettingsSession
let confirmed = null;  // the gadget's last status
let settingsBusy = false;
let settingsClosing = null;   // close() of the last session, until it finishes
const draft = () =>
  Object.fromEntries(SETTING_KEYS.map((key) => [
    key,
    SETTINGS[key].boolean ? field(key).checked : field(key).value === "" ? NaN : Number(field(key).value),
  ]));
const reported = (key) => settingValue(confirmed, key) !== undefined;
const edits = () => {
  if (!confirmed) return [];
  const values = draft();
  return SETTING_KEYS.filter((key) => reported(key) && values[key] !== settingValue(confirmed, key));
};
const renderSettings = () => {
  const online = Boolean(settings?.online);
  const changed = edits();
  // One install at a time, and no other port action until the page is done with its port (the
  // read-back and token send follow the dialog). installRun also covers a dialog whose port
  // skipped the picker hook.
  const installing = portHolds.size > 0 || Boolean(installRun);
  const busyOther = tokenSending || voiceRunning || avatarRunning || transitRunning;
  $("settings-connect").textContent = t(online ? "settings.disconnect" : "settings.connect");
  $("settings-connect").disabled =
    settingsBusy || !pacing || Boolean(settingsClosing) || versionReading || busyOther || installing;
  // While the card holds a port, or is still giving one back, the
  // installer and the token step can't open it: they stay off until then.
  // (Closing first on their click wouldn't do: the port picker needs the
  // click's user activation, and closing can take a moment.)
  const holding = Boolean(settings || settingsClosing);
  // The board stays put while the installer, a token send, voice wizard, avatar studio or a version read uses a port.
  select.disabled = installing || busyOther || versionReading;
  // The button opens the port before the dialog that closes it: on only once the dialog is defined.
  const dialogDefined = Boolean(customElements.get("ewt-install-dialog"));
  $("install-activate").disabled = holding || busyOther || installing || !minFlashBytes || !dialogDefined;
  if (backupOpt) {
    backupOpt.disabled = $("backup-pick").disabled = installing || choosingBackup;
    if (choosingBackup || (backupOpt.checked && !backupFolder)) $("install-activate").disabled = true;
  }
  const dialogNote = $("install-dialog-failed");   // absent from an older cached index.html
  if (dialogNote) dialogNote.hidden = !dialogFailed || dialogDefined;
  $("send-token").disabled = !pacing || holding || busyOther || installing;
  // Check version opens a port too, and while a version read holds one
  // the installer and the token step wait as well.
  $("check-version").disabled = !pacing || holding || busyOther || versionReading || installing;
  if (versionReading) $("install-activate").disabled = $("send-token").disabled = true;
  const usbBlocked = !pacing || holding || busyOther || versionReading || installing;
  for (const id of ["voice-read", "voice-write", "voice-test"]) {
    const btn = $(id);
    if (btn) btn.disabled = usbBlocked;
  }
  if ($("voice-fields")) $("voice-fields").disabled = voiceRunning;
  if ($("avatar-install")) $("avatar-install").disabled = usbBlocked || !avatarPack;
  if ($("avatar-restore")) $("avatar-restore").disabled = usbBlocked;
  if ($("avatar-download")) $("avatar-download").disabled = !avatarPack;
  for (const id of ["transit-read", "transit-write", "transit-speak", "transit-reset"]) {
    if ($(id)) $(id).disabled = usbBlocked;
  }
  for (const id of ["avatar-pet", "avatar-hat", "avatar-wear", "avatar-palette", "avatar-file",
    "avatar-profile", "avatar-multi-profile", "avatar-colors", "avatar-fit",
    "avatar-remove-white", "avatar-remove-holes", "avatar-dither",
    "avatar-tab-pet", "avatar-tab-upload", "avatar-diy-multi", "avatar-diy-single",
    "avatar-import-btn", "avatar-mspix-clear"]) {
    if ($(id)) $(id).disabled = avatarRunning;
  }
  $("settings-holds-port").hidden = $("settings-holds-token").hidden =
    !holding && !voiceRunning && !avatarRunning && !transitRunning;
  if ($("settings-holds-voice")) $("settings-holds-voice").hidden = !holding && !avatarRunning && !transitRunning;
  if ($("settings-holds-avatar")) $("settings-holds-avatar").hidden = !holding && !voiceRunning && !transitRunning;
  if ($("settings-holds-transit")) $("settings-holds-transit").hidden = !holding && !voiceRunning && !avatarRunning;
  $("settings-reload").hidden = !online;
  $("settings-reload").disabled = settingsBusy;
  $("settings-form").hidden = !confirmed;
  $("settings-fields").disabled = settingsBusy || !online;
  $("settings-save").disabled =
    settingsBusy || !online || !changed.length || !$("settings-form").checkValidity();
  $("settings-changes").textContent = changed.length ? t("settings.unsaved", { count: changed.length }) : "";
  $("out-brightness").textContent = `${field("brightness").value}%`;
  $("out-volume").textContent = `${field("volume").value}%`;
  $("out-mic_gain").textContent = `${field("mic_gain").value} dB`;
  $("settings-device").hidden = $("settings-all").hidden = !confirmed;
  if (confirmed) {
    const { name, fw, wifi } = confirmed.device;
    const unknown = message("settings.unknown");
    $("settings-device").textContent = t("settings.device", {
      board: confirmed.board, name: name || "Muse Gadget", fw: fw || unknown, wifi: wifi?.state || unknown,
    });
  }
  $("settings-rows").replaceChildren(
    ...(confirmed ? statusRows(confirmed) : []).map((cells) => {
      const tr = document.createElement("tr");
      for (const text of cells) {
        const td = document.createElement("td");
        td.textContent = text;
        tr.append(td);
      }
      return tr;
    }),
  );
};
const showSettings = (status) => {
  confirmed = status;
  if (status) {
    field("brightness").min = brightnessMin(status);   // the gadget's own floor, if it has one
    for (const key of SETTING_KEYS) {
      // Only the settings this board reports: the rest are hidden and left
      // out of the form's checks.
      const shown = reported(key);
      field(key).disabled = !shown;
      for (const el of [$(`control-${key}`), $(`label-${key}`)]) if (el) el.hidden = !shown;   // an older page has neither
      if (!shown) continue;
      if (SETTINGS[key].boolean) field(key).checked = settingValue(status, key);
      else field(key).value = settingValue(status, key);
    }
  }
  renderSettings();
};
const settingsTask = async (fn) => {
  settingsBusy = true;
  renderSettings();
  try {
    await fn();
  } catch (e) {
    showStatus($("settings-status"), e instanceof Error && e.code ? e : message("settings.talkFailed"), "error");
  } finally {
    settingsBusy = false;
    renderSettings();
  }
};
// Gives the port back; the installer and token step wait for it.
const closeSettings = async () => {
  const old = settings;
  settings = null;
  if (!old) return;
  const closing = old.close();
  settingsClosing = closing;
  showSettings(null);
  try {
    await closing;
    showStatus($("settings-status"), message("settings.disconnected"));
  } catch (e) {
    showStatus($("settings-status"), e, "error");
  } finally {
    if (settingsClosing === closing) settingsClosing = null;
    renderSettings();
  }
};
$("settings-connect").addEventListener("click", () =>
  settingsTask(async () => {
    if (settings) return closeSettings();
    const port = await askForPort($("settings-status"));
    if (!port) return;
    const session = new DeviceSettingsSession(port, {
      // The card keeps the port until it has closed; meanwhile it says why.
      onCloseStuck: (e) => showStatus($("settings-status"), e, "error"),
      onDisconnect: (e) => {
        if (settings !== session) return;
        settings = null;
        const closing = session.close().catch(() => {});
        settingsClosing = closing;
        showSettings(null);
        showStatus($("settings-status"), e.message ? e : message("settings.unplugged"), "error");
        closing.then(() => {
          if (settingsClosing === closing) settingsClosing = null;
          renderSettings();
        });
      },
    });
    settings = session;
    renderSettings();   // the installer and token step go off from here
    showStatus($("settings-status"), message("settings.reading"));
    let status;
    try {
      status = await session.connect();
    } catch (e) {
      if (settings !== session) return;   // closed meanwhile; it said so
      settings = null;
      throw e;
    }
    if (settings !== session) return;
    showSettings(status);
    showStatus($("settings-status"), message("settings.current"), "ok");
  }),
);
// Results from a session closed meanwhile (the board changed) are
// dropped: closeSettings() already cleared the card.
$("settings-reload").addEventListener("click", () =>
  settingsTask(async () => {
    const session = settings;
    if (!session) return;
    const status = await session.query();
    if (settings !== session) return;
    showSettings(status);
    showStatus($("settings-status"), message("settings.current"), "ok");
  }),
);
$("settings-form").addEventListener("submit", (e) => {
  e.preventDefault();
  if (settingsBusy || !settings || !$("settings-form").reportValidity()) return;
  void settingsTask(async () => {
    const session = settings;
    const values = draft();
    let status = confirmed;
    let key;
    try {
      for (key of edits()) {
        showStatus($("settings-status"), message("settings.saving"));
        status = await session.set(key, values[key]);
      }
    } catch (e) {
      if (settings !== session) return;
      // Show what the gadget has now; edits not yet saved are dropped.
      try {
        if (session.online) showSettings(await session.query());
      } catch {}
      const setting = message(`setting.${key}`);
      throw Object.assign(
        e.code ? new LocalizedError("settings.saveFailed", { setting, error: e }) : new LocalizedError("settings.notSaved", { setting }),
        { code: "SAVE" },
      );
    }
    if (settings !== session) return;
    showSettings(status);
    showStatus($("settings-status"), message("settings.saved"), "ok");
  });
});
for (const key of SETTING_KEYS) field(key).addEventListener("input", renderSettings);

// ---- Step 3: Cantonese Voice Wizard & shared-MacBook key clearing ----------
let lastVoiceStatus = null;
const ensureSelectOption = (selectEl, value) => {
  if (!selectEl || !value) return;
  const hasOption = Array.from(selectEl.options ?? []).some((opt) => opt.value === value);
  if (!hasOption) selectEl.add?.(new Option(value, value));
  selectEl.value = value;
};
const setPresetOrCustom = (selectEl, customEl, value, presets, fallback) => {
  if (!selectEl || !customEl) return;
  if (!value || presets.includes(value)) {
    selectEl.value = value || fallback;
    customEl.value = "";
  } else {
    selectEl.value = "__custom__";
    customEl.value = value;
  }
};
const readPresetOrCustom = (selectEl, customEl, fallback) => {
  const selected = selectEl?.value ?? fallback;
  return selected === "__custom__" ? (customEl?.value ?? "") : selected;
};
const renderVoiceSummary = () => {
  const box = $("voice-current");
  const textEl = $("voice-summary-text");
  if (!box || !textEl) return;
  if (!lastVoiceStatus) {
    box.hidden = true;
    return;
  }
  box.hidden = false;
  const s = lastVoiceStatus;
  const uiMode = detectUiTtsMode(s);
  const langLabel = t(s.ui_lang === "zh_hk" ? "voice.uiLangZhHk" : "voice.uiLangEn");
  const sttKeyMap = {
    muse: "voice.sttMuse",
    gemini: "voice.sttGemini",
    local: "voice.sttLocal",
  };
  const sttLabel = t(sttKeyMap[s.stt] ?? "voice.sttMuse");
  const ttsKeyMap = {
    minimax: "voice.ttsMinimax",
    edge_cf: "voice.ttsEdgeCf",
    gemini: "voice.ttsGemini",
    azure: "voice.ttsAzure",
    local_ai: "voice.ttsLocalAi",
    relay: "voice.ttsRelay",
    off: "voice.ttsOff",
  };
  const ttsLabel = t(ttsKeyMap[uiMode] ?? "voice.ttsOff");
  let style = "";
  if (s.tts !== "off") {
    style += ` · ${t("voice.summarySpeed", { speed: formatTtsSpeed(s.tts_speed) })}`;
    if (s.tts === "minimax") {
      style += ` · ${t("voice.summaryTone", { tone: t(`voice.tone.${s.tts_tone ?? TTS_DEFAULT_TONE}`) })}`;
      style += ` · ${t("voice.summaryPitch", { pitch: formatTtsPitch(s.tts_pitch) })}`;
    } else if (s.tts === "gemini") {
      style += ` · ${t("voice.summaryTone", { tone: t(`voice.tone.${s.tts_tone ?? TTS_DEFAULT_TONE}`) })}`;
    } else if (s.tts === "azure") {
      style += ` · ${t("voice.summaryPitch", { pitch: formatTtsPitch(s.tts_pitch) })}`;
    }
  }
  textEl.textContent = t("voice.summaryLine", {
    lang: langLabel,
    stt: sttLabel,
    sttKey: t(s.stt_key_set ? "voice.keySet" : "voice.keyUnset"),
    tts: ttsLabel,
    ttsKey: t(s.tts_key_set ? "voice.keySet" : "voice.keyUnset"),
    style,
  });
};
const renderVoiceFields = () => {
  const sttEl = $("voice-stt");
  const ttsEl = $("voice-tts");
  if (!sttEl || !ttsEl) return;
  const sttMode = sttEl.value;
  const mode = ttsEl.value;
  if ($("voice-stt-key-row")) $("voice-stt-key-row").hidden = sttMode === "muse";
  const sttKeyLabel = $("voice-stt-key-label");
  if (sttKeyLabel) {
    const k = sttMode === "local" ? "voice.sttKeyLabelLocal" : "voice.sttKeyLabel";
    sttKeyLabel.dataset.i18n = k;
    sttKeyLabel.textContent = t(k);
  }
  const sttKeyNote = $("voice-stt-key-note");
  if (sttKeyNote) {
    const k = sttMode === "local" ? "voice.sttKeyNoteLocal" : "voice.sttKeyNote";
    sttKeyNote.dataset.i18n = k;
    sttKeyNote.textContent = t(k);
  }
  if ($("voice-stt-gemini-fields")) $("voice-stt-gemini-fields").hidden = sttMode !== "gemini";
  if ($("voice-stt-local-fields")) $("voice-stt-local-fields").hidden = sttMode !== "local";
  if ($("voice-tts-key-row")) $("voice-tts-key-row").hidden = mode === "off";
  const switchWarn = $("voice-tts-switch-warn");
  if (switchWarn) {
    const hasKeyInput = Boolean($("voice-tts-key")?.value?.trim());
    switchWarn.hidden =
      !lastVoiceStatus || mode === "off" || mode === detectUiTtsMode(lastVoiceStatus) || hasKeyInput;
  }
  const keyNote = $("voice-tts-key-note");
  if (keyNote) {
    const keyNoteI18n =
      mode === "minimax"
        ? "voice.ttsKeyNoteMinimax"
        : mode === "gemini"
          ? "voice.ttsKeyNoteGemini"
          : mode === "edge_cf" || mode === "local_ai" || mode === "relay"
            ? "voice.ttsKeyNoteOptional"
            : "voice.ttsKeyNote";
    keyNote.dataset.i18n = keyNoteI18n;
    keyNote.textContent = t(keyNoteI18n);
  }
  if ($("voice-tts-minimax-fields")) $("voice-tts-minimax-fields").hidden = mode !== "minimax";
  if ($("voice-tts-edge-fields")) $("voice-tts-edge-fields").hidden = mode !== "edge_cf";
  if ($("voice-tts-gemini-fields")) $("voice-tts-gemini-fields").hidden = mode !== "gemini";
  if ($("voice-tts-azure-fields")) $("voice-tts-azure-fields").hidden = mode !== "azure";
  if ($("voice-tts-local-fields")) $("voice-tts-local-fields").hidden = mode !== "local_ai";
  if ($("voice-tts-relay-fields")) $("voice-tts-relay-fields").hidden = mode !== "relay";
  if ($("voice-tts-speed-row")) $("voice-tts-speed-row").hidden = mode === "off";
  if ($("voice-tts-tone-row")) $("voice-tts-tone-row").hidden = mode !== "minimax" && mode !== "gemini";
  if ($("voice-tts-pitch-row")) $("voice-tts-pitch-row").hidden = mode !== "minimax" && mode !== "azure";
  if ($("voice-tts-speed-out") && $("voice-tts-speed")) {
    $("voice-tts-speed-out").textContent = formatTtsSpeed(Number($("voice-tts-speed").value));
  }
  if ($("voice-tts-pitch-out") && $("voice-tts-pitch")) {
    $("voice-tts-pitch-out").textContent = formatTtsPitch(Number($("voice-tts-pitch").value));
  }
  if ($("voice-minimax-voice-custom-row") && $("voice-minimax-voice")) {
    $("voice-minimax-voice-custom-row").hidden = $("voice-minimax-voice").value !== "__custom__";
  }
  if ($("voice-gemini-model-custom-row") && $("voice-gemini-model")) {
    $("voice-gemini-model-custom-row").hidden = $("voice-gemini-model").value !== "__custom__";
  }
  if ($("voice-gemini-voice-custom-row") && $("voice-gemini-voice")) {
    $("voice-gemini-voice-custom-row").hidden = $("voice-gemini-voice").value !== "__custom__";
  }
  if ($("voice-azure-region-custom-row") && $("voice-azure-region")) {
    $("voice-azure-region-custom-row").hidden = $("voice-azure-region").value !== "__custom__";
  }
  if ($("voice-tts-azure-custom-row") && $("voice-tts-azure-preset")) {
    $("voice-tts-azure-custom-row").hidden = $("voice-tts-azure-preset").value !== "__custom__";
  }
  if ($("voice-stt-key") && $("voice-stt-key-clear")) {
    $("voice-stt-key").disabled = $("voice-stt-key-clear").checked;
  }
  if ($("voice-tts-key") && $("voice-tts-key-clear")) {
    $("voice-tts-key").disabled = $("voice-tts-key-clear").checked;
  }
  for (const [btnId, inputId] of [["voice-stt-key-toggle", "voice-stt-key"], ["voice-tts-key-toggle", "voice-tts-key"]]) {
    const btn = $(btnId);
    const input = $(inputId);
    if (btn && input) {
      btn.dataset.i18n = input.type === "password" ? "voice.showKey" : "voice.hideKey";
      btn.textContent = t(btn.dataset.i18n);
    }
  }
  renderVoiceSummary();
};
const applyVoiceStatusToForm = (status) => {
  lastVoiceStatus = status;
  if ($("voice-ui-lang")) $("voice-ui-lang").value = status.ui_lang;
  if ($("voice-stt")) $("voice-stt").value = status.stt;
  if (status.stt === "local") {
    if ($("voice-stt-url")) $("voice-stt-url").value = status.stt_url || "";
    if ($("voice-stt-local-model")) $("voice-stt-local-model").value = status.stt_model || LOCAL_STT_DEFAULT_MODEL;
  } else if (status.stt_model) {
    ensureSelectOption($("voice-stt-model"), status.stt_model);
  }
  if ($("voice-hint")) $("voice-hint").checked = Boolean(status.hint);
  const uiMode = detectUiTtsMode(status);
  if ($("voice-tts")) $("voice-tts").value = uiMode;
  if (status.tts === "minimax") {
    ensureSelectOption($("voice-minimax-model"), status.tts_model || MINIMAX_DEFAULT_MODEL);
    const normVoice = status.tts_voice === "Cantonese_ProfessionalHost（F）" || status.tts_voice === "Cantonese_ProfessionalHost (F)"
      ? "Cantonese_ProfessionalHost（F)"
      : status.tts_voice === "Cantonese_ProfessionalHost（M）" || status.tts_voice === "Cantonese_ProfessionalHost (M)"
        ? "Cantonese_ProfessionalHost（M)"
        : status.tts_voice;
    setPresetOrCustom($("voice-minimax-voice"), $("voice-minimax-voice-custom"), normVoice, MINIMAX_VOICES, MINIMAX_VOICES[0]);
  } else if (uiMode === "edge_cf") {
    ensureSelectOption($("voice-edge-voice"), status.tts_voice || EDGE_DEFAULT_VOICE);
    if ($("voice-edge-url")) $("voice-edge-url").value = status.tts_url || EDGE_DEFAULT_URL;
  } else if (status.tts === "gemini") {
    setPresetOrCustom($("voice-gemini-model"), $("voice-gemini-model-custom"), status.tts_model, GEMINI_TTS_MODELS, GEMINI_TTS_DEFAULT_MODEL);
    setPresetOrCustom($("voice-gemini-voice"), $("voice-gemini-voice-custom"), status.tts_voice, GEMINI_TTS_VOICES, GEMINI_TTS_DEFAULT_VOICE);
  } else if (status.tts === "azure") {
    setPresetOrCustom($("voice-azure-region"), $("voice-azure-region-custom"), status.tts_region, AZURE_REGIONS, AZURE_DEFAULT_REGION);
    setPresetOrCustom(
      $("voice-tts-azure-preset"),
      $("voice-tts-azure-custom"),
      status.tts_voice,
      AZURE_VOICES.map((v) => v.id),
      AZURE_VOICES[0].id,
    );
  } else if (uiMode === "local_ai") {
    if ($("voice-local-tts-url")) $("voice-local-tts-url").value = status.tts_url || "";
    if ($("voice-local-tts-model")) $("voice-local-tts-model").value = status.tts_model || RELAY_DEFAULT_MODEL;
    if ($("voice-local-tts-voice")) $("voice-local-tts-voice").value = status.tts_voice || "";
  } else if (uiMode === "relay") {
    if ($("voice-tts-url")) $("voice-tts-url").value = status.tts_url || "";
    if ($("voice-tts-relay-model")) $("voice-tts-relay-model").value = status.tts_model || RELAY_DEFAULT_MODEL;
    if ($("voice-tts-relay-voice")) $("voice-tts-relay-voice").value = status.tts_voice || "";
  }
  if ($("voice-tts-speed")) $("voice-tts-speed").value = String(status.tts_speed ?? TTS_SPEED_DEFAULT);
  if ($("voice-tts-pitch")) $("voice-tts-pitch").value = String(status.tts_pitch ?? TTS_PITCH_DEFAULT);
  if ($("voice-tts-tone")) $("voice-tts-tone").value = status.tts_tone ?? TTS_DEFAULT_TONE;
  renderVoiceFields();
};
const readVoiceForm = () => {
  const stt = $("voice-stt")?.value ?? "muse";
  const tts = $("voice-tts")?.value ?? "edge_cf";
  const form = {
    uiLang: $("voice-ui-lang")?.value ?? "zh_hk",
    stt,
    sttKey: $("voice-stt-key")?.value ?? "",
    clearSttKey: Boolean($("voice-stt-key-clear")?.checked),
    sttModel:
      stt === "local"
        ? ($("voice-stt-local-model")?.value?.trim() || LOCAL_STT_DEFAULT_MODEL)
        : ($("voice-stt-model")?.value ?? "gemini-2.5-flash-lite"),
    sttUrl: stt === "local" ? ($("voice-stt-url")?.value ?? "") : "",
    tts,
    hint: Boolean($("voice-hint")?.checked),
  };
  if (tts === "off") return form;
  form.ttsKey = $("voice-tts-key")?.value ?? "";
  form.clearTtsKey = Boolean($("voice-tts-key-clear")?.checked);
  form.ttsSpeed = Number($("voice-tts-speed")?.value ?? TTS_SPEED_DEFAULT);
  if (tts === "minimax") {
    form.ttsModel = $("voice-minimax-model")?.value?.trim() || MINIMAX_DEFAULT_MODEL;
    form.ttsVoice = readPresetOrCustom($("voice-minimax-voice"), $("voice-minimax-voice-custom"), MINIMAX_VOICES[0]);
    form.ttsTone = $("voice-tts-tone")?.value ?? TTS_DEFAULT_TONE;
    form.ttsPitch = Number($("voice-tts-pitch")?.value ?? TTS_PITCH_DEFAULT);
  } else if (tts === "edge_cf") {
    form.ttsVoice = $("voice-edge-voice")?.value ?? EDGE_DEFAULT_VOICE;
    form.ttsUrl = $("voice-edge-url")?.value ?? "";
  } else if (tts === "gemini") {
    form.ttsModel = readPresetOrCustom($("voice-gemini-model"), $("voice-gemini-model-custom"), GEMINI_TTS_DEFAULT_MODEL);
    form.ttsVoice = readPresetOrCustom($("voice-gemini-voice"), $("voice-gemini-voice-custom"), GEMINI_TTS_DEFAULT_VOICE);
    form.ttsTone = $("voice-tts-tone")?.value ?? TTS_DEFAULT_TONE;
  } else if (tts === "azure") {
    form.ttsRegion = readPresetOrCustom($("voice-azure-region"), $("voice-azure-region-custom"), AZURE_DEFAULT_REGION);
    form.ttsVoice = readPresetOrCustom($("voice-tts-azure-preset"), $("voice-tts-azure-custom"), AZURE_VOICES[0].id);
    form.ttsPitch = Number($("voice-tts-pitch")?.value ?? TTS_PITCH_DEFAULT);
  } else if (tts === "local_ai") {
    form.ttsModel = $("voice-local-tts-model")?.value?.trim() || RELAY_DEFAULT_MODEL;
    form.ttsVoice = $("voice-local-tts-voice")?.value ?? "";
    form.ttsUrl = $("voice-local-tts-url")?.value ?? "";
  } else if (tts === "relay") {
    form.ttsModel = $("voice-tts-relay-model")?.value?.trim() || RELAY_DEFAULT_MODEL;
    form.ttsVoice = $("voice-tts-relay-voice")?.value ?? "";
    form.ttsUrl = $("voice-tts-url")?.value ?? "";
  }
  return form;
};
const runVoiceTask = async (fn, startMsg) => {
  const portBlocked = () =>
    Boolean(settings || settingsClosing || tokenSending || versionReading || avatarRunning || portHolds.size > 0 || installRun);
  if (voiceRunning || portBlocked()) return;
  const statusEl = $("voice-status");
  voiceRunning = true;
  renderSettings();
  let port = null;
  let session = null;
  let closeError = null;
  try {
    port = await askForPort(statusEl);
    if (!port || portBlocked()) return;
    showStatus(statusEl, message(startMsg));
    session = new VoiceConfigSession(port, { onLog: (line) => log.add("voice", line) });
    activeVoiceSession = session;
    await session.connect();
    await fn(session, statusEl);
  } catch (e) {
    log.add("voice", `error: ${e?.message ?? e}`);
    showStatus(statusEl, e instanceof LocalizedError ? e : message("settings.talkFailed"), "error");
  } finally {
    if (session) {
      try {
        await session.close();
      } catch (e) {
        closeError = e;
        log.add("voice", `close failed: ${e?.message ?? e}`);
        const done = session.writing.then(() => session.reading ?? undefined).catch(() => {});
        if (port) quarantine(port, done);
      }
      if (activeVoiceSession === session) activeVoiceSession = null;
    }
    voiceRunning = false;
    renderSettings();
    if (closeError) {
      showStatus(statusEl, closeError instanceof LocalizedError ? closeError : message("port.stuck"), "error");
    }
  }
};
for (const id of [
  "voice-stt", "voice-tts", "voice-minimax-voice",
  "voice-gemini-model", "voice-gemini-voice",
  "voice-azure-region", "voice-tts-azure-preset",
  "voice-stt-key-clear", "voice-tts-key-clear", "voice-tts-tone",
]) {
  $(id)?.addEventListener("change", renderVoiceFields);
}
for (const btn of document.querySelectorAll("[data-local-stt-preset]")) {
  btn.addEventListener("click", () => {
    const preset = LOCAL_STT_PRESETS[btn.dataset.localSttPreset];
    if (!preset) return;
    if ($("voice-stt-url")) $("voice-stt-url").value = preset.url;
    if ($("voice-stt-local-model")) $("voice-stt-local-model").value = preset.model;
  });
}
for (const btn of document.querySelectorAll("[data-local-tts-preset]")) {
  btn.addEventListener("click", () => {
    const preset = LOCAL_TTS_PRESETS[btn.dataset.localTtsPreset];
    if (!preset) return;
    if ($("voice-local-tts-url")) $("voice-local-tts-url").value = preset.url;
    if ($("voice-local-tts-model")) $("voice-local-tts-model").value = preset.model;
    if ($("voice-local-tts-voice")) $("voice-local-tts-voice").value = preset.voice;
  });
}
for (const id of ["voice-tts-speed", "voice-tts-pitch", "voice-tts-key"]) {
  $(id)?.addEventListener("input", renderVoiceFields);
}
for (const [btnId, inputId] of [["voice-stt-key-toggle", "voice-stt-key"], ["voice-tts-key-toggle", "voice-tts-key"]]) {
  $(btnId)?.addEventListener("click", () => {
    const input = $(inputId);
    if (!input) return;
    input.type = input.type === "password" ? "text" : "password";
    renderVoiceFields();
  });
}
$("voice-read")?.addEventListener("click", () =>
  runVoiceTask(async (session, statusEl) => {
    const status = await session.queryStatus();
    applyVoiceStatusToForm(status);
    showStatus(statusEl, message("voice.readOk"), "ok");
  }, "voice.reading"),
);
$("voice-form")?.addEventListener("submit", async (e) => {
  e.preventDefault();
  const statusEl = $("voice-status");
  const form = readVoiceForm();
  try {
    buildVoiceCommands(form);
  } catch (err) {
    showStatus(statusEl, err instanceof LocalizedError ? err : message("voice.error.badValue"), "error");
    return;
  }
  await runVoiceTask(async (session, el) => {
    const updated = await session.applyForm(form);
    for (const id of ["voice-stt-key", "voice-tts-key"]) {
      const input = $(id);
      if (!input) continue;
      input.value = "";
      input.type = "password";
    }
    if ($("voice-stt-key-clear")) $("voice-stt-key-clear").checked = false;
    if ($("voice-tts-key-clear")) $("voice-tts-key-clear").checked = false;
    applyVoiceStatusToForm(updated);
    if (isTtsKeyMissing(updated)) {
      showStatus(el, message("voice.writeNoTtsKey"), "warn");
    } else {
      showStatus(el, message("voice.writeOk"), "ok");
    }
  }, "voice.writing");
});
$("voice-test")?.addEventListener("click", () =>
  runVoiceTask(async (session, statusEl) => {
    const result = await session.testVoice();
    if (result && result.ok === false) {
      showStatus(statusEl, message("voice.testFail", { detail: result.detail }), "error");
    } else {
      showStatus(statusEl, message("voice.testOk"), "ok");
    }
  }, "voice.testing"),
);
$("clear-all-keys")?.addEventListener("click", () => {
  memory.clear();
  tokenInput.value = "";
  for (const id of ["voice-stt-key", "voice-tts-key"]) {
    const input = $(id);
    if (!input) continue;
    input.value = "";
    input.type = "password";
  }
  for (const id of ["voice-stt-key-clear", "voice-tts-key-clear"]) {
    if ($(id)) $(id).checked = false;
  }
  showStatus($("token-check"), "");
  showToken();
  renderVoiceFields();
  log.add("token", "cleared all entered keys (SDK token, Gemini key, TTS key)");
  if ($("clear-all-status")) showStatus($("clear-all-status"), message("token.clearAllDone"), "ok");
});
redraws.push(renderVoiceFields);
renderVoiceFields();

// ---- Step 5: Muse Avatar Studio (Pet Wardrobe / DIY AI Studio / .mspix Import) ----
let avatarMode = "pet";
let avatarDiySubMode = "multi";
let avatarAction = "idle";
let avatarPackFormat = "";
let avatarPackFilename = "muse-avatar.mspix";
let avatarPreviewActions = null;
let avatarPreviewWidth = 48;
let avatarPreviewHeight = 48;
let avatarFrameIdx = 0;
let avatarAnimTimer = null;
let avatarSingleSource = null;
let avatarSlots = Object.fromEntries(SHEET_ACTIONS.map((a) => [a, null]));
let avatarSheetMaxSide = 0;
let avatarPendingSlotAction = "idle";
let avatarImportedMspix = null;
let avatarAiStatusMsg = null;

const stopAvatarAnimation = () => {
  if (avatarAnimTimer !== null) {
    clearTimeout(avatarAnimTimer);
    avatarAnimTimer = null;
  }
};
const drawRgbaToCanvas = (canvas, rgba, width, height) => {
  const ctx = canvas?.getContext ? canvas.getContext("2d") : null;
  if (!canvas || !ctx || typeof ctx.clearRect !== "function" || typeof ctx.drawImage !== "function") return;
  ctx.clearRect(0, 0, canvas.width, canvas.height);
  if (!rgba) return;
  const off = document.createElement("canvas");
  if (!off?.getContext) return;
  off.width = width;
  off.height = height;
  const offCtx = off.getContext("2d");
  if (!offCtx || typeof offCtx.createImageData !== "function" || typeof offCtx.putImageData !== "function") return;
  const imgData = offCtx.createImageData(width, height);
  imgData.data.set(rgba);
  offCtx.putImageData(imgData, 0, 0);
  ctx.imageSmoothingEnabled = false;
  ctx.drawImage(off, 0, 0, canvas.width, canvas.height);
};
const drawRgbaToPreview = (rgba, width, height) => {
  drawRgbaToCanvas($("avatar-preview"), rgba, width, height);
};
const quantizedToRgba = (palette, indices, alpha, width, height) => {
  const out = new Uint8ClampedArray(width * height * 4);
  for (let i = 0; i < width * height; i++) {
    const a = alpha[i];
    if (a === 0) continue;
    const c = palette[indices[i]];
    const r = (c >> 11) & 31;
    const g = (c >> 5) & 63;
    const b = c & 31;
    const o = i * 4;
    out[o] = (r << 3) | (r >> 2);
    out[o + 1] = (g << 2) | (g >> 4);
    out[o + 2] = (b << 3) | (b >> 2);
    out[o + 3] = a;
  }
  return out;
};
const resolvePreviewActionFrames = (actions, wanted) => {
  if (!actions?.length) return [];
  const byName = (name) => actions.find((a) => a.name === name);
  let hit = byName(wanted);
  if (!hit && wanted === "happy") hit = byName("tap");
  if (!hit && wanted === "tap") hit = byName("happy");
  if (!hit) hit = byName("idle") ?? actions[0];
  return hit?.frames ?? [];
};
const scheduleNextAvatarFrame = () => {
  stopAvatarAnimation();
  const canvas = $("avatar-preview");
  if (!canvas?.getContext) return;
  if (!avatarPreviewActions?.length) {
    drawRgbaToPreview(null, 1, 1);
    return;
  }
  const frames = resolvePreviewActionFrames(avatarPreviewActions, avatarAction);
  if (!frames.length) {
    drawRgbaToPreview(null, 1, 1);
    return;
  }
  const frame = frames[avatarFrameIdx % frames.length];
  drawRgbaToPreview(frame.rgba, avatarPreviewWidth, avatarPreviewHeight);
  if (frames.length > 1) {
    avatarAnimTimer = setTimeout(() => {
      avatarFrameIdx = (avatarFrameIdx + 1) % frames.length;
      scheduleNextAvatarFrame();
    }, frame.durationMs);
  }
};
const renderAvatarPackInfo = () => {
  const info = $("avatar-pack-info");
  if (!info) return;
  if (!avatarPack) {
    info.dataset.i18n = "avatar.packNone";
    info.textContent = t("avatar.packNone");
    return;
  }
  delete info.dataset.i18n;
  info.textContent = t("avatar.packInfo", {
    format: avatarPackFormat,
    kb: (avatarPack.byteLength / 1024).toFixed(1),
  });
};
const renderActionSlots = () => {
  const grid = $("avatar-action-slots");
  if (!grid || typeof grid.replaceChildren !== "function") return;
  const cards = [];
  for (const action of SHEET_ACTIONS) {
    const card = document.createElement("div");
    card.className = `avatar-slot-card${avatarAction === action && avatarMode === "upload" && avatarDiySubMode === "multi" ? " active" : ""}`;
    card.setAttribute("role", "button");
    card.setAttribute("tabindex", "0");

    const thumb = document.createElement("canvas");
    thumb.width = 56;
    thumb.height = 56;
    thumb.className = "avatar-slot-thumb";

    const filled = Boolean(avatarSlots[action]);
    const previewEntry = filled ? avatarPreviewActions?.find((a) => a.name === action) : null;
    if (previewEntry?.frames?.[0]) {
      drawRgbaToCanvas(thumb, previewEntry.frames[0].rgba, avatarPreviewWidth, avatarPreviewHeight);
    } else if (filled) {
      drawRgbaToCanvas(thumb, avatarSlots[action].rgba, avatarSlots[action].width, avatarSlots[action].height);
    }

    const nameEl = document.createElement("span");
    nameEl.className = "avatar-slot-name";
    nameEl.textContent = t(`avatar.action.${action}`);

    const metaEl = document.createElement("span");
    metaEl.className = "avatar-slot-meta";
    metaEl.textContent = filled
      ? t("avatar.slotFilled")
      : action === "idle"
        ? t("avatar.slotEmptyIdle")
        : t("avatar.slotFallback");

    card.append(thumb, nameEl, metaEl);

    if (filled) {
      const clearBtn = document.createElement("button");
      clearBtn.type = "button";
      clearBtn.className = "avatar-slot-clear";
      clearBtn.textContent = t("avatar.slotClear");
      clearBtn.addEventListener("click", (e) => {
        e.stopPropagation();
        if (avatarRunning) return;
        avatarSlots[action] = null;
        if (!SHEET_ACTIONS.some((a) => avatarSlots[a])) avatarSheetMaxSide = 0;
        rebuildMultiAvatar();
      });
      card.append(clearBtn);
    }

    const openPicker = () => {
      if (avatarRunning) return;
      avatarPendingSlotAction = action;
      const input = $("avatar-slot-file");
      if (input) {
        input.value = "";
        input.click?.();
      }
    };
    card.addEventListener("click", openPicker);
    card.addEventListener("keydown", (e) => {
      if (e.key === "Enter" || e.key === " ") {
        e.preventDefault();
        openPicker();
      }
    });
    for (const type of ["dragenter", "dragover"]) {
      card.addEventListener(type, (e) => {
        e.preventDefault();
        card.classList?.add("dragover");
      });
    }
    for (const type of ["dragleave", "drop"]) {
      card.addEventListener(type, (e) => {
        e.preventDefault();
        card.classList?.remove("dragover");
      });
    }
    card.addEventListener("drop", (e) => {
      const file = e.dataTransfer?.files?.[0];
      if (file) void loadSingleSlotFile(action, file);
    });

    cards.push(card);
  }
  grid.replaceChildren(...cards);
};
const renderAvatarDynamicStrings = () => {
  const subj = $("avatar-ai-subject");
  if (subj) subj.setAttribute("placeholder", t("avatar.aiSubjectPlaceholder"));
  const hint = $("avatar-drop-hint");
  if (hint) {
    const key = avatarDiySubMode === "multi" ? "avatar.dropHintMulti" : "avatar.dropHint";
    hint.dataset.i18n = key;
    hint.textContent = t(key);
  }
  const mspixSummary = $("avatar-mspix-summary");
  if (mspixSummary && avatarImportedMspix) {
    const { filename, decoded } = avatarImportedMspix;
    mspixSummary.textContent = t("avatar.mspixLoaded", {
      file: filename,
      format: decoded.format,
      width: decoded.width,
      height: decoded.height,
      actions: decoded.actions.length,
      kb: (decoded.byteLength / 1024).toFixed(1),
    });
  }
  const aiStatus = $("avatar-ai-status");
  if (aiStatus) {
    aiStatus.textContent = avatarAiStatusMsg ? t(avatarAiStatusMsg) : "";
  }
  renderAvatarPackInfo();
  renderActionSlots();
};
const renderAvatarUi = () => {
  const isPet = avatarMode === "pet";
  const isMulti = avatarDiySubMode === "multi";
  const hasImported = Boolean(!isPet && avatarImportedMspix);
  const tabPet = $("avatar-tab-pet");
  const tabUpload = $("avatar-tab-upload");
  if (tabPet) {
    tabPet.setAttribute("aria-selected", String(isPet));
    tabPet.classList?.toggle("secondary", !isPet);
  }
  if (tabUpload) {
    tabUpload.setAttribute("aria-selected", String(!isPet));
    tabUpload.classList?.toggle("secondary", isPet);
  }
  if ($("avatar-pet-panel")) $("avatar-pet-panel").hidden = !isPet;
  if ($("avatar-upload-panel")) $("avatar-upload-panel").hidden = isPet;

  const btnMulti = $("avatar-diy-multi");
  const btnSingle = $("avatar-diy-single");
  if (btnMulti) {
    btnMulti.setAttribute("aria-pressed", String(!hasImported && isMulti));
    btnMulti.classList?.toggle("secondary", hasImported || !isMulti);
  }
  if (btnSingle) {
    btnSingle.setAttribute("aria-pressed", String(!hasImported && !isMulti));
    btnSingle.classList?.toggle("secondary", hasImported || isMulti);
  }
  if ($("avatar-mspix-banner")) $("avatar-mspix-banner").hidden = !hasImported;
  if ($("avatar-diy-workspace")) $("avatar-diy-workspace").hidden = hasImported;
  if ($("avatar-ai-box")) $("avatar-ai-box").hidden = !isMulti;
  if ($("avatar-slots-wrap")) $("avatar-slots-wrap").hidden = !isMulti;
  if ($("avatar-multi-profile-wrap")) $("avatar-multi-profile-wrap").hidden = !isMulti;
  if ($("avatar-single-profile-wrap")) $("avatar-single-profile-wrap").hidden = isMulti;
  if ($("avatar-fit-wrap")) $("avatar-fit-wrap").hidden = isMulti;

  const showActionsBar = avatarPackFormat === "MSPIX02";
  if ($("avatar-preview-actions")) $("avatar-preview-actions").hidden = !showActionsBar;
  if ($("avatar-upload-preview-note")) $("avatar-upload-preview-note").hidden = avatarPackFormat !== "MSPIX01";
  for (const btn of document.querySelectorAll("[data-avatar-action]")) {
    btn.setAttribute("aria-pressed", String(btn.dataset.avatarAction === avatarAction));
  }
  renderAvatarDynamicStrings();
  renderSettings();
};
const rebuildPetAvatar = () => {
  const statusEl = $("avatar-status");
  try {
    const pet = $("avatar-pet")?.value || "panda";
    const hat = $("avatar-hat")?.value || "none";
    const wear = $("avatar-wear")?.value || "none";
    const palette = $("avatar-palette")?.value || "classic";
    const { pack, actions } = compilePetPack({ pet, hat, wear, palette });
    avatarPack = pack;
    avatarPackFormat = "MSPIX02";
    avatarPackFilename = `muse-pet-${pet}-${palette}.mspix`;
    avatarPreviewActions = actions;
    avatarPreviewWidth = 48;
    avatarPreviewHeight = 48;
    avatarFrameIdx = 0;
    if (avatarMode === "pet") scheduleNextAvatarFrame();
    if (statusEl?.className === "status error") showStatus(statusEl, "");
  } catch (e) {
    avatarPack = null;
    avatarPackFormat = "";
    avatarPreviewActions = null;
    if (statusEl) showStatus(statusEl, message("avatar.error.pack", { detail: e?.message ?? String(e) }), "error");
  }
  renderAvatarUi();
};
const rebuildSingleAvatar = () => {
  const statusEl = $("avatar-status");
  if (!avatarSingleSource) {
    avatarPack = null;
    avatarPackFormat = "";
    avatarPreviewActions = null;
    stopAvatarAnimation();
    drawRgbaToPreview(null, 1, 1);
    if (avatarMode === "upload" && statusEl) showStatus(statusEl, message("avatar.uploadEmpty"));
    renderAvatarUi();
    return;
  }
  try {
    const edge = Number($("avatar-profile")?.value || 96);
    const maxColors = Number($("avatar-colors")?.value || 48);
    const fit = $("avatar-fit")?.value || "contain";
    const removeWhite = Boolean($("avatar-remove-white")?.checked);
    const removeEnclosedHoles = Boolean($("avatar-remove-holes")?.checked);
    const dither = Boolean($("avatar-dither")?.checked);

    const prepared = prepareFrameRgba({
      rgba: avatarSingleSource.rgba,
      width: avatarSingleSource.width,
      height: avatarSingleSource.height,
      targetEdge: edge,
      fit,
      padRatio: 0,
      removeWhite,
      removeEnclosedHoles,
    });
    const pack = encodeMspix01({
      width: edge,
      height: edge,
      rgba: prepared,
      maxColors,
      dither,
      removeWhite: false,
    });
    const quantized = quantizeFrame(prepared, edge, edge, { maxColors, dither });
    const previewRgba = quantizedToRgba(quantized.palette, quantized.indices, quantized.alpha, edge, edge);
    avatarPack = pack;
    avatarPackFormat = "MSPIX01";
    avatarPackFilename = `muse-diy-${edge}.mspix`;
    avatarPreviewActions = [{ name: "idle", frames: [{ durationMs: 1000, rgba: previewRgba }] }];
    avatarPreviewWidth = edge;
    avatarPreviewHeight = edge;
    avatarFrameIdx = 0;
    if (avatarMode === "upload") scheduleNextAvatarFrame();
    if (statusEl) showStatus(statusEl, "");
  } catch (e) {
    avatarPack = null;
    avatarPackFormat = "";
    avatarPreviewActions = null;
    stopAvatarAnimation();
    drawRgbaToPreview(null, 1, 1);
    if (statusEl) showStatus(statusEl, message("avatar.error.pack", { detail: e?.message ?? String(e) }), "error");
  }
  renderAvatarUi();
};
const rebuildMultiAvatar = (okMsgKey = null) => {
  const statusEl = $("avatar-status");
  const hasAny = SHEET_ACTIONS.some((a) => avatarSlots[a]);
  if (!hasAny) {
    avatarPack = null;
    avatarPackFormat = "";
    avatarPreviewActions = null;
    stopAvatarAnimation();
    drawRgbaToPreview(null, 1, 1);
    if (avatarMode === "upload" && statusEl) showStatus(statusEl, message("avatar.multiEmpty"));
    renderAvatarUi();
    return;
  }
  if (!avatarSlots.idle) {
    avatarPack = null;
    avatarPackFormat = "";
    avatarPreviewActions = null;
    stopAvatarAnimation();
    drawRgbaToPreview(null, 1, 1);
    if (avatarMode === "upload" && statusEl) showStatus(statusEl, message("avatar.needIdle"), "error");
    renderAvatarUi();
    return;
  }
  try {
    const edge = Number($("avatar-multi-profile")?.value || 64);
    const maxColors = Number($("avatar-colors")?.value || 48);
    const removeWhite = Boolean($("avatar-remove-white")?.checked);
    const removeEnclosedHoles = Boolean($("avatar-remove-holes")?.checked);
    const dither = Boolean($("avatar-dither")?.checked);

    const { pack, decoded } = compileActionSlots({
      slots: avatarSlots,
      edge,
      maxColors,
      dither,
      removeWhite,
      removeEnclosedHoles,
      uniformMaxSide: avatarSheetMaxSide,
    });
    avatarPack = pack;
    avatarPackFormat = "MSPIX02";
    avatarPackFilename = `muse-diy-6actions-${edge}.mspix`;
    avatarPreviewActions = decoded.actions;
    avatarPreviewWidth = decoded.width;
    avatarPreviewHeight = decoded.height;
    avatarFrameIdx = 0;
    if (avatarMode === "upload") scheduleNextAvatarFrame();
    if (statusEl) {
      if (okMsgKey) showStatus(statusEl, message(okMsgKey), "ok");
      else showStatus(statusEl, "");
    }
  } catch (e) {
    avatarPack = null;
    avatarPackFormat = "";
    avatarPreviewActions = null;
    stopAvatarAnimation();
    drawRgbaToPreview(null, 1, 1);
    if (statusEl) showStatus(statusEl, message("avatar.error.pack", { detail: e?.message ?? String(e) }), "error");
  }
  renderAvatarUi();
};
const rebuildActiveDiyAvatar = () => {
  if (avatarImportedMspix) {
    const { pack, decoded, filename } = avatarImportedMspix;
    avatarPack = pack;
    avatarPackFormat = decoded.format;
    avatarPackFilename = filename;
    avatarPreviewActions = decoded.actions;
    avatarPreviewWidth = decoded.width;
    avatarPreviewHeight = decoded.height;
    avatarFrameIdx = 0;
    scheduleNextAvatarFrame();
    renderAvatarUi();
    return;
  }
  if (avatarDiySubMode === "multi") rebuildMultiAvatar();
  else rebuildSingleAvatar();
};
const decodeImageFileToRgba = async (file) => {
  let source;
  let width;
  let height;
  if (typeof createImageBitmap === "function") {
    const bitmap = await createImageBitmap(file);
    source = bitmap;
    width = bitmap.width;
    height = bitmap.height;
  } else {
    const objectUrl = URL.createObjectURL(file);
    try {
      const img = new Image();
      await new Promise((resolve, reject) => {
        img.onload = resolve;
        img.onerror = reject;
        img.src = objectUrl;
      });
      source = img;
      width = img.naturalWidth || img.width;
      height = img.naturalHeight || img.height;
    } finally {
      URL.revokeObjectURL(objectUrl);
    }
  }
  try {
    const maxEdge = 2048;
    const scale = Math.max(width, height) > maxEdge ? maxEdge / Math.max(width, height) : 1;
    const w = Math.max(1, Math.round(width * scale));
    const h = Math.max(1, Math.round(height * scale));
    const canvas = document.createElement("canvas");
    canvas.width = w;
    canvas.height = h;
    const ctx = canvas.getContext("2d");
    ctx.clearRect(0, 0, w, h);
    ctx.drawImage(source, 0, 0, w, h);
    const rgba = new Uint8ClampedArray(ctx.getImageData(0, 0, w, h).data);
    return { rgba, width: w, height: h };
  } finally {
    source?.close?.();
  }
};
const loadMspixFile = async (file) => {
  const statusEl = $("avatar-status");
  try {
    const bytes = new Uint8Array(await file.arrayBuffer());
    const decoded = decodeMspix(bytes);
    avatarImportedMspix = {
      pack: bytes,
      decoded,
      filename: file.name || "imported.mspix",
    };
    avatarMode = "upload";
    avatarAction = "idle";
    rebuildActiveDiyAvatar();
    if (statusEl) showStatus(statusEl, "");
  } catch (e) {
    if (statusEl) showStatus(statusEl, message("avatar.error.mspix", { detail: e?.message ?? String(e) }), "error");
  }
};
const loadSingleSlotFile = async (action, file) => {
  const statusEl = $("avatar-status");
  if (!file) return;
  try {
    const decoded = await decodeImageFileToRgba(file);
    avatarImportedMspix = null;
    avatarMode = "upload";
    avatarDiySubMode = "multi";
    avatarSlots[action] = decoded;
    avatarSheetMaxSide = 0;
    avatarAction = action;
    rebuildMultiAvatar();
  } catch {
    if (statusEl) showStatus(statusEl, message("avatar.error.image"), "error");
  }
};
const loadAvatarFile = async (file) => {
  const statusEl = $("avatar-status");
  if (!file) return;
  try {
    if (file.name?.toLowerCase().endsWith(".mspix")) {
      await loadMspixFile(file);
      return;
    }
    if (typeof file.slice === "function") {
      const head = new Uint8Array(await file.slice(0, 8).arrayBuffer());
      if (isMspixBytes(head)) {
        await loadMspixFile(file);
        return;
      }
    }
    const decoded = await decodeImageFileToRgba(file);
    avatarImportedMspix = null;
    if (avatarDiySubMode === "multi") {
      try {
        const sliced = sliceSpriteSheet3x2(decoded.rgba, decoded.width, decoded.height);
        for (const cell of sliced.cells) {
          avatarSlots[cell.action] = { rgba: cell.rgba, width: cell.width, height: cell.height };
        }
        avatarSheetMaxSide = sliced.maxSide;
        avatarAction = "idle";
        rebuildMultiAvatar("avatar.sheetSliced");
      } catch {
        if (statusEl) showStatus(statusEl, message("avatar.error.sheet"), "error");
      }
    } else {
      avatarSingleSource = decoded;
      rebuildSingleAvatar();
    }
  } catch {
    if (statusEl) showStatus(statusEl, message("avatar.error.image"), "error");
  }
};
const switchAvatarMode = (nextMode) => {
  avatarMode = nextMode;
  if (avatarMode === "pet") {
    rebuildPetAvatar();
  } else {
    rebuildActiveDiyAvatar();
  }
};
const switchAvatarDiySubMode = (nextSub) => {
  avatarImportedMspix = null;
  avatarDiySubMode = nextSub;
  rebuildActiveDiyAvatar();
};
const copyAiPrompt = async (text) => {
  if (navigator.clipboard?.writeText) {
    try {
      await navigator.clipboard.writeText(text);
      return true;
    } catch {}
  }
  const ta = $("avatar-ai-prompt");
  ta?.focus?.();
  ta?.select?.();
  return false;
};
const runAvatarTask = async (fn, startMsg) => {
  const portBlocked = () =>
    Boolean(settings || settingsClosing || tokenSending || versionReading || voiceRunning || transitRunning || portHolds.size > 0 || installRun);
  if (avatarRunning || portBlocked()) return;
  const statusEl = $("avatar-status");
  avatarRunning = true;
  renderSettings();
  let port = null;
  let session = null;
  let closeError = null;
  try {
    port = await askForPort(statusEl);
    if (!port || portBlocked()) return;
    showStatus(statusEl, message(startMsg));
    session = new AvatarUploadSession(port, { onLog: (line) => log.add("avatar", line) });
    activeAvatarSession = session;
    await session.connect();
    await fn(session, statusEl);
  } catch (e) {
    log.add("avatar", `error: ${e?.message ?? e}`);
    showStatus(statusEl, e instanceof LocalizedError ? e : message("settings.talkFailed"), "error");
  } finally {
    if (session) {
      try {
        await session.close();
      } catch (e) {
        closeError = e;
        log.add("avatar", `close failed: ${e?.message ?? e}`);
        const done = session.writing.then(() => session.reading ?? undefined).catch(() => {});
        if (port) quarantine(port, done);
      }
      if (activeAvatarSession === session) activeAvatarSession = null;
    }
    if ($("avatar-progress")) {
      $("avatar-progress").hidden = true;
      $("avatar-progress").value = 0;
    }
    avatarRunning = false;
    renderSettings();
    if (closeError) {
      showStatus(statusEl, closeError instanceof LocalizedError ? closeError : message("port.stuck"), "error");
    }
  }
};

$("avatar-tab-pet")?.addEventListener("click", () => switchAvatarMode("pet"));
$("avatar-tab-upload")?.addEventListener("click", () => switchAvatarMode("upload"));
$("avatar-diy-multi")?.addEventListener("click", () => switchAvatarDiySubMode("multi"));
$("avatar-diy-single")?.addEventListener("click", () => switchAvatarDiySubMode("single"));
$("avatar-import-btn")?.addEventListener("click", () => {
  const input = $("avatar-mspix-file");
  if (input) {
    input.value = "";
    input.click?.();
  }
});
$("avatar-mspix-file")?.addEventListener("change", (e) => {
  const file = e.target?.files?.[0];
  if (file) void loadMspixFile(file);
});
$("avatar-mspix-clear")?.addEventListener("click", () => {
  avatarImportedMspix = null;
  rebuildActiveDiyAvatar();
});
$("avatar-slot-file")?.addEventListener("change", (e) => {
  const file = e.target?.files?.[0];
  if (file) void loadSingleSlotFile(avatarPendingSlotAction, file);
});
if ($("avatar-ai-prompt")) {
  $("avatar-ai-prompt").value = buildAvatarPrompt({
    subject: $("avatar-ai-subject")?.value || "",
    style: $("avatar-ai-style")?.value || "sticker",
  });
}
$("avatar-ai-subject")?.addEventListener("input", (e) => {
  const ta = $("avatar-ai-prompt");
  if (ta) ta.value = syncSubjectInPrompt(ta.value, e.target?.value || "");
});
$("avatar-ai-style")?.addEventListener("change", (e) => {
  const ta = $("avatar-ai-prompt");
  if (ta) ta.value = syncStyleInPrompt(ta.value, e.target?.value || "sticker");
});
$("avatar-ai-reset")?.addEventListener("click", () => {
  const ta = $("avatar-ai-prompt");
  if (ta) {
    ta.value = buildAvatarPrompt({
      subject: $("avatar-ai-subject")?.value || "",
      style: $("avatar-ai-style")?.value || "sticker",
    });
  }
  avatarAiStatusMsg = null;
  renderAvatarDynamicStrings();
});
$("avatar-ai-gemini")?.addEventListener("click", async () => {
  const text = $("avatar-ai-prompt")?.value || buildAvatarPrompt();
  const ok = await copyAiPrompt(text);
  window.open?.(GEMINI_URL, "_blank", "noopener,noreferrer");
  avatarAiStatusMsg = ok ? "avatar.aiCopiedGemini" : "avatar.aiCopyFallback";
  renderAvatarDynamicStrings();
});
$("avatar-ai-chatgpt")?.addEventListener("click", async () => {
  const text = $("avatar-ai-prompt")?.value || buildAvatarPrompt();
  await copyAiPrompt(text);
  window.open?.(buildChatGptUrl(text), "_blank", "noopener,noreferrer");
  avatarAiStatusMsg = "avatar.aiCopiedChatgpt";
  renderAvatarDynamicStrings();
});
$("avatar-ai-copy")?.addEventListener("click", async () => {
  const text = $("avatar-ai-prompt")?.value || buildAvatarPrompt();
  const ok = await copyAiPrompt(text);
  avatarAiStatusMsg = ok ? "avatar.aiCopied" : "avatar.aiCopyFallback";
  renderAvatarDynamicStrings();
});
for (const id of ["avatar-pet", "avatar-hat", "avatar-wear", "avatar-palette"]) {
  $(id)?.addEventListener("change", rebuildPetAvatar);
}
for (const id of ["avatar-profile", "avatar-multi-profile", "avatar-colors", "avatar-fit", "avatar-remove-white", "avatar-remove-holes", "avatar-dither"]) {
  $(id)?.addEventListener("change", rebuildActiveDiyAvatar);
}
for (const btn of document.querySelectorAll("[data-avatar-action]")) {
  btn.addEventListener("click", () => {
    avatarAction = btn.dataset.avatarAction || "idle";
    avatarFrameIdx = 0;
    scheduleNextAvatarFrame();
    renderAvatarUi();
  });
}
$("avatar-file")?.addEventListener("change", (e) => {
  const file = e.target?.files?.[0];
  if (file) void loadAvatarFile(file);
});
const dropzone = $("avatar-dropzone");
if (dropzone) {
  for (const type of ["dragenter", "dragover"]) {
    dropzone.addEventListener(type, (e) => {
      e.preventDefault();
      dropzone.classList?.add("dragover");
    });
  }
  for (const type of ["dragleave", "drop"]) {
    dropzone.addEventListener(type, (e) => {
      e.preventDefault();
      dropzone.classList?.remove("dragover");
    });
  }
  dropzone.addEventListener("drop", (e) => {
    const file = e.dataTransfer?.files?.[0];
    if (file) void loadAvatarFile(file);
  });
}
$("avatar-install")?.addEventListener("click", () => {
  const statusEl = $("avatar-status");
  if (!avatarPack) {
    if (statusEl) showStatus(statusEl, message("avatar.error.noPack"), "error");
    return;
  }
  const packToSend = new Uint8Array(avatarPack);
  void runAvatarTask(async (session, el) => {
    const progressEl = $("avatar-progress");
    if (progressEl) {
      progressEl.hidden = false;
      progressEl.value = 0;
    }
    const result = await session.installLocalPack(packToSend, {
      onProgress: (sent, total) => {
        const pct = total > 0 ? Math.min(100, Math.round((sent / total) * 100)) : 0;
        if (progressEl) progressEl.value = pct;
        showStatus(el, message("avatar.uploadProgress", { sent, total, pct }));
      },
    });
    showStatus(
      el,
      message("avatar.uploadOk", { kb: (result.bytes / 1024).toFixed(1), prefix: result.pairingKeyPrefix }),
      "ok",
    );
  }, "avatar.uploading");
});
$("avatar-restore")?.addEventListener("click", () =>
  runAvatarTask(async (session, statusEl) => {
    await session.restoreBuiltIn();
    showStatus(statusEl, message("avatar.restoreOk"), "ok");
  }, "avatar.restoring"),
);
$("avatar-download")?.addEventListener("click", () => {
  const statusEl = $("avatar-status");
  if (!avatarPack) {
    if (statusEl) showStatus(statusEl, message("avatar.error.noPack"), "error");
    return;
  }
  const blob = new Blob([avatarPack], { type: "application/octet-stream" });
  const url = URL.createObjectURL(blob);
  const link = document.createElement("a");
  link.href = url;
  link.download = avatarPackFilename;
  link.click();
  URL.revokeObjectURL(url);
  if (statusEl) showStatus(statusEl, message("avatar.downloaded", { file: avatarPackFilename }), "ok");
});
if ($("step-avatar")) {
  rebuildPetAvatar();
}
redraws.push(renderAvatarDynamicStrings);

// ---- Step 6: Hong Kong Real-Time Transit (KMB / Citybus / MTR) ----
let transitCfg = defaultTransitConfig();
let transitSelectedLocal = 0; // 0..3 inside active profile
let transitIndex = null;
let transitBusMatches = [];
let transitTab = "bus";

const transitGlobalIdx = () => transitCfg.profile * TRANSIT_SLOTS_PER_PROFILE + transitSelectedLocal;

const formatSlotSummary = (s) => {
  if (!s || s.op === "empty") return t("transit.slotEmpty");
  const opLabel = s.op === "kmb" ? "九巴" : s.op === "ctb" ? "城巴" : "港鐵";
  const mtrLine = s.op === "mtr" ? transitIndex?.mtr?.find((m) => m.code === s.route) : null;
  const rt = mtrLine ? mtrLine.name : s.route;
  const dest = s.dest_name ? ` → ${s.dest_name}` : "";
  return `${opLabel} ${rt} · ${s.stop_name || s.stop_id}${dest}`;
};

const renderTransitSlots = () => {
  const host = $("transit-slots");
  if (!host) return;
  if ($("transit-prof-0")) {
    $("transit-prof-0").setAttribute("aria-pressed", String(transitCfg.profile === 0));
    $("transit-prof-0").className = transitCfg.profile === 0 ? "button small" : "button secondary small";
  }
  if ($("transit-prof-1")) {
    $("transit-prof-1").setAttribute("aria-pressed", String(transitCfg.profile === 1));
    $("transit-prof-1").className = transitCfg.profile === 1 ? "button small" : "button secondary small";
  }
  const base = transitCfg.profile * TRANSIT_SLOTS_PER_PROFILE;
  const cards = [];
  for (let i = 0; i < TRANSIT_SLOTS_PER_PROFILE; i++) {
    const s = transitCfg.slots[base + i] || emptySlot();
    const btn = document.createElement("button");
    btn.type = "button";
    btn.className = `transit-slot${i === transitSelectedLocal ? " selected" : ""}`;
    btn.addEventListener("click", () => {
      transitSelectedLocal = i;
      renderTransitSlots();
    });

    const head = document.createElement("div");
    head.className = "transit-slot-head";
    const num = document.createElement("span");
    num.className = "transit-slot-sub";
    num.textContent = t("transit.slotBadge", { n: i + 1 });
    const badge = document.createElement("span");
    badge.className = `transit-badge${s.op !== "empty" ? ` ${s.op}` : ""}`;
    badge.textContent = s.op === "empty" ? "--" : `${s.op.toUpperCase()} ${s.route}`;
    head.append(num, badge);

    const title = document.createElement("div");
    title.className = "transit-slot-title";
    title.textContent = s.op === "empty" ? t("transit.slotEmpty") : (s.stop_name || s.stop_id);

    const sub = document.createElement("div");
    sub.className = "transit-slot-sub";
    sub.textContent = s.op === "empty" ? "" : (s.dest_name ? `→ ${s.dest_name}` : s.dir);

    btn.append(head, title, sub);
    cards.push(btn);
  }
  host.replaceChildren(...cards);
};

const populateBusStops = () => {
  const routeSel = $("transit-bus-route");
  const stopSel = $("transit-bus-stop");
  if (!routeSel || !stopSel || !transitIndex) return;
  const idx = Number(routeSel.value);
  const match = transitBusMatches[idx];
  if (!match) {
    stopSel.replaceChildren();
    return;
  }
  const opts = match.stops.map((sid, i) => {
    const opt = document.createElement("option");
    opt.value = sid;
    const name = transitIndex.stops[sid]?.[0] || sid;
    opt.textContent = `${i + 1}. ${name}`;
    return opt;
  });
  stopSel.replaceChildren(...opts);
};

const refreshBusSearch = () => {
  const routeSel = $("transit-bus-route");
  if (!routeSel || !transitIndex) return;
  const op = $("transit-bus-op")?.value || "all";
  const query = $("transit-bus-query")?.value || "";
  transitBusMatches = searchBusRoutes(transitIndex, { op, query, limit: 50 });
  if (!transitBusMatches.length) {
    const opt = document.createElement("option");
    opt.value = "";
    opt.textContent = t("transit.noBusMatches");
    routeSel.replaceChildren(opt);
    $("transit-bus-stop")?.replaceChildren();
    return;
  }
  const opts = transitBusMatches.map((m, idx) => {
    const opt = document.createElement("option");
    opt.value = String(idx);
    const opName = m.op === "kmb" ? "九巴" : "城巴";
    opt.textContent = `${opName} ${m.route} (${m.origTc} → ${m.destTc})`;
    return opt;
  });
  routeSel.replaceChildren(...opts);
  populateBusStops();
};

const populateMtrStations = () => {
  const lineSel = $("transit-mtr-line");
  const origSel = $("transit-mtr-orig");
  const destSel = $("transit-mtr-dest");
  if (!lineSel || !origSel || !destSel || !transitIndex) return;
  const line = transitIndex.mtr.find((m) => m.code === lineSel.value) || transitIndex.mtr[0];
  if (!line) return;
  const makeOpts = (stations) => stations.map(([code, name]) => {
    const opt = document.createElement("option");
    opt.value = code;
    opt.textContent = `${name} (${code})`;
    return opt;
  });
  origSel.replaceChildren(...makeOpts(line.stations));
  destSel.replaceChildren(...makeOpts(line.stations));
  if (line.stations.length > 1) {
    destSel.selectedIndex = line.stations.length - 1;
  }
};

const ensureTransitIndex = async () => {
  if (transitIndex) return transitIndex;
  const statusEl = $("transit-status");
  if (statusEl) showStatus(statusEl, message("transit.indexLoading"));
  transitIndex = await loadTransitIndex();
  const lineSel = $("transit-mtr-line");
  if (lineSel && !lineSel.options.length) {
    const opts = transitIndex.mtr.map((m) => {
      const opt = document.createElement("option");
      opt.value = m.code;
      opt.textContent = `${m.name} (${m.code})`;
      return opt;
    });
    lineSel.replaceChildren(...opts);
    populateMtrStations();
  }
  refreshBusSearch();
  if (statusEl) {
    showStatus(statusEl, message("transit.indexReady", {
      routes: transitIndex.routes.length,
      stops: Object.keys(transitIndex.stops).length,
    }), "ok");
  }
  return transitIndex;
};

const assignSlotAndNotify = (slot) => {
  const g = transitGlobalIdx();
  transitCfg.slots[g] = slot;
  renderTransitSlots();
  const statusEl = $("transit-status");
  if (statusEl) {
    showStatus(statusEl, message("transit.slotFilled", {
      n: transitSelectedLocal + 1,
      summary: formatSlotSummary(slot),
    }), "ok");
  }
};

const switchTransitTab = async (tab) => {
  transitTab = tab;
  const pairs = [
    ["bus", "transit-tab-bus", "transit-panel-bus"],
    ["mtr", "transit-tab-mtr", "transit-panel-mtr"],
    ["nearby", "transit-tab-nearby", "transit-panel-nearby"],
  ];
  for (const [name, btnId, panelId] of pairs) {
    const active = name === tab;
    const btn = $(btnId);
    if (btn) {
      btn.setAttribute("aria-selected", String(active));
      btn.className = active ? "button small" : "button secondary small";
    }
    if ($(panelId)) $(panelId).hidden = !active;
  }
  try {
    await ensureTransitIndex();
  } catch (e) {
    if ($("transit-status")) {
      showStatus($("transit-status"), e instanceof LocalizedError ? e : message("transit.error.indexLoad"), "error");
    }
  }
};

const renderNearbyResults = (stops) => {
  const list = $("transit-nearby-list");
  if (!list) return;
  const nodes = stops.map((st) => {
    const card = document.createElement("div");
    card.className = "transit-nearby-card";
    const head = document.createElement("div");
    head.className = "transit-nearby-head";
    const nameEl = document.createElement("span");
    const prefix = st.kind === "mtr" ? "🚇 港鐵・" : (st.op === "kmb" ? "🚌 九巴・" : "🚌 城巴・");
    nameEl.textContent = `${prefix}${st.name}`;
    const distEl = document.createElement("span");
    distEl.className = "note";
    distEl.textContent = `${st.distanceM}m`;
    head.append(nameEl, distEl);

    const chips = document.createElement("div");
    chips.className = "transit-chips";
    for (const opt of st.options) {
      const chip = document.createElement("button");
      chip.type = "button";
      chip.className = "transit-chip";
      const mtrLine = opt.op === "mtr" ? transitIndex?.mtr?.find((m) => m.code === opt.route) : null;
      const rt = mtrLine ? mtrLine.name : opt.route;
      chip.textContent = `${rt} → ${opt.dest_name}`;
      chip.addEventListener("click", () => assignSlotAndNotify(opt));
      chips.append(chip);
    }
    card.append(head, chips);
    return card;
  });
  list.replaceChildren(...nodes);
};

const runNearbySearch = async () => {
  const nearbyStatus = $("transit-nearby-status");
  if (!("geolocation" in navigator)) {
    if (nearbyStatus) showStatus(nearbyStatus, message("transit.nearbyUnsupported"), "error");
    return;
  }
  let idx;
  try {
    idx = await ensureTransitIndex();
  } catch (e) {
    if (nearbyStatus) showStatus(nearbyStatus, e instanceof LocalizedError ? e : message("transit.error.indexLoad"), "error");
    return;
  }
  const radius = Number($("transit-nearby-radius")?.value || 500);
  if (nearbyStatus) showStatus(nearbyStatus, message("transit.nearbyLocating"));
  navigator.geolocation.getCurrentPosition(
    (pos) => {
      const { latitude, longitude, accuracy } = pos.coords;
      const found = findNearbyStops(idx, latitude, longitude, { radiusMeters: radius, limit: 15 });
      renderNearbyResults(found);
      if (!found.length) {
        if (nearbyStatus) showStatus(nearbyStatus, message("transit.nearbyNone", { radius }), "error");
      } else if (accuracy > 500) {
        if (nearbyStatus) showStatus(nearbyStatus, message("transit.nearbyFoundLowAcc", { count: found.length, acc: Math.round(accuracy) }), "error");
      } else {
        if (nearbyStatus) showStatus(nearbyStatus, message("transit.nearbyFound", { count: found.length, radius, acc: Math.round(accuracy) }), "ok");
      }
    },
    (err) => {
      if (nearbyStatus) showStatus(nearbyStatus, message("transit.nearbyDenied", { reason: err?.message || "denied" }), "error");
    },
    { enableHighAccuracy: true, timeout: 10000, maximumAge: 30000 },
  );
};

const runTransitTask = async (fn, startMsg) => {
  const portBlocked = () =>
    Boolean(settings || settingsClosing || tokenSending || versionReading || voiceRunning || avatarRunning || portHolds.size > 0 || installRun);
  if (transitRunning || portBlocked()) return;
  const statusEl = $("transit-status");
  transitRunning = true;
  renderSettings();
  let port = null;
  let session = null;
  let closeError = null;
  try {
    port = await askForPort(statusEl);
    if (!port || portBlocked()) return;
    showStatus(statusEl, message(startMsg));
    session = new TransitConfigSession(port, { onLog: (line) => log.add("transit", line) });
    activeTransitSession = session;
    await session.open();
    await fn(session, statusEl);
  } catch (e) {
    log.add("transit", `error: ${e?.message ?? e}`);
    showStatus(statusEl, e instanceof LocalizedError ? e : message("settings.talkFailed"), "error");
  } finally {
    if (session) {
      try {
        await session.close();
      } catch (e) {
        closeError = e;
        log.add("transit", `close failed: ${e?.message ?? e}`);
        const done = session.writing.then(() => session.reading ?? undefined).catch(() => {});
        if (port) quarantine(port, done);
      }
      if (activeTransitSession === session) activeTransitSession = null;
    }
    transitRunning = false;
    renderSettings();
    if (closeError) {
      showStatus(statusEl, closeError instanceof LocalizedError ? closeError : message("port.stuck"), "error");
    }
  }
};

$("transit-prof-0")?.addEventListener("click", () => { transitCfg.profile = 0; renderTransitSlots(); });
$("transit-prof-1")?.addEventListener("click", () => { transitCfg.profile = 1; renderTransitSlots(); });
$("transit-clear-slot")?.addEventListener("click", () => assignSlotAndNotify(emptySlot()));
$("transit-tab-bus")?.addEventListener("click", () => { void switchTransitTab("bus"); });
$("transit-tab-mtr")?.addEventListener("click", () => { void switchTransitTab("mtr"); });
$("transit-tab-nearby")?.addEventListener("click", () => { void switchTransitTab("nearby"); });
$("transit-bus-op")?.addEventListener("change", () => { void ensureTransitIndex().then(refreshBusSearch).catch(() => {}); });
$("transit-bus-query")?.addEventListener("focus", () => { void ensureTransitIndex().catch(() => {}); });
$("transit-bus-query")?.addEventListener("input", () => { void ensureTransitIndex().then(refreshBusSearch).catch(() => {}); });
$("transit-bus-route")?.addEventListener("change", populateBusStops);
$("transit-bus-apply")?.addEventListener("click", async () => {
  try {
    await ensureTransitIndex();
    const match = transitBusMatches[Number($("transit-bus-route")?.value)];
    const sid = $("transit-bus-stop")?.value;
    if (!match || !sid) return;
    assignSlotAndNotify({
      op: match.op,
      route: match.route,
      dir: match.dir,
      svc: match.svc,
      stop_id: sid,
      dest_code: "",
      stop_name: transitIndex.stops[sid]?.[0] || sid,
      dest_name: match.destTc,
    });
  } catch (e) {
    if ($("transit-status")) showStatus($("transit-status"), e instanceof LocalizedError ? e : message("transit.error.indexLoad"), "error");
  }
});
$("transit-mtr-line")?.addEventListener("change", populateMtrStations);
$("transit-mtr-apply")?.addEventListener("click", async () => {
  try {
    await ensureTransitIndex();
    const line = transitIndex.mtr.find((m) => m.code === $("transit-mtr-line")?.value);
    const orig = $("transit-mtr-orig")?.value;
    const dest = $("transit-mtr-dest")?.value;
    const resolved = resolveMtrDirection(line, orig, dest);
    if (resolved) assignSlotAndNotify(resolved);
  } catch (e) {
    if ($("transit-status")) showStatus($("transit-status"), e instanceof LocalizedError ? e : message("transit.error.indexLoad"), "error");
  }
});
$("transit-nearby-btn")?.addEventListener("click", () => { void runNearbySearch(); });
$("transit-read")?.addEventListener("click", () =>
  runTransitTask(async (session, statusEl) => {
    transitCfg = await session.readConfig();
    renderTransitSlots();
    const pName = t(transitCfg.profile === 0 ? "transit.profileName0" : "transit.profileName1");
    showStatus(statusEl, message("transit.readOk", { profile: pName }), "ok");
  }, "transit.reading"),
);
$("transit-write")?.addEventListener("click", () =>
  runTransitTask(async (session, statusEl) => {
    transitCfg = await session.writeConfig(transitCfg);
    renderTransitSlots();
    showStatus(statusEl, message("transit.writeOk"), "ok");
  }, "transit.writing"),
);
$("transit-speak")?.addEventListener("click", () =>
  runTransitTask(async (session, statusEl) => {
    await session.speakTest(-1);
    showStatus(statusEl, message("transit.speakOk"), "ok");
  }, "transit.speaking"),
);
$("transit-reset")?.addEventListener("click", () =>
  runTransitTask(async (session, statusEl) => {
    transitCfg = await session.resetDefaults();
    renderTransitSlots();
    showStatus(statusEl, message("transit.resetOk"), "ok");
  }, "transit.resetting"),
);
if ($("step-transit")) {
  renderTransitSlots();
}
redraws.push(renderTransitSlots);

// The selected board sets the port filter and pacing; changing it closes
// the gadget's port.
select.addEventListener("change", closeSettings);
window.addEventListener("pagehide", () => {
  stopAvatarAnimation();
  settings?.close().catch(() => {});
  activeVoiceSession?.close().catch(() => {});
  activeAvatarSession?.close().catch(() => {});
  activeTransitSession?.close().catch(() => {});
});
redraws.push(renderSettings);
renderControls = renderSettings;
renderSettings();
