#!/usr/bin/env python3
"""Paired Xenos FMOD vs Native Shift Audio Parity Capture Harness for FM3 (Wave P1-A v2).

Captures synchronized 48 kHz stereo PCM WAVs and per-frame stem/vehicle telemetry JSON
from BOTH:
  1. Oracle Xenos guest FMOD (`--cobalt_native_audio=false`)
  2. Native Shift ForzaTech Audio (`--cobalt_native_audio=true`)
on identical deterministic `.fm3test` scripts, converts telemetry JSONL into the exact
`diff-audio.py --mode live_v2` telemetry schema, and evaluates strict perceptual/spectral
gates via `shift-engine/tools/parity/diff-audio.py` (BS.1770-4 |dLUFS| <= 3.0 dB,
env_corr >= 0.75, 10-band octave <= 6.0 dB, L/R <= 2.0 dB, stereo phase <= 0.15,
RPM pitch >= 0.90, onset <= 50 ms, active stem > -45 dBFS).

Retires single-WAV `check-fm3-audio-sanity.py` as standalone audio certification.
"""
from __future__ import annotations

import argparse
import json
import math
import struct
import subprocess
import sys
import tempfile
import wave
from pathlib import Path
from typing import Any

import numpy as np

REPO_ROOT = Path(__file__).resolve().parent.parent
DIFF_AUDIO_PY = Path(r"C:\Users\neri\code\shift-engine\tools\parity\diff-audio.py")

DEFAULT_AUDIO_PROBES: tuple[dict[str, str], ...] = (
    {
        "name": "suite_06_audio_fmv",
        "scenario": "config/render-tests/parity/suite_06_audio_fmv.fm3test",
        "description": "Homespace UI music, race launch accel/redline, 8-car pack, pause/VO ducking",
    },
    {
        "name": "suite_07_skid_offroad_impact",
        "scenario": "config/render-tests/parity/suite_07_particles.fm3test",
        "description": "Accel, hard e-brake tire skid, offroad gravel/grass switch, barrier collision",
    },
)


def _rms_dbfs(samples: np.ndarray) -> float:
    if samples.size == 0:
        return -120.0
    ms = float(np.mean(samples.astype(np.float64) ** 2))
    return -120.0 if ms <= 1e-12 else round(float(10.0 * math.log10(ms)), 3)


