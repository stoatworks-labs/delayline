#include "Ring.h"

namespace delayline
{
bool Ring::Allocate( GLsizei w, GLsizei h, GLsizei n )
{
	Destroy();
	if( w <= 0 || h <= 0 || n <= 0 )
		return false;

	//Whatever is bound now is put back: this runs before the frame binds
	//anything, but a host is entitled to have something bound on unit 0.
	GLint previousTexture = 0, previousFramebuffer = 0;
	glGetIntegerv( GL_TEXTURE_BINDING_2D_ARRAY, &previousTexture );
	glGetIntegerv( GL_FRAMEBUFFER_BINDING, &previousFramebuffer );

	while( glGetError() != GL_NO_ERROR )
	{
	}

	glGenTextures( 1, &texture );
	glBindTexture( GL_TEXTURE_2D_ARRAY, texture );
	glTexImage3D( GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, w, h, n, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr );
	//Bilinear in space for a ring stored below Full; Full reads texel for
	//texel with texelFetch, which ignores the filter. Never across layers:
	//a texture array does not filter between them.
	glTexParameteri( GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
	glTexParameteri( GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
	glTexParameteri( GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
	glTexParameteri( GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
	glTexParameteri( GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_LEVEL, 0 );
	const bool allocated = glGetError() == GL_NO_ERROR;
	glBindTexture( GL_TEXTURE_2D_ARRAY, static_cast< GLuint >( previousTexture ) );

	if( allocated )
	{
		glGenFramebuffers( 1, &framebuffer );
		glBindFramebuffer( GL_FRAMEBUFFER, framebuffer );
		glFramebufferTextureLayer( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture, 0, 0 );
		const bool complete = glCheckFramebufferStatus( GL_FRAMEBUFFER ) == GL_FRAMEBUFFER_COMPLETE;
		glBindFramebuffer( GL_FRAMEBUFFER, static_cast< GLuint >( previousFramebuffer ) );
		if( complete )
		{
			width  = w;
			height = h;
			layers = n;
			return true;
		}
	}
	Destroy();
	return false;
}

void Ring::Destroy()
{
	if( framebuffer != 0 )
		glDeleteFramebuffers( 1, &framebuffer );
	if( texture != 0 )
		glDeleteTextures( 1, &texture );
	framebuffer = texture = 0;
	width = height = layers = 0;
}

void Ring::BindLayerForWriting( GLint layer )
{
	glBindFramebuffer( GL_FRAMEBUFFER, framebuffer );
	glFramebufferTextureLayer( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture, 0, layer );
	glViewport( 0, 0, width, height );
}

} // namespace delayline
