#include <cstdio>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

#include "project_compiler.h"
#include "renderer.h"
#include "runtime_song.h"

namespace {

constexpr const char* USAGE =
    "Usage: nextdaw2wav [options] input.{daw,ndr} output.wav\n"
    "  --clock HZ       AY clock rate (default 1770000)\n"
    "  --ym             emulate YM2149 instead of AY-3-8910\n"
    "  --layout N       0 ABC, 1 ACB, 2 BAC, 3 BCA, 4 CBA, 5 CAB, 6 mono (default 0)\n"
    "  --rate 50|60     player frame rate (default 50)\n"
    "  --ndr            write the compiled runtime song (.NDR) instead of WAV\n";

std::vector<uint8_t> readFile(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        throw std::runtime_error("cannot open " + path);
    }
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

void writeFile(const std::string& path, const std::vector<uint8_t>& data) {
    std::ofstream file(path, std::ios::binary);
    file.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    if (!file) {
        throw std::runtime_error("cannot write " + path);
    }
}

int run(const std::vector<std::string>& arguments) {
    RenderOptions options;
    bool isCompileOnly = false;
    std::vector<std::string> paths;
    for (size_t i = 0; i < arguments.size(); i++) {
        const std::string& argument = arguments[i];
        const auto nextNumber = [&] { return i + 1 < arguments.size() ? std::atoi(arguments[++i].c_str()) : -1; };
        if (argument == "--clock") {
            options.clockRate = nextNumber();
        } else if (argument == "--ym") {
            options.isYm = true;
        } else if (argument == "--layout") {
            options.layout = nextNumber();
        } else if (argument == "--rate") {
            options.is60Hz = nextNumber() == 60;
        } else if (argument == "--ndr") {
            isCompileOnly = true;
        } else {
            paths.push_back(argument);
        }
    }
    constexpr int MAX_LAYOUT = 6;
    if (paths.size() != 2 || options.layout < 0 || options.layout > MAX_LAYOUT || options.clockRate <= 0) {
        std::fputs(USAGE, stderr);
        return EXIT_FAILURE;
    }

    const std::vector<uint8_t> data = readFile(paths[0]);
    const RuntimeSong song = isProject(data) ? compileProject(data) : loadRuntimeSong(data);
    if (isCompileOnly) {
        writeFile(paths[1], song.data);
        return EXIT_SUCCESS;
    }

    const double duration = renderToWav(song, options, paths[1]);
    const int centiseconds = static_cast<int>(duration * 100);
    std::printf("Title: %s\n", song.title.c_str());
    std::printf("Time: %d:%02d.%02d\n", centiseconds / 6000, centiseconds / 100 % 60, centiseconds % 100);
    return EXIT_SUCCESS;
}

}

int main(int argc, char** argv) {
    try {
        return run({argv + 1, argv + argc});
    } catch (const std::exception& exception) {
        std::fprintf(stderr, "Error: %s\n", exception.what());
        return EXIT_FAILURE;
    }
}