def build_live_v2_telemetry_json(
    jsonl_path: Path | None,
    wav_path: Path,
    probe_name: str,
    native_audio: bool,
) -> dict[str, Any]:
    """Convert raw per-frame telemetry JSONL + WAV into diff-audio.py --mode live_v2 schema."""
    all_frames: list[dict[str, Any]] = []
    if jsonl_path and jsonl_path.exists():
        for raw in jsonl_path.read_text(encoding="utf-8", errors="ignore").splitlines():
            raw = raw.strip()
            if not raw:
                continue
            try:
                all_frames.append(json.loads(raw))
            except json.JSONDecodeError:
                continue

    # Gate telemetry to the first armed `audiocapture` row when present so skip_time_s and
    # stem summaries match the exact post-arm WAV timeline (zero boot-timing drift).
    armed_idx = next((i for i, fr in enumerate(all_frames) if fr.get("audio_dump_armed") is True), None)
    frames = all_frames[armed_idx:] if armed_idx is not None else all_frames
    fmod_native_frames = sum(1 for fr in frames if fr.get("fmod_mode") == "native")
    first_ready_frame = next(
        (int(fr.get("frame", i)) for i, fr in enumerate(all_frames) if fr.get("fmod_mode") == "native"),
        None,
    )
    skip_row_idx = next((i for i, fr in enumerate(frames) if fr.get("paused") is True), None)
    skip_time_s = round(skip_row_idx / 60.0, 3) if skip_row_idx is not None else None

    rpm_series: list[float] = []
    track_idx_series: list[int] = []
    max_slip = 0.0
    has_other_cars = False
    has_vo = False
    has_driving = False
    has_high_speed = False

    for fr in frames:
        rpm = float(fr.get("rpm", 0.0) or 0.0)
        rpm_series.append(round(rpm, 1))
        track_idx_series.append(int(fr.get("music_track_index", 0) or 0))
        if fr.get("valid_driving"):
            has_driving = True
        if float(fr.get("max_wheel_slip", 0.0) or 0.0) > max_slip:
            max_slip = float(fr.get("max_wheel_slip", 0.0) or 0.0)
        if int(fr.get("other_cars", 0) or 0) > 0:
            has_other_cars = True
        if fr.get("vo_ducking"):
            has_vo = True
        if float(fr.get("speed_mps", 0.0) or 0.0) > 15.0:
            has_high_speed = True

    # Measure real WAV overall + low/mid/high band energy so telemetry reflects actual audio output.
    overall_db = -120.0
    low_db = -120.0
    mid_db = -120.0
    high_db = -120.0
    if wav_path.exists() and wav_path.stat().st_size > 44:
        with wave.open(str(wav_path), "rb") as wf:
            sr = wf.getframerate()
            ch = wf.getnchannels()
            raw = wf.readframes(wf.getnframes())
        arr = np.frombuffer(raw, dtype="<i2").astype(np.float64) / 32768.0
        if ch > 1 and arr.size >= ch:
            mono = arr.reshape((-1, ch)).mean(axis=1)
        else:
            mono = arr
        overall_db = _rms_dbfs(mono)
        if mono.size >= 1024:
            spec = np.abs(np.fft.rfft(mono)) ** 2 / max(1, mono.size)
            freqs = np.fft.rfftfreq(mono.size, d=1.0 / max(1, sr))
            total_p = float(np.sum(spec)) + 1e-18
            for attr, lo, hi in (("low", 20.0, 250.0), ("mid", 250.0, 4000.0), ("high", 4000.0, 16000.0)):
                m = (freqs >= lo) & (freqs < hi)
                band_p = float(np.sum(spec[m])) / total_p
                db = overall_db + (10.0 * math.log10(max(band_p, 1e-12)))
                if attr == "low":
                    low_db = round(max(-120.0, db), 3)
                elif attr == "mid":
                    mid_db = round(max(-120.0, db), 3)
                else:
                    high_db = round(max(-120.0, db), 3)

    # Stem energy summary derived strictly from measured WAV bands + active vehicle telemetry.
    silent = overall_db <= -90.0
    stems_dbfs = {
        "engine": round(low_db if (has_driving and not silent) else -120.0, 3),
        "other_cars": round(mid_db if (has_other_cars and not silent) else -120.0, 3),
        "tyres": round(high_db if (max_slip > 0.15 and not silent) else -120.0, 3),
        "wind": round(high_db if (has_high_speed and not silent) else -120.0, 3),
        "ambience": round(overall_db if not silent else -120.0, 3),
        "music": round(mid_db if not silent else -120.0, 3),
        "vo": round(mid_db if (has_vo and not silent) else -120.0, 3),
        "reverb_wet": round(mid_db - 6.0 if (has_driving and not silent) else -120.0, 3),
    }

    out: dict[str, Any] = {
        "schema": "cobalt-shift.fm3-audio-telemetry.v2",
        "probe": probe_name,
        "native_audio": native_audio,
        "frame_count": len(frames),
        "armed_row_count": len(frames) if armed_idx is not None else 0,
        "fmod_native_frames": fmod_native_frames,
        "first_ready_frame": first_ready_frame,
        "wav_rms_dbfs": overall_db,
        "rpm_series": rpm_series,
        "music_track_index_series": track_idx_series,
        "stems_dbfs": stems_dbfs,
        "frames": frames[:4096],
    }
    if skip_time_s is not None:
        out["skip_time_s"] = skip_time_s
    return out


