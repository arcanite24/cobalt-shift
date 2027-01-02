#!/usr/bin/env python3
"""Diagnostic-only single-WAV audio sanity analyzer for Cobalt Shift (FM3 Native Audio).

DEPRECATED FOR CERTIFICATION (Wave P1-A): Single-WAV sanity (-48..-4 LUFS) is NOT standalone
audio parity certification and cannot catch wrong/muted stems, stuck soundtrack loops, or
missing reverb. Use paired Xenos FMOD vs Native capture (`tools/run-fm3-audio-parity.py` ->
`shift-engine/tools/parity/diff-audio.py --mode live_v2`) for all FM3 audio certification!
"""

from __future__ import annotations

import argparse
import json
import math
import struct
import sys
import tempfile
import wave
from pathlib import Path
from typing import Any


def analyze_wav(path: Path) -> dict[str, Any]:
    with wave.open(str(path), "rb") as wf:
        channels = wf.getnchannels()
        sampwidth = wf.getsampwidth()
        rate = wf.getframerate()
        nframes = wf.getnframes()
        raw = wf.readframes(nframes)

    if sampwidth != 2 or channels not in (1, 2):
        raise ValueError(f"Unsupported WAV format: channels={channels}, sampwidth={sampwidth}")

    total_samples = nframes * channels
    if total_samples == 0:
        return {
            "path": str(path),
            "sample_rate": rate,
            "channels": channels,
            "total_frames": 0,
            "duration_sec": 0.0,
            "rms_dbfs": -120.0,
            "peak_linear": 0.0,
            "peak_dbfs": -120.0,
            "approx_lufs": -120.0,
            "gated_lufs": -120.0,
            "clipped_samples": 0,
            "clipped_pct": 0.0,
            "non_silent_pct": 0.0,
            "sane": False,
            "failures": ["empty_wav"],
        }

    samples = struct.unpack(f"<{total_samples}h", raw)
    inv_scale = 1.0 / 32768.0
    sum_sq_l = 0.0
    sum_sq_r = 0.0
    peak_abs = 0.0
    clipped = 0

    # 400 ms blocks (per ITU-R BS.1770 gating window) for gated loudness & activity
    block_frames = max(1, int(rate * 0.4))
    block_powers: list[float] = []
    non_silent_blocks = 0
    total_blocks = 0

    for blk_start in range(0, nframes, block_frames):
        blk_end = min(nframes, blk_start + block_frames)
        blk_n = blk_end - blk_start
        b_sq_l = 0.0
        b_sq_r = 0.0
        if channels == 2:
            for f in range(blk_start, blk_end):
                sl = samples[f * 2] * inv_scale
                sr = samples[f * 2 + 1] * inv_scale
                al = abs(sl)
                ar = abs(sr)
                if al > peak_abs:
                    peak_abs = al
                if ar > peak_abs:
                    peak_abs = ar
                if samples[f * 2] >= 32766 or samples[f * 2] <= -32767:
                    clipped += 1
                if samples[f * 2 + 1] >= 32766 or samples[f * 2 + 1] <= -32767:
                    clipped += 1
                b_sq_l += sl * sl
                b_sq_r += sr * sr
        else:
            for f in range(blk_start, blk_end):
                s = samples[f] * inv_scale
                a = abs(s)
                if a > peak_abs:
                    peak_abs = a
                if samples[f] >= 32766 or samples[f] <= -32767:
                    clipped += 1
                b_sq_l += s * s
                b_sq_r += s * s

        sum_sq_l += b_sq_l
        sum_sq_r += b_sq_r
        mean_l = b_sq_l / blk_n
        mean_r = b_sq_r / blk_n
        power = mean_l + mean_r
        total_blocks += 1
        if power > 1e-6:  # > -60 dB power
            non_silent_blocks += 1
        if power > 1e-7:  # BS.1770 absolute gate (~ -70 LUFS)
            block_powers.append(power)

    duration_sec = nframes / float(rate)
    mean_l_all = sum_sq_l / nframes
    mean_r_all = sum_sq_r / nframes
    mean_both = 0.5 * (mean_l_all + mean_r_all)
    rms_dbfs = 10.0 * math.log10(mean_both) if mean_both > 1e-12 else -120.0
    peak_dbfs = 20.0 * math.log10(peak_abs) if peak_abs > 1e-6 else -120.0
    power_all = mean_l_all + mean_r_all
    approx_lufs = (-0.691 + 10.0 * math.log10(power_all)) if power_all > 1e-12 else -120.0

    if block_powers:
        ungated_mean = sum(block_powers) / len(block_powers)
        rel_thresh = ungated_mean * (10.0 ** (-10.0 / 10.0))  # -10 LU relative gate
        rel_blocks = [p for p in block_powers if p >= rel_thresh]
        gated_mean = (sum(rel_blocks) / len(rel_blocks)) if rel_blocks else ungated_mean
        gated_lufs = -0.691 + 10.0 * math.log10(gated_mean)
    else:
        gated_lufs = -120.0

    clipped_pct = (clipped / float(total_samples)) * 100.0
    non_silent_pct = (non_silent_blocks / float(max(total_blocks, 1))) * 100.0

    failures: list[str] = []
    if duration_sec < 1.0:
        failures.append(f"too_short ({duration_sec:.2f}s < 1.0s)")
    if rms_dbfs <= -55.0:
        failures.append(f"silent_or_too_quiet (rms={rms_dbfs:.2f} dBFS <= -55.0)")
    if rms_dbfs >= -2.0:
        failures.append(f"saturated_rms (rms={rms_dbfs:.2f} dBFS >= -2.0)")
    if gated_lufs <= -48.0 or gated_lufs >= -4.0:
        failures.append(f"lufs_out_of_range (gated_lufs={gated_lufs:.2f} not in [-48, -4])")
    if clipped_pct >= 1.0:
        failures.append(f"excessive_clipping ({clipped_pct:.3f}% >= 1.0%)")
    if non_silent_pct < 20.0:
        failures.append(f"mostly_silent ({non_silent_pct:.1f}% < 20.0%)")

    return {
        "path": str(path),
        "sample_rate": rate,
        "channels": channels,
        "total_frames": nframes,
        "duration_sec": round(duration_sec, 3),
        "rms_dbfs": round(rms_dbfs, 2),
        "peak_linear": round(peak_abs, 4),
        "peak_dbfs": round(peak_dbfs, 2),
        "approx_lufs": round(approx_lufs, 2),
        "gated_lufs": round(gated_lufs, 2),
        "clipped_samples": clipped,
        "clipped_pct": round(clipped_pct, 4),
        "non_silent_pct": round(non_silent_pct, 1),
        "sane": len(failures) == 0,
        "failures": failures,
    }


