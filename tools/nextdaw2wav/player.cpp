#include "player.h"

#include <algorithm>
#include <cstdlib>

namespace {

enum PatchFlag : uint8_t {
    FLAG_AMPLITUDE_ARPEGGIO = 0x02,
    FLAG_PITCH_ARPEGGIO = 0x04,
    FLAG_NOISE_ARPEGGIO = 0x08,
    FLAG_VIBRATO = 0x10,
    FLAG_GLIDE = 0x20,
    FLAG_DELAY = 0x40,
    FLAG_HARDWARE_ENVELOPE = 0x80,
};

enum SyncFlag : uint8_t {
    SYNC_RETRIGGER = 0x01,
    SYNC_ARPEGGIO = 0x10,
    SYNC_ARPEGGIO_HARD = 0x20,
};

enum Command : uint8_t {
    COMMAND_END = 0x80,
    COMMAND_WAIT = 0x81,
    COMMAND_PATCH = 0x82,
    COMMAND_ADVANCE = 0x83,
    COMMAND_NEXT_BLOCK = 0x84,
};

// Volume bits: 0-3 - level, 4 - hardware envelope, 5 - tone is off.
constexpr uint8_t VOLUME_LEVEL = 0x0f;
constexpr uint8_t VOLUME_ENVELOPE = 0x10;
constexpr uint8_t VOLUME_TONE_OFF = 0x20;
constexpr uint8_t VELOCITY_LEGATO = 0x10;
constexpr uint8_t NOISE_OFF = 0x40;
constexpr uint8_t ARPEGGIO_CENTER = 0x40;
constexpr uint16_t MAX_LEVEL = 0x0fff;
constexpr uint16_t ADVANCE_TICKS = 192;
constexpr uint8_t INITIAL_RELEASE_TIME = 0x18;
constexpr int REGISTER_NOISE = 6;
constexpr int REGISTER_MIXER = 7;
constexpr int REGISTER_VOLUME = 8;
constexpr int REGISTER_ENVELOPE = 11;
constexpr int REGISTER_SHAPE = 13;

constexpr uint16_t TONE_PERIODS[] = {
    6689, 6313, 5959, 5625, 5309, 5011, 4730, 4464, 4214, 3977, 3754, 3543, 3344, 3157, 2980, 2812, 2654, 2505,
    2365, 2232, 2107, 1989, 1877, 1772, 1672, 1578, 1490, 1406, 1327, 1253, 1182, 1116, 1053, 994, 939, 886, 836,
    789, 745, 703, 664, 626, 591, 558, 527, 497, 469, 443, 418, 395, 372, 352, 332, 313, 296, 279, 263, 249, 235,
    221, 209, 197, 186, 176, 166, 157, 148, 140, 132, 124, 117, 111, 105, 99, 93, 88, 83, 78, 74, 70, 66, 62, 59,
    55, 52, 49, 47, 44, 41, 39, 37, 35, 33, 31, 29, 28, 26, 25, 23, 22, 21, 20, 18, 17, 16, 16, 15, 14, 13, 12,
    12, 11, 10, 10, 9, 9, 8, 8, 7, 7, 7,
};

// Level change per frame: {50 Hz, 60 Hz}
constexpr int16_t ATTACK_STEPS[][2] = {
    {4095, 3412}, {1365, 1137}, {819, 682}, {511, 426}, {341, 284}, {255, 213}, {195, 162}, {151, 126},
    {117, 97}, {81, 68}, {54, 45}, {40, 34}, {27, 22}, {20, 17}, {13, 11}, {10, 8},
};
constexpr int16_t DECAY_STEPS[][2] = {
    {-4095, -3412}, {-1023, -853}, {-511, -426}, {-341, -284}, {-273, -227}, {-204, -170}, {-163, -136}, {-127, -106},
    {-102, -85}, {-81, -68}, {-63, -52}, {-51, -42}, {-40, -34}, {-20, -17}, {-13, -11}, {-10, -8},
};

constexpr uint16_t GLIDE_STEPS[] = {
    0, 4096, 2048, 1365, 1024, 819, 682, 585, 512, 455, 409, 372, 341, 315, 292, 273, 256, 240, 227, 215, 204,
    195, 186, 178, 170, 163, 157, 151, 146, 141, 136, 132, 128, 124, 120, 117, 113, 110, 107, 105, 102, 99, 97,
    95, 93, 91, 89, 87, 85, 83, 81, 80, 78, 77, 75, 74, 73, 71, 70, 69, 68, 67, 66, 65, 64,
};
constexpr uint8_t GLIDE_INTERVAL_FACTORS[] = {
    255, 128, 85, 64, 51, 42, 36, 32, 28, 25, 23, 21, 19, 18, 17, 16, 15, 14, 13, 12, 12, 11, 11, 10, 10, 9, 9, 9,
    8, 8, 8, 8, 7, 7, 7, 7, 6, 6, 6, 6, 6, 6, 5, 5, 5, 5, 5, 5, 5, 5, 5, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4,
};

constexpr int SECOND_OSCILLATOR_TYPES = 6;
constexpr int8_t SECOND_OSCILLATOR_CHANNELS[RuntimeSong::CHANNEL_COUNT][SECOND_OSCILLATOR_TYPES] = {
    {1, 2, 3, 3, 1, 2}, {2, 3, 4, 3, 4, 2}, {3, 4, 5, 3, 4, 5}, {4, 5, 6, 6, 4, 5}, {5, 6, 7, 6, 7, 5},
    {6, 7, 8, 6, 7, 8}, {7, 8, 0, 0, 7, 8}, {8, 0, 1, 0, 1, 8}, {0, 1, 2, 0, 1, 2},
};

template <typename T, size_t N>
constexpr T clampedItem(const T (&table)[N], size_t index) {
    return table[std::min(index, N - 1)];
}

constexpr uint8_t multiplyLevels(int first, int second) {
    return static_cast<uint8_t>((first * second + 15) >> 4 & 0x0f);
}

constexpr uint16_t calculateTempoDivider(uint8_t tempo, bool is60Hz) {
    return static_cast<uint16_t>((tempo << 8) / (is60Hz ? 150 : 125));
}

}

