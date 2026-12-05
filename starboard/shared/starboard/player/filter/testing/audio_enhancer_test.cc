// Copyright 2026 The TizenTube Cobalt Authors. All Rights Reserved.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include "starboard/shared/starboard/player/filter/audio_enhancer.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "testing/gtest/include/gtest/gtest.h"

namespace starboard {
namespace {

constexpr int kSampleRate = 48000;
constexpr double kPi = 3.14159265358979;

std::vector<float> MakeStereoSine(double frequency,
                                  double amplitude,
                                  int frames) {
  std::vector<float> samples(frames * 2);
  for (int i = 0; i < frames; ++i) {
    const float value = static_cast<float>(
        amplitude * std::sin(2 * kPi * frequency * i / kSampleRate));
    samples[2 * i] = samples[2 * i + 1] = value;
  }
  return samples;
}

// Gain in dB of a sine through the enhancer, measured on its second half.
double SineGainDb(double frequency, const AudioEnhancerSettings& settings) {
  const int frames = kSampleRate;
  std::vector<float> input = MakeStereoSine(frequency, 0.05, frames);
  std::vector<float> output = input;
  AudioEnhancer enhancer(2, kSampleRate);
  enhancer.Process(output.data(), frames, settings);
  double input_energy = 0;
  double output_energy = 0;
  for (int i = frames / 2; i < frames; ++i) {
    input_energy += input[2 * i] * input[2 * i];
    output_energy += output[2 * i] * output[2 * i];
  }
  return 10 * std::log10(output_energy / input_energy);
}

TEST(AudioEnhancerTest, DisabledIsBitExact) {
  std::vector<float> input = MakeStereoSine(440, 0.5, 4800);
  std::vector<float> output = input;
  AudioEnhancerSettings settings;
  settings.enabled = false;
  settings.bass_db = 9;
  settings.treble_db = -12;
  AudioEnhancer enhancer(2, kSampleRate);
  enhancer.Process(output.data(), 4800, settings);
  EXPECT_EQ(input, output);
}

TEST(AudioEnhancerTest, BassShelfMatchesTheRequestedGain) {
  AudioEnhancerSettings settings;
  settings.enabled = true;
  settings.bass_db = 9;
  settings.bass_hz = 100;
  EXPECT_NEAR(SineGainDb(30, settings), 9, 0.6);
  EXPECT_NEAR(SineGainDb(100, settings), 4.5, 0.6);
  EXPECT_NEAR(SineGainDb(2000, settings), 0, 0.2);
  settings.bass_hz = 60;
  EXPECT_NEAR(SineGainDb(60, settings), 4.5, 0.6);
}

TEST(AudioEnhancerTest, ClarityPeakMatchesTheRequestedGain) {
  AudioEnhancerSettings settings;
  settings.enabled = true;
  settings.clarity_db = 6;
  settings.clarity_hz = 2000;
  EXPECT_NEAR(SineGainDb(2000, settings), 6, 0.3);
  EXPECT_NEAR(SineGainDb(100, settings), 0, 0.3);
}

TEST(AudioEnhancerTest, PreampLowersTheLevel) {
  AudioEnhancerSettings settings;
  settings.enabled = true;
  settings.preamp_db = -6;
  EXPECT_NEAR(SineGainDb(1000, settings), -6, 0.1);
}

TEST(AudioEnhancerTest, WidthBoostsTheSideSignal) {
  const int frames = kSampleRate / 2;
  std::vector<float> samples(frames * 2);
  for (int i = 0; i < frames; ++i) {
    // Pure side signal.
    samples[2 * i] = 0.1f;
    samples[2 * i + 1] = -0.1f;
  }
  AudioEnhancerSettings settings;
  settings.enabled = true;
  settings.width_db = 6;
  AudioEnhancer enhancer(2, kSampleRate);
  enhancer.Process(samples.data(), frames, settings);
  EXPECT_NEAR(samples[2 * (frames - 1)], 0.1f * std::pow(10.f, 6.f / 20.f),
              1e-3);
}

// Level in dB of the content of the left channel between |low| and |high|
// Hz, from a naive DFT over the second half of the buffer.
double BandEnergyDb(const std::vector<float>& samples,
                    int frames,
                    double low,
                    double high) {
  double energy = 0;
  const int start = frames / 2;
  const int length = frames - start;
  for (double f = low; f <= high; f += 100) {
    double re = 0;
    double im = 0;
    for (int i = 0; i < length; ++i) {
      const double phase = 2 * kPi * f * i / kSampleRate;
      re += samples[2 * (start + i)] * std::cos(phase);
      im += samples[2 * (start + i)] * std::sin(phase);
    }
    energy += re * re + im * im;
  }
  return 10 * std::log10(energy + 1e-30);
}

TEST(AudioEnhancerTest, TrebleRestorationLevelFollowsTheSetting) {
  // A 7 kHz tone (in the source band of a 10 kHz restoration): its
  // regenerated octave at 14 kHz must sit near the requested level.
  const int frames = 9600;
  for (float level : {-20.f, -10.f}) {
    std::vector<float> samples = MakeStereoSine(7000, 0.3, frames);
    AudioEnhancerSettings settings;
    settings.enabled = true;
    settings.treble_db = level;
    settings.treble_hz = 10000;
    AudioEnhancer enhancer(2, kSampleRate);
    enhancer.Process(samples.data(), frames, settings);
    const double source = BandEnergyDb(samples, frames, 6000, 9000);
    const double regenerated = BandEnergyDb(samples, frames, 10500, 23000);
    EXPECT_NEAR(regenerated - source, level, 4.0) << "level " << level;
  }
}

TEST(AudioEnhancerTest, LimiterKeepsPeaksBelowFullScale) {
  const int frames = kSampleRate;
  std::vector<float> samples = MakeStereoSine(50, 0.95, frames);
  AudioEnhancerSettings settings;
  settings.enabled = true;
  settings.bass_db = 15;
  settings.clarity_db = 12;
  settings.treble_db = 0;
  settings.width_db = 12;
  AudioEnhancer enhancer(2, kSampleRate);
  for (int offset = 0; offset < frames; offset += 960) {
    enhancer.Process(samples.data() + 2 * offset,
                     std::min(960, frames - offset), settings);
  }
  for (float sample : samples) {
    ASSERT_TRUE(std::isfinite(sample));
    ASSERT_LE(std::fabs(sample), 0.9f);
  }
}

TEST(AudioEnhancerTest, ReturnsToBitExactAfterBeingSwitchedOff) {
  AudioEnhancer enhancer(2, kSampleRate);
  AudioEnhancerSettings on;
  on.enabled = true;
  on.preamp_db = -3;
  on.bass_db = 12;
  on.width_db = 6;
  std::vector<float> loud = MakeStereoSine(60, 0.9, kSampleRate);
  enhancer.Process(loud.data(), kSampleRate, on);

  AudioEnhancerSettings off = on;
  off.enabled = false;
  std::vector<float> input = MakeStereoSine(440, 0.5, 2 * kSampleRate);
  std::vector<float> output = input;
  for (int offset = 0; offset < 2 * kSampleRate; offset += 960) {
    enhancer.Process(output.data() + 2 * offset, 960, off);
  }
  // After the gains have settled (well under a second), the audio is
  // untouched.
  EXPECT_TRUE(std::equal(input.begin() + 2 * kSampleRate, input.end(),
                         output.begin() + 2 * kSampleRate));
}

TEST(AudioEnhancerTest, GlobalSettingsAreClamped) {
  AudioEnhancerSettings settings;
  settings.enabled = true;
  settings.bass_db = 40;
  settings.bass_hz = 5;
  settings.clarity_db = -4;
  settings.treble_db = -45;
  settings.width_db = 0.f / 0.f;
  SetAudioEnhancerSettings(settings);
  AudioEnhancerSettings stored = GetAudioEnhancerSettings();
  EXPECT_TRUE(stored.enabled);
  EXPECT_EQ(stored.bass_db, 15);
  EXPECT_EQ(stored.bass_hz, 30);
  EXPECT_EQ(stored.clarity_db, 0);
  EXPECT_FALSE(stored.IsTrebleOn());
  EXPECT_EQ(stored.width_db, 0);
  SetAudioEnhancerSettings(AudioEnhancerSettings());
}

TEST(AudioEnhancerTest, UnsupportedFormatsAreLeftAlone) {
  AudioEnhancer enhancer(2, 22050);
  EXPECT_FALSE(enhancer.is_supported());
  std::vector<float> input = MakeStereoSine(440, 0.5, 480);
  std::vector<float> output = input;
  AudioEnhancerSettings settings;
  settings.enabled = true;
  settings.bass_db = 9;
  enhancer.Process(output.data(), 480, settings);
  EXPECT_EQ(input, output);
}

}  // namespace
}  // namespace starboard
