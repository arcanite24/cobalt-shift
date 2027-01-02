#!/usr/bin/env python3
"""Global Parity Battery Orchestrator for Cobalt Shift Native ForzaTech vs Xenos (Zero-False-Pass v2).

Runs the full 8-suite FM3 Parity Battery on a read-only pinned render seed:
  - suite_01_race_cameras:      Race grid + chase/hood/cockpit/bumper cameras & 5-frame burst (compare_mode=3)
  - suite_02_tracks:            Season race / moving AI race across tracks (compare_mode=3)
  - suite_03_showroom:          Car showcase / UITrack showroom views (compare_mode=3)
  - suite_04_grid_livery_damage: 8-car grid, livery, damage & cockpit gauge/mirror (compare_mode=3)
  - suite_05_stage4_hud:        Stage 4 Native HUD vs Xenos HUD exact-frame masked diff (compare_mode=5)
  - suite_06_audio_fmv:         Paired Xenos FMOD vs Native Shift Audio WAV + telemetry (diff-audio.py live_v2)
  - suite_07_particles:         Active particle systems (TireSmoke, Dust/Dirt/Grass, Sparks, Glass)
  - suite_08_disc2_fujimi:      Disc 2 FujimiKaido runtime track & shader parity

Mandatory Zero-False-Pass v2 Enforcement:
  1. Every visual suite captures Paired Parity Bundles (`xenos.fh1frame` + `guest_state.json` +
     `native_manifest.json` + `native_depth.f32` + `compare.png`) and runs
     `tools/re/runtime-parity-analyzer.py --game fm3 --max-flip-mean 0.12` (zero `PASS (N/A)`).
  2. Enforces Level 1-4 visual/HUD/temporal/hitch/structural/audio hard gates and exits non-zero (2)
     on ANY breached threshold unless `--no-fail-on-gates` is explicitly passed for RED baseline capture.
"""

from __future__ import annotations

import argparse
import json
import shutil
import statistics
import subprocess
import sys
from dataclasses import dataclass
from datetime import datetime, timezone
from pathlib import Path
from typing import Any


@dataclass(frozen=True)
class SuiteSpec:
    name: str
    kind: str  # "visual_3d", "hud", or "audio"
    scenario_rel: str
    weight: float
    timeout: int = 300
    extra_args: tuple[str, ...] = ()


DEFAULT_SUITES: tuple[SuiteSpec, ...] = (
    SuiteSpec("suite_01_race_cameras", "visual_3d", "config/render-tests/parity/suite_01_race_cameras.fm3test", 0.20, 300),
    SuiteSpec("suite_02_tracks", "visual_3d", "config/render-tests/parity/suite_02_tracks.fm3test", 0.18, 300, ("--cobalt_ai_player=true",)),
    SuiteSpec("suite_03_showroom", "visual_3d", "config/render-tests/parity/suite_03_showroom.fm3test", 0.12, 240),
    SuiteSpec("suite_04_grid_livery_damage", "visual_3d", "config/render-tests/parity/suite_04_grid_livery_damage.fm3test", 0.18, 300),
    SuiteSpec("suite_05_stage4_hud", "hud", "config/render-tests/parity/suite_05_stage4_hud.fm3test", 1.00, 300),
    SuiteSpec("suite_06_audio_fmv", "audio", "config/render-tests/parity/suite_06_audio_fmv.fm3test", 1.00, 360),
    SuiteSpec("suite_07_particles", "visual_3d", "config/render-tests/parity/suite_07_particles.fm3test", 0.16, 300),
    SuiteSpec("suite_08_disc2_fujimi", "visual_3d", "config/render-tests/parity/suite_08_disc2_fujimi.fm3test", 0.16, 360),
)


