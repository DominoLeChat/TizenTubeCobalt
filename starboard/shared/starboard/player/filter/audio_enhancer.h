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

// AudioEnhancer: a small Viper4Android-style effect chain for decoded (PCM)
// audio, light enough for a TV box CPU. Processing order:
//
//  0. Audio upscaler (AudioUpscaler): a small neural network rebuilds the
//     treble that Opus/AAC hollow out or cut. Adds 21 ms of latency while it
//     is on.
//  1. Preamp (dB).
//  2. 10-band graphic equalizer, 31 Hz to 16 kHz, peaking filters (Q 1.41,
//     one octave), +/-12 dB per band.
//  3. Bass, three modes:
//     - natural: RBJ low shelf;
//     - dynamic: the band below the bass frequency is boosted, and the boost
//       backs off when that band gets loud (no booming, no clipping);
//     - psychoacoustic: half the boost as a shelf, plus harmonics of the bass
//       band (2x-4x its frequency), which the ear hears as bass even on small
//       TV speakers that can't reproduce the fundamental.
//  4. Clarity: peaking filter (Q 0.7) on the upper mids.
//  4b. Sonic maximizer (BBE-like): the band below 150 Hz is delayed by
//     2.5 ms and the mids by 0.5 ms behind the treble, as the BBE process
//     does to undo the lag of a speaker's treble, and the treble above
//     2.4 kHz gets a boost that backs off when it is already loud.
//  4c. Exciter (Aphex Aural Exciter-like): harmonics of the band above
//     3 kHz, mixed in quietly above 5 kHz, for presence and air.
//  5. Treble restoration (DSEE-like): harmonics of the band below the
//     restoration frequency regenerate the treble that lossy codecs cut.
//  6. Stereo width (side gain) and headphone crossfeed (bs2b presets).
//  7. Compressor (stereo-linked, threshold/ratio, automatic makeup gain).
//  8. Volume normalization: slow automatic gain towards a target RMS level.
//  9. Output gain, then a peak limiter at -1 dBFS.
//
// Turning the chain on or off crossfades over 30 ms; when off it is
// bit-exact and costs nothing. Compressed passthrough (AC-3/E-AC-3) never
// reaches the PCM audio renderer and is left untouched.

#ifndef STARBOARD_SHARED_STARBOARD_PLAYER_FILTER_AUDIO_ENHANCER_H_
#define STARBOARD_SHARED_STARBOARD_PLAYER_FILTER_AUDIO_ENHANCER_H_

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "starboard/shared/starboard/player/filter/audio_upscaler.h"

namespace starboard {

struct AudioEnhancerSettings {
  static constexpr int kEqBands = 10;
  static constexpr float kEqFrequencies[kEqBands] = {
      31.f, 62.f, 125.f, 250.f, 500.f, 1000.f, 2000.f, 4000.f, 8000.f, 16000.f};
  static constexpr float kTrebleOffDb = -60;
  static constexpr float kAgcOffDb = -100;

  enum BassMode { kBassNatural = 0, kBassDynamic = 1, kBassPsychoacoustic = 2 };
  enum Crossfeed {
    kCrossfeedOff = 0,
    kCrossfeedMeier = 1,   // 650 Hz, -9.5 dB.
    kCrossfeedChuMoy = 2,  // 700 Hz, -6 dB.
    kCrossfeedBs2b = 3,    // 700 Hz, -4.5 dB.
  };

  bool enabled = false;
  float preamp_db = 0;         // [-12, 0]
  float eq_db[kEqBands] = {};  // [-12, 12]
  int bass_mode = kBassNatural;
  float bass_db = 0;        // [0, 18]
  float bass_hz = 80;       // [30, 250]
  float clarity_db = 0;     // [0, 12]
  float clarity_hz = 3000;  // [500, 8000]
  // Regenerated treble relative to the source band, [-40, 0] dB; below -40
  // it is off.
  float treble_db = kTrebleOffDb;
  float treble_hz = 10000;      // [6000, 18000]
  float comp_threshold_db = 0;  // [-40, 0]
  float comp_ratio = 1;         // [1, 10]; 1 is off.
  // Target RMS level, [-30, -10] dBFS; below -30 normalization is off.
  float agc_target_db = kAgcOffDb;
  float agc_max_gain_db = 12;  // [0, 18]
  float width_db = 0;          // [0, 12]
  int crossfeed = kCrossfeedOff;
  float output_db = 0;  // [-12, 12]
  // Levels from 0 (off) to 3 (strong).
  int upscaler = 0;
  int sonic = 0;
  int exciter = 0;

  // Builds settings from the flat list of values sent by the web page, in
  // this order: enabled, preamp_db, eq_db[10], bass_mode, bass_db, bass_hz,
  // clarity_db, clarity_hz, treble_db, treble_hz, comp_threshold_db,
  // comp_ratio, agc_target_db, agc_max_gain_db, width_db, crossfeed,
  // output_db, upscaler, sonic, exciter. Missing values keep their
  // defaults.
  static AudioEnhancerSettings FromValues(const double* values, size_t count);
  static constexpr size_t kValueCount = 29;
  static constexpr int kMaxLevel = 3;

