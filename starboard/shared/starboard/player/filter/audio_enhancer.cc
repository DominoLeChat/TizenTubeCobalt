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

using Settings = AudioEnhancerSettings;

constexpr float kPi = 3.14159265358979f;

constexpr float kButterworthQ1 = 0.5411961f;
constexpr float kButterworthQ2 = 1.3065630f;
constexpr float kEqQ = 1.41f;  // One octave.
constexpr float kClarityQ = 0.7f;
// Below this, the treble band is too close to Nyquist to be useful.
constexpr int kMinSampleRate = 32000;
// The treble source band starts at this fraction of the restoration
// frequency.
constexpr float kTrebleSourceRatio = 0.6f;
// Measured: with a mix gain of 1, the regenerated treble sits 11.5 dB below
// the source band. Turns the treble level in dB into a mix gain.
constexpr float kTrebleCalibrationDb = 11.5f;
// Dynamic bass: above this level of the bass band (-18 dBFS) the boost backs
// off, so that the added bass never exceeds |boost * threshold|.
constexpr float kDynamicBassThreshold = 0.125f;
// Psychoacoustic bass: mix of the harmonics per unit of (linear boost - 1).
constexpr float kPsychoacousticMix = 0.35f;
// Sonic maximizer (BBE-like): crossovers, delays of the low and mid bands
// behind the treble, and per level the treble boost and the bass contour.
constexpr float kSonicLowHz = 150.f;
constexpr float kSonicHighHz = 2400.f;
constexpr float kSonicLowDelaySeconds = 0.0025f;
constexpr float kSonicMidDelaySeconds = 0.0005f;
constexpr float kSonicTrebleDb[] = {0, 3, 6, 9};
constexpr float kSonicBassDb[] = {0, 1.5f, 3, 4.5f};
// Above this treble level (-20 dBFS) the treble boost backs off.
constexpr float kSonicThreshold = 0.1f;
// Exciter (Aphex-like): source band, harmonics band, and mix per level.
constexpr float kExciterSourceHz = 3000.f;
constexpr float kExciterHarmonicHz = 5000.f;
constexpr float kExciterMix[] = {0, 0.12f, 0.2f, 0.32f};
// Normalization doesn't react to silence below this RMS level.
constexpr float kAgcGateDb = -60.f;
constexpr float kAgcMinGainDb = -12.f;
// Peak limiter ceiling (-1 dBFS).
constexpr float kLimiterCeiling = 0.89f;
// Below this gain (-0.05 dB) the limiter counts as working.
constexpr float kLimiterActiveGain = 0.9943f;

std::mutex g_settings_mutex;
Settings g_settings;

float Clamp(float value, float low, float high) {
  if (!(value == value)) {  // NaN.
    return low;
  }
  return std::clamp(value, low, high);
}

float DbToGain(float db) {
  return std::pow(10.f, db / 20.f);
}

float GainToDb(float gain) {
  return 20.f * std::log10(gain + 1e-9f);
}

float OnePole(float seconds, int sample_rate) {
  return 1.f - std::exp(-1.f / (seconds * static_cast<float>(sample_rate)));
}

// Rational approximation of tanh(), accurate enough on [-3, 3].
inline float FastTanh(float x) {
  x = std::clamp(x, -3.f, 3.f);
  const float x2 = x * x;
  return x * (27.f + x2) / (27.f + 9.f * x2);
}

// Level-normalized waveshaper: |u| adds the octave above (even harmonics),
// tanh() the odd ones.
inline float Shape(float normalized) {
  return 0.6f * std::fabs(normalized) + 0.4f * FastTanh(1.5f * normalized);
}

struct CrossfeedPreset {
  float frequency;
  float level_db;
};
constexpr CrossfeedPreset kCrossfeedPresets[] = {{0, 0},
                                                 {650.f, -9.5f},
                                                 {700.f, -6.f},
                                                 {700.f, -4.5f}};

}  // namespace

