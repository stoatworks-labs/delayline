#include "Shaders.h"

namespace delayline::shaders
{

const char* const kVersion = "#version 410 core\n";

const char* const kQuadVertex = R"(
layout( location = 0 ) in vec4 vPosition;
layout( location = 1 ) in vec2 vUV;

out vec2 uv;

void main()
{
	gl_Position = vPosition;
	uv          = vUV;
}
)";

//---------------------------------------------------------------------------
// Shared by every pass.
//---------------------------------------------------------------------------
const char* const kCommon = R"(
//Shaders.h's Hook and its constants, which this text must repeat.
const int kHookShowMap  = 1;
const int kHookLate     = 2;
const int kHookForward  = 4;
const int kHookNoKey    = 8;
const int kHookNearest  = 16;
const int kHookAlphaRaw = 32;
const int kHookFlatLuma = 64;
const int kHookCount    = 128;
const int kHookLiveKey  = 256;
const int kBlurTaps     = 12;
const float kKeyLow     = 1.0 / 255.0;
const float kKeyWidth   = 4.0 / 255.0;
//Timing.h's kLatticePeriod.
const int kLattice      = 256;

uniform int Hooks;

bool hooked( int bit )
{
	return ( Hooks & bit ) != 0;
}
)";

//---------------------------------------------------------------------------
// write: the clip now into one layer of the ring. Scale x Scale pixels to a
// texel, read with texelFetch and averaged: a copy at Full, an exact box mean
// below it (the sums of 8-bit codes are exact in float, and so is dividing
// them by 4 or 16). Pixels past the clip's edge repeat the edge.
//---------------------------------------------------------------------------
const char* const kWriteFragment = R"(
uniform sampler2D InputTexture;
uniform ivec2 Size; //the clip, pixels
uniform int Scale;  //pixels per ring texel along each axis

out vec4 fragColor;

void main()
{
	ivec2 texel = ivec2( gl_FragCoord.xy );
	if( Scale == 1 )
	{
		fragColor = texelFetch( InputTexture, min( texel, Size - 1 ), 0 );
		return;
	}
	vec4 sum = vec4( 0.0 );
	for( int j = 0; j < Scale; ++j )
		for( int i = 0; i < Scale; ++i )
			sum += texelFetch( InputTexture, min( texel * Scale + ivec2( i, j ), Size - 1 ), 0 );
	fragColor = sum / float( Scale * Scale );
}
)";

//---------------------------------------------------------------------------
// luma: the newest frame's brightness, into the map. Rec. 709's weights on
// the code values, as a monitor's luma meter reads them: they sum to 1, so a
// clip in [0, 1] gives a map in [0, 1].
//---------------------------------------------------------------------------
const char* const kLumaFragment = R"(
uniform sampler2DArray Ring;
uniform int Head;

out vec4 fragColor;

void main()
{
	vec4 c  = texelFetch( Ring, ivec3( ivec2( gl_FragCoord.xy ), Head ), 0 );
	float y = hooked( kHookFlatLuma ) ? c.g : dot( c.rgb, vec3( 0.2126, 0.7152, 0.0722 ) );
	fragColor = vec4( y, 0.0, 0.0, 1.0 );
}
)";

//---------------------------------------------------------------------------
// blur: one direction of a separable Gaussian over the luma map. Taps
// either side, `Spacing` texels apart (one, until 3 sigma outgrows kBlurTaps
// of them; the bilinear read covers between). The weights are normalised, so
// the result is a mean of map values: still in [0, 1].
//---------------------------------------------------------------------------
const char* const kBlurFragment = R"(
uniform sampler2D Source;
uniform vec2 Direction;//( 1, 0 ) or ( 0, 1 )
uniform float Spacing; //texels between taps
uniform float Sigma;   //texels

out vec4 fragColor;

