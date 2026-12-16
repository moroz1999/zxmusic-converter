#pragma once

#include <string>

#include "runtime_song.h"

struct RenderOptions {
    double clockRate = 1770000;
    bool isYm = false;
    // Stereo layout index: ABC, ACB, BAC, BCA, CBA, CAB, mono
    int layout = 0;
    bool is60Hz = false;
};

// Renders the song to a 16-bit stereo WAV file and returns its duration in seconds.
double renderToWav(const RuntimeSong& song, const RenderOptions& options, const std::string& path);
