# AGENTS.md: Delayline

The why. `CLAUDE.md` has the commands; `README.md` the claims and the numbers.

## The idea

Allan asked (2026-12-12) for "a new Stoatworks FFGL effect plugin for Resolume,
`delayline`, to the fleet's standard", from `~/Projects/resolume/specs/SPEC-delayline.md`
and its brief and addendum. The one idea: **every pixel is its own camera, on a delay
line of its own length.** The plugin keeps the last few seconds of the clip and, for each
pixel, reads the moment its delay names:

    out(x, t) = in(x, t − τ(x)),   τ(x) = d(x) · Depth,   d(x) ∈ [0, 1]

d is the delay map. Where nothing moves, every moment is the same moment and the picture
comes through unchanged. Where something moves, different parts of it are read from
different times, so it is drawn stretched, squashed, leaning or melted along the map.
Nothing is warped on purpose: the shapes are where the thing *was*.

Three parts:

1. **The ring** (`Ring.{h,cpp}`, `Timing.{h,cpp}`'s `PlanRing` and `RecordSchedule`).
   One `GL_TEXTURE_2D_ARRAY`, RGBA8. It records at most `kRecordRate` = 60 layers a
   second, whatever the host's rate, and every layer carries the time it was recorded.
   History × min(measured fps, 60) + 1 layers (History's worth behind the newest), with
   a sixteenth and two of headroom, at the clip's size over 1, 2 or 4 (History Res,
   rounded up). `Head` is the newest layer, and is always the clip now: each frame
   either opens a new layer or writes the newest again. k layers back is
   `( Head − k + Layers ) % Layers`, integers only.
2. **The delay pass** (`Shaders.cpp`'s `kDelayFragment`). For each pixel: the map d,
   Invert, Quantise, then τ = d · min(Depth, History) in seconds. The CPU uploads each
   frame an R32F `Ages` texture, Layers × 1: seconds from the newest layer back to each
   (as recorded, not as counted). The shader binary-searches it for the two layers
   either side of τ and the fraction f of the way between them by their times. Blend
   off: the nearer of the two. Blend on: a + (b − a)·f. Past the oldest layer, the
   oldest. Full reads the ring with `texelFetch`; Half and Quarter read it bilinearly in
   space (never across layers: an array does not filter between them) and go through
   the detail key. Then Mix.
3. **The maps.** Horizontal, Vertical (top 0, bottom 1: a figure's feet lag its head),
   Diagonal (along Angle, 0 at the frame's first corner, 1 at its last), Radial (0 at the
   centre, 1 at the farthest corner), Angular (clockwise from twelve o'clock about the
   centre), Luma (the newest frame's Rec. 709 luma, optionally Gaussian-smoothed),
   Noise (value noise on a 256-cell integer-hashed lattice, Map Scale cells across the
   frame's height, drifting along Angle), Bands (a sawtooth of Map Scale repeats along
   Angle, drifting). Every one is in [0, 1] by construction, and `--map` checks it.

### What falls out: stretch and lean

With the Horizontal map at g seconds per pixel (g = Depth / (W − 1)), a thing
moving at v pixels a second is

    out(x) = f( x − v (t − g x) ) = f( x (1 + v g) − v t )

so it is drawn **1/(1 + v g)** its size along the map: squashed when it moves towards
the long delays (v g > 0), stretched when it moves towards the short ones (v g < 0), and
mirrored past v g = −1. A thing moving across the map at v rows a second leans **v g
rows a column**. `--shear` measures both at v g = ±0.5 at both rasters, Blend on and
off, at 60 fps and at 118 and 144 fps with 2 ms of jitter.

The spec words the stretch as "w/(1 − v·g) wide when it moves with the gradient". That
is the same law with the opposite sign convention for "with": moving *with* the delay's
growth squashes (1/(1 + vg) < 1), moving against it stretches. The harness measures the
sign rather than assuming it (0.6667 and 2.0000 at v g = +0.5 and −0.5).

## Decisions taken without asking (the brief says decide and write it down)

- **Name and id.** `SW Delayline`, `DY01`, bundle `com.stoatworks.ffgl.delayline`,
  harness `dytest`. Built in `~/dev/delayline` (Allan's instruction: `~/Projects` stays
  read-only), no remote, nothing pushed or installed.
- **Defaults show it on first load with a person in front of a camera**: Vertical, Depth
  1.5 s, Blend on, History 2 s, History Res Half, Mix 1. A walking, waving figure melts
  into a leaning ribbon from the head down (`docs/looks/vertical.png`).
- **Depth** is seconds 0–8, beats 0–16 or bars 0–4 (Sync), quadratic in the slider so
  the short delays get the travel. At 120 BPM a slider position means the same delay in
  all three units, so switching Sync there changes nothing (the sweep runs Sync at 90).
  Depth never reaches past History: `DelaySeconds = min(Depth, History)`; the shader
  never reads past the oldest layer.
- **History** 0.25–20 s, geometric. **History Res** Full, Half, Quarter.
- **The frame rate is measured**, for the ring's plan only (since 0.1.1: before it,
  Depth's frames were τ × the estimate, and the estimate's wobble was the delay's):
  the mean of the last 30 frame intervals that lie within half and one and a half times
  their median, inverted, clamped to 10–240 fps, snapped to 1/1024 fps, and 60 until
  there are eight intervals. The first version was the median of 15 intervals; the
  harness's jittered host (59.94 fps, every timestamp ±2 ms) threw it about by 4%, which
  is Depth's frames breathing by 4%, and the mean of the inliers holds it to 0.8%.
- **The memory budget** is 1 GiB of ring, whatever History asks: a 1080p Full ring of
  2 s is 1020 MB, and a 4K Full ring is held to 32 frames (about half a second at
  60 fps). Below the budget, the driver's `GL_MAX_ARRAY_TEXTURE_LAYERS` (2048 here). The
  default (1080p, Half, 2 s) is 257 MB. If the driver refuses an allocation the plugin
  halves the layers until it fits, and logs it.
- **Headroom and hysteresis.** A new ring gets a sixteenth and two frames more than
  History needs; it is replaced when it is too short, or a third longer than it would
  now allocate. Without the headroom, a host whose estimate ticks from 60.0 to 60.4 fps
  asks for 122 frames instead of 121 and the ring is reallocated, which wipes it.
- **Every reallocation primes**: every layer is the frame being written. First frame,
  resize, a new History or History Res: the delayed picture is the clip as it is now,
  never black, never the old raster. (Photofinish's bug was a resize that kept the old
  film.) The cost is one hitch: about 20 ms at 720p, 50–130 ms at 1080p Full, 60–105 ms
  at 4K (`--bench`, two runs). History is a set-and-leave control: dragging it up reallocates at every
  step that outgrows the headroom.
- **Freeze** stops writing; the ring, Head and the layers' times stay, so the ages the
  shader searches do not change and the output is bit for bit still (`--freeze`), and
  Depth and the map scrub the frozen seconds. The recording clock stops too, so on
  release the ring takes up where it left off rather than looking a freeze's length
  old. Below Full the detail key's "present" is then the last frame recorded, kept at
  full size in a `Latest` buffer, not the live clip (Mix still mixes with the live clip,
  which is what Mix is). Frozen, only a new raster reallocates (the frozen frames cannot
  be drawn at a new size). Noise and Bands with Drift above 0 keep sliding over the
  frozen ring: Drift moves the map, not the ring.

### 0.1.1: sampling by time (2026-12-12)

Allan ran 0.1.0 in Arena 7.29.0 on this Mac over REST (2026-12-12) and found two bugs:

1. **The ring outgrew its budget at a 120 Hz display.** Arena drove the plugin at about
   118 fps (the log: `fps=118.177734`). At the defaults (History 2 s, Half, 1080p) the
   ring grew to 304 frames, **601 MB**, past the spec's 512 MB, and reallocated **three
   times** in the first ~15 s (130 → 283 (560 MB) → 304), each one wiping the history.
2. **Freeze shimmered.** With the clip paused and frozen, snapshots 0.8 s apart
   differed by a mean of 0.6–4.9 levels (p99 14–58), Vertical at Depth 1.5 s. The delay
   in frames was τ × fps, and the fps estimate wobbles, so the frame a pixel read moved
   with it. The slope itself was right: 1.482 s a frame height against Depth 1.50.

The fix, as decided:

- **Sample by time, not by count.** Every layer carries the recording clock's time when
  it was written (`layerTime`, double). Each frame the CPU turns those into ages,
  newest first, and uploads them as an R32F texture, Layers × 1 (a 2D texture, not 1D:
  WebGL2 has no 1D textures, and the browser demo will want the same shader). The
  shader binary-searches it (Layers ≤ 2048, so at most 11 steps a pixel; `--bench` puts
  the cost at about 0.3 ms a frame at 4K Half and Quarter, 0.93 → 1.25 ms, and inside
  the noise below that). Blend interpolates between the bracketing layers by time;
  Blend off takes the nearer. Frozen, nothing is written, so the ages are fixed and the
  output cannot move. The frame-rate estimate now matters for the plan alone. The
  ages are an exact restatement, not a lookup table sampled from 0 to Depth: a table
  would add its own resolution to the delay, and the search is cheap.
- **The recording clock** is the host's intervals summed, each rounded to the
  microsecond and clamped as before (0–0.25 s). Rounding each interval is what keeps
  `--clock` bit exact: a clock 499 million ms in gives intervals that differ from a
  clock at 0 by 6e-11 s, which a microsecond grid absorbs. It never jumps (the clock
  unit vote settling is a frame of nothing), and it stops while frozen.
- **Cap the recording rate at R = 60 layers a second** (`kRecordRate`), a constant, not
  a control. Each frame either opens a new layer or rewrites the newest one, so the
  newest is always the clip now. A layer opens once the clock reaches a schedule that
  steps 1/R at a time, up to a quarter step early; after a stall the schedule restarts
  three quarters of a step on, so no burst. A 60 fps host with ±2 ms of jitter opens a
  layer every frame; a 118 fps host every second frame or so, 144 fps every second or
  third; no two layers less than half a step apart; at most 2R + 1 in any 2 s
  (`--plan`). A control did not earn its place: at 60 the default ring is 257 MB at
  any rate, and above 60 the extra layers would only cost memory.
- **The cost of R = 60**: the delayed picture moves at most 60 times a second. On a 120
  or 144 Hz host, the delayed parts of the frame update at 60 (with Blend on, each
  output frame still interpolates between two recorded moments by its own delay, so a
  smooth map stays smooth, but motion between two recorded moments is not in the
  ring). The present (d = 0) is always the clip now. Measured with ±2 ms of jitter
  (`--ring`, `--map`): the widest gap between two layers is 20.4 ms at 60 fps, 25.8 ms
  at 118 (three host frames) and 23.5 ms at 144, and Blend off shows a moment at most
  13.1 ms from the one asked for (one interval is 16.7 ms).
- **The plan** is History × min(fps, R) + 1 with the old headroom and hysteresis. At
  60, 118, 144 and 240 fps it is the same ring; a host that goes from 60 to 120 fps
  (a window dragged to a 120 Hz screen) does not reallocate or reprime.
- **Priming** gives the primed layers times a recording step apart behind now, so a
  fresh ring looks like History of a still clip.

- **The detail key.** Below Full the ring is a smaller copy, and showing it everywhere
  would soften a still picture, which the spec says must pass unchanged at any setting.
  So the delay pass compares the frame it reads with the newest frame, both from the
  ring: where they agree to 1/255 (max over channels) nothing moved there, and the clip
  as it is now (full size) is the same moment, so it is shown; from 5/255 the ring's
  frame is; between, linear. A still picture is bit for bit at every History Res. Where
  something moved, the past is shown at the ring's resolution, which is the point of
  Half and Quarter. The frame codes `--map` uses differ by at least 44 codes, so the key
  never confuses one frame with another there.
- **Output alpha is the delayed alpha.** Mix mixes all four channels; Mix 0 hands back
  the clip, alpha included, bit for bit (`--mix0`, on a clip with a half-transparent
  room and an opaque figure). The alternative, `mix(src.a, 1.0, Mix)`, would make a
  keyed figure's ghost opaque; the delayed alpha keeps a keyed figure's melted copy keyed.
- **Luma** is Rec. 709 on the code values (what a luma meter reads), from the newest
  frame in the ring (so at Half and Quarter it is the ring's resolution, then read
  bilinearly). Map Smooth is a Gaussian of up to 0.08 of the frame's height, quadratic
  in the slider; 12 taps each side, spaced max(1, 3σ/12) texels, normalised, so the map
  stays in [0, 1].
- **Noise** is integer: PCG's output mix of x | y << 8 on a 256-cell lattice, the top 24
  bits over 2²⁴ − 1, blended by the quintic fade. Never `fract( sin )`. Map Scale is
  cells across the frame's height (1–32, geometric). The point is offset by 512 cells
  before `floor`, so `%` never sees a negative operand (undefined in GLSL).
- **Drift** is ±2 cells (or repeats) a second, quadratic about the middle, along Angle.
  Integrated a frame at a time in double on the CPU (never clock × rate, which jumps
  when the rate changes), each axis reduced into the lattice's 256-cell period on its
  own (reducing the distance along Angle would jump by a period that is not a whole
  number of cells on either axis), Bands' phase into [0, 1).
- **Angular** is the clockwise turn from twelve o'clock, by Abramowitz and Stegun 4.4.49
  (2e-8 rad) instead of GLSL's `atan`. It has a seam at twelve o'clock: that is what an
  angle is.
- **Quantise** 0 is continuous; otherwise 2–32 steps (the slider × 32, rounded; below 2
  is off). Step i of N reads d = i/(N − 1), so the first strip is now and the last is
  Depth.
- **Not in 0.1.0** (the spec's list): a second input as the delay map (the mixer form),
  audio-driven delay, OpenFX, the browser demo, the user guide. Each is a line in the
  README's Status.
- **The About block** is a provisional hand copy (`source/StoatworksAbout.h`), written
  from slitscan's generated one with `guide = ""` (no user guide), so its buttons are
  Project page, Source on GitHub and Support the work. Its URLs are the fleet's pattern
  for a project that does not exist yet. Replace it with the backend's generated file
  when delayline has an entry there; the same for `ATTRIBUTIONS.md`.

## The traps actually hit

- **Apple's driver and a sampler bound to nothing.** The delay pass binds the luma map
  only on Luma; on every other map its sampler pointed at texture 0, and the driver
  logged "unit 1 GLD_TEXTURE_INDEX_2D is unloadable" at the first draw (the unit number
  in the message is not the unit at fault). Harmless to the picture, but a log line in
  every host session. Every sampler now gets a complete texture (the clip, unread).
- **Apple's software renderer, twice.** It turns an 8-bit ring texel into a float one
  ulp from code/255, so Full's still picture came back an ulp off the clip there; the
  frame checks allow 2⁻²⁰ on the software renderer only (the GPU is bit for bit, and
  `--static` says so with a bound of 0). And its filtered read of the luma map at a
  texel centre was 17 times the Rec. 709 bound off: Full now reads the map with
  `texelFetch`.
- **The median-of-intervals frame rate** (above): the perfect synthetic clock never
  shows it. The jittered host in `--ring` is the check, and `--negative` runs it against
  the old estimator.
- **A host whose frame rate ticks up** reallocated a headroom-less ring (above).
- **Float Depth and History.** The host stores floats, so Depth 1 s reads back
  0.99999994 s and 59.999998 frames, and the nearest frame to a pixel at d = 1 is still
  60 but "floor(Depth frames)" is 59: the harness takes the ring's oldest layer as the
  clamp, as the shader does, not floor(Depth).
- **6000 sums of 1.7/60** land 1e-9 below a whole number of cells: the drift check
  compares on the circle, not the line.
- From the fleet notes and avoided rather than hit: `SetParamInfo` clamping defaults
  (all mapped in `Controls.cpp`); `FFGLFBO::Release` leaking its colour texture
  (`PassBuffer`); Scoped bindings clearing to 0 (every allocation before any binding,
  and the ring saves and restores its own); no `ivec2` overload in ffglex (raw
  `glUniform2i`); float `mod` for the ring index (integers); `%` on negatives (the
  +512); `far`/`near` (named `farthest`); `M_PI` (`kPi`); `GetParameterDisplay` never
  calls the base; About's `SetTextParameter` returns `FF_SUCCESS`.

## Verified, and assumed

Verified offline, by `tools/verify.sh` (numbers in the README): a still picture bit for
bit at every map, depth, Blend and History Res; every map against its closed form
(Horizontal, Vertical, Diagonal, Radial, Angular against atan2/hypot in double; Noise
against the hash recomputed on the CPU; Bands; Luma against Rec. 709) and in [0, 1];
every pixel the frame its delay names, exactly, at Full, Half and Quarter, or the blend
of the two either side; Invert, Quantise, Depth in beats and bars; the stretch and lean
closed forms; priming on the first frame and after a resize, a new History and a new
History Res; the ring's size, layers and memory; Depth's clamp; a 30 fps host and a
jittered 59.94 fps one; the clock 499,217,238 ms in; Mix 0 on a clip with alpha; the
host's GL state.

Assumed, not measured:

- That Resolume's frame times are close enough to regular that the estimator's 0.8% at
  ±2 ms holds. Its clock is voted ms or s against the wall clock, as the fleet's.
- That Resolume hands every frame through `ProcessOpenGL` once, in order. A host that
  skips the effect for a while (a layer bypassed) gives a long interval, which the
  estimator ignores; the ring then holds a gap in time it cannot know about.
- That a 1 GiB ring is acceptable on the target machines. It is a constant
  (`kRingBudgetBytes`), not a control.
- That the driver honours the allocation it returns success for. `Ring::Allocate`
  checks `glGetError` and framebuffer completeness, not residency.
- How Sync's beats follow Arena's transport: the harness sends `SetBeatInfo` at a fixed
  BPM.

## Would this hold on another rasteriser, at another raster?

- `--plan`, `--names`: no GL, double precision.
- `--static`, `--mix0`: compared value for value. Exact on a GPU (bound 0); within 2⁻²⁰
  on the software renderer (8-bit texels converted an ulp off code/255; the worst
  measured is 6e-8).
- `--map`, `--prime`, `--ring`: frame-code cards, each channel an 8-bit code, any two
  frames within 255 at least 44 codes apart, so a pixel names its frame. A pixel holds a
  frame when every channel is within 2⁻²⁰ of its code. The map is read out of the
  shipped shader (`kHookShowMap`, a second instance in lockstep), and the frame each
  pixel should show is computed from *that* map, so the delay is checked independently
  of the map's accuracy; a pixel whose k = d × DelayFrames lies within 64 float ulps of
  a rounding boundary is skipped and counted, not guessed (at most 157 of 921 600). The
  map's own bound is 16 roundings of the largest coordinate over the shorter side plus
  a float's rounding of d (plus the atan polynomial; times the repeats for Bands;
  15/8 × 2⁻¹⁴ for Noise, whose point is formed in float near 512); a pixel within that
  bound of Bands' or Angular's wrap from 1 to 0 is left out of the map comparison (at
  most 722 of 921 600), never out of the delay check. Blend on is scored
  against a + (b − a)·f with f's rounding (64 ulps of k) times the gap. Every map is
  checked at both rasters; Blend on only at Full, because below Full the key mixes in
  the clip near d = 0, which is the design and not the model. Half and Quarter are
  checked with Blend off.
- `--shear`: linear ramps moving at v; a time blend of a time-linear signal is exact, so
  the residual per pixel is half a code (Blend on) or half a code plus half a frame's
  travel (Blend off), and the bound on each least-squares slope follows from it. Both
  rasters, both directions.
- `--clock`: Vertical bit for bit; Noise and Bands within 1e-5 (the drift reaches the GPU
  as a float).
- `--state`: state queries. Raster-independent.

All of it runs again on Apple's software renderer at 320×180 in `verify.sh`, where
`--prime`'s resize goes to 256×144.

## The negative controls and mutants

`--negative` (19 wrong models, each required to fail its check): no detail key
(`--static`); every pixel a frame late, the ring read forwards, Blend ignored, luma from
green alone, the delay counted in frames at the estimated rate (0.1.0's model) (`--map`);
the count model and the ring read forwards (`--shear`); the count model, and frozen the
key filling from the live clip (`--freeze`: the count model moves the frozen picture even
at 60 fps with 2 ms of jitter, which is Arena's shimmer); a new ring written at its head
only (`--prime`); History Res ignored (`--ring` and `--plan`); the rate taken as 50
(`--plan`); the median-only estimator (`--ring`); no recording-rate cap (`--ring` and
`--plan`: four reallocations after a 60 → 120 fps switch); a millisecond host read as
seconds (`--clock`); Mix leaving the delayed alpha (`--mix0`). All 19 caught.

`tools/mutate.sh` changes one character of the shipped GLSL or C++ 34 times and requires
the named check to fail (a 300 s limit; a timeout counts as caught): Horizontal's and
Vertical's half-pixel, Radial's far corner, the atan coefficient and Angular's mirror,
Noise's fade and PCG's multiplier, Bands' drift sign, the nearest frame's rounding, the
ring's direction, the blend, the detail key's threshold, the write pass's box average and
Full's edge clamp, the Rec. 709 green, Mix 1, the ring's +1 frame, the frame rate's
inversion, the headroom, the estimator's inlier window, Bands' phase, the bar's four
beats, the write head's step, Noise's cells a pixel; and for 0.1.1 the time lookup
(the binary search's comparison, its stopping rule, the fraction's origin), the frozen
key's source, the recording clock's unit, the prime's dates, the recording rate, the
cap's direction, the schedule's early allowance and its restart after a stall. All 34
caught. The prime's dates were the one a first run missed: `--prime` judged the frame
shown only against the plugin's own ages, so dating the primed layers in the future
fooled the reference along with the shader. `--prime` now also judges it by the host's
timestamps (within one recording interval of t − τ wherever τ reaches a moment recorded
since the reallocation), and catches it.

## The sweep's honest list

`tools/sweep.py` sweeps all 16 controls on the moving test clip, each in a context where
it acts (Angle on Diagonal, Centre X/Y on Radial, Map Scale and Drift on Noise, Map Smooth
on Luma, Sync at 90 BPM, History with Depth past it, Freeze pressed at frame 100); all
are live. The weakest is Blend (mean 8-bit difference 0.12 at 320×180): a time blend
only differs from the nearest frame on moving edges. `--bare` (no context) lists Sync,
Angle, Centre X, Centre Y, Map Scale, Map Smooth and Drift as dead: Sync because at
120 BPM every unit agrees, the rest because the default map (Vertical) reads none of
them. That run exits 1 on purpose.

## Not done

- **0.1.1 has been in Arena 7.29.0 on this Mac once (2026-12-12)**, after 0.1.0's run
  there found the two bugs above: one 257 MB ring at ~120 fps with no reallocation,
  Freeze bit-static on four maps, the delay at 1.503 s a frame height against Depth
  1.50, every control live (README, Status). Not tried: a live camera, Avenue, other
  GPUs, Windows (the Windows build in CI has never run).
- Not in 0.1.0: the second-input delay map (mixer), audio-driven delay, OpenFX, the
  browser demo, the user guide.
- Not built: a ring that keeps its contents across a History change (it reprimes);
  a ring above 1 GiB; temporal blending across more than two frames.
- Open questions for Allan: whether 1 GiB is the right budget (and whether it should be a
  control); whether History should resize the ring lazily (on release of the slider)
  rather than at each step; whether Freeze should also stop the drift.