void main()
{
	vec2 size  = vec2( textureSize( Source, 0 ) );
	vec2 at    = gl_FragCoord.xy / size;
	vec2 stepUv = Direction * Spacing / size;
	float sum = 0.0, weights = 0.0;
	for( int i = -kBlurTaps; i <= kBlurTaps; ++i )
	{
		float x = float( i ) * Spacing;
		float w = exp( -0.5 * x * x / ( Sigma * Sigma ) );
		sum += w * texture( Source, at + float( i ) * stepUv ).r;
		weights += w;
	}
	fragColor = vec4( sum / weights, 0.0, 0.0, 1.0 );
}
)";

//---------------------------------------------------------------------------
// delay: every pixel its own camera, on a delay line of its own length.
//---------------------------------------------------------------------------
const char* const kDelayFragment = R"(
uniform sampler2D InputTexture;//the clip now
uniform sampler2DArray Ring;   //the last Layers frames; Head is the newest
uniform sampler2D LumaMap;     //Map on Luma: the newest frame's (smoothed) brightness
uniform ivec2 Size;            //the clip, pixels
uniform ivec2 ViewOrigin;      //the host's viewport origin
uniform ivec2 RingSize;        //ring texels
uniform int Scale;             //clip pixels per ring texel
uniform int Layers;
uniform int Head;
uniform sampler2D Ages;        //R32F, Layers x 1: seconds from the newest layer to the one k back
uniform sampler2D Latest;      //Freeze below Full: the newest frame recorded, full size, RGBA8
uniform int Frozen;
uniform float DelaySeconds;    //Depth, already clamped to History
uniform float CountFps;        //kHookCount only: the estimate a frame count would use
uniform int MapIndex;
uniform int BlendFrames;
uniform int InvertMap;
uniform int Steps;             //Quantise: 0 continuous, else 2..32
uniform vec2 Axis;             //cos, sin of Angle
uniform vec2 AxisRange;        //dot( pixel centre, Axis ) at the frame's first and last corner
uniform vec2 Centre;           //pixels
uniform float FarCorner;       //pixels from Centre to the farthest corner's pixel centre
uniform float CellsPerPixel;   //Noise: lattice cells per pixel
uniform vec2 NoiseOffset;      //Noise: how far it has drifted, cells, each in [0, kLattice)
uniform float Repeats;         //Bands: sawtooth repeats across the frame along Angle
uniform float BandPhase;       //Bands: how far they have drifted, repeats, [0, 1)
uniform float MixAmount;

out vec4 fragColor;

const float kTwoPi = 6.28318530717958648;

//atan( z ) for z in [0, 1]: Abramowitz and Stegun 4.4.49, |error| <= 2e-8.
float atanUnit( float z )
{
	float z2 = z * z;
	return z * ( 1.0 + z2 * ( -0.3333314528 + z2 * ( 0.1999355085 + z2 * ( -0.1420889944 + z2 * ( 0.1065626393
	           + z2 * ( -0.0752896400 + z2 * ( 0.0429096138 + z2 * ( -0.0161657367 + z2 * 0.0028662257 ) ) ) ) ) ) ) );
}

//Clockwise from twelve o'clock, in turns, [0, 1).
float turnsOf( vec2 d )
{
	vec2 m = abs( d );
	if( m.x == 0.0 && m.y == 0.0 )
		return 0.0;
	float angle = m.x <= m.y ? atanUnit( m.x / m.y ) : 0.25 * kTwoPi - atanUnit( m.y / m.x );
	if( d.y < 0.0 )
		angle = 0.5 * kTwoPi - angle;
	if( d.x < 0.0 )
		angle = kTwoPi - angle;
	float turns = angle / kTwoPi;
	return turns >= 1.0 ? turns - 1.0 : turns;
}

//PCG's output mix: exact in 32 bits on every GPU, unlike fract( sin ).
uint pcg( uint v )
{
	uint state = v * 747796405u + 2891336453u;
	uint word  = ( ( state >> ( ( state >> 28u ) + 4u ) ) ^ state ) * 277803737u;
	return ( word >> 22u ) ^ word;
}

