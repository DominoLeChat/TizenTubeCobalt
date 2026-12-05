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
#include <atomic>
#include <cmath>

namespace starboard {
namespace {

constexpr float kPi = 3.14159265358979f;

// The band that feeds the harmonic generator, and the band the generated
// harmonics are kept in. 4th-order Butterworth high-passes (two biquads).
constexpr float kSourceBandHz = 5500.f;
constexpr float kHarmonicBandHz = 9000.f;
constexpr float kButterworthQ1 = 0.5411961f;
constexpr float kButterworthQ2 = 1.3065630f;
// Below this, the treble band is too close to Nyquist to be useful.
constexpr int kMinSampleRate = 32000;

// Mix level of the regenerated treble at 100%, relative to the source band.
constexpr float kMaxTrebleGain = 1.2f;
// Side gain at 100% stereo width.
constexpr float kMaxExtraSideGain = 0.6f;

// Tone controls at 100%.
constexpr float kBassShelfHz = 100.f;
constexpr float kMaxBassDb = 9.f;
constexpr float kClarityHz = 3000.f;
constexpr float kClarityQ = 0.7f;
constexpr float kMaxClarityDb = 5.f;

// Peak limiter ceiling (-1 dBFS).
constexpr float kLimiterCeiling = 0.89f;

std::atomic<bool> g_enabled{false};
std::atomic<int> g_bass{0};
std::atomic<int> g_clarity{0};
std::atomic<int> g_treble_restoration{0};
std::atomic<int> g_stereo_width{0};

int ClampPercent(int value) {
  return std::clamp(value, 0, 100);
}

// Rational approximation of tanh(), accurate enough on [-3, 3].
inline float FastTanh(float x) {
  x = std::clamp(x, -3.f, 3.f);
  const float x2 = x * x;
  return x * (27.f + x2) / (27.f + 9.f * x2);
}


}  // namespace

void SetAudioEnhancerSettings(const AudioEnhancerSettings& settings) {
  g_enabled.store(settings.enabled, std::memory_order_relaxed);
  g_bass.store(ClampPercent(settings.bass), std::memory_order_relaxed);
  g_clarity.store(ClampPercent(settings.clarity), std::memory_order_relaxed);
  g_treble_restoration.store(ClampPercent(settings.treble_restoration),
                             std::memory_order_relaxed);
  g_stereo_width.store(ClampPercent(settings.stereo_width),
                       std::memory_order_relaxed);
}

AudioEnhancerSettings GetAudioEnhancerSettings() {
  AudioEnhancerSettings settings;
  settings.enabled = g_enabled.load(std::memory_order_relaxed);
  settings.bass = g_bass.load(std::memory_order_relaxed);
  settings.clarity = g_clarity.load(std::memory_order_relaxed);
  settings.treble_restoration =
      g_treble_restoration.load(std::memory_order_relaxed);
  settings.stereo_width = g_stereo_width.load(std::memory_order_relaxed);
  return settings;
}

// static
AudioEnhancer::Biquad AudioEnhancer::MakeHighPass(int sample_rate,
                                                  float frequency,
                                                  float q) {
  // RBJ audio EQ cookbook high-pass.
  const float w0 = 2.f * kPi * frequency / static_cast<float>(sample_rate);
  const float cos_w0 = std::cos(w0);
  const float alpha = std::sin(w0) / (2.f * q);
  const float a0 = 1.f + alpha;
  Biquad biquad;
  biquad.b0 = (1.f + cos_w0) / 2.f / a0;
  biquad.b1 = -(1.f + cos_w0) / a0;
  biquad.b2 = (1.f + cos_w0) / 2.f / a0;
  biquad.a1 = -2.f * cos_w0 / a0;
  biquad.a2 = (1.f - alpha) / a0;
  return biquad;
}

// static
AudioEnhancer::Biquad AudioEnhancer::MakeLowShelf(int sample_rate,
                                                  float frequency,
                                                  float gain_db) {
  // RBJ audio EQ cookbook low shelf, shelf slope 1.
  const float a = std::pow(10.f, gain_db / 40.f);
  const float w0 = 2.f * kPi * frequency / static_cast<float>(sample_rate);
  const float cos_w0 = std::cos(w0);
  const float alpha = std::sin(w0) / 2.f * std::sqrt(2.f);
  const float two_sqrt_a_alpha = 2.f * std::sqrt(a) * alpha;
  const float a0 = (a + 1.f) + (a - 1.f) * cos_w0 + two_sqrt_a_alpha;
  Biquad biquad;
  biquad.b0 = a * ((a + 1.f) - (a - 1.f) * cos_w0 + two_sqrt_a_alpha) / a0;
  biquad.b1 = 2.f * a * ((a - 1.f) - (a + 1.f) * cos_w0) / a0;
  biquad.b2 = a * ((a + 1.f) - (a - 1.f) * cos_w0 - two_sqrt_a_alpha) / a0;
  biquad.a1 = -2.f * ((a - 1.f) + (a + 1.f) * cos_w0) / a0;
  biquad.a2 = ((a + 1.f) + (a - 1.f) * cos_w0 - two_sqrt_a_alpha) / a0;
  return biquad;
}

// static
AudioEnhancer::Biquad AudioEnhancer::MakePeaking(int sample_rate,
                                                 float frequency,
                                                 float q,
                                                 float gain_db) {
  // RBJ audio EQ cookbook peaking EQ.
  const float a = std::pow(10.f, gain_db / 40.f);
  const float w0 = 2.f * kPi * frequency / static_cast<float>(sample_rate);
  const float cos_w0 = std::cos(w0);
  const float alpha = std::sin(w0) / (2.f * q);
  const float a0 = 1.f + alpha / a;
  Biquad biquad;
  biquad.b0 = (1.f + alpha * a) / a0;
  biquad.b1 = -2.f * cos_w0 / a0;
  biquad.b2 = (1.f - alpha * a) / a0;
  biquad.a1 = -2.f * cos_w0 / a0;
  biquad.a2 = (1.f - alpha / a) / a0;
  return biquad;
}

void AudioEnhancer::UpdateToneFilters(int bass, int clarity) {
  if (bass == bass_ && clarity == clarity_) {
    return;
  }
  // Only the coefficients change: the filter memory is kept so that the
  // change doesn't click.
  const Biquad bass_shelf =
      MakeLowShelf(sample_rate_, kBassShelfHz, kMaxBassDb * bass / 100.f);
  const Biquad clarity_peak = MakePeaking(sample_rate_, kClarityHz, kClarityQ,
                                          kMaxClarityDb * clarity / 100.f);
  for (auto& state : states_) {
    auto copy_coefficients = [](const Biquad& from, Biquad* to) {
      to->b0 = from.b0;
      to->b1 = from.b1;
      to->b2 = from.b2;
      to->a1 = from.a1;
      to->a2 = from.a2;
    };
    copy_coefficients(bass_shelf, &state.bass_shelf);
    copy_coefficients(clarity_peak, &state.clarity_peak);
  }
  bass_ = bass;
  clarity_ = clarity;
}

AudioEnhancer::AudioEnhancer(int channels, int sample_rate)
    : channels_(channels),
      sample_rate_(sample_rate),
      supported_(channels > 0 && sample_rate >= kMinSampleRate),
      lfe_channel_(channels == 6 ? 3 : -1) {
  if (!supported_) {
    return;
  }
  ChannelState state;
  state.source_hp[0] = MakeHighPass(sample_rate, kSourceBandHz, kButterworthQ1);
  state.source_hp[1] = MakeHighPass(sample_rate, kSourceBandHz, kButterworthQ2);
  state.harmonic_hp[0] =
      MakeHighPass(sample_rate, kHarmonicBandHz, kButterworthQ1);
  state.harmonic_hp[1] =
      MakeHighPass(sample_rate, kHarmonicBandHz, kButterworthQ2);
  states_.assign(channels, state);

  const float rate = static_cast<float>(sample_rate);
  envelope_attack_ = 1.f - std::exp(-1.f / (0.001f * rate));
  envelope_release_ = 1.f - std::exp(-1.f / (0.050f * rate));
  gain_smoothing_ = 1.f - std::exp(-1.f / (0.020f * rate));
  limiter_release_ = 1.f - std::exp(-1.f / (0.150f * rate));
  UpdateToneFilters(0, 0);
}

void AudioEnhancer::Reset() {
  for (auto& state : states_) {
    state.bass_shelf.Clear();
    state.clarity_peak.Clear();
    for (auto& biquad : state.source_hp) {
      biquad.Clear();
    }
    for (auto& biquad : state.harmonic_hp) {
      biquad.Clear();
    }
    state.envelope = 0;
  }
  limiter_gain_ = 1;
}

void AudioEnhancer::Process(float* samples, int frames) {
  Process(samples, frames, GetAudioEnhancerSettings());
}

void AudioEnhancer::Process(float* samples,
                            int frames,
                            const AudioEnhancerSettings& settings) {
  if (!supported_ || !samples || frames <= 0) {
    return;
  }

  const bool enabled = settings.IsEnabled();
  const bool gains_are_neutral = treble_gain_ < 1e-4f &&
                                 std::fabs(side_gain_ - 1.f) < 1e-4f &&
                                 limiter_gain_ > 1.f - 1e-4f;
  if (!enabled && gains_are_neutral) {
    // Fully off: leave the audio bit-exact and cost nothing.
    treble_gain_ = 0;
    side_gain_ = 1;
    limiter_gain_ = 1;
    was_enabled_ = false;
    return;
  }
  if (enabled && !was_enabled_) {
    // The filters didn't see the audio while off: drop their stale state.
    Reset();
    was_enabled_ = true;
  }

  // While switching off, everything glides back to neutral before the bypass
  // above kicks in.
  const int bass = enabled ? ClampPercent(settings.bass) : 0;
  const int clarity = enabled ? ClampPercent(settings.clarity) : 0;
  const int treble = enabled ? ClampPercent(settings.treble_restoration) : 0;
  const int width = enabled ? ClampPercent(settings.stereo_width) : 0;
  UpdateToneFilters(bass, clarity);
  const bool tone_active = bass > 0 || clarity > 0;

  const float target_treble_gain = kMaxTrebleGain * treble / 100.f;
  const float target_side_gain =
      channels_ == 2 ? 1.f + kMaxExtraSideGain * width / 100.f : 1.f;

  for (int frame = 0; frame < frames; ++frame) {
    treble_gain_ += gain_smoothing_ * (target_treble_gain - treble_gain_);
    side_gain_ += gain_smoothing_ * (target_side_gain - side_gain_);

    float* frame_samples = samples + static_cast<size_t>(frame) * channels_;

    for (int channel = 0; channel < channels_; ++channel) {
      if (channel == lfe_channel_) {
        continue;
      }
      ChannelState& state = states_[channel];
      float input = frame_samples[channel];

      if (tone_active) {
        input = state.clarity_peak.Run(state.bass_shelf.Run(input));
      }

      // Upper mid band that survives lossy compression.
      const float band = state.source_hp[1].Run(state.source_hp[0].Run(input));

      // Follow its level, then shape the level-normalized band so that the
      // harmonics don't depend on loudness. |u| adds the octave above
      // (even harmonics), tanh() the odd ones.
      const float magnitude = std::fabs(band);
      const float coefficient =
          magnitude > state.envelope ? envelope_attack_ : envelope_release_;
      state.envelope += coefficient * (magnitude - state.envelope);
      const float envelope = state.envelope;
      const float normalized = band / (envelope + 1e-5f);
      const float shaped =
          0.6f * std::fabs(normalized) + 0.4f * FastTanh(1.5f * normalized);

      // Keep only the new content above the harmonic band edge.
      const float harmonics = state.harmonic_hp[1].Run(
          state.harmonic_hp[0].Run(shaped * envelope));

      frame_samples[channel] = input + treble_gain_ * harmonics;
    }

    if (channels_ == 2) {
      const float mid = 0.5f * (frame_samples[0] + frame_samples[1]);
      const float side = 0.5f * (frame_samples[0] - frame_samples[1]);
      frame_samples[0] = mid + side_gain_ * side;
      frame_samples[1] = mid - side_gain_ * side;
    }

    // Peak limiter: instant attack, smooth release.
    float peak = 0;
    for (int channel = 0; channel < channels_; ++channel) {
      peak = std::max(peak, std::fabs(frame_samples[channel]));
    }
    const float target_gain =
        peak > kLimiterCeiling ? kLimiterCeiling / peak : 1.f;
    if (target_gain < limiter_gain_) {
      limiter_gain_ = target_gain;
    } else {
      limiter_gain_ += limiter_release_ * (target_gain - limiter_gain_);
      // The release step gets lost in float rounding close to 1: snap.
      if (target_gain - limiter_gain_ < 1e-3f) {
        limiter_gain_ = target_gain;
      }
    }
    for (int channel = 0; channel < channels_; ++channel) {
      frame_samples[channel] =
          std::clamp(frame_samples[channel] * limiter_gain_, -1.f, 1.f);
    }
  }
}

}  // namespace starboard