Player::Player(const RuntimeSong& song, bool is60Hz)
    : song(song), rateIndex(is60Hz ? 1 : 0), tempoDivider(calculateTempoDivider(song.tempo(), is60Hz)) {
    for (int i = 0; i < RuntimeSong::CHANNEL_COUNT; i++) {
        channels[i].trackEntry = song.trackOffset(i);
        initSequencer(channels[i]);
    }
    for (Chip& chip : chips) {
        constexpr uint8_t ALL_OFF = 0x3f;
        constexpr uint8_t SHAPE_UNDEFINED = 0xff;
        chip.registers[REGISTER_MIXER] = ALL_OFF;
        chip.registers[REGISTER_SHAPE] = SHAPE_UNDEFINED;
    }
}

void Player::update() {
    if (!isStopped) {
        positionFraction += tempoDivider;
        position += positionFraction >> 8;
        positionFraction &= 0xff;
        if (position >= song.endTick) {
            stop();
        }
    }
    if (!isStopped) {
        for (Channel& channel : channels) {
            updateSequencer(channel);
        }
    }
    for (Channel& channel : channels) {
        updateVoice(channel);
    }
    for (Channel& channel : channels) {
        updateDelay(channel);
    }
    for (int chip = CHIP_COUNT - 1; chip >= 0; chip--) {
        updateChip(chip);
    }
}

void Player::stop() {
    isStopped = true;
    for (Channel& channel : channels) {
        releaseNote(channel);
    }
}

bool Player::isSilent() const {
    return std::all_of(channels.begin(), channels.end(), [](const Channel& channel) {
        return channel.volume == 0
            && std::all_of(channel.delayLine.steps.begin(), channel.delayLine.steps.end(),
                [](const DelayStep& step) { return step.volume == 0; });
    });
}

