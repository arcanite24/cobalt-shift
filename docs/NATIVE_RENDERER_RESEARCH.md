# Cobalt Shift: can FM3 use a fully native renderer?

Written 2026-11-18. Item prefix: **NR-**.

Cobalt Shift is the **Forza Motorsport 3** port. This page asks whether it can
drop the GPU emulation it still has, meaning the PM4 decoder, the register
file and per-draw state derivation, and draw FM3 straight from the game's
Direct3D calls instead.

Nothing new was built or run for this page. The evidence comes from three
sources:

- Cobalt's own measurements ([BASELINE.md](BASELINE.md), [RESEARCH.md](RESEARCH.md)),
  and per-thread means read from existing perf CSVs in `.local/logs`.
- FM3-ReGPU's notes on the same `default.xex` (`NOTES.md`, session 26).
- Pinyon Shift's measured attempts at the same layer for FH1:
  - `docs/D3D_RENDERER_RESEARCH.md` (DL-*)
  - `docs/FULL_FRAME_RENDERER.md` (FR-*)
  - `docs/BEYOND_RECOMP_RESEARCH.md`
  - `docs/native-renderer/XENOS_RETIREMENT_BACKLOG.md`

**(est.)** marks an estimate.

## Answer in short

1. **"No PM4 at all" is not possible for FM3.** FM3 runs prerecorded D3D
   command buffers. FM3-ReGPU found dozens of them in the heap. They carry
   predicated per-tile window fixups, and a tiled command-buffer function
   runs them. Their bytes are PM4 that D3D wrote when they were recorded or
   loaded.
   - Any renderer has to read those bytes, so a pure draw-call renderer
     (the UnleashedRecomp approach) would miss every draw inside a list.
   - What can go is the *per-frame* emulation. A list compiler reads each
     list once and replays its translation. CoD3Recomp does this for Call of
     Duty 3, and Pinyon's DL design planned the same for FH1.
   - What share of FM3's drawn draws come from lists is **unknown**. FH1's
     55-65 % estimate doesn't transfer, because the two games share about
     7 % of their code (CB-0.2).
2. **Some Xenos work stays under any design.** The game depends on it:
   - shader microcode translation;
   - texture untiling and decoding;
   - the EDRAM behaviour FM3 uses: per-tile depth-only draws (EDRAM mode 5),
     copies into 16_16 textures, and resolve chains;
   - the fence, interrupt and vblank protocol the title polls;
   - the four resolves the CPU reads (CB-29): road strips, two car-picture
     sizes and liveries.

   So the realistic goal is to retire the PM4 decoder, the register file,
   draw-state derivation and the 512 MB guest-memory mirror. Shader and
   texture translation and the native executor's surface, resolve and
   present code stay. Those are already native today.
3. **The payoff is CPU, and the low-end target is mostly GPU-bound.** The
   perf CSVs give the pool a D3D-level renderer would cut:

   | Run | Decoder | Recorder | Submission | Process | Frame time |
   |---|---|---|---|---|---|
   | multivac, uncapped, split command thread | 3.4-4.8 ms | 2.9-3.4 ms | 1.4-1.7 ms | 15.6-20.1 ms | 3.4-5 ms |
   | blindvac, low-end race (record thread off, so the decoder records too) | 9.4 ms | (in the decoder) | 2.0 ms | 31.6 ms | about 21 ms |

   - What a D3D-level renderer removes is mostly the decoder's share:
     packet parsing, register writes, state derivation. The recorder's
     per-draw Vulkan work stays.
   - Net of a 30 % fallback and the cost of capturing state natively, that
     is about 2-3 ms of CPU a frame on multivac and 3-4 ms on blindvac
     **(est.)**.
   - **blindvac:** the low-end race spends 9.4 of about 21 ms a frame on the
     decoder thread, so that thread isn't the limit. Shading is: a smaller
     scene gave +10 %, and CPU cuts such as relaxed atomics became idle
     time. It isn't purely GPU-bound, though. The split command thread gave
     +5 % on the grid, and the i5-8250U shares its 15 W between the CPU
     and the iGPU. How much CPU savings would lift the iGPU's clocks is
     **unknown**, and NR-0.3 measures it.
   - **multivac:** the gain is headroom at the cap and a higher uncapped
     ceiling, which is already 265-290 fps. With the command thread split,
     the recorder and the hand-off limit as much as the decoder does, so
     the uncapped gain is bounded by the recorder and **unknown**.
