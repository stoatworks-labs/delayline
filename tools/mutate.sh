#!/usr/bin/env bash
#
# Mutation testing: change ONE character of the shipped code and require that a
# check fails. A check that still passes against a mutant was not looking at
# the code it claims to cover -- and a harness that compiled its own copy of
# the shaders, or built its references from the plugin's own functions, would
# pass every mutant here.
#
# Each mutant is a copy of the tree in a temporary directory (the FFGL SDK is
# symlinked, not copied), built arm64-only, with only the named check run at
# CI's raster, under a time limit (a mutant can hang: honeydew's lesson; a
# timeout counts as caught).
#
#     tools/mutate.sh
#
set -euo pipefail

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

# file | the exact text | its one-character mutant | the check that must fail | what it is
# The fields are split on '|', so neither a target nor a mutant may contain one
# (conway's trap).
MUTANTS=(
	"source/Shaders.cpp|return ( p.x - 0.5 ) / max( frame.x - 1.0, 1.0 );|return ( p.x - 0.6 ) / max( frame.x - 1.0, 1.0 );|--map|GLSL: Horizontal measured from a tenth of a pixel off, 5 -> 6"
	"source/Shaders.cpp|return ( frame.y - 0.5 - p.y )|return ( frame.y + 0.5 - p.y )|--map|GLSL: Vertical a pixel past the top, - -> +"
	"source/Shaders.cpp|return length( p - Centre ) / FarCorner;|return length( p - Centre ) * FarCorner;|--map|GLSL: Radial times the far corner, / -> *"
	"source/Shaders.cpp|0.1999355085|0.1999955085|--map|GLSL: Angular's atan third coefficient off by 6e-5, 3 -> 9"
	"source/Shaders.cpp|angle = kTwoPi - angle;|angle = kTwoPi + angle;|--map|GLSL: the left half of Angular mirrored, - -> +"
	"source/Shaders.cpp|t * ( t * 6.0 - 15.0 ) + 10.0|t * ( t * 6.0 - 16.0 ) + 10.0|--map|GLSL: Noise's quintic fade off, 5 -> 6"
	"source/Shaders.cpp|* 277803737u;|* 277803738u;|--map|GLSL: PCG's multiplier off by one, 7 -> 8"
	"source/Shaders.cpp|return fract( Repeats * alongAxis( p ) - BandPhase );|return fract( Repeats * alongAxis( p ) + BandPhase );|--map|GLSL: Bands drifting the wrong way, - -> +"
	"source/Shaders.cpp|int n   = min( k + ( f >= 0.5 ? 1 : 0 ) + late, last );|int n   = min( k + ( f >= 0.6 ? 1 : 0 ) + late, last );|--map|GLSL: the nearest layer rounded at 0.6 of the way, 5 -> 6"
	"source/Shaders.cpp|if( ageOf( mid ) <= tau )|if( ageOf( mid ) >= tau )|--map|GLSL: the time lookup's binary search turned round, < -> >"
	"source/Shaders.cpp|while( hi - lo > 1 )|while( hi - lo > 2 )|--map|GLSL: the time lookup stopping a layer short, 1 -> 2"
	"source/Shaders.cpp|f        = ( tau - a0 ) / ( ageOf( hi ) - a0 );|f        = ( tau + a0 ) / ( ageOf( hi ) - a0 );|--map|GLSL: the fraction between two layers measured from the wrong end, - -> +"
	"source/Shaders.cpp|vec4 present = Frozen != 0 && !hooked( kHookLiveKey )|vec4 present = Frozen == 0 && !hooked( kHookLiveKey )|--freeze|GLSL: frozen, the key filled from the live clip, ! -> ="
	"source/Shaders.cpp|( Head - back + Layers ) % Layers|( Head + back + Layers ) % Layers|--map|GLSL: the ring read forwards, - -> +"
	"source/Shaders.cpp|delayed     = n1 == n0 ? a : a + ( b - a ) * f;|delayed     = n1 == n0 ? a : a + ( b + a ) * f;|--map|GLSL: the blend between frames from their sum, - -> +"
	"source/Shaders.cpp|float w     = clamp( ( delta - kKeyLow ) / kKeyWidth, 0.0, 1.0 );|float w     = clamp( ( delta + kKeyLow ) / kKeyWidth, 0.0, 1.0 );|--static|GLSL: the detail key showing the small ring where nothing moved, - -> +"
	"source/Shaders.cpp|fragColor = sum / float( Scale * Scale );|fragColor = sum * float( Scale * Scale );|--map|GLSL: the ring's box average a product, / -> *"
	"source/Shaders.cpp|fragColor = texelFetch( InputTexture, min( texel, Size - 1 ), 0 );|fragColor = texelFetch( InputTexture, min( texel, Size - 2 ), 0 );|--static|GLSL: Full's ring missing the last row and column, 1 -> 2"
	"source/Shaders.cpp|vec3( 0.2126, 0.7152, 0.0722 )|vec3( 0.2126, 0.7252, 0.0722 )|--map|GLSL: Rec. 709 green a hundredth heavy, 1 -> 2"
	"source/Shaders.cpp|vec4 shown = MixAmount <= 0.0 ? now|vec4 shown = MixAmount <= 1.0 ? now|--map|GLSL: Mix 1 showing the clip, 0 -> 1"
	"source/Timing.cpp|std::ceil( historySeconds * fps - 1e-6 ) ) + 1;|std::ceil( historySeconds * fps - 1e-6 ) ) + 2;|--plan|C++: a ring a frame longer than History, 1 -> 2"
	"source/Timing.cpp|std::clamp( 1.0 / interval, kLowestFps, kHighestFps );|std::clamp( 2.0 / interval, kLowestFps, kHighestFps );|--plan|C++: the frame rate twice the median's, 1 -> 2"
	"source/Timing.h|band = reduce( band + rate * dt, 1.0 );|band = reduce( band - rate * dt, 1.0 );|--map|C++: Bands' phase running backwards, + -> -"
	"source/Timing.cpp|int allocate  = plan.wanted + plan.wanted / 16 + 2;|int allocate  = plan.wanted - plan.wanted / 16 + 2;|--ring|C++: the ring's headroom gone, so a wobbling frame rate reallocates it, + -> -"
	"source/Timing.cpp|sorted[ i ] <= 1.5 * median|sorted[ i ] <= 1.0 * median|--ring|C++: the frame rate from the intervals below the median only, 5 -> 0"
	"source/Controls.cpp|units * 4.0 * beat|units * 5.0 * beat|--plan|C++: a bar of five beats, 4 -> 5"
	"source/Delayline.cpp|head = ( head + 1 ) % layers;|head = ( head + 2 ) % layers;|--map|C++: the write head skipping a layer, 1 -> 2"
	"source/Delayline.cpp|recordClock += std::round( dt * 1e6 ) / 1e6;|recordClock += std::round( dt * 1e6 ) / 1e7;|--map|C++: the layers' times a tenth of the host's, 6 -> 7"
	"source/Delayline.cpp|= recordClock - back / kRecordRate;|= recordClock + back / kRecordRate;|--prime|C++: the prime's layers dated in the future, - -> +"
	"source/Timing.h|constexpr double kRecordRate = 60.0;|constexpr double kRecordRate = 90.0;|--plan|C++: the recording rate 90, so a 118 fps host takes more memory than a 60, 6 -> 9"
	"source/Timing.h|return fps < kRecordRate ? fps : kRecordRate;|return fps > kRecordRate ? fps : kRecordRate;|--ring|C++: the cap turned round, a fast host recorded at its own rate, < -> >"
	"source/Timing.h|if( !uncapped && t < next - 0.25 * step )|if( !uncapped && t < next - 0.75 * step )|--plan|C++: a layer opened three quarters of an interval early, 2 -> 7"
	"source/Timing.h|next = std::max( next + step, t + 0.75 * step );|next = std::max( next + step, t + 0.25 * step );|--plan|C++: a stall comes back as a burst of layers, 7 -> 2"
	"source/Delayline.cpp|static_cast< float >( scale / height )|static_cast< float >( scale * height )|--map|C++: Noise's cells a pixel times the height, / -> *"
)