//A lattice point's value, in [0, 1]: 24 bits of the hash over 2^24 - 1.
float cellValue( ivec2 cell )
{
	uvec2 c = uvec2( cell % kLattice );
	return float( pcg( c.x | ( c.y << 8u ) ) >> 8u ) * ( 1.0 / 16777215.0 );
}

//Value noise: the four lattice values round a point, weighted by the quintic
//fade. Weights in [0, 1] that sum to 1, so the result is in [0, 1].
float valueNoise( vec2 q )
{
	//Two whole periods on, so the cell is never negative (q >= -kLattice):
	//GLSL leaves % undefined on negative operands.
	q += 2.0 * float( kLattice );
	vec2 base = floor( q );
	vec2 t    = q - base;
	vec2 fade = t * t * t * ( t * ( t * 6.0 - 15.0 ) + 10.0 );
	ivec2 i   = ivec2( base );
	float a   = cellValue( i );
	float b   = cellValue( i + ivec2( 1, 0 ) );
	float c   = cellValue( i + ivec2( 0, 1 ) );
	float d   = cellValue( i + ivec2( 1, 1 ) );
	float bottom = a + ( b - a ) * fade.x;
	float top    = c + ( d - c ) * fade.x;
	return bottom + ( top - bottom ) * fade.y;
}

//Where a pixel centre lies along Angle: 0 at the frame's first corner, 1 at its last.
float alongAxis( vec2 p )
{
	return ( dot( p, Axis ) - AxisRange.x ) / ( AxisRange.y - AxisRange.x );
}

//The delay map, before Invert and Quantise.
float delayMap( vec2 p )
{
	vec2 frame = vec2( Size );
	if( MapIndex == 0 )
		return ( p.x - 0.5 ) / max( frame.x - 1.0, 1.0 );
	if( MapIndex == 1 )
		return ( frame.y - 0.5 - p.y ) / max( frame.y - 1.0, 1.0 );
	if( MapIndex == 2 )
		return alongAxis( p );
	if( MapIndex == 3 )
		return length( p - Centre ) / FarCorner;
	if( MapIndex == 4 )
		return turnsOf( p - Centre );
	if( MapIndex == 5 )
	{
		//At Full the map is the clip's size: fetch the texel, since a filtered
		//read at a texel centre is a hair off on Apple's software renderer.
		if( Scale == 1 )
			return texelFetch( LumaMap, ivec2( p ), 0 ).r;
		return texture( LumaMap, p / ( float( Scale ) * vec2( RingSize ) ) ).r;
	}
	if( MapIndex == 6 )
		return valueNoise( p * CellsPerPixel - NoiseOffset );
	return fract( Repeats * alongAxis( p ) - BandPhase );
}

//How long before the newest layer the one `back` layers back was recorded.
float ageOf( int back )
{
	return texelFetch( Ages, ivec2( back, 0 ), 0 ).r;
}

//Where in the ring the moment tau seconds before the newest layer lies:
//layer `back` and the fraction f of the way to the next one back, by their
//recorded times. Past the oldest layer, the oldest. Ages rise strictly from
//0, so a binary search keeps age( lo ) <= tau < age( hi ).
void locate( float tau, out int back, out float f )
{
	int last = Layers - 1;
	if( tau >= ageOf( last ) )
	{
		back = last;
		f    = 0.0;
		return;
	}
	int lo = 0;
	int hi = last;
	while( hi - lo > 1 )
	{
		int mid = ( lo + hi ) / 2;
		if( ageOf( mid ) <= tau )
			lo = mid;
		else
			hi = mid;
	}
	float a0 = ageOf( lo );
	back     = lo;
	f        = ( tau - a0 ) / ( ageOf( hi ) - a0 );
}

