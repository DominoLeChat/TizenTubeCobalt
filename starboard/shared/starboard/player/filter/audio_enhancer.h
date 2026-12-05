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

// AudioEnhancer is a light, real-time "audio upscaler" for lossy streams.
//
// Lossy codecs (AAC, Opus) at streaming bitrates throw away most of the
// content in the upper treble and narrow the stereo image. A real AI audio
// super-resolution model is far too slow to run in real time on a TV box CPU,
// so this uses the classic bandwidth-extension approach instead (the same idea
// as harmonic exciters and spectral band replication):
//
//  - Treble restoration: the upper mid band (above ~5.5 kHz), which survives
//    compression, is run through a level-normalized waveshaper. The harmonics
//    it creates are high-passed (above ~9 kHz) and mixed back in, so the
//    regenerated treble follows the dynamics of the music.
//  - Stereo width: the side (L-R) signal of stereo audio is boosted.
//  - A soft limiter only acts on peaks above -1 dBFS, so the extra energy
//    never clips.
//
// On top of that, two tone controls in the spirit of Viper4Android:
//
//  - Bass: a low shelf (below ~100 Hz), up to +9 dB.
//  - Clarity: a broad presence boost around 3 kHz, up to +5 dB.
//
// A peak limiter (instant attack, 150 ms release) keeps the boosted signal
// under -1 dBFS.
//
// It cannot bring back what the codec removed, but it gives back weight, air
// and brightness. It costs a few dozen multiply-adds per sample.
//
// Only decoded PCM goes through it: compressed passthrough (AC-3/E-AC-3)
// never reaches the PCM audio renderer and is left untouched.

#ifndef STARBOARD_SHARED_STARBOARD_PLAYER_FILTER_AUDIO_ENHANCER_H_
#define STARBOARD_SHARED_STARBOARD_PLAYER_FILTER_AUDIO_ENHANCER_H_

#include <vector>

namespace starboard {

struct AudioEnhancerSettings {
  // Master switch, handy to compare with and without the processing.
  bool enabled = false;
  // Each control goes from 0 (off) to 100.
  int bass = 0;
  int clarity = 0;
  // Amount of regenerated treble.
  int treble_restoration = 0;
  // Stereo widening, stereo streams only.
  int stereo_width = 0;

  bool IsEnabled() const {
    return enabled && (bass > 0 || clarity > 0 || treble_restoration > 0 ||
                       stereo_width > 0);
  }
};

// Process-wide settings, read by every AudioEnhancer on each Process() call so
// a change applies to the playing video. Values are clamped to [0, 100].
// Thread-safe.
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
  // Rebuilds the bass and clarity filters when their settings change.
  void UpdateToneFilters(int bass, int clarity);

  const int channels_;
  const int sample_rate_;
  const bool supported_;
  // LFE channel index of 5.1 audio, skipped by the treble restoration.
  const int lfe_channel_;
  std::vector<ChannelState> states_;
  float envelope_attack_ = 0;
  float envelope_release_ = 0;
  // Smoothed gains, so that settings changes don't click.
  float treble_gain_ = 0;
  float side_gain_ = 1;
  float gain_smoothing_ = 0;
  bool was_enabled_ = false;
  int bass_ = -1;
  int clarity_ = -1;
  // Peak limiter.
  float limiter_gain_ = 1;
  float limiter_release_ = 0;
};

}  // namespace starboard

#endif  // STARBOARD_SHARED_STARBOARD_PLAYER_FILTER_AUDIO_ENHANCER_H_
