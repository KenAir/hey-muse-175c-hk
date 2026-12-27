#!/usr/bin/env python3
"""Lightweight OpenAI-compatible Cantonese TTS relay (Edge Neural + MiniMax t2a_v2).

Exposes POST /v1/audio/speech (MP3 streaming) for Hey Muse 1.75C HK:
  - Model "tts-1" / "edge" (or /edge/v1/audio/speech):
      Microsoft Edge free HK Cantonese Neural voices (zero API key, zero credit card).
  - Model "speech-*" / "minimax*" (or /minimax/v1/audio/speech, /minimax-cn/v1/audio/speech):
      MiniMax t2a_v2 SSE streaming with language_boost="Chinese,Yue" -> raw MP3 stream.
      Reads your MiniMax API Key from the request's Authorization: Bearer header
      (sent directly by Hey Muse Relay mode) or MINIMAX_API_KEY env var.
"""
from __future__ import annotations

import argparse
import hmac
import ipaddress
import json
import os
import re
import socket
import sys
import time
from typing import Any

import aiohttp
from aiohttp import web
import edge_tts

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8")

DEFAULT_EDGE_VOICE = "zh-HK-HiuMaanNeural"
DEFAULT_MINIMAX_MODEL = "speech-2.8-turbo"
DEFAULT_MINIMAX_VOICE = "Cantonese_CuteGirl"
MINIMAX_IO_URL = "https://api.minimax.io/v1/t2a_v2"
MINIMAX_CN_URL = "https://api.minimaxi.com/v1/t2a_v2"

EDGE_VOICE_ALIASES: dict[str, str] = {
    "": DEFAULT_EDGE_VOICE,
    "alloy": DEFAULT_EDGE_VOICE,
    "hiumaan": "zh-HK-HiuMaanNeural",
    "female": "zh-HK-HiuMaanNeural",
    "hiugaai": "zh-HK-HiuGaaiNeural",
    "lively": "zh-HK-HiuGaaiNeural",
    "cute": "zh-HK-HiuGaaiNeural",
    "wanlung": "zh-HK-WanLungNeural",
    "male": "zh-HK-WanLungNeural",
}

MINIMAX_VOICE_ALIASES: dict[str, str] = {
    "": DEFAULT_MINIMAX_VOICE,
    "alloy": DEFAULT_MINIMAX_VOICE,
    "cutegirl": "Cantonese_CuteGirl",
    "cute": "Cantonese_CuteGirl",
    "gentle": "Cantonese_GentleLady",
    "gentlelady": "Cantonese_GentleLady",
    "kind": "Cantonese_KindWoman",
    "kindwoman": "Cantonese_KindWoman",
    "hostf": "Cantonese_ProfessionalHost（F）",
    "hostm": "Cantonese_ProfessionalHost（M）",
    "playful": "Cantonese_PlayfulMan",
    "playfulman": "Cantonese_PlayfulMan",
}

EDGE_VOICE_RE = re.compile(r"^[A-Za-z0-9_-]{3,64}$")
PITCH_RE = re.compile(r"^[+-]\d{1,2}Hz$")
MAX_TEXT_CHARS = 1200


def resolve_edge_voice(raw: Any, default_voice: str) -> str:
    if not isinstance(raw, str):
        return default_voice
    v = raw.strip()
    mapped = EDGE_VOICE_ALIASES.get(v.lower())
    if mapped:
        return mapped
    if EDGE_VOICE_RE.match(v):
        return v
    return default_voice


def resolve_minimax_voice(raw: Any) -> str:
    if not isinstance(raw, str):
        return DEFAULT_MINIMAX_VOICE
    v = raw.strip()
    mapped = MINIMAX_VOICE_ALIASES.get(v.lower())
    if mapped:
        return mapped
    if v and len(v) <= 96 and "\r" not in v and "\n" not in v:
        return v
    return DEFAULT_MINIMAX_VOICE


def clamp_speed(raw: Any) -> float:
    try:
        spd = float(raw)
    except (TypeError, ValueError):
        return 1.0
    return max(0.5, min(2.0, spd))


