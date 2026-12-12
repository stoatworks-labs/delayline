#pragma once

#include "StoatworksAboutLinks.h"

/**
    The host's parameters, and what they mean.

    Every ranged parameter the host sees is 0..1, because `SetParamInfo`
    clamps an `FF_TYPE_STANDARD` default into 0..1 before `SetParamRange`
    could widen it. The conversions live in Controls.cpp, one function per
    control, each with its inverse where a default or the harness needs it.
    Option parameters hold the element index (an option reads back 0..1
    whatever its count, the fleet's trap, so the table's own count bounds it);
    Blend, Invert and Freeze are booleans.

    Units: seconds, beats and bars for time; the delay map d is a pure number
    in [0, 1]; lengths in the Map group are fractions of the frame or lattice
    cells across its height.
*/
namespace delayline
{
/// Every control, in the order Resolume shows them. The About block is
/// LAST, so the day a user guide adds a button no control moves.
enum ParamId : unsigned int
{
	// -- Delay: which pixel waits how long --------------------------------------
	PT_MAP = 0,
	PT_DEPTH,
	PT_SYNC,
	PT_BLEND,
	PT_INVERT,
	PT_QUANTISE,

	// -- Map: the shape of the delay map ----------------------------------------
	PT_ANGLE,
	PT_CENTRE_X,
	PT_CENTRE_Y,
	PT_MAP_SCALE,
	PT_MAP_SMOOTH,
	PT_DRIFT,

	// -- History: the ring of past frames --------------------------------------
	PT_HISTORY,
	PT_HISTORY_RES,
	PT_FREEZE,

	// -- Output -----------------------------------------------------------------
	PT_MIX,

	// -- The Stoatworks About block: a text line, then one button per link.
	PT_ABOUT_FIRST,
	PT_COUNT = PT_ABOUT_FIRST + 1 + stoatworks::about::kButtonCount
};

enum class Kind
{
	Standard,///< 0..1, converted in Controls.cpp
	Option,  ///< an element index
	Toggle,  ///< FF_TYPE_BOOLEAN, 0 or 1
	XPos,    ///< 0..1 across the frame
	YPos     ///< 0..1 up the frame
};

/// One control as the host is told about it.
struct ControlInfo
{
	unsigned int id;
	const char* name;  ///< at most 16 characters: FFGL's name field is not terminated
	const char* group;
	Kind kind;
	float defaultValue;///< in the host's units: 0..1, the index, or 0/1
	const char* const* options;
	int optionCount;
};

/// The table, indexed by ParamId, for every id below PT_ABOUT_FIRST.
const ControlInfo& InfoOf( unsigned int id );

//---------------------------------------------------------------------------
// Options. The shaders switch on these indices, so their order is fixed, and
// a new one is appended, never inserted (a saved composition stores the index).
//---------------------------------------------------------------------------
enum class MapKind
{
	Horizontal = 0,///< left now, right Depth ago
	Vertical,      ///< top now, bottom Depth ago
	Diagonal,      ///< along Angle: the frame's first corner now, its last Depth ago
	Radial,        ///< the centre now, the farthest corner Depth ago
	Angular,       ///< a hand from twelve o'clock, clockwise round the centre
	Luma,          ///< the clip's own brightness: bright parts arrive late
	Noise,         ///< integer-hash value noise, drifting
	Bands,         ///< a sawtooth of Map Scale repeats along Angle, drifting
	Count
};

/// What Depth is measured in.
enum class Sync
{
	Free = 0,///< seconds
	Beat,    ///< beats of the host's tempo
	Bar,     ///< bars of four beats
	Count
};

/// How the ring stores each frame: the hard cap on its memory.
enum class HistoryRes
{
	Full = 0,
	Half,
	Quarter,
	Count
};

/// Pixels of the clip per ring texel, along each axis.
int ScaleOf( HistoryRes res );

/// An option's index from the value the host stored.
int OptionIndex( float value, int count );

//---------------------------------------------------------------------------
// The mappings. Each says its range and its shape.
//---------------------------------------------------------------------------

/// Depth: how long the map's 1 waits. Quadratic, so the short end -- where a
/// camera effect lives -- has most of the travel: 0 to 8 seconds (Free), 0 to
/// 16 beats (Beat), 0 to 4 bars (Bar). At 120 BPM the three agree.
double DepthUnitsFromParam( float value, Sync sync );
float ParamFromDepthUnits( double units, Sync sync );
/// The same in seconds, at `bpm`.
double DepthSecondsFromParam( float value, Sync sync, double bpm );

/// History: how much of the past the ring keeps, 0.25 to 20 seconds,
/// geometrically.
double HistoryFromParam( float value );
float ParamFromHistory( double seconds );

/// Quantise: 0 (and 1) is continuous; 2 to 32 is that many steps.
int QuantiseFromParam( float value );
float ParamFromQuantise( int steps );

/// An angle, 0 to 360 degrees, linearly. Returned in radians.
double AngleFromParam( float value );

/// Map Scale: lattice cells across the frame's height (Noise), or repeats
/// along Angle (Bands). 1 to 32, geometrically.
double MapScaleFromParam( float value );
float ParamFromMapScale( double count );

/// Map Smooth: the Luma map's Gaussian blur, sigma as a fraction of the
/// frame's height, 0 to 0.08, quadratically. Exactly 0 is no blur at all.
double MapSmoothFromParam( float value );
float ParamFromMapSmooth( double sigma );

/// Drift: how fast Noise and Bands slide along Angle, -2 to +2 cells (or
/// repeats) a second, quadratically about the middle.
double DriftFromParam( float value );
float ParamFromDrift( double rate );

constexpr double kPi = 3.14159265358979323846;

} // namespace delayline
