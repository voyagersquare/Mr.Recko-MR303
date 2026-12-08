#pragma once
#include "core/sp303_types.h"
#include <array>
#include <string>

namespace mr303 {

// Load WAV / AIFF / MP3 / FLAC into a SampleSlot, converting to chosen grade & mono/stereo
bool loadAudioFileToSlot(const std::string& path, SampleSlot& outSlot,
                         SamplingGrade grade = SamplingGrade::Standard,
                         bool forceMono = false);

// Fast decode of WAV / AIFF / MP3 / FLAC for Sample Browser waveform display & auditioning
bool decodeAudioFileForPreview(const std::string& path,
                               std::vector<float>& outL,
                               std::vector<float>& outR,
                               int& outSampleRate,
                               int& outChannels,
                               double maxSeconds = 45.0);

// Export a SampleSlot (respecting Start/End mark if active) to standard 16-bit 44.1kHz WAV
bool exportSlotToWav(const std::string& path, const SampleSlot& slot, bool trimmedOnly = false);

// Populate authentic BOSS SP-303 Factory Bank A (Pads 1-8) + Demo Pattern A1 (92 BPM groove!)
void populateFactoryBankA(std::array<SampleSlot, kTotalPads>& samples,
                          std::array<PatternSlot, kTotalPads>& patterns);

// Estimate musical BPM from sample duration (manual p. 29 / p. 41)
float estimateBpmFromDuration(double seconds);

} // namespace mr303
