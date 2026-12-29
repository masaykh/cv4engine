/* shot_capture.h - PNG screenshots of the engine's own back buffer. */
#pragma once
#include <bgfx/bgfx.h>

namespace cv4engine {

/* Pass to bgfx::Init::callback before bgfx::init. */
bgfx::CallbackI* shotCallback();

/* Ask for the current frame to be written to `path` (PNG). The file appears
 * a frame or two later, once the GPU has handed the pixels back. */
void shotRequest(const char* path);

/* Screenshots written / failed since startup. */
int shotsWritten();
int shotsFailed();

} // namespace cv4engine