4. **Pinyon's FH1 results set the prior, though not FM3's verdict.** On FH1:
   - about 60 % of the per-draw host cost survives a D3D-level renderer
     (pipelines, constants, descriptors, the draw itself);
   - DL-3, the whole frame at the D3D level, saved about 0.9 ms against a
     3 ms gate;
   - FR-3 to FR-6 (replay and merged renderers) closed by measurement;
   - the lesson: "only fewer draws move the GPU threads".

   FM3 is another engine, so the gates have to be measured again. Expect the
   same shape.
5. **ReGPU's "1 µs a draw" isn't evidence that our layer is slow.**
   FM3-ReGPU is also a PM4-level layer. On the same machine, uncapped, it
   used the same CPU as Cobalt (194 fps on 4.0 cores, against 214 on 4.1;
   CB-0.3).
   - BASELINE's "about 5 µs a draw against ReGPU's 1 µs" doesn't compare like
     with like. Ours was capped, and counts the decoder together with inline
     Vulkan recording on a 5800X. Theirs is the draw thread alone on a
     9800X3D.
   - The evidence that removing PM4 gains little is Pinyon's DL results
     (point 4), not this comparison.

**Recommendation: don't start a native renderer now.** Keep the hybrid, and
land the per-draw front-end cuts first (CB-8 register-write skip, CB-9,
CB-10 async present, CB-11 to CB-14; issues #9, #11 and #14). They go after
the same cost for a fraction of the work, and they shrink the pool a native
renderer would target.

Open NR-0 only when one of these becomes a target:

- high-refresh desktop play past about 300 fps;
- a CPU-limited machine: a 2-core laptop, or the Deck or Android once
  Cobalt runs there. On Pinyon those were the CPU- and power-bound devices;
- blindvac, if NR-0.3 shows that freeing the CPU raises the UHD 620's frame
  rate under the shared power budget.

If NR-0 passes, the shape is the **hybrid at the D3D seam** below, with the
PM4 decoder kept as a whole-pass fallback.

## What is native today and what is still Xenos

Cobalt renders through ShiftGlue's FH1 native executor (`rexgpu-fh1`), which
replaced Xenia's Xenos backend in Pinyon in September 2026. It renders FM3
without game hooks.

| Native already (executor) | Still Xenos emulation |
|---|---|
| EDRAM surfaces as host images, clears, resolves, the swap | PM4 decode and the register file (base command processor) |
| Untiled predicated tiling (`fh1_untile_predicated_tiling`, on in Cobalt) | Per-draw state derivation from registers |
| Resolves the CPU reads (`fh1_readback_resolve_sizes`) | 512 MB guest-memory mirror with write watch (about 84 µs a frame) |
| Presenter, pipeline cache | Tiled texture cache, keyed on guest fetch constants |
| | A shader ABI that reads Xenos fetch and float constants |

The fence, interrupt and vblank protocol lives in the base command processor.
It isn't Xenos emulation in the costly sense, but any design has to keep it.

The sampled profile of GPU Commands has no single hotspot. The cost spreads
over the draw path: `IssueDrawImpl` 10 %, `ExecutePacket` 7 %,
`UpdateBindings` 6 %, register writes from memory 8 %, `memcpy` about 6 %
(BASELINE, "Split command thread").

## How FM3 reaches the GPU

| Claim | Confidence | Source |
|---|---|---|
| D3D9 from an XDK is linked into the executable. Its range (0x82400000-0x825FFFFF) matches FH1's only 10-13 % (27-30 % fully masked), so FH1's D3D addresses don't map | confirmed | BASELINE, CB-0.2 |
| Prerecorded command buffers, dozens in the heap, with predicated per-tile window fixups (`SET_CONSTANT` of window offset and scissor, one per tile) | confirmed | FM3-ReGPU `NOTES.md` session 26, ReGPU patch `regpu-window-fixup-union` |
| A tiled command-buffer function `82855870`, per-draw tile masks `8271CA40`, predication masks `82850280` | probable | FM3-ReGPU session 26 |
| Three static tiling scenarios at `82BF60D0`: 4x in 3 tiles, 2x in 2 tiles, 1x in 1. The front end runs 0, races run 1 | probable | FM3-ReGPU session 26 |
| A depth-only draw (EDRAM mode 5) predicated on one tile's bins, in that tile's own EDRAM rows | confirmed | BASELINE, untiled scene |
| A 16_16 colour target resolved into a 16_16 texture (EDRAM mode 6, the copy path), one to three times a frame. The executor's resolve shader now has a 16_16 destination | confirmed | BASELINE, Ladera |
| CPU-read resolves: road strips 32x512, car pictures 512x256 and 256x128, liveries 2048² and 1024² (deferred) | probable (theirs, not re-checked here) | FM3-ReGPU `src/gpu_host.cpp`, CB-29 |
| About 1,500 draws a frame untiled on the grid (1,975 tiled) | confirmed | BASELINE |
| Whether the engine draws through one device class with a vtable, as FH1's `CD3D9GraphicsDevice` does, or inlines D3D's state setters | **unknown** | |
| Share of drawn draws from lists against immediate calls, and whether lists are re-recorded every frame | **unknown** | NR-0.2 |
| No memory export: `memexport_draws` is 0 in every recent perf CSV (grid, season race, blindvac low-end) | probable | `.local/logs/*.csv` |
| Occlusion queries | **unknown** | |

The decoder half of Pinyon's DL-0.1 census is already in ShiftGlue
(`src/graphics/d3d_census_decoder.cpp`). It tags every drawn draw by the
buffer it is in, but the class comes from marks the game side writes at
FH1's D3D entry points. Without FM3 hooks every draw comes out as
"unknown buffer". `.local/dumps/grid.fh1dump` can't answer the question
either, because the dump format flattens indirect buffers.

One hook-free first look exists. The perf CSV has the replay probe's
counters, `replay_probe_drawn_in_ibs`, `_in_repeat_ibs` and
`_in_skippable_repeat_ibs` (drawn draws inside indirect buffers, and inside
ones whose address and bytes repeat). They read 0 in every run so far,
because the probe was off. Turning it on for one grid and one race run gives
an upper bound on the list share before any FM3 RE. That is NR-0.0b.

## The options

| Rung | What | Removes | Keeps | Effort |
|---|---|---|---|---|
| **L0** Hybrid plus front-end cuts | Today's executor; CB-8 to CB-14, CB-10 | Repeated register writes, shader reloads, wakes, cache sweeps | Everything below | S-M each. Measured elsewhere: +8.1 %, +2.4 %, +17.9 % |
| **L1** Hybrid at the D3D seam | Immediate draws taken at FM3's D3D entry points. A list compiler translates each command buffer once, keyed on the list and its fixups, and replays it with the caller's state. A CoD3-style reader that executes nothing handles packets copied into lists | PM4 parsing and state derivation for the draws it sees; tile replays | Shader and texture translation, the executor's surfaces and resolves, the fence protocol, the PM4 decoder as a **whole-pass** fallback | L-XL, FM3-specific RE |
| **L2** D3D level only | L1 with the decoder removed | The decoder, register file, mirror | A PM4 *reader* for lists at record time | L1 plus a fallback share of 0 on every mode |
| **L3** Owned renderer | Draw FM3's scene from the game's own data, below D3D (Pinyon B4/B5) | The D3D layer for the passes it owns | Everything else | Multi-month. FH1's FR-3 to FR-6 closed by measurement |

Downpour's ReXGlue attempt is the warning for L1. A hybrid that draws single
draws on top of the emulated GPU was a dead end for it: missed draws, and
buffers freed while queued work still used them. So the fallback hands over
whole passes or frames, never single draws.

## Cost ceiling

The decoder, recorder and submission columns are per-frame means from the
perf CSVs. They skip the first third of each run, so some menu frames
remain. The savings are estimates.

| | multivac, uncapped, split thread | blindvac, low-end race, 60 cap |
|---|---|---|
| Draws a frame (`draw_calls`) | 1,620-1,820 | about 1,080 |
| Decoder CPU | 3.4-4.8 ms | 9.4 ms (includes recording) |
| Recorder CPU | 2.9-3.4 ms | n/a |
| Submission busy | 1.4-1.7 ms | 2.0 ms |
| Process CPU | 15.6-20.1 ms | 31.6 ms |
| Limit | decoder, recorder and hand-off together | the GPU (shading), with the shared 15 W budget unclear |
| Saved by L1 at a 30 % fallback, with Pinyon's surviving per-draw cost | about 2-3 ms **(est.)** | about 3-4 ms **(est.)** |
| Frame-rate effect | bounded by the recorder, unknown | none expected, unless the iGPU gains power headroom (NR-0.3) |

The GPU side doesn't need L1. The uploads that end render passes (352 of
441 renderings a frame were ended by a guest-memory copy on the multivac
grid) and the EDRAM surface cost are executor work. Writing uploads from the
CPU instead (`vulkan_shared_memory_host_direct`) removed those breaks but
lost overall on multivac, and gained nothing on blindvac (113 to 105
breaks), so this problem is open in the hybrid as well. CB-23 to CB-26 are
the candidates.

