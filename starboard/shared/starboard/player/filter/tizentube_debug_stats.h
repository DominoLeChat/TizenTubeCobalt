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

  // The PCM audio sink ran out of audio while playing (a dropout).
  static void ReportAudioUnderflow();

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

  // Exposed for tests.
  static std::string EscapeJson(const std::string& value);
  // Linear level to dBFS, -120 for silence.
  static double ToDbfs(double level);

 private:
  static std::atomic<bool> enabled_;
};

}  // namespace starboard

#endif  // STARBOARD_SHARED_STARBOARD_PLAYER_FILTER_TIZENTUBE_DEBUG_STATS_H_
