#include "Delayline.h"

#include "Diag.h"
#include "GLState.h"

//FFGLSDK.h includes every other scoped binding and omits this one (SDK
//b1afaf9), so it has to be asked for by name.
#include <ffglex/FFGLScopedFBOBinding.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>

using namespace ffglex;

namespace delayline
{
namespace
{
/// Frames that must agree before the host's clock unit is settled.
constexpr int kClockVotes = 4;

/// Seconds of host time a single frame may advance by. A stalled host must
/// not drift the noise half a lattice in one frame.
constexpr double kMaxFrameDelta = 0.25;

double wallSeconds()
{
	using namespace std::chrono;
	static const steady_clock::time_point start = steady_clock::now();
	return duration_cast< duration< double > >( steady_clock::now() - start ).count();
}

/// glGetString returns nullptr when there is no current context.
std::string glStringOrUnknown( GLenum name )
{
	const GLubyte* value = glGetString( name );
	return value ? reinterpret_cast< const char* >( value ) : "unknown";
}

void setInt2( FFGLShader& shader, const char* name, int x, int y )
{
	glUniform2i( shader.FindUniform( name ), x, y );
}

void bindArrayUnit( int unit, GLuint texture )
{
	glActiveTexture( static_cast< GLenum >( GL_TEXTURE0 + unit ) );
	glBindTexture( GL_TEXTURE_2D_ARRAY, texture );
}

std::string megabytes( double bytes )
{
	char buffer[ 32 ];
	std::snprintf( buffer, sizeof( buffer ), "%.0f MB", bytes / ( 1024.0 * 1024.0 ) );
	return buffer;
}
} // namespace

//---------------------------------------------------------------------------
// The buttons are declared one per link, so the run in the enum and the run the
// block actually has must agree.
static_assert( PT_COUNT - PT_ABOUT_FIRST == stoatworks::about::kParamCount,
               "the About run no longer matches StoatworksAbout.h" );

//---------------------------------------------------------------------------
DelaylinePlugin::DelaylinePlugin()
{
	SetMinInputs( 1 );
	SetMaxInputs( 1 );

	//Depth is in seconds and the ring is in frames, so the plugin has to know
	//what a second is.
	SetTimeSupported( true );

	//---------------------------------------------------------------------
	// Every default into params[] FIRST, then the declarations: the
	// three-argument SetParamInfof reads its default out of the parameter
	// array at the moment of declaration (burin's trap). The calls below all
	// pass the default explicitly as well.
	//---------------------------------------------------------------------
	for( unsigned int id = 0; id < PT_ABOUT_FIRST; ++id )
		params[ id ] = InfoOf( id ).defaultValue;

	//---------------------------------------------------------------------
	// Declaration, from the table in Controls.cpp. Every ranged parameter is
	// a plain 0..1 float: SetParamInfo clamps a STANDARD default into 0..1
	// before a range could be attached (SDK b1afaf9).
	//---------------------------------------------------------------------
	for( unsigned int id = 0; id < PT_ABOUT_FIRST; ++id )
	{
		const ControlInfo& info = InfoOf( id );
		switch( info.kind )
		{
		case Kind::Standard: SetParamInfo( id, info.name, FF_TYPE_STANDARD, info.defaultValue ); break;
		case Kind::XPos: SetParamInfo( id, info.name, FF_TYPE_XPOS, info.defaultValue ); break;
		case Kind::YPos: SetParamInfo( id, info.name, FF_TYPE_YPOS, info.defaultValue ); break;
		case Kind::Toggle: SetParamInfo( id, info.name, FF_TYPE_BOOLEAN, info.defaultValue >= 0.5f ); break;
		case Kind::Option:
			SetOptionParamInfo( id, info.name, static_cast< unsigned int >( info.optionCount ), info.defaultValue );
			for( int i = 0; i < info.optionCount; ++i )
				SetParamElementInfo( id, static_cast< unsigned int >( i ), info.options[ i ], static_cast< float >( i ) );
			break;
		}
		SetParamGroup( id, info.group );
	}

	// The About block. Inline rather than through a helper: SetParamInfo is
	// protected on CFFGLPlugin, so nothing outside the class can call it.
	SetParamInfo( PT_ABOUT_FIRST, "About", FF_TYPE_TEXT, stoatworks::about::defaultText() );
	{
		FFUInt32 aboutId = PT_ABOUT_FIRST + 1;
		for( const auto& b : stoatworks::about::buttons() )
			SetParamInfo( aboutId++, b.label, FF_TYPE_EVENT, false );
	}
	for( FFUInt32 i = PT_ABOUT_FIRST; i < PT_COUNT; ++i )
		SetParamGroup( i, "About" );
}

//---------------------------------------------------------------------------
FFResult DelaylinePlugin::InitGL( const FFGLViewportStruct* vp )
{
	diag::init();
	diag::info( std::string( "GL vendor=" ) + glStringOrUnknown( GL_VENDOR ) + " renderer=" + glStringOrUnknown( GL_RENDERER )
	            + " version=" + glStringOrUnknown( GL_VERSION ) );

	GLint layersLimit = 0;
	glGetIntegerv( GL_MAX_ARRAY_TEXTURE_LAYERS, &layersLimit );
	maxLayers = layersLimit > 1 ? layersLimit : 256;
	diag::info( "GL_MAX_ARRAY_TEXTURE_LAYERS=" + std::to_string( layersLimit ) );

	const std::string vertex = std::string( shaders::kVersion ) + shaders::kQuadVertex;
	struct Stage
	{
		FFGLShader* shader;
		shaders::Pass pass;
		const char* name;
	};
	const Stage stages[] = {
		{ &writeShader, shaders::Pass::Write, "write" },
		{ &lumaShader, shaders::Pass::Luma, "luma" },
		{ &blurShader, shaders::Pass::Blur, "blur" },
		{ &delayShader, shaders::Pass::Delay, "delay" },
	};
	for( const Stage& stage : stages )
	{
		const std::string fragment = shaders::Assemble( stage.pass );
		if( stage.shader->Compile( vertex.c_str(), fragment.c_str() ) )
			continue;
		//Returning FF_FAIL is invisible to the operator: the plugin simply
		//does nothing in Resolume. These lines are the only record of which
		//pass it was.
		diag::error( std::string( "the " ) + stage.name + " shader failed to compile - the plugin will do nothing" );
		FFGLLog::LogToHost( "Delayline: shader failed to compile" );
		DeInitGL();
		return FF_FAIL;
	}

	if( !quad.Initialise() )
	{
		diag::error( "quad geometry failed to initialise" );
		DeInitGL();
		return FF_FAIL;
	}

	diag::info( "initialised" );
	return CFFGLPlugin::InitGL( vp );
}

//---------------------------------------------------------------------------
void DelaylinePlugin::UpdateClock()
{
	const double wallNow = wallSeconds();
	if( wallStart < 0.0 )
		wallStart = wallNow;

	const double raw = hostTime;
	//Resolume has been seen sending both seconds and milliseconds through
	//SetTime, and nothing in the call says which. Vote on it against the wall
	//clock for a few frames, then stop asking. (Rosette's code, by way of
	//millpond, schlieren and slitscan.)
	if( clockScale == 0.0 && raw >= 0.0 && lastRawTime >= 0.0 && lastWallTime >= 0.0 )
	{
		const double hostDelta = raw - lastRawTime;
		const double wallDelta = wallNow - lastWallTime;
		if( hostDelta > 0.0 && wallDelta >= 0.0005 )
		{
			const double ratio = hostDelta / wallDelta;
			if( ratio > 0.1 && ratio < 10.0 )
				++secondsVotes;
			else if( ratio > 100.0 && ratio < 10000.0 )
				++millisVotes;

			if( secondsVotes >= kClockVotes || millisVotes >= kClockVotes )
			{
				clockScale = millisVotes > secondsVotes ? 0.001 : 1.0;
				//The clock is about to jump from wall time to the host's own,
				//which can be hours in: no dt across the jump.
				settledJump = true;
			}
		}
	}

	if( raw >= 0.0 )
		lastRawTime = raw;
	lastWallTime = wallNow;

	now = ( raw >= 0.0 && clockScale != 0.0 ) ? raw * clockScale : wallNow - wallStart;

	if( ++clockFrames == 60 )
		diag::info( "host clock at frame 60: raw=" + std::to_string( raw ) + " scale=" + std::to_string( clockScale )
		            + " seconds=" + std::to_string( now ) + " fps=" + std::to_string( frameRate.Fps() ) );
}

//---------------------------------------------------------------------------
bool DelaylinePlugin::ensureRing( const RingPlan& plan, GLsizei clipWidth, GLsizei clipHeight, bool& fresh )
{
	fresh             = false;
	const bool frozen = params[ PT_FREEZE ] >= 0.5f;
	const bool raster = !ring.IsValid() || clipWidth != clipW || clipHeight != clipH;
	bool wanted       = raster;
	//Frozen, the ring is the clip being scrubbed: only a new raster (which
	//cannot be drawn from the old one) replaces it. Otherwise a new size or
	//scale, a ring too short for History, or one more than a third longer
	//than it would now allocate (with the headroom PlanRing adds, a
	//hysteresis both ways: a frame rate that wobbles does not reallocate,
	//and reprime, every few frames).
	if( !wanted && !frozen )
		wanted = plan.width != ring.Width() || plan.height != ring.Height() || plan.layers > ring.Layers()
		         || plan.allocate * 4 < ring.Layers() * 3;
	if( !wanted )
		return true;

	GLsizei layers = plan.allocate;
	while( !ring.Allocate( plan.width, plan.height, layers ) )
	{
		diag::error( "the driver refused a ring of " + std::to_string( layers ) + " frames at " + std::to_string( plan.width ) + "x"
		             + std::to_string( plan.height ) );
		if( layers <= 2 )
			return false;
		layers = std::max( 2, layers / 2 );
	}
	//The layers' ages, one texel each, for the delay pass to search.
	if( agesTexture == 0 )
		glGenTextures( 1, &agesTexture );
	glBindTexture( GL_TEXTURE_2D, agesTexture );
	glTexImage2D( GL_TEXTURE_2D, 0, GL_R32F, ring.Layers(), 1, 0, GL_RED, GL_FLOAT, nullptr );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0 );
	glBindTexture( GL_TEXTURE_2D, 0 );