Player::Patch Player::readPatch(uint16_t offset) const {
    const auto byteAt = [&](int field) { return song.byteAt(offset + field); };
    const auto wordAt = [&](int field) { return song.wordAt(offset + field); };
    return {
        .attackDecay = byteAt(0),
        .sustainRelease = byteAt(1),
        .vibratoDelay = byteAt(2),
        .vibratoSteps = byteAt(3),
        .vibratoDepth = byteAt(4),
        .vibratoRamp = byteAt(5),
        .amplitudeSpeed = byteAt(6),
        .amplitudeOffset = wordAt(7),
        .pitchSpeed = byteAt(9),
        .pitchOffset = wordAt(10),
        .noiseSpeed = byteAt(12),
        .noiseOffset = wordAt(13),
        .delayLevels = byteAt(15),
        .delayTime = byteAt(16),
        .delayDetune = byteAt(17),
        .glideType = byteAt(18),
        .glideSpeed = byteAt(19),
        .semitone = byteAt(20),
        .delayOctave = byteAt(21),
        .fineTune = byteAt(22),
        .envelopeShape = byteAt(23),
        .syncFlags = byteAt(24),
        .flags = byteAt(25),
        .secondOscillator = byteAt(26),
    };
}

void Player::initSequencer(Channel& channel) const {
    channel.isTrackEnded = song.byteAt(channel.trackEntry) == RuntimeSong::TRACK_END;
    if (!channel.isTrackEnded) {
        selectSequence(channel);
    }
}

void Player::selectSequence(Channel& channel) const {
    channel.sequenceBlock = song.byteAt(channel.trackEntry) * RuntimeSong::BLOCK_SIZE;
    channel.sequencePosition = channel.sequenceBlock + song.wordAt(channel.trackEntry + 1);
    channel.sequenceTime = song.wordAt(channel.trackEntry + 3);
}

void Player::updateSequencer(Channel& channel) {
    if (position >= channel.noteEndTick) {
        releaseNote(channel);
    }
    if (channel.isTrackEnded) {
        return;
    }
    const uint16_t nextEntryTime = song.wordAt(channel.trackEntry + RuntimeSong::TRACK_ENTRY_SIZE + 3);
    if (position >= nextEntryTime) {
        channel.trackEntry += RuntimeSong::TRACK_ENTRY_SIZE;
        channel.isTrackEnded = song.byteAt(channel.trackEntry) == RuntimeSong::TRACK_END;
        if (channel.isTrackEnded) {
            return;
        }
        selectSequence(channel);
    }
    runSequence(channel);
}

void Player::runSequence(Channel& channel) {
    const uint8_t eventTime = song.byteAt(channel.sequencePosition);
    const uint8_t sequenceTick = static_cast<uint8_t>(position - channel.sequenceTime);
    if (eventTime > sequenceTick) {
        return;
    }

    const uint16_t eventTick = channel.sequenceTime + eventTime;
    size_t cursor = channel.sequencePosition + 1;
    // A valid sequence has only a few commands per event, the limit protects from corrupted files.
    constexpr int MAX_COMMANDS = 16;
    for (int i = 0; i < MAX_COMMANDS; i++) {
        const uint8_t command = song.byteAt(cursor++);
        if (command < COMMAND_END) {
            const uint8_t note = command + song.byteAt(channel.trackEntry + 5);
            channel.noteEndTick = eventTick + song.byteAt(cursor);
            const uint8_t velocity = song.byteAt(cursor + 1);
            channel.sequencePosition = cursor + 2;
            selectPatch(channel, channel.nextPatchOffset);
            startNote(channel, note, velocity);
            return;
        }
        switch (command) {
            case COMMAND_WAIT:
                channel.sequencePosition = cursor;
                return;
            case COMMAND_PATCH:
                channel.nextPatchOffset = song.wordAt(cursor);
                cursor += 2;
                break;
            case COMMAND_ADVANCE:
                channel.sequenceTime += ADVANCE_TICKS;
                break;
            case COMMAND_NEXT_BLOCK:
                channel.sequenceBlock = song.byteAt(cursor) * RuntimeSong::BLOCK_SIZE;
                cursor = channel.sequenceBlock + song.wordAt(cursor + 1);
                break;
            default:
                return;
        }
    }
}

