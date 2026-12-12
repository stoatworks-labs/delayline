/**
    dytest -- render Delayline offline, and measure which moment each pixel
    of the picture shows.

    It drives the REAL plugin class, through the same ProcessOpenGL a host
    calls, on a synthetic clock, in a headless CGL context, and reads the
    host's output back as floats. What the picture is measured against is
    the delay line, not the code:

      - a frame-code card is one flat colour a frame, every channel (alpha
        included) a different sequence of 8-bit codes, so a pixel of the
        output says exactly which frame it came from;
      - a ramp card is a linear function of position and time, so a time
        blend of two frames is exactly the ramp at the moment between them,
        and the lean and stretch of a moving thing are slopes read out of
        the picture;
      - the delay map itself is read out of the shader that ships
        (kHookShowMap), from a second instance run in lockstep, and checked
        against closed forms in double (atan2, hypot) where it has one.

        dytest --out /tmp/delayline.png   the defaults on the moving test clip
        dytest --list                     every parameter and its default
        dytest --pipe                     raw RGBA frames in on stdin, out on stdout
        dytest --film N                   N frames of the test clip, raw RGBA on stdout

    `--script` is the fleet's cue format for --pipe/--film: `frame  Name  value`,
    ramped between cues (options and booleans step).
        dytest --offline                  the checks that need no GL context (CI)

    DYTEST_RENDERER=software asks for Apple's software renderer by id, on a
    Mac with a GPU: what a GPU-less CI runner falls back to.
*/

#include "Controls.h"
#include "Delayline.h"
#include "Shaders.h"
#include "Timing.h"

#include <OpenGL/OpenGL.h>
#include <OpenGL/gl3.h>
#include <zlib.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

using namespace delayline;

namespace
{
using Floats = std::vector< float >;
using Bytes  = std::vector< unsigned char >;

//---------------------------------------------------------------------------
// Reporting.
//---------------------------------------------------------------------------
int g_failures = 0;

std::string fmt( const char* format, ... )
{
	char buffer[ 4096 ];
	va_list args;
	va_start( args, format );
	std::vsnprintf( buffer, sizeof( buffer ), format, args );
	va_end( args );
	return buffer;
}

void Check( bool condition, const std::string& message )
{
	std::printf( "  %s  %s\n", condition ? "ok  " : "FAIL", message.c_str() );
	if( !condition )
		++g_failures;
}

int Verdict()
{
	std::printf( "\n  %s\n", g_failures == 0 ? "PASS" : "FAIL" );
	return g_failures == 0 ? 0 : 1;
}

//---------------------------------------------------------------------------
// Tolerances, each with where it comes from.
//---------------------------------------------------------------------------
/// Whether a pixel holds a frame's code. Bit for bit on this Mac's GPU. Apple's
/// software renderer reads flat texels through its bilinear filter a float's
/// last bit or two off (slitscan's trap), so 2^-20 is allowed: a four-thousandth
/// of the 1/255 by which any two codes differ, so no frame can pass for another.
constexpr double kFrameRounding = 1.0 / ( 1 << 20 );
/// One 8-bit code value.
constexpr double kCode = 1.0 / 255.0;

//---------------------------------------------------------------------------
// PNG. zlib ships with the OS.
//---------------------------------------------------------------------------
void putU32( Bytes& out, uint32_t value )
{
	out.push_back( static_cast< unsigned char >( value >> 24 ) );
	out.push_back( static_cast< unsigned char >( value >> 16 ) );
	out.push_back( static_cast< unsigned char >( value >> 8 ) );
	out.push_back( static_cast< unsigned char >( value ) );
}

void putChunk( Bytes& out, const char* type, const Bytes& data )
{
	putU32( out, static_cast< uint32_t >( data.size() ) );
	const size_t start = out.size();
	out.insert( out.end(), type, type + 4 );
	out.insert( out.end(), data.begin(), data.end() );
	uLong crc = crc32( 0L, Z_NULL, 0 );
	crc       = crc32( crc, out.data() + start, static_cast< uInt >( 4 + data.size() ) );
	putU32( out, static_cast< uint32_t >( crc ) );
}

/// `rgba` is floats, row 0 at the BOTTOM (GL's order); the file is written
/// top row first, which is the only place anything here flips. Opaque: the
/// looks are pictures of the colour; alpha is checked by --mix0 and --map.
bool writePng( const std::string& path, int width, int height, const Floats& rgba )
{
	Bytes raw;
	raw.reserve( static_cast< size_t >( height ) * ( 1 + static_cast< size_t >( width ) * 4 ) );
	for( int y = height - 1; y >= 0; --y )
	{
		raw.push_back( 0 );
		for( int x = 0; x < width; ++x )
			for( int c = 0; c < 4; ++c )
			{
				const float v = c == 3 ? 1.0f : rgba[ ( static_cast< size_t >( y ) * width + x ) * 4 + c ];
				raw.push_back( static_cast< unsigned char >( std::lround( std::clamp( v, 0.0f, 1.0f ) * 255.0f ) ) );
			}
	}
	uLongf compressedSize = compressBound( static_cast< uLong >( raw.size() ) );
	Bytes compressed( compressedSize );
	if( compress2( compressed.data(), &compressedSize, raw.data(), static_cast< uLong >( raw.size() ), 9 ) != Z_OK )
		return false;
	compressed.resize( compressedSize );

	Bytes png = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
	Bytes ihdr;
	putU32( ihdr, static_cast< uint32_t >( width ) );
	putU32( ihdr, static_cast< uint32_t >( height ) );
	ihdr.insert( ihdr.end(), { 8, 6, 0, 0, 0 } );
	putChunk( png, "IHDR", ihdr );
	putChunk( png, "IDAT", compressed );
	putChunk( png, "IEND", {} );
	FILE* file = std::fopen( path.c_str(), "wb" );
	if( !file )
		return false;
	const size_t written = std::fwrite( png.data(), 1, png.size(), file );
	std::fclose( file );
	return written == png.size();
}

//---------------------------------------------------------------------------
// The context.
//---------------------------------------------------------------------------
bool g_software = false;

CGLContextObj createContext()
{
	const CGLPixelFormatAttribute accelerated[] = {
		kCGLPFAOpenGLProfile, static_cast< CGLPixelFormatAttribute >( kCGLOGLPVersion_GL4_Core ),
		kCGLPFAAccelerated,
		kCGLPFAColorSize, static_cast< CGLPixelFormatAttribute >( 24 ),
		kCGLPFAAlphaSize, static_cast< CGLPixelFormatAttribute >( 8 ),
		static_cast< CGLPixelFormatAttribute >( 0 )
	};
	const CGLPixelFormatAttribute fallback[] = {
		kCGLPFAOpenGLProfile, static_cast< CGLPixelFormatAttribute >( kCGLOGLPVersion_GL4_Core ),
		kCGLPFAColorSize, static_cast< CGLPixelFormatAttribute >( 24 ),
		kCGLPFAAlphaSize, static_cast< CGLPixelFormatAttribute >( 8 ),
		static_cast< CGLPixelFormatAttribute >( 0 )
	};
	const CGLPixelFormatAttribute generic[] = {
		kCGLPFAOpenGLProfile, static_cast< CGLPixelFormatAttribute >( kCGLOGLPVersion_GL4_Core ),
		kCGLPFARendererID, static_cast< CGLPixelFormatAttribute >( kCGLRendererGenericFloatID ),
		kCGLPFAColorSize, static_cast< CGLPixelFormatAttribute >( 24 ),
		kCGLPFAAlphaSize, static_cast< CGLPixelFormatAttribute >( 8 ),
		static_cast< CGLPixelFormatAttribute >( 0 )
	};

	CGLPixelFormatObj format = nullptr;
	GLint formatCount        = 0;
	const char* renderer     = std::getenv( "DYTEST_RENDERER" );
	if( renderer != nullptr && std::strcmp( renderer, "software" ) == 0 )
	{
		if( CGLChoosePixelFormat( generic, &format, &formatCount ) != kCGLNoError || format == nullptr )
			return nullptr;
		g_software = true;
		std::fprintf( stderr, "dytest: DYTEST_RENDERER=software, Apple's software renderer\n" );
	}
	else if( CGLChoosePixelFormat( accelerated, &format, &formatCount ) != kCGLNoError || format == nullptr )
	{
		if( CGLChoosePixelFormat( fallback, &format, &formatCount ) != kCGLNoError || format == nullptr )
			return nullptr;
	}
	CGLContextObj context = nullptr;
	const CGLError error  = CGLCreateContext( format, nullptr, &context );
	CGLDestroyPixelFormat( format );
	if( error != kCGLNoError )
		return nullptr;
	CGLSetCurrentContext( context );
	return context;
}

const char* kindName( unsigned int type )
{
	switch( type )
	{
	case FF_TYPE_BOOLEAN: return "bool";
	case FF_TYPE_EVENT: return "event";
	case FF_TYPE_OPTION: return "option";
	case FF_TYPE_STANDARD: return "standard";
	case FF_TYPE_TEXT: return "text";
	case FF_TYPE_XPOS: return "x";
	case FF_TYPE_YPOS: return "y";
	default: return "other";
	}
}

//---------------------------------------------------------------------------
// Pictures. Every one is rows BOTTOM first (GL's order), as uploaded.
//---------------------------------------------------------------------------
/// Eight bits, as a host's clip is.
float eightBit( double v )
{
	return static_cast< float >( std::lround( std::clamp( v, 0.0, 1.0 ) * 255.0 ) / 255.0 );
}

double smoothEdge( double distance, double softness )
{
	return std::clamp( 0.5 - distance / softness, 0.0, 1.0 );
}

/// Distance from p to the segment a-b.
double segment( double px, double py, double ax, double ay, double bx, double by )
{
	const double vx = bx - ax, vy = by - ay;
	const double t  = std::clamp( ( ( px - ax ) * vx + ( py - ay ) * vy ) / ( vx * vx + vy * vy ), 0.0, 1.0 );
	return std::hypot( px - ax - t * vx, py - ay - t * vy );
}

/**
	The synthetic camera clip at t seconds: what a person in front of a camera
	gives the effect, made in code. A dim room (a gradient and a static
	panelled wall, so the detail key has still detail to keep sharp); a figure
	-- head, body, two swinging arms, legs -- walking side to side and waving;
	a strip of colour bars scrolling along the floor; and a square turning in
	the top right. With `alpha`, the room is half transparent and the figure
	opaque, as a keyed clip is.
*/
Floats buildClip( int width, int height, double t, bool alpha = false )
{
	Floats card( static_cast< size_t >( width ) * height * 4 );
	const double s      = height;
	const double aspect = static_cast< double >( width ) / height;
	//The figure: walking, in units of the frame height from the bottom-left.
	const double fx = aspect * ( 0.5 + 0.3 * std::sin( 0.9 * t ) );
	const double fy = 0.18 + 0.015 * std::fabs( std::sin( 3.6 * t ) );
	const double headX = fx, headY = fy + 0.56;
	const double shoulderY = fy + 0.44;
	const double armL = 1.9 + 0.9 * std::sin( 3.1 * t ), armR = -1.9 + 0.9 * std::sin( 3.1 * t + 2.0 );
	const double stride = 0.35 * std::sin( 3.6 * t );
	const double spin   = 2.0 * 3.14159265358979 * 0.45 * t;
	const double cs = std::cos( spin ), sn = std::sin( spin );
	for( int y = 0; y < height; ++y )
		for( int x = 0; x < width; ++x )
		{
			const double u = ( x + 0.5 ) / s, v = ( y + 0.5 ) / s;
			//The room: a cool gradient, and a wall of vertical panels.
			double r = 0.16 + 0.10 * v, g = 0.18 + 0.12 * v, b = 0.24 + 0.16 * v;
			const int panel = static_cast< int >( std::floor( u * 9.0 ) );
			if( v > 0.2 && ( panel % 2 ) == 0 )
			{
				r += 0.05;
				g += 0.04;
				b += 0.02;
			}
			if( v > 0.2 && std::fabs( u * 9.0 - std::round( u * 9.0 ) ) < 0.02 )
				r = g = b = 0.08;
			double a = alpha ? 0.5 : 1.0;
			//The floor's colour bars, scrolling.
			if( v < 0.12 )
			{
				const double along          = u / aspect + 0.2 * t;
				const int bar               = static_cast< int >( std::floor( ( along - std::floor( along ) ) * 7.0 ) ) % 7;
				const double bars[ 7 ][ 3 ] = { { 1, 1, 1 }, { 1, 1, 0 }, { 0, 1, 1 }, { 0, 1, 0 }, { 1, 0, 1 }, { 1, 0, 0 }, { 0, 0, 1 } };
				r = 0.75 * bars[ bar ][ 0 ];
				g = 0.75 * bars[ bar ][ 1 ];
				b = 0.75 * bars[ bar ][ 2 ];
			}
			//The turning square, top right.
			{
				const double dx = u - ( aspect - 0.22 ), dy = v - 0.78;
				const double qx = cs * dx + sn * dy, qy = -sn * dx + cs * dy;
				if( std::max( std::fabs( qx ), std::fabs( qy ) ) < 0.09 )
				{
					r = 0.95;
					g = 0.8;
					b = 0.2;
					if( std::fabs( qx ) < 0.025 )
						r = g = b = 0.1;
				}
			}
			//The figure.
			double cover = 0.0, fr = 0.0, fg = 0.0, fb = 0.0;
			auto paint = [ & ]( double c, double cr, double cg, double cb ) {
				if( c > cover )
				{
					cover = c;
					fr    = cr;
					fg    = cg;
					fb    = cb;
				}
			};
			const double soft = 2.0 / s;
			//legs
			paint( smoothEdge( segment( u, v, fx - 0.03, fy + 0.2, fx - 0.03 - 0.12 * stride, fy - 0.05 ) - 0.035, soft ), 0.15, 0.2, 0.55 );
			paint( smoothEdge( segment( u, v, fx + 0.03, fy + 0.2, fx + 0.03 + 0.12 * stride, fy - 0.05 ) - 0.035, soft ), 0.15, 0.2, 0.55 );
			//body
			paint( smoothEdge( segment( u, v, fx, fy + 0.22, fx, shoulderY ) - 0.08, soft ), 0.85, 0.2, 0.18 );
			//arms
			paint( smoothEdge( segment( u, v, fx - 0.07, shoulderY, fx - 0.07 + 0.2 * std::sin( armL ), shoulderY + 0.2 * std::cos( armL ) ) - 0.025,
			                   soft ),
			       0.95, 0.75, 0.6 );
			paint( smoothEdge( segment( u, v, fx + 0.07, shoulderY, fx + 0.07 + 0.2 * std::sin( armR ), shoulderY + 0.2 * std::cos( armR ) ) - 0.025,
			                   soft ),
			       0.95, 0.75, 0.6 );
			//head
			paint( smoothEdge( std::hypot( u - headX, v - headY ) - 0.07, soft ), 0.95, 0.78, 0.62 );
			r = r + ( fr - r ) * cover;
			g = g + ( fg - g ) * cover;
			b = b + ( fb - b ) * cover;
			a = a + ( 1.0 - a ) * cover;
			float* o = &card[ ( static_cast< size_t >( y ) * width + x ) * 4 ];
			o[ 0 ]   = eightBit( r );
			o[ 1 ]   = eightBit( g );
			o[ 2 ]   = eightBit( b );
			o[ 3 ]   = eightBit( a );
		}
	return card;
}

/// The frame-code card's value for frame f: every channel an 8-bit code, each
/// a different sequence (one swapped would show), alpha included (the delayed
/// alpha is the claim). The frames the checks use are at most 255 apart, and
/// `codesDistinct` proves any two of them differ by at least 5 codes in some
/// channel -- the detail key's full-swing threshold, so below Full the key
/// can never take one frame for another.
struct Code
{
	float c[ 4 ];
};
Code frameCode( int f )
{
	const int g = f + 1000;//never negative
	return { { static_cast< float >( ( ( 7 * g + 3 ) % 256 ) / 255.0 ), static_cast< float >( ( ( 37 * g + 11 ) % 256 ) / 255.0 ),
	           static_cast< float >( ( ( 101 * g + 7 ) % 256 ) / 255.0 ), static_cast< float >( ( ( 53 * g + 200 ) % 256 ) / 255.0 ) } };
}

bool codesDistinct( int span, int& worstGap )
{
	worstGap = 256;
	for( int a = 0; a < 512; ++a )
		for( int b = a + 1; b <= a + span; ++b )
		{
			const Code p = frameCode( a ), q = frameCode( b );
			int gap = 0;
			for( int c = 0; c < 4; ++c )
				gap = std::max( gap, static_cast< int >( std::lround( std::fabs( p.c[ c ] - q.c[ c ] ) * 255.0 ) ) );
			worstGap = std::min( worstGap, gap );
		}
	return worstGap >= 5;
}

void fillCode( Floats& card, const Code& code )
{
	for( size_t i = 0; i < card.size(); i += 4 )
		for( int c = 0; c < 4; ++c )
			card[ i + c ] = code.c[ c ];
}

bool holdsCode( const float* o, const Code& v )
{
	for( int c = 0; c < 4; ++c )
		if( std::fabs( o[ c ] - v.c[ c ] ) > kFrameRounding )
			return false;
	return true;
}

GLuint makeTexture( int width, int height, const float* pixels )
{
	GLuint texture = 0;
	glGenTextures( 1, &texture );
	glBindTexture( GL_TEXTURE_2D, texture );
	glTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA32F, width, height, 0, GL_RGBA, GL_FLOAT, pixels );
	//Linear, as a host's clip texture is.
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
	glBindTexture( GL_TEXTURE_2D, 0 );
	return texture;
}