//The ring, `back` frames before the newest. back is in [0, Layers - 1].
vec4 ringAt( int back, vec2 p )
{
	int layer = hooked( kHookForward ) ? ( Head + back ) % Layers : ( Head - back + Layers ) % Layers;
	if( Scale == 1 )
		return texelFetch( Ring, ivec3( ivec2( p ), layer ), 0 );
	return texture( Ring, vec3( p / ( float( Scale ) * vec2( RingSize ) ), float( layer ) ) );
}

void main()
{
	vec2 p   = gl_FragCoord.xy - vec2( ViewOrigin );
	vec4 now = texelFetch( InputTexture, ivec2( p ), 0 );

	float d = delayMap( p );
	if( hooked( kHookShowMap ) )
	{
		fragColor = vec4( d, d, d, 1.0 );
		return;
	}
	d = clamp( d, 0.0, 1.0 );
	if( InvertMap != 0 )
		d = 1.0 - d;
	if( Steps >= 2 )
		d = min( floor( d * float( Steps ) ), float( Steps - 1 ) ) / float( Steps - 1 );

	//The delay, in seconds, found in the ring by the layers' own times. a +
	//( b - a ) f with f = 0 at a layer's moment, and a == b in a still
	//picture, so both come back as a exactly.
	float tau = d * DelaySeconds;
	int last  = Layers - 1;
	int k;
	float f;
	if( hooked( kHookCount ) )
	{
		float frames = tau * CountFps;
		k            = min( int( floor( frames ) ), last );
		f            = k == last ? 0.0 : frames - floor( frames );
	}
	else
		locate( tau, k, f );
	int late = hooked( kHookLate ) ? 1 : 0;
	vec4 delayed;
	if( BlendFrames != 0 && !hooked( kHookNearest ) )
	{
		int n0      = min( k + late, last );
		int n1      = min( n0 + 1, last );
		vec4 a      = ringAt( n0, p );
		vec4 b      = ringAt( n1, p );
		delayed     = n1 == n0 ? a : a + ( b - a ) * f;
	}
	else
	{
		int n   = min( k + ( f >= 0.5 ? 1 : 0 ) + late, last );
		delayed = ringAt( n, p );
	}

	//The detail key. Below Full the ring is a smaller copy, and showing it
	//everywhere would soften a still picture. Where the frame k back matches
	//the newest one to within the ring's rounding, nothing moved there, and
	//the clip as it is now -- full size -- is the same moment.
	if( Scale > 1 && !hooked( kHookNoKey ) )
	{
		vec4 gap    = abs( delayed - ringAt( 0, p ) );
		float delta = max( max( gap.r, gap.g ), max( gap.b, gap.a ) );
		float w     = clamp( ( delta - kKeyLow ) / kKeyWidth, 0.0, 1.0 );
		//Frozen, the present is the last frame recorded, not the clip.
		vec4 present = Frozen != 0 && !hooked( kHookLiveKey ) ? texelFetch( Latest, ivec2( p ), 0 ) : now;
		delayed      = w <= 0.0 ? present : ( w >= 1.0 ? delayed : present + ( delayed - present ) * w );
	}

	//Mix 0 is the clip exactly, alpha included; Mix 1 the delay line exactly.
	vec4 shown = MixAmount <= 0.0 ? now : ( MixAmount >= 1.0 ? delayed : now + ( delayed - now ) * MixAmount );
	if( hooked( kHookAlphaRaw ) )
		shown.a = delayed.a;
	fragColor = shown;
}
)";

std::string Assemble( Pass pass )
{
	std::string out = kVersion;
	out += kCommon;
	switch( pass )
	{
	case Pass::Write: out += kWriteFragment; break;
	case Pass::Luma: out += kLumaFragment; break;
	case Pass::Blur: out += kBlurFragment; break;
	case Pass::Delay: out += kDelayFragment; break;
	}
	return out;
}

} // namespace delayline::shaders
