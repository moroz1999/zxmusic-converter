#include "project_compiler.h"

#include <algorithm>
#include <array>
#include <map>
#include <stdexcept>
#include <string>

namespace {

constexpr int PATCH_COUNT = 64;
constexpr int TABLE_LENGTH = 16;
constexpr int TICKS_PER_LOOP_UNIT = 6;
constexpr int MAX_BLOCKS = 8;
constexpr uint16_t LATEST_VERSION = 0x0146;
const std::string SIGNATURE = "NextDAW ";

enum PatchFlag : uint8_t {
    FLAG_RETRIGGER = 0x01,
    FLAG_AMPLITUDE_ARPEGGIO = 0x02,
    FLAG_PITCH_ARPEGGIO = 0x04,
    FLAG_NOISE_ARPEGGIO = 0x08,
    FLAG_VIBRATO = 0x10,
    FLAG_GLIDE = 0x20,
    FLAG_DELAY = 0x40,
};

using Table = std::array<uint8_t, TABLE_LENGTH>;

struct Arpeggio {
    Table steps{};
    uint8_t loopStart = 0;
    uint8_t loopEnd = 0;
    uint8_t sync = 0;
    uint8_t speed = 0;
};

struct Patch {
    uint8_t attack, decay, sustain, release;
    uint8_t vibratoDelay, vibratoSteps, vibratoDepth, vibratoRamp;
    uint8_t delayVolume, delayFeedback, delayTime, delayDetune;
    uint8_t glideType, glideSpeed;
    uint8_t semitone, delayOctave, fineTune;
    uint8_t flags, envelopeShape, envelopeOctave;
    Arpeggio pitch, amplitude, noise;
    uint8_t secondOscillator;
};

struct Note {
    uint8_t pitch;
    uint16_t time;
    uint8_t duration;
    uint8_t velocity;
    uint8_t patch;
};

struct Sequence {
    uint8_t bars;
    uint8_t patch;
    std::vector<Note> notes;

    int duration() const { return (bars + 1) * RuntimeSong::TICKS_PER_BAR; }
};

struct Clip {
    uint8_t bar;
    uint8_t transpose;
    uint16_t sequence;
};

struct Project {
    std::vector<Patch> patches;
    std::vector<Sequence> sequences;
    std::array<std::vector<Clip>, RuntimeSong::CHANNEL_COUNT> tracks;
    uint8_t tempo = 125;
    uint8_t ayConfig = 0;
    uint16_t loopStart = 0;
    uint16_t loopEnd = 0;
};

class ProjectReader {
public:
    explicit ProjectReader(const std::vector<uint8_t>& data) : data(data) {}

    Project read() {
        Project project;
        expect(SIGNATURE);
        version = readWord();
        if (version > LATEST_VERSION) {
            throw std::runtime_error("unsupported NextDAW project version");
        }
        expect("PATC");
        const int patchCount = readByte();
        for (int i = 0; i < patchCount; i++) {
            project.patches.push_back(readPatch());
        }
        if (patchCount > PATCH_COUNT) {
            throw std::runtime_error("corrupted NextDAW project: too many patches");
        }
        project.patches.resize(PATCH_COUNT);
        expect("SEQ ");
        const int sequenceCount = readWord();
        for (int i = 0; i < sequenceCount; i++) {
            project.sequences.push_back(readSequence());
        }
        for (auto& track : project.tracks) {
            track = readTrack(sequenceCount);
        }
        if (readTag() == "PRJS") {
            readSettings(project);
        }
        return project;
    }

private:
    const std::vector<uint8_t>& data;
    size_t position = 0;
    uint16_t version = 0;

    uint8_t readByte() {
        if (position >= data.size()) {
            throw std::runtime_error("unexpected end of NextDAW project");
        }
        return data[position++];
    }

    uint16_t readWord() {
        const uint8_t low = readByte();
        return static_cast<uint16_t>(low | readByte() << 8);
    }

    void skip(int count) {
        for (int i = 0; i < count; i++) {
            readByte();
        }
    }

    std::string readTag() {
        std::string tag;
        for (int i = 0; i < 4; i++) {
            tag += static_cast<char>(readByte());
        }
        return tag;
    }

