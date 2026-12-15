"""End-to-end 1-shot multi-command & long-conversation evaluator for XiaoZhi.

Evaluates a realistic family setup:
  - Speaker A records 1 reference clip per command (e.g. "开灯" and "关灯").
  - Speaker B speaks a longer conversation containing both commands at their usual
    pace mixed with ordinary conversation in between.

Reports:
  - Conversation duration (seconds & minutes)
  - Per-command detection count & recall
  - Command-to-command confusions (e.g. "开灯" predicted as "关灯")
  - False triggers during ordinary conversation (count & false triggers/min)

Usage (real family WAV recordings with background-only calibration):
  python scripts/training_free_dialect_kws/eval_conversation.py \\
    --enroll "开灯:enroll_kaideng.wav" "关灯:enroll_guandeng.wav" \\
    --background-wav ordinary_bg.wav \\
    --conversation family_conv.wav \\
    --ground-truth scripts/training_free_dialect_kws/family_gt.example.json \\
    --backend sensevoice --layer 22
"""

from __future__ import annotations

import argparse
import json
import sys
import wave
from dataclasses import dataclass
from pathlib import Path
from typing import Sequence

import numpy as np

THIS_DIR = Path(__file__).resolve().parent
if str(THIS_DIR) not in sys.path:
    sys.path.insert(0, str(THIS_DIR))

from feature_extractor import build_extractor, trim_trajectory_by_wav
from matcher import (
    KWSMatch,
    SpeakerSubspaceProjector,
    TrainingFreeKWSMatcher,
    calibrate_background_threshold,
)


@dataclass(frozen=True)
class GroundTruthSpan:
    command: str
    start_sec: float
    end_sec: float


def _span_iou(a0: float, a1: float, b0: float, b1: float) -> float:
    inter = max(0.0, min(a1, b1) - max(a0, b0))
    union = max(a1, b1) - min(a0, b0)
    return (inter / union) if union > 0.0 else 0.0


def evaluate_detections(
    hits: Sequence[KWSMatch],
    ground_truth: Sequence[GroundTruthSpan],
    commands: Sequence[str],
    duration_sec: float,
    iou_match_threshold: float = 0.2,
) -> dict:
    """Compare streaming `KWSMatch` detections against ground-truth spans."""
    used_hit_indices: set[int] = set()
    per_command = {cmd: {"total": 0, "detected": 0, "missed": 0} for cmd in commands}
    confusions: list[dict] = []

    for gt in ground_truth:
        per_command.setdefault(gt.command, {"total": 0, "detected": 0, "missed": 0})
        per_command[gt.command]["total"] += 1

        # Find best overlapping hit (via IoU or hit midpoint inside GT span)
        best_idx, best_iou = -1, -1.0
        for idx, h in enumerate(hits):
            if idx in used_hit_indices:
                continue
            iou = _span_iou(h.start_sec, h.end_sec, gt.start_sec, gt.end_sec)
            mid = 0.5 * (h.start_sec + h.end_sec)
            overlaps = iou >= iou_match_threshold or (gt.start_sec <= mid <= gt.end_sec)
            if overlaps and iou > best_iou:
                best_idx, best_iou = idx, iou

        if best_idx == -1:
            per_command[gt.command]["missed"] += 1
            continue

        used_hit_indices.add(best_idx)
        pred = hits[best_idx]
        if pred.keyword == gt.command:
            per_command[gt.command]["detected"] += 1
        else:
            confusions.append(
                {
                    "gold_command": gt.command,
                    "predicted_command": pred.keyword,
                    "gold_span": [gt.start_sec, gt.end_sec],
                    "pred_span": [pred.start_sec, pred.end_sec],
                    "score": round(pred.score, 4),
                }
            )

    false_triggers = [
        {
            "predicted_command": hits[i].keyword,
            "start_sec": hits[i].start_sec,
            "end_sec": hits[i].end_sec,
            "score": round(hits[i].score, 4),
        }
        for i in range(len(hits))
        if i not in used_hit_indices
    ]

    duration_min = max(duration_sec / 60.0, 1e-6)
    return {
        "conversation_duration_sec": round(duration_sec, 2),
        "conversation_duration_min": round(duration_min, 2),
        "per_command": per_command,
        "confusion_count": len(confusions),
        "confusions": confusions,
        "false_trigger_count": len(false_triggers),
        "false_triggers_per_min": round(len(false_triggers) / duration_min, 2),
        "false_triggers": false_triggers,
    }