// static
Settings Settings::FromValues(const double* values, size_t count) {
  Settings s;
  auto value = [&](size_t index, float fallback) {
    return index < count && values ? static_cast<float>(values[index])
                                   : fallback;
  };
  size_t i = 0;
  s.enabled = value(i++, 0) != 0;
  s.preamp_db = value(i++, s.preamp_db);
  for (int band = 0; band < kEqBands; ++band) {
    s.eq_db[band] = value(i++, 0);
  }
  s.bass_mode = static_cast<int>(std::lround(value(i++, s.bass_mode)));
  s.bass_db = value(i++, s.bass_db);
  s.bass_hz = value(i++, s.bass_hz);
  s.clarity_db = value(i++, s.clarity_db);
  s.clarity_hz = value(i++, s.clarity_hz);
  s.treble_db = value(i++, s.treble_db);
  s.treble_hz = value(i++, s.treble_hz);
  s.comp_threshold_db = value(i++, s.comp_threshold_db);
  s.comp_ratio = value(i++, s.comp_ratio);
  s.agc_target_db = value(i++, s.agc_target_db);
  s.agc_max_gain_db = value(i++, s.agc_max_gain_db);
  s.width_db = value(i++, s.width_db);
  s.crossfeed = static_cast<int>(std::lround(value(i++, s.crossfeed)));
  s.output_db = value(i++, s.output_db);
  s.artifact_reduction =
      static_cast<int>(std::lround(value(i++, s.artifact_reduction)));
  s.sonic = static_cast<int>(std::lround(value(i++, s.sonic)));
  s.exciter = static_cast<int>(std::lround(value(i++, s.exciter)));
  return s.Clamped();
}

Settings Settings::Clamped() const {
  Settings s = *this;
  s.preamp_db = Clamp(preamp_db, -12.f, 0.f);
  for (int band = 0; band < kEqBands; ++band) {
    s.eq_db[band] = Clamp(eq_db[band], -12.f, 12.f);
  }
  s.bass_mode = std::clamp(bass_mode, 0, 2);
  s.bass_db = Clamp(bass_db, 0.f, 18.f);
  s.bass_hz = Clamp(bass_hz, 30.f, 250.f);
  s.clarity_db = Clamp(clarity_db, 0.f, 12.f);
  s.clarity_hz = Clamp(clarity_hz, 500.f, 8000.f);
  s.treble_db = treble_db < -40.f ? kTrebleOffDb : Clamp(treble_db, -40.f, 0.f);
  s.treble_hz = Clamp(treble_hz, 6000.f, 18000.f);
  s.comp_threshold_db = Clamp(comp_threshold_db, -40.f, 0.f);
  s.comp_ratio = Clamp(comp_ratio, 1.f, 10.f);
  s.agc_target_db =
      agc_target_db < -30.f ? kAgcOffDb : Clamp(agc_target_db, -30.f, -10.f);
  s.agc_max_gain_db = Clamp(agc_max_gain_db, 0.f, 18.f);
  s.width_db = Clamp(width_db, 0.f, 12.f);
  s.crossfeed = std::clamp(crossfeed, 0, 3);
  s.output_db = Clamp(output_db, -12.f, 12.f);
  s.artifact_reduction = std::clamp(artifact_reduction, 0, kMaxLevel);
  s.sonic = std::clamp(sonic, 0, kMaxLevel);
  s.exciter = std::clamp(exciter, 0, kMaxLevel);
  return s;
}

bool Settings::HasEffect() const {
  for (float gain : eq_db) {
    if (gain != 0.f) {
      return true;
    }
  }
  return preamp_db < 0.f || bass_db > 0.f || clarity_db > 0.f || IsTrebleOn() ||
         IsCompressorOn() || IsAgcOn() || width_db > 0.f ||
         crossfeed != kCrossfeedOff || output_db != 0.f ||
         artifact_reduction > 0 || sonic > 0 || exciter > 0;
}

