#pragma once

#include <array>
#include <cstdint>

#include "runtime_song.h"

using AyRegisters = std::array<uint8_t, 14>;

// Frame-exact reimplementation of the NextDAW runtime player driving three AY chips.
class Player {
public:
    static constexpr int CHIP_COUNT = 3;

    Player(const RuntimeSong& song, bool is60Hz);

    // Calculates the next frame. After the end of the song all notes are released and only their tails are played.
    void update();

    bool isFinished() const { return isStopped; }
    bool isSilent() const;
    int tick() const { return position; }
    const AyRegisters& registers(int chip) const { return chips[chip].registers; }
    // The envelope generator restarts on every write, so the shape is written only when it changes.
    bool isEnvelopeRestarted(int chip) const { return chips[chip].isEnvelopeRestarted; }

private:
    enum class EnvelopeState { ATTACK, DECAY, SUSTAIN, RELEASE, OFF };

    struct Patch {
        uint8_t attackDecay, sustainRelease;
        uint8_t vibratoDelay, vibratoSteps, vibratoDepth, vibratoRamp;
        uint8_t amplitudeSpeed;
        uint16_t amplitudeOffset;
        uint8_t pitchSpeed;
        uint16_t pitchOffset;
        uint8_t noiseSpeed;
        uint16_t noiseOffset;
        uint8_t delayLevels, delayTime, delayDetune;
        uint8_t glideType, glideSpeed;
        uint8_t semitone, delayOctave, fineTune;
        uint8_t envelopeShape, syncFlags, flags, secondOscillator;
    };

    struct Vibrato {
        uint16_t offset = 0;
        uint16_t step = 0;
        uint8_t counter = 0;
        uint8_t nextCounter = 0;
        uint8_t steps = 0;
        uint8_t ramp = 0;
        uint8_t depth = 0;
    };

    struct DelayStep {
        uint8_t volume = 0;
        uint16_t period = 0;
    };

    struct DelayLine {
        static constexpr int LENGTH = 64;
        uint8_t decay = 0;
        uint8_t time = 0;
        uint8_t position = 0;
        std::array<DelayStep, LENGTH> steps{};
    };

    struct Channel {
        // Sequencer
        size_t trackEntry = 0;
        size_t sequencePosition = 0;
        size_t sequenceBlock = 0;
        uint16_t sequenceTime = 0;
        uint16_t nextPatchOffset = 0;
        uint16_t noteEndTick = 0;
        bool isTrackEnded = false;

        // Patch
        uint16_t patchOffset = 0;
        Patch patch{};
        bool isSamePatch = false;

        // Note
        uint8_t targetNote = 0x80;
        uint8_t previousNote = 0x80;
        uint16_t note = 0x8000;
        uint8_t arpeggioNote = 0;
        uint8_t velocity = 0;
        uint8_t releaseTime = 0;

        // Amplitude envelope
        EnvelopeState state = EnvelopeState::OFF;
        uint16_t level = 0;

        uint8_t amplitudeStep = 0;
        uint8_t amplitudeCounter = 0;
        uint16_t pitchPosition = 0;
        uint8_t pitchCounter = 0;
        uint8_t noiseStep = 0;
        uint8_t noiseCounter = 0;
        Vibrato vibrato;

        // Output
        int delayTarget = -1;
        DelayLine delayLine;
        bool isEcho = false;
        uint8_t volume = 0;
        uint16_t period = 0;
        uint8_t noise = 0x40;
    };

    struct Chip {
        AyRegisters registers{};
        bool isEnvelopeRestarted = false;
    };

    const RuntimeSong& song;
    const int rateIndex;
    const uint16_t tempoDivider;
    bool isStopped = false;
    uint16_t position = 0;
    uint16_t positionFraction = 0;
    std::array<Channel, RuntimeSong::CHANNEL_COUNT> channels;
    std::array<Chip, CHIP_COUNT> chips;

    void stop();
    Patch readPatch(uint16_t offset) const;
    void initSequencer(Channel& channel) const;
    void updateSequencer(Channel& channel);
    void selectSequence(Channel& channel) const;
    void runSequence(Channel& channel);
    void selectPatch(Channel& channel, uint16_t patchOffset);
    void startNote(Channel& channel, uint8_t note, uint8_t velocity);
    void releaseNote(Channel& channel) const;

    void updateVoice(Channel& channel);
    bool updateEnvelope(Channel& channel) const;
    static void countReleaseTime(Channel& channel);
    void updateAmplitudeArpeggio(Channel& channel) const;
    void updatePitchArpeggio(Channel& channel) const;
    void updateGlide(Channel& channel) const;
    uint16_t calculatePeriod(const Channel& channel) const;
    void updateVibrato(Channel& channel) const;
    void updateNoiseArpeggio(Channel& channel) const;
    void sendDelay(Channel& channel);
    void updateDelay(Channel& channel);
    void updateChip(int chipIndex);
    void applyHardwareEnvelope(Channel& channel, AyRegisters& registers) const;
};
