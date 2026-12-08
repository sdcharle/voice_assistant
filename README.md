# Intercom Voice Assistant

Push-to-talk voice assistant built into an old intercom.

```
 [TALK held] ─► ESP32 ──WiFi, streamed PCM──► Raspberry Pi ("speedy")
                 ▲                              │ faster-whisper  (speech → text)
                 │                              │ OpenRouter LLM  (text → answer)
   speaker ◄── MAX98357A ◄──── reply PCM ───────┘ Piper           (answer → speech)
```

- **Wiring:** [`docs/wiring.svg`](docs/wiring.svg)
- **Firmware:** `firmware/intercom_assistant/` (Arduino sketch, ESP32-S3 or classic ESP32)
- **Server:** `server/` (Python/FastAPI on the Pi)
- **Parts:** Qoroos INMP441 I2S mic (3.3 V only), GODIYMODULES MAX98357A I2S amp (VIN may be printed VDD), 6 Ω intercom speaker

## Controls

| Switch | Behaviour |
|---|---|
| **TALK** (hold) | Rising chirp → speak → release → falling chirp → answer plays. Press again mid-answer to interrupt. |
| **OFF** (latched) | Assistant ignores TALK. The amp stays shut down. |
| **PRIV** (latched) | Private question: the Pi doesn't add it to the conversation history. |

Two low beeps mean an error: no WiFi, server unreachable, or no reply.

## 1. Pi server

Works on a Pi 4 or 5 (64-bit Raspberry Pi OS).

```bash
sudo apt install -y python3-venv
cd ~/voice_assistant/server
python3 -m venv .venv && . .venv/bin/activate
pip install -r requirements.txt

# Piper voice (~60 MB). Browse others at https://rhasspy.github.io/piper-samples/
mkdir -p voices && cd voices

NOTE: you may just need to go to Huggingface yourself to get these files, then scp them over.

wget https://huggingface.co/rhasspy/piper-voices/resolve/main/en/en_US/lessac/medium/en_US-lessac-medium.onnx
wget https://huggingface.co/rhasspy/piper-voices/resolve/main/en/en_US/lessac/medium/en_US-lessac-medium.onnx.json
cd ..

cp .env.example .env   # add your OpenRouter key, pick a model
uvicorn server:app --host 0.0.0.0 --port 8080
```

The first start downloads the Whisper model. Check `http://<pi-ip>:8080/health`.

Test the server without the ESP32, from a laptop:
```bash
sox -d -r 16000 -c 1 -b 16 q.wav          # say something, Ctrl-C
python server/test_client.py --host <pi-ip> q.wav && afplay reply.wav
```

To run it on boot, edit the paths and user in `voice-assistant.service`, then:
`sudo cp voice-assistant.service /etc/systemd/system/ && sudo systemctl enable --now voice-assistant`

**Why faster-whisper and not Cactus?** Cactus targets phones. On a Pi, faster-whisper (CTranslate2, int8) is the most reliable choice. `base.en` transcribes a short request in about 1–3 s on a Pi 5. Use `tiny.en` if you want more speed and can accept more mistakes.

## 2. ESP32 firmware

1. Arduino IDE → Boards Manager → install **esp32 by Espressif, 3.x**.
2. Board: *ESP32S3 Dev Module* (or your board's own entry). On the S3, set **USB CDC On Boot: Enabled** so Serial prints over USB.
3. `cp secrets.h.example secrets.h` and fill in your WiFi details and the Pi's IP.
4. Flash, then open Serial Monitor at 115200. You should hear a two-tone ready chime.

Pins are set in `config.h`. The S3 map matches the diagram. A classic-ESP32 map (for an original FireBeetle) is picked automatically when you compile for that chip.

### Bring-up order (do one piece at a time)
1. **Switches only:** flash, then toggle TALK/OFF/PRIV and watch the Serial Monitor.
2. **Amp + speaker:** you should hear the ready chime at boot.
3. **Mic:** hold TALK and check `recorded N ms` in Serial and `got N.Ns of audio` in the Pi log.
4. **Full loop:** ask it something.

## Tuning
- Mic too quiet or too loud: `MIC_GAIN_SHIFT` in `config.h` (14 = ×4; one step lower doubles it).
- Speaker volume: `VOLUME_PCT`. For more, wire the amp's GAIN pin to GND (12 dB) or to VIN (6 dB, quieter).
- Personality and length: `SYSTEM_PROMPT` in `server/.env`.

## Later
Lights and home control: add tool calls to `ask_llm()` in `server/server.py` (OpenRouter supports OpenAI-style `tools`), and drive spare GPIOs from extra response headers.
