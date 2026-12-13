# Delayline user guide

Delayline is **every pixel on its own delay line**, as an FFGL effect for
[Resolume](https://resolume.com) Arena and Avenue. Put a camera on someone and they melt: their
head is now, their feet are a second and a half ago, and every arm-wave leaves a ribbon. The
room behind them doesn't move, so it doesn't change.

Nothing in it is warped on purpose. The plugin keeps the last few seconds of the clip, and each
pixel shows the moment a **delay map** names for it: the top row now, the bottom row Depth ago,
say, and everything between in between. Where nothing moves, every moment looks the same, so
the picture comes through unchanged. Where something moves, different parts of it are read from
different times, so it's drawn where it *was*: stretched, squashed, leaning or melted along the
map. Slit-scan photography does the same with a line; this does it with the whole frame at once.

![A dim room with panelled walls and colour bars along the floor. A figure in a red top and blue trousers is drawn as one long diagonal ribbon from a head at the top to feet far to the right, and a yellow square at the top right is bent into a curved fan.](looks/vertical.png)

*The defaults (Vertical, Depth 1.5 s) on the offline harness's synthetic test clip, 4 s in: a
figure walking right to left and waving. Rendered by the harness, not captured from Resolume.*

> **Before you rely on this:** it's at **v0.1.1**, the first release (0.1.0 was never
> released), and early days. It has been loaded into **Resolume Arena 7.29.0 on a Mac** and
> driven there over Arena's REST API: one ring of 257 MB at the defaults, allocated once at
> Arena's ~120 fps; Freeze holding bit for bit; the delay reaching each row at 1.503 s a frame
> height against Depth 1.50; and every control acting in Arena's output. On Windows, in Arena
> 7.27.1 on software rendering (the fleet's Arena gate), it loads, registers, shows its
> controls as declared and renders, with Arena's log clean.
> Everything else is measured offline on an Apple Silicon Mac, by a harness that drives the
> plugin's own class in a headless GL context: every pixel shows the moment its delay names,
> judged by the host's own timestamps, for all eight maps at every History Res, at 60, 118 and
> 144 fps; a still picture comes through bit for bit at every setting, and a frozen one holds
> bit for bit; a moving thing is stretched and leaned by the closed form. Nineteen models that
> are wrong on purpose and 34 one-character changes to the shipped code are all caught. It
> hasn't been in front of a live camera, in Avenue, or through a whole show, and nobody has
> seen how Sync follows Arena's transport. Try it on a spare layer before you put it in a show.
>
> This codebase was created with AI assistance, directed and reviewed by a human author.

---

## Installing

Drop the plugin into Resolume's effects folder and restart Resolume:

```
macOS    ~/Documents/Resolume Arena/Extra Effects/
Windows  %USERPROFILE%\Documents\Resolume Arena\Extra Effects\
```

On macOS that's `Delayline.bundle`; on Windows, `Delayline.dll`. Avenue uses the same layout
under its own folder name. It appears in the effects browser as **SW Delayline**.

The macOS download is a universal build (Apple silicon and Intel), as a `.dmg` or a `.zip`.
It's **Developer ID-signed and notarised**, so the bundle just loads. The Windows download is an x64 installer or a `.zip`. The installer offers
Arena's folder above; change it on the folder page if you use Avenue. It isn't code-signed, so
it trips SmartScreen once: **More info** → **Run anyway**. Or skip the installer and copy
`Delayline.dll` out of the `.zip` into the folder by hand.

---

## Start here

1. Put **SW Delayline** on a clip **that moves**: a camera on a person is what it's for. On a
   still picture it does nothing at all, and that's by design: every moment of a still picture
   looks the same.
2. Wave. The defaults are **Vertical**, **Depth 1.5 s**: the top of the frame is now and the
   bottom a second and a half ago, so a hand moving up stretches and a hand moving down
   squashes, and someone walking across leans.
3. Try **Map**. Each map is a different rule for which pixel is how late: across, down,
   diagonally, out from a centre, round a centre, by brightness, in patches or in stripes.
4. Turn **Depth** up for longer ribbons, down for a subtler lean. Depth can't reach further
   back than **History** keeps.
5. **Freeze** stops recording. Then Depth and the map scrub through the frozen seconds, and
   the picture holds still.

---

## The Delay group

**Map** is which pixel is how late. Each map gives every pixel a number from 0 (now) to 1
(Depth ago):

| Map | 0 (now) | 1 (Depth ago) |
| --- | --- | --- |
| Horizontal | the left edge | the right edge |
| Vertical | the top | the bottom |
| Diagonal | one corner, along **Angle** | the opposite one |
| Radial | the **Centre** | the corners |
| Angular | straight up from the **Centre** | clockwise, all the way round |
| Luma | black in the clip | white in the clip |
| Noise | smooth random patches, **Map Scale** across the height | |
| Bands | stripes along **Angle**, **Map Scale** of them | |

**Depth** is the delay at the map's 1: 0–8 s, or 0–16 beats or 0–4 bars when **Sync** says so.

**Sync** is Depth's unit: Free (seconds), Beat or Bar, from Resolume's tempo.

**Blend** reads between the two recorded moments either side of each pixel's delay, so a slow
gradient of delay stays smooth. Off, each pixel takes the nearest moment, and fast things break
into steps.

**Invert** turns the map upside down: what was now is Depth ago.

**Quantise** turns the map into strips, 2 to 32 of them, each a plain delayed copy of the clip,
with seams where moving things jump. Off at 0.

## The Map group

**Angle** is Diagonal's and Bands' direction, and the direction Noise and Bands drift, 0–360°.
**Centre X** and **Centre Y** are Radial's and Angular's centre. **Map Scale** is Noise's cells
across the frame's height, or Bands' repeats (1–32). **Map Smooth** blurs Luma's map, up to
0.08 of the frame's height, so the clip's grain doesn't turn into speckle. **Drift** slides
Noise and Bands along Angle, up to ±2 cells or repeats a second.

## The History group

**History** is how much of the past the plugin keeps, 0.25–20 s. **History Res** is the
resolution it's kept at: Full, Half or Quarter. Below Full, a still part of the picture is still
shown at full size (where the past matches the present, the present is shown); only the moving,
delayed parts come from the smaller copy.

Changing History or History Res throws the kept past away and starts again, with a short hitch
while it allocates. Set them and leave them.

**Freeze** stops recording. The frozen seconds stay, and Depth and the map scrub through them.
Noise and Bands keep drifting over a frozen past if Drift isn't 0.

## The Output group

**Mix** fades back to the clip. At 0 the output is the clip exactly, alpha included. The output's
alpha is the delayed alpha, so a keyed figure's melted copy stays keyed.

### Flashing

Delayline adds no light of its own, but it can turn a clip's flashes into more flashes.
Broadcast and web guidance for photosensitive epilepsy draws the line at three flashes a
second over a large part of the picture. Measured on all 33 of Resolume's demo clips, the
defaults never crossed it. Three things did on some clips: **Quantise** with **Blend** off
(each strip a hard copy of a different moment, so one flash in the clip becomes one per strip
as it passes down: a clip at 3 flashes a second came out at 6), **Luma** at a long Depth with
Quantise, and **Bands** with **Drift** at its top (moving bands sweep the delays past every
point). On a clip that already flashes, keep Blend on, Quantise off and Drift low if your
audience might include people with photosensitive epilepsy.

---

## Recipes

**The melt.** The defaults on a camera: Vertical, Depth 1.5 s. Stand still and nothing happens;
wave and leave ribbons.

**A slit-scan sweep.** Horizontal, Depth 3, History 4 s. Anyone walking across is stretched one
way and squashed the other.

**Time in rings.** Radial, Depth 2 s. The centre is now and the edges the past, so a dancer
spinning in the middle leaves spirals.

**Bright things first.** Luma, with Map Smooth's slider at 0.6. The bright parts of the picture are the oldest,
so highlights trail behind.

**Shutters.** Bands with Map Scale's slider at 0.2 and Angle at 90°, or Quantise at 8 strips:
stripes of the same scene, each a little later than the last.

**On the beat.** Sync Beat, Depth 1: the bottom of the frame is one beat behind the top.

**Scrub a moment.** Let it record, press Freeze, then ride Depth.

---

## How it works

The plugin keeps a ring of past frames on the GPU, each stamped with the time it was recorded.
It records at most **60 frames a second**, whatever rate Resolume runs at, so its memory doesn't
change with your display. Each output pixel works out its delay, the map's value times Depth,
finds the recorded moment at that delay by time (a binary search through the ring), and shows
it, blended between the two moments either side if Blend is on.

With a map whose delay grows across the frame at g seconds a pixel, a thing moving at v pixels
a second is drawn **1/(1 + v·g)** its size along the map: moving towards the long delays
squashes it, moving towards the short ones stretches it. A thing moving across the map leans
**v·g** pixels per pixel. Those are measured, not just stated: the harness's shear check draws a
moving ramp and finds it 0.6667 and 2.0000 its size where the formula says.

---

## Performance

GPU time on an Apple Silicon Mac, median of 120 frames at the defaults:

| | Full | Half | Quarter |
| --- | --- | --- | --- |
| 720p | 0.23 ms | 0.23 ms | 0.23 ms |
| 1080p | 0.25 ms | 0.26 ms | 0.26 ms |
| 4K | 0.91 ms | 1.24 ms | 1.27 ms |

The memory is the real cost. At the default History of 2 s:

| | Full | Half | Quarter |
| --- | --- | --- | --- |
| 720p | 457 MB | 114 MB | 29 MB |
| 1080p | 1020 MB | **257 MB** (default) | 64 MB |
| 4K | 1012 MB, held to 32 frames (Depth up to 0.52 s) | 1020 MB | 257 MB |

It's held to 1 GiB. Memory grows with History: 20 s at 1080p Half would want 2.5 GB and is held
to about 8.6 s. Use Quarter for long histories. Allocating the ring is a one-off hitch of about
15–75 ms, on load and when History or History Res changes. Nothing was timed inside Resolume, and
nothing was timed on Windows.

---

## If it looks wrong

**Nothing happens.** The clip isn't moving, or the moving part sits where the map is near 0
(the top, for Vertical). Every moment of a still picture is the same, so the effect is invisible
on it.

**The picture is the clip from a while ago, all over.** Quantise or Invert has pushed most of
the frame to a long delay; or Map is Luma on a bright clip.

**Ribbons are cut short.** Depth wants more than History keeps. Raise History.

**Moving parts look soft or blocky.** History Res is Half or Quarter; the delayed parts come
from the smaller copy. Use Full if memory allows.

**Moving parts break into steps.** Blend is off, or Quantise is on.

**A hitch when changing History.** That's the ring being reallocated and refilled. It's a
set-and-leave control.

**The plugin draws nothing, or the clip unchanged with an error.** The log has the reason:

```
macOS    ~/Library/Logs/delayline/delayline.YYYY-MM-DD.log
Windows  %LOCALAPPDATA%\delayline\logs\delayline.YYYY-MM-DD.log
```

---

## Known limits

- **On a host faster than 60 fps**, the delayed parts of the picture move 60 times a second;
  the undelayed part is always the clip now.
- **Sync** hasn't been watched against Arena's transport.
- **It can multiply a clip's flashes**: see *Flashing* under the Output group.
- **No second input as the delay map**, no audio-driven delay, no OpenFX version and no browser
  demo.
- **Never in front of a live camera**, never in Avenue, never through a whole show. What a 1 GiB
  ring does next to Resolume's own memory is unmeasured.

---

## About

The last group, **About**, has the plugin's name, version, licence and maker, and buttons that
open the project page, this user guide, the source on GitHub and the support page in your
browser.

## Links

- Project page: [stoatworks-labs.com/software/delayline](https://stoatworks-labs.com/software/delayline/)
- Source: [github.com/stoatworks-labs/delayline](https://github.com/stoatworks-labs/delayline)
- User guide: [stoatworks-labs.com/software/delayline/guide](https://stoatworks-labs.com/software/delayline/guide/)

## Reporting something

If something's wrong, shout at
[github.com/stoatworks-labs/delayline/issues](https://github.com/stoatworks-labs/delayline/issues).
A screenshot, the Map, Depth, History and History Res, the clip's size, and the log are usually
enough.