limit() {
	# macOS has no timeout(1): perl's alarm is enough.
	perl -e 'alarm shift; exec @ARGV' "$@"
}

caught=0
for entry in "${MUTANTS[@]}"; do
	IFS='|' read -r file original mutant check what <<<"$entry"
	tree="$WORK/tree"
	rm -rf "$tree"
	mkdir -p "$tree/external"
	cp -R "$REPO/source" "$REPO/tools" "$REPO/cmake" "$REPO/CMakeLists.txt" "$tree/"
	ln -s "$REPO/external/ffgl" "$tree/external/ffgl"

	python3 - "$tree/$file" "$original" "$mutant" <<'PY'
import sys, pathlib
path, original, mutant = pathlib.Path(sys.argv[1]), sys.argv[2], sys.argv[3]
text = path.read_text()
if text.count(original) != 1:
    sys.exit(f"mutation target found {text.count(original)} times in {path}: '{original}'")
if sum(a != b for a, b in zip(original, mutant)) != 1 or len(original) != len(mutant):
    sys.exit("a mutant must differ by exactly one character")
path.write_text(text.replace(original, mutant))
PY

	printf '\n== mutant: %s\n' "$what"
	cmake -S "$tree" -B "$tree/build" -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=arm64 >/dev/null
	cmake --build "$tree/build" --target dytest -j"$(sysctl -n hw.ncpu)" >/dev/null 2>&1
	status=0
	extra=()
	[[ "$check" == "--plan" ]] || extra=( --size 320x180 )
	limit 300 "$tree/build/dytest" "$check" ${extra[@]+"${extra[@]}"} >"$WORK/log" 2>&1 || status=$?
	if [[ "$status" -eq 0 ]]; then
		printf '   FAIL  %s still PASSES -- the check does not cover this code\n' "$check"
	else
		printf '   ok    %s fails against the mutant (exit %d):\n' "$check" "$status"
		# A mutant that timed out printed no FAIL: grep finding none must not end the run.
		{ grep -E '^  FAIL' "$WORK/log" || true; } | head -2 | cut -c1-160 | sed 's/^/        /'
		caught=$(( caught + 1 ))
	fi
done

printf '\nmutants: %d, caught: %d\n' "${#MUTANTS[@]}" "$caught"
[[ "$caught" -eq "${#MUTANTS[@]}" ]]