def speed_to_rate(raw: Any) -> str:
    spd = clamp_speed(raw)
    pct = int(round((spd - 1.0) * 100))
    return f"{pct:+d}%"


def resolve_pitch(raw: Any, default_pitch: str) -> str:
    if isinstance(raw, str) and PITCH_RE.match(raw.strip()):
        return raw.strip()
    return default_pitch


def extract_bearer_token(request: web.Request) -> str:
    auth = request.headers.get("Authorization", "").strip()
    if auth.lower().startswith("bearer "):
        return auth[7:].strip()
    return ""


def is_minimax_model(model: str) -> bool:
    m = model.strip().lower()
    return m.startswith("speech-") or m.startswith("minimax")


def parse_minimax_model(raw_model: Any, force_cn: bool) -> tuple[str, str]:
    model = str(raw_model or "").strip()
    cn = force_cn
    if model.lower().endswith("@cn"):
        cn = True
        model = model[:-3].strip()
    elif model.lower().endswith("@io"):
        cn = False
        model = model[:-3].strip()
    if not model or model.lower() in ("minimax", "minimax-cn", "tts-1"):
        model = DEFAULT_MINIMAX_MODEL
    endpoint = MINIMAX_CN_URL if cn else MINIMAX_IO_URL
    return model, endpoint


def discover_lan_ips() -> list[str]:
    ips: list[str] = []
    try:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
            s.connect(("8.8.8.8", 80))
            ip = s.getsockname()[0]
            if ip and not ip.startswith("127."):
                ips.append(ip)
    except OSError:
        pass

    try:
        for info in socket.getaddrinfo(socket.gethostname(), None, socket.AF_INET):
            ip = info[4][0]
            try:
                addr = ipaddress.ip_address(ip)
            except ValueError:
                continue
            if addr.is_loopback or addr.is_link_local:
                continue
            if ip not in ips:
                ips.append(ip)
    except OSError:
        pass
    return ips


