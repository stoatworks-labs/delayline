#pragma once

#include <FFGLSDK.h>

namespace delayline
{
/**
    The ring of past frames: one GL_TEXTURE_2D_ARRAY, RGBA8, a layer a frame.

    A texture array rather than an atlas or a row of separate textures:
    GL 4.1 core has them, Apple's limit is 2048 layers (queried, not
    assumed), one sampler reaches every frame, and the shader picks a layer
    with an integer -- no atlas arithmetic, no bleeding between tiles under
    a bilinear read. One framebuffer is re-pointed at whichever layer is
    being written with glFramebufferTextureLayer.

    It never allocates through FFGLFBO, so none of the SDK's buffer traps
    reach it (the colour-texture leak, the depth buffer it attaches to
    everything); and it never binds anything inside a Scoped* helper, which
    clears to 0 on exit rather than restoring. Allocate() is called before
    the frame binds anything (the fleet's rule), and leaves the texture unit
    and framebuffer as it found them.

    A freshly allocated array is whatever memory the driver handed back: the
    plugin primes every layer before anything reads it.
*/
class Ring
{
public:
	/// (Re)allocate at this size and layer count. False if the driver
	/// refused: GL_OUT_OF_MEMORY or an incomplete framebuffer.
	bool Allocate( GLsizei width, GLsizei height, GLsizei layers );
	void Destroy();

	/// Bind the framebuffer to `layer` and set the viewport to the ring's
	/// size. The caller rebinds the host's framebuffer afterwards.
	void BindLayerForWriting( GLint layer );

	bool IsValid() const
	{
		return texture != 0 && framebuffer != 0;
	}
	GLuint Texture() const
	{
		return texture;
	}
	GLsizei Width() const
	{
		return width;
	}
	GLsizei Height() const
	{
		return height;
	}
	GLsizei Layers() const
	{
		return layers;
	}

private:
	GLuint texture     = 0;
	GLuint framebuffer = 0;
	GLsizei width      = 0;
	GLsizei height     = 0;
	GLsizei layers     = 0;
};

} // namespace delayline