//---------------------------------------------------------------------------
// A rig: the real plugin, a float output framebuffer, a synthetic clock and
// a synthetic beat.
//---------------------------------------------------------------------------
struct Rig
{
	DelaylinePlugin plugin;
	int width = 0, height = 0;
	GLuint sourceTexture = 0, outputTexture = 0, outputFBO = 0;
	int frame  = 0;
	double fps = 60.0;
	double bpm = 120.0;///< 0: no beat sent
	/// The host's clock: SetTime( origin + seconds x unit ), declared to the
	/// plugin as `clockScale` seconds a unit.
	double timeOrigin = 0.0, timeUnit = 1.0, clockScale = 1.0;
	std::function< void( int ) > beforeFrame;

	ProcessOpenGLStruct process    = {};
	FFGLTextureStruct inputStruct  = {};
	FFGLTextureStruct* inputs[ 1 ] = { nullptr };

	~Rig()
	{
		plugin.DeInitGL();
		release();
	}

	void release()
	{
		if( outputFBO )
			glDeleteFramebuffers( 1, &outputFBO );
		if( outputTexture )
			glDeleteTextures( 1, &outputTexture );
		if( sourceTexture )
			glDeleteTextures( 1, &sourceTexture );
		outputFBO = outputTexture = sourceTexture = 0;
	}

	bool attach( int w, int h, const Floats* picture )
	{
		width         = w;
		height        = h;
		outputTexture = makeTexture( width, height, nullptr );
		glGenFramebuffers( 1, &outputFBO );
		glBindFramebuffer( GL_FRAMEBUFFER, outputFBO );
		glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, outputTexture, 0 );
		if( glCheckFramebufferStatus( GL_FRAMEBUFFER ) != GL_FRAMEBUFFER_COMPLETE )
			return false;
		process.HostFBO   = outputFBO;
		const Floats card = picture ? *picture : buildClip( width, height, 0.0 );
		sourceTexture     = makeTexture( width, height, card.data() );
		inputStruct.Width = inputStruct.HardwareWidth = static_cast< FFUInt32 >( width );
		inputStruct.Height = inputStruct.HardwareHeight = static_cast< FFUInt32 >( height );
		inputStruct.Handle                              = sourceTexture;
		inputs[ 0 ]                                     = &inputStruct;
		process.numInputTextures                        = 1;
		process.inputTextures                           = inputs;
		return true;
	}

	bool Init( int w, int h, const Floats* picture = nullptr )
	{
		FFGLViewportStruct viewport = {};
		viewport.width              = static_cast< FFUInt32 >( w );
		viewport.height             = static_cast< FFUInt32 >( h );
		if( plugin.InitGL( &viewport ) != FF_SUCCESS )
		{
			std::fprintf( stderr, "InitGL failed -- see ~/Library/Logs/delayline for which shader\n" );
			return false;
		}
		plugin.SetClockScaleForTest( clockScale );
		return attach( w, h, picture );
	}

	/// The host's raster changes under a running instance: no InitGL.
	bool Resize( int w, int h, const Floats* picture = nullptr )
	{
		release();
		return attach( w, h, picture );
	}

	void Upload( const Floats& picture )
	{
		glBindTexture( GL_TEXTURE_2D, sourceTexture );
		glTexSubImage2D( GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RGBA, GL_FLOAT, picture.data() );
		glBindTexture( GL_TEXTURE_2D, 0 );
	}

	void Set( unsigned int id, float value )
	{
		plugin.SetFloatParameter( id, value );
	}
	template< typename E >
	void Option( unsigned int id, E value )
	{
		plugin.SetFloatParameter( id, static_cast< float >( static_cast< int >( value ) ) );
	}

	/// A host that does not keep perfect time: every timestamp after the
	/// first up to `jitter` seconds early or late, a fixed pseudo-random
	/// sequence of frame numbers.
	double jitter = 0.0;
	/// A host that changes its rate: before frame `rateFrom`, `fpsBefore`.
	int rateFrom     = 0;
	double fpsBefore = 0.0;

	double Seconds( int f ) const
	{
		double t = f < rateFrom ? f / fpsBefore : ( rateFrom > 0 ? rateFrom / fpsBefore : 0.0 ) + ( f - rateFrom ) / fps;
		if( jitter > 0.0 && f > 0 )
		{
			uint32_t v = static_cast< uint32_t >( f ) * 2654435761u + 12345u;
			v ^= v >> 15;
			v *= 2246822519u;
			v ^= v >> 13;
			t += ( static_cast< double >( v >> 8 ) / 8388608.0 - 1.0 ) * jitter;
		}
		return t;
	}

	/// The frame each layer holds, newest first: the ProcessOpenGL call that
	/// wrote it, counted from 1, is this rig's frame counted from 0.
	std::vector< int > LayerFrames() const
	{
		std::vector< int > frames;
		for( long call : plugin.LayerCallsForTest() )
			frames.push_back( static_cast< int >( call ) - 1 );
		return frames;
	}

	/// The frame the last Render showed.
	int Last() const
	{
		return frame - 1;
	}

	bool Render( int frames = 1 )
	{
		for( int i = 0; i < frames; ++i )
		{
			if( beforeFrame )
				beforeFrame( frame );
			plugin.SetTime( timeOrigin + Seconds( frame ) * timeUnit );
			if( bpm > 0.0 )
				plugin.SetBeatInfo( static_cast< float >( bpm ), static_cast< float >( std::fmod( Seconds( frame ) * bpm / 240.0, 1.0 ) ) );
			++frame;
			glBindFramebuffer( GL_FRAMEBUFFER, outputFBO );
			glViewport( 0, 0, width, height );
			glClearColor( 0.0f, 0.0f, 0.0f, 0.0f );
			glClear( GL_COLOR_BUFFER_BIT );
			if( plugin.ProcessOpenGL( &process ) != FF_SUCCESS )
			{
				std::fprintf( stderr, "ProcessOpenGL failed\n" );
				return false;
			}
		}
		return true;
	}

	Floats Output() const
	{
		Floats pixels( static_cast< size_t >( width ) * height * 4 );
		glBindFramebuffer( GL_FRAMEBUFFER, outputFBO );
		glPixelStorei( GL_PACK_ALIGNMENT, 1 );
		glReadPixels( 0, 0, width, height, GL_RGBA, GL_FLOAT, pixels.data() );
		return pixels;
	}
};

const float* pixelAt( const Floats& image, int width, int x, int y )
{
	return &image[ ( static_cast< size_t >( y ) * width + x ) * 4 ];
}

//---------------------------------------------------------------------------
// Parameters by display name.
//---------------------------------------------------------------------------
struct NamedParameter
{
	std::string name;
	unsigned int index;
	float value;
	unsigned int type;
};

std::vector< NamedParameter > listParameters( DelaylinePlugin& plugin )
{
	std::vector< NamedParameter > list;
	for( unsigned int i = 0; i < plugin.GetNumParams(); ++i )
	{
		const char* const name = plugin.GetParamName( i );
		list.push_back( NamedParameter { name ? name : "?", i, plugin.GetFloatParameter( i ), plugin.GetParamType( i ) } );
	}
	return list;
}

/// `Name=Value`. The value is a number, or for an option the name of one of
/// its elements; anything else is refused, never read as 0 (polyhedral's
/// trap: strtof( "Radial" ) is 0, silently).
bool applySetting( DelaylinePlugin& plugin, const std::string& assignment, std::string& error )
{
	const size_t equals = assignment.find( '=' );
	if( equals == std::string::npos )
	{
		error = "expected Name=Value";
		return false;
	}
	const std::string name  = assignment.substr( 0, equals );
	const std::string value = assignment.substr( equals + 1 );
	for( const NamedParameter& parameter : listParameters( plugin ) )
		if( parameter.name == name )
		{
			if( parameter.type == FF_TYPE_TEXT )
			{
				error = name + " cannot be set from here";
				return false;
			}
			if( parameter.type == FF_TYPE_OPTION )
				for( unsigned int e = 0; e < plugin.GetNumParamElements( parameter.index ); ++e )
					if( value == plugin.GetParamElementName( parameter.index, e ) )
					{
						plugin.SetFloatParameter( parameter.index, static_cast< float >( e ) );
						return true;
					}
			char* end       = nullptr;
			const float got = std::strtof( value.c_str(), &end );
			if( value.empty() || end == value.c_str() || *end != '\0' )
			{
				error = "'" + value + "' is not a number" + ( parameter.type == FF_TYPE_OPTION ? " or an option of " + name : "" );
				return false;
			}
			plugin.SetFloatParameter( parameter.index, got );
			return true;
		}
	error = "no parameter called '" + name + "'";
	return false;
}

//===========================================================================
// The cue sheet for --pipe/--film: `frame  Name  value`, one per line, `#`
// starts a comment. The name is the longest run of words that is a
// parameter, the rest its value -- a number, or an option's element by name.
// Ranged controls ramp between cues; options, booleans and events step.
//===========================================================================
using Track = std::vector< std::pair< int, float > >;

struct Cue
{
	Track track;
	bool ramp = true;
};

bool stepsBetweenCues( unsigned int type )
{
	return type == FF_TYPE_OPTION || type == FF_TYPE_BOOLEAN || type == FF_TYPE_EVENT || type == FF_TYPE_INTEGER;
}

float valueAt( const Track& track, int frame, bool ramp )
{
	if( frame <= track.front().first )
		return track.front().second;
	if( frame >= track.back().first )
		return track.back().second;
	for( size_t i = 0; i + 1 < track.size(); ++i )
	{
		const auto& a = track[ i ];
		const auto& b = track[ i + 1 ];
		if( frame >= a.first && frame < b.first )
		{
			if( !ramp )
				return a.second;
			const float t = static_cast< float >( frame - a.first ) / static_cast< float >( b.first - a.first );
			return a.second + ( b.second - a.second ) * t;
		}
	}
	return track.back().second;
}

bool bindScript( DelaylinePlugin& plugin, std::istream& in, const std::string& path, std::map< unsigned int, Cue >& out, std::string& error )
{
	const std::vector< NamedParameter > known = listParameters( plugin );
	std::string line;
	int lineNumber = 0;
	while( std::getline( in, line ) )
	{
		++lineNumber;
		const size_t hash = line.find( '#' );
		if( hash != std::string::npos )
			line.erase( hash );
		std::istringstream words( line );
		int frame = 0;
		if( !( words >> frame ) )
			continue;
		std::vector< std::string > parts;
		std::string word;
		while( words >> word )
			parts.push_back( word );
		const NamedParameter* found = nullptr;
		size_t used                 = 0;
		for( size_t n = parts.size() > 0 ? parts.size() - 1 : 0; n >= 1 && found == nullptr; --n )
		{
			std::string name = parts[ 0 ];
			for( size_t i = 1; i < n; ++i )
				name += " " + parts[ i ];
			for( const NamedParameter& p : known )
				if( p.name == name )
				{
					found = &p;
					used  = n;
				}
		}
		if( found == nullptr )
		{
			error = path + ":" + std::to_string( lineNumber ) + ": names no parameter (try --list)";
			return false;
		}
		std::string value = parts[ used ];
		for( size_t i = used + 1; i < parts.size(); ++i )
			value += " " + parts[ i ];
		float v      = 0.0f;
		bool matched = false;
		if( found->type == FF_TYPE_OPTION )
			for( unsigned int e = 0; e < plugin.GetNumParamElements( found->index ); ++e )
				if( value == plugin.GetParamElementName( found->index, e ) )
				{
					v       = static_cast< float >( e );
					matched = true;
				}
		if( !matched )
		{
			char* end = nullptr;
			v         = std::strtof( value.c_str(), &end );
			if( value.empty() || end == value.c_str() || *end != '\0' )
			{
				error = path + ":" + std::to_string( lineNumber ) + ": '" + value + "' is not a number" +
				        ( found->type == FF_TYPE_OPTION ? " or an option of " + found->name : "" );
				return false;
			}
		}
		Cue& cue = out[ found->index ];
		cue.ramp = !stepsBetweenCues( found->type );
		cue.track.emplace_back( frame, v );
	}
	for( auto& entry : out )
		std::stable_sort( entry.second.track.begin(), entry.second.track.end(),
		                  []( const std::pair< int, float >& a, const std::pair< int, float >& b ) { return a.first < b.first; } );
	return true;
}

//===========================================================================
// --pipe and --film. Raw RGBA, top row first, on the synthetic clock. --film
// renders the moving test clip.
//===========================================================================
int runPipe( int width, int height, double fps, double bpm, int count, bool readStdin, const std::vector< std::string >& settings,
             const std::string& scriptPath )
{
	Rig rig;
	rig.fps = fps;
	rig.bpm = bpm;
	if( !rig.Init( width, height ) )
		return 1;
	for( const std::string& setting : settings )
	{
		std::string error;
		if( !applySetting( rig.plugin, setting, error ) )
		{
			std::fprintf( stderr, "--set %s: %s\n", setting.c_str(), error.c_str() );
			return 2;
		}
	}
	std::map< unsigned int, Cue > automation;
	if( !scriptPath.empty() )
	{
		std::ifstream file( scriptPath );
		std::string error;
		if( !file )
			error = "cannot open " + scriptPath;
		else
			bindScript( rig.plugin, file, scriptPath, automation, error );
		if( !error.empty() )
		{
			std::fprintf( stderr, "%s\n", error.c_str() );
			return 2;
		}
	}

	Bytes in( static_cast< size_t >( width ) * height * 4 );
	Floats picture( in.size() );
	for( int index = 0; readStdin || index < count; ++index )
	{
		if( readStdin )
		{
			size_t filled = 0;
			while( filled < in.size() )
			{
				const ssize_t got = read( STDIN_FILENO, in.data() + filled, in.size() - filled );
				if( got <= 0 )
					break;
				filled += static_cast< size_t >( got );
			}
			//A partial frame is the end of the stream, never a frame.
			if( filled < in.size() )
			{
				if( filled > 0 )
					std::fprintf( stderr, "partial frame at the end (%zu of %zu bytes): dropped\n", filled, in.size() );
				break;
			}
			for( int y = 0; y < height; ++y )
				for( int x = 0; x < width * 4; ++x )
					picture[ static_cast< size_t >( height - 1 - y ) * width * 4 + x ] = in[ static_cast< size_t >( y ) * width * 4 + x ] / 255.0f;
			rig.Upload( picture );
		}
		else
			rig.Upload( buildClip( width, height, rig.Seconds( index ) ) );

		//A track does nothing before its first key: a press cued at frame 30
		//must not be held from frame 0.
		for( const auto& cue : automation )
			if( index >= cue.second.track.front().first || cue.second.ramp )
				rig.plugin.SetFloatParameter( cue.first, valueAt( cue.second.track, index, cue.second.ramp ) );
		if( !rig.Render( 1 ) )
			return 1;

		const Floats out = rig.Output();
		Bytes bytes( in.size() );
		for( int y = 0; y < height; ++y )
			for( int x = 0; x < width * 4; ++x )
				bytes[ static_cast< size_t >( y ) * width * 4 + x ] = static_cast< unsigned char >(
					std::lround( std::clamp( out[ static_cast< size_t >( height - 1 - y ) * width * 4 + x ], 0.0f, 1.0f ) * 255.0f ) );
		size_t written = 0;
		while( written < bytes.size() )
		{
			const ssize_t put = write( STDOUT_FILENO, bytes.data() + written, bytes.size() - written );
			//The reader has gone. SIGPIPE is ignored in main(), so this is
			//EPIPE and not a silent 141: say so and stop.
			if( put <= 0 )
			{
				std::fprintf( stderr, "stdout closed at frame %d\n", index );
				return 1;
			}
			written += static_cast< size_t >( put );
		}
	}
	return 0;
}

//===========================================================================
// The checks.
//
// Each takes a Perturb. With every field at its default the check scores the
// plugin against the stated law; `--negative` sets one field at a time to a
// deliberately wrong MODEL -- a hook in the plugin, so the shipped code
// computes the wrong thing -- and requires the check to FAIL.
//===========================================================================
struct Perturb
{
	int hooks           = 0;
	bool skipPrime      = false;
	bool ignoreRes      = false;
	double forcedFps    = 0.0;
	bool medianFps      = false;
	bool clockAsSeconds = false;
	bool noCap          = false;///< no recording-rate cap: a layer every host frame
};
using CheckFn = int ( * )( const Perturb& );

void applyPerturb( Rig& rig, const Perturb& perturb )
{
	rig.plugin.SetHooksForTest( perturb.hooks );
	rig.plugin.SetSkipPrimeForTest( perturb.skipPrime );
	rig.plugin.SetIgnoreResForTest( perturb.ignoreRes );
	if( perturb.forcedFps > 0.0 )
		rig.plugin.SetForcedFpsForTest( perturb.forcedFps );
	rig.plugin.SetMedianFpsForTest( perturb.medianFps );
	rig.plugin.SetUncappedForTest( perturb.noCap );
}

