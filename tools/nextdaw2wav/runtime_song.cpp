#include "runtime_song.h"

#include <algorithm>
#include <cctype>
#include <stdexcept>

namespace {

constexpr uint16_t SUPPORTED_VERSION = 0x0145;
constexpr size_t TITLE_OFFSET = 25;
constexpr size_t TITLE_LENGTH = 15;

// The title is a project file name cut to 15 symbols, so its extension may be incomplete.
std::string removeExtension(const std::string& title) {
    const std::string extension = ".DAW";
    const size_t dot = title.rfind('.');
    if (dot == std::string::npos || title.size() - dot > extension.size()) {
        return title;
    }
    const bool isExtension = std::equal(title.begin() + static_cast<std::ptrdiff_t>(dot), title.end(), extension.begin(),
        [](unsigned char a, char b) { return std::toupper(a) == b; });
    return isExtension ? title.substr(0, dot) : title;
}

std::string readTitle(const RuntimeSong& song) {
    std::string title;
    for (size_t i = 0; i < TITLE_LENGTH; i++) {
        const uint8_t symbol = song.byteAt(song.headerOffset + TITLE_OFFSET + i);
        if (symbol < 0x20 || symbol > 0x7e) {
            break;
        }
        title += static_cast<char>(symbol);
    }
    return removeExtension(title);
}

int findContentEnd(const RuntimeSong& song) {
    int contentEnd = 0;
    for (int channel = 0; channel < RuntimeSong::CHANNEL_COUNT; channel++) {
        size_t entry = song.trackOffset(channel);
        while (song.byteAt(entry) != RuntimeSong::TRACK_END) {
            entry += RuntimeSong::TRACK_ENTRY_SIZE;
        }
        if (entry < song.data.size()) {
            contentEnd = std::max<int>(contentEnd, song.wordAt(entry + 3));
        }
    }
    return contentEnd;
}

}

RuntimeSong loadRuntimeSong(std::vector<uint8_t> data) {
    RuntimeSong song;
    song.data = std::move(data);
    if (song.wordAt(0) != SUPPORTED_VERSION) {
        throw std::runtime_error("not a NextDAW song or unsupported runtime version");
    }
    song.headerOffset = song.wordAt(6);
    if (song.headerOffset + TITLE_OFFSET > song.data.size()
        || song.byteAt(song.headerOffset + 6) != RuntimeSong::CHANNEL_COUNT) {
        throw std::runtime_error("corrupted NextDAW runtime song header");
    }
    if (song.tempo() == 0) {
        throw std::runtime_error("NextDAW song has no tempo");
    }
    song.title = readTitle(song);
    song.contentEndTick = findContentEnd(song);
    song.endTick = song.loopEndTick() > 0 ? song.loopEndTick() : song.contentEndTick;
    return song;
}