	ringScale = plan.scale;
	clipW     = clipWidth;
	clipH     = clipHeight;
	fresh     = true;
	++reallocations;
	diag::info( "ring: " + std::to_string( ring.Layers() ) + " frames at " + std::to_string( ring.Width() ) + "x"
	            + std::to_string( ring.Height() ) + " (scale " + std::to_string( ringScale ) + "), "
	            + megabytes( 4.0 * ring.Width() * ring.Height() * ring.Layers() )
	            + ( plan.budgetBound ? ", held to the memory budget" : "" ) + ( plan.driverBound ? ", held to the driver's layers" : "" ) );
	return true;
}

//---------------------------------------------------------------------------
void DelaylinePlugin::writeLayer( GLint layer, const FFGLTextureStruct& source, int scale )
{
	ring.BindLayerForWriting( layer );
	ScopedShaderBinding shader( writeShader.GetGLID() );
	bindUnit( 0, source.Handle );
	writeShader.Set( "InputTexture", 0 );
	setInt2( writeShader, "Size", static_cast< int >( source.Width ), static_cast< int >( source.Height ) );
	writeShader.Set( "Scale", scale );
	writeShader.Set( "Hooks", hooks );
	quad.Draw();
	unbindTextureUnits( 1 );
}

//---------------------------------------------------------------------------
void DelaylinePlugin::writeLatest( const FFGLTextureStruct& source )
{
	ScopedFBOBinding fbo( latest.GetGLID(), ScopedFBOBinding::RB_REVERT );
	glViewport( 0, 0, latest.GetWidth(), latest.GetHeight() );
	ScopedShaderBinding shader( writeShader.GetGLID() );
	bindUnit( 0, source.Handle );
	writeShader.Set( "InputTexture", 0 );
	setInt2( writeShader, "Size", static_cast< int >( source.Width ), static_cast< int >( source.Height ) );
	writeShader.Set( "Scale", 1 );
	writeShader.Set( "Hooks", hooks );
	quad.Draw();
	unbindTextureUnits( 1 );
}