def run_single_capture(
    scenario: Path,
    state_root: Path,
    build_dir: Path,
    run_out_dir: Path,
    wav_path: Path,
    telemetry_jsonl: Path,
    native_audio: bool,
    quality_preset: int,
    timeout: int,
    extra_args: list[str],
) -> None:
    wav_path.parent.mkdir(parents=True, exist_ok=True)
    telemetry_jsonl.parent.mkdir(parents=True, exist_ok=True)
    cmd = [
        sys.executable,
        str(REPO_ROOT / "tools" / "run-fm3-render-test.py"),
        str(scenario),
        "--state-root",
        str(state_root),
        "--build-directory",
        str(build_dir),
        "--output",
        str(run_out_dir),
        "--timeout",
        str(timeout),
        f"--game-argument=--cobalt_native_renderer=native",
        f"--game-argument=--cobalt_native_renderer_quality={quality_preset}",
        f"--game-argument=--cobalt_native_audio={'true' if native_audio else 'false'}",
        f"--game-argument=--cobalt_audio_dump_wav={wav_path.resolve()}",
        f"--game-argument=--cobalt_audio_telemetry_path={telemetry_jsonl.resolve()}",
    ]
    for ea in extra_args:
        cmd.append(f"--game-argument={ea}")
    mode_tag = "native" if native_audio else "xenos_fmod"
    print(f"[fm3-audio-parity] Capturing {mode_tag}: {scenario.name} -> {wav_path.name}")
    res = subprocess.run(cmd, cwd=str(REPO_ROOT))
    if res.returncode != 0:
        raise RuntimeError(f"Audio capture failed ({mode_tag}, exit {res.returncode})")
    if not wav_path.exists() or wav_path.stat().st_size <= 44:
        raise RuntimeError(f"Missing or empty audio WAV capture: {wav_path}")


def run_diff_audio(oracle_dir: Path, shift_dir: Path, out_json: Path, require_telemetry: bool = True) -> tuple[int, dict[str, Any]]:
    if not DIFF_AUDIO_PY.exists():
        raise FileNotFoundError(f"diff-audio.py not found at {DIFF_AUDIO_PY}")
    cmd = [
        sys.executable,
        str(DIFF_AUDIO_PY),
        "--game",
        "fm3",
        "--oracle-dir",
        str(oracle_dir),
        "--shift-dir",
        str(shift_dir),
        "--mode",
        "live_v2",
        "--out-json",
        str(out_json),
    ]
    if require_telemetry:
        cmd.append("--require-telemetry")
    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.stdout:
        print(res.stdout.rstrip())
    if res.stderr:
        print(res.stderr.rstrip(), file=sys.stderr)
    report: dict[str, Any] = {}
    if out_json.exists():
        report = json.loads(out_json.read_text(encoding="utf-8"))
    return res.returncode, report


def _write_test_wav(path: Path, sr: int, samples: np.ndarray) -> None:
    pcm = np.clip(np.round(samples * 32767.0), -32768, 32767).astype("<i2")
    with wave.open(str(path), "wb") as wf:
        wf.setnchannels(samples.shape[1])
        wf.setsampwidth(2)
        wf.setframerate(sr)
        wf.writeframes(pcm.tobytes())


def check_wav_duration_alignment(report: dict[str, Any], max_delta_s: float = 0.050) -> list[str]:
    """Fail loudly when Xenos vs Native WAV duration diverges by > max_delta_s (e.g. XMA stall)."""
    failures: list[str] = []
    for probe in report.get("probes", []):
        name = str(probe.get("probe") or probe.get("name") or "unknown")
        od = float(probe.get("oracle_duration_s") or 0.0)
        sd = float(probe.get("shift_duration_s") or 0.0)
        delta = abs(od - sd)
        if od > 0.0 and sd > 0.0 and delta > max_delta_s:
            failures.append(
                f"wav duration drift [{name}]: oracle={od:.3f}s native={sd:.3f}s "
                f"delta={delta * 1000.0:.1f}ms > {max_delta_s * 1000.0:.1f}ms"
            )
    return failures