struct Raster
{
	int w, h;
};
/// The raster this was developed at, and CI's.
std::vector< Raster > kRasters = { { 1280, 720 }, { 320, 180 } };

const char* const kMapNames[] = { "Horizontal", "Vertical", "Diagonal", "Radial", "Angular", "Luma", "Noise", "Bands" };
const char* const kResNames[] = { "Full", "Half", "Quarter" };

/// Depth and History, in seconds, through the controls' own mappings (the
/// float the host would store).
void setTimes( Rig& rig, double depthSeconds, double historySeconds )
{
	rig.Option( PT_SYNC, Sync::Free );
	rig.Set( PT_DEPTH, ParamFromDepthUnits( depthSeconds, Sync::Free ) );
	rig.Set( PT_HISTORY, ParamFromHistory( historySeconds ) );
}

//---------------------------------------------------------------------------
// The maps' closed forms, in double, for pixel (x, y) of a w x h frame.
//---------------------------------------------------------------------------
struct MapSetup
{
	double angle = 0.25 * kPi;
	double cx = 0.5, cy = 0.5;
	double repeats = 4.0;
	double bandPhase = 0.0;
	float cellsPerPixel = 0.0f;///< Noise: as the plugin hands it to the GPU
};

/// PCG's output mix (O'Neill), on 32-bit words: what the shader's must equal.
uint32_t pcgHash( uint32_t v )
{
	const uint32_t state = v * 747796405u + 2891336453u;
	const uint32_t word  = ( ( state >> ( ( state >> 28u ) + 4u ) ) ^ state ) * 277803737u;
	return ( word >> 22u ) ^ word;
}

/// Value noise from the spec, in double: the lattice is 256 cells square, a
/// cell's value is the top 24 bits of PCG of x | y << 8 over 2^24 - 1, and the
/// four round a point are blended by the quintic fade 6t^5 - 15t^4 + 10t^3.
/// The point is formed in float, as the shader forms it (q + 512).
double referenceNoise( double px, double py, float cellsPerPixel )
{
	const float qx = static_cast< float >( px ) * cellsPerPixel + 512.0f;
	const float qy = static_cast< float >( py ) * cellsPerPixel + 512.0f;
	const double bx = std::floor( qx ), by = std::floor( qy );
	const double tx = qx - bx, ty = qy - by;
	auto fade = []( double t ) { return t * t * t * ( t * ( t * 6.0 - 15.0 ) + 10.0 ); };
	auto cell = []( int x, int y ) {
		const uint32_t cx = static_cast< uint32_t >( x % 256 ), cy = static_cast< uint32_t >( y % 256 );
		return static_cast< double >( pcgHash( cx | ( cy << 8u ) ) >> 8u ) / 16777215.0;
	};
	const int ix = static_cast< int >( bx ), iy = static_cast< int >( by );
	const double a = cell( ix, iy ), b = cell( ix + 1, iy ), c = cell( ix, iy + 1 ), d = cell( ix + 1, iy + 1 );
	const double fx = fade( tx ), fy = fade( ty );
	const double bottom = a + ( b - a ) * fx, top = c + ( d - c ) * fx;
	return bottom + ( top - bottom ) * fy;
}

bool referenceMap( MapKind map, const MapSetup& m, int w, int h, int x, int y, double& d )
{
	const double px = x + 0.5, py = y + 0.5;
	const double ax = std::cos( m.angle ), ay = std::sin( m.angle );
	auto along      = [ & ]() {
        double lo = 1e300, hi = -1e300;
        for( double cx : { 0.5, w - 0.5 } )
            for( double cy : { 0.5, h - 0.5 } )
            {
                lo = std::min( lo, cx * ax + cy * ay );
                hi = std::max( hi, cx * ax + cy * ay );
            }
        return ( px * ax + py * ay - lo ) / ( hi - lo );
	};
	switch( map )
	{
	case MapKind::Horizontal: d = static_cast< double >( x ) / ( w - 1 ); return true;
	case MapKind::Vertical: d = static_cast< double >( h - 1 - y ) / ( h - 1 ); return true;
	case MapKind::Diagonal: d = along(); return true;
	case MapKind::Radial:
	{
		const double cx = m.cx * w, cy = m.cy * h;
		double farthest = 0.0;
		for( double qx : { 0.5, w - 0.5 } )
			for( double qy : { 0.5, h - 0.5 } )
				farthest = std::max( farthest, std::hypot( qx - cx, qy - cy ) );
		d = std::hypot( px - cx, py - cy ) / farthest;
		return true;
	}
	case MapKind::Angular:
	{
		//Clockwise from twelve o'clock: from +y towards +x.
		double a = std::atan2( px - m.cx * w, py - m.cy * h );
		if( a < 0.0 )
			a += 2.0 * kPi;
		d = a / ( 2.0 * kPi );
		return true;
	}
	case MapKind::Noise:
		if( m.cellsPerPixel <= 0.0f )
			return false;
		d = referenceNoise( px, py, m.cellsPerPixel );
		return true;
	case MapKind::Bands:
	{
		const double s = m.repeats * along() - m.bandPhase;
		d              = s - std::floor( s );
		return true;
	}
	default: return false;
	}
}

/// How far the shader's float map may be from the double closed form: 16
/// roundings of the largest coordinate (w + h pixels) over the smallest span
/// a map is spread across (the frame's shorter side), plus the Angular hand's
/// polynomial (2e-8 rad) and a float's rounding of d itself.
double mapBound( MapKind map, int w, int h, double repeats )
{
	const double base = 16.0 * std::ldexp( 1.0, -24 ) * ( w + h ) / std::min( w, h ) + std::ldexp( 1.0, -23 );
	//Noise: the point is formed in float near 512, where an ulp is 2^-14 and
	//a contracted multiply-add can land one away; the fade's slope is at most
	//15/8 a cell; the blend itself is a few ulps of 1.
	if( map == MapKind::Noise )
		return 1.875 * std::ldexp( 1.0, -14 ) + std::ldexp( 1.0, -20 );
	return map == MapKind::Bands ? base * repeats + 256.0 * std::ldexp( 1.0, -24 ) : base;
}

/// Whether a map value is a seam where a float and a double can land on
/// different sides (Bands' and Angular's wrap from 1 to 0).
bool nearSeam( MapKind map, double d, double bound )
{
	return ( map == MapKind::Bands || map == MapKind::Angular ) && ( d < bound || d > 1.0 - bound );
}

//---------------------------------------------------------------------------
// Two instances in lockstep, fed the same frames: `seen` renders the
// picture, `mapped` (kHookShowMap) renders its delay map.
//---------------------------------------------------------------------------
struct Lockstep
{
	Rig seen, mapped;
	Floats card;

	bool Init( int w, int h, const Perturb& perturb )
	{
		card.assign( static_cast< size_t >( w ) * h * 4, 0.0f );
		if( !seen.Init( w, h, &card ) || !mapped.Init( w, h, &card ) )
			return false;
		applyPerturb( seen, perturb );
		applyPerturb( mapped, perturb );
		mapped.plugin.SetHooksForTest( perturb.hooks | shaders::kHookShowMap );
		return true;
	}
	void Rate( double fps, double jitter )
	{
		seen.fps = mapped.fps = fps;
		seen.jitter = mapped.jitter = jitter;
	}
		void Set( unsigned int id, float value )
	{
		seen.Set( id, value );
		mapped.Set( id, value );
	}
	template< typename E >
	void Option( unsigned int id, E value )
	{
		seen.Option( id, value );
		mapped.Option( id, value );
	}
	bool Render( int frames, const std::function< void( int, Floats& ) >& paint )
	{
		for( int i = 0; i < frames; ++i )
		{
			paint( seen.frame, card );
			seen.Upload( card );
			mapped.Upload( card );
			if( !seen.Render( 1 ) || !mapped.Render( 1 ) )
				return false;
		}
		return true;
	}
};

/// Invert and Quantise, as the model states them, from d before both.
double finishMap( double d, bool invert, int steps, bool& seam )
{
	d    = std::clamp( d, 0.0, 1.0 );
	seam = false;
	if( invert )
		d = 1.0 - d;
	if( steps >= 2 )
	{
		const double s = d * steps;
		seam           = std::fabs( s - std::round( s ) ) < 1e-5 && std::round( s ) > 0.0 && std::round( s ) < steps;
		d              = std::min( std::floor( s ), static_cast< double >( steps - 1 ) ) / ( steps - 1 );
	}
	return d;
}

//===========================================================================
// --map: every pixel shows exactly the frame its delay says.
//===========================================================================
struct MapCase
{
	MapKind map;
	HistoryRes res;
	bool blend;
	bool invert = false;
	int steps   = 0;
	Sync sync   = Sync::Free;
	double bpm  = 120.0;
	MapSetup setup;
};

std::string caseName( const MapCase& c )
{
	std::string s = fmt( "%-10s %-7s Blend %-3s", kMapNames[ static_cast< int >( c.map ) ], kResNames[ static_cast< int >( c.res ) ],
	                     c.blend ? "on" : "off" );
	if( c.invert )
		s += ", Invert";
	if( c.steps )
		s += fmt( ", Quantise %d", c.steps );
	if( c.sync != Sync::Free )
		s += fmt( ", Depth in %s at %.0f BPM", c.sync == Sync::Beat ? "beats" : "bars", c.bpm );
	return s;
}

void setupMap( Lockstep& rigs, const MapCase& c )
{
	rigs.Option( PT_MAP, c.map );
	rigs.Option( PT_HISTORY_RES, c.res );
	rigs.Set( PT_BLEND, c.blend ? 1.0f : 0.0f );
	rigs.Set( PT_INVERT, c.invert ? 1.0f : 0.0f );
	rigs.Set( PT_QUANTISE, ParamFromQuantise( c.steps ) );
	rigs.Set( PT_ANGLE, static_cast< float >( c.setup.angle / ( 2.0 * kPi ) ) );
	rigs.Set( PT_CENTRE_X, static_cast< float >( c.setup.cx ) );
	rigs.Set( PT_CENTRE_Y, static_cast< float >( c.setup.cy ) );
	rigs.Set( PT_MAP_SCALE, ParamFromMapScale( c.setup.repeats ) );
	rigs.Set( PT_DRIFT, 0.5f );//no drift: the map holds still
	rigs.Set( PT_MAP_SMOOTH, 0.0f );
	rigs.seen.bpm = rigs.mapped.bpm = c.bpm;
}

/// The delay pass's lookup, restated: the shader searches the ages the
/// plugin handed it (seconds from the newest layer back to each, as floats)
/// for the two layers either side of tau, and the fraction of the way
/// between them by their times. `tolerance` is how far that fraction can be
/// from the shader's: tau is a float product (half an ulp each way, taken as
/// 64 to cover a GPU's contractions) over the gap between the two layers.
struct Located
{
	int back = 0, next = 0;
	double f = 0.0, tolerance = 0.0;
};
Located locate( const std::vector< float >& ages, float tau )
{
	Located at;
	const int last = static_cast< int >( ages.size() ) - 1;
	if( tau >= ages[ static_cast< size_t >( last ) ] )
	{
		at.back = at.next = last;
		return at;
	}
	int lo = 0, hi = last;
	while( hi - lo > 1 )
	{
		const int mid = ( lo + hi ) / 2;
		if( ages[ static_cast< size_t >( mid ) ] <= tau )
			lo = mid;
		else
			hi = mid;
	}
	const double a0 = ages[ static_cast< size_t >( lo ) ], a1 = ages[ static_cast< size_t >( hi ) ];
	at.back         = lo;
	at.next         = hi;
	at.f            = ( tau - a0 ) / ( a1 - a0 );
	const double ulp = std::ldexp( 1.0, std::ilogb( std::max( static_cast< double >( tau ), 1e-30 ) ) - 23 );
	at.tolerance     = ( 64.0 * ulp + 4.0 * std::ldexp( 1.0, std::ilogb( std::max( a1, 1e-30 ) ) - 23 ) ) / ( a1 - a0 ) + 1e-6;
	return at;
}

/// What the plugin handed the shader for the frame just rendered, and which
/// of the rig's frames each layer holds.
struct Lookup
{
	std::vector< float > ages;
	std::vector< int > frames;
	float delaySeconds = 0.0f;
	int now            = 0;
	std::function< double( int ) > seconds;
	static Lookup Of( const Rig& rig )
	{
		Lookup l;
		l.ages         = rig.plugin.AgesForTest();
		l.frames       = rig.LayerFrames();
		l.delaySeconds = static_cast< float >( rig.plugin.LastDelaySeconds() );
		l.now          = rig.Last();
		l.seconds      = [ &rig ]( int f ) { return rig.Seconds( f ); };
		return l;
	}
	/// How far each layer's recorded age is from the host's own timestamps,
	/// at worst, over the layers written since `since` (earlier ones are the
	/// prime's, which are given times a recording step apart).
	double AgeError( int since ) const
	{
		double worst = 0.0;
		for( size_t k = 0; k < ages.size(); ++k )
			if( frames[ k ] > since )
				worst = std::max( worst, std::fabs( ages[ k ] - ( seconds( now ) - seconds( frames[ k ] ) ) ) );
		return worst;
	}
};

/// The delay, measured. `truth` says what frame f's card holds at a pixel;
/// the output must be the frame of the nearest layer by time, or the two
/// layers either side blended by time. And the moment shown is judged by the
/// host's own timestamps: with Blend off, the frame shown must be within one
/// recording interval (1 / kRecordRate) of t_now - tau.
struct DelayScore
{
	long checked = 0, wrong = 0, seam = 0;
	double worstBlend = 0.0, worstTime = 0.0;
	std::string first;
};

DelayScore scoreDelay( const Floats& out, const Floats& map, int w, int h, const Lookup& l, const MapCase& c,
                       const std::function< void( int f, int x, int y, double* v ) >& truth, int channels )
{
	DelayScore s;
	for( int y = 0; y < h; ++y )
		for( int x = 0; x < w; ++x )
		{
			bool seam      = false;
			const double d = finishMap( pixelAt( map, w, x, y )[ 0 ], c.invert, c.steps, seam );
			if( seam )
			{
				++s.seam;
				continue;
			}
			const float tau  = static_cast< float >( d ) * l.delaySeconds;
			const Located at = locate( l.ages, tau );
			const float* o   = pixelAt( out, w, x, y );
			if( !c.blend )
			{
				//A nearest layer within the tolerance of a half is a coin the two
				//can toss differently, and is counted, not guessed.
				if( at.next != at.back && std::fabs( at.f - 0.5 ) < at.tolerance )
				{
					++s.seam;
					continue;
				}
				const int n = at.f >= 0.5 ? at.next : at.back;
				const int frame = l.frames[ static_cast< size_t >( n ) ];
				double want[ 4 ];
				truth( frame, x, y, want );
				bool ok = true;
				for( int ch = 4 - channels; ch < 4; ++ch )
					ok = ok && std::fabs( o[ ch ] - want[ ch ] ) <= kFrameRounding;
				//The prime's layers stand for moments before the first frame; past
				//them the oldest layer is shown, and neither is a host moment.
				if( frame > 0 && tau < l.ages.back() )
					s.worstTime = std::max( s.worstTime, std::fabs( l.seconds( frame ) - ( l.seconds( l.now ) - tau ) ) );
				++s.checked;
				if( !ok && s.wrong++ == 0 )
					s.first = fmt( " -- the first at (%d, %d), d %.6f, wants frame %d (%d layers back)", x, y, d, frame, n );
			}
			else
			{
				double a[ 4 ], b[ 4 ];
				truth( l.frames[ static_cast< size_t >( at.back ) ], x, y, a );
				truth( l.frames[ static_cast< size_t >( at.next ) ], x, y, b );
				bool ok = true;
				for( int ch = 4 - channels; ch < 4; ++ch )
				{
					const double gap    = std::fabs( b[ ch ] - a[ ch ] );
					const double bound  = at.tolerance * gap + kFrameRounding;
					const double expect = a[ ch ] + ( b[ ch ] - a[ ch ] ) * at.f;
					const double err    = std::fabs( o[ ch ] - expect );
					s.worstBlend        = std::max( s.worstBlend, err / bound );
					ok                  = ok && err <= bound;
				}
				++s.checked;
				if( !ok && s.wrong++ == 0 )
					s.first = fmt( " -- the first at (%d, %d), d %.6f, wants layers %d and %d at %.4f", x, y, d, at.back, at.next, at.f );
			}
		}
	return s;
}

