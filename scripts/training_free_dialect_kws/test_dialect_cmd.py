import sys
import wave
from pathlib import Path

import numpy as np

THIS_DIR = Path(__file__).resolve().parent
if str(THIS_DIR) not in sys.path:
    sys.path.insert(0, str(THIS_DIR))

from eval_conversation import GroundTruthSpan, evaluate_detections, main as eval_main
from feature_extractor import LogMelDeltaExtractor, trim_trajectory_by_wav
from matcher import (
    KWSMatch,
    SpeakerSubspaceProjector,
    TrainingFreeKWSMatcher,
    arc_length_resample,
    calibrate_background_threshold,
    ordered_arc_fingerprint,
    temporal_iou,
)


def test_arc_length_resample_speed_invariance() -> None:
    t = np.linspace(0.0, 1.0, 40)
    curve = np.stack([np.sin(2 * np.pi * t), np.cos(2 * np.pi * t)], axis=1)
    warped_t = t ** 1.8
    warped = np.stack([np.sin(2 * np.pi * warped_t), np.cos(2 * np.pi * warped_t)], axis=1)

    a = arc_length_resample(curve, 12)
    b = arc_length_resample(warped, 12)
    assert np.allclose(a, b, atol=0.06)


def test_speaker_projector_removes_speaker_shift() -> None:
    rng = np.random.default_rng(7)
    base = rng.normal(size=(20, 12))
    spk_a = np.ones((1, 12)) * 3.0
    spk_b = np.ones((1, 12)) * -3.0
    proj = SpeakerSubspaceProjector.fit([base + spk_a, base + spk_b], ["A", "B"], rank=1)

    out_a = proj.transform(base + spk_a)
    out_b = proj.transform(base + spk_b)
    assert np.allclose(out_a, out_b, atol=1e-6)


def test_streaming_scan_nms_deduplicates_hits() -> None:
    rng = np.random.default_rng(11)
    dim = 12
    kw = np.sin(np.linspace(0.0, 4.0, 20)[:, None] + np.arange(dim)[None, :] * 0.4)
    matcher = TrainingFreeKWSMatcher(output_length=8)
    matcher.enroll("wake_word", [kw])

    stream = 0.05 * rng.normal(size=(80, dim))
    stream[25:45] = kw
    hits = matcher.scan_stream(stream, window_length=20, threshold=0.75, iou_threshold=0.4)
    assert len(hits) == 1
    assert hits[0].keyword == "wake_word"
    assert temporal_iou(hits[0].start_frame, hits[0].end_frame, 25, 45) > 0.6


def test_logmel_wav_extractor_real_pcm_wav(tmp_path: Path) -> None:
    wav_path = tmp_path / "tone.wav"
    sr = 16000
    t = np.linspace(0.0, 1.0, sr, endpoint=False)
    pcm = (0.4 * np.sin(2.0 * np.pi * 440.0 * t) * 32767.0).astype(np.int16)
    with wave.open(str(wav_path), "wb") as wf:
        wf.setnchannels(1)
        wf.setsampwidth(2)
        wf.setframerate(sr)
        wf.writeframes(pcm.tobytes())

    extractor = LogMelDeltaExtractor(n_mels=24, hop_sec=0.02)
    traj, meta = extractor.extract_wav(wav_path)
    assert traj.ndim == 2 and traj.shape[1] == 48 and traj.shape[0] >= 45
    assert meta.frame_hop_sec == 0.02
    assert meta.sample_rate == 16000
    assert np.all(np.isfinite(traj))


def test_evaluate_detections_reports_recalls_confusions_and_false_triggers() -> None:
    gt = [
        GroundTruthSpan("开灯", 10.0, 11.0),
        GroundTruthSpan("开灯", 30.0, 31.0),
        GroundTruthSpan("关灯", 50.0, 51.0),
        GroundTruthSpan("关灯", 70.0, 71.0),
    ]
    hits = [
        KWSMatch("开灯", 0.91, 167, 183, 10.02, 10.98),  # correct hit
        KWSMatch("关灯", 0.87, 500, 517, 30.00, 31.02),  # confusion: 开灯 -> 关灯
        KWSMatch("关灯", 0.92, 833, 850, 49.98, 51.00),  # correct hit
        KWSMatch("开灯", 0.86, 1500, 1516, 90.00, 90.96),  # false trigger in chatter
    ]
    report = evaluate_detections(hits, gt, ["开灯", "关灯"], duration_sec=120.0)
    assert report["conversation_duration_sec"] == 120.0
    assert report["per_command"]["开灯"] == {"total": 2, "detected": 1, "missed": 0}
    assert report["per_command"]["关灯"] == {"total": 2, "detected": 1, "missed": 1}
    assert report["confusion_count"] == 1
    assert report["confusions"][0]["gold_command"] == "开灯"
    assert report["confusions"][0]["predicted_command"] == "关灯"
    assert report["false_trigger_count"] == 1
    assert report["false_triggers_per_min"] == 0.5