def _write_test_wav(path: Path, frames: int, amplitude: float, rate: int = 48000) -> None:
    data = bytearray()
    for i in range(frames):
        s = amplitude * math.sin(2.0 * math.pi * 440.0 * i / rate)
        v = max(-32767, min(32767, int(round(s * 32767.0))))
        data.extend(struct.pack("<hh", v, v))
    with wave.open(str(path), "wb") as wf:
        wf.setnchannels(2)
        wf.setsampwidth(2)
        wf.setframerate(rate)
        wf.writeframes(bytes(data))


def run_self_test() -> int:
    with tempfile.TemporaryDirectory(prefix="fm3_audio_sanity_test_") as td:
        tmp = Path(td)
        # Positive: 1.5s stereo -17 dBFS sine -> MUST PASS
        p_ok = tmp / "ok.wav"
        _write_test_wav(p_ok, 72000, 0.20)
        r_ok = analyze_wav(p_ok)
        assert r_ok["sane"], f"Expected healthy WAV to pass: {r_ok}"

        # NC-1: Silent WAV -> MUST FAIL with silent_or_too_quiet
        p_sil = tmp / "silent.wav"
        _write_test_wav(p_sil, 72000, 0.0)
        r_sil = analyze_wav(p_sil)
        assert not r_sil["sane"] and any("silent" in f for f in r_sil["failures"]), r_sil

        # NC-2: Hard-clipped WAV -> MUST FAIL with excessive_clipping
        p_clip = tmp / "clipped.wav"
        _write_test_wav(p_clip, 72000, 3.0)
        r_clip = analyze_wav(p_clip)
        assert not r_clip["sane"] and any("clipping" in f for f in r_clip["failures"]), r_clip

        # NC-3: Too-short WAV -> MUST FAIL with too_short
        p_short = tmp / "short.wav"
        _write_test_wav(p_short, 4800, 0.20)
        r_short = analyze_wav(p_short)
        assert not r_short["sane"] and any("too_short" in f for f in r_short["failures"]), r_short

    print("check-fm3-audio-sanity.py --self-test: PASS (1 positive + 3 negative controls)")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description="Analyze FM3 dumped WAV audio sanity (RMS/peak/LUFS/clipping).")
    ap.add_argument("wav", nargs="?", type=Path, help="Path to 48 kHz 16-bit PCM WAV file")
    ap.add_argument("--json-out", type=Path, default=None, help="Optional JSON summary output path")
    ap.add_argument("--self-test", action="store_true", help="Run built-in positive + negative control self-test")
    args = ap.parse_args()

    if args.self_test:
        return run_self_test()
    if args.wav is None:
        ap.error("provide a WAV file path or --self-test")

    res = analyze_wav(args.wav)
    print(json.dumps(res, indent=2))
    if args.json_out:
        args.json_out.parent.mkdir(parents=True, exist_ok=True)
        args.json_out.write_text(json.dumps(res, indent=2) + "\n", encoding="utf-8")
    return 0 if res["sane"] else 2


if __name__ == "__main__":
    sys.exit(main())