int runMap( const Perturb& perturb )
{
	std::printf( "\n=== map: every map in [0, 1] and against its closed form; every pixel shows the layer recorded nearest to t - d x Depth "
	             "with Blend off (and so within a recording interval of it, by the host's timestamps), and the two either side blended by "
	             "their times with it on; at 60 fps, and at 118 and 144 with 2 ms of jitter\n" );
	int worstGap      = 0;
	const bool spaced = codesDistinct( 255, worstGap );
	Check( spaced, fmt( "the frame codes: any two frames up to 255 apart differ by at least %d codes in some channel (the detail key "
	                    "needs 5)",
	                    worstGap ) );

	std::vector< MapCase > cases;
	const MapKind analytic[] = { MapKind::Horizontal, MapKind::Vertical, MapKind::Diagonal, MapKind::Radial, MapKind::Angular, MapKind::Noise,
		                         MapKind::Bands };
	for( MapKind map : analytic )
		for( HistoryRes res : { HistoryRes::Full, HistoryRes::Half, HistoryRes::Quarter } )
			cases.push_back( { map, res, false } );
	for( MapKind map : analytic )
		cases.push_back( { map, HistoryRes::Full, true } );
	{
		MapCase c = { MapKind::Diagonal, HistoryRes::Full, false };
		c.setup.angle = 2.2;
		c.invert      = true;
		cases.push_back( c );
		MapCase r = { MapKind::Radial, HistoryRes::Half, false };
		r.setup.cx = 0.2;
		r.setup.cy = 0.85;
		r.steps    = 6;
		cases.push_back( r );
		MapCase a = { MapKind::Angular, HistoryRes::Full, true };
		a.setup.cx = 0.7;
		a.setup.cy = 0.3;
		cases.push_back( a );
		MapCase b = { MapKind::Bands, HistoryRes::Full, false };
		b.setup.angle   = 4.0;
		b.setup.repeats = 7.0;
		cases.push_back( b );
		MapCase beat = { MapKind::Vertical, HistoryRes::Full, false };
		beat.sync = Sync::Beat;
		beat.bpm  = 100.0;
		cases.push_back( beat );
		MapCase bar = { MapKind::Horizontal, HistoryRes::Full, true };
		bar.sync = Sync::Bar;
		bar.bpm  = 150.0;
		cases.push_back( bar );
	}

	//At 118 and 144 fps, a host faster than the ring records, with 2 ms of
	//jitter on every timestamp: every analytic map at Full and Half with Blend
	//off, and at Full with it on.
	std::vector< MapCase > fast;
	for( MapKind map : analytic )
	{
		fast.push_back( { map, HistoryRes::Full, false } );
		fast.push_back( { map, HistoryRes::Half, false } );
		fast.push_back( { map, HistoryRes::Full, true } );
	}

	for( const Raster& raster : kRasters )
	{
		const int w = raster.w, h = raster.h;
		for( double fps : { 60.0, 118.0, 144.0 } )
			for( const MapCase& c : fps == 60.0 ? cases : fast )
			{
				Lockstep rigs;
				if( !rigs.Init( w, h, perturb ) )
					return 1;
				rigs.Rate( fps, fps == 60.0 ? 0.0 : 0.002 );
				setupMap( rigs, c );
				//Half a second of depth in 0.6 s of history; synced, a beat (or half
				//a bar) at its tempo.
				rigs.Option( PT_SYNC, c.sync );
				const double units = c.sync == Sync::Beat ? 0.75 : c.sync == Sync::Bar ? 0.25 : 0.5;
				rigs.Set( PT_DEPTH, ParamFromDepthUnits( units, c.sync ) );
				rigs.Set( PT_HISTORY, ParamFromHistory( 0.6 ) );
				const auto paint = []( int f, Floats& card ) { fillCode( card, frameCode( f ) ); };
				//Enough frames that every delay is a recorded moment, not the prime.
				if( !rigs.Render( static_cast< int >( std::ceil( 0.6 * fps ) ) + 8, paint ) )
					return 1;
				const Floats out = rigs.seen.Output(), map = rigs.mapped.Output();
				const Lookup lookup = Lookup::Of( rigs.seen );

				//The map: in [0, 1] by construction, and its closed form.
				MapSetup setup      = c.setup;
				setup.cellsPerPixel = static_cast< float >( MapScaleFromParam( ParamFromMapScale( c.setup.repeats ) ) / h );
				double lowest = 1e9, highest = -1e9, worst = 0.0;
				long seams    = 0;
				const double bound = mapBound( c.map, w, h, c.setup.repeats );
				for( int y = 0; y < h; ++y )
					for( int x = 0; x < w; ++x )
					{
						const double d = pixelAt( map, w, x, y )[ 0 ];
						lowest         = std::min( lowest, d );
						highest        = std::max( highest, d );
						double ref     = 0.0;
						if( referenceMap( c.map, setup, w, h, x, y, ref ) )
						{
							if( nearSeam( c.map, ref, bound ) )
							{
								++seams;
								continue;
							}
							worst = std::max( worst, std::fabs( d - ref ) / bound );
						}
					}
				const double slack = std::ldexp( 1.0, -22 );
				const bool mapOk   = lowest >= -slack && highest <= 1.0 + slack && worst <= 1.0;
				const DelayScore s = scoreDelay( out, map, w, h, lookup, c,
				                                 []( int f, int, int, double* v ) {
					                                 const Code code = frameCode( f );
					                                 for( int ch = 0; ch < 4; ++ch )
						                                 v[ ch ] = code.c[ ch ];
				                                 },
				                                 4 );
				//Depth in seconds as set, held to History; each layer's age the
				//host's own interval to the microsecond a frame; the moment shown
				//within a recording interval of the one asked for.
				const double depth = std::min( DepthSecondsFromParam( rigs.seen.plugin.GetFloatParameter( PT_DEPTH ), c.sync, c.bpm ),
				                               HistoryFromParam( rigs.seen.plugin.GetFloatParameter( PT_HISTORY ) ) );
				const bool depthOk  = std::fabs( rigs.seen.plugin.LastDelaySeconds() - depth ) < 1e-12;
				const double ageErr = lookup.AgeError( 0 );
				const bool ageOk    = ageErr <= 1e-6 * rigs.seen.frame + 1e-6;
				const bool timeOk   = c.blend || s.worstTime <= 1.0 / kRecordRate;
				std::string mapText = fmt( ", worst %.2f of its bound", worst );
				if( seams )
					mapText += fmt( " (%ld on the wrap)", seams );
				std::string delayText = c.blend ? fmt( "blend worst %.2f of its bound", s.worstBlend )
				                                : fmt( "exact; shown at most %.2f ms from t - tau", 1000.0 * s.worstTime );
				Check( mapOk && s.wrong == 0 && s.checked > w * h / 2 && depthOk && ageOk && timeOk,
				       fmt( "%dx%d %3.0f fps%s %s: d in [%.6f, %.6f]%s; %.3f s deep (%s), ages within %.1f us of the host's; %ld of %ld pixels "
				            "wrong (%s, %ld on a rounding seam)%s",
				            w, h, fps, fps == 60.0 ? "" : " +/-2 ms", caseName( c ).c_str(), lowest, highest, mapText.c_str(), depth,
				            depthOk ? "as set" : "NOT as set", 1e6 * ageErr, s.wrong, s.checked, delayText.c_str(), s.seam, s.first.c_str() ) );
			}

		//-------------------------------------------------------------------
		// Luma: the clip's own brightness. The colour is a still picture whose
		// luma varies across the frame, and the frame code is in alpha alone, so
		// the map is the picture's and the moment is in alpha.
		//-------------------------------------------------------------------
		for( double smooth : { 0.0, 0.02 } )
		{
			Lockstep rigs;
			if( !rigs.Init( w, h, perturb ) )
				return 1;
			MapCase c = { MapKind::Luma, HistoryRes::Full, false };
			setupMap( rigs, c );
			rigs.Set( PT_MAP_SMOOTH, ParamFromMapSmooth( smooth ) );
			setTimes( rigs.seen, 0.5, 0.6 );
			setTimes( rigs.mapped, 0.5, 0.6 );
			const Floats still = buildClip( w, h, 0.7 );
			const auto paint   = [ & ]( int f, Floats& card ) {
                card              = still;
                const float alpha = frameCode( f ).c[ 3 ];
                for( size_t i = 3; i < card.size(); i += 4 )
                    card[ i ] = alpha;
			};
			if( !rigs.Render( 40, paint ) )
				return 1;
			const Floats out = rigs.seen.Output(), map = rigs.mapped.Output();
			double lowest = 1e9, highest = -1e9, worst = 0.0;
			//Rec. 709 of the 8-bit codes, in double; the shader's is three float
			//products and two sums of values in [0, 1]: 4 ulps of 1.
			const double bound = 4.0 * std::ldexp( 1.0, -24 );
			for( int y = 0; y < h; ++y )
				for( int x = 0; x < w; ++x )
				{
					const double d = pixelAt( map, w, x, y )[ 0 ];
					lowest         = std::min( lowest, d );
					highest        = std::max( highest, d );
					const float* p = pixelAt( still, w, x, y );
					worst          = std::max( worst, std::fabs( d - ( 0.2126 * p[ 0 ] + 0.7152 * p[ 1 ] + 0.0722 * p[ 2 ] ) ) / bound );
				}
			const DelayScore s = scoreDelay( out, map, w, h, Lookup::Of( rigs.seen ), c,
			                                 [ & ]( int f, int x, int y, double* v ) {
				                                 const float* p = pixelAt( still, w, x, y );
				                                 v[ 0 ]         = p[ 0 ];
				                                 v[ 1 ]         = p[ 1 ];
				                                 v[ 2 ]         = p[ 2 ];
				                                 v[ 3 ]         = frameCode( f ).c[ 3 ];
			                                 },
			                                 4 );
			const double slack = std::ldexp( 1.0, -22 );
			const bool mapOk   = lowest >= -slack && highest <= 1.0 + slack && ( smooth > 0.0 || worst <= 1.0 );
			Check( mapOk && s.wrong == 0 && s.checked > w * h / 2,
			       fmt( "%dx%d Luma, Map Smooth %.2f: d in [%.4f, %.4f]%s; %ld of %ld pixels wrong (%ld on a rounding seam)%s", w, h, smooth,
			            lowest, highest, smooth > 0.0 ? ", blurred: range only" : fmt( ", Rec. 709 worst %.2f of its bound", worst ).c_str(),
			            s.wrong, s.checked, s.seam, s.first.c_str() ) );
		}

		//-------------------------------------------------------------------
		// Drift: Noise slides along Angle at Drift cells a second, and Bands at
		// Drift repeats a second. Read the map a frame apart: Noise at a whole
		// pixel a frame is the same picture moved one pixel; Bands' phase is
		// Drift x t.
		//-------------------------------------------------------------------
		{
			Lockstep rigs;
			if( !rigs.Init( w, h, perturb ) )
				return 1;
			MapCase c     = { MapKind::Noise, HistoryRes::Full, false };
			c.setup.angle = 0.0;
			setupMap( rigs, c );
			const double cells = 4.0;
			//One pixel a frame: Drift cells/s = fps x cells per pixel.
			const double rate = 60.0 * MapScaleFromParam( ParamFromMapScale( cells ) ) / h;
			rigs.Set( PT_DRIFT, ParamFromDrift( rate ) );
			const auto paint = []( int f, Floats& card ) { fillCode( card, frameCode( f ) ); };
			if( !rigs.Render( 30, paint ) )
				return 1;
			const Floats before = rigs.mapped.Output();
			if( !rigs.Render( 1, paint ) )
				return 1;
			const Floats after = rigs.mapped.Output();
			//The offset reaches the GPU as a float below 256 cells (ulp 2^-16), and
			//the quintic's slope is at most 15/8 a cell: the map moves by at most
			//4 x 15/8 x 2^-16 between two pictures that should be equal, plus the
			//drift's own rounding of the rate through the control's float.
			const double bound = 4.0 * 1.875 * std::ldexp( 1.0, -16 ) + 1e-6;
			double worst = 0.0, moved = 0.0;
			for( int y = 0; y < h; ++y )
				for( int x = 1; x < w; ++x )
				{
					worst = std::max( worst, static_cast< double >( std::fabs( pixelAt( after, w, x, y )[ 0 ] - pixelAt( before, w, x - 1, y )[ 0 ] ) ) );
					moved = std::max( moved, static_cast< double >( std::fabs( pixelAt( after, w, x, y )[ 0 ] - pixelAt( before, w, x, y )[ 0 ] ) ) );
				}
			Check( worst <= bound && moved > 20.0 * bound,
			       fmt( "%dx%d Noise drifting at %.4f cells/s along 0 deg (one pixel a frame): the next frame's map is this one moved one pixel "
			            "right, worst %.2e (bound %.2e; unmoved it differs by %.2e)",
			            w, h, rate, worst, bound, moved ) );
		}
		{
			Lockstep rigs;
			if( !rigs.Init( w, h, perturb ) )
				return 1;
			MapCase c       = { MapKind::Bands, HistoryRes::Full, false };
			c.setup.angle   = 1.1;
			c.setup.repeats = 3.0;
			setupMap( rigs, c );
			const double rate = DriftFromParam( ParamFromDrift( 0.7 ) );
			rigs.Set( PT_DRIFT, ParamFromDrift( 0.7 ) );
			const auto paint = []( int f, Floats& card ) { fillCode( card, frameCode( f ) ); };
			if( !rigs.Render( 47, paint ) )
				return 1;
			const Floats map = rigs.mapped.Output();
			//The phase after 46 frame intervals (the first frame has no interval).
			c.setup.bandPhase = std::fmod( rate * 46.0 / 60.0, 1.0 );
			const double bound = mapBound( MapKind::Bands, w, h, c.setup.repeats );
			double worst       = 0.0;
			long seams         = 0;
			for( int y = 0; y < h; ++y )
				for( int x = 0; x < w; ++x )
				{
					double ref = 0.0;
					referenceMap( MapKind::Bands, c.setup, w, h, x, y, ref );
					if( nearSeam( MapKind::Bands, ref, bound ) )
					{
						++seams;
						continue;
					}
					worst = std::max( worst, std::fabs( pixelAt( map, w, x, y )[ 0 ] - ref ) / bound );
				}
			Check( worst <= 1.0, fmt( "%dx%d Bands drifting at %.3f repeats/s: after 46 frames the sawtooth has moved %.4f of a repeat, worst "
			                          "%.2f of its bound (%ld on the wrap)",
			                          w, h, rate, c.setup.bandPhase, worst, seams ) );
		}
	}
	return Verdict();
}

//===========================================================================
// --static: a still picture comes through bit for bit.
//===========================================================================
int runStatic( const Perturb& perturb )
{
	//Bit for bit on a GPU. Apple's software renderer turns an 8-bit texel
	//into a float a few ulps from code / 255 (kFrameRounding's note).
	const double staticBound = g_software ? kFrameRounding : 0.0;
	std::printf( "\n=== static: a picture that does not move comes through bit for bit, at every map, depth, History Res and Blend\n" );
	for( const Raster& raster : kRasters )
	{
		const int w = raster.w, h = raster.h;
		//The test clip with alpha, held: the room half transparent, the figure opaque.
		const Floats still = buildClip( w, h, 1.3, true );
		for( HistoryRes res : { HistoryRes::Full, HistoryRes::Half, HistoryRes::Quarter } )
		{
			Rig rig;
			if( !rig.Init( w, h, &still ) )
				return 1;
			applyPerturb( rig, perturb );
			rig.Option( PT_HISTORY_RES, res );
			setTimes( rig, 0.4, 0.5 );
			long wrong = 0, total = 0;
			double worst = 0.0;
			int configurations = 0;
			std::string first;
			for( int map = 0; map < static_cast< int >( MapKind::Count ); ++map )
				for( int blend = 0; blend < 2; ++blend )
					for( double depth : { 0.13, 0.4 } )
					{
						rig.Option( PT_MAP, static_cast< MapKind >( map ) );
						rig.Set( PT_BLEND, static_cast< float >( blend ) );
						rig.Set( PT_DEPTH, ParamFromDepthUnits( depth, Sync::Free ) );
						rig.Set( PT_QUANTISE, ParamFromQuantise( map == 3 ? 5 : 0 ) );
						rig.Set( PT_INVERT, map == 2 ? 1.0f : 0.0f );
						if( !rig.Render( 3 ) )
							return 1;
						const Floats out = rig.Output();
						++configurations;
						for( size_t i = 0; i < out.size(); ++i )
						{
							++total;
							worst = std::max( worst, static_cast< double >( std::fabs( out[ i ] - still[ i ] ) ) );
							if( std::fabs( out[ i ] - still[ i ] ) > staticBound && wrong++ == 0 )
							{
								const size_t p = i / 4;
								first = fmt( " -- the first: %s, Blend %d, Depth %.2f s, pixel (%zu, %zu) channel %zu, %.7f for %.7f", kMapNames[ map ],
								             blend, depth, p % w, p / w, i % 4, out[ i ], still[ i ] );
							}
						}
					}
			Check( wrong == 0, fmt( "%dx%d %-7s: %d configurations (8 maps, Blend on and off, two depths, Invert, Quantise), %ld of %ld "
			                        "values differ by more than %.1e (worst %.2e)%s",
			                        w, h, kResNames[ static_cast< int >( res ) ], configurations, wrong, total, staticBound, worst, first.c_str() ) );
		}
	}
	return Verdict();
}

//===========================================================================
// --shear: a moving thing leans and stretches by the closed form.
//===========================================================================
/// Least-squares slope of values against positions 0..n-1, and how far a
/// residual of at most `e` per point can move it: e x sum|x - mean| / sum( x - mean )^2.
double slopeOf( const std::vector< double >& v, double e, double& bound )
{
	const double n = static_cast< double >( v.size() );
	const double mean = ( n - 1.0 ) / 2.0;
	double sxy = 0.0, sxx = 0.0, sabs = 0.0, my = 0.0;
	for( double y : v )
		my += y;
	my /= n;
	for( size_t i = 0; i < v.size(); ++i )
	{
		const double dx = static_cast< double >( i ) - mean;
		sxy += dx * ( v[ i ] - my );
		sxx += dx * dx;
		sabs += std::fabs( dx );
	}
	bound = e * sabs / sxx;
	return sxy / sxx;
}

