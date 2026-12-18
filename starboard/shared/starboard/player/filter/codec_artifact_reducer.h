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

// CodecArtifactReducer: cleans the quantization noise that lossy codecs
// (Opus, AAC) leave between the partials of tonal music, the grainy,
// "robotic" haze heard on compressed songs.
//
// Short-time Fourier transform (1024 points at 48 kHz, 75 % overlap, Hann
// analysis and synthesis windows). Per bin, the power is smoothed over about
// 20 ms and compared with the mean of its neighbourhood (about 1/4 octave):
// a bin that stays well below its neighbours is a spectral valley, which the
// codec filled with noise, and gets turned down (downward expansion). A noisy
// sound (cymbals, breath) has no lasting valleys and is left as is, and so is
// everything below 1.5 kHz, where codecs spend their bits. Gains are the same
// on every channel, so the stereo image doesn't move.
//
// Adds a latency of kFftSize frames (21 ms at 48 kHz). Switching on or off
// crossfades between the direct and the delayed signal, so it doesn't click.
// Costs one complex FFT and one inverse per channel pair every 256 frames.

#ifndef STARBOARD_SHARED_STARBOARD_PLAYER_FILTER_CODEC_ARTIFACT_REDUCER_H_
#define STARBOARD_SHARED_STARBOARD_PLAYER_FILTER_CODEC_ARTIFACT_REDUCER_H_

#include <complex>
#include <vector>

namespace starboard {

class CodecArtifactReducer {
 public:
  static constexpr int kMaxLevel = 3;

  CodecArtifactReducer(int channels, int sample_rate);

  // Processes |frames| frames of interleaved float samples in place. |level|
  // is 0 (off) to kMaxLevel (strong).
  void Process(float* samples, int frames, int level);

  // Back to the off state (e.g. after a seek); the next Process() with a
  // level above 0 fades in again.
  void Reset();

  // False once it is off and its fade-out is over: Process() then leaves the
  // samples untouched.
  bool is_running() const { return state_ != State::kOff; }

  int fft_size() const { return fft_size_; }
  // Delay of the processed signal, in frames.
  int latency() const { return fft_size_; }

 private:
  enum class State { kOff, kFadingIn, kOn, kFadingOut };
  struct LevelParameters {
    float relative;  // Valley threshold, as a fraction of the local mean.
    float exponent;  // Expansion slope.
    float floor;     // Lowest gain (power).
  };

  void RunFrame();
  void Fft(std::complex<float>* data, bool inverse) const;

  const int channels_;
  const int sample_rate_;
  const int fft_size_;
  const int hop_;
  const int pairs_;

  State state_ = State::kOff;
  int fade_position_ = 0;
  int parameter_level_ = 1;

  std::vector<float> window_;
  std::vector<int> bit_reverse_;
  std::vector<std::complex<float>> twiddles_;
  // Per bin: neighbourhood half width, frequency weight of the processing.
  std::vector<int> half_width_;
  std::vector<float> weight_;

  // Last fft_size_ input frames, interleaved.
  std::vector<float> input_;
  // Overlap-add accumulator, interleaved, and the hop of output ready to go.
  std::vector<float> accumulator_;
  std::vector<float> ready_;
  int filled_ = 0;

  std::vector<std::complex<float>> spectrum_;  // pairs_ * fft_size_
  std::vector<float> power_;                   // Smoothed, per bin.
  std::vector<float> prefix_;
  std::vector<float> gain_;
  float power_smoothing_ = 0;
};

}  // namespace starboard

#endif  // STARBOARD_SHARED_STARBOARD_PLAYER_FILTER_CODEC_ARTIFACT_REDUCER_H_