void Player::selectPatch(Channel& channel, uint16_t patchOffset) {
    channel.isSamePatch = channel.patchOffset == patchOffset;
    if (channel.isSamePatch) {
        return;
    }
    channel.releaseTime = INITIAL_RELEASE_TIME;
    channel.patchOffset = patchOffset;
    channel.patch = readPatch(patchOffset);

    const auto channelIndex = &channel - channels.data();
    const uint8_t oscillator = channel.patch.secondOscillator;
    channel.delayTarget = oscillator < SECOND_OSCILLATOR_TYPES
        ? SECOND_OSCILLATOR_CHANNELS[channelIndex][oscillator]
        : -1;
}

void Player::startNote(Channel& channel, uint8_t note, uint8_t velocity) {
    const Patch& patch = channel.patch;
    channel.velocity = velocity;
    channel.targetNote = note;
    if (channel.releaseTime != 0) {
        channel.note = static_cast<uint16_t>(note << 8 | (channel.note & 0xff));
    } else {
        channel.previousNote = channel.note >> 8;
    }

    const bool isLegato = (patch.syncFlags & SYNC_RETRIGGER) == 0
        && (channel.isSamePatch || (velocity & VELOCITY_LEGATO) != 0);
    if (!isLegato) {
        channel.level = 0;
    }
    const bool isReleased = channel.state == EnvelopeState::RELEASE || channel.state == EnvelopeState::OFF;
    if (!isLegato || isReleased) {
        channel.state = EnvelopeState::ATTACK;
        channel.vibrato = {
            .counter = patch.vibratoDelay,
            .nextCounter = static_cast<uint8_t>(static_cast<int8_t>(patch.vibratoSteps + 1) >> 1),
            .steps = patch.vibratoSteps,
            .ramp = patch.vibratoRamp,
            .depth = patch.vibratoDepth,
        };
    }

    channel.amplitudeStep = 0;
    channel.amplitudeCounter = patch.amplitudeSpeed;
    channel.noiseStep = 0;
    channel.noiseCounter = patch.noiseSpeed;
    channel.pitchPosition = patch.pitchOffset;
    channel.pitchCounter = patch.pitchSpeed + 1;
    channel.releaseTime = 0;
}

void Player::releaseNote(Channel& channel) const {
    if (channel.state == EnvelopeState::OFF) {
        return;
    }
    channel.state = EnvelopeState::RELEASE;
    channel.releaseTime = 0;
    constexpr uint16_t NEVER = 0x8000;
    channel.noteEndTick = NEVER | (channel.noteEndTick & 0xff);
}

void Player::updateVoice(Channel& channel) {
    channel.isEcho = false;
    channel.arpeggioNote = 0;
    channel.noise = NOISE_OFF;
    if (!updateEnvelope(channel)) {
        channel.volume = 0;
        return;
    }

    const uint8_t flags = channel.patch.flags;
    channel.volume = multiplyLevels(channel.level >> 8 & 0x0f, channel.velocity & 0x0f);
    if ((flags & FLAG_AMPLITUDE_ARPEGGIO) != 0) {
        updateAmplitudeArpeggio(channel);
    }
    if ((flags & FLAG_PITCH_ARPEGGIO) != 0) {
        updatePitchArpeggio(channel);
    }
    updateGlide(channel);
    channel.period = calculatePeriod(channel);
    if ((flags & FLAG_VIBRATO) != 0) {
        updateVibrato(channel);
    }
    if ((channel.volume & VOLUME_LEVEL) != 0 && (flags & FLAG_NOISE_ARPEGGIO) != 0) {
        updateNoiseArpeggio(channel);
    }
    if ((flags & FLAG_DELAY) != 0 && channel.delayTarget >= 0) {
        sendDelay(channel);
    }
}