def run_structural_analyzer_for_suite(
    repo_root: Path,
    suite_dir: Path,
    max_flip_mean: float = 0.12,
) -> dict[str, Any]:
    """Wire mandatory runtime-parity-analyzer.py execution (ZERO PASS (N/A)!)."""
    bundles_dir = suite_dir / "bundles"
    trace_path = suite_dir / "temporal_trace.jsonl"
    out_dir = suite_dir / "structural_v2"
    compare_dir = suite_dir / "compare_pngs"
    compare_dir.mkdir(parents=True, exist_ok=True)

    # Link/copy 2xW side_by_side_<stem>.png into compare_pngs/<stem>.png and bundles/<stem>/compare.png
    for sbs in sorted(suite_dir.glob("side_by_side_*.png")):
        stem = sbs.name.removeprefix("side_by_side_").removesuffix(".png")
        shutil.copy2(sbs, compare_dir / f"{stem}.png")
        b_sub = bundles_dir / stem
        if b_sub.is_dir():
            shutil.copy2(sbs, b_sub / "compare.png")

    if not bundles_dir.is_dir() or not any(bundles_dir.iterdir()):
        return {
            "passed": False,
            "error": f"Missing Paired Parity Bundles under {bundles_dir} (PASS (N/A) banned)",
            "error_count": 1,
            "defects": [
                {
                    "layer": "L1",
                    "severity": "error",
                    "message": f"Missing Paired Parity Bundles in {bundles_dir}",
                }
            ],
        }

    cmd = [
        sys.executable,
        str(repo_root / "tools" / "re" / "runtime-parity-analyzer.py"),
        "--game",
        "fm3",
        "--bundle-dir",
        str(bundles_dir),
        "--compare-dir",
        str(compare_dir),
        "--out-dir",
        str(out_dir),
        "--max-flip-mean",
        str(max_flip_mean),
    ]
    if trace_path.exists():
        cmd.extend(["--trace", str(trace_path)])

    print(f"[global-parity] Running Level 1-4 structural analyzer -> {out_dir}")
    res = subprocess.run(cmd, cwd=str(repo_root), capture_output=True, text=True)
    if res.stdout:
        print(res.stdout.rstrip())
    if res.stderr:
        print(res.stderr.rstrip(), file=sys.stderr)

    ledger_path = out_dir / "parity_ledger.json"
    if not ledger_path.exists():
        return {
            "passed": False,
            "returncode": res.returncode,
            "error": f"runtime-parity-analyzer.py failed to write {ledger_path} (rc={res.returncode})",
            "error_count": 1,
            "defects": [],
        }

    ledger = json.loads(ledger_path.read_text(encoding="utf-8"))
    passed = bool(res.returncode == 0 and ledger.get("overall_passed", False))
    return {
        "passed": passed,
        "returncode": res.returncode,
        "ledger_path": str(ledger_path.as_posix()),
        "error_count": int(ledger.get("error_count", 0 if passed else 1)),
        "warning_count": int(ledger.get("warning_count", 0)),
        "defects": ledger.get("defects", [])[:20],
    }