int runShear( const Perturb& perturb )
{
	std::printf( "\n=== shear: under the Horizontal map (delay g = Depth / (W - 1) seconds a pixel), a thing moving at v pixels a second "
	             "along the map is drawn 1 / (1 + v g) its size, and one moving across it leans v g rows a column -- at 60 fps, and at 118 "
	             "and 144 with 2 ms of jitter\n" );
	for( const Raster& raster : kRasters )
		for( double fps : { 60.0, 118.0, 144.0 } )
		{
			const int w = raster.w, h = raster.h;
			const double depth = 1.0;//a second, in a second of history
			const double g     = depth / ( w - 1 );
			for( int lean = 0; lean < 2; ++lean )
				for( double vg : { 0.5, -0.5 } )
					for( int blend = 1; blend >= 0; --blend )
					{
						const double v = vg / g;//pixels (or rows) a second
						Rig rig;
						rig.fps    = fps;
						rig.jitter = fps == 60.0 ? 0.0 : 0.002;
						Floats card( static_cast< size_t >( w ) * h * 4, 1.0f );
						if( !rig.Init( w, h, &card ) )
							return 1;
						applyPerturb( rig, perturb );
						rig.Option( PT_MAP, MapKind::Horizontal );
						rig.Option( PT_HISTORY_RES, HistoryRes::Full );
						rig.Set( PT_BLEND, static_cast< float >( blend ) );
						setTimes( rig, depth, depth );
						const int total = static_cast< int >( std::ceil( 1.05 * fps ) ) + 5, last = total - 1;
						//A ramp along the motion: value = alpha ( position - v ( t_f - t_last ) ) + beta,
						//kept inside [0.02, 0.98] over every frame the ring holds.
						const double extent = lean ? h : w;
						const double travel = std::fabs( v ) * ( rig.Seconds( last ) - rig.Seconds( 0 ) );
						const double lo = v > 0 ? 0.0 : -travel, hi = extent + ( v > 0 ? travel : 0.0 );
						const double alpha = 0.96 / ( hi - lo ), beta = 0.02 - alpha * lo;
						rig.beforeFrame = [ & ]( int f ) {
							const double t = rig.Seconds( f ) - rig.Seconds( last );
							for( int y = 0; y < h; ++y )
								for( int x = 0; x < w; ++x )
								{
									const double at = ( lean ? y : x ) + 0.5;
									const float val = eightBit( alpha * ( at - v * t ) + beta );
									float* o        = &card[ ( static_cast< size_t >( y ) * w + x ) * 4 ];
									o[ 0 ] = o[ 1 ] = o[ 2 ] = val;
									o[ 3 ]                   = 1.0f;
								}
							rig.Upload( card );
						};
						if( !rig.Render( total ) )
							return 1;
						const Floats out = rig.Output();
						//The widest gap between two recorded layers the delays reach.
						const std::vector< float >& ages = rig.plugin.AgesForTest();
						double spacing                   = 0.0;
						for( size_t k = 1; k < ages.size() && ages[ k - 1 ] <= depth; ++k )
							spacing = std::max( spacing, static_cast< double >( ages[ k ] - ages[ k - 1 ] ) );
						//The residual a pixel can carry: half a code for the clip's 8 bits
						//(the ring keeps them exactly, and a blend by time of two of them
						//stays within half a code of the ramp), plus the ages' rounding to
						//the microsecond a frame; with Blend off, the nearest layer is up to
						//half the widest gap from the delay, alpha |v| spacing / 2 along
						//the motion.
						const double slackSeconds = 1e-6 * total + ( blend ? 0.0 : 0.5 * spacing );
						const double e            = 0.5 * kCode + alpha * std::fabs( v ) * slackSeconds + 1e-6;
						std::vector< double > row, column;
						for( int x = 0; x < w; ++x )
							row.push_back( pixelAt( out, w, x, h / 2 )[ 0 ] );
						for( int y = 0; y < h; ++y )
							column.push_back( pixelAt( out, w, w / 2, y )[ 0 ] );
						double rowBound = 0.0, columnBound = 0.0;
						const double sx = slopeOf( row, e, rowBound );
						const double sy = slopeOf( column, e, columnBound );
						const std::string rate = fmt( "%3.0f fps%s", fps, fps == 60.0 ? "        " : " +/-2 ms" );
						if( !lean )
						{
							//out( x ) = alpha ( x + v tau( x ) ) + beta: slope alpha ( 1 + v g ).
							const double measured = alpha / sx, closed = 1.0 / ( 1.0 + vg );
							const double bound    = alpha * rowBound / ( ( sx - rowBound ) * sx );
							Check( std::fabs( measured - closed ) <= bound,
							       fmt( "%dx%d %s stretch, moving %s the map at %+.1f px/s (v g = %+.2f), Blend %-3s: drawn %.4f times its size, "
							            "closed form %.4f (bound %.4f)",
							            w, h, rate.c_str(), vg > 0 ? "with " : "against", v, vg, blend ? "on" : "off", measured, closed, bound ) );
						}
						else
						{
							//out( x, y ) = alpha ( y + v tau( x ) ) + beta: across, alpha v g; up, alpha.
							const double measured = sx / sy, closed = vg;
							const double bound    = ( rowBound + std::fabs( measured ) * columnBound ) / ( sy - columnBound );
							Check( std::fabs( measured - closed ) <= bound,
							       fmt( "%dx%d %s lean, moving %s at %+.1f rows/s across the map (v g = %+.2f), Blend %-3s: leans %+.4f rows a "
							            "column, closed form %+.4f (bound %.4f)",
							            w, h, rate.c_str(), vg > 0 ? "up  " : "down", v, vg, blend ? "on" : "off", measured, closed, bound ) );
						}
					}
		}
	return Verdict();
}

//===========================================================================
// --prime: never black, never stale.
//===========================================================================
int runPrime( const Perturb& perturb )
{
	std::printf( "\n=== prime: the first frame, and the first after every reallocation (a resize, a new History, a new History Res), "
	             "show only frames the ring was given since: no black, nothing stale\n" );
	//The resize goes to the other raster, or (one raster given) to 4/5 of it.
	const Raster big   = kRasters.front();
	const Raster small = kRasters.size() > 1 ? kRasters.back() : Raster { big.w * 4 / 5, big.h * 4 / 5 };
	//1. The first frame, the moving clip, at the deepest delay: the clip itself.
	for( HistoryRes res : { HistoryRes::Full, HistoryRes::Half, HistoryRes::Quarter } )
	{
		const Floats clip = buildClip( big.w, big.h, 2.0, true );
		Rig rig;
		if( !rig.Init( big.w, big.h, &clip ) )
			return 1;
		applyPerturb( rig, perturb );
		rig.Option( PT_HISTORY_RES, res );
		rig.Option( PT_MAP, MapKind::Radial );
		setTimes( rig, 1.0, 1.0 );
		if( !rig.Render( 1 ) )
			return 1;
		const Floats out = rig.Output();
		long wrong = 0, black = 0;
		for( size_t i = 0; i < out.size(); i += 4 )
		{
			wrong += !holdsCode( &out[ i ], Code { { clip[ i ], clip[ i + 1 ], clip[ i + 2 ], clip[ i + 3 ] } } );
			black += out[ i ] == 0.0f && out[ i + 1 ] == 0.0f && out[ i + 2 ] == 0.0f;
		}
		Check( wrong == 0 && black == 0, fmt( "%dx%d %-7s, Radial, a second deep: the first frame is the clip, %ld of %zu pixels differ, %ld black",
		                                      big.w, big.h, kResNames[ static_cast< int >( res ) ], wrong, out.size() / 4, black ) );
	}

	//2. Reallocations mid-run, on frame-code cards: afterwards every pixel holds
	//   a frame from the reallocation on -- the one at the reallocation where its
	//   delay reaches further back.
	struct Change
	{
		const char* what;
		std::function< bool( Rig& ) > apply;
	};
	const Change changes[] = {
		{ "a resize to the other raster", [ & ]( Rig& rig ) {
			 Floats card( static_cast< size_t >( small.w ) * small.h * 4, 0.0f );
			 return rig.Resize( small.w, small.h, &card );
		 } },
		{ "History 1.0 s to 1.6 s", []( Rig& rig ) {
			 rig.Set( PT_HISTORY, ParamFromHistory( 1.6 ) );
			 return true;
		 } },
		{ "History Res Full to Half", []( Rig& rig ) {
			 rig.Option( PT_HISTORY_RES, HistoryRes::Half );
			 return true;
		 } },
	};
	for( const Change& change : changes )
	{
		Floats card( static_cast< size_t >( big.w ) * big.h * 4, 0.0f );
		Rig rig;
		if( !rig.Init( big.w, big.h, &card ) )
			return 1;
		applyPerturb( rig, perturb );
		rig.Option( PT_MAP, MapKind::Vertical );
		rig.Option( PT_HISTORY_RES, HistoryRes::Full );
		rig.Set( PT_BLEND, 0.0f );
		setTimes( rig, 1.0, 1.0 );
		rig.beforeFrame = [ & ]( int f ) {
			card.resize( static_cast< size_t >( rig.width ) * rig.height * 4 );
			fillCode( card, frameCode( f ) );
			rig.Upload( card );
		};
		if( !rig.Render( 70 ) )
			return 1;
		const int reallocations = rig.plugin.Reallocations();
		if( !change.apply( rig ) )
			return 1;
		const int at = rig.frame;
		bool allOk   = true;
		std::string text;
		for( int after : { 0, 7 } )
		{
			if( !rig.Render( after == 0 ? 1 : after ) )
				return 1;
			const Floats out = rig.Output();
			const int w = rig.width, h = rig.height, now = rig.Last();
			const Lookup lookup = Lookup::Of( rig );
			long wrong = 0, black = 0, older = 0, mistimed = 0;
			for( int y = 0; y < h; ++y )
			{
				const float tau  = static_cast< float >( static_cast< float >( h - 1 - y ) / static_cast< float >( h - 1 ) ) * lookup.delaySeconds;
				const Located in = locate( lookup.ages, tau );
				if( in.next != in.back && std::fabs( in.f - 0.5 ) < in.tolerance )
					continue;
				const int f = lookup.frames[ static_cast< size_t >( in.f >= 0.5 ? in.next : in.back ) ];
				//By the host's own timestamps: where the delay reaches a moment
				//recorded since the reallocation, the frame shown is within one
				//recording interval of it.
				const double target = rig.Seconds( now ) - tau;
				if( target >= rig.Seconds( at ) + 1.0 / kRecordRate && std::fabs( rig.Seconds( f ) - target ) > 1.0 / kRecordRate )
					mistimed += w;
				for( int x = 0; x < w; ++x )
				{
					const float* o = pixelAt( out, w, x, y );
					//Never a frame from before the reallocation, and never black.
					wrong += f < at || !holdsCode( o, frameCode( f ) );
					black += o[ 0 ] == 0.0f && o[ 1 ] == 0.0f && o[ 2 ] == 0.0f;
					older += rig.Seconds( now ) - tau < rig.Seconds( at ) - 0.5 / kRecordRate;
				}
			}
			allOk = allOk && wrong == 0 && black == 0 && mistimed == 0 && older > 0;
			text += fmt( "%s%d frame%s after: %ld wrong, %ld black, %ld mistimed (%ld reach back past it)", after == 0 ? "" : "; ",
			             after == 0 ? 1 : 8, after == 0 ? "" : "s", wrong, black, mistimed, older );
		}
		const bool reallocated = rig.plugin.Reallocations() == reallocations + 1;
		Check( allOk && reallocated, fmt( "%s (%s): %s", change.what, reallocated ? "one reallocation" : "NO reallocation", text.c_str() ) );
	}
	return Verdict();
}