void Player::countReleaseTime(Channel& channel) {
    channel.releaseTime++;
    if (channel.releaseTime == 0) {
        channel.releaseTime = INITIAL_RELEASE_TIME;
    }
}

// Returns false when the voice is off.
bool Player::updateEnvelope(Channel& channel) const {
    const Patch& patch = channel.patch;
    switch (channel.state) {
        case EnvelopeState::ATTACK:
            channel.level += ATTACK_STEPS[patch.attackDecay & 0x0f][rateIndex];
            if (channel.level > MAX_LEVEL) {
                channel.level = MAX_LEVEL;
                channel.state = EnvelopeState::DECAY;
            }
            return true;
        case EnvelopeState::DECAY: {
            const int sustain = (patch.sustainRelease & 0x0f) << 8;
            const int level = channel.level + DECAY_STEPS[patch.attackDecay >> 4][rateIndex];
            if (level >= sustain) {
                channel.level = static_cast<uint16_t>(level);
            } else {
                channel.level = static_cast<uint16_t>(sustain);
                channel.state = EnvelopeState::SUSTAIN;
            }
            return true;
        }
        case EnvelopeState::SUSTAIN:
            return true;
        case EnvelopeState::RELEASE: {
            countReleaseTime(channel);
            const int level = channel.level + DECAY_STEPS[patch.sustainRelease >> 4][rateIndex];
            channel.level = static_cast<uint16_t>(std::max(level, 0));
            if (level < 0) {
                channel.state = EnvelopeState::OFF;
            }
            return true;
        }
        case EnvelopeState::OFF:
            countReleaseTime(channel);
            return false;
    }
    return false;
}

void Player::updateAmplitudeArpeggio(Channel& channel) const {
    const Patch& patch = channel.patch;
    const uint8_t loopStart = song.byteAt(patch.amplitudeOffset);
    const uint8_t loopEnd = song.byteAt(patch.amplitudeOffset + 1);
    const uint8_t step = channel.amplitudeStep;
    const uint8_t levels = song.byteAt(patch.amplitudeOffset + 2 + step / 2);
    const uint8_t level = step % 2 == 0 ? levels & 0x0f : levels >> 4;
    const uint8_t switches = song.byteAt(patch.noiseOffset + 2 + step) & 0xe0;

    channel.amplitudeCounter--;
    if (channel.amplitudeCounter == 0) {
        channel.amplitudeStep = step == loopEnd ? loopStart : step + 1;
        channel.amplitudeCounter = patch.amplitudeSpeed;
    }
    channel.volume = switches | multiplyLevels(level, channel.volume);
}

void Player::updatePitchArpeggio(Channel& channel) const {
    const Patch& patch = channel.patch;
    channel.pitchCounter--;
    if (channel.pitchCounter == 0) {
        const bool isReleased = channel.state == EnvelopeState::RELEASE || channel.state == EnvelopeState::OFF;
        if (!isReleased && (patch.syncFlags & SYNC_ARPEGGIO) != 0) {
            if ((patch.syncFlags & SYNC_ARPEGGIO_HARD) != 0) {
                channel.level = 0;
            }
            channel.state = EnvelopeState::ATTACK;
        }
        channel.pitchPosition++;
        const uint8_t step = song.byteAt(channel.pitchPosition);
        if ((step & 0x80) != 0) {
            channel.pitchPosition += static_cast<int8_t>(step);
        }
        channel.pitchCounter = patch.pitchSpeed;
    }
    channel.arpeggioNote = song.byteAt(channel.pitchPosition) - ARPEGGIO_CENTER;
}