bool Settings::operator==(const Settings& other) const {
  for (int band = 0; band < kEqBands; ++band) {
    if (eq_db[band] != other.eq_db[band]) {
      return false;
    }
  }
  return enabled == other.enabled && preamp_db == other.preamp_db &&
         bass_mode == other.bass_mode && bass_db == other.bass_db &&
         bass_hz == other.bass_hz && clarity_db == other.clarity_db &&
         clarity_hz == other.clarity_hz && treble_db == other.treble_db &&
         treble_hz == other.treble_hz &&
         comp_threshold_db == other.comp_threshold_db &&
         comp_ratio == other.comp_ratio &&
         agc_target_db == other.agc_target_db &&
         agc_max_gain_db == other.agc_max_gain_db &&
         width_db == other.width_db && crossfeed == other.crossfeed &&
         output_db == other.output_db &&
         artifact_reduction == other.artifact_reduction &&
         sonic == other.sonic && exciter == other.exciter;
}

std::string Settings::ToString() const {
  std::string eq;
  for (int band = 0; band < kEqBands; ++band) {
    char value[16];
    snprintf(value, sizeof(value), "%s%+.0f", band ? "," : "", eq_db[band]);
    eq += value;
  }
  char buffer[512];
  snprintf(buffer, sizeof(buffer),
           "enabled=%d preamp=%.1fdB eq=[%s]dB bass=mode%d:%+.1fdB@%.0fHz "
           "clarity=%+.1fdB@%.0fHz treble=%.0fdB@%.0fHz "
           "comp=%.0fdB:%.1f agc=%.0fdB(max+%.0f) width=%+.1fdB "
           "crossfeed=%d output=%+.1fdB restore=%d sonic=%d exciter=%d",
           enabled ? 1 : 0, preamp_db, eq.c_str(), bass_mode, bass_db, bass_hz,
           clarity_db, clarity_hz, treble_db, treble_hz, comp_threshold_db,
           comp_ratio, agc_target_db, agc_max_gain_db, width_db, crossfeed,
           output_db, artifact_reduction, sonic, exciter);
  return buffer;
}

void SetAudioEnhancerSettings(const Settings& settings) {
  std::lock_guard lock(g_settings_mutex);
  g_settings = settings.Clamped();
}

