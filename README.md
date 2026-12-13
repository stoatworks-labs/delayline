# delayline

> **AI-assisted project.** This codebase was created with [Claude](https://claude.com/claude-code)
> (Anthropic), directed and reviewed by a human author. Its behaviour is measured rather
> than asserted: an offline harness drives the plugin's own class in a headless GL context
> and checks each claim against a model of its own. Every pixel shows the moment its delay
> names, judged by the host's own timestamps, for all eight delay maps at every History
> Res, at 60, 118 and 144 fps. A still picture comes through bit for bit at every setting,
> and a frozen one holds bit for bit. A moving thing is stretched and leaned by the closed
> form, within its derived bound. 19 negative controls and 34 one-character mutants prove
> the checks can fail. In **Resolume Arena 7.29.0 on macOS**, 0.1.0 showed two bugs and
> 0.1.1 was run again to confirm the fix: one 257 MB ring at Arena's ~120 fps, Freeze bit
> for bit, and the delay at 1.503 s a frame height against Depth 1.50. The full rundown
> is under [Status](#status).

Every pixel on its own delay line, as an FFGL effect for [Resolume](https://resolume.com)
Arena and Avenue. Put a camera on someone and they melt: their head is now, their feet
are a second and a half ago, and every arm-wave leaves a ribbon. The room behind them
doesn't move, so it doesn't change.

![A dim room with panelled walls and colour bars along the floor. A figure in a red top and blue trousers is drawn as one long diagonal ribbon from a head at the top to feet far to the right, and a yellow square at the top right is bent into a curved fan.](docs/looks/vertical.png)

<sub>Rendered by `dytest`, the offline harness, not captured from Resolume. Its synthetic
test clip, 4 s in at 60 fps, with the defaults: Vertical, Depth 1.5 s. The figure is
walking right to left and waving; the clip without the effect is
[`docs/looks/clip.png`](docs/looks/clip.png).</sub>

<!-- downloads:start -->

## Download

**[v0.1.1](https://github.com/stoatworks-labs/delayline/releases/tag/v0.1.1)** — prebuilt for macOS and Windows. Pick your platform:

<details>
<summary><b>macOS</b> — Universal (Apple Silicon + Intel)</summary>

| Build | Download | Size |
| --- | --- | --- |
| Universal (Apple Silicon + Intel) · .dmg disk image | [`delayline-0.1.1-macos-universal.dmg`](https://github.com/stoatworks-labs/delayline/releases/download/v0.1.1/delayline-0.1.1-macos-universal.dmg) | 228 KB |
| Universal (Apple Silicon + Intel) · .zip archive | [`delayline-macos-universal.zip`](https://github.com/stoatworks-labs/delayline/releases/latest/download/delayline-macos-universal.zip) | 187 KB |

</details>

<details>
<summary><b>Windows</b> — x64</summary>

| Build | Download | Size |
| --- | --- | --- |
| x64 · .exe installer | [`delayline-0.1.1-windows-x86_64-setup.exe`](https://github.com/stoatworks-labs/delayline/releases/download/v0.1.1/delayline-0.1.1-windows-x86_64-setup.exe) | 251 KB |
| x64 · .zip archive | [`delayline-windows-x86_64.zip`](https://github.com/stoatworks-labs/delayline/releases/latest/download/delayline-windows-x86_64.zip) | 122 KB |

</details>

All builds, checksums and release notes: [github.com/stoatworks-labs/delayline/releases](https://github.com/stoatworks-labs/delayline/releases).

macOS builds are signed and notarised and open normally. The Windows builds are unsigned, so SmartScreen warns once.

<!-- downloads:end -->

## Video

> **Photosensitivity warning:** at some settings this effect can turn a clip's flashes into
> more flashes. Measured frame by frame, nothing in the video goes over three flashes a
> second.

[![Delayline: every pixel on its own delay line, for Resolume](docs/video-thumb.png)](https://www.youtube.com/watch?v=T2hfZwTe0ic)

## The one idea

**Every pixel is its own camera, and each camera is running late by a different amount.**

The plugin keeps the last few seconds of the clip. For each pixel it reads the moment a
*delay map* names: the top row now, the bottom row Depth ago, say, and everything between
in between. That's it.

Where nothing moves, every moment looks the same, so the picture comes through unchanged.
Where something moves, different parts of it are read from different times, and it's
drawn where it *was*: stretched, squashed, leaning or melted along the map. Nothing is
warped on purpose. Slit-scan photography does the same with a line; this does it with
the whole frame at once.

## What falls out

With a map whose delay grows across the frame at g seconds per pixel, a thing moving at v
pixels a second is drawn **1/(1 + v·g)** its size along the map. Moving towards the long
delays squashes it; moving towards the short ones stretches it (v·g = −0.5, and it's
twice as long). A thing moving across the map leans **v·g
pixels per pixel**. A walking person under Vertical leans by how fast they walk, and an
arm swinging up stretches while one swinging down squashes. Quantise turns the map into
strips, each a plain delayed copy of the clip, with seams where moving things jump.

## Looks

All from `dytest`'s moving test clip (a figure walking and waving, colour bars scrolling
along the floor, a square turning top right), 960×540, 4 s in. Add each `--set` to
`./build/dytest --size 960x540 --frames 240 --out look.png`.

| Look | Settings |
| --- | --- |
| [The clip, untouched](docs/looks/clip.png) | `--set Mix=0` |
| [Vertical (the defaults)](docs/looks/vertical.png) | none |
| [Horizontal](docs/looks/horizontal.png) | `--set Map=Horizontal` |
| [Radial, 2 s deep](docs/looks/radial.png) | `--set Map=Radial --set Depth=0.5` |
| [Angular](docs/looks/angular.png) | `--set Map=Angular --set "Centre Y=0.55"` |
| [Luma, smoothed](docs/looks/luma.png) | `--set Map=Luma --set "Map Smooth=0.6"` |
| [Noise](docs/looks/noise.png) | `--set Map=Noise --set "Map Scale=0.3"` |
| [Bands](docs/looks/bands.png) | `--set Map=Bands --set "Map Scale=0.2" --set Angle=0.25` |
| [Quantised, 8 strips](docs/looks/quantised.png) | `--set Quantise=0.25` |
| [Diagonal, inverted, no blend](docs/looks/diagonal-invert.png) | `--set Map=Diagonal --set Invert=1 --set Blend=0` |

Sliders are 0–1 as the host stores them; options take their names.

## Controls

| Group | |
| --- | --- |
| **Delay** | Map (Horizontal, Vertical, Diagonal, Radial, Angular, Luma, Noise, Bands), Depth (the delay at the map's 1: 0–8 s, 0–16 beats or 0–4 bars), Sync (Free, Beat, Bar: Depth's unit), Blend (between frames, or the nearest), Invert (the map upside down), Quantise (off, or 2–32 steps). |
| **Map** | Angle (Diagonal's and Bands' direction, and Noise's and Bands' drift, 0–360°), Centre X, Centre Y (Radial's and Angular's centre), Map Scale (Noise's cells across the frame's height, or Bands' repeats, 1–32), Map Smooth (Luma's blur, up to 0.08 of the frame's height), Drift (Noise and Bands sliding along Angle, ±2 cells or repeats a second). |
| **History** | History (how much the ring keeps, 0.25–20 s), History Res (Full, Half, Quarter: the ring's resolution), Freeze (stop recording: Depth and the map then scrub the frozen seconds). |
| **Output** | Mix (0 is the clip exactly, alpha included). |

Depth never reaches past History. Below Full, the ring is a smaller copy, but a still
part of the picture is shown at full size: where the past matches the present to an
8-bit step, nothing moved there, so the present is shown. Where something moved, the
past is the ring's resolution. Output alpha is the delayed alpha, so a keyed figure's
melted copy stays keyed.

The defaults are for a person in front of a camera: Vertical, Depth 1.5 s, Blend on,
History 2 s at Half.

## Status

**v0.1.1, 2026-12-12, the first release** (0.1.0 was never released). Measured offline on one
Mac, and in Arena 7.29.0 on the same Mac; on Windows, through the fleet's Arena gate in
Arena 7.27.1 (below).

### What Arena found in 0.1.0, and what 0.1.1 changes

0.1.0 was run in Arena 7.29.0 on this Mac (2026-12-12, driven over REST):

- **The ring broke its memory limit on a 120 Hz display.** Arena drove the plugin at
  about 118 fps. At the defaults (History 2 s, Half, 1080p) the ring grew to 304 frames,
  **601 MB**, past the spec's 512 MB, and reallocated **three times** in the first 15 s
  (130 → 283 → 304 frames), wiping the history each time.
- **Freeze shimmered.** Paused and frozen, two snapshots 0.8 s apart differed by a mean
  of 0.6–4.9 levels (p99 14–58), because the delay was counted in frames at an estimated
  frame rate that wobbles. The delay itself was right: **1.482 s** a frame height,
  against Depth 1.50.

0.1.1 looks the delay up **by time**: every layer the ring records carries the time it
was recorded, and each pixel reads the layer (or the two, blended) at its delay in
seconds. Frozen, nothing changes, so nothing moves. The ring records at most **60 layers
a second**, whatever the host's rate, so its memory no longer depends on the display:
the default is 257 MB at 60, 118, 144 or 240 fps, and a host that switches from 60 to
120 fps keeps its ring. The cost: on a host faster than 60 fps, the delayed parts of the
picture move 60 times a second (Blend still interpolates between recorded moments; the
undelayed part, d = 0, is always the clip now). No new controls.

### 0.1.1 in Arena 7.29.0, on macOS (2026-12-12)

The same run again on the 0.1.1 universal bundle, Arena again at about 120 fps, on
Resolume's `Beat 001.mov`, frames read back with Arena's full-resolution monitor
snapshots:

- **One ring, and it stays put**: 130 frames, **257 MB**, allocated once and never again
  over more than two minutes of playback. The only reallocations were the ones asked
  for: History Res Quarter (64 MB) and a longer History, each back to 257 MB when
  restored.
- **Freeze holds bit for bit**: recorded moving, then frozen and paused, five snapshot
  pairs over 3 s were identical in every pixel on Vertical, Radial, Luma and Diagonal,
  and the frozen picture is a real smear (mean 13.3 levels from the clip under it).
- **The delay is by the clock**: a colour inversion switched on before Delayline, on a
  paused clip, reached each row at **1.503 s** a frame height against Depth 1.50.
- **Every control acts in Arena's output**, each in its own map against a zero noise
  floor: Map, Depth, Blend, Invert, Quantise, Angle, Centre X, Centre Y, Map Scale (Noise
  and Bands), Map Smooth, Drift and Mix; History and History Res by the ring they
  allocate. All 20 parameters as declared, every default as the harness lists it.
- Nothing from Delayline in Arena's log.

### In Resolume Arena 7.27.1, on Windows (the win-lab gate, 2026-12-13)

The fleet's Arena gate (plugin-bench `arena/arenaprobe.py`, expectations in
`expect/delayline.json`) ran the release workflow's Windows build of 1597c2e, whose
code is the tag's, in Arena 7.27.1 on win-lab: a VM with software rendering
(llvmpipe), no GPU and no sound device. **8 passed, 0 failed, 2 skipped**: the DLL
loads and registers as `SW Delayline` (DY01, an effect), it is in Arena's effect
list, its 22 controls (with Arena's Opacity) match their names, order, types, ranges
and defaults, the two names at the 16-character limit are whole, it renders (frame
std 87.4, the carrier through it unchanged), Arena's log is clean, and Arena
survived. The per-control check is skipped, honestly: the gate's carrier is a still
picture, and a delay line over a still is the still, so no control can change it
there (`--static` covers that offline; the Mac run above covers the controls).
Nothing about speed or a real Windows GPU.

### Measured offline, on macOS

`tools/verify.sh` passes on this machine (Apple Silicon, macOS 26) against a fresh
universal Release build, dated 2026-12-12. It runs every picture check at **two
rasters**, 1280×720 and 320×180, and again on **Apple's software renderer** at 320×180.
The synthetic host runs at 60 fps, and at 118 and 144 fps with every timestamp up to
2 ms early or late. What it establishes:

| check | result |
| --- | --- |
| `--static` | a still picture (with alpha) through all 8 maps, Blend on and off, two depths, Invert and Quantise, at Full, Half and Quarter: **0 values** differ, both rasters |
| `--map` | every map in [0, 1] and against its closed form (atan2 and hypot in double for Radial and Angular, the hash recomputed for Noise, Rec. 709 for Luma); a card that is a different code every frame: **0 of 921 600** pixels wrong for any map at Full, Half or Quarter. With Blend off each pixel holds the layer recorded nearest its delay, and that frame is within **13.1 ms** of t − τ by the host's timestamps (bound: one recording interval, 16.7 ms); with Blend on, the two either side blended by their times. Also Invert, Quantise 6, Depth in beats and bars, Noise and Bands drifting; each layer's recorded age within a few µs of the host's |
| `--shear` | Horizontal, Depth 1 s across the frame: a ramp moving with the map at v·g = +0.5 is drawn 1/(1 + v·g) = 0.6667 its size, against it 2.0000; moving across it leans ±0.5 rows a column; both rasters, Blend on and off, at 60, 118 and 144 fps, all within their bounds |
| `--freeze` | frozen while the clip keeps moving: **bit for bit still for 120 frames** for all 8 maps at 60, 118 and 144 fps with jitter, both rasters (Drift 0); Noise and Bands with Drift above 0 keep sliding over the frozen ring, as designed |
| `--prime` | the first frame at every History Res is the clip (0 pixels differ, 0 black); after a resize, History 1.0 → 1.6 s and Full → Half, every pixel holds a frame from the reallocation on: **0** wrong, **0** black |
| `--ring` | the ring is the plan at every History Res; Depth 3 s in 0.5 s of History reads 0.5 s back; History 2 s is 130 layers at 60, 118 and 144 fps at every History Res, allocated once, 60 layers a second (widest gap 20–26 ms); **1200 frames at 118 fps with jitter: 1 allocation, 0 after warm-up**; a host going from 60 to 120 fps: **0** reallocations; 2 s at 30 fps is 66 layers |
| `--plan` | the frame-rate estimate, the ring's memory at 720p, 1080p and 4K and at 60/118/144/240 fps, the 1 GiB budget and the driver's layer limit, the recording schedule (every frame at 60 fps, 60 a second at 118 and 144, never two less than half an interval apart, no burst after a stall), Depth's clamp and units, the drift |
| `--clock` | a host clock 499 217 238 ms into its session renders the same take as one starting at 0: Vertical to the bit, Noise and Bands within 1e-5 |
| `--mix0` | Mix 0 on the moving clip with alpha, all 8 maps, every History Res: **0 values** differ |
| `--state` | the host's GL state comes back across a resize, texture units and array bindings included |
| `--negative` | **19** deliberately wrong models, **19** caught, among them 0.1.0's count-by-frames delay (fails `--map`, `--shear` and `--freeze`) and an uncapped ring (fails `--ring` and `--plan`) |
| mutation | **34** one-character mutants of the shipped GLSL and C++, **34** caught |
| `tools/sweep.py` | all **16** controls measurably change the picture on the moving clip |
| shaders | all 5 compile through `glslc`, not only through Apple's driver |
| the bundle | universal (`x86_64 arm64`), exports `plugMain`, ad-hoc signs; `oxbow` reports `SW Delayline` / `DY01` / `effect` and renders 120 frames through `plugMain` |

Each bound is worked out from what can legitimately move a pixel: float rounding of the
map and of τ = d × Depth (a pixel whose nearest layer is within that rounding of a tie is
counted and skipped), the 8-bit codes, the layers' times to the microsecond, and half
the widest gap between layers with Blend off. AGENTS.md has each one.

On Apple's software renderer an 8-bit texel comes back one float bit off code/255, so
frame checks there allow 2⁻²⁰, a four-thousandth of one 8-bit step (any two frames the
checks use differ by at least 44).

### Memory

The ring is RGBA8, History × min(fps, 60) + 1 layers with a sixteenth and two more of
headroom, held to 1 GiB. At the default History of 2 s, the same at 60, 118 and 144 fps
(and any faster host):

| | Full | Half | Quarter |
| --- | --- | --- | --- |
| 720p | 457 MB | 114 MB | 29 MB |
| 1080p | 1020 MB | **257 MB** (default) | 64 MB |
| 4K | 1012 MB, held to 32 frames (Depth up to 0.52 s) | 1020 MB | 257 MB |

Memory scales with History: 20 s at 1080p Half wants 2.5 GB and is held to 1 GiB (about
8.6 s). Raise History Res to Quarter for long histories.

### Cost

GPU time by `GL_TIME_ELAPSED`, median of 120 frames after a warm-up, at the defaults
(Vertical, Depth 1.5 s, Blend on; the 4K Full ring held to 32 frames), on a GPU shared
with other work, so the small numbers wobble from run to run:

| | Full | Half | Quarter |
| --- | --- | --- | --- |
| 720p | 0.23 ms | 0.23 ms | 0.23 ms |
| 1080p | 0.25 ms | 0.26 ms | 0.26 ms |
| 4K | 0.91 ms | 1.24 ms | 1.27 ms |

0.1.1, from the verify run of 2026-12-12. The time lookup (a binary search of up to 8
steps a pixel for a 130-layer ring) shows at 4K Half and Quarter, 0.93–0.96 ms in 0.1.0
and 1.24–1.27 ms now; elsewhere it is inside the run-to-run wobble. Luma with Map Smooth
at 0.5 adds the blur (0.49 ms at 1080p Half). Allocating and priming a ring is a one-off
hitch, and the slowest number here: about 15–20 ms at 720p, 16–31 ms at 1080p Quarter
and Half, 40 ms at 1080p Full, 43–74 ms at 4K (it varies with what else the GPU is
doing). It happens on load, on a resize, and when History or History Res changes, so
History is a set-and-leave control. macOS figures only.

### Not established

The fixes above were measured against a synthetic host and then confirmed once in Arena
7.29.0 on this Mac (above). Nobody has seen how Sync follows Arena's transport, what a GPU
other than this Mac's makes of it, or what a 1 GiB ring does next to Resolume's own memory.
On Windows it has only run on software rendering, over a still picture.

Not in 0.1.x:

- A second input as the delay map (the Resolume mixer form).
- Audio-driven delay.
- OpenFX.
- The browser demo.

**Flashing.** Delayline adds no light of its own, but it can multiply a clip's
flashes. On Resolume's 33 demo clips the defaults never crossed three flashes a
second; Quantise with Blend off, Luma at a long Depth with Quantise, and Bands with
Drift at its top did on some. The guide has the details.

AGENTS.md lists what else is assumed.

The [user guide](docs/USER-GUIDE.md) ([on the site](https://stoatworks-labs.com/software/delayline/guide/))
covers every control, the maps, recipes and what to do when it looks wrong.

## Build

macOS (universal: Apple Silicon and Intel):

```bash
git clone --recurse-submodules https://github.com/stoatworks-labs/delayline
```

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
```

```bash
cmake --build build
```

```bash
cmake --install build
```

The last one copies `Delayline.bundle` into `~/Documents/Resolume Arena/Extra Effects`.
Restart Arena and it's under Effects as **SW Delayline**.

Windows needs Visual Studio 2022 and vcpkg (for GLEW); see `.github/workflows/ci.yml`.

## Building and testing

```bash
tools/verify.sh
```

That's everything: a fresh universal build, every check at two rasters and on the
software renderer, the negative controls, the mutants, the sweep for dead controls, the
bundle's architecture and plist, an ad-hoc signature, a host's view of it through
`oxbow`, and the render cost. `CLAUDE.md` lists the checks one by one.

Render a frame of your own:

```bash
./build/dytest --out /tmp/delayline.png --set "Map=Radial" --set "Depth=0.5"
```

Or put a clip through it:

```bash
ffmpeg -i in.mov -vf fps=60 -f rawvideo -pix_fmt rgba - | ./build/dytest --pipe --size 1920x1080 --set "Map=Vertical" | ffmpeg -f rawvideo -pix_fmt rgba -s 1920x1080 -r 60 -i - out.mp4
```

## License

MIT. See [LICENSE](LICENSE) and [ATTRIBUTIONS.md](ATTRIBUTIONS.md).

<!-- attributions:start -->
This project is built on other people's work — see [ATTRIBUTIONS.md](ATTRIBUTIONS.md).
<!-- attributions:end -->