//---------------------------------------------------------------------------
void DelaylinePlugin::buildLumaMap( int scale )
{
	{
		ScopedFBOBinding fbo( lumaMap.GetGLID(), ScopedFBOBinding::RB_REVERT );
		glViewport( 0, 0, lumaMap.GetWidth(), lumaMap.GetHeight() );
		ScopedShaderBinding shader( lumaShader.GetGLID() );
		bindArrayUnit( 0, ring.Texture() );
		lumaShader.Set( "Ring", 0 );
		lumaShader.Set( "Head", head );
		lumaShader.Set( "Hooks", hooks );
		quad.Draw();
		bindArrayUnit( 0, 0 );
	}

	//Map Smooth is a fraction of the frame's height; the map is the ring's
	//size, so a fraction of that many texels.
	const double sigma = MapSmoothFromParam( params[ PT_MAP_SMOOTH ] ) * static_cast< double >( clipH ) / scale;
	if( sigma <= 0.0 )
		return;
	const double spacing = std::max( 1.0, 3.0 * sigma / shaders::kBlurTaps );
	struct Leg
	{
		PassBuffer& from;
		PassBuffer& to;
		float dx, dy;
	};
	const Leg legs[] = { { lumaMap, lumaSpare, 1.0f, 0.0f }, { lumaSpare, lumaMap, 0.0f, 1.0f } };
	for( const Leg& leg : legs )
	{
		ScopedFBOBinding fbo( leg.to.GetGLID(), ScopedFBOBinding::RB_REVERT );
		glViewport( 0, 0, leg.to.GetWidth(), leg.to.GetHeight() );
		ScopedShaderBinding shader( blurShader.GetGLID() );
		bindUnit( 0, leg.from.TextureID() );
		blurShader.Set( "Source", 0 );
		blurShader.Set( "Direction", leg.dx, leg.dy );
		blurShader.Set( "Spacing", static_cast< float >( spacing ) );
		blurShader.Set( "Sigma", static_cast< float >( sigma ) );
		blurShader.Set( "Hooks", hooks );
		quad.Draw();
		unbindTextureUnits( 1 );
	}
}