## Items, if the trigger comes

Each item has a kill line. Stop at the first item that fails.

| Item | What | Gate (go) | Kill | Size |
|---|---|---|---|---|
| NR-0.0 | Land L0 first (CB-8, CB-9, CB-10, CB-11 to CB-14), then re-measure the decoder and recorder per draw at the cap and uncapped | A new baseline for NR-0.2 | none | M |
| NR-0.0b | Turn the replay probe on (hook-free) for one grid and one race run, and read `replay_probe_drawn_in_*` | Drawn draws inside indirect buffers, and inside repeating ones: an upper bound on the list share | none, informs NR-0.2 | S |
| NR-0.1 | Find FM3's D3D seam: `RunCommandBuffer`, the begin and end recording brackets, the fixup dispatchers, the draw entry points, and whether an engine device class exists. Start from FH1's records under a looser masked hash, then strings and xrefs. Record each result | All found | No single draw entry point, or state setters inlined without dirty bits: L1 can't see state | S-M |
| NR-0.2 | Source census: port DL-0.1's game-side marks to the NR-0.1 addresses. The decoder half exists. Runs: grid, race (`bench_race.ps1`), menus, livery editor | Fallback share 30 % or less, no "other" writes into lists, and the visible draws carry at least 5 ms of decoder plus recorder CPU at the cap | Fallback over 50 %, or under 3 ms carried | M |
| NR-0.3 | Wrong-image ceiling (DL-1.1): skip decode and recording for the visible draws, in-run ABBA (`tools/ab_windows.py`), on multivac and on blindvac's low-end race | Process CPU falls by at least visible draws × 1.7 µs (native cost) + 2 ms. On blindvac, also report whether the frame rate moves | Below that on both machines | S |
| NR-1 | Fidelity pilot: the HUD pass through L1, against captures | Captures within A/A; p99 no worse | Any mismatch the pass can't explain | M |
| NR-2 | One slice: the car pass (about 183 draws a car per ReGPU), lists included | At least -2 ms of CPU in-run over three pooled runs; captures within A/A | Under 1 ms | L |
| NR-3 | Whole frame, decoder as a whole-pass fallback with an explicit count | NR-2's gates on grid, race, menus, photo mode and the livery editor | | XL |
| NR-4 | Retire the decoder (L2) | Fallback count 0 over the whole route set for a release cycle | | M |

