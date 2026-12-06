"""Intercom voice assistant — Raspberry Pi side.

POST /talk   body: raw 16-bit mono PCM (chunked is fine), header X-Sample-Rate.
             reply: raw 16-bit mono PCM of the spoken answer, header X-Sample-Rate.
             204 if nothing intelligible was said.
POST /reset  forget the conversation.
GET  /health

Pipeline: faster-whisper (speech-to-text) -> OpenRouter (LLM) -> Piper (text-to-speech).
"""

import logging
import os
import threading
import time
from pathlib import Path

import httpx
import numpy as np
from dotenv import load_dotenv
from fastapi import FastAPI, Request, Response
from fastapi.concurrency import run_in_threadpool
from faster_whisper import WhisperModel
from piper import PiperVoice

load_dotenv(Path(__file__).with_name(".env"))

OPENROUTER_API_KEY = os.environ["OPENROUTER_API_KEY"]
LLM_MODEL = os.getenv("LLM_MODEL", "anthropic/claude-haiku-4.5")
WHISPER_MODEL = os.getenv("WHISPER_MODEL", "base.en")
PIPER_VOICE = os.getenv("PIPER_VOICE", str(Path(__file__).with_name("voices") / "en_US-lessac-medium.onnx"))
HISTORY_TURNS = int(os.getenv("HISTORY_TURNS", "6"))
HISTORY_IDLE_RESET_S = int(os.getenv("HISTORY_IDLE_RESET_S", "300"))
SYSTEM_PROMPT = os.getenv(
    "SYSTEM_PROMPT",
    "You are a voice assistant living inside an old house intercom. Your replies are "
    "spoken aloud through a small speaker, so answer in one to three short, plain "
    "sentences. No markdown, lists, emoji, or URLs. Spell out numbers and symbols the "
    "way a person would say them.",
)

logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s")
log = logging.getLogger("assistant")

log.info("loading whisper %s ...", WHISPER_MODEL)
stt = WhisperModel(WHISPER_MODEL, device="cpu", compute_type="int8", cpu_threads=os.cpu_count() or 4)
log.info("loading piper voice %s ...", PIPER_VOICE)
voice = PiperVoice.load(PIPER_VOICE)
TTS_RATE = voice.config.sample_rate

app = FastAPI()
busy = threading.Lock()
history: list[dict] = []
last_turn = 0.0
http = httpx.Client(timeout=45)


def transcribe(pcm: bytes, rate: int) -> str:
    audio = np.frombuffer(pcm, dtype=np.int16).astype(np.float32) / 32768.0
    if rate != 16000:  # whisper wants 16 kHz
        n = int(len(audio) * 16000 / rate)
        audio = np.interp(np.linspace(0, len(audio), n, endpoint=False), np.arange(len(audio)), audio).astype(np.float32)
    segments, _ = stt.transcribe(audio, language="en", beam_size=1, vad_filter=True)
    return " ".join(s.text.strip() for s in segments).strip()


def ask_llm(text: str, private: bool) -> str:
    global history, last_turn
    if time.time() - last_turn > HISTORY_IDLE_RESET_S:
        history = []
    msgs = [{"role": "system", "content": SYSTEM_PROMPT}, *history, {"role": "user", "content": text}]
    r = http.post(
        "https://openrouter.ai/api/v1/chat/completions",
        headers={"Authorization": f"Bearer {OPENROUTER_API_KEY}", "X-Title": "Intercom Assistant"},
        json={"model": LLM_MODEL, "messages": msgs, "max_tokens": 300},
    )
    r.raise_for_status()
    reply = r.json()["choices"][0]["message"]["content"].strip()
    if not private:
        history = (history + [{"role": "user", "content": text}, {"role": "assistant", "content": reply}])[-2 * HISTORY_TURNS:]
        last_turn = time.time()
    return reply


def speak(text: str) -> bytes:
    if hasattr(voice, "synthesize_stream_raw"):  # piper-tts < 1.3
        return b"".join(voice.synthesize_stream_raw(text))
    return b"".join(chunk.audio_int16_bytes for chunk in voice.synthesize(text))  # piper-tts >= 1.3


def pipeline(pcm: bytes, rate: int, private: bool) -> tuple[bytes | None, str, str]:
    with busy:
        t0 = time.time()
        text = transcribe(pcm, rate)
        t1 = time.time()
        log.info("heard (%.1fs): %r", t1 - t0, text)
        if not text:
            return None, "", ""
        try:
            reply = ask_llm(text, private)
        except Exception as e:  # network / API errors should still produce speech
            log.exception("LLM call failed")
            reply = "Sorry, I couldn't reach my brain just now."
        t2 = time.time()
        log.info("reply (%.1fs): %r", t2 - t1, reply)
        audio = speak(reply)
        log.info("tts %.1fs, total %.1fs", time.time() - t2, time.time() - t0)
        return audio, text, reply


@app.post("/talk")
async def talk(request: Request):
    rate = int(request.headers.get("x-sample-rate", "16000"))
    private = request.headers.get("x-private", "0") == "1"
    pcm = await request.body()
    secs = len(pcm) / 2 / rate
    log.info("got %.1fs of audio%s", secs, " (private)" if private else "")
    if secs < 0.3:
        return Response(status_code=204)
    audio, heard, reply = await run_in_threadpool(pipeline, pcm, rate, private)
    if audio is None:
        return Response(status_code=204)
    return Response(
        content=audio,
        media_type="application/octet-stream",
        headers={"X-Sample-Rate": str(TTS_RATE), "X-Transcript": heard[:200].encode("ascii", "ignore").decode()},
    )


@app.post("/reset")
def reset():
    history.clear()
    return {"ok": True}


@app.get("/health")
def health():
    return {"ok": True, "llm": LLM_MODEL, "whisper": WHISPER_MODEL, "tts_rate": TTS_RATE, "history": len(history)}