def test_ordered_arc_fingerprint_is_unit_norm_and_order_sensitive() -> None:
    t = np.linspace(0.0, 1.0, 8)
    seg_a = np.stack([np.ones(6) * (v + 1.0) for v in t], axis=0)
    seg_b = np.stack([np.sin(np.arange(6) + v * 3.0) for v in t], axis=0)
    ab = np.concatenate([seg_a, seg_b], axis=0)
    ba = np.concatenate([seg_b, seg_a], axis=0)

    fp_ab = ordered_arc_fingerprint(ab, output_length=8)
    fp_ba = ordered_arc_fingerprint(ba, output_length=8)
    assert np.isclose(np.linalg.norm(fp_ab), 1.0, atol=1e-6)
    assert np.isclose(np.linalg.norm(fp_ba), 1.0, atol=1e-6)
    assert float(np.dot(fp_ab, fp_ba)) < 0.85

    matcher = TrainingFreeKWSMatcher(output_length=8)
    matcher.enroll("cmd", [ab])
    assert matcher.match_utterance(ab)[0][1] > 0.99


def test_calibrate_background_threshold_and_collect_stream_scores() -> None:
    rng = np.random.default_rng(19)
    dim = 10
    kw = np.sin(np.linspace(0.0, 3.0, 14)[:, None] + np.arange(dim)[None, :] * 0.3)
    bg_stream = 0.08 * rng.normal(size=(60, dim))

    matcher = TrainingFreeKWSMatcher(output_length=8)
    matcher.enroll("cmd", [kw])
    scores = matcher.collect_stream_scores(
        bg_stream, window_length=14, scales=(0.55, 0.70, 0.85, 1.0, 1.20), hop=1
    )
    assert scores.ndim == 1 and scores.size > 0

    thr, stats = calibrate_background_threshold(scores, sigma_margin=0.5)
    assert np.isclose(thr, stats["peak"] + 0.5 * stats["std"])
    assert set(stats.keys()) >= {"count", "mean", "std", "p95", "p99", "peak", "sigma_margin", "margin", "threshold"}
    # Strictly above background peak -> scan_stream yields 0 hits on the same background stream
    assert matcher.scan_stream(bg_stream, window_length=14, threshold=thr, hop=1) == []


def test_trim_trajectory_by_wav_strips_silent_boundary_frames(tmp_path: Path) -> None:
    src = tmp_path / "padded.wav"
    sr = 16000
    silence = np.zeros(int(0.4 * sr), dtype=np.float32)
    t = np.linspace(0.0, 0.5, int(0.5 * sr), endpoint=False, dtype=np.float32)
    tone = 0.5 * np.sin(2.0 * np.pi * 440.0 * t)
    wav = np.concatenate([silence, tone, silence])
    pcm16 = np.clip(np.round(wav * 32767.0), -32768, 32767).astype(np.int16)
    with wave.open(str(src), "wb") as wf:
        wf.setnchannels(1)
        wf.setsampwidth(2)
        wf.setframerate(sr)
        wf.writeframes(pcm16.tobytes())

    traj = np.arange(65 * 8, dtype=np.float64).reshape(65, 8)
    trimmed, trim_s, trim_e = trim_trajectory_by_wav(traj, src, frame_hop_sec=0.02)
    assert 0.34 <= trim_s <= 0.42
    assert 0.88 <= trim_e <= 0.96
    assert 22 <= trimmed.shape[0] <= 30
    assert trimmed.shape[1] == 8


def test_eval_conversation_cli_rejects_incomplete_or_conflicting_args() -> None:
    import pytest

    invalid_cases = [
        ["--enroll", "开灯:a.wav"],
        ["--conversation", "conv.wav"],
        ["--enroll", "开灯:a.wav", "--conversation", "c.wav", "--background-wav", "bg.wav", "--threshold", "0.6"],
        ["--enroll", "开灯:a.wav", "--conversation", "c.wav", "--bg-sigma-margin", "-0.1"],
        ["--enroll", "missing_colon_spec", "--conversation", "c.wav"],
    ]
    for argv in invalid_cases:
        with pytest.raises(SystemExit) as exc_info:
            eval_main(argv)
        assert exc_info.value.code == 2
