#pragma once

namespace bedrocktools::core::gamehooks {

using FrameCallback = void (*)();

// Hooks ClientInstance::update (to capture the client) and eglSwapBuffers (frame tick).
bool install(FrameCallback onFrame);
void* clientInstance();

}
