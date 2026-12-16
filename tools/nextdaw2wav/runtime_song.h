#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// NextDAW runtime song (.NDR): a sequence of 8 KiB blocks.
// Block 0 holds patches, tracks and the song header, the following blocks hold note sequences.
struct RuntimeSong {
    static constexpr size_t BLOCK_SIZE = 0x2000;
    static constexpr int CHANNEL_COUNT = 9;
    static constexpr int TICKS_PER_BAR = 96;
    static constexpr size_t TRACK_ENTRY_SIZE = 6;
    static constexpr uint8_t TRACK_END = 0xff;

    std::vector<uint8_t> data;
    size_t headerOffset = 0;
    std::string title;
    // Tick where rendering stops: the loop point of an exported song or the end of a project.
    int endTick = 0;
    // Tick where the last sequence of the longest track ends.
    int contentEndTick = 0;

    uint8_t byteAt(size_t offset) const { return offset < data.size() ? data[offset] : 0xff; }
    uint16_t wordAt(size_t offset) const { return static_cast<uint16_t>(byteAt(offset) | byteAt(offset + 1) << 8); }

    uint8_t ayConfig() const { return byteAt(headerOffset); }
    uint8_t tempo() const { return byteAt(headerOffset + 1); }
    int loopEndTick() const { return wordAt(headerOffset + 4); }
    size_t trackOffset(int channel) const { return wordAt(headerOffset + 7 + 2 * channel); }
};

RuntimeSong loadRuntimeSong(std::vector<uint8_t> data);
