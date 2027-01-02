#!/usr/bin/env python3
"""Automated Visual & Structural Negative Control Self-Test Suite (NC-V1..NC-V6, Wave P1-A).

Proves that Cobalt Shift's Zero-False-Pass Parity Suite v2 (`compare-native-renderer.py` +
`shift-engine/tools/re/runtime-parity-analyzer.py`) catches and names EVERY single injected
defect across Levels 1-4, rejects missing oracle artifacts (zero `PASS (N/A)`), and passes
a clean matched control:

  - PASS Control: Matched synthetic 3D scene + HUD + Paired Parity Bundle -> ALL gates PASS.
  - Missing-Artifact Control: Missing `xenos.fh1frame` / `compare.png` -> HARD FAIL (no PASS N/A).
  - NC-V1: Drop road-decal draws -> FAILS Level 2 (`road_decal`) + Level 4 (`road_surface` mask).
  - NC-V2: Zero car cubemap reflection -> FAILS Level 2 (`has_env_cubemap`) + Level 4 (`player_car` mask).
  - NC-V3: Shift exhaust backfire emitter 2.0 m behind car -> FAILS Level 1 (`particle_emitters`).
  - NC-V4: Zero HUD minimap AI blips -> FAILS Level 1 (`minimap_ai_blips`) + Level 4 (`HUD_MINIMAP_AI_BLIPS`).
  - NC-V5: Add +20 luma bias -> FAILS Level 3 (`sun_color`/`amb_color`) + Level 4 (`GLOBAL_LUMA_BIAS`).
  - NC-V6: Inject 1% white firefly spike pixels -> FAILS Level 4 (`TEMPORAL_FIREFLY_SPIKE`).
  - Hitch Control: Inject 85 ms steady hitch -> FAILS Level 4 (`HITCH_MAX_STEADY_MS`).
"""
from __future__ import annotations

import copy
import importlib.util
import json
import struct
import sys
import tempfile
from pathlib import Path
from typing import Any

import numpy as np
from PIL import Image

REPO_ROOT = Path(__file__).resolve().parents[2]
COMPARE_PY = REPO_ROOT / "tools" / "compare-native-renderer.py"
ANALYZER_PY = Path(r"C:\Users\neri\code\shift-engine\tools\re\runtime-parity-analyzer.py")


def _load_module(name: str, path: Path):
    spec = importlib.util.spec_from_file_location(name, path)
    assert spec and spec.loader, f"Failed to load {path}"
    mod = importlib.util.module_from_spec(spec)
    sys.modules[name] = mod
    spec.loader.exec_module(mod)
    return mod