def _export_hit_wav(src_wav: Path, out_dir: Path, hit: KWSMatch, idx: int) -> Path:
    out_dir.mkdir(parents=True, exist_ok=True)
    safe_kw = "".join(ch if ch.isalnum() or ch in ("-", "_") else "_" for ch in hit.keyword)
    out_path = out_dir / f"hit_{idx:02d}_{safe_kw}_{hit.start_sec:.2f}s_{hit.end_sec:.2f}s.wav"
    with wave.open(str(src_wav), "rb") as rf:
        sr, nch, sw, total = rf.getframerate(), rf.getnchannels(), rf.getsampwidth(), rf.getnframes()
        f0 = max(0, int(round(hit.start_sec * sr)))
        f1 = min(total, max(f0 + 1, int(round(hit.end_sec * sr))))
        rf.setpos(f0)
        raw = rf.readframes(f1 - f0)
    with wave.open(str(out_path), "wb") as wf:
        wf.setnchannels(nch)
        wf.setsampwidth(sw)
        wf.setframerate(sr)
        wf.writeframes(raw)
    return out_path


def _print_report(report: dict) -> None:
    print("\n=== Long-Conversation Evaluation Report ===")
    print(
        f"Conversation duration: {report['conversation_duration_sec']:.2f}s "
        f"({report['conversation_duration_min']:.2f} min)"
    )
    for cmd, stats in report["per_command"].items():
        tot = stats["total"]
        det = stats["detected"]
        rate = (100.0 * det / tot) if tot else 0.0
        print(f"  Command '{cmd}': detected {det}/{tot} ({rate:.1f}%), missed={stats['missed']}")
    print(f"Command confusions: {report['confusion_count']}")
    for c in report["confusions"]:
        print(
            f"  [CONFUSION] gold='{c['gold_command']}' {c['gold_span']} -> "
            f"pred='{c['predicted_command']}' {c['pred_span']} (score={c['score']})"
        )
    print(
        f"False triggers (ordinary conversation): {report['false_trigger_count']} "
        f"({report['false_triggers_per_min']:.2f} / min)"
    )


def _parse_scales(spec: str, parser: argparse.ArgumentParser) -> tuple[float, ...]:
    parts = [p.strip() for p in spec.split(",") if p.strip()]
    if not parts:
        parser.error("--scales must be a comma-separated list of positive numbers")
    parsed: list[float] = []
    for part in parts:
        try:
            val = float(part)
        except ValueError:
            parser.error(f"Invalid scale '{part}' in --scales")
        if val <= 0.0:
            parser.error(f"All values in --scales must be > 0 (got {val})")
        parsed.append(val)
    return tuple(parsed)


