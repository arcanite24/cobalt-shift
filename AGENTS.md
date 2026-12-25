# Cobalt Shift — Repository Agent & Contributor Rules

## Zero Guessing — 100% RE Source-of-Truth Only (MANDATORY)

Every renderer equation, shader constant, material flag, lighting/sky/fog/bloom/specular/exposure formula, HUD/minimap/telemetry layout, digital gauge RT binding, rearview mirror projection, audio mix parameter, physics offset, and guest memory offset MUST come **100% from verified retail reverse-engineering evidence** — **guessing is strictly prohibited**.

- **NEVER eyeball screenshots to invent or tune magic shader multipliers**, guessed chassis height offsets (e.g. `kShowroomGroundLift = 0.15` or `-0.25`), floating cockpit gauge quads, heuristic `CCar` memory scans, hardcoded lap counts, synthetic velocity-diff collision SFX, or unverified struct/vtable offsets.
- **Before changing any rendering, HUD, physics, or audio behavior**, establish ground truth from the retail sources on disk:
  1. **Xenos `.fxobj` microcode + live `FH1FRM01` dumps:** inspect exact retail `.fxobj` (`Media/Shaders/track/reference.fxobj`, `Media/Shaders/Cars/shaders_v11.fxobj`, `DropShadow.fxobj`, `DriverHands/Apendages*.fxobj`, `particle_*.fxobj`) with `tools/re/fxobj-inspect.py` (`XenosRecomp.exe`) and capture a live Xenos frame dump (`fh1_frame_dump_frame`) inspected via `tools/re/inspect-fh1-pixel.py` to read exact `c0..c255` constants, render states, and bound textures.
  2. **FM3 Ghidra + generated PPC C++:** trace CPU-side constant packing, struct offsets, vtables, and game logic in `C:\Users\neri\AppData\Local\PinyonRE\ghidra-fm3\fm3.gpr` (`tools/re/ghidra-mcp.py`) and `.local/generated/default/`.
  3. **Retail asset bytes:** read exact `.rmb`, `.pvs`, `.stx`, `.carbin`, `Dash_*.zip`, `TrackSettings.xml`, `CollObjs.xml`, `AudioEngineConfig.xml`, `InRaceLayer1/2Playlist.xml`, and `gamedb.slt` directly from `.local/game/disc/` and Disc 2 (`.local/game/content/0000000000000000/4D53084D/00000002/` and `.local/game/disc2-raw/`).
- If a value or formula cannot be verified from those sources, **stop and trace it first** — never ship a "looks close enough" constant.
- **Clean-room boundary:** Write only our own independent analysis and code; never commit disassembly listings, decompiled code, or retail game bytes.

## Single Required Target — FM3 Ultimate Collection (`v0.0.0.8`, `4D53084D`)

- **Target executable:** Xbox 360 *Forza Motorsport 3 Ultimate Collection* (USA, Title ID `4D53084D`), Disc 1 `default.xex` `v0.0.0.8` (SHA-256 prefix `aa15372c`) + Disc 2 (8 Xbox 360 Marketplace STFS packages).
- **Verified retail track inventory (29 environments):** 17 Disc 1 circuits (`AmalfiGP`, `Autopark`, `Catalunya`, `CrownJewel`, `LagunaSeca`, `LeMans`, `MapleValley`, `Motegi`, `Mugello`, `NewYork`, `RoadAmerica`, `RoadAtlanta`, `Sebring`, `Silverstone`, `SunsetInfield`, `Suzuka`, `Tsukuba`) + 6 Disc 2 circuits (`Amalfi`, `FujimiKaido`, `Nurburgring`, `NurburgringF1`, `PhysicsTrack`, `TestTrackinfield`) + 6 UI studios (`UITrack`, `UIWhite`, `UILivery`, `UIupgrades`, `UIThumBig`, `UIThumbnail`).
- **Disc 2 VFS alignment:** Pass `disc2_path` (`content/0000000000000000/4D53084D/00000002` or `disc2-raw`) cleanly to `shift_forzatech_render` (ABI v24, `SHIFT_TITLE_FM3`) and `shift_forzatech_audio` (ABI v7) so all 6 Disc 2 tracks and `EngineTuning`/`HarmonicTuning` load without Disc 2's installer `Fonts.zip` shadowing Disc 1.
- **Stage 4 readback safety:** FM3 uses Xenos GPU->CPU readbacks for `2048x2048`/`1024x1024` vinyl liveries, `32x512` road strips, and `512x256`/`256x128` car thumbnails (`fh1_readback_resolve_sizes` / `fh1_readback_enclosing_sizes`). Never bypass those readback passes in Stage 4 PM4 fast-skip.