def compute_global_summary(
    suite_reports: dict[str, dict[str, Any]],
    suite_specs: dict[str, SuiteSpec],
    out_dir: Path,
) -> tuple[dict[str, Any], list[dict[str, Any]]]:
    v3d_losses: list[tuple[float, float, str]] = []
    hud_losses: list[float] = []
    audio_passed_flags: list[bool] = []
    temporal_losses: list[float] = []
    integrity_failures: list[str] = []
    integrity_warnings: list[str] = []
    gate_failures: list[str] = []
    defects: list[dict[str, Any]] = []

    for sname, rep in suite_reports.items():
        spec = suite_specs[sname]
        integ = rep.get("integrity", {}) or {}
        if not integ.get("integrity_ok", True):
            for fail in integ.get("failures", []):
                integrity_failures.append(f"{sname}: {fail}")
        for warn in integ.get("warnings", []):
            integrity_warnings.append(f"{sname}: {warn}")

        gates = rep.get("gates", {}) or {}
        if not gates.get("passed", False):
            g_fails = gates.get("failures", []) or ["hard parity gate failed"]
            for gf in g_fails:
                gate_failures.append(f"{sname}: {gf}")

        struct_res = rep.get("structural_v2")
        if spec.kind == "visual_3d":
            if struct_res is None:
                gate_failures.append(f"{sname}: STRUCTURAL_V2 missing (PASS (N/A) banned)")
            elif not struct_res.get("passed", False):
                gate_failures.append(
                    f"{sname}: STRUCTURAL_V2 failed (errors={struct_res.get('error_count', 1)})"
                )
                for sd in struct_res.get("defects", [])[:5]:
                    if sd.get("severity") == "error":
                        gate_failures.append(
                            f"{sname}: [{sd.get('layer', 'L?')}] {sd.get('message', 'structural error')}"
                        )

        agg = rep["aggregate"]
        if spec.kind == "visual_3d":
            v3d_losses.append((spec.weight, float(agg["parity_loss"]), sname))
            temp = rep.get("temporal", {}) or {}
            if temp.get("temporal_loss") is not None:
                temporal_losses.append(float(temp["temporal_loss"]))
                for b in temp.get("bursts", []):
                    if b["temporal_loss"] >= 0.05:
                        defects.append(
                            {
                                "suite": sname,
                                "frame": b["burst"],
                                "defect_class": "TEMPORAL_FLICKER_OR_FIREFLY",
                                "severity": round(b["temporal_loss"] * 45.0, 2),
                                "summary": (
                                    f"excess_flicker_mad={b['excess_flicker_mad']:.2f}, "
                                    f"flicker_ratio={b.get('flicker_ratio', 1.0):.2f}, "
                                    f"firefly_spike={b['firefly_spike_pct']:.3f}%"
                                ),
                                "artifact": str((out_dir / sname / "parity_report.json").as_posix()),
                            }
                        )
            for f in rep.get("frames", []):
                for hs in f.get("hotspots", [])[:2]:
                    boost = 1.35 if hs["defect_class"] in ("WHITE_CLIP_WALL", "MISSING_GEOMETRY_OR_PROP") else 1.0
                    defects.append(
                        {
                            "suite": sname,
                            "frame": f["frame"],
                            "defect_class": hs["defect_class"],
                            "severity": round(float(hs["severity"]) * boost, 2),
                            "tile_xy": [hs["x"], hs["y"]],
                            "de00_mean": hs["de00_mean"],
                            "ssim_mean": hs["ssim_mean"],
                            "frame_loss": f["parity_loss"],
                            "summary": (
                                f"tile({hs['x']},{hs['y']}) dE00={hs['de00_mean']:.1f} "
                                f"SSIM={hs['ssim_mean']:.3f} (frame loss={f['parity_loss']:.4f}, "
                                f"shift={f['shift_dx_px']:+.1f},{f['shift_dy_px']:+.1f}px)"
                            ),
                            "artifact": str((out_dir / sname / f"hotspots_{f['frame']}.png").as_posix()),
                        }
                    )
        elif spec.kind == "hud":
            hud_losses.append(float(agg["parity_loss"]))
            for f in rep.get("frames", []):
                for qname, q in (f.get("quadrants") or {}).items():
                    if q["active_px_xenos"] < 40 and q["active_px_native"] < 40:
                        continue
                    q_err = (1.0 - float(q["iou"])) * 35.0 + float(q["de00_masked"]) * 0.45
                    defects.append(
                        {
                            "suite": sname,
                            "frame": f["frame"],
                            "defect_class": f"HUD_{qname.upper()}",
                            "severity": round(q_err, 2),
                            "summary": (
                                f"IoU={q['iou']:.3f} mdE00={q['de00_masked']:.1f} "
                                f"(X={q['active_px_xenos']}px, N={q['active_px_native']}px)"
                            ),
                            "artifact": str((out_dir / sname / f"side_by_side_{f['frame']}.png").as_posix()),
                        }
                    )
        elif spec.kind == "audio":
            audio_passed_flags.append(bool(rep.get("passed", False)))
            if not rep.get("passed", False):
                defects.append(
                    {
                        "suite": sname,
                        "frame": "paired_audio_v2",
                        "defect_class": "PAIRED_AUDIO_PARITY_FAIL",
                        "severity": 50.0,
                        "summary": (
                            f"max_lufs_d={agg.get('max_lufs_delta_db')}, "
                            f"min_env={agg.get('min_envelope_corr')}, "
                            f"max_oct={agg.get('max_oct_band_delta_db')}"
                        ),
                        "artifact": str((out_dir / sname / "audio_parity_report.json").as_posix()),
                    }
                )

    v3d_loss = None
    v3d_mean = None
    v3d_worst = None
    v3d_worst_suite = None
    if v3d_losses:
        w_sum = sum(w for w, _, _ in v3d_losses)
        v3d_mean = sum(w * l for w, l, _ in v3d_losses) / max(w_sum, 1e-6)
        worst_pair = max(v3d_losses, key=lambda t: t[1])
        v3d_worst = worst_pair[1]
        v3d_worst_suite = worst_pair[2]
        v3d_loss = 0.70 * v3d_mean + 0.30 * v3d_worst

    hud_loss = float(statistics.mean(hud_losses)) if hud_losses else None
    temp_loss = float(statistics.mean(temporal_losses)) if temporal_losses else None

    parts: list[tuple[float, float]] = []
    if v3d_loss is not None:
        parts.append((0.75, v3d_loss))
    if hud_loss is not None:
        parts.append((0.15, hud_loss))
    if temp_loss is not None:
        parts.append((0.10, temp_loss))
    pw_sum = sum(w for w, _ in parts)
    global_loss = sum(w * v for w, v in parts) / max(pw_sum, 1e-6) if parts else 1.0

    defects.sort(key=lambda d: d["severity"], reverse=True)
    top_defects = defects[:30]

    integrity_ok = len(integrity_failures) == 0
    gates_passed = integrity_ok and len(gate_failures) == 0

    summary = {
        "global_parity_loss": round(global_loss, 5),
        "visual_3d_loss": round(v3d_loss, 5) if v3d_loss is not None else None,
        "visual_3d_mean": round(v3d_mean, 5) if v3d_mean is not None else None,
        "visual_3d_worst": round(v3d_worst, 5) if v3d_worst is not None else None,
        "visual_3d_worst_suite": v3d_worst_suite,
        "hud_loss": round(hud_loss, 5) if hud_loss is not None else None,
        "temporal_loss": round(temp_loss, 5) if temp_loss is not None else None,
        "audio_v2_passed": all(audio_passed_flags) if audio_passed_flags else None,
        "integrity_ok": integrity_ok,
        "integrity_failures": integrity_failures,
        "integrity_warnings": integrity_warnings,
        "gates_passed": gates_passed,
        "gate_failure_count": len(gate_failures),
        "gate_failures": gate_failures,
        "per_suite": {
            sname: {
                "kind": suite_specs[sname].kind,
                "parity_loss": rep["aggregate"]["parity_loss"],
                "frame_count": rep["aggregate"]["frame_count"],
                "integrity_ok": (rep.get("integrity", {}) or {}).get("integrity_ok", True),
                "gates_passed": (rep.get("gates", {}) or {}).get("passed", False)
                and (
                    suite_specs[sname].kind != "visual_3d"
                    or (rep.get("structural_v2", {}) or {}).get("passed", False)
                ),
            }
            for sname, rep in suite_reports.items()
        },
    }
    return summary, top_defects