def create_app(
    default_voice: str = DEFAULT_EDGE_VOICE,
    default_pitch: str = "+0Hz",
    api_key: str = "",
    minimax_key: str = "",
    default_minimax_cn: bool = False,
) -> web.Application:
    app = web.Application(client_max_size=64 * 1024)

    async def on_startup(application: web.Application) -> None:
        timeout = aiohttp.ClientTimeout(total=45, sock_connect=10, sock_read=30)
        application["http"] = aiohttp.ClientSession(timeout=timeout)

    async def on_cleanup(application: web.Application) -> None:
        session = application.get("http")
        if session is not None:
            await session.close()

    app.on_startup.append(on_startup)
    app.on_cleanup.append(on_cleanup)

    async def handle_health(_request: web.Request) -> web.Response:
        return web.json_response(
            {
                "ok": True,
                "service": "hk-tts-relay",
                "backends": ["edge", "minimax"],
                "default_edge_voice": default_voice,
                "default_minimax_model": DEFAULT_MINIMAX_MODEL,
                "default_minimax_voice": DEFAULT_MINIMAX_VOICE,
                "edge_voices": [
                    "zh-HK-HiuMaanNeural",
                    "zh-HK-HiuGaaiNeural",
                    "zh-HK-WanLungNeural",
                ],
                "minimax_voices": [
                    "Cantonese_CuteGirl",
                    "Cantonese_GentleLady",
                    "Cantonese_KindWoman",
                    "Cantonese_ProfessionalHost（F）",
                    "Cantonese_PlayfulMan",
                    "Cantonese_ProfessionalHost（M）",
                ],
            }
        )

    async def stream_edge(
        request: web.Request, payload: dict[str, Any], text: str
    ) -> web.StreamResponse:
        if api_key:
            token = extract_bearer_token(request)
            if not hmac.compare_digest(token, api_key):
                return web.json_response({"error": "unauthorized"}, status=401)

        voice = resolve_edge_voice(payload.get("voice"), default_voice)
        rate = speed_to_rate(payload.get("speed", 1.0))
        pitch = resolve_pitch(payload.get("pitch"), default_pitch)

        t0 = time.monotonic()
        first_chunk_ms: int | None = None
        total_bytes = 0
        resp: web.StreamResponse | None = None

        try:
            communicate = edge_tts.Communicate(text=text, voice=voice, rate=rate, pitch=pitch)
            async for chunk in communicate.stream():
                if chunk.get("type") != "audio":
                    continue
                data = chunk.get("data")
                if not data:
                    continue
                if resp is None:
                    first_chunk_ms = int((time.monotonic() - t0) * 1000)
                    resp = web.StreamResponse(
                        status=200,
                        headers={
                            "Content-Type": "audio/mpeg",
                            "Cache-Control": "no-store",
                        },
                    )
                    await resp.prepare(request)
                await resp.write(data)
                total_bytes += len(data)
        except Exception as exc:  # noqa: BLE001
            elapsed = int((time.monotonic() - t0) * 1000)
            print(
                f"[edge] ERROR voice={voice} rate={rate} chars={len(text)} "
                f"ms={elapsed}: {type(exc).__name__}: {exc}",
                flush=True,
            )
            if resp is None:
                return web.json_response(
                    {"error": f"edge-tts failed: {type(exc).__name__}"},
                    status=502,
                )
            return resp

        if resp is None:
            return web.json_response({"error": "empty audio stream"}, status=502)

        await resp.write_eof()
        elapsed = int((time.monotonic() - t0) * 1000)
        print(
            f"[edge] OK voice={voice} rate={rate} pitch={pitch} "
            f"chars={len(text)} ttfb={first_chunk_ms}ms total={elapsed}ms bytes={total_bytes}",
            flush=True,
        )
        return resp

    async def stream_minimax(
        request: web.Request,
        payload: dict[str, Any],
        text: str,
        force_cn: bool = False,
    ) -> web.StreamResponse:
        bearer = extract_bearer_token(request)
        if minimax_key:
            if api_key and not hmac.compare_digest(bearer, api_key):
                return web.json_response({"error": "unauthorized"}, status=401)
            key = minimax_key
        else:
            key = bearer
        if not key:
            return web.json_response(
                {"error": "missing MiniMax API key in Authorization header or MINIMAX_API_KEY"},
                status=401,
            )

        model, endpoint = parse_minimax_model(payload.get("model"), force_cn or default_minimax_cn)
        voice = resolve_minimax_voice(payload.get("voice"))
        speed = clamp_speed(payload.get("speed", 1.0))

        voice_setting: dict[str, Any] = {
            "voice_id": voice,
            "speed": speed,
            "vol": 1.0,
            "pitch": 0,
        }
        emotion = payload.get("emotion")
        if isinstance(emotion, str) and emotion.strip() in (
            "happy",
            "sad",
            "angry",
            "fearful",
            "disgusted",
            "surprised",
            "calm",
            "fluent",
            "neutral",
        ):
            voice_setting["emotion"] = emotion.strip()

        mm_body = {
            "model": model,
            "text": text,
            "stream": True,
            "stream_options": {"exclude_aggregated_audio": True},
            "language_boost": "Chinese,Yue",
            "voice_setting": voice_setting,
            "audio_setting": {
                "sample_rate": 32000,
                "bitrate": 64000,
                "format": "mp3",
                "channel": 1,
            },
            "output_format": "hex",
        }

        t0 = time.monotonic()
        first_chunk_ms: int | None = None
        total_bytes = 0
        got_stream_chunk = False
        resp: web.StreamResponse | None = None
        http: aiohttp.ClientSession = request.app["http"]

        try:
            async with http.post(
                endpoint,
                json=mm_body,
                headers={
                    "Authorization": f"Bearer {key}",
                    "Content-Type": "application/json",
                },
            ) as upstream:
                if upstream.status != 200:
                    err_text = (await upstream.text())[:300]
                    print(
                        f"[minimax] HTTP {upstream.status} model={model} voice={voice}: {err_text}",
                        flush=True,
                    )
                    return web.json_response(
                        {"error": f"minimax http {upstream.status}"},
                        status=502,
                    )

                ct = upstream.headers.get("Content-Type", "").lower()

                async def emit_hex(hex_str: str) -> None:
                    nonlocal resp, first_chunk_ms, total_bytes
                    audio = bytes.fromhex(hex_str)
                    if not audio:
                        return
                    if resp is None:
                        first_chunk_ms = int((time.monotonic() - t0) * 1000)
                        resp = web.StreamResponse(
                            status=200,
                            headers={
                                "Content-Type": "audio/mpeg",
                                "Cache-Control": "no-store",
                            },
                        )
                        await resp.prepare(request)
                    await resp.write(audio)
                    total_bytes += len(audio)

                if "text/event-stream" in ct:
                    buf = b""
                    async for raw in upstream.content.iter_any():
                        buf += raw
                        while b"\n" in buf:
                            line_b, buf = buf.split(b"\n", 1)
                            line = line_b.decode("utf-8", errors="replace").strip()
                            if not line.startswith("data:"):
                                continue
                            data_str = line[5:].strip()
                            if not data_str or data_str == "[DONE]":
                                continue
                            evt = json.loads(data_str)
                            base_resp = evt.get("base_resp") or {}
                            if base_resp.get("status_code", 0) not in (0, None):
                                msg = base_resp.get("status_msg", "unknown")
                                print(
                                    f"[minimax] API error {base_resp.get('status_code')}: {msg}",
                                    flush=True,
                                )
                                if resp is None:
                                    return web.json_response(
                                        {"error": f"minimax error {base_resp.get('status_code')}: {msg}"},
                                        status=502,
                                    )
                                break
                            data_obj = evt.get("data") or {}
                            hex_audio = data_obj.get("audio")
                            status = data_obj.get("status")
                            if not hex_audio:
                                continue
                            # status == 1: incremental chunk; status == 2: final frame
                            # (skip status == 2 audio if incremental chunks were already streamed).
                            if status == 1:
                                got_stream_chunk = True
                                await emit_hex(hex_audio)
                            elif not got_stream_chunk:
                                await emit_hex(hex_audio)
                else:
                    # Non-streaming JSON fallback (e.g. if MiniMax returned application/json).
                    obj = await upstream.json(content_type=None)
                    base_resp = obj.get("base_resp") or {}
                    if base_resp.get("status_code", 0) not in (0, None):
                        msg = base_resp.get("status_msg", "unknown")
                        print(
                            f"[minimax] API error {base_resp.get('status_code')}: {msg}",
                            flush=True,
                        )
                        return web.json_response(
                            {"error": f"minimax error {base_resp.get('status_code')}: {msg}"},
                            status=502,
                        )
                    hex_audio = (obj.get("data") or {}).get("audio")
                    if hex_audio:
                        await emit_hex(hex_audio)
        except Exception as exc:  # noqa: BLE001
            elapsed = int((time.monotonic() - t0) * 1000)
            print(
                f"[minimax] ERROR model={model} voice={voice} chars={len(text)} "
                f"ms={elapsed}: {type(exc).__name__}: {exc}",
                flush=True,
            )
            if resp is None:
                return web.json_response(
                    {"error": f"minimax failed: {type(exc).__name__}"},
                    status=502,
                )
            return resp

        if resp is None:
            return web.json_response({"error": "empty minimax audio stream"}, status=502)

        await resp.write_eof()
        elapsed = int((time.monotonic() - t0) * 1000)
        print(
            f"[minimax] OK model={model} voice={voice} speed={speed:.2f} "
            f"chars={len(text)} ttfb={first_chunk_ms}ms total={elapsed}ms bytes={total_bytes}",
            flush=True,
        )
        return resp

    async def handle_speech(request: web.Request, forced_backend: str = "auto") -> web.StreamResponse:
        try:
            payload = await request.json()
        except (ValueError, json.JSONDecodeError):
            return web.json_response({"error": "invalid json"}, status=400)

        if not isinstance(payload, dict):
            return web.json_response({"error": "json body must be an object"}, status=400)

        text = payload.get("input")
        if not isinstance(text, str) or not text.strip():
            return web.json_response({"error": "missing input text"}, status=400)
        text = text.strip()[:MAX_TEXT_CHARS]

        model = str(payload.get("model") or "").strip()
        if forced_backend == "minimax":
            return await stream_minimax(request, payload, text, force_cn=False)
        if forced_backend == "minimax-cn":
            return await stream_minimax(request, payload, text, force_cn=True)
        if forced_backend == "edge":
            return await stream_edge(request, payload, text)

        # Auto-route on /v1/audio/speech based on model name.
        if is_minimax_model(model):
            return await stream_minimax(request, payload, text, force_cn=False)
        return await stream_edge(request, payload, text)

    app.router.add_get("/health", handle_health)
    app.router.add_post("/v1/audio/speech", lambda r: handle_speech(r, "auto"))
    app.router.add_post("/edge/v1/audio/speech", lambda r: handle_speech(r, "edge"))
    app.router.add_post("/minimax/v1/audio/speech", lambda r: handle_speech(r, "minimax"))
    app.router.add_post("/minimax-cn/v1/audio/speech", lambda r: handle_speech(r, "minimax-cn"))
    return app