//---------------------------------------------------------------------------
FFResult DelaylinePlugin::ProcessOpenGL( ProcessOpenGLStruct* pgl )
{
	if( pgl == nullptr || pgl->numInputTextures < 1 || pgl->inputTextures[ 0 ] == nullptr )
		return FF_FAIL;

	const FFGLTextureStruct& source = *( pgl->inputTextures[ 0 ] );
	if( source.Width == 0 || source.Height == 0 )
		return FF_FAIL;
	const GLsizei width  = static_cast< GLsizei >( source.Width );
	const GLsizei height = static_cast< GLsizei >( source.Height );

	//The host's viewport and blend state, put back however this returns.
	ScopedGLState restore;
	const GLint* hostViewport = restore.saved.viewport;
	glDisable( GL_BLEND );

	//---------------------------------------------------------------------
	// Time: the frame's interval feeds the frame-rate estimate and the drift.
	//---------------------------------------------------------------------
	++calls;
	UpdateClock();
	if( settledJump )
	{
		lastNow     = -1.0;
		settledJump = false;
	}
	const double dt = lastNow >= 0.0 ? std::clamp( now - lastNow, 0.0, kMaxFrameDelta ) : 0.0;
	lastNow         = now;
	if( dt > 0.0 )
		frameRate.Add( dt );
	const double fps = frameRate.Fps();

	const auto map    = static_cast< MapKind >( OptionIndex( params[ PT_MAP ], static_cast< int >( MapKind::Count ) ) );
	const auto sync   = static_cast< Sync >( OptionIndex( params[ PT_SYNC ], static_cast< int >( Sync::Count ) ) );
	const auto res    = ignoreRes ? HistoryRes::Full
	                              : static_cast< HistoryRes >( OptionIndex( params[ PT_HISTORY_RES ], static_cast< int >( HistoryRes::Count ) ) );
	const double history = HistoryFromParam( params[ PT_HISTORY ] );
	const bool frozen    = params[ PT_FREEZE ] >= 0.5f;
	//The recording clock: the host's intervals, each to the microsecond (so
	//a clock 499 million ms in and one at 0 sum to the same times), never a
	//jump (the clock unit's vote settling, or a host's clock going back, is
	//a frame of nothing), and stopped while frozen, so the ring takes up
	//where it left off. Every layer's time is on this clock.
	if( !frozen )
		recordClock += std::round( dt * 1e6 ) / 1e6;

	const double angle = AngleFromParam( params[ PT_ANGLE ] );
	const double ax = std::cos( angle ), ay = std::sin( angle );
	drift.Advance( DriftFromParam( params[ PT_DRIFT ] ), dt, ax, ay );

	//---------------------------------------------------------------------
	// Every allocation before anything is bound for the frame: every
	// ffglex::Scoped* binding clears to 0 on exit rather than restoring, and
	// PassBuffer::Ensure allocates under one.
	//---------------------------------------------------------------------
	lastPlan   = PlanRing( width, height, res, history, uncapped ? fps : RecordingRate( fps ), maxLayers );
	bool fresh = false;
	if( !ensureRing( lastPlan, width, height, fresh ) )
	{
		diag::error( "could not allocate the ring" );
		return FF_FAIL;
	}
	//Freeze below Full keeps the last frame recorded at full size, so the
	//detail key still shows a frozen still part of the picture sharp.
	if( ringScale > 1 && !latest.Ensure( width, height, GL_RGBA8, PassBuffer::Sampling::Nearest ) )
	{
		diag::error( "could not allocate the latest frame" );
		return FF_FAIL;
	}
	if( map == MapKind::Luma )
	{
		if( !lumaMap.Ensure( ring.Width(), ring.Height(), GL_R32F, PassBuffer::Sampling::Linear )
		    || !lumaSpare.Ensure( ring.Width(), ring.Height(), GL_R32F, PassBuffer::Sampling::Linear ) )
		{
			diag::error( "could not allocate the luma map" );
			return FF_FAIL;
		}
	}

	//---------------------------------------------------------------------
	// 1. The ring. A new one is primed: every layer the clip as it is now, so
	//    there is never black and never whatever memory the driver had --
	//    including after a resize, when the frame being written is the first
	//    of the new raster. Freeze holds the ring as it is.
	//
	//    Every layer carries the recording clock's time when it was written.
	//    A primed ring is the same picture throughout, given times a
	//    recording step apart. Otherwise a new layer opens at most
	//    kRecordRate times a second (RecordSchedule), and on the frames in
	//    between the newest layer is written again: it is always the clip
	//    now, and the ring's memory does not grow with the host's rate.
	//---------------------------------------------------------------------
	const int layers = ring.Layers();
	if( fresh )
	{
		head = 0;
		layerTime.assign( static_cast< size_t >( layers ), 0.0 );
		layerCall.assign( static_cast< size_t >( layers ), calls );
		for( GLint layer = 0; layer < layers; ++layer )
		{
			if( !skipPrime || layer == head )
				writeLayer( layer, source, ringScale );
			const int back                              = ( head - layer + layers ) % layers;
			layerTime[ static_cast< size_t >( layer ) ] = recordClock - back / kRecordRate;
		}
		schedule.Restart( recordClock );
	}
	else if( !frozen )
	{
		if( schedule.Advance( recordClock ) )
			head = ( head + 1 ) % layers;
		writeLayer( head, source, ringScale );
		layerTime[ static_cast< size_t >( head ) ] = recordClock;
		layerCall[ static_cast< size_t >( head ) ] = calls;
	}
	if( ringScale > 1 && ( fresh || !frozen ) )
		writeLatest( source );

	//The ages, newest first, for the delay pass's lookup.
	ages.resize( static_cast< size_t >( layers ) );
	for( int back = 0; back < layers; ++back )
		ages[ static_cast< size_t >( back ) ] = static_cast< float >(
			layerTime[ static_cast< size_t >( head ) ] - layerTime[ static_cast< size_t >( ( head - back + layers ) % layers ) ] );
	glBindTexture( GL_TEXTURE_2D, agesTexture );
	glTexSubImage2D( GL_TEXTURE_2D, 0, 0, 0, layers, 1, GL_RED, GL_FLOAT, ages.data() );
	glBindTexture( GL_TEXTURE_2D, 0 );

	if( map == MapKind::Luma )
		buildLumaMap( ringScale );

	//---------------------------------------------------------------------
	// The map's geometry and the delay, in double, then handed over as floats.
	//---------------------------------------------------------------------
	const double depthSeconds = DepthSecondsFromParam( params[ PT_DEPTH ], sync, bpm );
	lastDelaySeconds          = DelaySeconds( depthSeconds, history );

	double lo = 1e300, hi = -1e300, farthest = 0.0;
	const double cx = std::clamp( static_cast< double >( params[ PT_CENTRE_X ] ), 0.0, 1.0 ) * width;
	const double cy = std::clamp( static_cast< double >( params[ PT_CENTRE_Y ] ), 0.0, 1.0 ) * height;
	for( double x : { 0.5, width - 0.5 } )
		for( double y : { 0.5, height - 0.5 } )
		{
			lo  = std::min( lo, x * ax + y * ay );
			hi  = std::max( hi, x * ax + y * ay );
			farthest = std::max( farthest, std::hypot( x - cx, y - cy ) );
		}
	if( hi - lo < 1e-9 )
		hi = lo + 1.0;
	farthest = std::max( farthest, 1e-6 );
	const double scale = MapScaleFromParam( params[ PT_MAP_SCALE ] );

	//---------------------------------------------------------------------
	// 2. The delay line, into the host's framebuffer and viewport.
	//---------------------------------------------------------------------
	glBindFramebuffer( GL_FRAMEBUFFER, pgl->HostFBO );
	glViewport( hostViewport[ 0 ], hostViewport[ 1 ], hostViewport[ 2 ], hostViewport[ 3 ] );
	{
		ScopedShaderBinding shader( delayShader.GetGLID() );
		bindUnit( 0, source.Handle );
		bindArrayUnit( 1, ring.Texture() );
		//Every sampler gets a complete texture: Apple's driver logs one bound to
		//nothing ("unloadable") even where the shader never reads it.
		bindUnit( 2, map == MapKind::Luma ? lumaMap.TextureID() : source.Handle );
		bindUnit( 3, agesTexture );
		bindUnit( 4, ringScale > 1 ? latest.TextureID() : source.Handle );
		delayShader.Set( "InputTexture", 0 );
		delayShader.Set( "Ring", 1 );
		delayShader.Set( "LumaMap", 2 );
		delayShader.Set( "Ages", 3 );
		delayShader.Set( "Latest", 4 );
		delayShader.Set( "Frozen", frozen ? 1 : 0 );
		delayShader.Set( "CountFps", static_cast< float >( fps ) );
		setInt2( delayShader, "Size", width, height );
		setInt2( delayShader, "ViewOrigin", hostViewport[ 0 ], hostViewport[ 1 ] );
		setInt2( delayShader, "RingSize", ring.Width(), ring.Height() );
		delayShader.Set( "Scale", ringScale );
		delayShader.Set( "Layers", static_cast< int >( ring.Layers() ) );
		delayShader.Set( "Head", head );
		delayShader.Set( "DelaySeconds", static_cast< float >( lastDelaySeconds ) );
		delayShader.Set( "MapIndex", static_cast< int >( map ) );
		delayShader.Set( "BlendFrames", params[ PT_BLEND ] >= 0.5f ? 1 : 0 );
		delayShader.Set( "InvertMap", params[ PT_INVERT ] >= 0.5f ? 1 : 0 );
		delayShader.Set( "Steps", QuantiseFromParam( params[ PT_QUANTISE ] ) );
		delayShader.Set( "Axis", static_cast< float >( ax ), static_cast< float >( ay ) );
		delayShader.Set( "AxisRange", static_cast< float >( lo ), static_cast< float >( hi ) );
		delayShader.Set( "Centre", static_cast< float >( cx ), static_cast< float >( cy ) );
		delayShader.Set( "FarCorner", static_cast< float >( farthest ) );
		delayShader.Set( "CellsPerPixel", static_cast< float >( scale / height ) );
		delayShader.Set( "NoiseOffset", static_cast< float >( drift.X() ), static_cast< float >( drift.Y() ) );
		delayShader.Set( "Repeats", static_cast< float >( scale ) );
		delayShader.Set( "BandPhase", static_cast< float >( drift.Band() ) );
		delayShader.Set( "MixAmount", std::clamp( params[ PT_MIX ], 0.0f, 1.0f ) );
		delayShader.Set( "Hooks", hooks );
		quad.Draw();
		bindUnit( 4, 0 );
		bindUnit( 3, 0 );
		bindUnit( 2, 0 );
		bindArrayUnit( 1, 0 );
		bindUnit( 0, 0 );
	}
	return FF_SUCCESS;
}

