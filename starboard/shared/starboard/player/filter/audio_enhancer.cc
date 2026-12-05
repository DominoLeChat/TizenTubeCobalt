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
#include <cstdio>
#include <mutex>

namespace starboard {
namespace {

constexpr float kPi = 3.14159265358979f;

constexpr float kButterworthQ1 = 0.5411961f;
constexpr float kButterworthQ2 = 1.3065630f;
// The treble source band starts at this fraction of the restoration
// frequency.
constexpr float kSourceBandRatio = 0.6f;
// Below this, the treble band is too close to Nyquist to be useful.
constexpr int kMinSampleRate = 32000;
constexpr float kClarityQ = 0.7f;
// Measured: with a mix gain of 1, the regenerated treble sits 11.5 dB below
// the source band. Used to turn the treble level in dB into a mix gain.
constexpr float kTrebleCalibrationDb = 11.5f;
// Peak limiter ceiling (-1 dBFS).
constexpr float kLimiterCeiling = 0.89f;

std::mutex g_settings_mutex;
AudioEnhancerSettings g_settings;

float Clamp(float value, float low, float high) {
  if (!(value == value)) {  // NaN.
    return low;
  }
  return std::clamp(value, low, high);
}

float DbToGain(float db) {
  return std::pow(10.f, db / 20.f);
}

// Rational approximation of tanh(), accurate enough on [-3, 3].
inline float FastTanh(float x) {
  x = std::clamp(x, -3.f, 3.f);
  const float x2 = x * x;
  return x * (27.f + x2) / (27.f + 9.f * x2);
}

}  // namespace

AudioEnhancerSettings AudioEnhancerSettings::Clamped() const {
  AudioEnhancerSettings s = *this;
  s.preamp_db = Clamp(preamp_db, -12.f, 0.f);
  s.bass_db = Clamp(bass_db, 0.f, 15.f);
  s.bass_hz = Clamp(bass_hz, 30.f, 250.f);
  s.clarity_db = Clamp(clarity_db, 0.f, 12.f);
  s.clarity_hz = Clamp(clarity_hz, 500.f, 8000.f);
  s.treble_db = treble_db < -40.f ? kTrebleOffDb : Clamp(treble_db, -40.f, 0.f);
  s.treble_hz = Clamp(treble_hz, 6000.f, 18000.f);
  s.width_db = Clamp(width_db, 0.f, 12.f);
  return s;
}

bool AudioEnhancerSettings::HasEffect() const {
  return preamp_db < 0.f || bass_db > 0.f || clarity_db > 0.f ||
         IsTrebleOn() || width_db > 0.f;
}

bool AudioEnhancerSettings::operator==(
    const AudioEnhancerSettings& other) const {
  return enabled == other.enabled && preamp_db == other.preamp_db &&
         bass_db == other.bass_db && bass_hz == other.bass_hz &&
         clarity_db == other.clarity_db && clarity_hz == other.clarity_hz &&
         treble_db == other.treble_db && treble_hz == other.treble_hz &&
         width_db == other.width_db;
}

std::string AudioEnhancerSettings::ToString() const {
  char buffer[256];
  snprintf(buffer, sizeof(buffer),
           "enabled=%d preamp=%.1fdB bass=%+.1fdB@%.0fHz "
           "clarity=%+.1fdB@%.0fHz treble=%s@%.0fHz width=%+.1fdB",
           enabled ? 1 : 0, preamp_db, bass_db, bass_hz, clarity_db,
           clarity_hz,
           IsTrebleOn() ? (std::to_string(static_cast<int>(treble_db)) + "dB")
                              .c_str()
                        : "off",
           treble_hz, width_db);
  return buffer;
}

void SetAudioEnhancerSettings(const AudioEnhancerSettings& settings) {
  std::lock_guard lock(g_settings_mutex);
  g_settings = settings.Clamped();
}

AudioEnhancerSettings GetAudioEnhancerSettings() {
  std::lock_guard lock(g_settings_mutex);
  return g_settings;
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

AudioEnhancer::AudioEnhancer(int channels, int sample_rate)
    : channels_(channels),
      sample_rate_(sample_rate),
      supported_(channels > 0 && sample_rate >= kMinSampleRate),
      lfe_channel_(channels == 6 ? 3 : -1) {
  if (!supported_) {
    return;
  }
  states_.resize(channels);
  const float rate = static_cast<float>(sample_rate);
  envelope_attack_ = 1.f - std::exp(-1.f / (0.001f * rate));
  envelope_release_ = 1.f - std::exp(-1.f / (0.050f * rate));
  gain_smoothing_ = 1.f - std::exp(-1.f / (0.020f * rate));
  limiter_release_ = 1.f - std::exp(-1.f / (0.150f * rate));
}

void AudioEnhancer::UpdateFilters(const AudioEnhancerSettings& settings) {
  const bool rebuild_all = !filters_built_;
  const AudioEnhancerSettings& old = filter_settings_;
  // The treble restoration frequency must stay below Nyquist.
  const float treble_hz =
      std::min(settings.treble_hz, 0.42f * static_cast<float>(sample_rate_));
  if (rebuild_all || settings.bass_db != old.bass_db ||
      settings.bass_hz != old.bass_hz) {
    const Biquad shelf =
        MakeLowShelf(sample_rate_, settings.bass_hz, settings.bass_db);
    for (auto& state : states_) {
      state.bass_shelf.SetCoefficients(shelf);
    }
  }
  if (rebuild_all || settings.clarity_db != old.clarity_db ||
      settings.clarity_hz != old.clarity_hz) {
    const Biquad peak = MakePeaking(sample_rate_, settings.clarity_hz,
                                    kClarityQ, settings.clarity_db);
    for (auto& state : states_) {
      state.clarity_peak.SetCoefficients(peak);
    }
  }
  if (rebuild_all || settings.treble_hz != old.treble_hz) {
    const float source_hz = treble_hz * kSourceBandRatio;
    const Biquad source[2] = {
        MakeHighPass(sample_rate_, source_hz, kButterworthQ1),
        MakeHighPass(sample_rate_, source_hz, kButterworthQ2)};
    const Biquad harmonic[2] = {
        MakeHighPass(sample_rate_, treble_hz, kButterworthQ1),
        MakeHighPass(sample_rate_, treble_hz, kButterworthQ2)};
    for (auto& state : states_) {
      for (int i = 0; i < 2; ++i) {
        state.source_hp[i].SetCoefficients(source[i]);
        state.harmonic_hp[i].SetCoefficients(harmonic[i]);
      }
    }
  }
  filter_settings_ = settings;
  filters_built_ = true;
}

void AudioEnhancer::Reset() {
  for (auto& state : states_) {
    state.bass_shelf.Clear();
    state.clarity_peak.Clear();
    for (int i = 0; i < 2; ++i) {
      state.source_hp[i].Clear();
      state.harmonic_hp[i].Clear();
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
                            const AudioEnhancerSettings& requested) {
  if (!supported_ || !samples || frames <= 0) {
    return;
  }

  const AudioEnhancerSettings clamped = requested.Clamped();
  const bool enabled = clamped.IsEnabled();
  const bool gains_are_neutral =
      std::fabs(preamp_gain_ - 1.f) < 1e-4f && treble_gain_ < 1e-4f &&
      std::fabs(side_gain_ - 1.f) < 1e-4f && limiter_gain_ > 1.f - 1e-4f;
  if (!enabled && gains_are_neutral) {
    // Fully off: leave the audio bit-exact and cost nothing.
    preamp_gain_ = 1;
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
  AudioEnhancerSettings settings = clamped;
  if (!enabled) {
    settings.preamp_db = 0;
    settings.bass_db = 0;
    settings.clarity_db = 0;
    settings.treble_db = AudioEnhancerSettings::kTrebleOffDb;
    settings.width_db = 0;
  }
  UpdateFilters(settings);
  const bool bass_active = settings.bass_db > 0.f;
  const bool clarity_active = settings.clarity_db > 0.f;

  const float target_preamp_gain = DbToGain(settings.preamp_db);
  const float target_treble_gain =
      settings.IsTrebleOn()
          ? DbToGain(settings.treble_db + kTrebleCalibrationDb)
          : 0.f;
  const float target_side_gain =
      channels_ == 2 ? DbToGain(settings.width_db) : 1.f;

  for (int frame = 0; frame < frames; ++frame) {
    preamp_gain_ += gain_smoothing_ * (target_preamp_gain - preamp_gain_);
    treble_gain_ += gain_smoothing_ * (target_treble_gain - treble_gain_);
    side_gain_ += gain_smoothing_ * (target_side_gain - side_gain_);

    float* frame_samples = samples + static_cast<size_t>(frame) * channels_;

    for (int channel = 0; channel < channels_; ++channel) {
      float input = frame_samples[channel] * preamp_gain_;
      if (channel == lfe_channel_) {
        frame_samples[channel] = input;
        continue;
      }
      ChannelState& state = states_[channel];

      if (bass_active) {
        input = state.bass_shelf.Run(input);
      }
      if (clarity_active) {
        input = state.clarity_peak.Run(input);
      }

      // Upper band that survives lossy compression.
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

      // Keep only the new content above the restoration frequency.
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
