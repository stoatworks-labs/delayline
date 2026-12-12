#pragma once

#include "Controls.h"

#include <cmath>
#include <cstdint>

/**
    The parts of the delay line that are arithmetic, on the CPU, in double.

    Nothing here touches GL, so all of it is checked by `dytest --offline`
    without a context. Three things:

    **The frame rate.** The ring is indexed in frames and Depth is set in
    seconds, so the plugin has to know how many frames a second the host is
    giving it. FFGL does not say. `FrameRate` is the median of the last 15
    frame intervals (a median, so one stalled frame or one burst of two
    frames in a millisecond moves nothing), inverted, clamped to 10..240 fps
    and snapped to 1/1024 fps. The snap is what makes a host whose clock is
    499 million ms in render the same ring as one that started at 0: their
    intervals differ by double rounding, around 1e-9 of a frame, and both
    snap to the same rate. Before the first interval it says 60.

    **The ring's plan.** How many frames the ring holds and at what size:
    History seconds of frames plus the one being written, at the clip's size
    over History Res's scale (rounded up), capped by a memory budget and by
    the driver's limit on array layers. `PlanRing` is a pure function, so
    the memory at every setting can be stated -- and checked -- without
    allocating any of it.

    **The drift.** Noise and Bands slide along Angle at Drift cells a second.
    The offset is integrated in double, a frame at a time (never `clock x
    rate`, which jumps when the rate changes), and reduced modulo the
    lattice's period before it reaches the GPU as a float -- Resolume's clock
    has been measured 499 million ms into a session, where a float cannot
    tell one frame from the next.
*/
namespace delayline
{
/// The memory a ring may take, whatever History asks for: 1 GiB.
constexpr double kRingBudgetBytes = 1024.0 * 1024.0 * 1024.0;

/// The noise lattice repeats every this many cells, so its drift can be
/// reduced modulo it without a seam. The shader's `kLattice` repeats it.
constexpr int kLatticePeriod = 256;

class FrameRate
{
public:
	static constexpr int kWindow = 15;

	/// One frame's interval, in seconds. Intervals outside 1/1000 .. 1/4 s
	/// are not frame intervals (a stall, a duplicate) and are ignored.
	void Add( double dt );
	double Fps() const;
	void Reset();

	/// For the --negative control: the rate taken as this, whatever is measured.
	void SetForcedForTest( double fps )
	{
		forced = fps;
	}

private:
	double window[ kWindow ] = {};
	int count                = 0;
	int next                 = 0;
	double forced            = 0.0;
};

struct RingPlan
{
	int width          = 0;  ///< ring texels across
	int height         = 0;  ///< ring texels up
	int scale          = 1;  ///< clip pixels per ring texel
	int layers         = 0;  ///< frames held, the one being written included
	int wanted         = 0;  ///< what History asked for
	double frameBytes  = 0.0;///< one layer, RGBA8
	double bytes       = 0.0;///< the whole ring
	bool budgetBound   = false;
	bool driverBound   = false;
};

/// History seconds at `fps`, plus the frame being written, at the clip's
/// size over `res`, within `budget` bytes and `maxLayers` layers, and never
/// fewer than 2.
RingPlan PlanRing( int clipWidth, int clipHeight, HistoryRes res, double historySeconds, double fps, int maxLayers,
                   double budget = kRingBudgetBytes );

/// Depth in frames, as the shader uses it: Depth seconds, but never more than
/// History, nor more than the ring holds behind the frame being written.
double DelayFrames( double depthSeconds, double historySeconds, int layers, double fps );

/// Where Noise and Bands have drifted to. Noise slides in two dimensions, so
/// each component is kept in [0, kLatticePeriod) on its own: reducing the
/// distance along Angle instead would jump by a period that is not a whole
/// number of cells on either axis. Bands repeat every 1, so their phase is
/// kept in [0, 1).
class Drift
{
public:
	/// `rate` cells (or repeats) a second along ( ax, ay ), for `dt` seconds.
	void Advance( double rate, double dt, double ax, double ay )
	{
		x    = reduce( x + rate * dt * ax, kLatticePeriod );
		y    = reduce( y + rate * dt * ay, kLatticePeriod );
		band = reduce( band + rate * dt, 1.0 );
	}
	double X() const
	{
		return x;
	}
	double Y() const
	{
		return y;
	}
	double Band() const
	{
		return band;
	}

private:
	static double reduce( double v, double period )
	{
		v -= period * std::floor( v / period );
		return v >= period ? 0.0 : v;
	}
	double x = 0.0, y = 0.0, band = 0.0;
};

} // namespace delayline
