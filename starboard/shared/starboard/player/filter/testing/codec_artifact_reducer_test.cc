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

#include "starboard/shared/starboard/player/filter/codec_artifact_reducer.h"

#include <algorithm>
#include <cmath>
#include <random>
#include <vector>

#include "testing/gtest/include/gtest/gtest.h"

namespace starboard {
namespace {

constexpr int kSampleRate = 48000;
constexpr double kPi = 3.14159265358979;

void RunReducer(CodecArtifactReducer* reducer,
         std::vector<float>* samples,
         int channels,
         int level) {
  const int frames = static_cast<int>(samples->size()) / channels;
  for (int start = 0; start < frames; start += 960) {
    reducer->Process(samples->data() + static_cast<size_t>(start) * channels,
                     std::min(960, frames - start), level);
  }
}

// A tone with 20 harmonics from 1 kHz (up to 20 kHz), the same in both channels.
std::vector<float> Harmonics(int frames) {
  std::vector<float> samples(frames * 2);
  for (int i = 0; i < frames; ++i) {
    double value = 0;
    for (int h = 1; h <= 20; ++h) {
      value += 0.3 / h * std::sin(2 * kPi * 1000 * h * i / kSampleRate + h);
    }
    samples[2 * i] = samples[2 * i + 1] = static_cast<float>(value);
  }
  return samples;
}

std::vector<float> Noise(int frames, int channels, double amplitude) {
  std::mt19937 random(7);
  std::normal_distribution<float> normal(0.f, static_cast<float>(amplitude));
  std::vector<float> samples(frames * channels);
  for (float& sample : samples) {
    sample = normal(random);
  }
  return samples;
}

// Energy above about 3 kHz of the first channel, from |first| on.
double HighBandEnergy(const std::vector<float>& samples,
                      int channels,
                      int first) {
  // RBJ high-pass, 3 kHz, Q 0.707, run twice.
  const double w0 = 2 * kPi * 3000 / kSampleRate;
  const double alpha = std::sin(w0) / (2 * 0.7071);
  const double a0 = 1 + alpha;
  const double b0 = (1 + std::cos(w0)) / 2 / a0, b1 = -(1 + std::cos(w0)) / a0,
               b2 = b0, a1 = -2 * std::cos(w0) / a0, a2 = (1 - alpha) / a0;
  double z[2][2] = {};
  double energy = 0;
  const int frames = static_cast<int>(samples.size()) / channels;
  for (int i = 0; i < frames; ++i) {
    double v = samples[static_cast<size_t>(i) * channels];
    for (auto& state : z) {
      const double y = b0 * v + state[0];
      state[0] = b1 * v - a1 * y + state[1];
      state[1] = b2 * v - a2 * y;
      v = y;
    }
    if (i >= first) {
      energy += v * v;
    }
  }
  return energy;
}

TEST(CodecArtifactReducerTest, OffIsBitExact) {
  CodecArtifactReducer reducer(2, kSampleRate);
  std::vector<float> input = Noise(kSampleRate, 2, 0.1);
  std::vector<float> output = input;
  RunReducer(&reducer, &output, 2, 0);
  EXPECT_EQ(input, output);
  EXPECT_FALSE(reducer.is_running());
}

TEST(CodecArtifactReducerTest, DelaysByItsLatencyAndKeepsLowFrequencies) {
  CodecArtifactReducer reducer(2, kSampleRate);
  const int frames = kSampleRate;
  std::vector<float> input(frames * 2);
  for (int i = 0; i < frames; ++i) {
    const float value = static_cast<float>(
        0.3 * std::sin(2 * kPi * 440 * i / kSampleRate) +
        0.2 * std::sin(2 * kPi * 1000 * i / kSampleRate));
    input[2 * i] = value;
    input[2 * i + 1] = -value;
  }
  std::vector<float> output = input;
  RunReducer(&reducer, &output, 2, CodecArtifactReducer::kMaxLevel);
  const int latency = reducer.latency();
  EXPECT_EQ(latency, 1024);
  float error = 0;
  for (int i = 3 * latency; i < frames; ++i) {
    for (int c = 0; c < 2; ++c) {
      error = std::max(error, std::fabs(output[2 * i + c] -
                                        input[2 * (i - latency) + c]));
    }
  }
  EXPECT_LT(error, 1e-4f);
}

TEST(CodecArtifactReducerTest, LeavesNoiseLikeSoundsAlone) {
  // Broadband noise (cymbals, breath) has no lasting valleys.
  CodecArtifactReducer reducer(2, kSampleRate);
  const int frames = 2 * kSampleRate;
  std::vector<float> input = Noise(frames, 2, 0.1);
  std::vector<float> output = input;
  RunReducer(&reducer, &output, 2, 2);
  const int latency = reducer.latency();
  double error = 0;
  double energy = 0;
  for (int i = kSampleRate; i < frames; ++i) {
    const double expected = input[2 * (i - latency)];
    error += (output[2 * i] - expected) * (output[2 * i] - expected);
    energy += expected * expected;
  }
  EXPECT_LT(10 * std::log10(error / energy), -20);
}

TEST(CodecArtifactReducerTest, CleansNoiseBetweenHarmonics) {
  const int frames = 2 * kSampleRate;
  const std::vector<float> tone = Harmonics(frames);
  const std::vector<float> noise = Noise(frames, 2, 0.002);
  std::vector<float> noisy(tone.size());
  for (size_t i = 0; i < tone.size(); ++i) {
    noisy[i] = tone[i] + noise[i];
  }
  double previous_residue = 0;
  for (int level = 1; level <= CodecArtifactReducer::kMaxLevel; ++level) {
    CodecArtifactReducer reducer(2, kSampleRate);
    std::vector<float> output = noisy;
    RunReducer(&reducer, &output, 2, level);
    const int latency = reducer.latency();
    // What is left of the noise, and the tone itself, above 3 kHz.
    std::vector<float> residue(output.size(), 0.f);
    std::vector<float> delayed_tone(output.size(), 0.f);
    std::vector<float> delayed_noise(output.size(), 0.f);
    for (int i = latency; i < frames; ++i) {
      for (int c = 0; c < 2; ++c) {
        const size_t at = 2 * i + c;
        const size_t from = 2 * (i - latency) + c;
        residue[at] = output[at] - tone[from];
        delayed_tone[at] = tone[from];
        delayed_noise[at] = noise[from];
      }
    }
    const double noise_db =
        10 * std::log10(HighBandEnergy(residue, 2, kSampleRate) /
                        HighBandEnergy(delayed_noise, 2, kSampleRate));
    SCOPED_TRACE(level);
    // Level 1 already takes 3 dB of noise off, each level more.
    EXPECT_LT(noise_db, -3);
    if (level > 1) {
      EXPECT_LT(noise_db, previous_residue + 0.1);
    }
    previous_residue = noise_db;
    // The harmonics themselves keep their level (within 1 dB).
    std::vector<float> kept = output;
    const double tone_db =
        10 * std::log10(HighBandEnergy(kept, 2, kSampleRate) /
                        HighBandEnergy(delayed_tone, 2, kSampleRate));
    EXPECT_NEAR(tone_db, 0, 1);
  }
}

TEST(CodecArtifactReducerTest, FadesInAndOutWithoutClicks) {
  CodecArtifactReducer reducer(2, kSampleRate);
  const int frames = 2 * kSampleRate;
  std::vector<float> input(frames * 2);
  for (int i = 0; i < frames; ++i) {
    input[2 * i] = input[2 * i + 1] =
        static_cast<float>(0.5 * std::sin(2 * kPi * 100 * i / kSampleRate));
  }
  std::vector<float> output = input;
  // On for half a second, off, on again for a moment, off.
  const int levels[] = {2, 2, 0, 0, 3, 0, 0, 0};
  const int chunk = frames / 8;
  for (int part = 0; part < 8; ++part) {
    for (int start = part * chunk; start < (part + 1) * chunk; start += 480) {
      reducer.Process(output.data() + 2 * start, 480, levels[part]);
    }
  }
  EXPECT_FALSE(reducer.is_running());
  // A 100 Hz sine at 0.5 moves by at most 0.0066 per sample; crossfading
  // between it and a delayed copy stays well within 0.03.
  float largest_step = 0;
  for (int i = 1; i < frames; ++i) {
    largest_step =
        std::max(largest_step, std::fabs(output[2 * i] - output[2 * i - 2]));
  }
  EXPECT_LT(largest_step, 0.03f);
  // Back to bit-exact once off.
  EXPECT_TRUE(std::equal(input.end() - 2 * chunk, input.end(),
                         output.end() - 2 * chunk));
}

TEST(CodecArtifactReducerTest, OtherLayoutsAndRatesStayFinite) {
  const int formats[][2] = {{1, 44100}, {6, 48000}, {2, 96000}};
  for (const auto& format : formats) {
    const int channels = format[0];
    CodecArtifactReducer reducer(channels, format[1]);
    std::vector<float> samples = Noise(format[1], channels, 0.3);
    RunReducer(&reducer, &samples, channels, CodecArtifactReducer::kMaxLevel);
    for (float sample : samples) {
      ASSERT_TRUE(std::isfinite(sample));
      ASSERT_LT(std::fabs(sample), 2.f);
    }
    EXPECT_EQ(reducer.latency(), format[1] > 50000 ? 2048 : 1024);
  }
}

}  // namespace
}  // namespace starboard
