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
#include <cstring>

namespace starboard {
namespace {

#include "starboard/shared/starboard/player/filter/audio_upscaler_model.inc"

static_assert(kInputs == AudioUpscaler::kFeatureCount, "model inputs");
static_assert(kOutputs == 3, "model outputs");

constexpr float kPi = 3.14159265358979f;
// The features and the model are defined on the bins of a 1024-point FFT at
// 48 kHz (46.9 Hz); other rates use the FFT size closest to that resolution.
constexpr float kFirstHz = 2000.f;
constexpr float kLastHz = 20000.f;
constexpr float kReferenceNyquist = 24000.f;
constexpr float kSmoothingSeconds = 0.020f;
constexpr float kNeighbourhood = 0.08f;  // Half width, fraction of the bin.
constexpr float kEpsilon = 1e-10f;
// Scales the gains (in dB) and the added noise (in power). Level 2 is the
// trained model as is.
constexpr float kStrength[AudioUpscaler::kMaxLevel + 1] = {0, 0.6f, 1.f,
                                                           1.3f};

inline float Db(float power) {
  return 10.f * std::log10(power + kEpsilon);
}

inline float Sigmoid(float x) {
  return 1.f / (1.f + std::exp(-x));
}

}  // namespace

// static
void AudioUpscaler::PredictBins(const float* features,
                                int count,
                                int stride,
                                float* hidden1,
                                float* hidden2,
                                float* outputs) {
  auto layer = [count, stride](const float* in, int inputs, const float* w,
                               const float* bias, int units, bool relu,
                               float* out) {
    for (int o = 0; o < units; ++o) {
      float* row = out + static_cast<size_t>(o) * stride;
      std::fill(row, row + count, bias[o]);
      for (int i = 0; i < inputs; ++i) {
        const float weight = w[o * inputs + i];
        const float* x = in + static_cast<size_t>(i) * stride;
        for (int j = 0; j < count; ++j) {
          row[j] += weight * x[j];
        }
      }
      if (relu) {
        for (int j = 0; j < count; ++j) {
          row[j] = std::max(row[j], 0.f);
        }
      }
    }
  };
  layer(features, kInputs, kLayer1Weights, kLayer1Bias, kHidden, true,
        hidden1);
  layer(hidden1, kHidden, kLayer2Weights, kLayer2Bias, kHidden, true,
        hidden2);
  layer(hidden2, kHidden, kLayer3Weights, kLayer3Bias, kOutputs, false,
        outputs);
}

// static
void AudioUpscaler::Predict(const float* features,
                            float* gain_db,
                            float* fill_db,
                            float* extension_db) {
  float hidden1[kHidden];
  float hidden2[kHidden];
  float out[kOutputs];
  PredictBins(features, 1, 1, hidden1, hidden2, out);
  *gain_db = 12.f * std::tanh(out[0] / 3.f);
  *fill_db = -40.f + 40.f * Sigmoid(out[1]);
  *extension_db = -60.f + 60.f * Sigmoid(out[2]);
}

AudioUpscaler::AudioUpscaler(int channels, int sample_rate)
    : channels_(std::max(channels, 1)),
      fft_size_(sample_rate > 72000 ? 2048 : 1024),
      hop_(fft_size_ / 4),
      pairs_((channels_ + 1) / 2),
      bins_(fft_size_ / 2 + 1) {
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

  const float bin_hz = static_cast<float>(sample_rate) / n;
  first_bin_ = std::clamp(static_cast<int>(std::lround(kFirstHz / bin_hz)), 1,
                          bins_ - 1);
  last_bin_ = std::clamp(static_cast<int>(std::lround(kLastHz / bin_hz)),
                         first_bin_, bins_ - 1);
  low_.resize(bins_);
  high_.resize(bins_);
  octave_below_.resize(bins_);
  quarter_above_.resize(bins_);
  frequency_.resize(bins_);
  for (int k = 0; k < bins_; ++k) {
    // Rounded half to even, like the training code (numpy).
    const int half = std::max(
        2, static_cast<int>(std::nearbyint(kNeighbourhood * static_cast<float>(k))));
    low_[k] = std::max(0, k - half);
    high_[k] = std::min(bins_ - 1, k + half);
    octave_below_[k] = std::max(1, k / 2);
    quarter_above_[k] = std::min(
        bins_ - 1, static_cast<int>(std::nearbyint(1.25f * static_cast<float>(k))));
    frequency_[k] = static_cast<float>(k) * bin_hz / kReferenceNyquist;
  }

  input_.assign(static_cast<size_t>(n) * channels_, 0.f);
  accumulator_.assign(static_cast<size_t>(n) * channels_, 0.f);
  ready_.assign(static_cast<size_t>(hop_) * channels_, 0.f);
  spectrum_.resize(static_cast<size_t>(pairs_) * n);
  power_.assign(bins_, 0.f);
  smoothed_.assign(bins_, 0.f);
  prefix_.assign(bins_ + 1, 0.0);
  log_prefix_.assign(bins_ + 1, 0.0);
  mean_.assign(bins_, 0.f);
  mean_db_.assign(bins_, 0.f);
  previous_mean_db_.assign(bins_, 0.f);
  previous_relative_.assign(bins_, 0.f);
  previous_relative2_.assign(bins_, 0.f);
  relative_.assign(bins_, 0.f);
  amplitude_.assign(bins_, 1.f);
  fill_.assign(bins_, 0.f);
  const size_t stride = static_cast<size_t>(last_bin_ - first_bin_);
  features_.assign(kFeatureCount * stride, 0.f);
  hidden1_.assign(kHidden * stride, 0.f);
  hidden2_.assign(kHidden * stride, 0.f);
  outputs_.assign(kOutputs * stride, 0.f);
  smoothing_ = 1.f - std::exp(-static_cast<float>(hop_) /
                              (kSmoothingSeconds * static_cast<float>(sample_rate)));
}

void AudioUpscaler::Reset() {
  state_ = State::kOff;
  fade_position_ = 0;
  filled_ = 0;
  has_previous_ = false;
  std::fill(input_.begin(), input_.end(), 0.f);
  std::fill(accumulator_.begin(), accumulator_.end(), 0.f);
  std::fill(ready_.begin(), ready_.end(), 0.f);
  std::fill(smoothed_.begin(), smoothed_.end(), 0.f);
}

float AudioUpscaler::NextRandom() {
  // xorshift32, uniform in [0, 1).
  random_ ^= random_ << 13;
  random_ ^= random_ >> 17;
  random_ ^= random_ << 5;
  return static_cast<float>(random_ >> 8) * (1.f / 16777216.f);
}

void AudioUpscaler::Fft(std::complex<float>* data, bool inverse) const {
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

void AudioUpscaler::RunFrame() {
  const int n = fft_size_;
  const int bins = bins_;

  // Two real channels per complex FFT: z = a + i b.
  for (int p = 0; p < pairs_; ++p) {
    std::complex<float>* z = &spectrum_[static_cast<size_t>(p) * n];
    const int a = 2 * p;
    const int b = 2 * p + 1;
    for (int i = 0; i < n; ++i) {
      const float* frame = &input_[static_cast<size_t>(i) * channels_];
      z[i] = {frame[a] * window_[i],
              b < channels_ ? frame[b] * window_[i] : 0.f};
    }
    Fft(z, false);
  }

  // Power per bin, averaged over the channels: |A|^2 + |B|^2 =
  // (|Z[k]|^2 + |Z[n-k]|^2) / 2.
  const float to_mean = 1.f / static_cast<float>(channels_);
  double total = 0;
  for (int k = 0; k < bins; ++k) {
    float power = 0;
    for (int p = 0; p < pairs_; ++p) {
      const std::complex<float>* z = &spectrum_[static_cast<size_t>(p) * n];
      power += 0.5f * (std::norm(z[k]) + std::norm(z[(n - k) % n]));
    }
    power *= to_mean;
    power_[k] = power;
    smoothed_[k] += smoothing_ * (power - smoothed_[k]);
    prefix_[k + 1] = prefix_[k] + power;
    log_prefix_[k + 1] = log_prefix_[k] + std::log(power + kEpsilon);
    total += power;
  }
  const float frame_db = Db(static_cast<float>(total / bins));
  for (int k = 0; k < bins; ++k) {
    const float count = static_cast<float>(high_[k] - low_[k] + 1);
    mean_[k] = static_cast<float>(
        (prefix_[high_[k] + 1] - prefix_[low_[k]]) / count);
    mean_db_[k] = Db(mean_[k]);
    relative_[k] = std::clamp(Db(power_[k]) - mean_db_[k], -40.f, 20.f);
  }
  if (!has_previous_) {
    previous_relative_ = relative_;
    previous_relative2_ = relative_;
    previous_mean_db_ = mean_db_;
    has_previous_ = true;
  }

  const int count = last_bin_ - first_bin_;
  float* features = features_.data();
  for (int j = 0; j < count; ++j) {
    const int k = first_bin_ + j;
    const float bins_in = static_cast<float>(high_[k] - low_[k] + 1);
    const float geometric = static_cast<float>(
        std::exp((log_prefix_[high_[k] + 1] - log_prefix_[low_[k]]) / bins_in));
    const float flatness =
        10.f * std::log10(geometric / (mean_[k] + kEpsilon) + 1e-12f);
    const float values[kFeatureCount] = {
        relative_[k] / 10.f,
        previous_relative_[k] / 10.f,
        previous_relative2_[k] / 10.f,
        std::clamp(Db(smoothed_[k]) - mean_db_[k], -40.f, 20.f) / 10.f,
        std::clamp(mean_db_[k] - frame_db, -80.f, 20.f) / 20.f,
        std::clamp(mean_db_[k] - mean_db_[octave_below_[k]], -60.f, 20.f) /
            20.f,
        std::clamp(mean_db_[quarter_above_[k]] - mean_db_[k], -60.f, 20.f) /
            20.f,
        std::clamp(flatness, -30.f, 0.f) / 10.f,
        std::clamp(mean_db_[k] - previous_mean_db_[k], -20.f, 20.f) / 10.f,
        frequency_[k]};
    for (int f = 0; f < kFeatureCount; ++f) {
      features[static_cast<size_t>(f) * count + j] = values[f];
    }
  }
  PredictBins(features, count, count, hidden1_.data(), hidden2_.data(),
              outputs_.data());
  const float* gain_out = outputs_.data();
  const float* fill_out = gain_out + count;
  const float* extension_out = fill_out + count;
  constexpr float kDbToLog = 0.230258509f;  // ln(10) / 10.
  for (int j = 0; j < count; ++j) {
    const int k = first_bin_ + j;
    const float gain_db = 12.f * std::tanh(gain_out[j] / 3.f);
    const float fill_db = -40.f + 40.f * Sigmoid(fill_out[j]);
    const float extension_db = -60.f + 60.f * Sigmoid(extension_out[j]);
    amplitude_[k] = std::exp(0.5f * kDbToLog * strength_ * gain_db);
    fill_[k] = strength_ *
               (mean_[k] * std::exp(kDbToLog * fill_db) +
                mean_[octave_below_[k]] * std::exp(kDbToLog * extension_db));
  }
  // Two frames of history for the next frame's features.
  previous_relative2_.swap(previous_relative_);
  previous_relative_.swap(relative_);
  previous_mean_db_.swap(mean_db_);

  // Gains and noise on each channel. The noise has the same phase in every
  // channel and each channel's share of the bin's power.
  for (int k = first_bin_; k < last_bin_; ++k) {
    const float phase = 2.f * kPi * NextRandom();
    const std::complex<float> rotation(std::cos(phase), std::sin(phase));
    const float per_share = fill_[k] / (power_[k] + 1e-20f);
    for (int p = 0; p < pairs_; ++p) {
      std::complex<float>* z = &spectrum_[static_cast<size_t>(p) * n];
      const std::complex<float> mirror = std::conj(z[n - k]);
      std::complex<float> a = 0.5f * (z[k] + mirror);
      std::complex<float> b = std::complex<float>(0.f, -0.5f) * (z[k] - mirror);
      const float noise_a = std::sqrt(per_share * std::norm(a));
      const float noise_b = std::sqrt(per_share * std::norm(b));
      a = a * amplitude_[k] + noise_a * rotation;
      b = b * amplitude_[k] + noise_b * rotation;
      const std::complex<float> i(0.f, 1.f);
      z[k] = a + i * b;
      z[n - k] = std::conj(a) + i * std::conj(b);
    }
  }

  const float scale = 1.f / (1.5f * static_cast<float>(n));
  for (int p = 0; p < pairs_; ++p) {
    Fft(&spectrum_[static_cast<size_t>(p) * n], true);
  }

  // Overlap-add: drop the hop that went out, add the new frame.
  const size_t hop_samples = static_cast<size_t>(hop_) * channels_;
  const size_t total_samples = static_cast<size_t>(n) * channels_;
  std::memmove(accumulator_.data(), accumulator_.data() + hop_samples,
               (total_samples - hop_samples) * sizeof(float));
  std::fill(accumulator_.begin() + (total_samples - hop_samples),
            accumulator_.end(), 0.f);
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
               (total_samples - hop_samples) * sizeof(float));
}

void AudioUpscaler::Process(float* samples, int frames, int level) {
  level = std::clamp(level, 0, kMaxLevel);
  if (level > 0) {
    strength_ = kStrength[level];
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
