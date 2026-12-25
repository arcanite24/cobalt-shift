# Cobalt Shift

A native PC port of the Xbox 360 version of **Forza Motorsport 3**. It is the third port in the
series, after [Pinyon Shift](https://github.com/arcanite24/pinyon-shift) (Forza Horizon 1) and
[Lavender Shift](https://github.com/arcanite24/lavender-shift) (Forza Horizon 2).

**Goal:** the best performance and the lowest hardware requirements we can reach. Exact console
behaviour comes second.

**Status:** playable: menus, career, Disc 2 tracks/cars, and races run on the promoted
**Native ForzaTech** Vulkan 1.3 renderer (`shift_forzatech_render.dll`, ABI v24, Stage 4 HUD
bypass default) and native FMOD audio backend (`shift_forzatech_audio.dll`, ABI v7). Xenos PM4
remains available via `--cobalt_native_renderer=xenos`, lockstep comparison (`--cobalt_native_renderer_compare=1..5`),
and F12 synchronized dual-capture. Verified FM3 UC `v0.0.0.8` symbols and struct offsets live in
`config/mod/fm3-symbols.toml` and are validated by `ctest` (`11/11` unit & negative-control suites).

- [AGENTS.md](AGENTS.md): Zero-Guessing RE law, guest-authoritative single-subsystem contract, and 5-layer parity workflow.
- [docs/RESEARCH.md](docs/RESEARCH.md): what to take from other 360 recomp projects (items CB-*).
- [docs/NATIVE_RENDERER_RESEARCH.md](docs/NATIVE_RENDERER_RESEARCH.md): whether FM3 can drop the
  PM4 emulation for a D3D-level renderer (items NR-*).

You bring your own copy of the game. This repository never contains game files, disc images,
dumps, generated code or extracted shaders. `tools/cobalt_setup.py` lays your discs out under
`.local/game` (git-ignored):

```
python -I tools/cobalt_setup.py disc    "<Disc 1 (Play Disc) iso>"
python -I tools/cobalt_setup.py disc2   "<Disc 2 (Content Install Disc) iso>"
python -I tools/cobalt_setup.py codegen
```

Disc 2 is optional. With it, the first run installs its eight content packages (the extra cars
and tracks, 3.4 GB) into `.local/game/content`, which every profile shares, and the game no
longer asks for the disc. `--cobalt_disc2_content=false` hides them again.

What this port, Pinyon Shift and Lavender Shift learned along the way is collected in
[Recompiling Xbox 360 Games](https://neri.deimos.studio/recomp/).

## Licence

Only independently authored project files are licensed under the
[BSD 3-Clause License](LICENSE). Microsoft, Xbox, Turn 10 Studios, *Forza Motorsport 3*, and
third-party code and dependencies remain the property of their respective owners; the hooks
ported from FM3-ReGPU keep its MIT licence ([Third-party notices](THIRD_PARTY_NOTICES.md)).
Cobalt Shift is not affiliated with or endorsed by them.
