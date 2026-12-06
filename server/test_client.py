"""Test the server without the ESP32.

    python test_client.py question.wav            # send a WAV, play/save the reply
    python test_client.py --host 192.168.1.50 question.wav

Record a question on a laptop with e.g.:
    sox -d -r 16000 -c 1 -b 16 question.wav      (Ctrl-C to stop)
"""

import argparse
import wave

import httpx

ap = argparse.ArgumentParser()
ap.add_argument("wav")
ap.add_argument("--host", default="localhost")
ap.add_argument("--port", type=int, default=8000)
ap.add_argument("--out", default="reply.wav")
ap.add_argument("--private", action="store_true")
args = ap.parse_args()

with wave.open(args.wav) as w:
    if w.getnchannels() != 1 or w.getsampwidth() != 2:
        raise SystemExit("need a mono 16-bit WAV")
    rate, pcm = w.getframerate(), w.readframes(w.getnframes())


def chunks():  # stream it the way the ESP32 does
    for i in range(0, len(pcm), 2048):
        yield pcm[i : i + 2048]


r = httpx.post(
    f"http://{args.host}:{args.port}/talk",
    content=chunks(),
    headers={"X-Sample-Rate": str(rate), "X-Private": "1" if args.private else "0"},
    timeout=90,
)
print("HTTP", r.status_code, "| heard:", r.headers.get("x-transcript"))
if r.status_code == 200:
    with wave.open(args.out, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(int(r.headers["x-sample-rate"]))
        w.writeframes(r.content)
    print("saved", args.out)