def main(argv: Sequence[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Evaluate 1-shot XiaoZhi dialect commands on a long conversation WAV."
    )
    parser.add_argument(
        "--enroll",
        nargs="+",
        required=True,
        help='Pairs of "command:wav_path", e.g. --enroll "开灯:enroll_kaideng.wav" "关灯:enroll_guandeng.wav"',
    )
    parser.add_argument(
        "--conversation",
        required=True,
        help="Path to target speaker long conversation WAV",
    )
    parser.add_argument(
        "--background-wav",
        nargs="+",
        help="Non-command background WAV(s) for automatic threshold calibration (peak_bg + k*std_bg)",
    )
    parser.add_argument(
        "--bg-sigma-margin",
        type=float,
        default=0.5,
        help="Safety margin k in sigma units above background peak (default: 0.5)",
    )
    parser.add_argument(
        "--no-trim-enroll",
        action="store_true",
        help="Disable automatic leading/trailing silence trimming on 16-bit PCM enrollment WAVs",
    )
    parser.add_argument("--ground-truth", help="Optional JSON file with ground-truth timestamps")
    parser.add_argument("--backend", choices=["sensevoice", "logmel"], default="sensevoice")
    parser.add_argument("--model", default="iic/SenseVoiceSmall")
    parser.add_argument("--layer", type=int, default=22)
    parser.add_argument(
        "--scales",
        default="0.55,0.70,0.85,1.0,1.20",
        help="Comma-separated window length scales (default: 0.55,0.70,0.85,1.0,1.20)",
    )
    parser.add_argument("--hop", type=int, default=1, help="Sliding window frame stride (default: 1)")
    parser.add_argument("--device", default="cpu")
    parser.add_argument("--subspace-npz", help="Optional pre-fitted SpeakerSubspaceProjector .npz")
    parser.add_argument("--threshold", type=float, default=None)
    parser.add_argument("--export-hits-dir", help="Optional dir to save cropped hit WAVs")
    args = parser.parse_args(argv)

    if args.background_wav and args.threshold is not None:
        parser.error("Specify either --background-wav or --threshold, not both.")

    if args.bg_sigma_margin < 0.0:
        parser.error("--bg-sigma-margin must be non-negative.")

    if args.hop < 1:
        parser.error("--hop must be >= 1.")

    scales = _parse_scales(args.scales, parser)

    for spec in args.enroll:
        if ":" not in spec:
            parser.error(f"Expected 'command:wav_path' in --enroll, got '{spec}'")

    projector = None
    threshold = args.threshold
    if args.subspace_npz:
        projector, meta = SpeakerSubspaceProjector.load_npz(args.subspace_npz)
        if threshold is None and not args.background_wav and "calibrated_threshold" in meta:
            threshold = float(meta["calibrated_threshold"])

    extractor = build_extractor(
        backend=args.backend, model_name=args.model, layer_index=args.layer, device=args.device
    )
    matcher = TrainingFreeKWSMatcher(output_length=8, projector=projector, resample="arc")

    commands: list[str] = []
    win_lengths: list[int] = []
    enroll_by_cmd: dict[str, list[np.ndarray]] = {}
    trim_enroll = not args.no_trim_enroll
    for spec in args.enroll:
        cmd, wav_path = spec.split(":", 1)
        traj, meta = extractor.extract_wav(wav_path)
        trim_note = ""
        if trim_enroll:
            orig_frames = traj.shape[0]
            traj, trim_s, trim_e = trim_trajectory_by_wav(traj, wav_path, meta.frame_hop_sec)
            trim_note = f" [active {trim_s:.2f}s..{trim_e:.2f}s, {orig_frames}->{traj.shape[0]} frames]"
        print(
            f"Enrolled '{cmd}' from {wav_path}{trim_note} -> "
            f"shape={traj.shape}, hop={meta.frame_hop_sec}s, layer={meta.layer}"
        )
        enroll_by_cmd.setdefault(cmd, []).append(traj)
        win_lengths.append(traj.shape[0])

    for cmd, trajs in enroll_by_cmd.items():
        matcher.enroll(cmd, trajs)
        commands.append(cmd)

    win_len = max(6, int(np.median(win_lengths)))

    if args.background_wav:
        bg_score_chunks: list[np.ndarray] = []
        bg_total_sec = 0.0
        for bg_path in args.background_wav:
            bg_traj, bg_meta = extractor.extract_wav(bg_path)
            bg_total_sec += bg_meta.duration_sec
            scores = matcher.collect_stream_scores(
                bg_traj, window_length=win_len, scales=scales, hop=args.hop
            )
            if scores.size > 0:
                bg_score_chunks.append(scores)
        if not bg_score_chunks:
            raise ValueError(
                "Background audio is shorter than the minimum sliding window; "
                "cannot calibrate background threshold."
            )
        all_bg_scores = np.concatenate(bg_score_chunks)
        threshold, bg_stats = calibrate_background_threshold(
            all_bg_scores, sigma_margin=args.bg_sigma_margin
        )
        print(
            f"\n[Background Calibration] clips={len(args.background_wav)}, "
            f"duration={bg_total_sec:.2f}s, mean={bg_stats['mean']:.4f}, "
            f"std={bg_stats['std']:.4f}, p99={bg_stats['p99']:.4f}, "
            f"peak={bg_stats['peak']:.4f}, sigma_margin={args.bg_sigma_margin:.2f} "
            f"(+{bg_stats['margin']:.4f}) -> threshold={threshold:.4f}"
        )
    elif threshold is None:
        threshold = 0.65 if args.backend == "sensevoice" else 0.72
        print(
            f"\n[Threshold Fallback] Using default threshold={threshold:.4f} "
            "(pass --background-wav for background-only threshold calibration)."
        )

    conv_path = Path(args.conversation)
    conv_traj, conv_meta = extractor.extract_wav(conv_path)
    hits = matcher.scan_stream(
        conv_traj,
        window_length=win_len,
        scales=scales,
        hop=args.hop,
        threshold=threshold,
        frame_hop_sec=conv_meta.frame_hop_sec,
    )
    print(
        f"\nScanned {conv_path} (duration={conv_meta.duration_sec:.2f}s, "
        f"shape={conv_meta.shape}, threshold={threshold:.4f}) -> {len(hits)} hit(s)"
    )
    for idx, h in enumerate(hits):
        print(
            f"  [{idx}] '{h.keyword}' time=[{h.start_sec:.2f}s, {h.end_sec:.2f}s) "
            f"frames=[{h.start_frame}, {h.end_frame}) score={h.score:.4f}"
        )
        if args.export_hits_dir:
            saved = _export_hit_wav(conv_path, Path(args.export_hits_dir), h, idx)
            print(f"      -> Saved hit crop: {saved}")

    if args.ground_truth:
        raw_gt = json.loads(Path(args.ground_truth).read_text(encoding="utf-8"))
        gt_spans = [
            GroundTruthSpan(item["command"], float(item["start_sec"]), float(item["end_sec"]))
            for item in raw_gt
        ]
        report = evaluate_detections(hits, gt_spans, commands, duration_sec=conv_meta.duration_sec)
        _print_report(report)

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
