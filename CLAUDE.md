# delayline

Every pixel on its own delay line, as an FFGL effect for Resolume Arena/Avenue. The last
few seconds of the clip live in a GPU texture array (the ring), and a delay map decides
how far back each pixel reads: a moving person melts into ribbons, a still room stays
put. C++/GLSL, CMake MODULE → universal `.bundle` (macOS). MIT. ID `DY01`, display name
`SW Delayline`.

Read `AGENTS.md` before touching the ring's plan, the recording schedule, the time
lookup, the detail key, the frame-rate estimate or the drift.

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
- Cues for the video: `--script cues.txt` with `--pipe`/`--film`, lines `frame  Name  value` (ranged
  controls ramp between cues, options and booleans step).

## Verify
- Everything: `tools/verify.sh` (fresh universal build, every check at 1280x720 and
  320x180, again on Apple's software renderer, the negative controls, the mutants, the
  sweep, lipo, plist, ad-hoc signature, `oxbow probe` and `selftest`, the bench).
  `OXBOW=` points at an oxbow binary; the default is
  `~/dev/delayline-tools/oxbow-build/oxbow`, built out of tree from
  `~/Projects/resolume/oxbow`.
- **The picture**: `--static` (a still picture bit for bit, every map, every History
  Res), `--map` (every map against its closed form and in [0, 1]; every pixel the layer
  recorded nearest t − τ, exactly, and within one recording interval of it by the
  host's timestamps, or the two either side blended by time; at 60 fps, and at 118 and
  144 with ±2 ms jitter), `--shear` (the stretch 1/(1 + v·g) and the lean v·g, both
  directions, Blend on and off, at 60/118/144 fps), `--freeze` (frozen, the output is
  bit for bit still for 120 frames at 60/118/144 fps with jitter, every map; Noise and
  Bands with Drift above 0 keep sliding, by design).
- **The ring**: `--prime` (first frame and every reallocation: no black, nothing stale),
  `--ring` (the plan, the budget, Depth's clamp, a 30 fps host; the same ring at
  60/118/144 fps for every History Res, allocated once; 1200 jittered frames at 118 fps
  with no reallocation; a 60 → 120 fps switch with no reprime), `--plan` (no GL: the
  frame-rate estimate, the plan at 720p/1080p/4K and at 60/118/144/240 fps, the
  recording schedule, Depth's units, the drift).
- **The rest**: `--clock` (499,217,238 ms vs 0), `--mix0` (Mix 0 is the clip, alpha
  included), `--state`, `--names`.
- The checks can fail: `--negative` (19 wrong models), `tools/mutate.sh` (34 mutants).
- No dead controls: `python3 tools/sweep.py` (16 swept, all live; `--bare` lists the
  ones that only act with another set).
- Render cost and ring memory: `./build/dytest --bench`. The only place a 4K ring is
  allocated; keep 4K out of loops.
- CI (`.github/workflows/ci.yml`): macOS arm64 build, `dytest --list` and `--offline`,
  glslc; a Windows x64 build through vcpkg's GLEW. The repo is public
  (github.com/stoatworks-labs/delayline); its first CI run was green on both.
- Release (`.github/workflows/release.yml`): the fleet's, adapted.
  `tools/wincheck.ps1 -Params 21` (16 controls, the About text and four buttons).

## Notes
- **The ring** (`Ring.{h,cpp}`) is one `GL_TEXTURE_2D_ARRAY`, RGBA8, recorded at most
  `kRecordRate` = 60 layers a second (`RecordSchedule`), History × min(fps, 60) + 1
  layers at the clip's size over 1, 2 or 4, held to 1 GiB and to
  `GL_MAX_ARRAY_TEXTURE_LAYERS`. `Head` is the newest layer and always the clip now
  (each frame opens a layer or rewrites the newest); k back is
  `( Head - k + Layers ) % Layers`, integers only.
- **The delay is looked up by time**: every layer carries its recording time; each
  frame the CPU uploads the ages (R32F, Layers × 1) and the shader binary-searches them
  for τ = d · min(Depth, History). The fps estimate is for the plan only. Frozen, the
  ages cannot change, so the output is still.
- **Every reallocation primes** every layer with the frame being written, so the first
  frame and the first after a resize, a new History or a new History Res are the clip,
  never black and never the old raster.
- **The detail key**: below Full, where the frame k back matches the newest (in the
  ring) to 1/255, the clip as it is now is shown, full size; past 5/255 the ring's;
  linear between. That is why a still picture is bit for bit at Half and Quarter.
- **fps is measured** (for the plan only): the mean of the last 30 intervals within
  0.5–1.5× their median, snapped to 1/1024 fps, 60 until eight intervals.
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
- `source/StoatworksAbout.h` and `ATTRIBUTIONS.md` are generated by the backend's
  sync-about.py and sync-attributions.py: edit the website's projects.json or the
  backend's attributions, never these. The About block's buttons are User guide,
  Project page, Source on GitHub and Support the work.

## Not done yet
- 0.1.0 was run in Arena 7.29.0 on this Mac by Allan (2026-12-12, over REST): 118 fps,
  a 601 MB ring and 3 reallocations at the defaults, and a shimmering Freeze. 0.1.1
  (sampling by time, the 60 a second cap) is the fix, confirmed in Arena 7.29.0 on
  this Mac the same day (README, Status). Windows: the win-lab Arena gate passes (8
  passed, 2 skipped; the carrier is a still, so the controls can't act there).
- Not in 0.1.x: a second input as the delay map (Resolume mixer), audio-driven delay,
  OpenFX, the browser demo.

## Diagnostics

`source/Diag.{h,cpp}`: log file only, no crash handler (this runs inside Resolume).

    ~/Library/Logs/delayline/delayline.YYYY-MM-DD.log
    %LOCALAPPDATA%\delayline\logs\delayline.YYYY-MM-DD.log

`DELAYLINE_LOG_DIR` overrides the folder.
