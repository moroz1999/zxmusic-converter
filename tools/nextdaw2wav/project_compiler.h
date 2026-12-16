#pragma once

#include "runtime_song.h"

// Detects an editable NextDAW project (.DAW).
bool isProject(const std::vector<uint8_t>& data);

// Compiles a project to the runtime format the way the EXPORT command of the editor does.
RuntimeSong compileProject(const std::vector<uint8_t>& data);