    void expect(const std::string& text) {
        for (const char symbol : text) {
            if (readByte() != static_cast<uint8_t>(symbol)) {
                throw std::runtime_error("corrupted NextDAW project: " + text + " expected");
            }
        }
    }

    Table readTable() {
        Table table{};
        for (uint8_t& step : table) {
            step = readByte();
        }
        return table;
    }

    Patch readPatch() {
        Patch patch{};
        for (uint8_t* field : {&patch.attack, &patch.decay, &patch.sustain, &patch.release,
                 &patch.vibratoDelay, &patch.vibratoSteps, &patch.vibratoDepth, &patch.vibratoRamp,
                 &patch.delayVolume, &patch.delayFeedback, &patch.delayTime, &patch.delayDetune,
                 &patch.glideType, &patch.glideSpeed, &patch.semitone, &patch.delayOctave}) {
            *field = readByte();
        }
        patch.fineTune = version >= 0x05 ? readByte() : 0;
        patch.flags = readByte();
        patch.envelopeShape = readByte();
        patch.envelopeOctave = readByte();

        patch.pitch.steps = readTable();
        patch.pitch.loopStart = readByte();
        patch.pitch.loopEnd = std::min<uint8_t>(readByte(), TABLE_LENGTH - 1);
        patch.pitch.sync = readByte();
        patch.pitch.speed = readByte();

        patch.amplitude.steps = readTable();
        patch.amplitude.loopStart = readByte();
        patch.amplitude.loopEnd = std::min<uint8_t>(readByte(), TABLE_LENGTH - 1);
        patch.amplitude.speed = readByte();

        patch.noise.steps = readTable();
        patch.noise.loopStart = readByte();
        patch.noise.loopEnd = std::min<uint8_t>(readByte(), TABLE_LENGTH - 1);
        patch.noise.speed = readByte();

        constexpr int NAME_LENGTH = 12;
        skip(NAME_LENGTH);
        if (version < 0x06) {
            deriveFlags(patch);
        }
        patch.secondOscillator = version >= 0x07 ? readByte() : 0;
        if (version < 0x0d) {
            patch.flags &= ~FLAG_RETRIGGER;
        }
        if (version < 0x0146) {
            patch.vibratoDepth = static_cast<uint8_t>(patch.vibratoDepth << 4);
        }
        return patch;
    }

    // Early projects had no power buttons: an effect was off when its values were neutral.
    static void deriveFlags(Patch& patch) {
        if (patch.amplitude.loopEnd == 0 && patch.amplitude.steps[0] == 0x0f) {
            patch.flags &= ~FLAG_AMPLITUDE_ARPEGGIO;
        }
        if (patch.pitch.loopEnd == 0 && patch.pitch.steps[0] == 0x40) {
            patch.flags &= ~FLAG_PITCH_ARPEGGIO;
        }
        if (patch.noise.loopEnd == 0 && patch.noise.steps[0] == 0) {
            patch.flags &= ~FLAG_NOISE_ARPEGGIO;
        } else {
            for (int i = 0; i <= patch.noise.loopEnd; i++) {
                if (patch.noise.steps[i] == 0) {
                    patch.noise.steps[i] = 0x80;
                }
            }
        }
        if (patch.vibratoDepth == 0) {
            patch.flags &= ~FLAG_VIBRATO;
        }
        if (patch.glideType == 0 || patch.glideSpeed == 0) {
            patch.flags &= ~FLAG_GLIDE;
        }
        if (patch.delayVolume == 0) {
            patch.flags &= ~FLAG_DELAY;
        }
    }

    Sequence readSequence() {
        constexpr int NAME_LENGTH = 8;
        Sequence sequence{};
        skip(NAME_LENGTH);
        sequence.bars = readByte();
        sequence.patch = readByte();
        const int noteCount = readByte();
        for (int i = 0; i < noteCount; i++) {
            Note note{};
            note.pitch = readByte();
            note.time = readWord();
            note.duration = readByte();
            note.velocity = readByte();
            note.patch = readByte();
            if (version < 0x0145) {
                note.velocity |= 0x10;
            }
            if (note.duration > 0) {
                sequence.notes.push_back(note);
            }
        }
        return sequence;
    }