Settings GetAudioEnhancerSettings() {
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
AudioEnhancer::Biquad AudioEnhancer::MakeLowPass(int sample_rate,
                                                 float frequency,
                                                 float q) {
  // RBJ audio EQ cookbook low-pass.
  const float w0 = 2.f * kPi * frequency / static_cast<float>(sample_rate);
  const float cos_w0 = std::cos(w0);
  const float alpha = std::sin(w0) / (2.f * q);
  const float a0 = 1.f + alpha;
  Biquad biquad;
  biquad.b0 = (1.f - cos_w0) / 2.f / a0;
  biquad.b1 = (1.f - cos_w0) / a0;
  biquad.b2 = (1.f - cos_w0) / 2.f / a0;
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

void AudioEnhancer::ChannelState::Clear() {
  for (auto& biquad : eq) {
    biquad.Clear();
  }
  bass_shelf.Clear();
  for (int i = 0; i < 2; ++i) {
    bass_low_pass[i].Clear();
    bass_harmonic_band[i].Clear();
    treble_source_hp[i].Clear();
    treble_harmonic_hp[i].Clear();
  }
  bass_envelope = 0;
  clarity_peak.Clear();
  for (int i = 0; i < 2; ++i) {
    sonic_low_pass[i].Clear();
    sonic_high_pass[i].Clear();
    exciter_source_hp[i].Clear();
  }
  sonic_envelope = 0;
  std::fill(sonic_low_delay.begin(), sonic_low_delay.end(), 0.f);
  std::fill(sonic_mid_delay.begin(), sonic_mid_delay.end(), 0.f);
  exciter_harmonic_hp.Clear();
  exciter_envelope = 0;
  treble_envelope = 0;
  crossfeed_state = 0;
}

AudioEnhancer::AudioEnhancer(int channels, int sample_rate)
    : channels_(channels),
      sample_rate_(sample_rate),
      supported_(channels > 0 && sample_rate >= kMinSampleRate),
      lfe_channel_(channels == 6 ? 3 : -1),
      artifact_reducer_(channels, sample_rate) {
  if (!supported_) {
    return;
  }
  states_.resize(channels);
  sonic_low_delay_ = static_cast<int>(
      std::lround(kSonicLowDelaySeconds * static_cast<float>(sample_rate)));
  sonic_mid_delay_ = static_cast<int>(
      std::lround(kSonicMidDelaySeconds * static_cast<float>(sample_rate)));
  for (auto& state : states_) {
    state.sonic_low_delay.assign(sonic_low_delay_ + 1, 0.f);
    state.sonic_mid_delay.assign(sonic_mid_delay_ + 1, 0.f);
  }
  dry_.resize(channels);
  for (int band = 0; band < Settings::kEqBands; ++band) {
    eq_band_usable_[band] = Settings::kEqFrequencies[band] <
                            0.45f * static_cast<float>(sample_rate);
  }
  fast_attack_ = OnePole(0.001f, sample_rate);
  envelope_release_ = OnePole(0.050f, sample_rate);
  bass_attack_ = OnePole(0.005f, sample_rate);
  bass_release_ = OnePole(0.200f, sample_rate);
  gain_smoothing_ = OnePole(0.020f, sample_rate);
  mix_smoothing_ = OnePole(0.030f, sample_rate);
  comp_attack_ = OnePole(0.010f, sample_rate);
  comp_release_ = OnePole(0.150f, sample_rate);
  agc_rms_smoothing_ = OnePole(3.f, sample_rate);
  agc_up_ = OnePole(4.f, sample_rate);
  agc_down_ = OnePole(1.f, sample_rate);
  limiter_release_ = OnePole(0.150f, sample_rate);
}

float AudioEnhancer::compressor_gain_db() const {
  return comp_gain_db_;
}

float AudioEnhancer::agc_gain_db() const {
  return agc_gain_db_;
}

void AudioEnhancer::UpdateFilters(const Settings& s) {
  const bool all = !filters_built_;
  const Settings& old = filter_settings_;
  for (int band = 0; band < Settings::kEqBands; ++band) {
    if (!eq_band_usable_[band] || (!all && s.eq_db[band] == old.eq_db[band])) {
      continue;
    }
    const Biquad peak = MakePeaking(
        sample_rate_, Settings::kEqFrequencies[band], kEqQ, s.eq_db[band]);
    for (auto& state : states_) {
      state.eq[band].SetCoefficients(peak);
    }
  }
  if (all || s.bass_db != old.bass_db || s.bass_hz != old.bass_hz ||
      s.bass_mode != old.bass_mode) {
    // The psychoacoustic mode puts half of the boost in the shelf.
    const float shelf_db = s.bass_mode == Settings::kBassPsychoacoustic
                               ? s.bass_db / 2
                               : s.bass_db;
    const Biquad shelf = MakeLowShelf(sample_rate_, s.bass_hz, shelf_db);
    const Biquad low_pass[2] = {
        MakeLowPass(sample_rate_, s.bass_hz, kButterworthQ1),
        MakeLowPass(sample_rate_, s.bass_hz, kButterworthQ2)};
    const Biquad harmonic_band[2] = {
        MakeHighPass(sample_rate_, 1.5f * s.bass_hz, 0.7071f),
        MakeLowPass(sample_rate_, 4.f * s.bass_hz, 0.7071f)};
    for (auto& state : states_) {
      state.bass_shelf.SetCoefficients(shelf);
      for (int i = 0; i < 2; ++i) {
        state.bass_low_pass[i].SetCoefficients(low_pass[i]);
        state.bass_harmonic_band[i].SetCoefficients(harmonic_band[i]);
      }
    }
  }
  if (all || s.clarity_db != old.clarity_db || s.clarity_hz != old.clarity_hz) {
    const Biquad peak =
        MakePeaking(sample_rate_, s.clarity_hz, kClarityQ, s.clarity_db);
    for (auto& state : states_) {
      state.clarity_peak.SetCoefficients(peak);
    }
  }
  if (all || s.treble_hz != old.treble_hz) {
    const float treble_hz =
        std::min(s.treble_hz, 0.42f * static_cast<float>(sample_rate_));
    const float source_hz = treble_hz * kTrebleSourceRatio;
    const Biquad source[2] = {
        MakeHighPass(sample_rate_, source_hz, kButterworthQ1),
        MakeHighPass(sample_rate_, source_hz, kButterworthQ2)};
    const Biquad harmonic[2] = {
        MakeHighPass(sample_rate_, treble_hz, kButterworthQ1),
        MakeHighPass(sample_rate_, treble_hz, kButterworthQ2)};
    for (auto& state : states_) {
      for (int i = 0; i < 2; ++i) {
        state.treble_source_hp[i].SetCoefficients(source[i]);
        state.treble_harmonic_hp[i].SetCoefficients(harmonic[i]);
      }
    }
  }
  if (all) {
    // Fixed frequencies: Linkwitz-Riley (two Butterworth sections) crossovers
    // for the sonic maximizer, Butterworth high-passes for the exciter.
    const Biquad sonic_low = MakeLowPass(sample_rate_, kSonicLowHz, 0.7071f);
    const Biquad sonic_high =
        MakeHighPass(sample_rate_, kSonicHighHz, 0.7071f);
    const Biquad exciter_source[2] = {
        MakeHighPass(sample_rate_, kExciterSourceHz, kButterworthQ1),
        MakeHighPass(sample_rate_, kExciterSourceHz, kButterworthQ2)};
    const Biquad exciter_harmonic =
        MakeHighPass(sample_rate_, kExciterHarmonicHz, 0.7071f);
    for (auto& state : states_) {
      for (int i = 0; i < 2; ++i) {
        state.sonic_low_pass[i].SetCoefficients(sonic_low);
        state.sonic_high_pass[i].SetCoefficients(sonic_high);
        state.exciter_source_hp[i].SetCoefficients(exciter_source[i]);
      }
      state.exciter_harmonic_hp.SetCoefficients(exciter_harmonic);
    }
  }
  filter_settings_ = s;
  filters_built_ = true;
}

void AudioEnhancer::Reset() {
  for (auto& state : states_) {
    state.Clear();
  }
  comp_envelope_ = 0;
  comp_gain_db_ = 0;
  agc_mean_square_ = 0;
  agc_gain_db_ = 0;
  limiter_gain_ = 1;
  artifact_reducer_.Reset();
  sonic_low_position_ = 0;
  sonic_mid_position_ = 0;
  sonic_running_ = false;
}

void AudioEnhancer::TakeLimiterStats(int* limited_frames, float* min_gain) {
  *limited_frames = limited_frames_;
  *min_gain = limiter_min_gain_;
  limited_frames_ = 0;
  limiter_min_gain_ = 1;
}

void AudioEnhancer::Process(float* samples, int frames) {
  Process(samples, frames, GetAudioEnhancerSettings());
}

void AudioEnhancer::Process(float* samples,
                            int frames,
                            const Settings& requested) {
  if (!supported_ || !samples || frames <= 0) {
    return;
  }

  const Settings s = requested.Clamped();
  const bool want = s.IsEnabled();
  if (!want && !active_) {
    // Off: leave the audio bit-exact and cost nothing.
    return;
  }

  const float target_preamp = DbToGain(s.preamp_db);
  const float target_output = DbToGain(s.output_db);
  const float target_side = channels_ == 2 ? DbToGain(s.width_db) : 1.f;
  const float target_treble =
      s.IsTrebleOn() ? DbToGain(s.treble_db + kTrebleCalibrationDb) : 0.f;
  const float target_sonic_gain = DbToGain(kSonicTrebleDb[s.sonic]) - 1.f;
  const float target_sonic_bass = DbToGain(kSonicBassDb[s.sonic]) - 1.f;
  const float target_exciter = kExciterMix[s.exciter];

  if (want && !active_) {
    // Switching on: start from clean filters and the target gains, and fade
    // the processed signal in.
    Reset();
    active_ = true;
    mix_ = 0;
    preamp_gain_ = target_preamp;
    output_gain_ = target_output;
    side_gain_ = target_side;
    treble_gain_ = target_treble;
    sonic_gain_ = target_sonic_gain;
    sonic_bass_ = target_sonic_bass;
    exciter_gain_ = target_exciter;
  }
  UpdateFilters(s);

  // Codec artifact reduction runs first, on whole buffers, and fades itself
  // in and out (it delays the audio while it is on).
  artifact_reducer_.Process(samples, frames, want ? s.artifact_reduction : 0);

  bool eq_active[Settings::kEqBands];
  for (int band = 0; band < Settings::kEqBands; ++band) {
    eq_active[band] = eq_band_usable_[band] && s.eq_db[band] != 0.f;
  }
  const bool bass_active = s.bass_db > 0.f;
  const float bass_boost = DbToGain(s.bass_db) - 1.f;
  const bool clarity_active = s.clarity_db > 0.f;
  const bool treble_active = s.IsTrebleOn() || treble_gain_ > 1e-4f;
  // The sonic maximizer's delays can't fade: it switches at once (a buffer
  // boundary), with clean delay lines.
  const bool sonic_active = s.sonic > 0;
  if (sonic_active != sonic_running_) {
    for (auto& state : states_) {
      for (int i = 0; i < 2; ++i) {
        state.sonic_low_pass[i].Clear();
        state.sonic_high_pass[i].Clear();
      }
      std::fill(state.sonic_low_delay.begin(), state.sonic_low_delay.end(),
                0.f);
      std::fill(state.sonic_mid_delay.begin(), state.sonic_mid_delay.end(),
                0.f);
    }
    sonic_running_ = sonic_active;
  }
  const bool exciter_active = s.exciter > 0 || exciter_gain_ > 1e-4f;
  const bool comp_active = s.IsCompressorOn();
  const float comp_makeup_db =
      -s.comp_threshold_db * (1.f - 1.f / s.comp_ratio) * 0.5f;
  const bool agc_active = s.IsAgcOn();
  const bool crossfeed_active =
      channels_ == 2 && s.crossfeed != Settings::kCrossfeedOff;
  const CrossfeedPreset& crossfeed = kCrossfeedPresets[s.crossfeed];
  const float crossfeed_pole = crossfeed_active
                                   ? std::exp(-2.f * kPi * crossfeed.frequency /
                                              static_cast<float>(sample_rate_))
                                   : 0.f;
  const float crossfeed_gain =
      crossfeed_active ? DbToGain(crossfeed.level_db) : 0.f;
  const float target_mix = want ? 1.f : 0.f;

  if (!comp_active) {
    comp_gain_db_ = 0;
    comp_envelope_ = 0;
  }
  if (!agc_active) {
    agc_gain_db_ = 0;
  }

  for (int frame = 0; frame < frames; ++frame) {
    float* x = samples + static_cast<size_t>(frame) * channels_;

    mix_ += mix_smoothing_ * (target_mix - mix_);
    if (want && 1.f - mix_ < 1e-4f) {
      mix_ = 1.f;
    }
    preamp_gain_ += gain_smoothing_ * (target_preamp - preamp_gain_);
    output_gain_ += gain_smoothing_ * (target_output - output_gain_);
    side_gain_ += gain_smoothing_ * (target_side - side_gain_);
    treble_gain_ += gain_smoothing_ * (target_treble - treble_gain_);
    sonic_gain_ += gain_smoothing_ * (target_sonic_gain - sonic_gain_);
    sonic_bass_ += gain_smoothing_ * (target_sonic_bass - sonic_bass_);
    exciter_gain_ += gain_smoothing_ * (target_exciter - exciter_gain_);
    const int low_read =
        sonic_low_position_ == sonic_low_delay_ ? 0 : sonic_low_position_ + 1;
    const int mid_read =
        sonic_mid_position_ == sonic_mid_delay_ ? 0 : sonic_mid_position_ + 1;

    for (int c = 0; c < channels_; ++c) {
      dry_[c] = x[c];
      float v = x[c] * preamp_gain_;
      if (c == lfe_channel_) {
        x[c] = v;
        continue;
      }
      ChannelState& st = states_[c];

      for (int band = 0; band < Settings::kEqBands; ++band) {
        if (eq_active[band]) {
          v = st.eq[band].Run(v);
        }
      }

      if (bass_active) {
        if (s.bass_mode == Settings::kBassNatural) {
          v = st.bass_shelf.Run(v);
        } else {
          const float low = st.bass_low_pass[1].Run(st.bass_low_pass[0].Run(v));
          const float magnitude = std::fabs(low);
          st.bass_envelope +=
              (magnitude > st.bass_envelope ? bass_attack_ : bass_release_) *
              (magnitude - st.bass_envelope);
          if (s.bass_mode == Settings::kBassDynamic) {
            const float backoff = std::min(
                1.f, kDynamicBassThreshold / (st.bass_envelope + 1e-9f));
            v += bass_boost * backoff * low;
          } else {
            const float shaped =
                Shape(low / (st.bass_envelope + 1e-5f)) * st.bass_envelope;
            const float harmonics = st.bass_harmonic_band[1].Run(
                st.bass_harmonic_band[0].Run(shaped));
            v = st.bass_shelf.Run(v) +
                kPsychoacousticMix * bass_boost * harmonics;
          }
        }
      }

      if (clarity_active) {
        v = st.clarity_peak.Run(v);
      }

      if (sonic_active) {
        // Three bands that add back up to v; the low and mid bands are
        // delayed behind the treble.
        const float low =
            st.sonic_low_pass[1].Run(st.sonic_low_pass[0].Run(v));
        const float high =
            st.sonic_high_pass[1].Run(st.sonic_high_pass[0].Run(v));
        const float mid = v - low - high;
        st.sonic_low_delay[sonic_low_position_] = low;
        st.sonic_mid_delay[sonic_mid_position_] = mid;
        const float magnitude = std::fabs(high);
        st.sonic_envelope +=
            (magnitude > st.sonic_envelope ? fast_attack_
                                           : envelope_release_) *
            (magnitude - st.sonic_envelope);
        const float backoff =
            std::min(1.f, kSonicThreshold / (st.sonic_envelope + 1e-9f));
        v = st.sonic_low_delay[low_read] * (1.f + sonic_bass_) +
            st.sonic_mid_delay[mid_read] +
            high * (1.f + sonic_gain_ * backoff);
      }

      if (exciter_active) {
        const float band =
            st.exciter_source_hp[1].Run(st.exciter_source_hp[0].Run(v));
        const float magnitude = std::fabs(band);
        st.exciter_envelope +=
            (magnitude > st.exciter_envelope ? fast_attack_
                                             : envelope_release_) *
            (magnitude - st.exciter_envelope);
        const float shaped =
            Shape(band / (st.exciter_envelope + 1e-5f)) * st.exciter_envelope;
        v += exciter_gain_ * st.exciter_harmonic_hp.Run(shaped);
      }

      if (treble_active) {
        const float band =
            st.treble_source_hp[1].Run(st.treble_source_hp[0].Run(v));
        const float magnitude = std::fabs(band);
        st.treble_envelope +=
            (magnitude > st.treble_envelope ? fast_attack_
                                            : envelope_release_) *
            (magnitude - st.treble_envelope);
        const float shaped =
            Shape(band / (st.treble_envelope + 1e-5f)) * st.treble_envelope;
        v += treble_gain_ *
             st.treble_harmonic_hp[1].Run(st.treble_harmonic_hp[0].Run(shaped));
      }
      x[c] = v;
    }

    if (sonic_active) {
      sonic_low_position_ = low_read;
      sonic_mid_position_ = mid_read;
    }

    if (channels_ == 2) {
      const float mid = 0.5f * (x[0] + x[1]);
      const float side = 0.5f * (x[0] - x[1]) * side_gain_;
      float left = mid + side;
      float right = mid - side;
      if (crossfeed_active) {
        // Each ear also gets the other channel, low-passed and attenuated,
        // as from speakers in a room.
        float& left_low = states_[0].crossfeed_state;
        float& right_low = states_[1].crossfeed_state;
        left_low = (1.f - crossfeed_pole) * left + crossfeed_pole * left_low;
        right_low = (1.f - crossfeed_pole) * right + crossfeed_pole * right_low;
        const float normalize = 1.f / (1.f + crossfeed_gain);
        left = (left + crossfeed_gain * right_low) * normalize;
        right = (right + crossfeed_gain * left_low) * normalize;
      }
      x[0] = left;
      x[1] = right;
    }

    // Dynamics, linked across channels.
    float dynamics_db = 0;
    if (comp_active || agc_active) {
      float peak = 0;
      float sum_squares = 0;
      for (int c = 0; c < channels_; ++c) {
        peak = std::max(peak, std::fabs(x[c]));
        sum_squares += x[c] * x[c];
      }
      if (comp_active) {
        // Peak follower in the linear domain, so a waveform's zero crossings
        // do not drag the detected level down.
        comp_envelope_ +=
            (peak > comp_envelope_ ? comp_attack_ : comp_release_) *
            (peak - comp_envelope_);
        const float level_db = GainToDb(comp_envelope_);
        float reduction_db = 0;
        if (level_db > s.comp_threshold_db) {
          reduction_db =
              (level_db - s.comp_threshold_db) * (1.f / s.comp_ratio - 1.f);
        }
        comp_gain_db_ = reduction_db + comp_makeup_db;
      }
      if (agc_active) {
        const float comp_gain = DbToGain(comp_gain_db_);
        agc_mean_square_ += agc_rms_smoothing_ *
                            (sum_squares * comp_gain * comp_gain / channels_ -
                             agc_mean_square_);
        const float rms_db = 10.f * std::log10(agc_mean_square_ + 1e-12f);
        if (rms_db > kAgcGateDb) {
          const float desired = std::clamp(s.agc_target_db - rms_db,
                                           kAgcMinGainDb, s.agc_max_gain_db);
          agc_gain_db_ += (desired > agc_gain_db_ ? agc_up_ : agc_down_) *
                          (desired - agc_gain_db_);
        }
      }
      dynamics_db = comp_gain_db_ + agc_gain_db_;
    }
    const float gain =
        output_gain_ * (dynamics_db != 0.f ? DbToGain(dynamics_db) : 1.f);

    // Crossfade with the input (on/off), then the peak limiter: instant
    // attack, smooth release.
    float peak = 0;
    for (int c = 0; c < channels_; ++c) {
      x[c] = dry_[c] + mix_ * (x[c] * gain - dry_[c]);
      peak = std::max(peak, std::fabs(x[c]));
    }
    const float target_limit =
        peak > kLimiterCeiling ? kLimiterCeiling / peak : 1.f;
    if (target_limit < limiter_gain_) {
      limiter_gain_ = target_limit;
    } else {
      limiter_gain_ += limiter_release_ * (target_limit - limiter_gain_);
      // The release step gets lost in float rounding close to 1: snap.
      if (target_limit - limiter_gain_ < 1e-3f) {
        limiter_gain_ = target_limit;
      }
    }
    if (limiter_gain_ < kLimiterActiveGain) {
      ++limited_frames_;
      limiter_min_gain_ = std::min(limiter_min_gain_, limiter_gain_);
    }
    for (int c = 0; c < channels_; ++c) {
      x[c] = std::clamp(x[c] * limiter_gain_, -1.f, 1.f);
    }
  }

  if (!want && mix_ < 1e-4f && !artifact_reducer_.is_running()) {
    // Faded out: from the next buffer on, bypass.
    active_ = false;
    mix_ = 0;
  }
}

}  // namespace starboard
