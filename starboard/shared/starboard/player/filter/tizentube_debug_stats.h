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

// TizenTubeDebugStats: what the media pipeline is doing right now, for the
// TizenTube debug overlay (h5vcc.tizentube.GetDebugStats()).
//
// The media code reports its state here (audio path, decoders, audio effect
// levels), and ToJson() adds process CPU and memory use, CPU frequency and
// temperature, read from /proc and /sys when it is called.
//
// Cost: the per-buffer audio measurements are only taken while the overlay is
// shown (IsEnabled()); the other reports happen once per playback. ToJson() is
// called about once a second by the overlay, never otherwise.
//
// Thread-safe.

#ifndef STARBOARD_SHARED_STARBOARD_PLAYER_FILTER_TIZENTUBE_DEBUG_STATS_H_
#define STARBOARD_SHARED_STARBOARD_PLAYER_FILTER_TIZENTUBE_DEBUG_STATS_H_

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace starboard {

class TizenTubeDebugStats {
 public:
  // Switched on while the overlay is shown.
  static void SetEnabled(bool enabled);
  static bool IsEnabled() { return enabled_.load(std::memory_order_relaxed); }

  // The audio output path, e.g. "PCM" or "Passthrough", with its format,
  // e.g. "2 ch, 48000 Hz", and the audio codec.
  static void ReportAudioPath(const std::string& path,
                              const std::string& format,
                              const std::string& codec);
  // The MediaCodec audio decoder, e.g. "c2.android.aac.decoder".
  static void ReportAudioDecoder(const std::string& decoder_name);
  // The MediaCodec video decoder, e.g. "OMX.Nvidia.vp9.decode", and how its
  // frames are shown.
  static void ReportVideoDecoder(const std::string& decoder_name, bool ndk);
  static void ReportVideoPipeline(const std::string& codec,
                                  const std::string& output_mode,
                                  bool tunnel_mode);
  // What the video upscaler does with the playing video, e.g.
  // "1280×720 → 2560×1440 (x2, 3,1 ms/image)" or why it does nothing.
  // Empty when the platform has no upscaler.
  static void ReportVideoUpscale(const std::string& status);
  // What "Picture cleanup" (compression artifact removal) does with
  // the playing video, e.g. "medium · 1920×1080 in 10 bits (1.2 ms/frame)",
  // or why it does nothing. Empty when the platform has no such filter.
  static void ReportVideoCleanup(const std::string& status);

  // One buffer of PCM audio went through the audio effects: its peak level
  // before and after them (linear, 1.0 = 0 dBFS), how long the processing
  // took, and how much audio it was. Only call when IsEnabled().
  // |limited_frames| of them were turned down by the peak limiter, down to
  // |limiter_min_gain| (linear) at most.
  static void ReportAudioProcessing(float peak_in,
                                    float peak_out,
                                    int64_t processing_ns,
                                    int frames,
                                    int sample_rate,
                                    int limited_frames = 0,
                                    float limiter_min_gain = 1.f);

  // A video frame was handed to the display at |actual_release_ns|, while
  // the audio clock wanted it at |ideal_release_ns| (system nanoseconds).
  // The difference is how far the picture lags (> 0) or leads (< 0) the
  // sound, before the TV's own processing. Only call when IsEnabled().
  static void ReportVideoFrameRelease(int64_t ideal_release_ns,
                                      int64_t actual_release_ns);

  // Apple TV: picture and sound follow one shared clock, and a frame is
  // shown at its timestamp if it reaches the display in time. |lead_us| is
  // how long before its timestamp a frame was handed to the display (< 0:
  // too late, shown late or dropped). Only call when IsEnabled().
  static void ReportVideoFrameLead(int64_t lead_us);

  // The PCM audio sink ran out of audio while playing (a dropout).
  static void ReportAudioUnderflow();

  // One compressed audio packet of |bytes| bytes, at |timestamp_us| (media
  // time), was given to the decoder: the real bitrate of the audio played,
  // whatever YouTube announces. Only call when IsEnabled().
  static void ReportEncodedAudio(int bytes, int64_t timestamp_us);
  // What the compressed stream itself says, e.g. "AAC-LC" or "Opus CELT,
  // bande 20 kHz, trames de 20 ms".
  static void ReportAudioCodecDetail(const std::string& detail);
  // Where the sound goes, e.g. "HDMI (LG TV), 48000 Hz, 2 channels".
  static void ReportAudioOutput(const std::string& output);
  // Delay added by the audio effects (AI upscaler) that the player makes up
  // for, so that sound and picture stay in sync. 0 when there is none.
  static void ReportAudioLatencyCompensation(int64_t latency_us);
  // Decoded PCM (interleaved float), before (|after_effects| false) or after
  // the audio effects: measures its bandwidth, the highest frequency that
  // has content (a lossy codec cuts above it). Only call when IsEnabled().
  static void AnalyzeAudio(bool after_effects,
                           const float* pcm,
                           int frames,
                           int channels,
                           int sample_rate);

  // Helpers for the measurements above.
  static float Peak(const float* samples, int count);
  static int64_t MonotonicNowNs();

  // Free text about the audio effects, shown as is under the settings, for
  // effect implementations that want to show more (per band levels...).
  static void SetAudioEffectDetail(const std::string& detail);

  // Everything as a JSON object. |effects_settings| is shown as the audio
  // effect settings. Resets the audio peaks and averages, so each call
  // describes the time since the previous one.
  static std::string ToJson(const std::string& effects_settings);

  // The profile in an AAC AudioSpecificConfig: "AAC-LC", "HE-AAC (SBR)",
  // "HE-AAC v2 (SBR+PS)"..., empty if it cannot be read.
  static std::string DescribeAacConfig(const std::vector<uint8_t>& config);
  // The Opus packet's first (TOC) byte in words, e.g. "CELT, bande 20 kHz,
  // trames de 20 ms".
  static std::string DescribeOpusToc(uint8_t toc);

  // Exposed for tests.
  static std::string EscapeJson(const std::string& value);
  // Linear level to dBFS, -120 for silence.
  static double ToDbfs(double level);

 private:
  static std::atomic<bool> enabled_;
};

// Bandwidth of an audio signal: the highest frequency with content, from a
// few spectra a second (4096-point FFT of the channels' mix, ~3 per second).
// Lossy codecs cut the treble above a frequency that depends on the codec and
// bitrate (AAC 128 kb/s ~17 kHz, Opus ~20 kHz, HE-AAC decoded without its
// SBR layer ~11 kHz). Not thread-safe.
class TizenTubeBandwidthMeter {
 public:
  static constexpr int kFftSize = 4096;

  TizenTubeBandwidthMeter();

  void Add(const float* pcm, int frames, int channels, int sample_rate);
  // Highest frequency (Hz) within 70 dB of the loudest part of the spectrum,
  // over the audio added since the previous call, or -1 without a
  // measurement (no full spectrum yet, or silence). Starts a new measurement.
  double TakeBandwidthHz();

 private:
  void Analyze();

  int sample_rate_ = 0;
  int fill_ = 0;
  int skip_ = 0;
  int spectra_ = 0;
  std::vector<float> mono_;
  std::vector<double> power_;
};

}  // namespace starboard

#endif  // STARBOARD_SHARED_STARBOARD_PLAYER_FILTER_TIZENTUBE_DEBUG_STATS_H_
