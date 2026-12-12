#include "Delayline.h"

/**
    The one registration.

    This file is listed directly in the Delayline MODULE target, not in
    delayline_core: `CFFGLPluginInfo` registers itself from a file-scope
    constructor and nothing ever references it by name, so in a STATIC
    archive the linker is entitled to drop the whole translation unit --
    giving a bundle that loads, exports `plugMain`, and reports that it
    contains no plugins. The core stays an OBJECT library for the same reason.

    The name is `SW Delayline`, twelve characters. The FFGL name field is
    `char[ 16 ]` and is **not** null-terminated, so the host truncates without
    saying so. `oxbow probe` is what reads it back the way a host does.
*/
namespace
{
class DelaylineEffect : public delayline::DelaylinePlugin
{
};
} // namespace

static CFFGLPluginInfo PluginInfo(
	PluginFactory< DelaylineEffect >,// Create method
	"DY01",                          // Plugin unique ID of maximum length 4
	"SW Delayline",                  // Plugin name
	2,                               // API major version number
	1,                               // API minor version number
	0,                               // Plugin major version number
	1,                               // Plugin minor version number
	FF_EFFECT,                       // Plugin type
	"Every pixel on its own delay line.\n\nEach pixel shows the clip as it was a moment ago, and how long ago is set by "
	"a delay map: top to bottom, left to right, out from a centre, round a clock face, by the clip's own brightness, "
	"or by drifting noise or bands. A still picture comes through unchanged; anything that moves is drawn at a "
	"different moment along the map, so a person walking past a camera leans, stretches and melts into ribbons. "
	"Depth is how long the map's far end waits, in seconds or beats. History is how much of the past is kept, and "
	"History Res how sharply.",
	"Delayline FFGL effect"// About
);

extern "C" const char* DelaylineBuildStamp()
{
	return "delayline " DELAYLINE_VERSION ", built " __DATE__ " " __TIME__;
}