    std::vector<Clip> readTrack(int sequenceCount) {
        constexpr int NAME_LENGTH = 12;
        std::vector<Clip> clips;
        expect("TRAC");
        skip(NAME_LENGTH + 1);
        const int clipCount = readByte();
        for (int i = 0; i < clipCount; i++) {
            Clip clip{};
            clip.bar = readByte();
            clip.transpose = readByte();
            skip(1);
            clip.sequence = readWord();
            if (clip.sequence >= sequenceCount) {
                throw std::runtime_error("corrupted NextDAW project: missing sequence");
            }
            clips.push_back(clip);
        }
        std::stable_sort(clips.begin(), clips.end(), [](const Clip& a, const Clip& b) { return a.bar < b.bar; });
        return clips;
    }

    void readSettings(Project& project) {
        skip(4);
        project.tempo = readByte();
        if (version <= 0x07) {
            constexpr uint8_t TEMPO_PRESETS[] = {94, 107, 125, 150, 187, 250};
            project.tempo = project.tempo < std::size(TEMPO_PRESETS) ? TEMPO_PRESETS[project.tempo] : 255;
        }
        skip(1);
        if (version >= 0x0a) {
            project.ayConfig = readByte();
        }
        if (version >= 0x0c) {
            skip(4);
            project.loopStart = readWord();
            project.loopEnd = readWord();
        }
    }
};

struct BlockPointer {
    uint8_t block;
    uint16_t offset;
};

class RuntimeWriter {
public:
    explicit RuntimeWriter(const Project& project) : project(project) {}

    std::vector<uint8_t> write() {
        constexpr int FILE_HEADER_SIZE = 8;
        output.assign(FILE_HEADER_SIZE, 0);
        for (const Patch& patch : project.patches) {
            writePatch(patch);
        }
        writeSequences();

        std::array<uint16_t, RuntimeSong::CHANNEL_COUNT> trackOffsets{};
        for (int channel = 0; channel < RuntimeSong::CHANNEL_COUNT; channel++) {
            trackOffsets[channel] = static_cast<uint16_t>(output.size());
            writeTrack(project.tracks[channel]);
        }

        const size_t headerOffset = output.size();
        addByte(project.ayConfig);
        addByte(project.tempo);
        addWord(project.loopStart * TICKS_PER_LOOP_UNIT);
        addWord(project.loopEnd * TICKS_PER_LOOP_UNIT);
        addByte(RuntimeSong::CHANNEL_COUNT);
        for (const uint16_t offset : trackOffsets) {
            addWord(offset);
        }
        constexpr int TITLE_LENGTH = 15;
        output.insert(output.end(), TITLE_LENGTH, 0);
        if (output.size() > RuntimeSong::BLOCK_SIZE) {
            throw std::runtime_error("NextDAW project is too big to compile");
        }

        const uint8_t header[] = {0x45, 0x01, PATCH_COUNT, 0, 0, 1,
            static_cast<uint8_t>(headerOffset), static_cast<uint8_t>(headerOffset >> 8)};
        std::copy(std::begin(header), std::end(header), output.begin());

        constexpr uint8_t PADDING = 0xea;
        output.resize(RuntimeSong::BLOCK_SIZE, PADDING);
        output.insert(output.end(), sequenceData.begin(), sequenceData.end());
        return std::move(output);
    }

private:
    enum Command : uint8_t {
        COMMAND_END = 0x80,
        COMMAND_WAIT = 0x81,
        COMMAND_PATCH = 0x82,
        COMMAND_ADVANCE = 0x83,
        COMMAND_NEXT_BLOCK = 0x84,
    };

    static constexpr int ADVANCE_TICKS = 192;
    static constexpr uint8_t DEFAULT_PATCH = 0x40;

    const Project& project;
    std::vector<uint8_t> output;
    std::array<uint16_t, PATCH_COUNT> patchOffsets{};
    int writtenPatches = 0;
    std::vector<uint8_t> sequenceData;
    std::map<uint16_t, BlockPointer> sequencePointers;

