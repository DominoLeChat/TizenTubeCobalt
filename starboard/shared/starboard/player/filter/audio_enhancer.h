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

// AudioEnhancer: real-time processing of decoded (PCM) audio, in the spirit
// of Viper4Android, for lossy streaming audio. Processing order:
//
//  1. Preamp: a fixed gain, to leave headroom for the boosts below.
//  2. Bass: RBJ low shelf (slope 1) at a chosen corner frequency.
//  3. Clarity: RBJ peaking filter (Q 0.7) at a chosen frequency.
//  4. Treble restoration: lossy codecs throw away most of the upper treble.
//     The band from 0.6x the restoration frequency up is run through a
//     level-normalized waveshaper; the harmonics it creates are high-passed
//     at the restoration frequency and mixed back in, at a level given in dB
//     relative to that source band. A real AI audio super-resolution model is
//     far too slow for a TV box CPU; this is the classic bandwidth-extension
//     / harmonic exciter approach.
//  5. Stereo width: gain on the side (L-R) signal, stereo streams only.
//  6. Peak limiter at -1 dBFS (instant attack, 150 ms release).
//
// Every level is in dB and every frequency in Hz. It costs a few dozen
// multiply-adds per sample, and is bit-exact when switched off.
//
// Compressed passthrough (AC-3/E-AC-3) never reaches the PCM audio renderer
// and is left untouched.

#ifndef STARBOARD_SHARED_STARBOARD_PLAYER_FILTER_AUDIO_ENHANCER_H_
#define STARBOARD_SHARED_STARBOARD_PLAYER_FILTER_AUDIO_ENHANCER_H_

#include <cstdint>
#include <string>
#include <vector>

namespace starboard {

struct AudioEnhancerSettings {
  static constexpr float kTrebleOffDb = -60;

  // Master switch, handy to compare with and without the processing.
  bool enabled = false;
  // [-12, 0] dB.
  float preamp_db = 0;
  // [0, 15] dB at [30, 250] Hz.
  float bass_db = 0;
  float bass_hz = 80;
  // [0, 12] dB at [500, 8000] Hz.
  float clarity_db = 0;
  float clarity_hz = 3000;
  // Level of the regenerated treble relative to the source band, [-40, 0]
  // dB; below -40 dB it is off. Restoration frequency [6000, 18000] Hz.
  float treble_db = kTrebleOffDb;
  float treble_hz = 10000;
  // Side signal gain, [0, 12] dB.
  float width_db = 0;

  // Every value clamped to its range.
  AudioEnhancerSettings Clamped() const;
  bool IsTrebleOn() const { return treble_db >= -40.f; }
  bool HasEffect() const;
  bool IsEnabled() const { return enabled && HasEffect(); }
  bool operator==(const AudioEnhancerSettings& other) const;
  bool operator!=(const AudioEnhancerSettings& other) const {
    return !(*this == other);
  }
  std::string ToString() const;
};

// Process-wide settings, read by every AudioEnhancer on each Process() call so
// a change applies to the playing video. Values are clamped. Thread-safe.
void SetAudioEnhancerSettings(const AudioEnhancerSettings& settings);
AudioEnhancerSettings GetAudioEnhancerSettings();

class AudioEnhancer {
 public:
  AudioEnhancer(int channels, int sample_rate);

  // Processes |frames| frames of interleaved float samples in place, with the
  // current global settings.
  void Process(float* samples, int frames);
  // Same, with explicit settings (used by tests).
  void Process(float* samples, int frames, const AudioEnhancerSettings& s);

  // Clears the filter state, e.g. after a seek.
  void Reset();

  // False when the format can't be processed (sample rate too low for the
  // treble band). Process() is then a no-op.
  bool is_supported() const { return supported_; }

 private:
  struct Biquad {
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    float z1 = 0, z2 = 0;
    float Run(float x) {
      float y = b0 * x + z1;
      z1 = b1 * x - a1 * y + z2;
      z2 = b2 * x - a2 * y;
      return y;
    }
    void Clear() { z1 = z2 = 0; }
    // Changes the response but keeps the memory, so that it doesn't click.
    void SetCoefficients(const Biquad& from) {
      b0 = from.b0;
      b1 = from.b1;
      b2 = from.b2;
      a1 = from.a1;
      a2 = from.a2;
    }
  };

  struct ChannelState {
    Biquad bass_shelf;
    Biquad clarity_peak;
    Biquad source_hp[2];
    Biquad harmonic_hp[2];
    float envelope = 0;
  };

  static Biquad MakeHighPass(int sample_rate, float frequency, float q);
  static Biquad MakeLowShelf(int sample_rate, float frequency, float gain_db);
  static Biquad MakePeaking(int sample_rate,
                            float frequency,
                            float q,
                            float gain_db);
  // Rebuilds the filters whose settings changed.
  void UpdateFilters(const AudioEnhancerSettings& settings);

  const int channels_;
  const int sample_rate_;
  const bool supported_;
  // LFE channel index of 5.1 audio, skipped by everything but the preamp.
  const int lfe_channel_;
  std::vector<ChannelState> states_;
  float envelope_attack_ = 0;
  float envelope_release_ = 0;
  // Smoothed gains, so that settings changes don't click.
  float preamp_gain_ = 1;
  float treble_gain_ = 0;
  float side_gain_ = 1;
  float gain_smoothing_ = 0;
  bool was_enabled_ = false;
  // Settings the filters were built for.
  bool filters_built_ = false;
  AudioEnhancerSettings filter_settings_;
  // Peak limiter.
  float limiter_gain_ = 1;
  float limiter_release_ = 0;
};

}  // namespace starboard

#endif  // STARBOARD_SHARED_STARBOARD_PLAYER_FILTER_AUDIO_ENHANCER_H_