//===========================================================================
// --ring: what the ring holds, and what it costs.
//===========================================================================
int runRingOffline( const Perturb& perturb )
{
	std::printf( "\n=== ring (no GL): the frame-rate estimate, the ring's plan at every History Res, the memory budget, Depth's clamp, the "
	             "drift's reduction\n" );
	//The frame rate: the mean of the last 30 intervals within half and one
	//and a half times their median, recomputed here from the intervals.
	auto estimate = []( const std::vector< double >& all ) {
		std::vector< double > window;
		for( double dt : all )
			if( dt >= 0.001 && dt <= 0.25 )
				window.push_back( dt );
		if( window.size() > 30 )
			window.erase( window.begin(), window.end() - 30 );
		std::vector< double > sorted = window;
		std::sort( sorted.begin(), sorted.end() );
		const size_t n      = sorted.size();
		const double median = n % 2 ? sorted[ n / 2 ] : 0.5 * ( sorted[ n / 2 - 1 ] + sorted[ n / 2 ] );
		double sum = 0.0;
		int used   = 0;
		for( double dt : window )
			if( dt >= 0.5 * median && dt <= 1.5 * median )
			{
				sum += dt;
				++used;
			}
		return std::round( std::clamp( used / sum, 10.0, 240.0 ) * 1024.0 ) / 1024.0;
	};
	{
		FrameRate rate;
		if( perturb.forcedFps > 0.0 )
			rate.SetForcedForTest( perturb.forcedFps );
		rate.SetMedianOnlyForTest( perturb.medianFps );
		std::vector< double > fed;
		auto add = [ & ]( double dt ) {
			rate.Add( dt );
			fed.push_back( dt );
		};
		for( int i = 0; i < 7; ++i )
			add( 0.04 );
		const double before = rate.Fps();
		for( int i = 0; i < 40; ++i )
			add( 0.02 + ( i % 3 == 0 ? 0.0005 : -0.0003 ) );
		const double jittered = rate.Fps(), jitteredRef = estimate( fed );
		add( 0.2 );
		add( 0.0001 );
		add( 2.0 );
		add( 0.045 );
		const double stalled = rate.Fps(), stalledRef = estimate( fed );
		FrameRate sixty, late;
		for( int i = 1; i <= 40; ++i )
		{
			sixty.Add( i / 60.0 - ( i - 1 ) / 60.0 );
			const double origin = 499217.238;
			late.Add( ( origin + i / 60.0 ) - ( origin + ( i - 1 ) / 60.0 ) );
		}
		Check( before == 60.0 && jittered == jitteredRef && stalled == stalledRef && std::fabs( stalled - jittered ) < 0.05
		           && sixty.Fps() == 60.0 && late.Fps() == 60.0,
		       fmt( "frame rate: %.4f after 7 intervals of 40 ms (60 until 8); 20 ms +0.5/-0.3 jitter reads %.4f (%.4f); a 0.2 s stall, a duplicate, a 2 s gap and "
		            "a 45 ms hitch read %.4f (%.4f), within 0.05 of it; 1/60 s steps from 0 and from 499 217 s both read exactly %.6f and %.6f",
		            before, jittered, jitteredRef, stalled, stalledRef, sixty.Fps(), late.Fps() ) );
	}
	//The plan at 2 s and 60 fps, the default History.
	struct Size
	{
		int w, h;
		const char* name;
	};
	const Size sizes[] = { { 1280, 720, "720p" }, { 1920, 1080, "1080p" }, { 3840, 2160, "4K" } };
	bool planOk = true;
	for( const Size& size : sizes )
	{
		std::string line;
		for( HistoryRes res : { HistoryRes::Full, HistoryRes::Half, HistoryRes::Quarter } )
		{
			const HistoryRes asked = perturb.ignoreRes ? HistoryRes::Full : res;
			const RingPlan plan    = PlanRing( size.w, size.h, asked, 2.0, 60.0, 2048 );
			const int s            = res == HistoryRes::Full ? 1 : res == HistoryRes::Half ? 2 : 4;
			const int rw = ( size.w + s - 1 ) / s, rh = ( size.h + s - 1 ) / s;
			const double frameBytes = 4.0 * rw * rh;
			const int budgetLayers  = static_cast< int >( std::floor( 1073741824.0 / frameBytes ) );
			//2 s at 60 fps is 120 frames back and the one being written: 121. The
			//allocation adds 121 / 16 + 2 = 9 of headroom.
			const int layers   = std::max( 2, std::min( 121, budgetLayers ) );
			const int allocate = std::max( layers, std::min( 130, budgetLayers ) );
			const bool ok = plan.width == rw && plan.height == rh && plan.layers == layers && plan.allocate == allocate
			                && plan.bytes == frameBytes * allocate && plan.bytes <= 1073741824.0 && plan.budgetBound == ( budgetLayers < 121 );
			planOk = planOk && ok;
			line += fmt( "%s%s %dx%d x %d (%d needed) = %.0f MB%s%s", res == HistoryRes::Full ? "" : "; ", kResNames[ static_cast< int >( res ) ],
			             plan.width, plan.height, plan.allocate, plan.layers, plan.bytes / 1048576.0, plan.budgetBound ? " (budget)" : "",
			             ok ? "" : " WRONG" );
		}
		std::printf( "    %-5s History 2 s at 60 fps: %s\n", size.name, line.c_str() );
	}
	const RingPlan def = PlanRing( 1920, 1080, perturb.ignoreRes ? HistoryRes::Full : HistoryRes::Half, 2.0, 60.0, 2048 );
	Check( planOk && def.bytes < 512.0 * 1048576.0,
	       fmt( "the plan: History x fps + 1 frames (and a sixteenth and 2 of headroom) at the clip's size over 1, 2 or 4 (rounded up), "
	            "held to 1 GiB; the default (1080p, Half, 2 s) is %.0f MB, under 512",
	            def.bytes / 1048576.0 ) );
	const RingPlan driver = PlanRing( 320, 180, HistoryRes::Quarter, 20.0, 240.0, 2048 );
	const RingPlan tiny   = PlanRing( 7680, 4320, HistoryRes::Full, 0.25, 60.0, 2048, 1e6 );
	Check( driver.layers == 2048 && driver.driverBound && tiny.layers == 2,
	       fmt( "the limits: 20 s at 240 fps asks %d frames and gets the driver's %d; a ring that cannot fit two frames still gets 2 (%d)",
	            driver.wanted, driver.layers, tiny.layers ) );
	//Depth's clamp: to History, in seconds. (Past the oldest layer the ring
	//holds -- a ring held to the budget -- the shader shows the oldest: --ring.)
	const double a = DelaySeconds( 3.0, 2.0 ), b = DelaySeconds( 1.5, 2.0 );
	Check( a == 2.0 && b == 1.5, fmt( "Depth clamps: 3 s in 2 s of History is %.2f s, 1.5 s is %.2f s", a, b ) );

	//The recording rate. A host at 60, 118 or 144 fps plans the same ring:
	//History x min( fps, kRecordRate ) + 1 layers. The plan's rate is the
	//estimate's, which wobbles; the cap makes the wobble above 60 nothing.
	auto recording = [ & ]( double fps ) { return perturb.noCap ? fps : RecordingRate( fps ); };
	{
		bool same = true, under = true;
		for( const Size& size : sizes )
		{
			std::string line;
			for( HistoryRes res : { HistoryRes::Full, HistoryRes::Half, HistoryRes::Quarter } )
			{
				const HistoryRes asked = perturb.ignoreRes ? HistoryRes::Full : res;
				const RingPlan at60    = PlanRing( size.w, size.h, asked, 2.0, recording( 60.0 ), 2048 );
				line += fmt( "%s%s", res == HistoryRes::Full ? "" : "; ", kResNames[ static_cast< int >( res ) ] );
				for( double fps : { 60.0, 118.0, 144.0, 240.0 } )
				{
					const RingPlan plan = PlanRing( size.w, size.h, asked, 2.0, recording( fps ), 2048 );
					same                = same && plan.allocate == at60.allocate && plan.bytes == at60.bytes;
					if( fps != 240.0 )
						line += fmt( " %s%d x %.0f MB", fps == 60.0 ? "" : "/ ", plan.allocate, plan.bytes / 1048576.0 );
					if( size.h == 1080 && res == HistoryRes::Half )
						under = under && plan.bytes < 512.0 * 1048576.0;
				}
			}
			std::printf( "    %-5s History 2 s at 60 / 118 / 144 fps: %s\n", size.name, line.c_str() );
		}
		Check( same && under, fmt( "the ring at 60, 118, 144 and 240 fps is the same ring (History x %.0f + 1 layers, and headroom); the "
		                           "default, 1080p Half, is under 512 MB at every one",
		                           kRecordRate ) );
	}
	//The schedule: a layer opens at most kRecordRate times a second, every
	//frame of a 60 fps host with 2 ms of jitter, never two less than half an
	//interval apart (so a stall does not come back as a burst), and no more
	//than History x R + 2 in any History -- so the ring, History x R + 1 and
	//headroom, always reaches back History.
	{
		std::string line;
		bool ok = true;
		for( double fps : { 60.0, 118.0, 144.0 } )
		{
			RecordSchedule schedule;
			schedule.SetUncappedForTest( perturb.noCap );
			std::vector< double > opened;
			uint32_t seed = 777u;
			double t      = 0.0, previous = 0.0, halfT = 0.0;
			size_t halfCount = 0;
			const int frames = static_cast< int >( 10.0 * fps );
			schedule.Restart( 0.0 );
			opened.push_back( 0.0 );
			for( int f = 1; f < frames; ++f )
			{
				seed             = seed * 1664525u + 1013904223u;
				const double wob = ( static_cast< double >( seed >> 8 ) / 16777216.0 - 0.5 ) * 0.004;
				double host      = f / fps + wob;
				//A 0.2 s stall halfway.
				if( f >= frames / 2 )
					host += 0.2;
				t        = std::max( previous, host );
				previous = t;
				if( schedule.Advance( t ) )
					opened.push_back( t );
				if( f == frames / 2 - 1 )
				{
					halfCount = opened.size();
					halfT     = opened.back();
				}
			}
			double closest = 1e9;
			int most2s     = 0;
			for( size_t i = 1; i < opened.size(); ++i )
				closest = std::min( closest, opened[ i ] - opened[ i - 1 ] );
			for( size_t i = 0; i < opened.size(); ++i )
			{
				size_t j = i;
				while( j < opened.size() && opened[ j ] - opened[ i ] <= 2.0 )
					++j;
				most2s = std::max( most2s, static_cast< int >( j - i ) );
			}
			//The rate before the stall: the layers over their span.
			const double rate  = ( halfCount - 1 ) / halfT;
			const bool every   = fps != 60.0 || static_cast< int >( opened.size() ) == frames;
			const bool rateOk  = std::fabs( rate - std::min( fps, kRecordRate ) ) <= 0.01 * kRecordRate;
			const bool spaced  = closest >= 0.5 / kRecordRate - 1e-9;
			const bool bounded = most2s <= static_cast< int >( 2.0 * kRecordRate ) + 2;
			ok                 = ok && every && rateOk && spaced && bounded;
			line += fmt( "%s%.0f fps: %zu layers in %d frames, %.2f a second, closest %.1f ms, at most %d in 2 s", fps == 60.0 ? "" : "; ", fps,
			             opened.size(), frames, rate, 1000.0 * closest, most2s );
		}
		Check( ok, fmt( "the recording schedule, 10 s with 2 ms of jitter and a 0.2 s stall: %s (bound: every frame at 60, %.0f a second "
		                "within 1%%, none closer than %.1f ms, at most %d in 2 s)",
		                line.c_str(), kRecordRate, 500.0 / kRecordRate, static_cast< int >( 2.0 * kRecordRate ) + 2 ) );
	}
	//Depth's units.
	const float half = ParamFromDepthUnits( 2.0, Sync::Beat );
	const double beatSeconds = DepthSecondsFromParam( half, Sync::Beat, 90.0 );
	const double barSeconds  = DepthSecondsFromParam( ParamFromDepthUnits( 1.0, Sync::Bar ), Sync::Bar, 90.0 );
	const double agree       = DepthSecondsFromParam( 0.6f, Sync::Free, 120.0 ) - DepthSecondsFromParam( 0.6f, Sync::Beat, 120.0 );
	Check( std::fabs( beatSeconds - 2.0 * 60.0 / 90.0 ) < 1e-6 && std::fabs( barSeconds - 4.0 * 60.0 / 90.0 ) < 1e-6 && std::fabs( agree ) < 1e-9,
	       fmt( "Depth in beats and bars: 2 beats at 90 BPM is %.6f s (%.6f), a bar %.6f s (%.6f); at 120 BPM a slider position means the "
	            "same in all three units (differ by %.1e)",
	            beatSeconds, 2.0 * 60.0 / 90.0, barSeconds, 4.0 * 60.0 / 90.0, agree ) );
	//The drift.
	Drift drift;
	for( int i = 0; i < 6000; ++i )
		drift.Advance( 1.7, 1.0 / 60.0, 0.6, -0.8 );
	const double ex = std::fmod( 1.7 * 100.0 * 0.6, 256.0 ), ey = 256.0 + std::fmod( 1.7 * 100.0 * -0.8, 256.0 ),
	             eb = std::fmod( 1.7 * 100.0, 1.0 );
	//Circular distance: 6000 sums of 1.7/60 land within 1e-9 of a whole
	//number of cells, on either side of the period's seam.
	auto around = []( double a, double b, double period ) {
		const double d = std::fmod( std::fabs( a - b ), period );
		return std::min( d, period - d );
	};
	Check( around( drift.X(), ex, 256.0 ) < 1e-9 && around( drift.Y(), ey, 256.0 ) < 1e-9 && around( drift.Band(), eb, 1.0 ) < 1e-9 && drift.X() >= 0.0
	           && drift.Y() < 256.0,
	       fmt( "drift: 100 s at 1.7 cells/s along (0.6, -0.8) lands at (%.6f, %.6f) cells, phase %.6f (expected %.6f, %.6f, %.6f), each "
	            "reduced into its period",
	            drift.X(), drift.Y(), drift.Band(), ex, ey, eb ) );
	return Verdict();
}

int runRing( const Perturb& perturb )
{
	runRingOffline( perturb );
	std::printf( "\n=== ring (GL): the ring the plugin allocates is the plan; Depth past History shows History's frame; a host's frame rate is "
	             "followed, and its jitter is not\n" );
	const Raster small = kRasters.back();
	const int w = small.w, h = small.h;
	for( HistoryRes res : { HistoryRes::Full, HistoryRes::Half, HistoryRes::Quarter } )
	{
		Floats card( static_cast< size_t >( w ) * h * 4, 0.0f );
		Rig rig;
		if( !rig.Init( w, h, &card ) )
			return 1;
		applyPerturb( rig, perturb );
		rig.Option( PT_HISTORY_RES, res );
		rig.Option( PT_MAP, MapKind::Vertical );
		rig.Set( PT_BLEND, 0.0f );
		setTimes( rig, 3.0, 0.5 );
		rig.beforeFrame = [ & ]( int f ) {
			fillCode( card, frameCode( f ) );
			rig.Upload( card );
		};
		if( !rig.Render( 45 ) )
			return 1;
		const Ring& ring = rig.plugin.RingForTest();
		const int s      = res == HistoryRes::Full ? 1 : res == HistoryRes::Half ? 2 : 4;
		const int rw = ( w + s - 1 ) / s, rh = ( h + s - 1 ) / s;
		//0.5 s at 60 fps: 31 frames, and 31 / 16 + 2 = 3 of headroom.
		const bool sized = ring.Width() == rw && ring.Height() == rh && ring.Layers() == 34;
		const Floats out = rig.Output();
		//Depth 3 s in 0.5 s of History: the bottom row is 30 frames back.
		const int now = rig.Last();
		long wrong = 0;
		for( int x = 0; x < w; ++x )
		{
			wrong += !holdsCode( pixelAt( out, w, x, 0 ), frameCode( now - 30 ) );
			wrong += !holdsCode( pixelAt( out, w, x, h - 1 ), frameCode( now ) );
		}
		Check( sized && wrong == 0 && std::fabs( rig.plugin.LastDelaySeconds() - 0.5 ) < 1e-6,
		       fmt( "%dx%d %-7s History 0.5 s, Depth 3 s: the ring is %dx%d x %d (want %dx%d x 34, %.2f MB), the delay %.2f s (History "
		            "clamps it), the bottom row frame t - 30 and the top frame t: %ld pixels wrong",
		            w, h, kResNames[ static_cast< int >( res ) ], ring.Width(), ring.Height(), ring.Layers(), rw, rh,
		            4.0 * ring.Width() * ring.Height() * ring.Layers() / 1048576.0, rig.plugin.LastDelaySeconds(), wrong ) );
	}
	//A host at 30 fps: the ring follows the measured rate, down past the hysteresis.
	{
		Rig rig;
		if( !rig.Init( w, h ) )
			return 1;
		applyPerturb( rig, perturb );
		setTimes( rig, 1.0, 2.0 );
		if( !rig.Render( 20 ) )
			return 1;
		const int at60 = rig.plugin.RingForTest().Layers();
		Rig slow;
		slow.fps = 30.0;
		if( !slow.Init( w, h ) )
			return 1;
		applyPerturb( slow, perturb );
		setTimes( slow, 1.0, 2.0 );
		if( !slow.Render( 20 ) )
			return 1;
		const int at30 = slow.plugin.RingForTest().Layers();
		Check( at60 == 130 && at30 == 66,
		       fmt( "History 2 s: %d layers at 60 fps, %d at 30 fps (121 and 61 needed; the first frame assumes 60 and reallocates once the "
		            "estimate settles)",
		            at60, at30 ) );
	}
	//Hosts faster than the ring records: 60, 118 and 144 fps, 2 ms of jitter,
	//History 2 s, at every History Res. The same ring at each rate, allocated
	//once; about kRecordRate layers in any second; and the memory a 1080p
	//clip would take, from the plan the plugin used.
	for( HistoryRes res : { HistoryRes::Full, HistoryRes::Half, HistoryRes::Quarter } )
	{
		std::string line;
		bool ok        = true;
		int layersAt60 = 0;
		for( double fps : { 60.0, 118.0, 144.0 } )
		{
			Rig rig;
			rig.fps    = fps;
			rig.jitter = 0.002;
			if( !rig.Init( w, h ) )
				return 1;
			applyPerturb( rig, perturb );
			rig.Option( PT_HISTORY_RES, res );
			setTimes( rig, 1.5, 2.0 );
			if( !rig.Render( static_cast< int >( 3.0 * fps ) ) )
				return 1;
			const std::vector< float >& ages = rig.plugin.AgesForTest();
			int inSecond                     = 0;
			double widest                    = 0.0;
			for( size_t k = 0; k < ages.size(); ++k )
			{
				inSecond += ages[ k ] < 1.0f;
				if( k > 0 && ages[ k ] <= 2.0f )
					widest = std::max( widest, static_cast< double >( ages[ k ] - ages[ k - 1 ] ) );
			}
			const int layers = rig.plugin.RingForTest().Layers();
			if( fps == 60.0 )
				layersAt60 = layers;
			//What the plugin would allocate for a 1080p clip at the rate it has
			//measured here.
			const double measured = rig.plugin.Fps();
			const RingPlan plan   = PlanRing( 1920, 1080, perturb.ignoreRes ? HistoryRes::Full : res, 2.0,
			                                  perturb.noCap ? measured : RecordingRate( measured ), 2048 );
			const double mb1080   = plan.bytes / 1048576.0;
			const bool rateOk = std::abs( inSecond - static_cast< int >( kRecordRate ) ) <= 2;
			ok = ok && layers == layersAt60 && rig.plugin.Reallocations() == 1 && rateOk;
			line += fmt( "%s%.0f fps: %d layers, %d recorded in the last second (widest gap %.1f ms), %d allocation%s, 1080p %.0f MB",
			             fps == 60.0 ? "" : "; ", fps, layers, inSecond, 1000.0 * widest, rig.plugin.Reallocations(), rig.plugin.Reallocations() == 1 ? "" : "s", mb1080 );
		}
		Check( ok, fmt( "%-7s History 2 s, +/- 2 ms: %s (the same ring at every rate, allocated once, %.0f +/- 2 layers a second)",
		                kResNames[ static_cast< int >( res ) ], line.c_str(), kRecordRate ) );
	}
	//Arena drove the plugin at 118 fps (2026-12-12) and the ring reallocated
	//three times in 15 s, wiping the history each time. 1200 frames at 118 fps
	//with 2 ms of jitter: one allocation, at the first frame, and none after.
	{
		Rig rig;
		rig.fps    = 118.0;
		rig.jitter = 0.002;
		if( !rig.Init( w, h ) )
			return 1;
		applyPerturb( rig, perturb );
		int afterWarmUp = -1;
		rig.beforeFrame = [ & ]( int f ) {
			if( f == 60 )
				afterWarmUp = rig.plugin.Reallocations();
		};
		if( !rig.Render( 1200 ) )
			return 1;
		const int later = rig.plugin.Reallocations() - afterWarmUp;
		Check( rig.plugin.Reallocations() == 1 && later == 0,
		       fmt( "118 fps, +/- 2 ms, the defaults, 1200 frames: %d allocation%s in all, %d after the first 60 frames (the estimate reads %.2f "
		            "fps; the ring is %d layers)",
		            rig.plugin.Reallocations(), rig.plugin.Reallocations() == 1 ? "" : "s", later, rig.plugin.Fps(),
		            rig.plugin.RingForTest().Layers() ) );
	}
	//A host that changes its rate, 60 to 120 fps (a display moved to another
	//screen): the ring records at 60 either way, so nothing reallocates and
	//nothing is reprimed.
	{
		Rig rig;
		rig.fps       = 120.0;
		rig.fpsBefore = 60.0;
		rig.rateFrom  = 300;
		if( !rig.Init( w, h ) )
			return 1;
		applyPerturb( rig, perturb );
		if( !rig.Render( 300 ) )
			return 1;
		const int before = rig.plugin.Reallocations();
		const double fpsBefore = rig.plugin.Fps();
		if( !rig.Render( 600 ) )
			return 1;
		Check( rig.plugin.Reallocations() == before,
		       fmt( "a host at 60 fps that goes to 120 at frame 300: %d reallocation%s after the switch (the estimate went from %.2f to %.2f fps)",
		            rig.plugin.Reallocations() - before, rig.plugin.Reallocations() - before == 1 ? "" : "s", fpsBefore, rig.plugin.Fps() ) );
	}
	//A host that does not keep perfect time: 59.94 fps, every timestamp up
	//to 2 ms early or late (a fixed pseudo-random sequence). Depth's frames
	//follow the estimate, so the estimate's wander is the delay's: it must
	//stay within 1% -- the mean of 30 intervals is their span over 30, and a
	//span is out by at most two timestamps' 2 ms, 4 ms in 500 (0.8%). And
	//the ring is allocated once and kept.
	{
		Rig rig;
		rig.fps = 59.94;
		if( !rig.Init( w, h ) )
			return 1;
		applyPerturb( rig, perturb );
		setTimes( rig, 1.0, 2.0 );
		uint32_t seed = 12345u;
		double lowest = 1e9, highest = 0.0;
		rig.beforeFrame = [ & ]( int f ) {
			seed             = seed * 1664525u + 1013904223u;
			const double wob = ( static_cast< double >( seed >> 8 ) / 16777216.0 - 0.5 ) * 0.004;
			rig.timeOrigin   = f > 0 ? wob : 0.0;
			if( f > 40 )
			{
				lowest  = std::min( lowest, rig.plugin.Fps() );
				highest = std::max( highest, rig.plugin.Fps() );
			}
		};
		if( !rig.Render( 1200 ) )
			return 1;
		const double wander = std::max( highest - 59.94, 59.94 - lowest ) / 59.94;
		Check( rig.plugin.Reallocations() == 1 && wander <= 0.01,
		       fmt( "a 59.94 fps host with +/- 2 ms of jitter on every timestamp, 1200 frames: the estimate stays within %.3f to %.3f fps "
		            "(%.2f%% at worst, bound 1%%), and the ring is allocated %d time%s (%d frames)",
		            lowest, highest, 100.0 * wander, rig.plugin.Reallocations(), rig.plugin.Reallocations() == 1 ? "" : "s",
		            rig.plugin.RingForTest().Layers() ) );
	}
	return Verdict();
}