    void addByte(int value) { output.push_back(static_cast<uint8_t>(value)); }

    void addWord(int value) {
        addByte(value);
        addByte(value >> 8);
    }

    void writePatch(const Patch& patch) {
        const uint16_t pitchOffset = static_cast<uint16_t>(output.size());
        for (int i = 0; i <= patch.pitch.loopEnd; i++) {
            addByte(patch.pitch.steps[i]);
        }
        addByte(patch.pitch.loopStart - patch.pitch.loopEnd - 1);

        const uint16_t amplitudeOffset = static_cast<uint16_t>(output.size());
        addByte(patch.amplitude.loopStart);
        addByte(patch.amplitude.loopEnd);
        for (int i = 0; i <= patch.amplitude.loopEnd; i += 2) {
            addByte((patch.amplitude.steps[i] & 0x0f) | patch.amplitude.steps[i + 1] << 4);
        }

        const uint16_t noiseOffset = static_cast<uint16_t>(output.size());
        addByte(patch.noise.loopStart);
        addByte(patch.noise.loopEnd + 1);
        for (int i = 0; i < TABLE_LENGTH; i++) {
            const int noise = patch.noise.steps[i];
            const bool isNoiseOff = (noise & 0x80) != 0;
            const bool isToneOff = (patch.amplitude.steps[i] & 0x80) != 0;
            addByte((noise & 0x1f) | (isNoiseOff ? 0x40 : 0) | (isToneOff ? 0x20 : 0));
        }

        const bool isGlideUsed = (patch.flags & FLAG_GLIDE) != 0 && patch.glideType != 0 && patch.glideSpeed != 0;
        uint8_t flags = patch.flags;
        if (!isGlideUsed) {
            flags &= ~FLAG_GLIDE;
        }
        uint8_t syncFlags = 0;
        if (patch.pitch.sync == 1) {
            syncFlags = 0x10;
        } else if (patch.pitch.sync == 2) {
            syncFlags = 0x30;
        }

        patchOffsets[writtenPatches++] = static_cast<uint16_t>(output.size());
        addByte(patch.attack | patch.decay << 4);
        addByte(patch.sustain | patch.release << 4);
        addByte(patch.vibratoDelay);
        addByte(patch.vibratoSteps);
        addByte(patch.vibratoDepth);
        addByte(patch.vibratoRamp);
        addByte(patch.amplitude.speed);
        addWord(amplitudeOffset);
        addByte(patch.pitch.speed);
        addWord(pitchOffset);
        addByte(patch.noise.speed);
        addWord(noiseOffset);
        addByte(patch.delayVolume | patch.delayFeedback << 4);
        addByte(patch.delayTime);
        addByte(patch.delayDetune);
        addByte(isGlideUsed ? patch.glideType : 0);
        addByte(patch.glideSpeed);
        addByte(patch.semitone);
        addByte(patch.delayOctave);
        addByte(patch.fineTune);
        addByte(patch.envelopeShape | ((patch.envelopeOctave & 0x0f) ^ 0x07) << 4);
        addByte(syncFlags | (flags & FLAG_RETRIGGER));
        addByte(flags);
        addByte(patch.secondOscillator);
    }

    // Returns the position following the already written sequence data.
    BlockPointer currentPointer() const {
        return {static_cast<uint8_t>(1 + sequenceData.size() / RuntimeSong::BLOCK_SIZE),
            static_cast<uint16_t>(sequenceData.size() % RuntimeSong::BLOCK_SIZE)};
    }

    // Keeps a command inside one block: links to the next block when there is not enough space.
    void addCommand(std::initializer_list<int> bytes) {
        constexpr size_t RESERVED_SIZE = 7;
        const BlockPointer pointer = currentPointer();
        if (pointer.offset + bytes.size() + RESERVED_SIZE > RuntimeSong::BLOCK_SIZE) {
            const uint8_t nextBlock = pointer.block + 1;
            if (nextBlock >= MAX_BLOCKS) {
                throw std::runtime_error("NextDAW project is too big to compile");
            }
            sequenceData.insert(sequenceData.end(), {COMMAND_NEXT_BLOCK, nextBlock, 0, 0});
            constexpr uint8_t PADDING = 0xea;
            sequenceData.resize(pointer.block * RuntimeSong::BLOCK_SIZE, PADDING);
        }
        for (const int value : bytes) {
            sequenceData.push_back(static_cast<uint8_t>(value));
        }
    }