def write_defect_backlog_md(summary: dict[str, Any], defects: list[dict[str, Any]], out_path: Path) -> None:
    lines = [
        "# Cobalt Shift Global Parity Defect Backlog (Zero-False-Pass v2)",
        "",
        f"- **Zero-False-Pass Gates:** `{'PASS' if summary['gates_passed'] else 'FAIL'}` (`{summary['gate_failure_count']}` failures)",
        f"- **Global Parity Loss:** `{summary['global_parity_loss']:.5f}`",
        f"- **Visual 3D Loss (70% mean + 30% worst):** `{summary['visual_3d_loss']}` (worst: `{summary['visual_3d_worst_suite']}` = `{summary['visual_3d_worst']}`)",
        f"- **Stage 4 HUD Loss:** `{summary['hud_loss']}`",
        f"- **Temporal Flicker Loss:** `{summary['temporal_loss']}`",
        f"- **Paired Audio v2:** `{summary['audio_v2_passed']}`",
        f"- **Runtime Integrity:** `{'PASS' if summary['integrity_ok'] else 'FAIL'}`",
        "",
    ]
    if summary["gate_failures"]:
        lines.append("## Hard Gate Failures (Must Fix to Turn GREEN)")
        for gf in summary["gate_failures"][:50]:
            lines.append(f"- `{gf}`")
        lines.append("")

    lines.extend([
        "## Top Ranked Hotspots",
        "",
        "| Rank | Suite | Frame | Defect Class | Severity | Details | Visual Artifact |",
        "|---:|---|---|---|---:|---|---|",
    ])
    for i, d in enumerate(defects, 1):
        lines.append(
            f"| {i} | `{d['suite']}` | `{d['frame']}` | `{d['defect_class']}` | "
            f"{d['severity']:.2f} | {d['summary']} | `{d['artifact']}` |"
        )
    out_path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def main() -> int:
    ap = argparse.ArgumentParser(description="Run the FM3 Global Parity Battery (Zero-False-Pass v2).")
    ap.add_argument("--state-root", type=Path, required=True, help="Read-only pinned render seed")
    ap.add_argument("--out-dir", type=Path, required=True, help="Output directory for global report & backlog")
    ap.add_argument("--build-directory", type=Path, default=Path("out/build/win-amd64-release"))
    ap.add_argument("--suites", type=str, default="all", help="Comma-separated suite names or 'all'")
    ap.add_argument("--quality-preset", type=int, default=4, help="Native quality preset (default: 4 = Retail Pure)")
    ap.add_argument("--baseline", type=Path, help="Optional previous global_parity_report.json to diff against")
    ap.add_argument("--extra-arg", action="append", default=[], help="Extra game arguments passed to every suite")
    ap.add_argument("--skip-existing", action="store_true")
    ap.add_argument("--max-flip-mean", type=float, default=0.12, help="Hard Level 4 FLIP gate passed to structural analyzer")
    ap.add_argument("--no-fail-on-gates", action="store_true", help="Exit 0 even when hard parity gates fail (RED baseline capture only)")
    args = ap.parse_args()

    repo_root = Path(__file__).resolve().parent.parent
    args.out_dir.mkdir(parents=True, exist_ok=True)
    spec_map = {s.name: s for s in DEFAULT_SUITES}

    if args.suites.strip().lower() == "all":
        selected = list(DEFAULT_SUITES)
    else:
        names = [s.strip() for s in args.suites.split(",") if s.strip()]
        unknown = [n for n in names if n not in spec_map]
        if unknown:
            raise SystemExit(f"Unknown suites: {unknown}. Available: {list(spec_map.keys())}")
        selected = [spec_map[n] for n in names]

    suite_reports: dict[str, dict[str, Any]] = {}
    for spec in selected:
        s_dir = args.out_dir / spec.name
        rep_path = s_dir / "parity_report.json"
        if args.skip_existing and rep_path.exists():
            print(f"[global-parity] Reusing existing {rep_path}")
        elif spec.kind == "audio":
            cmd = [
                sys.executable,
                str(repo_root / "tools" / "run-fm3-audio-parity.py"),
                "--state-root",
                str(args.state_root),
                "--build-directory",
                str(args.build_directory),
                "--out-dir",
                str(s_dir),
                "--quality-preset",
                str(args.quality_preset),
                "--timeout",
                str(spec.timeout),
                "--no-fail-on-gates",
            ]
            for ea in spec.extra_args:
                cmd.append(f"--extra-arg={ea}")
            for ea in args.extra_arg:
                cmd.append(f"--extra-arg={ea}")
            print(f"\n[global-parity] === Running {spec.name} (paired audio v2) ===")
            res = subprocess.run(cmd, cwd=str(repo_root))
            if res.returncode != 0 and not rep_path.exists():
                raise SystemExit(f"Audio suite {spec.name} crashed with exit code {res.returncode}")
        else:
            bundles_dir = (s_dir / "bundles").resolve()
            trace_path = (s_dir / "temporal_trace.jsonl").resolve()
            cmd = [
                sys.executable,
                str(repo_root / "tools" / "compare-native-renderer.py"),
                "--hud-lockstep" if spec.kind == "hud" else "--lockstep",
                "--scenario",
                str(repo_root / spec.scenario_rel),
                "--state-root",
                str(args.state_root),
                "--build-directory",
                str(args.build_directory),
                "--out-dir",
                str(s_dir),
                "--timeout",
                str(spec.timeout),
                "--no-fail-on-gates",
                f"--extra-arg=--cobalt_native_renderer_quality={args.quality_preset}",
            ]
            if spec.kind == "visual_3d":
                cmd.append(f"--extra-arg=--cobalt_parity_bundle_dir={bundles_dir}")
                cmd.append(f"--extra-arg=--cobalt_parity_trace_path={trace_path}")
            for ea in spec.extra_args:
                cmd.append(f"--extra-arg={ea}")
            for ea in args.extra_arg:
                cmd.append(f"--extra-arg={ea}")
            print(f"\n[global-parity] === Running {spec.name} ({spec.kind}) ===")
            res = subprocess.run(cmd, cwd=str(repo_root))
            if res.returncode != 0 and not rep_path.exists():
                raise SystemExit(f"Suite {spec.name} crashed with exit code {res.returncode}")

        rep = json.loads(rep_path.read_text(encoding="utf-8"))
        if spec.kind == "visual_3d":
            rep["structural_v2"] = run_structural_analyzer_for_suite(
                repo_root, s_dir, max_flip_mean=args.max_flip_mean
            )
            rep_path.write_text(json.dumps(rep, indent=2), encoding="utf-8")
        suite_reports[spec.name] = rep

    summary, top_defects = compute_global_summary(suite_reports, spec_map, args.out_dir)

    global_report: dict[str, Any] = {
        "schema": "cobalt-shift.global-parity-report.v2",
        "utc": datetime.now(timezone.utc).isoformat(),
        "state_root": str(args.state_root),
        "quality_preset": args.quality_preset,
        "summary": summary,
        "top_defects": top_defects,
        "suites": {k: str((args.out_dir / k / "parity_report.json").as_posix()) for k in suite_reports},
    }

    if args.baseline and args.baseline.exists():
        prev = json.loads(args.baseline.read_text(encoding="utf-8"))
        prev_g = float(prev["summary"]["global_parity_loss"])
        cur_g = float(summary["global_parity_loss"])
        per_suite_delta = {}
        prev_ps = prev.get("summary", {}).get("per_suite", {})
        for sname, info in summary["per_suite"].items():
            if sname in prev_ps:
                per_suite_delta[sname] = round(info["parity_loss"] - prev_ps[sname]["parity_loss"], 5)
        global_report["delta_vs_baseline"] = {
            "baseline_loss": prev_g,
            "current_loss": cur_g,
            "delta_loss": round(cur_g - prev_g, 5),
            "improved": cur_g < prev_g,
            "per_suite_delta": per_suite_delta,
        }

    (args.out_dir / "global_parity_report.json").write_text(json.dumps(global_report, indent=2), encoding="utf-8")
    (args.out_dir / "defect_backlog.json").write_text(json.dumps(top_defects, indent=2), encoding="utf-8")
    write_defect_backlog_md(summary, top_defects, args.out_dir / "defect_backlog.md")

    print("\n================ GLOBAL PARITY REPORT (ZERO-FALSE-PASS v2) ================")
    for sname, info in summary["per_suite"].items():
        st = "GREEN" if info["gates_passed"] else ("RED (GATES FAIL)" if info["integrity_ok"] else "RED (INTEGRITY FAIL)")
        print(f"  {sname:28s} ({info['kind']:9s}): loss={info['parity_loss']:.5f}  frames={info['frame_count']:2d}  [{st}]")
    print("---------------------------------------------------------------------------")
    print(f"  Visual 3D Loss : {summary['visual_3d_loss']} (mean={summary['visual_3d_mean']}, worst={summary['visual_3d_worst']} @ {summary['visual_3d_worst_suite']})")
    print(f"  Stage 4 HUD    : {summary['hud_loss']}")
    print(f"  Temporal Burst : {summary['temporal_loss']}")
    print(f"  Paired Audio   : {summary['audio_v2_passed']}")
    gates_str = "GREEN" if summary["gates_passed"] else f"RED ({summary['gate_failure_count']} failures)"
    print(f"  GLOBAL LOSS    : {summary['global_parity_loss']:.5f}  | Integrity: {'PASS' if summary['integrity_ok'] else 'FAIL'}  | Gates: {gates_str}")
    if summary["gate_failures"]:
        print("\nTop Hard Gate Failures:")
        for gf in summary["gate_failures"][:15]:
            print(f"  - {gf}")
    print(f"\nWrote: {args.out_dir / 'global_parity_report.json'}")
    print(f"Wrote: {args.out_dir / 'defect_backlog.md'}")

    if not args.no_fail_on_gates and not summary["gates_passed"]:
        return 2
    return 0 if summary["integrity_ok"] else 2


if __name__ == "__main__":
    raise SystemExit(main())