//===========================================================================
// --freeze: a frozen ring is a still picture.
//===========================================================================
int runFreeze( const Perturb& perturb )
{
	std::printf( "\n=== freeze: with Freeze on and the clip still moving, the output holds bit for bit for 120 frames at 60, 118 and 144 fps "
	             "with 2 ms of jitter, every map, History Res Half (the default), Drift 0. Noise and Bands with Drift above 0 keep sliding "
	             "over the frozen ring by design: the map moves, the ring does not\n" );
	for( const Raster& raster : kRasters )
	{
		const int w = raster.w, h = raster.h;
		//The moving clip at 16 moments, shown in turn: it never holds still.
		std::vector< Floats > clips;
		for( int i = 0; i < 16; ++i )
			clips.push_back( buildClip( w, h, i * 0.07 ) );
		for( double fps : { 60.0, 118.0, 144.0 } )
		{
			std::string line;
			bool ok = true;
			for( int m = 0; m < static_cast< int >( MapKind::Count ); ++m )
			{
				const auto map = static_cast< MapKind >( m );
				Rig rig;
				rig.fps    = fps;
				rig.jitter = 0.002;
				if( !rig.Init( w, h ) )
					return 1;
				applyPerturb( rig, perturb );
				rig.Option( PT_MAP, map );
				rig.Set( PT_DRIFT, ParamFromDrift( 0.0 ) );
				//The defaults otherwise: Depth 1.5 s, History 2 s, Half, Blend on.
				rig.beforeFrame = [ & ]( int f ) { rig.Upload( clips[ static_cast< size_t >( f ) % clips.size() ] ); };
				if( !rig.Render( static_cast< int >( 1.0 * fps ) ) )
					return 1;
				rig.Set( PT_FREEZE, 1.0f );
				if( !rig.Render( 1 ) )
					return 1;
				const Floats held = rig.Output();
				double worst      = 0.0;
				for( int i = 0; i < 120; ++i )
				{
					if( !rig.Render( 1 ) )
						return 1;
					const Floats out = rig.Output();
					for( size_t j = 0; j < out.size(); ++j )
						worst = std::max( worst, static_cast< double >( std::fabs( out[ j ] - held[ j ] ) ) );
				}
				ok = ok && worst == 0.0;
				line += fmt( "%s%s %s", m == 0 ? "" : ", ", kMapNames[ m ], worst == 0.0 ? "still" : fmt( "MOVED %.4f", worst ).c_str() );
			}
			Check( ok, fmt( "%dx%d %3.0f fps: %s", w, h, fps, line.c_str() ) );
		}
		//Drift moves the map, not the ring: frozen, Noise and Bands with Drift
		//still slide, and with Drift 0 they hold.
		for( MapKind map : { MapKind::Noise, MapKind::Bands } )
		{
			Rig rig;
			rig.fps    = 118.0;
			rig.jitter = 0.002;
			if( !rig.Init( w, h ) )
				return 1;
			applyPerturb( rig, perturb );
			rig.Option( PT_MAP, map );
			rig.Set( PT_DRIFT, ParamFromDrift( 0.5 ) );
			rig.beforeFrame = [ & ]( int f ) { rig.Upload( clips[ static_cast< size_t >( f ) % clips.size() ] ); };
			if( !rig.Render( 118 ) )
				return 1;
			rig.Set( PT_FREEZE, 1.0f );
			if( !rig.Render( 1 ) )
				return 1;
			const Floats held = rig.Output();
			if( !rig.Render( 60 ) )
				return 1;
			const Floats out = rig.Output();
			double moved     = 0.0;
			for( size_t j = 0; j < out.size(); ++j )
				moved = std::max( moved, static_cast< double >( std::fabs( out[ j ] - held[ j ] ) ) );
			Check( moved > 0.0, fmt( "%dx%d %s, Drift 0.5 a second, frozen at 118 fps: after 60 frames the picture has moved by %.4f at most (the "
			                         "map drifts over the frozen ring, as it should)",
			                         w, h, kMapNames[ static_cast< int >( map ) ], moved ) );
		}
	}
	return Verdict();
}

//===========================================================================
// --clock: Resolume's clock, 499 million ms in, changes nothing.
//===========================================================================
int runClock( const Perturb& perturb )
{
	std::printf( "\n=== clock: a host whose clock has run to 499,217,238 ms renders the same take as one that started at 0 s\n" );
	const Raster raster = kRasters.back();
	auto take           = [ & ]( bool late, MapKind map, Floats& out ) {
        Rig rig;
        if( late )
        {
            rig.timeOrigin = 499217238.0;
            rig.timeUnit   = 1000.0;
            rig.clockScale = perturb.clockAsSeconds ? 1.0 : 0.001;
        }
        if( !rig.Init( raster.w, raster.h ) )
            return false;
        applyPerturb( rig, perturb );
        rig.Option( PT_MAP, map );
        rig.Set( PT_DRIFT, ParamFromDrift( 1.3 ) );
        rig.beforeFrame = [ & ]( int f ) { rig.Upload( buildClip( raster.w, raster.h, rig.Seconds( f ) ) ); };
        if( !rig.Render( 130 ) )
            return false;
        out = rig.Output();
        return true;
	};
	for( MapKind map : { MapKind::Vertical, MapKind::Noise, MapKind::Bands } )
	{
		Floats early, late;
		if( !take( false, map, early ) || !take( true, map, late ) )
			return 1;
		double worst = 0.0;
		for( size_t i = 0; i < early.size(); ++i )
			worst = std::max( worst, static_cast< double >( std::fabs( early[ i ] - late[ i ] ) ) );
		//The frame rate snaps to the same 1/1024 fps from both clocks, so the
		//ring and the delay are the same to the bit. The drift is integrated
		//from intervals that differ by double rounding (5.8e-11 s there), and
		//reaches the GPU as a float: what moves is the map by its last bit.
		const double bound = map == MapKind::Vertical ? 0.0 : 1e-5;
		Check( worst <= bound, fmt( "%-8s (the defaults otherwise), the moving test clip, 130 frames: the largest difference between the takes "
		                            "is %.2e (bound %.0e)",
		                            kMapNames[ static_cast< int >( map ) ], worst, bound ) );
	}
	return Verdict();
}

//===========================================================================
// --mix0: Mix 0 is the clip, exactly.
//===========================================================================
int runMix0( const Perturb& perturb )
{
	std::printf( "\n=== mix0: Mix 0 hands back the clip exactly, alpha included, whatever the delay line is doing\n" );
	for( const Raster& raster : kRasters )
	{
		const int w = raster.w, h = raster.h;
		for( HistoryRes res : { HistoryRes::Full, HistoryRes::Half, HistoryRes::Quarter } )
		{
			Rig rig;
			if( !rig.Init( w, h ) )
				return 1;
			applyPerturb( rig, perturb );
			rig.Option( PT_HISTORY_RES, res );
			setTimes( rig, 0.5, 0.5 );
			rig.Set( PT_MIX, 0.0f );
			Floats clip;
			rig.beforeFrame = [ & ]( int f ) {
				clip = buildClip( w, h, rig.Seconds( f ), true );
				rig.Upload( clip );
			};
			long wrong = 0, total = 0;
			for( int map = 0; map < static_cast< int >( MapKind::Count ); ++map )
			{
				rig.Option( PT_MAP, static_cast< MapKind >( map ) );
				if( !rig.Render( 8 ) )
					return 1;
				const Floats out = rig.Output();
				for( size_t i = 0; i < out.size(); ++i )
				{
					++total;
					wrong += out[ i ] != clip[ i ];
				}
			}
			Check( wrong == 0, fmt( "%dx%d %-7s: the moving clip with alpha, all 8 maps, half a second deep: %ld of %ld values differ", w, h,
			                        kResNames[ static_cast< int >( res ) ], wrong, total ) );
		}
	}
	return Verdict();
}

//===========================================================================
// --state: the host's GL state comes back.
//===========================================================================
int runState( const Perturb& )
{
	std::printf( "\n=== state: the GL state the host hands over is the state it gets back\n" );
	for( MapKind map : { MapKind::Vertical, MapKind::Luma } )
	{
		Rig rig;
		if( !rig.Init( 320, 180 ) )
			return 1;
		rig.Option( PT_MAP, map );
		rig.Option( PT_HISTORY_RES, HistoryRes::Half );
		rig.Set( PT_MAP_SMOOTH, 0.5f );
		GLuint hostArray = 0, hostBuffer = 0;
		glGenVertexArrays( 1, &hostArray );
		glGenBuffers( 1, &hostBuffer );
		int problems = 0;
		std::string what;
		for( int frame = 0; frame < 6; ++frame )
		{
			//A resize on frame 3: the ring is reallocated and primed under the host's state too.
			if( frame == 3 && !rig.Resize( 256, 144 ) )
				return 1;
			glBindFramebuffer( GL_FRAMEBUFFER, rig.outputFBO );
			glViewport( 0, 0, rig.width, rig.height );
			glBindVertexArray( hostArray );
			glBindBuffer( GL_ARRAY_BUFFER, hostBuffer );
			glEnable( GL_BLEND );
			glBlendFuncSeparate( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ZERO );
			glClearColor( 0.2f, 0.3f, 0.4f, 0.5f );
			glEnable( GL_SCISSOR_TEST );
			glScissor( 0, 0, rig.width, rig.height );
			glActiveTexture( GL_TEXTURE0 );
			glUseProgram( 0 );
			rig.plugin.SetTime( frame / 60.0 );
			if( rig.plugin.ProcessOpenGL( &rig.process ) != FF_SUCCESS )
				return 1;
			GLint viewport[ 4 ] = {}, array = 0, buffer = 0, program = 0, unit = 0, fbo = 0, src = 0, dst = 0;
			GLfloat clear[ 4 ]  = {};
			GLboolean mask[ 4 ] = {};
			glGetIntegerv( GL_VIEWPORT, viewport );
			glGetIntegerv( GL_VERTEX_ARRAY_BINDING, &array );
			glGetIntegerv( GL_ARRAY_BUFFER_BINDING, &buffer );
			glGetIntegerv( GL_CURRENT_PROGRAM, &program );
			glGetIntegerv( GL_ACTIVE_TEXTURE, &unit );
			glGetIntegerv( GL_FRAMEBUFFER_BINDING, &fbo );
			glGetIntegerv( GL_BLEND_SRC_RGB, &src );
			glGetIntegerv( GL_BLEND_DST_RGB, &dst );
			glGetFloatv( GL_COLOR_CLEAR_VALUE, clear );
			glGetBooleanv( GL_COLOR_WRITEMASK, mask );
			auto expect = [ & ]( bool ok, const char* name ) {
				if( !ok )
				{
					++problems;
					what += std::string( " " ) + name;
				}
			};
			expect( viewport[ 0 ] == 0 && viewport[ 1 ] == 0 && viewport[ 2 ] == rig.width && viewport[ 3 ] == rig.height, "viewport" );
			expect( array == static_cast< GLint >( hostArray ), "vertex-array" );
			expect( buffer == static_cast< GLint >( hostBuffer ), "array-buffer" );
			expect( program == 0, "program" );
			expect( unit == GL_TEXTURE0, "active-unit" );
			expect( fbo == static_cast< GLint >( rig.outputFBO ), "framebuffer" );
			expect( glIsEnabled( GL_BLEND ) && src == GL_SRC_ALPHA && dst == GL_ONE_MINUS_SRC_ALPHA, "blend" );
			expect( glIsEnabled( GL_SCISSOR_TEST ), "scissor" );
			expect( clear[ 0 ] == 0.2f && clear[ 1 ] == 0.3f && clear[ 2 ] == 0.4f && clear[ 3 ] == 0.5f, "clear-colour" );
			expect( mask[ 0 ] && mask[ 1 ] && mask[ 2 ] && mask[ 3 ], "colour-mask" );
			for( int u = 0; u < 8; ++u )
			{
				GLint bound2d = 0, boundArray = 0;
				glActiveTexture( static_cast< GLenum >( GL_TEXTURE0 + u ) );
				glGetIntegerv( GL_TEXTURE_BINDING_2D, &bound2d );
				glGetIntegerv( GL_TEXTURE_BINDING_2D_ARRAY, &boundArray );
				expect( bound2d == 0 && boundArray == 0, "texture-unit" );
			}
			glActiveTexture( GL_TEXTURE0 );
		}
		glDisable( GL_SCISSOR_TEST );
		glDisable( GL_BLEND );
		glBindVertexArray( 0 );
		glBindBuffer( GL_ARRAY_BUFFER, 0 );
		glDeleteVertexArrays( 1, &hostArray );
		glDeleteBuffers( 1, &hostBuffer );
		Check( problems == 0, fmt( "%-8s six frames, a resize on the fourth: viewport, vertex array, array buffer, program, active unit, "
		                           "framebuffer, blend, scissor, clear colour, colour mask, eight units' 2D and array bindings (%d wrong:%s)",
		                           kMapNames[ static_cast< int >( map ) ], problems, what.empty() ? " none" : what.c_str() ) );
	}
	return Verdict();
}

//===========================================================================
// --names (no GL)
//===========================================================================
int runNames( const Perturb& )
{
	std::printf( "\n=== names: every parameter unique (as Arena addresses them, too) and within FFGL's 16 characters\n" );
	DelaylinePlugin plugin;
	std::map< std::string, int > seen, address;
	int longNames = 0, dupes = 0, clashes = 0;
	for( unsigned int i = 0; i < plugin.GetNumParams(); ++i )
	{
		const std::string name = plugin.GetParamName( i ) ? plugin.GetParamName( i ) : "";
		if( name.size() > 16 )
		{
			std::printf( "    too long: %s\n", name.c_str() );
			++longNames;
		}
		if( seen[ name ]++ > 0 )
			++dupes;
		std::string key;
		for( char c : name )
			if( c != ' ' )
				key += static_cast< char >( std::tolower( static_cast< unsigned char >( c ) ) );
		if( address[ key ]++ > 0 )
			++clashes;
	}
	const unsigned int aboutFirst = plugin.GetNumParams() - stoatworks::about::kParamCount;
	const bool aboutLast          = std::string( plugin.GetParamName( aboutFirst ) ) == "About";
	Check( longNames == 0 && dupes == 0 && clashes == 0 && aboutLast,
	       fmt( "SW Delayline: %u parameters, %d too long, %d duplicated, %d clashing addresses; the About block is last (%s)",
	            plugin.GetNumParams(), longNames, dupes, clashes, aboutLast ? "yes" : "NO" ) );
	//What Arena shows in the sliders, resolved from the parameters alone.
	plugin.SetFloatParameter( PT_DEPTH, ParamFromDepthUnits( 1.5, Sync::Free ) );
	const std::string depth = plugin.GetParameterDisplay( PT_DEPTH );
	plugin.SetFloatParameter( PT_QUANTISE, ParamFromQuantise( 8 ) );
	const std::string steps = plugin.GetParameterDisplay( PT_QUANTISE );
	const std::string map   = plugin.GetParameterDisplay( PT_MAP );
	Check( depth == "1.50 s" && steps == "8 steps" && map == "Vertical",
	       fmt( "display strings: Depth '%s', Quantise '%s', Map '%s'", depth.c_str(), steps.c_str(), map.c_str() ) );
	return Verdict();
}

