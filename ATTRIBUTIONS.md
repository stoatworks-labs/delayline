# Attributions

Delayline is built on other people's work. This file lists what that work is, who did
it, and what it is doing here.

It is generated — the master lists live in the `stoatworks-backend` repo and are
pushed out by `scripts/sync-attributions.py`. Edit it there, not here.

## Code we derived from other people's work

Someone else solved this first, and this project would not exist in its current form without their work.

### The effect's shape, the GL state guard, the pass buffers, the log and the tooling — Stoatworks slitscan

<https://github.com/stoatworks-labs/slitscan>  
Licence: MIT  
Copyright: Stoatworks Labs

The plugin class's shape and its table of controls, source/GLState.h (radar's, which is vectrix's, from resolume-scopes), source/PassBuffer.{h,cpp} (FFGLFBO with the SDK's colour-texture leak fixed, millpond's), source/Diag.{h,cpp} (millpond's) and the About block; the host-clock unit vote in DelaylinePlugin::UpdateClock (rosette's, by way of millpond and slitscan); the harness's rig, PNG writer, --pipe/--film, --negative with its Perturb, --state, --names and --offline; and tools/verify.sh, tools/mutate.sh, tools/glslc.sh, tools/sweep.py and tools/wincheck.ps1 (fiche's and isohypse's, by way of schlieren and slitscan). All adapted.

### The harness's cue sheets — Stoatworks haze

<https://github.com/stoatworks-labs/haze>  
Licence: MIT  
Copyright: Stoatworks Labs

dytest's --script (the fleet's cue format for --pipe and --film, ranged controls ramped, options and booleans stepped) is haze's hztest, adapted.

## Third-party code this project uses

Libraries, SDKs and frameworks the project is built on or bundles.

### Resolume FFGL SDK

<https://github.com/resolume/ffgl>  
Licence: BSD-3-Clause  
Copyright: FreeFrame

Vendored as a git submodule at external/ffgl (third_party/ffgl in oxbow).

The plugin ABI itself. An FFGL effect or source is defined by this SDK's headers — there is no other way to be loadable by Resolume Arena and Avenue.

### GLEW — the OpenGL Extension Wrangler Library

<https://github.com/nigels-com/glew>  
Licence: BSD-3-Clause (with Mesa 3-D and Khronos components)  
Copyright: Milan Ikits, Marcelo E. Magallon and Lev Povalahev

Arrives inside the FFGL submodule at external/ffgl/deps/glew-2.1.0. Not fetched separately.

Resolves OpenGL entry points on Windows, where the system headers stop at OpenGL 1.1.

### libpng

<http://www.libpng.org/pub/png/libpng.html>  
Licence: PNG Reference Library License (libpng)  
Copyright: the PNG Reference Library authors

Arrives inside the FFGL submodule, under the SDK's CustomThumbnail sample.

Part of the upstream SDK tree rather than something these plugins call directly — listed because it is present in the checkout.

## Work we checked ourselves against

No code was taken from these — but they were how we knew we had it right, and that is worth saying out loud.

### Handbook of Mathematical Functions, 4.4.49 — M. Abramowitz and I. A. Stegun (1964)

turnsOf() in source/Shaders.cpp: the Angular map's hand from a minimax polynomial for atan on [0, 1], |error| ≤ 2e-8, in place of GLSL's atan, whose accuracy GLSL 4.10 does not promise. dytest --map checks the map against atan2 in double.

### PCG — Melissa E. O'Neill (2014)

<https://www.pcg-random.org/>

pcg() in source/Shaders.cpp: the RXS-M-XS output permutation of a 32-bit PCG step, used as an integer hash for the Noise map's lattice (the form Jarzynski and Olano recommend for GPU hashing). Integer arithmetic is exact on every GPU, unlike the fract( sin ) hash. dytest --map recomputes the noise from the same published constants on the CPU and checks every pixel.

## Inspirations

What this set out to be. No code, assets or binaries from any of these were used or examined — the debt is to the idea.

### Time displacement

The idea of a picture whose every pixel shows a different moment: slit-scan photography taken from a line to a whole map, as in the time-displacement filters of video synthesisers and the "time warp" camera effects that drag a moving person into a ribbon. Implemented from the description of the effect; no code is used.

## Standards and published specifications

What the implementation is measured against.

- **Rec. ITU-R BT.709 luma** — The Luma map's weights (0.2126, 0.7152, 0.0722), applied to the clip's code values as a monitor's luma meter reads them. dytest --map checks the map against them in double.

## Getting this wrong

If your work is here and the description is inaccurate, the licence is wrong, or you would rather not be listed — open an issue and it will be fixed.