//---------------------------------------------------------------------------
FFResult DelaylinePlugin::DeInitGL()
{
	writeShader.FreeGLResources();
	lumaShader.FreeGLResources();
	blurShader.FreeGLResources();
	delayShader.FreeGLResources();
	quad.Release();
	ring.Destroy();
	if( agesTexture != 0 )
		glDeleteTextures( 1, &agesTexture );
	agesTexture = 0;
	latest.Destroy();
	lumaMap.Destroy();
	lumaSpare.Destroy();
	clipW = clipH = 0;
	return FF_SUCCESS;
}

//---------------------------------------------------------------------------
FFResult DelaylinePlugin::SetTime( double time )
{
	hostTime = time;
	return FF_SUCCESS;
}

void DelaylinePlugin::SetBeatInfo( float newBpm, float newBarPhase )
{
	CFFGLPlugin::SetBeatInfo( newBpm, newBarPhase );
	if( newBpm > 0.0f && std::isfinite( newBpm ) )
		bpm = newBpm;
}

char* DelaylinePlugin::GetTextParameter( unsigned int index )
{
	if( index == PT_ABOUT_FIRST )
	{
		static const std::string text = stoatworks::about::textParam( 0 );
		return const_cast< char* >( text.c_str() );
	}
	return CFFGLPlugin::GetTextParameter( index );
}

