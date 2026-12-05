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
  settings.bass = 100;
  settings.treble_restoration = 100;
  AudioEnhancer enhancer(2, kSampleRate);
  enhancer.Process(output.data(), 4800, settings);
  EXPECT_EQ(input, output);
}

TEST(AudioEnhancerTest, BassBoostsLowsOnly) {
  AudioEnhancerSettings settings;
  settings.enabled = true;
  settings.bass = 100;
  EXPECT_NEAR(SineGainDb(40, settings), 8.7, 0.5);
  EXPECT_NEAR(SineGainDb(1000, settings), 0, 0.2);
}

TEST(AudioEnhancerTest, ClarityBoostsPresence) {
  AudioEnhancerSettings settings;
  settings.enabled = true;
  settings.clarity = 100;
  EXPECT_NEAR(SineGainDb(3000, settings), 5, 0.3);
  EXPECT_NEAR(SineGainDb(200, settings), 0, 0.3);
}

TEST(AudioEnhancerTest, TrebleRestorationAddsContentAboveTheBand) {
  // A 6 kHz tone: the enhancer must add energy at its 12 kHz octave.
  const int frames = kSampleRate / 2;
  std::vector<float> samples = MakeStereoSine(6000, 0.3, frames);
  AudioEnhancerSettings settings;
  settings.enabled = true;
  settings.treble_restoration = 100;
  AudioEnhancer enhancer(2, kSampleRate);
  enhancer.Process(samples.data(), frames, settings);

  // Goertzel at 12 kHz on the left channel.
  const double coefficient = 2 * std::cos(2 * kPi * 12000 / kSampleRate);
  double s1 = 0;
  double s2 = 0;
  for (int i = frames / 2; i < frames; ++i) {
    const double s0 = samples[2 * i] + coefficient * s1 - s2;
    s2 = s1;
    s1 = s0;
  }
  const double power = s1 * s1 + s2 * s2 - coefficient * s1 * s2;
  EXPECT_GT(power, 1.0);
}

TEST(AudioEnhancerTest, LimiterKeepsPeaksBelowFullScale) {
  const int frames = kSampleRate;
  std::vector<float> samples = MakeStereoSine(50, 0.95, frames);
  AudioEnhancerSettings settings;
  settings.enabled = true;
  settings.bass = 100;
  settings.clarity = 100;
  settings.treble_restoration = 100;
  settings.stereo_width = 100;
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
  on.bass = 100;
  on.stereo_width = 100;
  std::vector<float> loud = MakeStereoSine(60, 0.9, kSampleRate);
  enhancer.Process(loud.data(), kSampleRate, on);

  AudioEnhancerSettings off;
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
  settings.bass = 250;
  settings.clarity = -4;
  SetAudioEnhancerSettings(settings);
  AudioEnhancerSettings stored = GetAudioEnhancerSettings();
  EXPECT_TRUE(stored.enabled);
  EXPECT_EQ(stored.bass, 100);
  EXPECT_EQ(stored.clarity, 0);
  SetAudioEnhancerSettings(AudioEnhancerSettings());
}

TEST(AudioEnhancerTest, UnsupportedFormatsAreLeftAlone) {
  AudioEnhancer enhancer(2, 22050);
  EXPECT_FALSE(enhancer.is_supported());
  std::vector<float> input = MakeStereoSine(440, 0.5, 480);
  std::vector<float> output = input;
  AudioEnhancerSettings settings;
  settings.enabled = true;
  settings.bass = 100;
  enhancer.Process(output.data(), 480, settings);
  EXPECT_EQ(input, output);
}

}  // namespace
}  // namespace starboard
