# Server-Side Training-Free Dialect & Elderly Command Matcher

Companion toolkit for **`78/xiaozhi-esp32`**: lets a family enroll custom dialect commands (e.g., `"开灯"` / `"关灯"`) from **1 example recording per command** and match them across another family member's voice and natural speaking pace — with **zero ESP32 firmware changes**.

> **Dependencies:** Core matching and `--backend logmel` require only `numpy` and Python's standard library. `--backend sensevoice` reuses the `funasr` + `torch` stack already deployed on `xiaozhi-esp32-server`.

---

## How It Works

1. **Feature Extraction & Auto-Trimming:** Extracts mid-layer hidden states from frozen `SenseVoiceSmall` (`encoder.encoders[22]`, `[T, 512]`, `0.06s` frame hop — or pure-NumPy Log-Mel fallback). On enrollment clips, leading/trailing silence boundaries are automatically trimmed at the trajectory level (`trim_trajectory_by_wav`) while preserving full encoder acoustic context.
2. **Automatic Background Threshold Calibration:** Scans non-command background speech (`--background-wav`, e.g., ordinary conversation or non-command Silero VAD segments already captured on the server) and sets `threshold = peak_bg + 0.5 * std_bg` (`--bg-sigma-margin 0.5`), requiring zero labeled target-speaker commands.
3. **Multi-Scale Matching & NMS:** Encodes each window with order-preserving arc-length resampling (`ordered_arc_fingerprint`), scans across speaking-rate scales `(0.55, 0.70, 0.85, 1.0, 1.20)`, and deduplicates overlapping hits via Temporal IoU NMS.

---

## Where This Fits in a XiaoZhi Server's Audio Flow

```text
ESP32 Device (Mic -> Opus Encode -> WebSocket / UDP)
  │
  ▼
XiaoZhi Server: Opus Decode (16 kHz PCM) -> Silero VAD (speech chunk boundary)
  │
  ├──► [Standard Dialogue Path] ASR (SenseVoiceSmall) -> LLM -> TTS
  │
  └──► [Custom Dialect Command Bypass]
         1. Extract SenseVoiceSmall layer-22 frames [T, 512]
         2. Calibrate threshold from recent non-command VAD segments
         3. Match against 1-shot family templates via TrainingFreeKWSMatcher
         4. Trigger MCP / Home Assistant directly on hit (skips LLM latency)
```

Minimal server-side integration sketch (reusing VAD chunks and loaded `SenseVoiceSmall`):

```python
import numpy as np
from feature_extractor import SenseVoiceEncoderExtractor, trim_trajectory_by_wav
from matcher import TrainingFreeKWSMatcher, calibrate_background_threshold

extractor = SenseVoiceEncoderExtractor(layer_index=22, device="cpu")  # or "cuda:0"
matcher = TrainingFreeKWSMatcher(output_length=8)

k_traj, k_meta = extractor.extract_wav("enroll_kaideng.wav")
g_traj, g_meta = extractor.extract_wav("enroll_guandeng.wav")
kaideng = trim_trajectory_by_wav(k_traj, "enroll_kaideng.wav", k_meta.frame_hop_sec)[0]
guandeng = trim_trajectory_by_wav(g_traj, "enroll_guandeng.wav", g_meta.frame_hop_sec)[0]
matcher.enroll("开灯", [kaideng])
matcher.enroll("关灯", [guandeng])

win_len = max(6, int(np.median([len(kaideng), len(guandeng)])))  # ~14 frames (~0.84s at 0.06s/frame)

# Reuse recent non-command Silero VAD speech segments for per-home calibration:
bg_scores = matcher.collect_stream_scores(bg_vad_frames, window_length=win_len)
threshold, _ = calibrate_background_threshold(bg_scores, sigma_margin=0.5)

# On each incoming Silero VAD chunk:
hits = matcher.scan_stream(vad_chunk_frames, window_length=win_len, threshold=threshold)
if hits:
    dispatch_home_assistant_intent(hits[0].keyword)
```

---

## Real Family Recording Results (Longyan Dialect, Cross-Gender 1-Shot)

Evaluated directly on uncropped family recordings (`SenseVoiceSmall` layer 22, auto enrollment trimming enabled, background-only calibration on `19.26s` of ordinary male speech, zero target-speaker command tuning):

| Metric | Result |
| :--- | :--- |
| **Test Scenario** | Speaker A (female) 1-shot `"开灯"` / `"关灯"` vs. Speaker B (male) free daily conversation |
| **Conversation Duration** | `130.20s` (`2.17 min`), calibrated threshold `0.6429` (`peak=0.6227 + 0.5*0.0404`) |
| **`"开灯"` Detection** | `9/9` (`100.0%`, `0` missed) |
| **`"关灯"` Detection** | `10/10` (`100.0%`, `0` missed) |
| **Command Confusions (`"开灯"` ↔ `"关灯"`)** | `0` |
| **False Triggers (ordinary conversation)** | `0` (`0.00 / min`) |