    void addPatchCommand(uint8_t patch) {
        const uint16_t offset = patchOffsets[patch % PATCH_COUNT];
        addCommand({COMMAND_PATCH, offset & 0xff, offset >> 8});
    }

    void writeSequences() {
        writeSequence({});
        for (const auto& track : project.tracks) {
            for (const Clip& clip : track) {
                if (!sequencePointers.contains(clip.sequence)) {
                    sequencePointers[clip.sequence] = currentPointer();
                    writeSequence(project.sequences[clip.sequence]);
                }
            }
        }
    }

    // The runtime plays one note per tick, so only the first of simultaneous notes is exported.
    static std::vector<Note> playableNotes(const Sequence& sequence) {
        std::vector<Note> notes = sequence.notes;
        std::stable_sort(notes.begin(), notes.end(), [](const Note& a, const Note& b) { return a.time < b.time; });
        notes.erase(
            std::unique(notes.begin(), notes.end(), [](const Note& a, const Note& b) { return a.time == b.time; }),
            notes.end());
        std::erase_if(notes, [&](const Note& note) { return note.time >= sequence.duration(); });
        return notes;
    }

    void writeSequence(const Sequence& sequence) {
        const std::vector<Note> notes = playableNotes(sequence);
        if (notes.empty()) {
            addCommand({0});
            addPatchCommand(sequence.patch);
            addCommand({COMMAND_END});
            return;
        }

        int baseTime = 0;
        int currentPatch = -1;
        for (const Note& note : notes) {
            int delta = note.time - baseTime;
            bool isTimeWritten = false;
            while (delta >= ADVANCE_TICKS) {
                addCommand({ADVANCE_TICKS});
                addCommand({COMMAND_ADVANCE});
                baseTime += ADVANCE_TICKS;
                delta -= ADVANCE_TICKS;
                if (delta == 0) {
                    isTimeWritten = true;
                } else {
                    addCommand({COMMAND_WAIT});
                }
            }
            if (!isTimeWritten) {
                addCommand({delta});
            }
            const int patch = note.patch >= DEFAULT_PATCH ? sequence.patch : note.patch;
            if (patch != currentPatch) {
                addPatchCommand(static_cast<uint8_t>(patch));
                currentPatch = patch;
            }
            addCommand({note.pitch, note.duration, note.velocity});
        }
        addCommand({0xff});
        addCommand({COMMAND_END});
    }

    void writeTrack(const std::vector<Clip>& clips) {
        if (!clips.empty() && clips.front().bar > 0) {
            addTrackEntry({1, 0}, 0, 0);
        }
        int endTime = 0;
        for (const Clip& clip : clips) {
            const int startTime = clip.bar * RuntimeSong::TICKS_PER_BAR;
            addTrackEntry(sequencePointers.at(clip.sequence), startTime, clip.transpose);
            endTime = startTime + project.sequences[clip.sequence].duration();
        }
        addTrackEntry({RuntimeSong::TRACK_END, 0xffff}, endTime, 0);
    }

    void addTrackEntry(BlockPointer pointer, int time, uint8_t transpose) {
        addByte(pointer.block);
        addWord(pointer.offset);
        addWord(time);
        addByte(transpose);
    }
};

}

bool isProject(const std::vector<uint8_t>& data) {
    return data.size() > SIGNATURE.size() && std::equal(SIGNATURE.begin(), SIGNATURE.end(), data.begin());
}

RuntimeSong compileProject(const std::vector<uint8_t>& data) {
    const Project project = ProjectReader(data).read();
    RuntimeSong song = loadRuntimeSong(RuntimeWriter(project).write());
    // The loop region of a project may be a work in progress, so it must not cut the arrangement.
    song.endTick = std::max(song.contentEndTick, song.loopEndTick());
    return song;
}
