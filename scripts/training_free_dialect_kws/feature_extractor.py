"""Decoupled WAV-to-trajectory feature extractors and silence trimmer for XiaoZhi dialect KWS.

Supports two backends:
  1. `sensevoice` (recommended): Reuses `iic/SenseVoiceSmall` (commonly deployed in
     `xiaozhi-esp32-server`), extracting encoder hidden states `[T, 512]` at mid-layer
     `layer_index=22` (`frame_hop_sec = 0.06s`, after slicing off the 4 prompt tokens).
     Lazy-imports `torch` and `funasr`.
  2. `logmel` (zero-dependency fallback): Pure-NumPy + stdlib `wave` 24-band
     Log-Mel + delta features `[T, 48]` at `frame_hop_sec = 0.02s`.

Also includes pure-NumPy active-speech span detection and trajectory slicing
(`detect_active_speech_span`, `trim_trajectory_by_wav`) so the encoder sees full
acoustic context before inactive boundary frames are trimmed.
"""

from __future__ import annotations

import wave
from dataclasses import dataclass
from pathlib import Path
from typing import Any

import numpy as np


@dataclass(frozen=True)
class ExtractionMeta:
    """Metadata describing an extracted `[T, D]` frame trajectory."""

    backend: str
    layer: str
    frame_hop_sec: float
    sample_rate: int
    shape: tuple[int, int]
    duration_sec: float


def _read_pcm16_wav(wav_path: str | Path) -> tuple[np.ndarray, int]:
    """Read a PCM WAV file via stdlib `wave` and return mono float32 waveform in [-1, 1]."""
    with wave.open(str(wav_path), "rb") as wf:
        sr = wf.getframerate()
        nch = wf.getnchannels()
        sw = wf.getsampwidth()
        n_frames = wf.getnframes()
        raw = wf.readframes(n_frames)
    if sw != 2:
        raise ValueError(f"Only 16-bit PCM WAV is supported by pure-NumPy reader (got sample width={sw})")
    samples = np.frombuffer(raw, dtype=np.int16).astype(np.float32) / 32768.0
    if nch > 1:
        samples = samples.reshape(-1, nch).mean(axis=1)
    return samples, sr