void Player::updateGlide(Channel& channel) const {
    const Patch& patch = channel.patch;
    const uint16_t target = static_cast<uint16_t>(static_cast<uint8_t>(channel.targetNote + channel.arpeggioNote) << 8);
    if ((patch.flags & FLAG_GLIDE) == 0) {
        channel.note = target;
        return;
    }

    constexpr uint8_t TYPE_CONSTANT_RATE = 1;
    constexpr uint8_t TYPE_CONSTANT_TIME = 2;
    int step = 0;
    if (patch.glideType == TYPE_CONSTANT_RATE) {
        step = clampedItem(GLIDE_STEPS, (patch.glideSpeed & 0x7f) + 1);
    } else if (patch.glideType == TYPE_CONSTANT_TIME) {
        const int factor = clampedItem(GLIDE_INTERVAL_FACTORS, patch.glideSpeed);
        const int interval = std::abs(channel.targetNote - channel.previousNote);
        if (interval != 0) {
            step = interval * factor;
        } else {
            // The original player leaves the upper byte of the last used table address in the step.
            constexpr int SONG_ADDRESS = 0x4000;
            const bool isArpeggioUsed = (patch.flags & FLAG_PITCH_ARPEGGIO) != 0;
            step = factor | (isArpeggioUsed ? (SONG_ADDRESS + channel.pitchPosition) & 0xff00 : 0);
        }
    } else {
        step = clampedItem(GLIDE_STEPS, patch.glideSpeed & 0x7f) & 0xfff0;
    }

    if (channel.note < target) {
        channel.note = static_cast<uint16_t>(std::min<int>(channel.note + step, target));
    } else if (channel.note > target) {
        channel.note = static_cast<uint16_t>(std::max<int>(channel.note - step, target));
    }
}

uint16_t Player::calculatePeriod(const Channel& channel) const {
    const Patch& patch = channel.patch;
    const uint8_t note = (channel.note >> 8) + patch.semitone;
    uint16_t period = clampedItem(TONE_PERIODS, note);
    // Quantized glide types play whole semitones only.
    const bool isQuantized = patch.glideType == 3 || patch.glideType == 5;
    if (!isQuantized) {
        const uint8_t interval = static_cast<uint8_t>(period - clampedItem(TONE_PERIODS, note + 1));
        period -= interval * (channel.note & 0xff) >> 8;
    }
    return period - static_cast<int8_t>(patch.fineTune);
}

void Player::updateVibrato(Channel& channel) const {
    Vibrato& vibrato = channel.vibrato;
    const bool isStepFinished = vibrato.counter == 0;
    vibrato.counter--;
    if (isStepFinished) {
        vibrato.counter = vibrato.nextCounter;
        vibrato.nextCounter = vibrato.steps;
        if (vibrato.ramp > 0) {
            vibrato.ramp--;
            if ((vibrato.step & 0x8000) == 0) {
                vibrato.step += vibrato.depth;
            }
        }
        vibrato.step = -vibrato.step;
    }
    vibrato.offset += vibrato.step;
    channel.period += static_cast<int16_t>(vibrato.offset) >> 4;
}

void Player::updateNoiseArpeggio(Channel& channel) const {
    const Patch& patch = channel.patch;
    const uint8_t loopStart = song.byteAt(patch.noiseOffset);
    const uint8_t length = song.byteAt(patch.noiseOffset + 1);
    channel.noise = song.byteAt(patch.noiseOffset + 2 + channel.noiseStep);
    channel.noiseCounter--;
    if (channel.noiseCounter == 0) {
        channel.noiseStep++;
        if (channel.noiseStep == length) {
            channel.noiseStep = loopStart;
        }
        channel.noiseCounter = patch.noiseSpeed;
    }
}