//===========================================================================
// --bench
//===========================================================================
int runBench()
{
	struct Size
	{
		int w, h;
		const char* name;
	};
	const Size sizes[] = { { 1280, 720, "720p" }, { 1920, 1080, "1080p" }, { 3840, 2160, "4K" } };
	struct Case
	{
		std::string what;
		std::function< void( Rig& ) > set;
		bool every;///< at every size, or 1080p only
	};
	std::vector< Case > cases;
	for( HistoryRes res : { HistoryRes::Full, HistoryRes::Half, HistoryRes::Quarter } )
		cases.push_back( { fmt( "defaults, History Res %s", kResNames[ static_cast< int >( res ) ] ),
		                   [ res ]( Rig& r ) { r.Option( PT_HISTORY_RES, res ); }, true } );
	cases.push_back( { "Luma, Map Smooth 0.5, Half", []( Rig& r ) {
		                  r.Option( PT_MAP, MapKind::Luma );
		                  r.Set( PT_MAP_SMOOTH, 0.5f );
	                  },
	                   false } );
	cases.push_back( { "Noise, Half", []( Rig& r ) { r.Option( PT_MAP, MapKind::Noise ); }, false } );
	cases.push_back( { "Angular, Blend off, Full", []( Rig& r ) {
		                  r.Option( PT_MAP, MapKind::Angular );
		                  r.Set( PT_BLEND, 0.0f );
		                  r.Option( PT_HISTORY_RES, HistoryRes::Full );
	                  },
	                   false } );
	std::printf( "\n=== bench: GPU time per frame (GL_TIME_ELAPSED), after 120 frames of warm-up, median and worst of 120; the defaults are "
	             "Vertical, Depth 1.5 s, History 2 s, Blend on. Wall time includes the harness uploading a float clip, which a host "
	             "does not\n" );
	GLuint query = 0;
	glGenQueries( 1, &query );
	for( const Size& size : sizes )
	{
		//Four frames of the clip, cycled: the CPU card is slow to build at 4K,
		//and the GPU's work does not depend on what is in the picture.
		std::vector< Floats > clips;
		for( int i = 0; i < 4; ++i )
			clips.push_back( buildClip( size.w, size.h, 0.25 * i ) );
		for( const Case& c : cases )
		{
			if( !c.every && size.h != 1080 )
				continue;
			Rig rig;
			if( !rig.Init( size.w, size.h, &clips[ 0 ] ) )
				return 1;
			c.set( rig );
			rig.beforeFrame = [ & ]( int f ) { rig.Upload( clips[ static_cast< size_t >( f / 6 ) % clips.size() ] ); };
			//The first frame allocates the ring and primes every layer: the hitch
			//a host sees on load, on a resize and on a new History or History Res.
			glBeginQuery( GL_TIME_ELAPSED, query );
			if( !rig.Render( 1 ) )
				return 1;
			glEndQuery( GL_TIME_ELAPSED );
			GLuint64 primeNs = 0;
			glGetQueryObjectui64v( query, GL_QUERY_RESULT, &primeNs );
			if( !rig.Render( 119 ) )
				return 1;
			constexpr int kTimed = 120;
			std::vector< double > times, cpu;
			for( int f = 0; f < kTimed; ++f )
			{
				const auto start = std::chrono::steady_clock::now();
				glBeginQuery( GL_TIME_ELAPSED, query );
				if( !rig.Render( 1 ) )
					return 1;
				glEndQuery( GL_TIME_ELAPSED );
				GLuint64 ns = 0;
				glGetQueryObjectui64v( query, GL_QUERY_RESULT, &ns );
				times.push_back( static_cast< double >( ns ) * 1e-6 );
				cpu.push_back( std::chrono::duration< double, std::milli >( std::chrono::steady_clock::now() - start ).count() );
			}
			std::sort( times.begin(), times.end() );
			std::sort( cpu.begin(), cpu.end() );
			const Ring& ring = rig.plugin.RingForTest();
			std::printf( "  %-30s %-6s GPU median %6.2f ms, worst %6.2f (%4.1f%% of a 60 fps frame); wall %5.2f ms; ring %4dx%-4d x %3d = %5.0f MB, "
			             "first frame (allocate + prime) %.1f ms, Depth %.2f s%s\n",
			             c.what.c_str(), size.name, times[ kTimed / 2 ], times.back(), 100.0 * times[ kTimed / 2 ] / ( 1000.0 / 60.0 ),
			             cpu[ kTimed / 2 ], ring.Width(), ring.Height(), ring.Layers(),
			             4.0 * ring.Width() * ring.Height() * ring.Layers() / 1048576.0, static_cast< double >( primeNs ) * 1e-6,
			             rig.plugin.LastDelaySeconds(),
			             rig.plugin.LastPlan().budgetBound ? " (held to the 1 GiB budget)" : "" );
		}
	}
	glDeleteQueries( 1, &query );
	return 0;
}

struct CheckEntry
{
	const char* flag;
	CheckFn run;
	bool offline;///< needs no GL context
};

const std::vector< CheckEntry >& checks()
{
	static const std::vector< CheckEntry > list = {
		{ "static", runStatic, false },
		{ "map", runMap, false },
		{ "shear", runShear, false },
		{ "prime", runPrime, false },
		{ "ring", runRing, false },
		{ "freeze", runFreeze, false },
		{ "clock", runClock, false },
		{ "mix0", runMix0, false },
		{ "state", runState, false },
		{ "plan", runRingOffline, true },
		{ "names", runNames, true },
	};
	return list;
}

bool isOffline( const std::string& flag )
{
	for( const CheckEntry& c : checks() )
		if( flag == c.flag )
			return c.offline;
	return false;
}

//===========================================================================
// --negative
//===========================================================================
int runNegative( bool offlineOnly = false )
{
	struct Case
	{
		const char* name;
		CheckFn check;
		Perturb perturb;
		const char* what;
	};
	std::vector< Case > cases;
	auto add = [ & ]( const char* name, CheckFn fn, const char* what, std::function< void( Perturb& ) > set ) {
		Perturb p;
		set( p );
		cases.push_back( { name, fn, p, what } );
	};
	using namespace shaders;
	add( "static", runStatic, "no detail key: Half and Quarter show their smaller ring everywhere", []( Perturb& p ) { p.hooks = kHookNoKey; } );
	add( "map", runMap, "every pixel a frame further back than its delay", []( Perturb& p ) { p.hooks = kHookLate; } );
	add( "map", runMap, "the ring read forwards from the write head", []( Perturb& p ) { p.hooks = kHookForward; } );
	add( "map", runMap, "Blend ignored: always the nearest frame", []( Perturb& p ) { p.hooks = kHookNearest; } );
	add( "map", runMap, "luma from green alone", []( Perturb& p ) { p.hooks = kHookFlatLuma; } );
	add( "map", runMap, "the delay counted in frames at the estimated rate, not looked up by time", []( Perturb& p ) { p.hooks = kHookCount; } );
	add( "shear", runShear, "the delay counted in frames at the estimated rate, not looked up by time", []( Perturb& p ) { p.hooks = kHookCount; } );
	add( "freeze", runFreeze, "the delay counted in frames at the estimated rate, not looked up by time", []( Perturb& p ) { p.hooks = kHookCount; } );
	add( "freeze", runFreeze, "frozen, the detail key fills from the live clip", []( Perturb& p ) { p.hooks = kHookLiveKey; } );
	add( "ring", runRing, "no recording-rate cap: a layer every host frame", []( Perturb& p ) { p.noCap = true; } );
	add( "plan", runRingOffline, "no recording-rate cap: a layer every host frame", []( Perturb& p ) { p.noCap = true; } );
	add( "shear", runShear, "the ring read forwards from the write head", []( Perturb& p ) { p.hooks = kHookForward; } );
	add( "prime", runPrime, "a new ring written at its head only", []( Perturb& p ) { p.skipPrime = true; } );
	add( "ring", runRing, "History Res ignored: the ring always Full", []( Perturb& p ) { p.ignoreRes = true; } );
	add( "plan", runRingOffline, "History Res ignored: the ring always Full", []( Perturb& p ) { p.ignoreRes = true; } );
	add( "plan", runRingOffline, "the frame rate taken as 50, not measured", []( Perturb& p ) { p.forcedFps = 50.0; } );
	add( "ring", runRing, "the frame rate the median interval alone", []( Perturb& p ) { p.medianFps = true; } );
	add( "clock", runClock, "a millisecond host taken for a seconds one", []( Perturb& p ) { p.clockAsSeconds = true; } );
	add( "mix0", runMix0, "Mix leaves alpha alone: the delayed alpha always", []( Perturb& p ) { p.hooks = kHookAlphaRaw; } );

	if( offlineOnly )
		cases.erase( std::remove_if( cases.begin(), cases.end(), []( const Case& c ) { return !isOffline( c.name ); } ), cases.end() );

	int unfalsifiable = 0;
	for( const Case& c : cases )
	{
		std::printf( "\n=== negative control: %s -- %s\n", c.name, c.what );
		const int before = g_failures;
		g_failures       = 0;
		c.check( c.perturb );
		const int observed = g_failures;
		g_failures         = before;
		if( observed > 0 )
			std::printf( "  ok    %s failed %d check%s, as it must\n", c.name, observed, observed == 1 ? "" : "s" );
		else
		{
			std::printf( "  FAIL  %s PASSED against a wrong model -- it cannot fail, so it is not a check\n", c.name );
			++unfalsifiable;
		}
	}
	std::printf( "\nnegative controls: %zu wrong models, %d of them undetected\n", cases.size(), unfalsifiable );
	std::printf( "\n  %s\n", unfalsifiable == 0 ? "PASS" : "FAIL" );
	return unfalsifiable == 0 ? 0 : 1;
}
} // namespace

//---------------------------------------------------------------------------
int main( int argc, char** argv )
{
	std::string outPath = "/tmp/delayline.png";
	std::vector< std::string > settings;
	int width = 1280, height = 720, frames = 150;
	double fps = 60.0, bpm = 120.0;
	std::string mode, scriptPath;
	int filmFrames = -1;
	bool sizeGiven = false, frozen = false;
	std::map< int, std::vector< std::string > > later;//--at FRAME "Name=V"

	for( int i = 1; i < argc; ++i )
	{
		const std::string argument = argv[ i ];
		const bool hasNext         = i + 1 < argc;
		if( argument == "--help" || argument == "-h" )
		{
			std::printf( "dytest -- render Delayline offline and measure which moment each pixel shows\n\n"
			             "  --out PATH        render the moving test clip and write a PNG (default /tmp/delayline.png)\n"
			             "  --frozen          (with --out) the clip does not move\n"
			             "  --size WxH        render size (default 1280x720)\n"
			             "  --frames N        frames before reading back (default 150)\n"
			             "  --fps N           the synthetic clock's rate (default 60)\n"
			             "  --bpm N           the synthetic beat (default 120; 0 sends none)\n"
			             "  --set \"Name=V\"    set a parameter by its display name (an option by its name). Repeatable.\n"
			             "  --at N \"Name=V\"  (with --out) set it at frame N instead\n"
			             "  --list            every parameter, its kind, default and what Arena shows for it\n"
			             "  --pipe            raw RGBA frames in on stdin, out on stdout\n"
			             "  --film N          N frames of the moving test clip, raw RGBA on stdout\n"
			             "  --script PATH     cues for --pipe/--film: 'frame Name value', ramped (options step)\n\n"
			             "  checks: --static --map --shear --prime --ring --clock --mix0 --state --plan --names\n"
			             "  --negative        every check against a wrong model, each required to FAIL\n"
			             "  --bench           GPU time and ring memory at 720p, 1080p and 4K\n"
			             "  --offline         the checks and negative controls that need no GL context (CI)\n" );
			return 0;
		}
		else if( argument == "--out" && hasNext )
			outPath = argv[ ++i ];
		else if( argument == "--set" && hasNext )
			settings.push_back( argv[ ++i ] );
		else if( argument == "--frames" && hasNext )
			frames = std::atoi( argv[ ++i ] );
		else if( argument == "--fps" && hasNext )
			fps = std::strtod( argv[ ++i ], nullptr );
		else if( argument == "--bpm" && hasNext )
			bpm = std::strtod( argv[ ++i ], nullptr );
		else if( argument == "--frozen" )
			frozen = true;
		else if( argument == "--at" && i + 2 < argc )
		{
			const int at = std::atoi( argv[ ++i ] );
			later[ at ].push_back( argv[ ++i ] );
		}
		else if( argument == "--pipe" )
			mode = "pipe";
		else if( argument == "--script" && hasNext )
			scriptPath = argv[ ++i ];
		else if( argument == "--film" && hasNext )
		{
			mode       = "film";
			filmFrames = std::max( 1, std::atoi( argv[ ++i ] ) );
		}
		else if( argument == "--list" )
			mode = "list";
		else if( argument == "--size" && hasNext )
		{
			const std::string value = argv[ ++i ];
			const size_t cross      = value.find( 'x' );
			if( cross != std::string::npos )
			{
				width  = std::atoi( value.substr( 0, cross ).c_str() );
				height = std::atoi( value.substr( cross + 1 ).c_str() );
			}
			sizeGiven = true;
		}
		else if( argument.rfind( "--", 0 ) == 0 )
			mode = argument.substr( 2 );
		else
		{
			std::fprintf( stderr, "unknown argument '%s' (try --help)\n", argument.c_str() );
			return 2;
		}
	}
	if( width <= 0 || height <= 0 || !( fps > 0.0 ) )
	{
		std::fprintf( stderr, "--size and --fps must be positive\n" );
		return 2;
	}
	//A check given --size runs at that raster alone (the software pass).
	if( sizeGiven )
		kRasters = { { width, height } };

	if( mode == "list" )
	{
		DelaylinePlugin plugin;
		std::printf( "%-3s %-18s %-9s %-8s %s\n", "id", "name", "kind", "default", "shown as" );
		for( const NamedParameter& parameter : listParameters( plugin ) )
		{
			const char* shown = parameter.type == FF_TYPE_EVENT ? "" : plugin.GetParameterDisplay( parameter.index );
			std::printf( "%-3u %-18s %-9s %-8.4f %s\n", parameter.index, parameter.name.c_str(), kindName( parameter.type ), parameter.value,
			             parameter.type == FF_TYPE_TEXT ? "(the About line)" : shown );
		}
		return 0;
	}

	//A reader that hangs up must end --pipe/--film with exit 1 and a message,
	//not SIGPIPE's silent 141: ignored here, the write fails with EPIPE.
	std::signal( SIGPIPE, SIG_IGN );

	if( mode == "offline" )
	{
		int failed = 0;
		for( const CheckEntry& check : checks() )
			if( check.offline )
				failed |= check.run( Perturb {} );
		failed |= runNegative( true );
		std::printf( "\n  offline: the checks that need no GL context. The picture checks were NOT run --\n"
		             "  tools/verify.sh runs them against a real driver, at 320x180 and above, and again on the software renderer.\n"
		             "\n  %s\n",
		             failed == 0 ? "PASS" : "FAIL" );
		return failed == 0 ? 0 : 1;
	}
	for( const CheckEntry& check : checks() )
		if( mode == check.flag && check.offline )
			return check.run( Perturb {} );

	CGLContextObj context = createContext();
	if( context == nullptr )
	{
		std::fprintf( stderr, "could not create an OpenGL 4.1 core context\n" );
		return 1;
	}

	int result = 0;
	bool ran   = false;
	for( const CheckEntry& check : checks() )
		if( mode == check.flag )
		{
			result = check.run( Perturb {} );
			ran    = true;
		}

	if( ran )
		;
	else if( mode == "pipe" )
		result = runPipe( width, height, fps, bpm, 0, true, settings, scriptPath );
	else if( mode == "film" )
		result = runPipe( width, height, fps, bpm, filmFrames, false, settings, scriptPath );
	else if( mode == "negative" )
		result = runNegative();
	else if( mode == "bench" )
		result = runBench();
	else if( !mode.empty() )
	{
		std::fprintf( stderr, "unknown mode --%s (try --help)\n", mode.c_str() );
		result = 2;
	}
	else
	{
		Rig rig;
		rig.fps = fps;
		rig.bpm = bpm;
		if( !rig.Init( width, height ) )
			result = 1;
		else
		{
			for( const std::string& setting : settings )
			{
				std::string error;
				if( !applySetting( rig.plugin, setting, error ) )
				{
					std::fprintf( stderr, "--set %s: %s\n", setting.c_str(), error.c_str() );
					return 2;
				}
			}
			if( !frozen )
				rig.beforeFrame = [ & ]( int f ) { rig.Upload( buildClip( width, height, rig.Seconds( f ) ) ); };
			bool rendered = true;
			for( int f = 0; f < std::max( frames, 1 ) && rendered; ++f )
			{
				const auto due = later.find( f );
				if( due != later.end() )
					for( const std::string& setting : due->second )
					{
						std::string error;
						if( !applySetting( rig.plugin, setting, error ) )
						{
							std::fprintf( stderr, "--at %d %s: %s\n", f, setting.c_str(), error.c_str() );
							return 2;
						}
					}
				rendered = rig.Render( 1 );
			}
			if( !rendered )
				result = 1;
			else if( writePng( outPath, width, height, rig.Output() ) )
				std::printf( "wrote %s -- %dx%d, %d frames at %g fps (%.2f s), %.2f s deep, ring %dx%d x %d\n", outPath.c_str(), width,
				             height, frames, fps, frames / fps, rig.plugin.LastDelaySeconds(), rig.plugin.RingForTest().Width(),
				             rig.plugin.RingForTest().Height(), rig.plugin.RingForTest().Layers() );
			else
				result = 1;
		}
	}

	CGLSetCurrentContext( nullptr );
	CGLDestroyContext( context );
	return result;
}
