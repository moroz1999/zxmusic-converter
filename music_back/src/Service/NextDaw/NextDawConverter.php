<?php
declare(strict_types=1);

namespace ZxMusic\Service\NextDaw;

use ZxMusic\Dto\ConversionConfig;
use ZxMusic\Dto\ConversionResult;
use ZxMusic\Exception\ConversionException;
use ZxMusic\Service\Converter\ConverterInterface;
use ZxMusic\Service\FfmpegConverter\FfmpegConverter;

readonly class NextDawConverter implements ConverterInterface
{
    private const string CHANNELS_COUNT = '9';
    private const int CHIP_TYPE_YM = 1;
    private const int RATE_PAL = 50;
    private const int RATE_NTSC = 60;
    /** The player supports only 50 Hz and 60 Hz, shorter frames are treated as 60 Hz. */
    private const int NTSC_MAX_FRAME_DURATION = 18000;

    public function __construct(
        private string          $converterPath,
        private FfmpegConverter $ffmpegConverter,
    )
    {
    }

    /**
     * @return ConversionResult[]
     * @throws ConversionException
     */
    public function convert(ConversionConfig $config): array
    {
        if (!is_file($config->originalFilePath)) {
            throw new ConversionException('Input file not found: ' . $config->originalFilePath);
        }

        $wavName = $config->baseName . '.wav';
        $wavPath = $config->resultDir . $wavName;
        $output = [];
        $exitCode = 0;
        $command = sprintf(
            '%s --clock %d --layout %d --rate %d %s %s %s 2>&1',
            escapeshellcmd($this->converterPath),
            $config->frequency,
            $config->channels,
            $config->frameDuration <= self::NTSC_MAX_FRAME_DURATION ? self::RATE_NTSC : self::RATE_PAL,
            $config->chipType === self::CHIP_TYPE_YM ? '--ym' : '',
            escapeshellarg($config->originalFilePath),
            escapeshellarg($wavPath),
        );
        exec($command, $output, $exitCode);

        if ($exitCode !== 0 || !is_file($wavPath)) {
            throw new ConversionException(
                'nextdaw2wav failed to produce WAV file: ' . $wavName . PHP_EOL . implode(PHP_EOL, $output)
            );
        }

        $mp3Name = $config->baseName . '.mp3';
        $this->ffmpegConverter->convertToMp3($wavPath, $config->resultDir . $mp3Name);

        $type = strtoupper(pathinfo($config->originalFilePath, PATHINFO_EXTENSION));

        return [new ConversionResult(
            mp3Name: $mp3Name,
            convertedFile: $mp3Name,
            title: $this->parseField($output, 'Title'),
            author: '',
            time: $this->parseField($output, 'Time'),
            channels: self::CHANNELS_COUNT,
            type: $type,
            container: $type,
            program: 'NextDAW',
        )];
    }

    /**
     * @param string[] $output
     */
    private function parseField(array $output, string $field): string
    {
        $prefix = $field . ': ';
        foreach ($output as $line) {
            if (str_starts_with($line, $prefix)) {
                return trim(substr($line, strlen($prefix)));
            }
        }
        return '';
    }
}
