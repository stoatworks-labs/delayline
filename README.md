# delayline

> **AI-assisted project.** This codebase was created with [Claude](https://claude.com/claude-code)
> (Anthropic), directed and reviewed by a human author. Its behaviour is measured rather
> than asserted: an offline harness drives the plugin's own class in a headless GL context
> and checks each claim against a model of its own. Every pixel shows exactly the frame
> its delay names, for all eight delay maps at every History Res, with none wrong out of
> 921 600. A still picture comes through bit for bit at every setting. A moving thing is
> stretched and leaned by the closed form, within its derived bound. 15 negative controls
> and 24 one-character mutants prove the checks can fail. It has **never been loaded into
> Resolume**, on any platform. The full rundown is under [Status](#status).

Every pixel on its own delay line, as an FFGL effect for [Resolume](https://resolume.com)
Arena and Avenue. Put a camera on someone and they melt: their head is now, their feet
are a second and a half ago, and every arm-wave leaves a ribbon. The room behind them
doesn't move, so it doesn't change.

![A dim room with panelled walls and colour bars along the floor. A figure in a red top and blue trousers is drawn as one long diagonal ribbon from a head at the top to feet far to the right, and a yellow square at the top right is bent into a curved fan.](docs/looks/vertical.png)

<sub>Rendered by `dytest`, the offline harness, not captured from Resolume. Its synthetic
test clip, 4 s in at 60 fps, with the defaults: Vertical, Depth 1.5 s. The figure is
walking right to left and waving; the clip without the effect is
[`docs/looks/clip.png`](docs/looks/clip.png).</sub>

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

With a map whose delay grows across the frame at g frames per pixel, a thing moving at v
pixels a frame is drawn **1/(1 + v·g)** its size along the map. Moving towards the long
delays squashes it; moving towards the short ones stretches it (half a delay-step a frame
against the map, and it's twice as long). A thing moving across the map leans **v·g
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

**v0.1.0**, not released. Measured offline on one Mac; never run in a host.

### Measured offline, on macOS

`tools/verify.sh` passes on this machine (Apple Silicon, macOS 26) against a fresh
universal Release build, dated 2026-12-12. It runs every picture check at **two
rasters**, 1280×720 and 320×180, and again on **Apple's software renderer** at 320×180.
What it establishes:

| check | result |
| --- | --- |
| `--static` | a still picture (with alpha) through all 8 maps, Blend on and off, two depths, Invert and Quantise, at Full, Half and Quarter: **0 values** differ, both rasters |
| `--map` | every map in [0, 1] and against its closed form (atan2 and hypot in double for Radial and Angular, the hash recomputed for Noise, Rec. 709 for Luma), worst 0.88 of its bound; a card that is a different code every frame: **0 of 921 600** pixels hold the wrong frame for any map at Full, Half or Quarter with Blend off, and with Blend on every pixel is the blend of the two frames either side (worst 0.03 of its bound); also Invert, Quantise 6, Depth in beats at 100 BPM and bars at 150; Noise drifting a pixel a frame and Bands drifting 0.7 repeats a second, to the bound |
| `--shear` | Horizontal, 60 frames across the frame: a ramp moving with the map at v·g = +0.5 is drawn **0.6667** its size (1/(1 + v·g) = 0.6667), against it **2.0001** (2.0000); moving across it leans **+0.5001** and **−0.5002** rows a column (±0.5000); both rasters, Blend on and off, all within their bounds |
| `--prime` | the first frame at every History Res is the clip (0 pixels differ, 0 black); after a resize, History 1.0 → 1.6 s and Full → Half, every pixel holds a frame from the reallocation on: **0** wrong, **0** black |
| `--ring` | the ring is the plan at every History Res; Depth 3 s in 0.5 s of History reads 30 frames back; 2 s of History is 130 frames at 60 fps and 66 at 30; a 59.94 fps host with ±2 ms of jitter on every timestamp reads within **0.78%** and keeps one ring for 1200 frames |
| `--plan` | the frame-rate estimate, the ring's memory at 720p, 1080p and 4K, the 1 GiB budget and the driver's layer limit, Depth's clamp and units, the drift's reduction |
| `--clock` | a host clock 499 217 238 ms into its session renders the same take as one starting at 0: Vertical to the bit, Noise and Bands within 1e-5 |
| `--mix0` | Mix 0 on the moving clip with alpha, all 8 maps, every History Res: **0 values** differ |
| `--state` | the host's GL state comes back across a resize, texture units and array bindings included |
| `--negative` | **15** deliberately wrong models, **15** caught |
| mutation | **24** one-character mutants of the shipped GLSL and C++, **24** caught |
| `tools/sweep.py` | all **16** controls measurably change the picture on the moving clip |
| shaders | all 5 compile through `glslc`, not only through Apple's driver |
| the bundle | universal (`x86_64 arm64`), exports `plugMain`, ad-hoc signs; `oxbow` reports `SW Delayline` / `DY01` / `effect` and renders 120 frames through `plugMain` |

Each bound is worked out from what can legitimately move a pixel: float rounding of the
map and of k = d × Depth (a pixel within 64 ulps of a rounding boundary is counted and
skipped, at most 157 of 921 600), the 8-bit codes, and half a frame's travel with Blend
off. AGENTS.md has each one.

On Apple's software renderer an 8-bit texel comes back one float bit off code/255, so
frame checks there allow 2⁻²⁰, a four-thousandth of one 8-bit step (any two frames the
checks use differ by at least 44).

### Memory

The ring is RGBA8, History × fps + 1 frames with a sixteenth and two more of headroom,
held to 1 GiB. At the default History of 2 s and 60 fps:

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
| 720p | 0.18 ms | 0.23 ms | 0.21 ms |
| 1080p | 0.28 ms | 0.22 ms | 0.22 ms |
| 4K | 1.05 ms | 0.93 ms | 0.96 ms |

Luma with Map Smooth at 0.5 adds the blur (0.41 ms at 1080p Half). Allocating and
priming a ring is a one-off hitch, and the slowest number here: about 20 ms at 720p,
20–45 ms at 1080p Quarter and Half, 50–130 ms at 1080p Full, 60–105 ms at 4K (two
runs; it varies with what else the GPU is doing). It happens on load, on a resize, and
when History or History Res changes, so History is a set-and-leave control. macOS figures only.

### Not established

It's **never been loaded into Resolume**: on this Mac it has only been measured offline
against the plugin's own class in a headless CGL context, plus an `oxbow` load. Nobody
has seen how Sync follows Arena's transport, how Resolume's real frame timing sits with
the frame-rate estimate, what a GPU other than this Mac's makes of it, or what a 1 GiB
ring does next to Resolume's own memory. The Windows build is written and has never
been compiled.

Not in 0.1.0:

- A second input as the delay map (the Resolume mixer form).
- Audio-driven delay.
- OpenFX.
- The browser demo.
- The user guide.

AGENTS.md lists what else is assumed.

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