void Player::sendDelay(Channel& channel) {
    const Patch& patch = channel.patch;
    DelayLine& line = channels[channel.delayTarget].delayLine;
    line.decay = 0x0f - (patch.delayLevels >> 4);
    line.time = patch.delayTime;

    DelayStep& step = line.steps[(line.time + line.position) % DelayLine::LENGTH];
    const bool isToneOff = (channel.volume & VOLUME_TONE_OFF) != 0;
    step.volume = multiplyLevels(isToneOff ? 0 : channel.volume & VOLUME_LEVEL, patch.delayLevels & 0x0f);

    const int8_t octave = static_cast<int8_t>(patch.delayOctave);
    uint16_t period = channel.period;
    if (octave > 0) {
        period = octave < 16 ? period >> octave : 0;
    } else if (octave < 0) {
        period = octave > -16 ? static_cast<uint16_t>(period << -octave) : 0;
    }
    step.period = period + static_cast<int8_t>(-patch.delayDetune);
}

void Player::updateDelay(Channel& channel) {
    DelayLine& line = channel.delayLine;
    const int readIndex = line.position % DelayLine::LENGTH;
    line.position++;
    DelayStep& output = line.steps[readIndex];
    DelayStep& feedback = line.steps[(readIndex + line.time) % DelayLine::LENGTH];

    const uint8_t volume = output.volume;
    const int echoVolume = std::max(volume - line.decay, 0);
    feedback.volume = static_cast<uint8_t>(std::min(echoVolume + feedback.volume, 0x0f));
    output.volume = 0;

    if (channel.volume == 0 && volume != 0) {
        channel.isEcho = true;
        channel.volume = volume;
        channel.period = output.period;
    }
}

void Player::updateChip(int chipIndex) {
    constexpr int CHANNELS_PER_CHIP = 3;
    constexpr int CHIP_OFF_SHIFT = 3;
    constexpr uint8_t ALL_NOISE_OFF = 0x38;

    const bool isChipOff = (song.ayConfig() >> CHIP_OFF_SHIFT >> chipIndex & 1) != 0;
    if (isChipOff) {
        return;
    }

    Chip& chip = chips[chipIndex];
    AyRegisters registers = chip.registers;
    registers[REGISTER_MIXER] = ALL_NOISE_OFF;
    for (int i = 0; i < CHANNELS_PER_CHIP; i++) {
        Channel& channel = channels[chipIndex * CHANNELS_PER_CHIP + i];
        const bool isEnvelopeUsed = (channel.patch.flags & FLAG_HARDWARE_ENVELOPE) != 0 && channel.patchOffset != 0
            && channel.level >> 8 != 0 && (channel.volume & VOLUME_TONE_OFF) == 0;
        if (isEnvelopeUsed) {
            applyHardwareEnvelope(channel, registers);
        }
        registers[i * 2] = channel.period & 0xff;
        registers[i * 2 + 1] = channel.period >> 8;
        if (!channel.isEcho && (channel.volume & VOLUME_TONE_OFF) != 0) {
            registers[REGISTER_MIXER] |= 1 << i;
        }
        registers[REGISTER_VOLUME + i] = channel.volume;
        if ((channel.noise & NOISE_OFF) == 0) {
            registers[REGISTER_NOISE] = channel.noise;
            registers[REGISTER_MIXER] &= ~(1 << (i + CHIP_OFF_SHIFT));
        }
    }
    chip.isEnvelopeRestarted = registers[REGISTER_SHAPE] != chip.registers[REGISTER_SHAPE];
    chip.registers = registers;
}

void Player::applyHardwareEnvelope(Channel& channel, AyRegisters& registers) const {
    constexpr uint8_t MAX_OCTAVE = 7;
    constexpr uint8_t ALIGN_TONE = 0x80;
    const uint8_t shape = channel.patch.envelopeShape;
    const int octave = MAX_OCTAVE - (shape >> 4 & MAX_OCTAVE);
    const uint16_t period = channel.period >> octave;

    channel.volume = VOLUME_ENVELOPE;
    registers[REGISTER_SHAPE] = shape;
    registers[REGISTER_ENVELOPE] = period & 0xff;
    registers[REGISTER_ENVELOPE + 1] = period >> 8;
    if ((shape & ALIGN_TONE) != 0) {
        channel.period = static_cast<uint16_t>(period << octave);
    }
}
