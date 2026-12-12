#pragma once

#include "Controls.h"
#include "PassBuffer.h"
#include "Ring.h"
#include "Shaders.h"
#include "Timing.h"

#include <FFGLSDK.h>

#include <string>
#include <vector>

// After FFGLSDK.h, which is where FFUInt32 comes from.
#include "StoatworksAboutParams.h"

namespace delayline
{
/**
    The plugin.

    Every pixel is its own camera, on a delay line of its own length. Each
    frame the clip goes into a ring of the last few seconds (Ring.h), and
    each output pixel shows the ring at its own delay, d(x) x Depth, where
    d is the delay map in [0, 1]. A still picture passes through unchanged;
    anything moving is drawn at a different moment along the map, which is
    the whole effect. See AGENTS.md for why each part is built the way it is.
*/
class DelaylinePlugin : public CFFGLPlugin
{
public:
	DelaylinePlugin();

	FFResult InitGL( const FFGLViewportStruct* viewport ) override;
	FFResult ProcessOpenGL( ProcessOpenGLStruct* input ) override;
	FFResult DeInitGL() override;

	FFResult SetFloatParameter( unsigned int index, float value ) override;
	float GetFloatParameter( unsigned int index ) override;

	char* GetTextParameter( unsigned int index ) override;

	/// Declared only so the About line can accept its own default.
	/// instantiateGL pushes every declared default back through the setters on
	/// a fresh instance and deletes the instance if one fails, and
	/// CFFGLPlugin's SetTextParameter is a stub that returns exactly that
	/// failure -- so without this override no real host can load the plugin,
	/// while every offline harness here carries on passing.
	FFResult SetTextParameter( unsigned int index, const char* value ) override;

	/// What a value means ("1.50 s", "8 steps"), which Arena shows in the
	/// slider. Resolved from the parameters on demand, never from a render-time
	/// cache: Arena asks before the value reaches the render thread, and before
	/// the first frame. Never falls back on CFFGLPlugin's, which dereferences a
	/// host pointer that is null outside a host.
	char* GetParameterDisplay( unsigned int index ) override;

	FFResult SetTime( double time ) override;
	void SetBeatInfo( float bpm, float barPhase ) override;

	//-------------------------------------------------------------------
	// For the harness. Nothing in the plugin's own operation calls these;
	// they exist so `dytest` can measure what the shipping passes did, and
	// show that its checks fail against a wrong model.
	//-------------------------------------------------------------------

	/// The offline harness DECLARES its clock unit (seconds) rather than
	/// letting the plugin vote on it against the wall clock -- a harness
	/// renders hundreds of frames a second, which the vote would read as
	/// milliseconds.
	void SetClockScaleForTest( double scale )
	{
		clockScale = scale;
	}
	void SetHooksForTest( int bits )
	{
		hooks = bits;
	}
	/// The --prime negative control: a new ring is written at its head only,
	/// and every other layer is whatever the driver handed back.
	void SetSkipPrimeForTest( bool skip )
	{
		skipPrime = skip;
	}
	/// The --ring negative control: History Res ignored, the ring always Full.
	void SetIgnoreResForTest( bool ignore )
	{
		ignoreRes = ignore;
	}
	/// The --map negative control: the frame rate taken as this, not measured.
	void SetForcedFpsForTest( double fps )
	{
		frameRate.SetForcedForTest( fps );
	}
	void SetMedianFpsForTest( bool on )
	{
		frameRate.SetMedianOnlyForTest( on );
	}
	/// The --ring negative control: no recording-rate cap, a layer every frame.
	void SetUncappedForTest( bool on )
	{
		uncapped = on;
		schedule.SetUncappedForTest( on );
	}

	/// Depth in seconds, as the last frame's shader got it.
	double LastDelaySeconds() const
	{
		return lastDelaySeconds;
	}
	/// Seconds from the newest layer back to each layer, newest first, as the
	/// last frame's shader got them.
	const std::vector< float >& AgesForTest() const
	{
		return ages;
	}
	/// Which ProcessOpenGL call (counted from 1) wrote each layer, newest first.
	std::vector< long > LayerCallsForTest() const
	{
		std::vector< long > calls;
		const int layers = static_cast< int >( layerCall.size() );
		for( int back = 0; back < layers; ++back )
			calls.push_back( layerCall[ static_cast< size_t >( ( head - back + layers ) % layers ) ] );
		return calls;
	}
	/// The ring the last frame planned, and the one it has.
	const RingPlan& LastPlan() const
	{
		return lastPlan;
	}
	const Ring& RingForTest() const
	{
		return ring;
	}
	int Head() const
	{
		return head;
	}
	double Fps() const
	{
		return frameRate.Fps();
	}
	int Reallocations() const
	{
		return reallocations;
	}
	int MaxLayers() const
	{
		return maxLayers;
	}

private:
	void UpdateClock();
	bool ensureRing( const RingPlan& plan, GLsizei clipWidth, GLsizei clipHeight, bool& fresh );
	void writeLayer( GLint layer, const FFGLTextureStruct& source, int scale );
	void writeLatest( const FFGLTextureStruct& source );
	void buildLumaMap( int scale );

	float params[ PT_COUNT ] = {};

	ffglex::FFGLShader writeShader;
	ffglex::FFGLShader lumaShader;
	ffglex::FFGLShader blurShader;
	ffglex::FFGLShader delayShader;
	ffglex::FFGLScreenQuad quad;

	Ring ring;
	PassBuffer lumaMap;   ///< R32F, the ring's size: Map on Luma
	PassBuffer lumaSpare; ///< R32F: the blur's first direction
	PassBuffer latest;    ///< RGBA8, the clip's size: the newest frame recorded (below Full)
	GLuint agesTexture = 0;///< R32F, Layers x 1: each layer's age, newest first
	int head          = 0;
	int ringScale     = 1;
	GLsizei clipW     = 0;
	GLsizei clipH     = 0;
	int maxLayers     = 2048;
	int reallocations = 0;
	RingPlan lastPlan;
	double lastDelaySeconds = 0.0;
	std::vector< double > layerTime;///< the recording clock when each layer was written
	std::vector< float > ages;
	std::vector< long > layerCall;///< which ProcessOpenGL call wrote each layer (the harness's)
	long calls = 0;
	RecordSchedule schedule;
	double recordClock = 0.0;
	bool uncapped      = false;

	FrameRate frameRate;
	Drift drift;

	//-------------------------------------------------------------------
	// Time. See rosette: the host's clock unit is voted on against the wall
	// clock, because Resolume has sent both seconds and milliseconds.
	//-------------------------------------------------------------------
	double hostTime     = -1.0;
	double lastRawTime  = -1.0;
	double lastWallTime = -1.0;
	double wallStart    = -1.0;
	double clockScale   = 0.0;
	int secondsVotes    = 0;
	int millisVotes     = 0;
	int clockFrames     = 0;
	double now          = 0.0;
	double lastNow      = -1.0;
	bool settledJump    = false;

	float bpm = 120.0f;

	int hooks      = 0;
	bool skipPrime = false;
	bool ignoreRes = false;

	std::string display;
};

} // namespace delayline