def main() -> None:
    parser = argparse.ArgumentParser(
        description="OpenAI-compatible Edge Neural + MiniMax Cantonese TTS relay for Hey Muse."
    )
    parser.add_argument("--host", default="0.0.0.0", help="Bind host (default: 0.0.0.0)")
    parser.add_argument("--port", type=int, default=5050, help="Bind port (default: 5050)")
    parser.add_argument(
        "--voice",
        default=DEFAULT_EDGE_VOICE,
        help=f"Default Edge voice (default: {DEFAULT_EDGE_VOICE})",
    )
    parser.add_argument(
        "--pitch",
        default="+0Hz",
        help="Default Edge pitch offset e.g. +5Hz or -5Hz (default: +0Hz)",
    )
    parser.add_argument(
        "--api-key",
        default=os.environ.get("RELAY_API_KEY", ""),
        help="Optional Bearer token for Edge route (empty = LAN/workshop open)",
    )
    parser.add_argument(
        "--minimax-key",
        default=os.environ.get("MINIMAX_API_KEY", ""),
        help="Optional fallback MiniMax API key (otherwise reads Bearer key from Hey Muse)",
    )
    parser.add_argument(
        "--minimax-cn",
        action="store_true",
        help="Default MiniMax requests to China endpoint (api.minimaxi.com)",
    )
    args = parser.parse_args()

    default_voice = resolve_edge_voice(args.voice, DEFAULT_EDGE_VOICE)
    default_pitch = resolve_pitch(args.pitch, "+0Hz")
    lan_ips = discover_lan_ips()
    primary_ip = lan_ips[0] if lan_ips else "127.0.0.1"

    print("=" * 68)
    print("Hey Muse HK — Unified Cantonese TTS Relay (Edge Neural + MiniMax)")
    print(f"Edge default  : {default_voice} (pitch: {default_pitch})")
    print(f"MiniMax route : {'api.minimaxi.com (CN)' if args.minimax_cn else 'api.minimax.io (Global)'}  (append @cn to model for CN)")
    print("Web Flasher -> Step 3 -> OpenAI / Relay URL:")
    print(f"  http://{primary_ip}:{args.port}/v1/audio/speech  <-- 自動按模型分流")
    print("    * Edge (免費): model=tts-1, voice=zh-HK-HiuGaaiNeural, Key 留空")
    print("    * MiniMax   : model=speech-2.8-turbo (或 speech-2.6-turbo / speech-02-turbo),")
    print("                  voice=Cantonese_CuteGirl (或 GentleLady / PlayfulMan), 貼上 MiniMax Key")
    print(f"Health check  : http://127.0.0.1:{args.port}/health")
    print("Press Ctrl+C to stop.")
    print("=" * 68, flush=True)

    app = create_app(
        default_voice=default_voice,
        default_pitch=default_pitch,
        api_key=args.api_key,
        minimax_key=args.minimax_key,
        default_minimax_cn=args.minimax_cn,
    )
    web.run_app(app, host=args.host, port=args.port, print=None)


if __name__ == "__main__":
    main()
