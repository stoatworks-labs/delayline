# delayline

Every pixel on its own delay line, as an FFGL effect for Resolume Arena/Avenue. The last
few seconds of the clip live in a GPU texture array (the ring), and a delay map decides
how far back each pixel reads: a moving person melts into ribbons, a still room stays
put. C++/GLSL, CMake MODULE → universal `.bundle` (macOS). MIT. ID `DY01`, display name
`SW Delayline`.

Read `AGENTS.md` before touching the ring's plan, the detail key, the frame-rate estimate
or the drift.

## Commands (CMake)
- Configure: `cmake -B build -DCMAKE_BUILD_TYPE=Release`
- Fast dev build: add `-DCMAKE_OSX_ARCHITECTURES=arm64`
- Build: `cmake --build build`
- Install to Resolume: `cmake --install build` (writes into Arena's Extra Effects; not run
  by anything in this repo)
- Render offline: `./build/dytest --out /tmp/frame.png` (the moving test clip, 150 frames in)
- List parameters: `./build/dytest --list`
- Set anything by name: `./build/dytest --set "Map=Radial" --set "Depth=0.5"`
- Press something later: `./build/dytest --at 100 "Freeze=1"`
- Film of the test clip: `./build/dytest --film 600 --size 1280x720 | ffmpeg -f rawvideo -pix_fmt rgba -s 1280x720 -r 60 -i - out.mp4`
- A clip through it: `ffmpeg -i in.mov -vf fps=60 -f rawvideo -pix_fmt rgba - | ./build/dytest --pipe --size WxH | ffmpeg …`

## Verify
- Everything: `tools/verify.sh` (fresh universal build, every check at 1280x720 and
  320x180, again on Apple's software renderer, the negative controls, the mutants, the
  sweep, lipo, plist, ad-hoc signature, `oxbow probe` and `selftest`, the bench).
  `OXBOW=` points at an oxbow binary; the default is
  `~/dev/delayline-tools/oxbow-build/oxbow`, built out of tree from
  `~/Projects/resolume/oxbow`.
- **The picture**: `--static` (a still picture bit for bit, every map, every History
  Res), `--map` (every map against its closed form and in [0, 1]; every pixel the frame
  its delay names, exactly, or the blend of the two either side), `--shear` (the
  stretch 1/(1 + v·g) and the lean v·g, both directions, Blend on and off).
- **The ring**: `--prime` (first frame and every reallocation: no black, nothing stale),
  `--ring` (the plan, the budget, Depth's clamp, a 30 fps host), `--plan` (no GL: the
  frame-rate estimate, the plan at 720p/1080p/4K, Depth's units, the drift).
- **The rest**: `--clock` (499,217,238 ms vs 0), `--mix0` (Mix 0 is the clip, alpha
  included), `--state`, `--names`.
- The checks can fail: `--negative` (14 wrong models), `tools/mutate.sh` (22 mutants).
- No dead controls: `python3 tools/sweep.py` (16 swept, all live; `--bare` lists the
  ones that only act with another set).
- Render cost and ring memory: `./build/dytest --bench`. The only place a 4K ring is
  allocated; keep 4K out of loops.
- CI (`.github/workflows/ci.yml`): macOS arm64 build, `dytest --list` and `--offline`,
  glslc; a Windows x64 build through vcpkg's GLEW. Written, never run: this repo has no
  remote. Check the repo's visibility before pushing it anywhere with workflows.
- Release (`.github/workflows/release.yml`): the fleet's, adapted, never run.
  `tools/wincheck.ps1 -Params 20` (16 controls, the About text and three buttons).

## Notes
- **The ring** (`Ring.{h,cpp}`) is one `GL_TEXTURE_2D_ARRAY`, RGBA8, a layer a frame,
  History × fps + 1 layers at the clip's size over 1, 2 or 4, held to 1 GiB and to
  `GL_MAX_ARRAY_TEXTURE_LAYERS`. `Head` is the newest layer; a frame k back is
  `( Head - k + Layers ) % Layers`, integers only.
- **Every reallocation primes** every layer with the frame being written, so the first
  frame and the first after a resize, a new History or a new History Res are the clip,
  never black and never the old raster.
- **The detail key**: below Full, where the frame k back matches the newest (in the
  ring) to 1/255, the clip as it is now is shown, full size; past 5/255 the ring's;
  linear between. That is why a still picture is bit for bit at Half and Quarter.
- **fps is measured**: the median of the last 15 frame intervals, snapped to 1/1024 fps,
  60 until the first interval. Depth and History are seconds (or beats, bars); frames
  are derived.
- **The drift is double on the CPU** (`Timing.h` `Drift`), each axis reduced into the
  256-cell lattice period, Bands' phase into [0, 1), before it reaches the GPU as floats.
- **No trig in the GLSL.** Angle's direction comes from the CPU; Angular's hand is
  Abramowitz and Stegun 4.4.49 (2e-8 rad). Noise is a PCG integer hash, never
  `fract( sin )`. `verify.sh` greps.
- **Every sampler gets a complete texture**, even one the pass will not read: Apple's
  driver logs an "unloadable" texture on a sampler bound to 0.
- Branches, not `mix()`, where a value must come through untouched: Apple's software
  renderer's `mix( x, y, 1.0 )` is a bit off y. Full reads the ring and the luma map with
  `texelFetch`.
- All host parameters are 0..1 and mapped in `Controls.cpp`; options hold the element
  index.
- GLSL reserved words (`patch sample input output filter common active half layout
  flat packed`, `noise1`–`noise4`) must not be identifiers; `verify.sh` greps for them.
- Override `SetTextParameter` to return `FF_SUCCESS` for the About block, or no host can
  instantiate the plugin.
- `delayline_core` is an OBJECT library: the plugin registers itself from a file-scope
  constructor nothing references.
- The macOS build must be universal. Check with `lipo`, never the build log.
- `source/StoatworksAbout.h` and `ATTRIBUTIONS.md` are provisional hand copies (no
  stoatworks-backend entry yet; the About block has no user-guide button). In the fleet
  they are generated: replace them when the backend's sync scripts know this repo.

## Not done yet
- Never loaded into Resolume, on any platform. Measured offline and through `oxbow` only.
- Not in 0.1.0: a second input as the delay map (Resolume mixer), audio-driven delay,
  OpenFX, the browser demo, the user guide.

## Diagnostics

`source/Diag.{h,cpp}`: log file only, no crash handler (this runs inside Resolume).

    ~/Library/Logs/delayline/delayline.YYYY-MM-DD.log
    %LOCALAPPDATA%\delayline\logs\delayline.YYYY-MM-DD.log

`DELAYLINE_LOG_DIR` overrides the folder.