  AudioEnhancerSettings Clamped() const;
  bool IsTrebleOn() const { return treble_db >= -40.f; }
  bool IsCompressorOn() const { return comp_ratio > 1.f; }
  bool IsAgcOn() const { return agc_target_db >= -30.f; }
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

  // False when the format can't be processed (sample rate below 32 kHz).
  // Process() is then a no-op.
  bool is_supported() const { return supported_; }

  // Current gains of the dynamics, in dB (for tests and logs).
  float compressor_gain_db() const;
  float agc_gain_db() const;

  // What the peak limiter did since the previous call: how many frames it
  // turned down, and its lowest gain (linear, 1 when it never acted). Lets the
  // debug overlay tell a limiter that catches a stray peak from one that
  // works all the time.
  void TakeLimiterStats(int* limited_frames, float* min_gain);

  // How late the processed sound is, in frames: the AI upscaler's delay
  // while it runs (fading in, on or fading out), 0 otherwise. Players move
  // the audio (or their clock) earlier by this much, so that the sound stays
  // in sync with the picture. Valid after Process().
  int latency_frames() const {
    return upscaler_.is_running() ? upscaler_.latency() : 0;
  }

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
    Biquad eq[AudioEnhancerSettings::kEqBands];
    Biquad bass_shelf;
    Biquad bass_low_pass[2];
    Biquad bass_harmonic_band[2];
    float bass_envelope = 0;
    Biquad clarity_peak;
    Biquad sonic_low_pass[2];
    Biquad sonic_high_pass[2];
    float sonic_envelope = 0;
    // Delay lines of the sonic maximizer's low and mid bands.
    std::vector<float> sonic_low_delay;
    std::vector<float> sonic_mid_delay;
    Biquad exciter_source_hp[2];
    Biquad exciter_harmonic_hp;
    float exciter_envelope = 0;
    Biquad treble_source_hp[2];
    Biquad treble_harmonic_hp[2];
    float treble_envelope = 0;
    // One-pole low-pass of the crossfed signal.
    float crossfeed_state = 0;
    void Clear();
  };

  static Biquad MakeHighPass(int sample_rate, float frequency, float q);
  static Biquad MakeLowPass(int sample_rate, float frequency, float q);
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
  // LFE channel index of 5.1 audio, which only gets the gains.
  const int lfe_channel_;
  std::vector<ChannelState> states_;
  std::vector<float> dry_;
  AudioUpscaler upscaler_;
  // Sonic maximizer delays, in frames, and the write positions of its delay
  // lines (which hold one frame more than the delay).
  int sonic_low_delay_ = 0;
  int sonic_mid_delay_ = 0;
  int sonic_low_position_ = 0;
  int sonic_mid_position_ = 0;
  bool sonic_running_ = false;
  // EQ bands at or above Nyquist are skipped.
  bool eq_band_usable_[AudioEnhancerSettings::kEqBands] = {};

  // Time constants, as one-pole coefficients.
  float fast_attack_ = 0;        // 1 ms
  float envelope_release_ = 0;   // 50 ms
  float bass_attack_ = 0;        // 5 ms
  float bass_release_ = 0;       // 200 ms
  float gain_smoothing_ = 0;     // 20 ms
  float mix_smoothing_ = 0;      // 30 ms
  float comp_attack_ = 0;        // 10 ms
  float comp_release_ = 0;       // 150 ms
  float agc_rms_smoothing_ = 0;  // 3 s
  float agc_up_ = 0;             // 4 s
  float agc_down_ = 0;           // 1 s
  float limiter_release_ = 0;    // 150 ms

  // Smoothed linear gains.
  float preamp_gain_ = 1;
  float output_gain_ = 1;
  float side_gain_ = 1;
  float treble_gain_ = 0;
  float sonic_gain_ = 0;    // Treble boost, linear, minus 1.
  float sonic_bass_ = 0;    // Bass contour, linear, minus 1.
  float exciter_gain_ = 0;
  // Wet/dry mix, for clickless on/off.
  float mix_ = 0;
  bool active_ = false;

  // Dynamics state.
  float comp_envelope_ = 0;
  float comp_gain_db_ = 0;
  float agc_mean_square_ = 0;
  float agc_gain_db_ = 0;
  float limiter_gain_ = 1;
  int limited_frames_ = 0;
  float limiter_min_gain_ = 1;

  bool filters_built_ = false;
  AudioEnhancerSettings filter_settings_;
};

}  // namespace starboard

#endif  // STARBOARD_SHARED_STARBOARD_PLAYER_FILTER_AUDIO_ENHANCER_H_