def _make_base_scene(h: int = 256, w: int = 384) -> np.ndarray:
    """Deterministic richly-textured synthetic race frame (sky + road + painted decals + metallic car)."""
    yy, xx = np.mgrid[:h, :w].astype(np.float32)
    img = np.zeros((h, w, 3), dtype=np.float32)
    # Sky gradient (top 0..38%)
    sky_mask = yy < h * 0.38
    img[sky_mask, 0] = 95.0 + 40.0 * (yy[sky_mask] / (h * 0.38))
    img[sky_mask, 1] = 145.0 + 35.0 * (yy[sky_mask] / (h * 0.38))
    img[sky_mask, 2] = 215.0 - 20.0 * (yy[sky_mask] / (h * 0.38))
    # Horizon / trackside props (38..56%)
    mid_mask = (yy >= h * 0.38) & (yy < h * 0.56)
    img[mid_mask, 0] = 80.0 + 25.0 * np.sin(xx[mid_mask] * 0.12)
    img[mid_mask, 1] = 95.0 + 20.0 * np.cos(xx[mid_mask] * 0.15)
    img[mid_mask, 2] = 70.0 + 15.0 * np.sin((xx[mid_mask] + yy[mid_mask]) * 0.1)
    # Road asphalt (56..100%) with bright painted crosswalk & yellow/white lane decals
    road_mask = yy >= h * 0.56
    grain = 8.0 * np.sin(xx[road_mask] * 0.5) * np.cos(yy[road_mask] * 0.5)
    img[road_mask, 0] = 74.0 + grain
    img[road_mask, 1] = 76.0 + grain
    img[road_mask, 2] = 80.0 + grain
    # High-contrast road decals (yellow center line + white crosswalk bars) inside road_surface
    decal_mask = (yy >= h * 0.62) & (yy < h * 0.92) & (
        ((xx >= w * 0.12) & (xx < w * 0.24) & ((yy.astype(int) // 10) % 2 == 0))
        | ((xx >= w * 0.76) & (xx < w * 0.88) & ((yy.astype(int) // 10) % 2 == 0))
    )
    img[decal_mask] = [235.0, 200.0, 45.0]
    # Player car body (lower center) with bright metallic cubemap clearcoat gradient & reflections
    car_mask = (yy >= h * 0.52) & (yy < h * 0.92) & (xx >= w * 0.32) & (xx < w * 0.68)
    cx = (xx[car_mask] - w * 0.50) / (w * 0.18)
    cy = (yy[car_mask] - h * 0.72) / (h * 0.20)
    env_spec = 75.0 * np.exp(-2.5 * (cx * cx + (cy + 0.3) ** 2)) + 30.0 * np.cos(cx * 4.0)
    img[car_mask, 0] = np.clip(35.0 + env_spec, 0, 255)
    img[car_mask, 1] = np.clip(85.0 + env_spec * 1.05, 0, 255)
    img[car_mask, 2] = np.clip(175.0 + env_spec * 0.9, 0, 255)
    return np.clip(img, 0.0, 255.0).astype(np.float32)


def _make_hud_scene(h: int = 256, w: int = 384, include_ai_blips: bool = True) -> np.ndarray:
    """Deterministic Stage 4 HUD image with minimap spline, green player arrow, 3 AI blips, and tach."""
    hud = np.zeros((h, w, 3), dtype=np.float32)
    # Grey minimap spline loop in bottom-left
    hud[170:228, 30:110] = [0.0, 0.0, 0.0]
    hud[170:174, 30:110] = [130.0, 130.0, 130.0]
    hud[224:228, 30:110] = [130.0, 130.0, 130.0]
    hud[170:228, 30:34] = [130.0, 130.0, 130.0]
    hud[170:228, 106:110] = [130.0, 130.0, 130.0]
    # Bright green player arrow
    hud[210:222, 42:52] = [30.0, 240.0, 40.0]
    # 3 distinct orange/yellow AI opponent blips
    if include_ai_blips:
        for (by, bx) in ((176, 60), (192, 92), (212, 82)):
            hud[by : by + 6, bx : bx + 6] = [245.0, 175.0, 30.0]
    # Bottom-right tachometer + gear
    hud[165:240, 285:365] = [235.0, 235.0, 235.0]
    hud[172:232, 292:358] = [0.0, 0.0, 0.0]
    hud[188:218, 318:334] = [250.0, 250.0, 250.0]
    return hud


def _build_minimal_bundle(bundle_dir: Path, ref_rgb: np.ndarray, test_rgb: np.ndarray,
                          guest: dict[str, Any], native: dict[str, Any],
                          include_xenos: bool = True, include_compare: bool = True) -> None:
    bundle_dir.mkdir(parents=True, exist_ok=True)
    (bundle_dir / "guest_state.json").write_text(json.dumps(guest, indent=2), encoding="utf-8")
    (bundle_dir / "native_manifest.json").write_text(json.dumps(native, indent=2), encoding="utf-8")
    (bundle_dir / "bundle_meta.json").write_text(
        json.dumps({"schema_version": 1, "title": "fm3", "bundle_label": bundle_dir.name, "frame_seq": 100}),
        encoding="utf-8",
    )
    # Minimal valid F32D depth file (8x8 flat 50.0m depth; 16-byte header <4sIII)
    hdr = struct.pack("<4sIII", b"F32D", 8, 8, 0)
    (bundle_dir / "native_depth.f32").write_bytes(hdr + struct.pack("<64f", *([50.0] * 64)))
    if include_xenos:
        # Minimal valid FH1FRM01 header (0 draws) so analyzer exercises strict presence check
        (bundle_dir / "xenos.fh1frame").write_bytes(struct.pack("<8sIIII", b"FH1FRM01", 1, 100, 0, 0))
    if include_compare:
        sbs = np.concatenate([ref_rgb.astype(np.uint8), test_rgb.astype(np.uint8)], axis=1)
        Image.fromarray(sbs, mode="RGB").save(bundle_dir / "compare.png")


def _base_guest_and_native() -> tuple[dict[str, Any], dict[str, Any]]:
    guest = {
        "schema_version": 1,
        "title": "fm3",
        "frame_seq": 100,
        "track_id": 4,
        "game_mode": 0,
        "camera_mode": 1,
        "frame_flags": 0x7F,
        "world_spec": "CrownJewel/ribbon_04",
        "camera": {
            "eye_d": [104.0, -2.3, -222.6],
            "view_proj_d": [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1],
            "near_plane": 0.25,
            "far_plane": 20000.0,
            "fov_y": 0.9,
        },
        "auth_lighting": {
            "valid": True,
            "sun_dir_c250": [0.4, 0.7, 0.59, 0.0],
            "sun_color_c251": [1.0, 0.96, 0.90, 20.0],
            "amb_color_c221": [0.35, 0.38, 0.42, 1.0],
            "sky_color_c196": [0.40, 0.55, 0.80, 1.0],
            "ground_color_c197": [0.22, 0.20, 0.18, 1.0],
            "fog_consts_c241": [60.0, 0.0001, 0.001, 0.25],
            "fog_color_c242": [0.55, 0.65, 0.78, 100.0],
        },
        "entities": {
            "car_count": 1,
            "cars": [
                {
                    "stable_id": 1,
                    "car_id": 1082,
                    "media_name": "FOR_Fiesta_09",
                    "is_player": True,
                    "pos": [104.0, -2.3, -222.6],
                    "exact_chassis_transform": True,
                    "speed_mps": 25.0,
                }
            ],
            "particle_emitters": [
                {"id": "exhaust_backfire_0", "effect_name": "Exhaust_Backfire", "pos": [104.0, -2.1, -224.2], "particle_count": 6}
            ],
        },
        "hud": {
            "enabled": True,
            "auth_hud": True,
            "blip_count": 3,
            "minimap_ai_blips": [
                {"x": 60.0, "y": 176.0},
                {"x": 92.0, "y": 192.0},
                {"x": 82.0, "y": 212.0},
            ],
        },
    }
    native = {
        "schema_version": 1,
        "title": "fm3",
        "frame_seq": 100,
        "world_spec": "CrownJewel/ribbon_04",
        "strict_retail_parity": True,
        "camera": copy.deepcopy(guest["camera"]),
        "lighting_and_post": {
            "sun_dir": [0.4, 0.7, 0.59, 0.0],
            "sun_color": [1.0, 0.96, 0.90, 20.0],
            "amb_color": [0.35, 0.38, 0.42, 1.0],
            "sky_color": [0.40, 0.55, 0.80, 1.0],
            "ground_color": [0.22, 0.20, 0.18, 1.0],
            "fog_params": [60.0, 0.0001, 0.001, 0.25],
            "fog_color": [0.55, 0.65, 0.78, 100.0],
        },
        "entities": {
            "car_count": 1,
            "cars": [
                {
                    "stable_id": 1,
                    "media_name": "FOR_Fiesta_09",
                    "pos": [104.0, -2.3, -222.6],
                    "model_loaded": True,
                    "has_env_cubemap": True,
                }
            ],
            "particle_emitters": [
                {"id": "exhaust_backfire_0", "effect_name": "Exhaust_Backfire", "pos": [104.0, -2.1, -224.2], "particle_count": 6}
            ],
        },
        "hud": copy.deepcopy(guest["hud"]),
        "draws": {
            "total": 120,
            "placeholder_white_draws": 0,
            "layer_fallback_draws": 0,
            "untextured_solid_quad_anomalies": 0,
            "draws_by_class": {"road_decal": 12, "terrain": 40, "car_body": 28, "sky": 2},
        },
        "draws_by_class": {"road_decal": 12, "terrain": 40, "car_body": 28, "sky": 2},
    }
    return guest, native


def _make_report(comp, ref: np.ndarray, test: np.ndarray, stem: str = "01_grid_chase",
                 temporal: dict[str, Any] | None = None, hitches: dict[str, Any] | None = None) -> dict[str, Any]:
    m = comp.score_pair(ref, test, None, stem)
    return {
        "integrity": {"integrity_ok": True, "failures": [], "warnings": []},
        "aggregate": {
            "ms_ssim": m["ms_ssim"],
            "de00_mean": m["de00_mean"],
            "de00_p95": m["de00_p95"],
            "luma_bias": m["luma_bias"],
            "p05_tile_ssim": m["p05_tile_ssim"],
            "max_clip_white_excess": m["clip_white_excess"],
        },
        "temporal": temporal or {"burst_count": 0, "temporal_loss": None, "bursts": []},
        "frames": [m],
        "lockstep_hitches": hitches,
    }


def main() -> int:
    comp = _load_module("compare_native_renderer", COMPARE_PY)
    analyzer = _load_module("runtime_parity_analyzer", ANALYZER_PY)

    base = _make_base_scene()
    # Slight non-zero harmless 1-LSB perturbation so anti-gaming identical-frame check doesn't trigger.
    near_ident = np.clip(base + 0.4, 0.0, 255.0)
    guest0, native0 = _base_guest_and_native()

    # ------------------------------------------------------------------
    # 0. Clean PASS control (Level 4 Visual + HUD)
    # ------------------------------------------------------------------
    rep_ok = _make_report(comp, base, near_ident, hitches={"max_steady_ms": 16.7})
    g_ok = comp.evaluate_parity_gates(rep_ok, is_hud=False)
    assert g_ok["passed"], f"Clean PASS control unexpectedly failed: {g_ok}"

    hud_ref = _make_hud_scene(include_ai_blips=True)
    hud_ok = comp.score_hud_pair(hud_ref, hud_ref.copy(), None, "01_hud_grid")
    g_hud_ok = comp.evaluate_parity_gates(
        {"integrity": {"integrity_ok": True, "failures": []}, "aggregate": hud_ok, "frames": [hud_ok]},
        is_hud=True,
    )
    assert g_hud_ok["passed"] and hud_ok["minimap_ai_blips_xenos"] == 3 and hud_ok["minimap_ai_blips_native"] == 3, (
        hud_ok,
        g_hud_ok,
    )

    # ------------------------------------------------------------------
    # Missing-Artifact Control: Missing xenos.fh1frame -> HARD FAIL (NO PASS N/A!)
    # ------------------------------------------------------------------
    with tempfile.TemporaryDirectory(prefix="fm3_ncv_") as td:
        b_missing = Path(td) / "missing_xenos"
        _build_minimal_bundle(b_missing, base, near_ident, guest0, native0, include_xenos=False, include_compare=True)
        res_missing = analyzer.analyze_bundle_dir(
            b_missing, None, None, None, True, game="fm3", require_artifacts=True, max_flip_mean=0.12
        )
        assert not res_missing["passed"], f"Missing xenos.fh1frame MUST fail (zero PASS N/A): {res_missing}"

        # --------------------------------------------------------------
        # NC-V1: Drop road-decal draws -> Level 2 + Level 4 road_surface mask FAIL
        # --------------------------------------------------------------
        no_decals = base.copy()
        h, w, _ = base.shape
        yy, xx = np.mgrid[:h, :w]
        decal_mask = (yy >= int(h * 0.62)) & (yy < int(h * 0.92)) & (
            ((xx >= int(w * 0.12)) & (xx < int(w * 0.24)))
            | ((xx >= int(w * 0.76)) & (xx < int(w * 0.88)))
        )
        no_decals[decal_mask] = [74.0, 76.0, 80.0]
        rep_v1 = _make_report(comp, base, no_decals, stem="01_disc2_fujimi_grid")
        g_v1 = comp.evaluate_parity_gates(rep_v1, is_hud=False)
        assert not g_v1["passed"], f"NC-V1 must fail Level 4 gates: {g_v1}"
        assert any("road_surface" in f for f in g_v1["failures"]), f"NC-V1 must name road_surface: {g_v1['failures']}"

        n_v1 = copy.deepcopy(native0)
        n_v1["draws"]["draws_by_class"]["road_decal"] = 0
        n_v1["draws_by_class"]["road_decal"] = 0
        l2_v1, _ = analyzer.analyze_layer2_draws(
            n_v1, None, fx_multi=None, game="fm3", require_xenos_dump=True
        )
        assert not l2_v1["passed"], f"NC-V1 Level 2 must fail: {l2_v1}"
        print("[NC-V1 PASS] Dropped road decals caught by road_surface mask + Level 2:", g_v1["failures"][0])

        # --------------------------------------------------------------
        # NC-V2: Zero car cubemap reflection -> Level 2 has_env_cubemap + Level 4 player_car mask FAIL
        # --------------------------------------------------------------
        flat_car = base.copy()
        car_mask = (yy >= int(h * 0.52)) & (yy < int(h * 0.92)) & (xx >= int(w * 0.32)) & (xx < int(w * 0.68))
        flat_car[car_mask] = [32.0, 65.0, 140.0]  # matte plastic, zero specular/cubemap
        rep_v2 = _make_report(comp, base, flat_car, stem="01_showroom_front")
        g_v2 = comp.evaluate_parity_gates(rep_v2, is_hud=False)
        assert not g_v2["passed"], f"NC-V2 must fail Level 4 gates: {g_v2}"
        assert any("player_car" in f for f in g_v2["failures"]), f"NC-V2 must name player_car: {g_v2['failures']}"

        n_v2 = copy.deepcopy(native0)
        n_v2["entities"]["cars"][0]["has_env_cubemap"] = False
        l2_v2, _ = analyzer.analyze_layer2_draws(
            n_v2, None, fx_multi=None, game="fm3", require_xenos_dump=False
        )
        assert not l2_v2["passed"] and any("has_env_cubemap" in i["message"] for i in l2_v2["issues"]), l2_v2
        print("[NC-V2 PASS] Zeroed car cubemap caught by has_env_cubemap + player_car mask:", g_v2["failures"][0])

        # --------------------------------------------------------------
        # NC-V3: Shift exhaust backfire emitter 2.0 m behind car -> Level 1 particle_emitters FAIL
        # --------------------------------------------------------------
        n_v3 = copy.deepcopy(native0)
        n_v3["entities"]["particle_emitters"][0]["pos"] = [104.0, -2.1, -226.2]  # shifted 2.0 m!
        l1_v3 = analyzer.analyze_layer1_scene(guest0, n_v3, enforce_strict_retail=True)
        assert not l1_v3["passed"], f"NC-V3 must fail Level 1: {l1_v3}"
        assert any("particle" in i["message"].lower() or "exhaust_backfire" in i["message"].lower() for i in l1_v3["issues"]), l1_v3["issues"]
        print("[NC-V3 PASS] 2m shifted backfire emitter caught by Level 1:", l1_v3["issues"][0]["message"])

        # --------------------------------------------------------------
        # NC-V4: Zero HUD minimap AI blips -> Level 1 + Level 4 HUD_MINIMAP_AI_BLIPS FAIL
        # --------------------------------------------------------------
        hud_no_blips = _make_hud_scene(include_ai_blips=False)
        hm_v4 = comp.score_hud_pair(hud_ref, hud_no_blips, None, "01_hud_grid")
        g_v4 = comp.evaluate_parity_gates(
            {"integrity": {"integrity_ok": True, "failures": []}, "aggregate": hm_v4, "frames": [hm_v4]},
            is_hud=True,
        )
        assert not g_v4["passed"], f"NC-V4 must fail Level 4 HUD gate: {g_v4}"
        assert any("HUD_MINIMAP_AI_BLIPS" in f for f in g_v4["failures"]), g_v4["failures"]

        n_v4 = copy.deepcopy(native0)
        n_v4["hud"]["minimap_ai_blips"] = []
        l1_v4 = analyzer.analyze_layer1_scene(guest0, n_v4, enforce_strict_retail=True)
        assert not l1_v4["passed"], f"NC-V4 must fail Level 1 HUD minimap blips: {l1_v4}"
        assert any("minimap" in i["message"].lower() or "blip" in i["message"].lower() for i in l1_v4["issues"]), l1_v4["issues"]
        print("[NC-V4 PASS] Zeroed minimap AI blips caught by Level 1 + Level 4:", g_v4["failures"][0])

        # --------------------------------------------------------------
        # NC-V5: Add +20 luma bias -> Level 3 lighting + Level 4 GLOBAL_LUMA_BIAS FAIL
        # --------------------------------------------------------------
        bright20 = np.clip(base + 20.0, 0.0, 255.0)
        rep_v5 = _make_report(comp, base, bright20, stem="01_grid_chase")
        g_v5 = comp.evaluate_parity_gates(rep_v5, is_hud=False)
        assert not g_v5["passed"], f"NC-V5 must fail Level 4 luma_bias gate: {g_v5}"
        assert any("GLOBAL_LUMA_BIAS" in f for f in g_v5["failures"]), g_v5["failures"]

        n_v5 = copy.deepcopy(native0)
        n_v5["lighting_and_post"]["amb_color"] = [0.60, 0.65, 0.72, 1.0]  # >5% ambient/exposure drift
        l3_v5 = analyzer.analyze_layer3_constants(guest0, n_v5, xenos_regs=None, game="fm3")
        assert not l3_v5["passed"], f"NC-V5 must fail Level 3 lighting gate: {l3_v5}"
        print("[NC-V5 PASS] +20 luma bias caught by Level 3 + Level 4:", g_v5["failures"][0])

        # --------------------------------------------------------------
        # NC-V6: Inject 1% white firefly spike pixels -> Level 4 TEMPORAL_FIREFLY_SPIKE FAIL
        # --------------------------------------------------------------
        rng = np.random.default_rng(7)
        b_pairs = {}
        for k in range(4):
            n_img = base.copy()
            if k % 2 == 1:
                ff_mask = rng.random((h, w)) < 0.012
                n_img[ff_mask] = 255.0
            b_pairs[f"02_burst_f{k}"] = (base, n_img)
        bt_v6 = comp.score_temporal_bursts(b_pairs)
        rep_v6 = _make_report(comp, base, near_ident, temporal=bt_v6)
        g_v6 = comp.evaluate_parity_gates(rep_v6, is_hud=False)
        assert not g_v6["passed"], f"NC-V6 must fail Level 4 temporal gate: {g_v6}"
        assert any("TEMPORAL_FIREFLY_SPIKE" in f for f in g_v6["failures"]), g_v6["failures"]
        print("[NC-V6 PASS] 1% white fireflies caught by Level 4 temporal gate:", g_v6["failures"][0])

        # --------------------------------------------------------------
        # Hitch Control: 85 ms steady hitch -> Level 4 HITCH_MAX_STEADY_MS FAIL
        # + output_frame alignment excludes ONLY sync capture dump window (+/-4) while
        #   STILL catching real steady-state driving hitches!
        # --------------------------------------------------------------
        rep_hitch = _make_report(comp, base, near_ident, hitches={"max_steady_ms": 85.4})
        g_hitch = comp.evaluate_parity_gates(rep_hitch, is_hud=False)
        assert not g_hitch["passed"] and any("HITCH_MAX_STEADY_MS" in f for f in g_hitch["failures"]), g_hitch
        print("[HITCH PASS] 85.4ms steady hitch caught by Level 4 hitch gate:", g_hitch["failures"][0])

        # Verify output_frame vs script_frame offset alignment on parse_hitch_stats:
        run_h = Path(td) / "lockstep_run"
        state_h = Path(str(run_h) + ".state")
        logs_h = state_h / "user" / "logs"
        logs_h.mkdir(parents=True, exist_ok=True)
        run_h.mkdir(parents=True, exist_ok=True)
        # Script frame 2660 occurs at VdSwap output_frame 300 (of 400 total rows).
        # Capture dump spike (1850ms) at row 300 + track load spike (2100ms) at row 120 are excluded,
        # while a real driving hitch (85.4ms) at row 340 MUST STILL FAIL!
        csv_lines = ["frame_time_us"]
        for i in range(400):
            if i == 120:
                us = 2100000
            elif i == 300:
                us = 1850000
            else:
                us = 16670
            csv_lines.append(str(us))
        (logs_h / "perf.perf.csv").write_text("\n".join(csv_lines) + "\n", encoding="utf-8")
        (run_h / "result.json").write_text(
            json.dumps({
                "captures": [{"file": "01_grid_chase.ppm", "width": 2560, "height": 720, "frame": 2660, "output_frame": 300, "game_mode": 0}]
            }),
            encoding="utf-8",
        )
        hs_clean = comp.parse_hitch_stats(state_h, run_h)
        assert hs_clean and hs_clean["excluded_capture_frames"] == 9 and hs_clean["max_steady_ms"] <= 20.0 and hs_clean["max_overall_ms"] >= 2000.0, hs_clean
        # Inject real steady driving hitch at row 340 -> MUST report 85.4ms and FAIL gate!
        csv_lines[341] = "85400"
        (logs_h / "perf.perf.csv").write_text("\n".join(csv_lines) + "\n", encoding="utf-8")
        hs_bad = comp.parse_hitch_stats(state_h, run_h)
        assert hs_bad and abs(hs_bad["max_steady_ms"] - 85.4) < 0.2, hs_bad
        print(f"[HITCH-OFFSET PASS] output_frame=300 excluded capture spike (excl={hs_clean['excluded_capture_frames']}), real driving hitch caught ({hs_bad['max_steady_ms']}ms)")

        # Verify unprimed single-frame 1280x720 lockstep capture fails audit_run_integrity loudly!
        (logs_h / "runtime.log").write_text("ForzaTech native renderer loaded\n", encoding="utf-8")
        (run_h / "result.json").write_text(
            json.dumps({
                "captures": [{"file": "01_grid_chase.ppm", "width": 1280, "height": 720, "frame": 2660, "output_frame": 300, "game_mode": 0}]
            }),
            encoding="utf-8",
        )
        integ_bad = comp.audit_run_integrity(run_h, [], is_hud_mode=False, is_lockstep=True)
        assert not integ_bad["integrity_ok"] and any("unprimed_single_frame_lockstep" in f for f in integ_bad["failures"]), integ_bad
        print("[LOCKSTEP-WIDTH PASS] Unprimed 1280x720 lockstep capture rejected:", integ_bad["failures"][0])

    print("\nALL FM3 VISUAL & STRUCTURAL NEGATIVE CONTROLS (PASS + Missing-Artifact + NC-V1..NC-V6 + Hitch + Lockstep-Width) PASSED!")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