def detect_active_speech_span(
    samples: np.ndarray,
    sr: int,
    frame_ms: float = 20.0,
    top_db: float = 20.0,
    pad_sec: float = 0.02,
    min_duration_sec: float = 0.25,
) -> tuple[float, float]:
    """Return `(start_sec, end_sec)` of active speech via short-time RMS energy."""
    arr = np.asarray(samples, dtype=np.float32).reshape(-1)
    total = len(arr)
    if total == 0 or sr <= 0:
        return 0.0, 0.0
    full_dur = total / float(sr)
    frame_len = max(16, int(round(sr * (frame_ms / 1000.0))))
    hop_len = max(8, frame_len // 2)
    if total < frame_len:
        return 0.0, full_dur

    n_frames = 1 + (total - frame_len) // hop_len
    idx = np.arange(frame_len)[None, :] + np.arange(n_frames)[:, None] * hop_len
    rms = np.sqrt(np.mean(arr[idx] ** 2, axis=1) + 1e-12)
    max_rms = float(rms.max())
    if max_rms <= 1e-8:
        return 0.0, full_dur

    ref_thresh = max_rms * (10.0 ** (-top_db / 20.0))
    active = np.flatnonzero(rms >= ref_thresh)
    if active.size == 0:
        return 0.0, full_dur

    pad_samples = int(round(pad_sec * sr))
    start_sample = max(0, int(active[0]) * hop_len - pad_samples)
    end_sample = min(total, int(active[-1]) * hop_len + frame_len + pad_samples)
    if (end_sample - start_sample) / float(sr) < min_duration_sec:
        return 0.0, full_dur
    return start_sample / float(sr), end_sample / float(sr)


def trim_trajectory_by_wav(
    traj: np.ndarray,
    wav_path: str | Path,
    frame_hop_sec: float,
    top_db: float = 20.0,
    pad_sec: float = 0.02,
) -> tuple[np.ndarray, float, float]:
    """Slice a `[T, D]` feature trajectory to the WAV's active speech boundaries."""
    if len(traj) < 2 or frame_hop_sec <= 0.0:
        return traj, 0.0, max(0.0, len(traj) * frame_hop_sec)
    samples, sr = _read_pcm16_wav(wav_path)
    start_sec, end_sec = detect_active_speech_span(samples, sr, top_db=top_db, pad_sec=pad_sec)
    f0 = max(0, min(len(traj), int(round(start_sec / frame_hop_sec))))
    f1 = max(0, min(len(traj), int(round(end_sec / frame_hop_sec))))
    if f1 - f0 < 2:
        return traj, 0.0, len(traj) * frame_hop_sec
    return traj[f0:f1], round(f0 * frame_hop_sec, 4), round(f1 * frame_hop_sec, 4)


def _hz_to_mel(hz: np.ndarray) -> np.ndarray:
    return 2595.0 * np.log10(1.0 + hz / 700.0)


def _mel_to_hz(mel: np.ndarray) -> np.ndarray:
    return 700.0 * (10.0 ** (mel / 2595.0) - 1.0)


def _mel_filterbank(sr: int, n_fft: int, n_mels: int = 24) -> np.ndarray:
    low_mel = _hz_to_mel(np.array([60.0]))[0]
    high_mel = _hz_to_mel(np.array([sr * 0.48]))[0]
    mel_pts = np.linspace(low_mel, high_mel, n_mels + 2)
    hz_pts = _mel_to_hz(mel_pts)
    bins = np.floor((n_fft + 1) * hz_pts / sr).astype(int)
    fbank = np.zeros((n_mels, n_fft // 2 + 1), dtype=np.float64)
    for m in range(1, n_mels + 1):
        left, center, right = bins[m - 1], bins[m], bins[m + 1]
        if center > left:
            for k in range(left, center):
                fbank[m - 1, k] = (k - left) / float(center - left)
        if right > center:
            for k in range(center, right):
                fbank[m - 1, k] = (right - k) / float(right - center)
    return fbank


class LogMelDeltaExtractor:
    """Pure-NumPy + stdlib `wave` fallback extractor producing `[T, 2 * n_mels]` trajectories."""

    def __init__(self, n_mels: int = 24, win_sec: float = 0.025, hop_sec: float = 0.02) -> None:
        self.n_mels = n_mels
        self.win_sec = win_sec
        self.frame_hop_sec = hop_sec

    def extract_wav(self, wav_path: str | Path) -> tuple[np.ndarray, ExtractionMeta]:
        wav, sr = _read_pcm16_wav(wav_path)
        duration_sec = len(wav) / float(sr)
        win_len = max(16, int(round(self.win_sec * sr)))
        hop_len = max(8, int(round(self.frame_hop_sec * sr)))
        n_fft = 1 << (win_len - 1).bit_length()
        if len(wav) < win_len:
            wav = np.pad(wav, (0, win_len - len(wav)))

        n_frames = 1 + max(0, (len(wav) - win_len) // hop_len)
        idx = np.arange(win_len)[None, :] + np.arange(n_frames)[:, None] * hop_len
        frames = wav[idx] * np.hanning(win_len)[None, :]
        power = (np.abs(np.fft.rfft(frames, n=n_fft)) ** 2) / float(n_fft)
        fbank = _mel_filterbank(sr, n_fft, self.n_mels)
        log_mel = np.log(np.maximum(power @ fbank.T, 1e-8))
        # Utterance CMVN + first-order temporal delta
        log_mel = (log_mel - log_mel.mean(axis=0, keepdims=True)) / np.maximum(
            log_mel.std(axis=0, keepdims=True), 1e-6
        )
        delta = np.vstack([np.zeros((1, self.n_mels)), np.diff(log_mel, axis=0)])
        traj = np.concatenate([log_mel, delta], axis=1).astype(np.float64)
        if len(traj) < 2:
            traj = np.repeat(traj, 2, axis=0)
        meta = ExtractionMeta(
            backend="logmel (pure-numpy)",
            layer=f"logmel_{self.n_mels}+delta",
            frame_hop_sec=self.frame_hop_sec,
            sample_rate=sr,
            shape=(int(traj.shape[0]), int(traj.shape[1])),
            duration_sec=round(duration_sec, 4),
        )
        return traj, meta


class SenseVoiceEncoderExtractor:
    """Frozen `iic/SenseVoiceSmall` encoder extractor (`[T, 512]`, `frame_hop_sec=0.06s`)."""

    PREFIX_TOKENS = 4

    def __init__(
        self,
        model_name: str = "iic/SenseVoiceSmall",
        layer_index: int = 22,
        device: str = "cpu",
    ) -> None:
        import torch  # type: ignore
        from funasr import AutoModel  # type: ignore

        self._torch = torch
        self.model_name = model_name
        self.layer_index = layer_index
        self.auto_model = AutoModel(model=model_name, device=device, disable_update=True)
        self.model = self.auto_model.model
        self.model.eval()
        self.kwargs: dict[str, Any] = self.auto_model.kwargs
        self.frontend = self.kwargs.get("frontend")
        self.tokenizer = self.kwargs.get("tokenizer")
        self.device = self.kwargs.get("device", device)

        frame_shift_ms = float(getattr(self.frontend, "frame_shift", 10.0))
        lfr_n = int(getattr(self.frontend, "lfr_n", 6))
        self.frame_hop_sec = (frame_shift_ms / 1000.0) * lfr_n
        self.sample_rate = int(getattr(self.frontend, "fs", 16000))

    def extract_wav(self, wav_path: str | Path, language: str = "auto") -> tuple[np.ndarray, ExtractionMeta]:
        from funasr.utils.load_utils import extract_fbank, load_audio_text_image_video  # type: ignore

        audio_list = load_audio_text_image_video(
            str(wav_path),
            fs=self.sample_rate,
            audio_fs=self.sample_rate,
            data_type="sound",
            tokenizer=self.tokenizer,
        )
        speech, speech_lengths = extract_fbank(
            audio_list, data_type="sound", frontend=self.frontend
        )
        speech = speech.to(device=self.device)
        speech_lengths = speech_lengths.to(device=self.device)

        if hasattr(self.model, "embed") and hasattr(self.model, "lid_dict"):
            lid = self.model.lid_dict.get(language, 0)
            lang_q = self.model.embed(
                self._torch.LongTensor([[lid]]).to(speech.device)
            ).repeat(speech.size(0), 1, 1)
            tn_id = self.model.textnorm_dict["woitn"]
            tn_q = self.model.embed(
                self._torch.LongTensor([[tn_id]]).to(speech.device)
            ).repeat(speech.size(0), 1, 1)
            speech = self._torch.cat((tn_q, speech), dim=1)
            speech_lengths = speech_lengths + 1
            emo_q = self.model.embed(
                self._torch.LongTensor([[1, 2]]).to(speech.device)
            ).repeat(speech.size(0), 1, 1)
            speech = self._torch.cat((self._torch.cat((lang_q, emo_q), dim=1), speech), dim=1)
            speech_lengths = speech_lengths + 3

        captured: list[Any] = []
        hook_handle = None
        layer_label = "encoder_out (final)"
        if self.layer_index != -1:
            blocks = getattr(self.model.encoder, "encoders", None)
            if blocks is None or not (-len(blocks) <= self.layer_index < len(blocks)):
                raise IndexError(f"layer_index={self.layer_index} out of range for encoder.encoders")
            layer_label = f"encoder.encoders[{self.layer_index}]"

            def _hook(_m: Any, _i: Any, out: Any) -> None:
                ten = out[0] if isinstance(out, tuple) else out
                captured.append(ten.detach().cpu())

            hook_handle = blocks[self.layer_index].register_forward_hook(_hook)

        try:
            with self._torch.no_grad():
                enc_out, enc_lens = self.model.encoder(speech, speech_lengths)
                if isinstance(enc_out, tuple):
                    enc_out = enc_out[0]
        finally:
            if hook_handle is not None:
                hook_handle.remove()

        hidden = captured[0] if captured else enc_out.detach().cpu()
        valid_len = int(enc_lens[0].item()) if enc_lens is not None else int(hidden.shape[1])
        prefix = self.PREFIX_TOKENS if hasattr(self.model, "lid_dict") else 0
        traj = hidden[0, prefix:valid_len, :].numpy().astype(np.float64)
        meta = ExtractionMeta(
            backend=self.model_name,
            layer=layer_label,
            frame_hop_sec=self.frame_hop_sec,
            sample_rate=self.sample_rate,
            shape=(int(traj.shape[0]), int(traj.shape[1])),
            duration_sec=round(traj.shape[0] * self.frame_hop_sec, 4),
        )
        return traj, meta


def build_extractor(
    backend: str = "sensevoice",
    model_name: str = "iic/SenseVoiceSmall",
    layer_index: int = 22,
    device: str = "cpu",
) -> LogMelDeltaExtractor | SenseVoiceEncoderExtractor:
    """Construct the selected WAV-to-trajectory feature extractor."""
    if backend == "sensevoice":
        return SenseVoiceEncoderExtractor(
            model_name=model_name, layer_index=layer_index, device=device
        )
    if backend == "logmel":
        return LogMelDeltaExtractor()
    raise ValueError(f"Unknown backend '{backend}'; choose 'sensevoice' or 'logmel'")
