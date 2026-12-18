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
#include <cstring>

namespace starboard {
namespace {

constexpr float kPi = 3.14159265358979f;
// Below this the codecs keep the fine structure; the processing fades in
// between the two frequencies.
constexpr float kStartHz = 1500.f;
constexpr float kFullHz = 3000.f;
// Power smoothing of each bin, so that only lasting valleys count.
constexpr float kSmoothingSeconds = 0.020f;
// Neighbourhood half width, as a fraction of the bin's index (8 % on each
// side, about 1/4 octave in all, wider than the spacing of most partials),
// and at least this many bins.
constexpr float kRelativeHalfWidth = 0.08f;
constexpr int kMinHalfWidth = 2;

// Tuned on Opus 64/128 kb/s and AAC 128 kb/s encodes of test music (chords,
// vibrato pad, drums): the log-spectral distance to the original, 2-11 kHz,
// drops by 0.16, 0.27 and 0.34 dB (light, medium, strong) on Opus 128 kb/s
// (from 4.61 dB), while the uncompressed original changes by 0.34, 0.58 and
// 0.89 dB.
struct Parameters {
  float relative_db;
  float exponent;
  float floor_db;
};
constexpr Parameters kLevels[CodecArtifactReducer::kMaxLevel + 1] = {
    {0, 1, 0}, {-9, 1, -9}, {-6, 1, -9}, {-6, 2, -12}};

float DbToPower(float db) {
  return std::pow(10.f, db / 10.f);
}

}  // namespace

CodecArtifactReducer::CodecArtifactReducer(int channels, int sample_rate)
    : channels_(std::max(channels, 1)),
      sample_rate_(sample_rate),
      fft_size_(sample_rate > 50000 ? 2048 : 1024),
      hop_(fft_size_ / 4),
      pairs_((channels_ + 1) / 2) {
  const int n = fft_size_;
  window_.resize(n);
  for (int i = 0; i < n; ++i) {
    // Periodic Hann: with a hop of n / 4, the squared windows add up to 1.5.
    window_[i] = 0.5f - 0.5f * std::cos(2.f * kPi * i / n);
  }
  int bits = 0;
  while ((1 << bits) < n) {
    ++bits;
  }
  bit_reverse_.resize(n);
  for (int i = 0; i < n; ++i) {
    int reversed = 0;
    for (int b = 0; b < bits; ++b) {
      reversed |= ((i >> b) & 1) << (bits - 1 - b);
    }
    bit_reverse_[i] = reversed;
  }
  twiddles_.resize(n / 2);
  for (int i = 0; i < n / 2; ++i) {
    const float angle = -2.f * kPi * i / n;
    twiddles_[i] = {std::cos(angle), std::sin(angle)};
  }
  const int bins = n / 2 + 1;
  half_width_.resize(bins);
  weight_.resize(bins);
  for (int k = 0; k < bins; ++k) {
    half_width_[k] =
        std::max(kMinHalfWidth, static_cast<int>(std::lround(
                                    kRelativeHalfWidth * static_cast<float>(k))));
    const float hz = static_cast<float>(k) * sample_rate / n;
    weight_[k] = std::clamp((hz - kStartHz) / (kFullHz - kStartHz), 0.f, 1.f);
  }
  input_.assign(static_cast<size_t>(n) * channels_, 0.f);
  accumulator_.assign(static_cast<size_t>(n) * channels_, 0.f);
  ready_.assign(static_cast<size_t>(hop_) * channels_, 0.f);
  spectrum_.resize(static_cast<size_t>(pairs_) * n);
  power_.assign(bins, 0.f);
  prefix_.assign(bins + 1, 0.f);
  gain_.assign(bins, 1.f);
  power_smoothing_ =
      1.f - std::exp(-static_cast<float>(hop_) /
                     (kSmoothingSeconds * static_cast<float>(sample_rate)));
}

void CodecArtifactReducer::Reset() {
  state_ = State::kOff;
  fade_position_ = 0;
  filled_ = 0;
  std::fill(input_.begin(), input_.end(), 0.f);
  std::fill(accumulator_.begin(), accumulator_.end(), 0.f);
  std::fill(ready_.begin(), ready_.end(), 0.f);
  std::fill(power_.begin(), power_.end(), 0.f);
}

void CodecArtifactReducer::Fft(std::complex<float>* data, bool inverse) const {
  const int n = fft_size_;
  for (int i = 0; i < n; ++i) {
    const int j = bit_reverse_[i];
    if (j > i) {
      std::swap(data[i], data[j]);
    }
  }
  for (int size = 2; size <= n; size <<= 1) {
    const int half = size / 2;
    const int step = n / size;
    for (int start = 0; start < n; start += size) {
      for (int i = 0; i < half; ++i) {
        std::complex<float> w = twiddles_[i * step];
        if (inverse) {
          w = std::conj(w);
        }
        const std::complex<float> odd = data[start + i + half] * w;
        data[start + i + half] = data[start + i] - odd;
        data[start + i] += odd;
      }
    }
  }
}

void CodecArtifactReducer::RunFrame() {
  const int n = fft_size_;
  const int bins = n / 2 + 1;

  // Two real channels per complex FFT: z = a + i b.
  for (int p = 0; p < pairs_; ++p) {
    std::complex<float>* z = &spectrum_[static_cast<size_t>(p) * n];
    const int a = 2 * p;
    const int b = 2 * p + 1;
    for (int i = 0; i < n; ++i) {
      const float* frame = &input_[static_cast<size_t>(i) * channels_];
      z[i] = {frame[a] * window_[i], b < channels_ ? frame[b] * window_[i] : 0.f};
    }
    Fft(z, false);
  }

  // Power per bin, averaged over the channels: |A|^2 + |B|^2 =
  // (|Z[k]|^2 + |Z[n-k]|^2) / 2.
  const float to_mean = 1.f / static_cast<float>(channels_);
  for (int k = 0; k < bins; ++k) {
    float power = 0;
    for (int p = 0; p < pairs_; ++p) {
      const std::complex<float>* z = &spectrum_[static_cast<size_t>(p) * n];
      power += 0.5f * (std::norm(z[k]) + std::norm(z[(n - k) % n]));
    }
    power_[k] += power_smoothing_ * (power * to_mean - power_[k]);
    prefix_[k + 1] = prefix_[k] + power_[k];
  }

  const Parameters& level = kLevels[parameter_level_];
  const float relative = DbToPower(level.relative_db);
  const float floor = DbToPower(level.floor_db);
  for (int k = 0; k < bins; ++k) {
    if (weight_[k] <= 0.f) {
      gain_[k] = 1.f;
      continue;
    }
    const int low = std::max(0, k - half_width_[k]);
    const int high = std::min(bins - 1, k + half_width_[k]);
    const float mean =
        (prefix_[high + 1] - prefix_[low]) / static_cast<float>(high - low + 1);
    const float ratio = power_[k] / (relative * mean + 1e-24f);
    float gain = 1.f;
    if (ratio < 1.f) {
      gain = std::max(floor, level.exponent == 1.f ? ratio : ratio * ratio);
    }
    // Power gain to amplitude gain, faded in with frequency.
    gain_[k] = 1.f + weight_[k] * (std::sqrt(gain) - 1.f);
  }

  // The gains are real and symmetric, so they apply to z directly.
  const float scale = 1.f / (1.5f * static_cast<float>(n));
  for (int p = 0; p < pairs_; ++p) {
    std::complex<float>* z = &spectrum_[static_cast<size_t>(p) * n];
    z[0] *= gain_[0];
    for (int k = 1; k < bins; ++k) {
      z[k] *= gain_[k];
      if (k != n - k) {
        z[n - k] *= gain_[k];
      }
    }
    Fft(z, true);
  }

  // Overlap-add: drop the hop that went out, add the new frame.
  const size_t hop_samples = static_cast<size_t>(hop_) * channels_;
  const size_t total = static_cast<size_t>(n) * channels_;
  std::memmove(accumulator_.data(), accumulator_.data() + hop_samples,
               (total - hop_samples) * sizeof(float));
  std::fill(accumulator_.begin() + (total - hop_samples), accumulator_.end(),
            0.f);
  for (int p = 0; p < pairs_; ++p) {
    const std::complex<float>* z = &spectrum_[static_cast<size_t>(p) * n];
    const int a = 2 * p;
    const int b = 2 * p + 1;
    for (int i = 0; i < n; ++i) {
      float* out = &accumulator_[static_cast<size_t>(i) * channels_];
      const float w = window_[i] * scale;
      out[a] += z[i].real() * w;
      if (b < channels_) {
        out[b] += z[i].imag() * w;
      }
    }
  }
  std::copy(accumulator_.begin(), accumulator_.begin() + hop_samples,
            ready_.begin());
  std::memmove(input_.data(), input_.data() + hop_samples,
               (total - hop_samples) * sizeof(float));
}

void CodecArtifactReducer::Process(float* samples, int frames, int level) {
  level = std::clamp(level, 0, kMaxLevel);
  if (level > 0) {
    parameter_level_ = level;
  }
  switch (state_) {
    case State::kOff:
      if (level == 0) {
        return;
      }
      Reset();
      state_ = State::kFadingIn;
      break;
    case State::kFadingIn:
    case State::kOn:
      if (level == 0) {
        // From the middle of a fade-in, fade out from where it is.
        const int n = fft_size_;
        fade_position_ = state_ == State::kOn
                             ? 0
                             : n - std::clamp(fade_position_ - n, 0, n);
        state_ = State::kFadingOut;
      }
      break;
    case State::kFadingOut:
      if (level > 0) {
        // The delayed signal is still running: fade back in.
        const int n = fft_size_;
        fade_position_ = 2 * n - fade_position_;
        state_ = State::kFadingIn;
      }
      break;
  }

  const int n = fft_size_;
  const size_t write_offset = static_cast<size_t>(n - hop_) * channels_;
  for (int frame = 0; frame < frames; ++frame) {
    float* x = samples + static_cast<size_t>(frame) * channels_;
    float* in = &input_[write_offset + static_cast<size_t>(filled_) * channels_];
    const float* processed = &ready_[static_cast<size_t>(filled_) * channels_];
    // Share of the delayed, processed signal in the output.
    float wet = 1.f;
    if (state_ == State::kFadingIn) {
      // The delayed signal only exists after n frames; then crossfade.
      wet = std::clamp(static_cast<float>(fade_position_ - n) / n, 0.f, 1.f);
      if (++fade_position_ >= 2 * n) {
        state_ = State::kOn;
      }
    } else if (state_ == State::kFadingOut) {
      wet = 1.f - static_cast<float>(fade_position_) / n;
      ++fade_position_;
    }
    for (int c = 0; c < channels_; ++c) {
      in[c] = x[c];
      x[c] += wet * (processed[c] - x[c]);
    }
    if (++filled_ == hop_) {
      filled_ = 0;
      RunFrame();
    }
    if (state_ == State::kFadingOut && fade_position_ >= n) {
      // Faded out: the rest of the buffer stays direct.
      Reset();
      return;
    }
  }
}

}  // namespace starboard