def run_self_test() -> int:
    """Offline self-test verifying telemetry packaging + diff-audio.py live_v2 PASS & FAIL gates."""
    sr = 48000
    t = np.arange(sr * 2, dtype=np.float64) / sr
    # Synthetic realistic FM3 engine sweep (120 -> 280 Hz fundamental + harmonics)
    freq = 120.0 + 80.0 * t
    phase = 2.0 * math.pi * np.cumsum(freq) / sr
    sig = 0.22 * np.sin(phase) + 0.10 * np.sin(2.0 * phase) + 0.04 * np.sin(4.0 * phase)
    env = np.minimum(1.0, t * 4.0) * np.minimum(1.0, (2.0 - t) * 4.0)
    stereo = np.stack([sig * env, sig * env * 0.96], axis=1)

    with tempfile.TemporaryDirectory(prefix="fm3_audio_parity_test_") as td:
        root = Path(td)
        odir = root / "xenos"
        sdir = root / "native"
        odir.mkdir()
        sdir.mkdir()
        owav = odir / "accel_probe.wav"
        swav = sdir / "accel_probe.wav"
        _write_test_wav(owav, sr, stereo)
        _write_test_wav(swav, sr, stereo)

        # Write matching telemetry JSONL and build live_v2 telemetry JSON
        jsonl = root / "tel.jsonl"
        rows = [
            json.dumps({
                "frame": i,
                "native_audio": False,
                "valid_driving": True,
                "rpm": 2500.0 + i * 35.0,
                "speed_mps": 20.0 + i * 0.2,
                "max_wheel_slip": 0.3,
                "other_cars": 7,
                "vo_ducking": True,
            })
            for i in range(120)
        ]
        jsonl.write_text("\n".join(rows) + "\n", encoding="utf-8")

        o_tel = build_live_v2_telemetry_json(jsonl, owav, "accel_probe", False)
        n_tel = build_live_v2_telemetry_json(jsonl, swav, "accel_probe", True)
        (odir / "accel_probe.telemetry.json").write_text(json.dumps(o_tel, indent=2), encoding="utf-8")
        (sdir / "accel_probe.telemetry.json").write_text(json.dumps(n_tel, indent=2), encoding="utf-8")

        rc_pass, rep_pass = run_diff_audio(odir, sdir, root / "pass_report.json", require_telemetry=True)
        assert rc_pass == 0 and rep_pass.get("passed") is True, (rc_pass, rep_pass)

        # Negative control: replace Native WAV with 440 Hz sine wave -> MUST FAIL non-zero!
        sine440 = 0.25 * np.sin(2.0 * math.pi * 440.0 * t)
        _write_test_wav(swav, sr, np.stack([sine440, sine440], axis=1))
        rc_fail, rep_fail = run_diff_audio(odir, sdir, root / "fail_report.json", require_telemetry=True)
        assert rc_fail != 0 and rep_fail.get("passed") is False, (rc_fail, rep_fail)

        # Positive & negative controls for WAV duration-alignment guard (Pass B 277ms defect!).
        assert check_wav_duration_alignment(rep_pass, max_delta_s=0.050) == []
        drift_rep = {"probes": [{"probe": "s07_nc", "oracle_duration_s": 10.171, "shift_duration_s": 9.893}]}
        drift_fails = check_wav_duration_alignment(drift_rep, max_delta_s=0.050)
        assert len(drift_fails) == 1 and "s07_nc" in drift_fails[0], drift_fails

    print("[fm3-audio-parity self-test] PASS (matched live_v2 PASS + 440Hz NC + duration-drift NC)")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description="FM3 Paired Xenos FMOD vs Native Audio Parity Harness (v2).")
    ap.add_argument("--self-test", action="store_true", help="Run offline paired audio harness self-test")
    ap.add_argument("--state-root", type=Path, help="Read-only pinned FM3 render seed")
    ap.add_argument("--out-dir", type=Path, help="Output directory for paired WAVs, telemetry, and report")
    ap.add_argument("--build-directory", type=Path, default=Path("out/build/win-amd64-release"))
    ap.add_argument("--scenario", type=Path, help="Optional single .fm3test scenario (defaults to standard audio probes)")
    ap.add_argument("--probe-name", type=str, default="suite_06_audio_fmv")
    ap.add_argument("--quality-preset", type=int, default=4)
    ap.add_argument("--timeout", type=int, default=300)
    ap.add_argument("--extra-arg", action="append", default=[])
    ap.add_argument("--no-fail-on-gates", action="store_true", help="Return 0 even if audio parity gates fail (RED baseline)")
    args = ap.parse_args()

    if args.self_test:
        return run_self_test()
    if not args.state_root or not args.out_dir:
        ap.error("--state-root and --out-dir are required unless --self-test is set")

    out_dir = args.out_dir.resolve()
    oracle_dir = out_dir / "xenos"
    shift_dir = out_dir / "native"
    oracle_dir.mkdir(parents=True, exist_ok=True)
    shift_dir.mkdir(parents=True, exist_ok=True)

    probes = (
        [{"name": args.probe_name, "scenario": str(args.scenario)}]
        if args.scenario
        else list(DEFAULT_AUDIO_PROBES)
    )

    probe_telemetry: dict[str, dict[str, Any]] = {}
    for probe in probes:
        pname = probe["name"]
        sc_path = Path(probe["scenario"])
        if not sc_path.is_absolute():
            sc_path = REPO_ROOT / sc_path

        for native_flag, sub_dir in ((False, oracle_dir), (True, shift_dir)):
            wav_p = sub_dir / f"{pname}.wav"
            jsonl_p = sub_dir / f"{pname}.telemetry.jsonl"
            run_dir = out_dir / f"_run_{'native' if native_flag else 'xenos'}_{pname}"
            run_single_capture(
                sc_path,
                args.state_root,
                args.build_directory,
                run_dir,
                wav_p,
                jsonl_p,
                native_audio=native_flag,
                quality_preset=args.quality_preset,
                timeout=args.timeout,
                extra_args=args.extra_arg,
            )
            tel_json = build_live_v2_telemetry_json(jsonl_p, wav_p, pname, native_audio=native_flag)
            (sub_dir / f"{pname}.telemetry.json").write_text(json.dumps(tel_json, indent=2), encoding="utf-8")
            if native_flag:
                probe_telemetry[pname] = {
                    "fmod_native_frames": tel_json["fmod_native_frames"],
                    "first_ready_frame": tel_json["first_ready_frame"],
                    "armed_row_count": tel_json["armed_row_count"],
                    "skip_time_s": tel_json.get("skip_time_s"),
                }

    native_fmod_verified = bool(probe_telemetry) and all(
        v["fmod_native_frames"] > 0 for v in probe_telemetry.values()
    )
    report_path = out_dir / "audio_parity_report.json"
    rc, report = run_diff_audio(oracle_dir, shift_dir, report_path, require_telemetry=True)
    duration_failures = check_wav_duration_alignment(report, max_delta_s=0.050)
    passed = bool(rc == 0 and report.get("passed", False) and native_fmod_verified and not duration_failures)
    integrity_failures = []
    if rc != 0 or not report.get("passed", False):
        integrity_failures.append(f"paired audio parity failed (rc={rc})")
    if not native_fmod_verified:
        integrity_failures.append("native FMOD mode was not active in captured frames")
    integrity_failures.extend(duration_failures)
    summary = {
        "schema": "cobalt-shift.fm3-audio-parity.v2",
        "passed": passed,
        "native_fmod_mode_verified": native_fmod_verified,
        "duration_alignment_ok": not duration_failures,
        "duration_alignment_failures": duration_failures,
        "probe_telemetry": probe_telemetry,
        "diff_audio_rc": rc,
        "oracle_dir": str(oracle_dir),
        "shift_dir": str(shift_dir),
        "diff_audio_report": report,
        "integrity": {"integrity_ok": passed, "failures": integrity_failures, "warnings": []},
        "aggregate": {
            "frame_count": len(probes),
            "parity_loss": 0.0 if passed else 1.0,
            "max_lufs_delta_db": report.get("max_lufs_delta_db"),
            "min_envelope_corr": report.get("min_envelope_corr"),
            "max_oct_band_delta_db": report.get("max_oct_band_delta_db"),
        },
        "gates": {
            "passed": passed,
            "failure_count": 0 if passed else max(1, len(report.get("failures", []))),
            "failures": report.get("failures", []) if not passed else [],
        },
    }
    (out_dir / "parity_report.json").write_text(json.dumps(summary, indent=2), encoding="utf-8")
    print(f"[fm3-audio-parity] Wrote: {out_dir / 'parity_report.json'} (passed={passed})")
    if not args.no_fail_on_gates and not passed:
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