## Guest-Authoritative Single-Subsystem Operating Model (MANDATORY)

- **Single Authority Rule:** The running FM3 PowerPC engine owns **what exists, where it is, how it animates, which LOD/pass/material/ribbon it uses, what lighting/HUD/audio mix is active, and when it is visible**. `shift-engine` (`shift_forzatech_render.dll` ABI v24 + `shift_forzatech_audio.dll` ABI v7) owns high-resolution Vulkan residency, spec-exact retail decoding, `.fxobj`-family shading, and 4K/144fps GPU execution.
- Keep guest scene-walk/cull decisions (`src/guest_native/scene_cull.cpp`, `cobalt_native_scene_cull_bypass`) gated **OFF by default** until Slice C3 proves Layer-1/4 visibility equivalence.
- **Zero Silent Fallbacks:** `placeholder_white_draws == 0` and `layer_fallback_draws == 0` are hard verification gates. Never silently substitute textures, drop `.stx` bundle slots, or fabricate fallback actors/quads.
- **One Vertical Slice at a Time + 5-Layer Structural Xenos Oracle + Mandatory Negative Controls:**
  - Verify top-down across **5 Layers** via Paired Parity Bundles (`xenos.fh1frame` + `guest_state.json` + `native_manifest.json` + `native_depth.f32` + `bundle_meta.json`):
    1. **Layer 1:** Scene graph / entity & visibility equivalence (`AUTH_WORLD_OIDS`).
    2. **Layer 2:** `.fxobj` shader family & texture binding census (`0` placeholder/fallback draws).
    3. **Layer 3:** Live constant bank `c0..c255` parity (`<= 1e-3`).
    4. **Layer 4:** Reverse-Z depth + object-masked LDR/CIEDE2000 visual parity.
    5. **Layer 5:** Temporal lifecycle & motion stability (`0` stutter/popping/leaks).
  - Every structural gate MUST include a **negative control** (`NC1–NC6`: deliberately break a sampler, bone, OID, constant, or depth/pose invariant and prove the gate fails loudly and names the offending object).
  - `tools/run-global-parity.py` (`global_parity_loss`) is a **coarse smoke guard only** — never optimize it at the expense of any individual frame or subsystem.
  - Whenever inspecting captured PNGs via `read_file`, run an honest **5-Axis Defect Audit**: (1) World/Track/Ribbon Props & Layers, (2) Car Pose/Grid/Wheels/Trajectory, (3) Lighting/Materials/Car Paint/Flicker, (4) HUD/Minimap/Digital Gauges/Transitions, (5) Live Audio Mix & Events.

## Save Safety & `.local/` Hygiene (MANDATORY)

- **NEVER** move, delete, reset, or overwrite live user saves or pinned read-only seeds under `.local/seeds/*` (e.g., `.local/seeds/after-first-race`, `.local/seeds/verify`).
- Scripted render/parity tests (`tools/run-fm3-render-test.py`, `tools/run-global-parity.py`) MUST always run against private isolated copies of a read-only pinned seed (`--state-root`).
- Reuse a single scratch directory (`.local/parity-work/`) for iterative captures and prune superseded `.state` / run directories. Never recursively delete NTFS junctions.
- After rebuilding `shift-engine`'s `shift_forzatech_render.dll` or `shift_forzatech_audio.dll`, always stage fresh DLLs into `out/build/win-amd64-release/` before running `cobalt_shift.exe`.

## Record Reverse-Engineering Findings & Build Discipline

- Record every verified FM3 UC `v0.0.0.8` address, vtable, singleton, function hook, and struct offset in `config/mod/fm3-symbols.toml` and keep `tests/fm3_symbols_tests.cpp` green.
- Whenever `config/analysis/default.toml` changes (e.g. adding a `host_overridden_functions` entry or `[[midasm_hook]]`), run codegen before compiling `cobalt_shift`.
- Run `ctest --test-dir out/build/win-amd64-release --output-on-failure` on every build change.

## Commit Messages

Use Conventional Commits: `<type>(optional-scope): <imperative lowercase summary <= 72 chars>` (`feat`, `fix`, `perf`, `refactor`, `test`, `docs`, `build`, `ci`, `chore`; no trailing period). Include a `Tests: <commands/result>` line in the body when validation ran. Never include `Co-Authored-By`, "Generated with", or any AI assistant attribution.