FFResult DelaylinePlugin::SetTextParameter( unsigned int index, const char* value )
{
	if( index == PT_ABOUT_FIRST )
		return FF_SUCCESS;
	return CFFGLPlugin::SetTextParameter( index, value );
}

char* DelaylinePlugin::GetParameterDisplay( unsigned int index )
{
	char buffer[ 64 ] = {};
	if( index >= PT_COUNT )
		return nullptr;
	if( index == PT_ABOUT_FIRST )
		return GetTextParameter( index );
	const float v = index < PT_ABOUT_FIRST ? params[ index ] : 0.0f;
	const auto sync = static_cast< Sync >( OptionIndex( params[ PT_SYNC ], static_cast< int >( Sync::Count ) ) );
	switch( index )
	{
	case PT_DEPTH:
	{
		const double units = DepthUnitsFromParam( v, sync );
		const char* unit   = sync == Sync::Beat ? "beats" : sync == Sync::Bar ? "bars" : "s";
		std::snprintf( buffer, sizeof( buffer ), "%.2f %s", units, unit );
		break;
	}
	case PT_HISTORY: std::snprintf( buffer, sizeof( buffer ), "%.2f s", HistoryFromParam( v ) ); break;
	case PT_QUANTISE:
	{
		const int steps = QuantiseFromParam( v );
		if( steps == 0 )
			std::snprintf( buffer, sizeof( buffer ), "Off" );
		else
			std::snprintf( buffer, sizeof( buffer ), "%d steps", steps );
		break;
	}
	case PT_ANGLE: std::snprintf( buffer, sizeof( buffer ), "%.0f deg", AngleFromParam( v ) * 180.0 / kPi ); break;
	case PT_MAP_SCALE: std::snprintf( buffer, sizeof( buffer ), "%.1f", MapScaleFromParam( v ) ); break;
	case PT_MAP_SMOOTH: std::snprintf( buffer, sizeof( buffer ), "%.3f", MapSmoothFromParam( v ) ); break;
	case PT_DRIFT: std::snprintf( buffer, sizeof( buffer ), "%+.2f /s", DriftFromParam( v ) ); break;
	default:
	{
		if( index < PT_ABOUT_FIRST && InfoOf( index ).kind == Kind::Option )
		{
			const ControlInfo& info = InfoOf( index );
			std::snprintf( buffer, sizeof( buffer ), "%s", info.options[ OptionIndex( v, info.optionCount ) ] );
		}
		else if( index < PT_ABOUT_FIRST && InfoOf( index ).kind == Kind::Toggle )
			std::snprintf( buffer, sizeof( buffer ), "%s", v >= 0.5f ? "On" : "Off" );
		else
			std::snprintf( buffer, sizeof( buffer ), "%.4f", index < PT_ABOUT_FIRST ? v : 0.0f );
		break;
	}
	}
	display = buffer;
	return display.data();
}

FFResult DelaylinePlugin::SetFloatParameter( unsigned int index, float value )
{
	if( index >= PT_COUNT )
		return FF_FAIL;

	// The About buttons open a browser and store nothing.
	if( index >= PT_ABOUT_FIRST )
		return stoatworks::about::handleParam( index - PT_ABOUT_FIRST, value ) ? FF_SUCCESS : FF_FAIL;

	params[ index ] = value;
	return FF_SUCCESS;
}

float DelaylinePlugin::GetFloatParameter( unsigned int index )
{
	if( index >= PT_ABOUT_FIRST )
		return 0.0f;
	return params[ index ];
}

} // namespace delayline
