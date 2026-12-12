#include "Timing.h"

#include <algorithm>
#include <cmath>

namespace delayline
{
namespace
{
constexpr double kShortestFrame = 1.0 / 1000.0;
constexpr double kLongestFrame  = 0.25;
constexpr double kLowestFps     = 10.0;
constexpr double kHighestFps    = 240.0;
constexpr double kFpsSnap       = 1024.0;
constexpr double kAssumedFps    = 60.0;
} // namespace

void FrameRate::Add( double dt )
{
	if( !( dt >= kShortestFrame && dt <= kLongestFrame ) )
		return;
	window[ next ] = dt;
	next           = ( next + 1 ) % kWindow;
	count          = std::min( count + 1, kWindow );
}

double FrameRate::Fps() const
{
	if( forced > 0.0 )
		return forced;
	if( count == 0 )
		return kAssumedFps;
	double sorted[ kWindow ];
	std::copy( window, window + count, sorted );
	std::sort( sorted, sorted + count );
	const double median = count % 2 == 1 ? sorted[ count / 2 ] : 0.5 * ( sorted[ count / 2 - 1 ] + sorted[ count / 2 ] );
	const double fps    = std::clamp( 1.0 / median, kLowestFps, kHighestFps );
	return std::round( fps * kFpsSnap ) / kFpsSnap;
}

void FrameRate::Reset()
{
	count = 0;
	next  = 0;
}

RingPlan PlanRing( int clipWidth, int clipHeight, HistoryRes res, double historySeconds, double fps, int maxLayers, double budget )
{
	RingPlan plan;
	plan.scale      = ScaleOf( res );
	plan.width      = std::max( 1, ( clipWidth + plan.scale - 1 ) / plan.scale );
	plan.height     = std::max( 1, ( clipHeight + plan.scale - 1 ) / plan.scale );
	plan.frameBytes = 4.0 * plan.width * plan.height;
	//History seconds of frames BEHIND the one being written: a ring of n
	//layers reaches back n - 1 frames. The epsilon keeps 2 s at 60 fps at 120
	//frames when the product rounds a hair over.
	plan.wanted          = static_cast< int >( std::ceil( historySeconds * fps - 1e-6 ) ) + 1;
	const int byBudget   = static_cast< int >( std::floor( budget / plan.frameBytes ) );
	plan.layers          = plan.wanted;
	if( byBudget < plan.layers )
	{
		plan.layers      = byBudget;
		plan.budgetBound = true;
	}
	if( maxLayers > 0 && maxLayers < plan.layers )
	{
		plan.layers      = maxLayers;
		plan.driverBound = true;
		plan.budgetBound = false;
	}
	plan.layers = std::max( plan.layers, 2 );
	plan.bytes  = plan.frameBytes * plan.layers;
	return plan;
}

double DelayFrames( double depthSeconds, double historySeconds, int layers, double fps )
{
	const double held = static_cast< double >( std::max( layers - 1, 0 ) );
	return std::clamp( std::min( depthSeconds, historySeconds ) * fps, 0.0, held );
}

} // namespace delayline
