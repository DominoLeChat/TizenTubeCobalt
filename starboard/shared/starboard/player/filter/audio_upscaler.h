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

// AudioUpscaler: restores what lossy codecs (YouTube's Opus and AAC) take out
// of music above 2 kHz, with a small neural network that runs locally.
//
// Lossy codecs leave the treble "hollow": the spectrum between partials is
// emptied and comes back in patches from one frame to the next, which sounds
// metallic or robotic, and everything above 16-20 kHz is cut. For each bin of
// a short-time Fourier transform (1024 points at 48 kHz, hop 256, Hann
// windows), a 10-16-16-3 perceptron (499 weights) looks at the bin and its
// surroundings (level against its neighbours, in the two previous frames and
// smoothed, the spectral tilt and flatness around it, the level an octave
// below and a quarter octave above, its frequency) and predicts:
//   - a gain for the bin, within +/-12 dB;
//   - noise to add, relative to the bin's neighbourhood (fills the holes);
//   - noise to add relative to the octave below (rebuilds the treble above
//     the codec's cut-off).
// The noise has the same random phase on every channel, split by each
// channel's share, so the stereo image stays.
//
// Trained on pairs of hi-res masters and their YouTube (128 and 192 kb/s
// downloads) and Opus/AAC encodes, with the masters as input too, so that
// clean audio is left nearly alone. On two songs kept out of training, the
// spectral error to the master (2-20 kHz, mean |dB|) goes from 4.98 to 3.37
// dB on YouTube 192k, 8.46 to 4.93 on YouTube 128k, 5.63 to 3.36 on AAC
// 128k, 2.80 to 2.64 on Opus 128k, while the master itself moves by 0.50 dB.
// The model shipped here was then trained on all the songs. The training
// scripts and the measurements are in .github/tizentube/audio_upscaler.
//
// Adds a latency of fft_size() frames (21 ms at 48 kHz). Switching on or off
// crossfades between the direct and the delayed signal, so it doesn't click.

#ifndef STARBOARD_SHARED_STARBOARD_PLAYER_FILTER_AUDIO_UPSCALER_H_
#define STARBOARD_SHARED_STARBOARD_PLAYER_FILTER_AUDIO_UPSCALER_H_

#include <complex>
#include <cstdint>
#include <vector>

namespace starboard {

class AudioUpscaler {
 public:
  static constexpr int kMaxLevel = 3;
  static constexpr int kFeatureCount = 10;

  AudioUpscaler(int channels, int sample_rate);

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

  // The network on one feature vector: gain (dB of power), neighbourhood
  // fill and octave fill (dB). Exposed for tests.
  static void Predict(const float* features, float* gain_db, float* fill_db,
                      float* extension_db);
  // The same on |count| bins at once. |features| holds kFeatureCount rows of
  // |stride| values (one per bin); the outputs are the raw network outputs,
  // 3 rows of |stride|. Loops run over the bins, so that they vectorize.
  static void PredictBins(const float* features, int count, int stride,
                          float* hidden1, float* hidden2, float* outputs);

 private:
  enum class State { kOff, kFadingIn, kOn, kFadingOut };

  void RunFrame();
  void Fft(std::complex<float>* data, bool inverse) const;
  float NextRandom();

  const int channels_;
  const int fft_size_;
  const int hop_;
  const int pairs_;
  const int bins_;
  // Processed bins: [first_bin_, last_bin_), 2 to 20 kHz.
  int first_bin_ = 0;
  int last_bin_ = 0;

  State state_ = State::kOff;
  int fade_position_ = 0;
  float strength_ = 1.f;

  std::vector<float> window_;
  std::vector<int> bit_reverse_;
  std::vector<std::complex<float>> twiddles_;
  // Per bin: neighbourhood bounds, bins an octave below and a quarter octave
  // above, frequency feature.
  std::vector<int> low_;
  std::vector<int> high_;
  std::vector<int> octave_below_;
  std::vector<int> quarter_above_;
  std::vector<float> frequency_;

  std::vector<float> input_;
  std::vector<float> accumulator_;
  std::vector<float> ready_;
  int filled_ = 0;

  std::vector<std::complex<float>> spectrum_;  // pairs_ * fft_size_
  // Per bin.
  std::vector<float> power_;
  std::vector<float> smoothed_;
  // Prefix sums in double: the treble bins are tiny next to the bass, and
  // float differences of large sums would lose them.
  std::vector<double> prefix_;
  std::vector<double> log_prefix_;
  std::vector<float> mean_;
  std::vector<float> mean_db_;
  std::vector<float> previous_mean_db_;
  std::vector<float> previous_relative_;
  std::vector<float> previous_relative2_;
  std::vector<float> relative_;
  std::vector<float> amplitude_;
  std::vector<float> fill_;
  // Network inputs, scratch and outputs, one row per feature or unit.
  std::vector<float> features_;
  std::vector<float> hidden1_;
  std::vector<float> hidden2_;
  std::vector<float> outputs_;
  float smoothing_ = 0;
  bool has_previous_ = false;
  uint32_t random_ = 0x9e3779b9u;
};

}  // namespace starboard

#endif  // STARBOARD_SHARED_STARBOARD_PLAYER_FILTER_AUDIO_UPSCALER_H_
