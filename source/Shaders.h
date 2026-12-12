#pragma once

#include <string>

/**
	The passes.

	1. **write** -- into one layer of the ring (a 2D texture array, RGBA8):
	   the clip as it is now, box-averaged over History Res's Scale x Scale
	   pixels with `texelFetch`, so Full is a bit-exact copy and Half and
	   Quarter are an exact mean. Run once a frame, and once into EVERY layer
	   when the ring is new (priming).
	2. **luma** -- Map on Luma only: the newest layer's brightness (Rec. 709
	   weights on the code values) into an R32F map at the ring's size.
	3. **blur** -- Map on Luma with Map Smooth above 0: a separable Gaussian
	   over the luma map, twice (across, then up).
	4. **delay** -- to the host: for each pixel, its delay map d in [0, 1],
	   its delay tau = d x Depth in seconds, found in the ring by the times
	   its layers were recorded (the `Ages` texture) -- the nearest layer, or
	   the two either side blended by time. When the ring
	   is stored below Full, the **detail key** shows the clip as it is now
	   wherever the frame k back matches the newest one to within the ring's
	   own rounding, so a still picture keeps its full resolution (AGENTS.md).

	The fragment shaders are assembled from pieces at InitGL by `Assemble()`,
	the one place the order is written. tools/glslc.sh's ASSEMBLED table
	mirrors it, so the text it compiles is the text the plugin runs.

	No sin, cos, tan or atan built-in anywhere (GLSL promises nothing about
	their accuracy): the angle comes from the CPU, and the Angular map's hand
	is Abramowitz and Stegun's 4.4.49, good to 2e-8 rad.
*/
namespace delayline::shaders
{

extern const char* const kVersion;
extern const char* const kQuadVertex;
extern const char* const kCommon;
extern const char* const kWriteFragment;
extern const char* const kLumaFragment;
extern const char* const kBlurFragment;
extern const char* const kDelayFragment;

enum class Pass
{
	Write,
	Luma,
	Blur,
	Delay
};
std::string Assemble( Pass pass );

/// Taps either side of the centre in one blur pass.
constexpr int kBlurTaps = 12;

/// The detail key: at Half and Quarter, the frame k back replaces the clip
/// now only where some channel differs from the newest frame by more than
/// kKeyLow, and wholly once it differs by kKeyLow + kKeyWidth. In 8-bit code
/// values: 1 and 5.
constexpr float kKeyLow   = 1.0f / 255.0f;
constexpr float kKeyWidth = 4.0f / 255.0f;

/// Negative-control hooks: bits of the `Hooks` uniform. A shipped instance
/// sets 0, and every branch they guard is then the shipped model. Each one
/// exists so a harness check can be shown to fail against a wrong model, or
/// (kHookShowMap) so the harness can read a quantity out of the shader that
/// ships. The GLSL repeats these values in kCommon.
enum Hook : int
{
	kHookShowMap  = 1 << 0,///< the picture is d itself, BEFORE the final clamp (--map, --range)
	kHookLate     = 1 << 1,///< every pixel one frame further back than its delay says
	kHookForward  = 1 << 2,///< the ring read forwards from the write head, not back
	kHookNoKey    = 1 << 3,///< no detail key: Half and Quarter always show the ring
	kHookNearest  = 1 << 4,///< Blend ignored: always the nearest frame
	kHookAlphaRaw = 1 << 5,///< Mix leaves alpha alone: always the delayed alpha
	kHookFlatLuma = 1 << 6,///< luma from green alone, not Rec. 709
	kHookCount    = 1 << 7,///< the delay counted in frames at the estimated rate, not looked up by time
	kHookLiveKey  = 1 << 8 ///< frozen, the detail key fills from the live clip, not the last frame recorded
};

} // namespace delayline::shaders