Method: the ABBA windows and median frame time from BASELINE ("A/B in one
boot"). Draw counts move between runs, so compare per-draw or in-run, and
compare CPU savings at the cap (Pinyon's lesson: uncapped CPU scales with
frame length).

## Risks

- **Per-game work.** None of the D3D-level renderers in the prior art is
  reusable across games. ShiftGlue's executor serves Pinyon, Lavender and
  Cobalt; an L1 renderer would be FM3's alone.
- **Fidelity.** FM3 leans on EDRAM aliasing and per-tile predication (above),
  which other D3D-level projects dropped and then had to add back by hand
  (Deadly Premonition).
- **The census can come back worse than FH1's.** If FM3 re-records most of
  its lists every frame, a record-time translation pays every frame, and L1
  shrinks to the replay probes Pinyon already rejected.

## Verified FM3 UC (`v0.0.0.8`) Native ForzaTech RE Findings

Clean-room summary of retail FM3 Ultimate Collection findings used by Cobalt
Shift and `shift-engine` (full addresses and tables live in
`config/mod/fm3-symbols.toml`):

- **Xenos 0-based `D3DRS_*` render states (`grid.fh1dump` + PPC audit):**
  Indices `40/44/48` (Z), `56` (cull mode `0/2/6`), `60/64/72/76/80/84/88`
  (blend, `80=BLENDOP`), `96/100/104` (alpha test), `108` (stencil), and `360`
  (scissor) match FH1/FH2. Indices `208` and `308` are not `cull_mode` or
  `blend_op`. `sub_827AFB10` (`RestoreD3DState`) restores constants, viewport,
  and lights only; pass `D3DRS_*` come from the D3DXEffect techniques cached
  by `sub_827AE110`.
- **UI4 2x MSAA (`RB_SURFACE_INFO=0x14010500`):** In `grid.fh1dump`
  (`#1838..#2017`), all 41 `VectorFont` draws and the `193x186` minimap
  overlay render into a 2x MSAA target (`pitch=1280`). Switching Native's UI4
  executor to `VK_SAMPLE_COUNT_2_BIT` with resolve lifted live FM3 `compare=5`
  (with `--cobalt_ui4_passive_capture=true`) from `25.96/30.29 dB` to
  `55.49 dB` UI (`74.83 dB` full, `SSIM 0.999997`, `IoU 0.99972`, `max=3 LSB`)
  on the driving HUD/minimap and `56.26 dB` UI (`70.41 dB` full,
  `SSIM 0.999998`, `IoU 0.99983`, `max=2 LSB`) on the Pause menu.
- **Showroom wheel steer & cockpit assets:** `CCarPresentation` `vt[29]`
  (`0x825910E8` -> `0x8258F250`) stores `steer_wheel_rad` at `pres+4640`, and
  `vt[25]` (`0x821FC6C0`) stores wheel transforms at `pres+144+w*64`.
  `ACU_66_ARX01b_08`'s `_cockpit.carbin` bundles its steering column inside
  the `steering_wheel` part (`dz=0.3311 m`), while `carattribs.xml` gives
  `DriverHandsSteeringWheelOverride=0.220000` (diameter). `FOR_Fiesta_09`
  extracts cleanly at `tilt=24.94 deg`, `radius=0.1751 m`,
  `Use10_2Animations=0`. `shaders_v11.fxobj` cockpit materials output `1.0x`
  diffuse with zero `prt_vis` attenuation (`Normal.xml` `MinShadowValue=1.50`
  for `cockpit_plastic`, `0.25` for bump plastic/leather/stitching).
  `Apendages{Fabric,Piping,Logo,Suede}.fxobj` drive `DriverHands` with FXLite
  float defaults and `Media/Cars/Driver/Driver.xds` (`512x512 DXT5`).
  `AmalfiGP` `ANIM_FLAG_*` shaders swap `s0` (`FlagBumpSampler`) and `s1`
  (`Diffuse_TextureSampler`).
- **Retail audio (`FSB3`, `Tires.fev`, `CrownJewel.fev`):** `166/379` FM3
  `.fsb` banks (including `FOR_Fiesta_09` `4N2_SVTF_Int.fsb`) use `FSB3`
  (`ver=0x30001`). `Tires.fev` uses a unified single-event layout with
  `TireVelocity` (m/s), `gameTire=1.0`, `kFm3TyreEventLevel=0.60`, and
  `16/22.05/24 kHz` subsounds (requiring cubic resampling for 8–16 kHz).
  `CrownJewel.fev` lives under `media/audio/tracks/<world>/` and uses
  `"PreRace"` plus 2-layer opposite-panned `Track2D/W2D_AMBGen`. Live FM3
  paired audio parity (`4060C8B3`) improved from `69.17%` to `76.36%`,
  `|ΔLUFS| 2.26 -> 1.44 dB`, `min_env 0.339 -> 0.622`, and `max_oct 12.97 ->
  5.68 dB` (passing `<= 6.0 dB`).
- **Android Turnip GMEM default:** On Android with Native ForzaTech enabled
  (`cobalt_native_renderer != "xenos"`), `src/cobalt_shift_app.h` now defaults
  `android_gpu_driver_sysmem` to `"false"` unless explicitly overridden in
  CLI/TOML, keeping Adreno on-chip GMEM tile binning enabled (matching
  `horizon1-recomp`'s Odin 2 Portal 60 fps fix).
