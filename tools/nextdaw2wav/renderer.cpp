#include "renderer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <stdexcept>
#include <vector>

#include "player.h"

extern "C" {
#include "ayumi/ayumi.h"
}

namespace {

constexpr int SAMPLE_RATE = 44100;
constexpr int CHANNELS_PER_CHIP = 3;
constexpr int MONO_LAYOUT = 6;
constexpr double TARGET_PEAK = 0.95;
constexpr double MAX_DURATION = 20 * 60;
constexpr double MAX_TAIL_DURATION = 3;

enum class Side { LEFT, CENTER, RIGHT };

constexpr Side LAYOUTS[][CHANNELS_PER_CHIP] = {
    {Side::LEFT, Side::CENTER, Side::RIGHT},
    {Side::LEFT, Side::RIGHT, Side::CENTER},
    {Side::CENTER, Side::LEFT, Side::RIGHT},
    {Side::RIGHT, Side::LEFT, Side::CENTER},
    {Side::RIGHT, Side::CENTER, Side::LEFT},
    {Side::CENTER, Side::RIGHT, Side::LEFT},
    {Side::CENTER, Side::CENTER, Side::CENTER},
};

using SampleConsumer = std::function<void(double left, double right)>;

class DcBlocker {
public:
    double process(double input) {
        constexpr double POLE = 0.9995;
        output = input - previousInput + POLE * output;
        previousInput = input;
        return output;
    }

private:
    double previousInput = 0;
    double output = 0;
};

class AySynthesizer {
public:
    AySynthesizer(const RuntimeSong& song, const RenderOptions& options) {
        for (int chip = 0; chip < Player::CHIP_COUNT; chip++) {
            ayumi& ay = chips[chip];
            if (!ayumi_configure(&ay, options.isYm, options.clockRate, SAMPLE_RATE)) {
                throw std::runtime_error("unsupported AY clock rate");
            }
            // The lowest bits of the song configuration switch single chips to mono.
            const bool isMono = (song.ayConfig() >> chip & 1) != 0;
            const auto& sides = LAYOUTS[isMono ? MONO_LAYOUT : options.layout];
            for (int i = 0; i < CHANNELS_PER_CHIP; i++) {
                ay.channels[i].pan_left = sides[i] == Side::RIGHT ? 0 : 1;
                ay.channels[i].pan_right = sides[i] == Side::LEFT ? 0 : 1;
            }
        }
    }

    void writeRegisters(const Player& player) {
        for (int chip = 0; chip < Player::CHIP_COUNT; chip++) {
            ayumi& ay = chips[chip];
            const AyRegisters& registers = player.registers(chip);
            for (int i = 0; i < CHANNELS_PER_CHIP; i++) {
                const int mixer = registers[7] >> i;
                ayumi_set_tone(&ay, i, registers[i * 2] | registers[i * 2 + 1] << 8);
                ayumi_set_mixer(&ay, i, mixer & 1, mixer >> 3 & 1, registers[8 + i] >> 4 & 1);
                ayumi_set_volume(&ay, i, registers[8 + i]);
            }
            ayumi_set_noise(&ay, registers[6]);
            ayumi_set_envelope(&ay, registers[11] | registers[12] << 8);
            if (player.isEnvelopeRestarted(chip)) {
                ayumi_set_envelope_shape(&ay, registers[13]);
            }
        }
    }

    void renderSample(const SampleConsumer& consumer) {
        double left = 0;
        double right = 0;
        for (ayumi& ay : chips) {
            ayumi_process(&ay);
            left += ay.left;
            right += ay.right;
        }
        consumer(leftBlocker.process(left), rightBlocker.process(right));
    }

private:
    std::array<ayumi, Player::CHIP_COUNT> chips{};
    DcBlocker leftBlocker;
    DcBlocker rightBlocker;
};

// Returns the number of rendered samples.
size_t renderSong(const RuntimeSong& song, const RenderOptions& options, const SampleConsumer& consumer) {
    const int frameRate = options.is60Hz ? 60 : 50;
    const int samplesPerFrame = SAMPLE_RATE / frameRate;
    const size_t maxSamples = static_cast<size_t>(MAX_DURATION * SAMPLE_RATE);
    const size_t maxTailSamples = static_cast<size_t>(MAX_TAIL_DURATION * SAMPLE_RATE);

    Player player(song, options.is60Hz);
    const auto synthesizer = std::make_unique<AySynthesizer>(song, options);
    size_t samples = 0;
    size_t tailSamples = 0;
    while (samples < maxSamples && tailSamples < maxTailSamples) {
        player.update();
        const bool isContentEnded = player.isFinished() || player.tick() >= song.contentEndTick;
        if (isContentEnded && player.isSilent()) {
            break;
        }
        synthesizer->writeRegisters(player);
        for (int i = 0; i < samplesPerFrame; i++) {
            synthesizer->renderSample(consumer);
        }
        samples += samplesPerFrame;
        tailSamples += player.isFinished() ? samplesPerFrame : 0;
    }
    return samples;
}

void addNumber(std::vector<uint8_t>& bytes, uint32_t value, int size) {
    for (int i = 0; i < size; i++) {
        bytes.push_back(static_cast<uint8_t>(value >> (8 * i)));
    }
}

std::vector<uint8_t> createWavHeader(size_t samples) {
    constexpr int CHANNEL_COUNT = 2;
    constexpr int BYTES_PER_FRAME = CHANNEL_COUNT * 2;
    const uint32_t dataSize = static_cast<uint32_t>(samples * BYTES_PER_FRAME);
    const auto addTag = [](std::vector<uint8_t>& bytes, const std::string& tag) {
        bytes.insert(bytes.end(), tag.begin(), tag.end());
    };
    std::vector<uint8_t> header;
    addTag(header, "RIFF");
    addNumber(header, 36 + dataSize, 4);
    addTag(header, "WAVEfmt ");
    addNumber(header, 16, 4);
    addNumber(header, 1, 2);
    addNumber(header, CHANNEL_COUNT, 2);
    addNumber(header, SAMPLE_RATE, 4);
    addNumber(header, SAMPLE_RATE * BYTES_PER_FRAME, 4);
    addNumber(header, BYTES_PER_FRAME, 2);
    addNumber(header, 16, 2);
    addTag(header, "data");
    addNumber(header, dataSize, 4);
    return header;
}

}

double renderToWav(const RuntimeSong& song, const RenderOptions& options, const std::string& path) {
    // The first pass only measures the peak level to normalize the output.
    double peak = 0;
    const size_t samples = renderSong(song, options, [&](double left, double right) {
        peak = std::max({peak, std::fabs(left), std::fabs(right)});
    });
    if (peak == 0) {
        throw std::runtime_error("NextDAW song has no sound");
    }

    const std::unique_ptr<FILE, int (*)(FILE*)> file(std::fopen(path.c_str(), "wb"), &std::fclose);
    if (!file) {
        throw std::runtime_error("cannot create " + path);
    }
    const std::vector<uint8_t> header = createWavHeader(samples);
    std::fwrite(header.data(), 1, header.size(), file.get());

    const double gain = TARGET_PEAK * 32767 / peak;
    renderSong(song, options, [&](double left, double right) {
        for (const double value : {left, right}) {
            const auto sample = static_cast<uint16_t>(std::lround(value * gain));
            std::fputc(sample & 0xff, file.get());
            std::fputc(sample >> 8, file.get());
        }
    });
    if (std::ferror(file.get()) != 0) {
        throw std::runtime_error("cannot write " + path);
    }
    return static_cast<double>(samples) / SAMPLE_RATE;
}
