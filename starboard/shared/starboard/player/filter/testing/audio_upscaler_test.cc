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

#include "starboard/shared/starboard/player/filter/audio_upscaler.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <random>
#include <vector>

#include "testing/gtest/include/gtest/gtest.h"

namespace starboard {
namespace {

constexpr int kSampleRate = 48000;
constexpr double kPi = 3.14159265358979;
constexpr int kBlock = 4096;

void RunUpscaler(AudioUpscaler* upscaler,
                 std::vector<float>* samples,
                 int channels,
                 int level) {
  const int frames = static_cast<int>(samples->size()) / channels;
  for (int start = 0; start < frames; start += 960) {
    upscaler->Process(samples->data() + static_cast<size_t>(start) * channels,
                      std::min(960, frames - start), level);
  }
}

void Fft(std::vector<std::complex<double>>* data, bool inverse) {
  const int n = static_cast<int>(data->size());
  for (int i = 1, j = 0; i < n; ++i) {
    int bit = n >> 1;
    for (; j & bit; bit >>= 1) {
      j ^= bit;
    }
    j ^= bit;
    if (i < j) {
      std::swap((*data)[i], (*data)[j]);
    }
  }
  for (int size = 2; size <= n; size <<= 1) {
    const double angle = (inverse ? 2 : -2) * kPi / size;
    for (int start = 0; start < n; start += size) {
      for (int i = 0; i < size / 2; ++i) {
        const std::complex<double> w = std::polar(1.0, angle * i);
        const std::complex<double> odd = (*data)[start + i + size / 2] * w;
        (*data)[start + i + size / 2] = (*data)[start + i] - odd;
        (*data)[start + i] += odd;
      }
    }
  }
  if (inverse) {
    for (auto& value : *data) {
      value /= n;
    }
  }
}

// Stereo noise, made block by block in the frequency domain: a 1/f slope
// (like music), nothing above |cutoff_hz|, and, when |hollow| is set, about
// half of the bins above 5 kHz emptied in each block, as a lossy codec does.
std::vector<float> ShapedNoise(int frames, double cutoff_hz, bool hollow) {
  std::mt19937 random(11);
  std::normal_distribution<double> normal;
  std::uniform_real_distribution<double> uniform;
  std::vector<float> samples(static_cast<size_t>(frames) * 2, 0.f);
  // Blocks of 4096 with a 50 % overlapping Hann window.
  for (int start = 0; start + kBlock <= frames; start += kBlock / 2) {
    for (int c = 0; c < 2; ++c) {
      std::vector<std::complex<double>> spectrum(kBlock);
      for (int k = 1; k < kBlock / 2; ++k) {
        const double hz = static_cast<double>(k) * kSampleRate / kBlock;
        if (hz > cutoff_hz || (hollow && hz > 5000 && uniform(random) < 0.5)) {
          continue;
        }
        const double amplitude = 0.3 / std::sqrt(hz);
        spectrum[k] = {normal(random) * amplitude, normal(random) * amplitude};
        spectrum[kBlock - k] = std::conj(spectrum[k]);
      }
      Fft(&spectrum, true);
      for (int i = 0; i < kBlock; ++i) {
        const double window = 0.5 - 0.5 * std::cos(2 * kPi * i / kBlock);
        samples[2 * (start + i) + c] +=
            static_cast<float>(spectrum[i].real() * window * kBlock / 8);
      }
    }
  }
  return samples;
}

// Mean power in dB of the left channel between two frequencies, from frame
// |first| on.
double BandDb(const std::vector<float>& samples,
              int first,
              double low_hz,
              double high_hz) {
  double energy = 0;
  int blocks = 0;
  const int frames = static_cast<int>(samples.size()) / 2;
  for (int start = first; start + kBlock <= frames; start += kBlock) {
    std::vector<std::complex<double>> spectrum(kBlock);
    for (int i = 0; i < kBlock; ++i) {
      const double window = 0.5 - 0.5 * std::cos(2 * kPi * i / kBlock);
      spectrum[i] = samples[2 * (start + i)] * window;
    }
    Fft(&spectrum, false);
    for (int k = 0; k < kBlock / 2; ++k) {
      const double hz = static_cast<double>(k) * kSampleRate / kBlock;
      if (hz >= low_hz && hz < high_hz) {
        energy += std::norm(spectrum[k]);
      }
    }
    ++blocks;
  }
  return 10 * std::log10(energy / std::max(blocks, 1) + 1e-30);
}

TEST(AudioUpscalerTest, OffIsBitExact) {
  AudioUpscaler upscaler(2, kSampleRate);
  std::vector<float> input = ShapedNoise(kSampleRate, 20000, false);
  std::vector<float> output = input;
  RunUpscaler(&upscaler, &output, 2, 0);
  EXPECT_EQ(input, output);
  EXPECT_FALSE(upscaler.is_running());
}

TEST(AudioUpscalerTest, DelaysByItsLatencyAndKeepsLowFrequencies) {
  AudioUpscaler upscaler(2, kSampleRate);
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
  RunUpscaler(&upscaler, &output, 2, AudioUpscaler::kMaxLevel);
  const int latency = upscaler.latency();
  EXPECT_EQ(latency, 1024);
  float error = 0;
  for (int i = 3 * latency; i < frames; ++i) {
    for (int c = 0; c < 2; ++c) {
      error = std::max(error, std::fabs(output[2 * i + c] -
                                        input[2 * (i - latency) + c]));
    }
  }
  EXPECT_LT(error, 1e-3f);
}

TEST(AudioUpscalerTest, RebuildsTheTrebleAboveACutOff) {
  const int frames = 4 * kSampleRate;
  std::vector<float> cut = ShapedNoise(frames, 16000, false);
  const double below = BandDb(cut, kSampleRate, 13000, 15000);
  ASSERT_LT(BandDb(cut, kSampleRate, 17000, 19000), below - 60);
  for (int level = 1; level <= AudioUpscaler::kMaxLevel; ++level) {
    AudioUpscaler upscaler(2, kSampleRate);
    std::vector<float> output = cut;
    RunUpscaler(&upscaler, &output, 2, level);
    const double rebuilt = BandDb(output, kSampleRate, 17000, 19000) - below;
    SCOPED_TRACE(level);
    // Back within reach of the band below, without overshooting it.
    EXPECT_GT(rebuilt, -30);
    EXPECT_LT(rebuilt, 0);
  }
}

TEST(AudioUpscalerTest, FillsHollowTreble) {
  const int frames = 4 * kSampleRate;
  const std::vector<float> full = ShapedNoise(frames, 20000, false);
  const std::vector<float> hollow = ShapedNoise(frames, 20000, true);
  const double missing = BandDb(full, kSampleRate, 6000, 15000) -
                         BandDb(hollow, kSampleRate, 6000, 15000);
  ASSERT_GT(missing, 2);
  AudioUpscaler upscaler(2, kSampleRate);
  std::vector<float> output = hollow;
  RunUpscaler(&upscaler, &output, 2, 2);
  const double restored = BandDb(output, kSampleRate, 6000, 15000) -
                          BandDb(hollow, kSampleRate, 6000, 15000);
  // The network learned the holes of real codecs on music (see
  // .github/tizentube/audio_upscaler/README.md for those measurements); on
  // these random holes in noise it only has to add some energy back, never
  // remove any, and not overshoot.
  EXPECT_GT(restored, 0.1);
  EXPECT_LT(restored, missing + 1);
}

TEST(AudioUpscalerTest, LeavesFullBandAudioNearlyAlone) {
  const int frames = 4 * kSampleRate;
  const std::vector<float> full = ShapedNoise(frames, 20000, false);
  AudioUpscaler upscaler(2, kSampleRate);
  std::vector<float> output = full;
  RunUpscaler(&upscaler, &output, 2, 2);
  for (double low = 2000; low < 20000; low *= 2) {
    SCOPED_TRACE(low);
    EXPECT_NEAR(BandDb(output, kSampleRate, low, std::min(2 * low, 20000.)),
                BandDb(full, kSampleRate, low, std::min(2 * low, 20000.)),
                2.5);
  }
}

TEST(AudioUpscalerTest, NetworkOutputsStayInTheirRanges) {
  std::mt19937 random(3);
  std::uniform_real_distribution<float> uniform(-8.f, 2.f);
  for (int trial = 0; trial < 1000; ++trial) {
    float features[AudioUpscaler::kFeatureCount];
    for (float& feature : features) {
      feature = uniform(random);
    }
    float gain, fill, extension;
    AudioUpscaler::Predict(features, &gain, &fill, &extension);
    ASSERT_TRUE(std::isfinite(gain) && std::isfinite(fill) &&
                std::isfinite(extension));
    EXPECT_LE(std::fabs(gain), 12.f);
    EXPECT_GE(fill, -40.f);
    EXPECT_LE(fill, 0.f);
    EXPECT_GE(extension, -60.f);
    EXPECT_LE(extension, 0.f);
  }
}

TEST(AudioUpscalerTest, FadesInAndOutWithoutClicks) {
  AudioUpscaler upscaler(2, kSampleRate);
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
      upscaler.Process(output.data() + 2 * start, 480, levels[part]);
    }
  }
  EXPECT_FALSE(upscaler.is_running());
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

TEST(AudioUpscalerTest, OtherLayoutsAndRatesStayFinite) {
  const int formats[][2] = {{1, 44100}, {6, 48000}, {2, 96000}};
  for (const auto& format : formats) {
    const int channels = format[0];
    AudioUpscaler upscaler(channels, format[1]);
    std::mt19937 random(5);
    std::normal_distribution<float> normal(0.f, 0.3f);
    std::vector<float> samples(static_cast<size_t>(format[1]) * channels);
    for (float& sample : samples) {
      sample = normal(random);
    }
    RunUpscaler(&upscaler, &samples, channels, AudioUpscaler::kMaxLevel);
    for (float sample : samples) {
      ASSERT_TRUE(std::isfinite(sample));
      ASSERT_LT(std::fabs(sample), 4.f);
    }
    EXPECT_EQ(upscaler.latency(), format[1] > 72000 ? 2048 : 1024);
  }
}

}  // namespace
}  // namespace starboard