> **Reproducible audio pack (hosted outside this repo):** Download the 4 input WAVs, ground-truth JSON, and 19 exported hit crops from [disentangle-acoustic-print Releases (`xiaozhi-longyan-demo-v1`)](https://github.com/leeoisaboy/disentangle-acoustic-print/releases/tag/xiaozhi-longyan-demo-v1).

---

## Quick Start

### 1. Run End-to-End Evaluation on Real Family Recordings
Provide **16 kHz, 16-bit mono PCM WAV** files (matching the server's Opus-decoded PCM stream; e.g., convert phone `.m4a` clips via `ffmpeg -i in.m4a -ac 1 -ar 16000 -sample_fmt s16 out.wav`). Speaker A records one short clip per command (`enroll_kaideng.wav`, `enroll_guandeng.wav`). Speaker B provides a short ordinary speech clip (`ordinary_bg.wav`) for background threshold calibration and a longer conversation recording (`family_conversation.wav`):

- **With `SenseVoiceSmall` encoder features** (recommended, `frame_hop_sec = 0.06s`, `[T, 512]`):
  ```bash
  python scripts/training_free_dialect_kws/eval_conversation.py \
    --backend sensevoice --layer 22 \
    --enroll "开灯:enroll_kaideng.wav" "关灯:enroll_guandeng.wav" \
    --background-wav ordinary_bg.wav \
    --conversation family_conversation.wav \
    --ground-truth scripts/training_free_dialect_kws/family_gt.example.json \
    --export-hits-dir ./detected_hits
  ```
  (Silent enrollment edges are trimmed automatically; pass `--no-trim-enroll` if your clips are already pre-segmented.)

- **With pure-NumPy Log-Mel** (zero PyTorch/FunASR dependency, `frame_hop_sec = 0.02s`, `[T, 48]`):
  ```bash
  python scripts/training_free_dialect_kws/eval_conversation.py \
    --backend logmel \
    --enroll "开灯:enroll_kaideng.wav" "关灯:enroll_guandeng.wav" \
    --background-wav ordinary_bg.wav \
    --conversation family_conversation.wav \
    --ground-truth scripts/training_free_dialect_kws/family_gt.example.json
  ```

See [`family_gt.example.json`](family_gt.example.json) for the JSON timestamp annotation format (`command`, `start_sec`, `end_sec`).

### 2. Run Offline Unit Tests
```bash
pytest scripts/training_free_dialect_kws/test_dialect_cmd.py -v
```

---

## Directory Layout

Keep audio clips and test outputs outside this directory so only source code and documentation are tracked in git (`--export-hits-dir <dir>` writes cropped `hit_XX_<command>_<start>s_<end>s.wav` clips to your chosen output path):

```text
scripts/training_free_dialect_kws/
├── eval_conversation.py     # Real-WAV CLI evaluator & hit WAV exporter
├── feature_extractor.py     # SenseVoiceSmall (layer 22) / Log-Mel extractors + active-span trimming
├── matcher.py               # Pure-NumPy matcher, arc-length alignment, background calibration, NMS
├── test_dialect_cmd.py      # Offline pytest suite (9 unit tests)
├── family_gt.example.json   # Example ground-truth timestamp JSON
└── README.md                # Usage, server integration sketch, and benchmark summary
```

| File | Purpose |
| :--- | :--- |
| [`matcher.py`](matcher.py) | Pure-NumPy KWS core: `SpeakerSubspaceProjector`, $O(T)$ `arc_length_resample`, `ordered_arc_fingerprint`, `calibrate_background_threshold`, `TrainingFreeKWSMatcher` + Temporal IoU NMS |
| [`feature_extractor.py`](feature_extractor.py) | WAV-to-`[T, D]` extractors (`SenseVoiceEncoderExtractor` layer 22, pure-NumPy `LogMelDeltaExtractor`, and `trim_trajectory_by_wav`) |
| [`eval_conversation.py`](eval_conversation.py) | End-to-end WAV evaluator with background-only calibration, duration/recall/confusion/false-trigger reporting, and hit WAV export (`hit_XX_<command>_<start>s_<end>s.wav`) |
| [`test_dialect_cmd.py`](test_dialect_cmd.py) | Zero-download offline unit tests (9 tests covering geometry, fingerprints, background calibration, trajectory trimming, metrics, and CLI validation) |
| [`family_gt.example.json`](family_gt.example.json) | Example ground-truth span annotation JSON |
| [`README.md`](README.md) | Documentation, XiaoZhi server integration sketch, directory layout, and real-recording report |

## Reference

Adapted from [disentangle-acoustic-print](https://github.com/leeoisaboy/disentangle-acoustic-print).
