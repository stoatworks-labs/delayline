#include "Controls.h"

#include <algorithm>
#include <cmath>

namespace delayline
{
namespace
{
double clamp01( float v )
{
	return std::clamp( static_cast< double >( v ), 0.0, 1.0 );
}
double geometric( float v, double low, double high )
{
	return low * std::pow( high / low, clamp01( v ) );
}
float inverseGeometric( double value, double low, double high )
{
	const double lo = std::min( low, high ), hi = std::max( low, high );
	return static_cast< float >( std::log( std::clamp( value, lo, hi ) / low ) / std::log( high / low ) );
}

constexpr double kDepthSeconds = 8.0, kDepthBeats = 16.0, kDepthBars = 4.0;
constexpr double kHistoryLow = 0.25, kHistoryHigh = 20.0;
constexpr int kQuantiseMost   = 32;
constexpr double kScaleLow = 1.0, kScaleHigh = 32.0;
constexpr double kSmoothMost = 0.08;
constexpr double kDriftMost  = 2.0;

const char* const kMapNames[]  = { "Horizontal", "Vertical", "Diagonal", "Radial", "Angular", "Luma", "Noise", "Bands" };
const char* const kSyncNames[] = { "Free", "Beat", "Bar" };
const char* const kResNames[]  = { "Full", "Half", "Quarter" };

ControlInfo standard( unsigned int id, const char* name, const char* group, float value )
{
	return { id, name, group, Kind::Standard, value, nullptr, 0 };
}
ControlInfo option( unsigned int id, const char* name, const char* group, float value, const char* const* names, int count )
{
	return { id, name, group, Kind::Option, value, names, count };
}
ControlInfo toggle( unsigned int id, const char* name, const char* group, bool value )
{
	return { id, name, group, Kind::Toggle, value ? 1.0f : 0.0f, nullptr, 0 };
}
ControlInfo of( unsigned int id, const char* name, const char* group, Kind kind, float value )
{
	return { id, name, group, kind, value, nullptr, 0 };
}

//---------------------------------------------------------------------------
// The defaults: a person in front of a camera. The top of the frame is now
// and the bottom a second and a half ago, blended between frames, so anyone
// moving sideways leans and anyone waving trails ribbons down the frame on
// the first frame the effect is on. Two seconds of history at half
// resolution: 249 MB at 1080p and 60 fps.
//---------------------------------------------------------------------------
const ControlInfo kTable[] = {
	option( PT_MAP, "Map", "Delay", static_cast< float >( MapKind::Vertical ), kMapNames, static_cast< int >( MapKind::Count ) ),
	standard( PT_DEPTH, "Depth", "Delay", ParamFromDepthUnits( 1.5, Sync::Free ) ),
	option( PT_SYNC, "Sync", "Delay", 0.0f, kSyncNames, static_cast< int >( Sync::Count ) ),
	toggle( PT_BLEND, "Blend", "Delay", true ),
	toggle( PT_INVERT, "Invert", "Delay", false ),
	standard( PT_QUANTISE, "Quantise", "Delay", 0.0f ),

	standard( PT_ANGLE, "Angle", "Map", 0.125f ),
	of( PT_CENTRE_X, "Centre X", "Map", Kind::XPos, 0.5f ),
	of( PT_CENTRE_Y, "Centre Y", "Map", Kind::YPos, 0.5f ),
	standard( PT_MAP_SCALE, "Map Scale", "Map", ParamFromMapScale( 4.0 ) ),
	standard( PT_MAP_SMOOTH, "Map Smooth", "Map", ParamFromMapSmooth( 0.01 ) ),
	standard( PT_DRIFT, "Drift", "Map", ParamFromDrift( 0.25 ) ),

	standard( PT_HISTORY, "History", "History", ParamFromHistory( 2.0 ) ),
	option( PT_HISTORY_RES, "History Res", "History", static_cast< float >( HistoryRes::Half ), kResNames,
	        static_cast< int >( HistoryRes::Count ) ),
	toggle( PT_FREEZE, "Freeze", "History", false ),

	standard( PT_MIX, "Mix", "Output", 1.0f ),
};

static_assert( sizeof( kTable ) / sizeof( kTable[ 0 ] ) == PT_ABOUT_FIRST, "every control needs a row in kTable" );
} // namespace

const ControlInfo& InfoOf( unsigned int id )
{
	return kTable[ std::min< unsigned int >( id, PT_ABOUT_FIRST - 1 ) ];
}

int ScaleOf( HistoryRes res )
{
	return res == HistoryRes::Quarter ? 4 : res == HistoryRes::Half ? 2 : 1;
}

int OptionIndex( float value, int count )
{
	const int index = static_cast< int >( std::lround( value ) );
	return std::clamp( index, 0, count - 1 );
}

namespace
{
double depthMost( Sync sync )
{
	return sync == Sync::Beat ? kDepthBeats : sync == Sync::Bar ? kDepthBars : kDepthSeconds;
}
} // namespace

double DepthUnitsFromParam( float value, Sync sync )
{
	const double v = clamp01( value );
	return depthMost( sync ) * v * v;
}
float ParamFromDepthUnits( double units, Sync sync )
{
	return static_cast< float >( std::sqrt( std::clamp( units / depthMost( sync ), 0.0, 1.0 ) ) );
}
double DepthSecondsFromParam( float value, Sync sync, double bpm )
{
	const double units = DepthUnitsFromParam( value, sync );
	const double beat  = 60.0 / std::max( bpm, 1e-3 );
	return sync == Sync::Beat ? units * beat : sync == Sync::Bar ? units * 4.0 * beat : units;
}

double HistoryFromParam( float value )
{
	return geometric( value, kHistoryLow, kHistoryHigh );
}
float ParamFromHistory( double seconds )
{
	return inverseGeometric( seconds, kHistoryLow, kHistoryHigh );
}

int QuantiseFromParam( float value )
{
	const int steps = static_cast< int >( std::lround( clamp01( value ) * kQuantiseMost ) );
	return steps < 2 ? 0 : steps;
}
float ParamFromQuantise( int steps )
{
	return static_cast< float >( std::clamp( steps, 0, kQuantiseMost ) ) / static_cast< float >( kQuantiseMost );
}

double AngleFromParam( float value )
{
	return 2.0 * kPi * clamp01( value );
}

double MapScaleFromParam( float value )
{
	return geometric( value, kScaleLow, kScaleHigh );
}
float ParamFromMapScale( double count )
{
	return inverseGeometric( count, kScaleLow, kScaleHigh );
}

double MapSmoothFromParam( float value )
{
	const double v = clamp01( value );
	return kSmoothMost * v * v;
}
float ParamFromMapSmooth( double sigma )
{
	return static_cast< float >( std::sqrt( std::clamp( sigma / kSmoothMost, 0.0, 1.0 ) ) );
}

double DriftFromParam( float value )
{
	const double s = 2.0 * clamp01( value ) - 1.0;
	return kDriftMost * s * std::fabs( s );
}
float ParamFromDrift( double rate )
{
	const double s = std::clamp( rate / kDriftMost, -1.0, 1.0 );
	const double r = std::sqrt( std::fabs( s ) );
	return static_cast< float >( 0.5 + 0.5 * ( s < 0.0 ? -r : r ) );
}

} // namespace delayline
