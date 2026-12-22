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

// TizenTube "Picture cleanup": keeps the filter's cost under the time between
// two frames. Fed with each frame's processing time; when the average is too
// high it goes one level lighter (Strong -> Medium -> Light). It never turns
// the cleanup off: at Light it keeps running and says it is too slow (the
// frames still arrive in time as long as decoding plus cleanup fit in the
// time between two frames). Not thread-safe: used by the thread that filters
// the frames.

#ifndef STARBOARD_SHARED_STARBOARD_PLAYER_FILTER_VIDEO_CLEANUP_SPEED_H_
#define STARBOARD_SHARED_STARBOARD_PLAYER_FILTER_VIDEO_CLEANUP_SPEED_H_

#include <cstdint>
#include <cstdio>
#include <string>

namespace starboard {

class VideoCleanupSpeed {
 public:
  // Share of the time between two frames the filter may take, on average,
  // leaving the rest for decoding.
  static constexpr double kMaxShareOfFrameTime = 0.9;
  // Frames measured before deciding it is too slow.
  static constexpr int kFramesBeforeSpeedCheck = 60;
  // The first frames are slow (GPU clocks and caches warming up).
  static constexpr int kWarmupFrames = 10;
  // The status is refreshed every this many frames.
  static constexpr int kStatusRefreshFrames = 30;

  static const char* LevelName(int level) {
    static const char* const kNames[] = {"off", "light", "medium", "strong"};
    return kNames[level < 0 ? 0 : level > 3 ? 3 : level];
  }

  static std::string Decimal(double value) {
    char text[32];
    snprintf(text, sizeof(text), "%.1f", value);
    return text;
  }

  // A new stream, or a new level chosen by the user.
  void Start(int level) {
    level_ = level;
    active_level_ = level;
    lowered_from_.clear();
    too_slow_ = false;
    frame_interval_ms_ = 0;
    last_timestamp_us_ = -1;
    Restart();
  }

  // The video's frame interval, from its timestamps before any frame could
  // be lost (0 = unknown). Preferred to the interval measured between the
  // frames that reach the filter: when the filter is slow, frames are lost
  // before it sees them (Android replaces a frame waiting in the
  // SurfaceTexture without notice), the measured interval grows to the
  // filter's own pace, and a 60 fps video looks like 30 fps that is kept up
  // with.
  void SetKnownFrameIntervalMs(double interval_ms) {
    known_interval_ms_ = interval_ms > 0 && interval_ms < 200 ? interval_ms : 0;
  }

  int level() const { return level_; }
  // The level used now: lower than level() once lowered.
  int active_level() const { return active_level_; }
  // Still too slow at the lightest level.
  bool too_slow() const { return too_slow_; }
  bool lowered() const { return !lowered_from_.empty(); }
  int frames() const { return frames_; }
  double average_ms() const { return average_ms_; }

  // One frame took |elapsed_ms| (|gpu_ms| of GPU time, 0 if unknown).
  // |timestamp_us| is its presentation time. |frames| is how many frames the
  // decoder gave since the previous call (more than 1 when frames were
  // skipped because the filter didn't keep up). Returns the status to show
  // when the level is lowered, or when it is still too slow at the lightest
  // level (once), else an empty string.
  std::string OnFrame(double elapsed_ms,
                      double gpu_ms,
                      int64_t timestamp_us,
                      int frames = 1) {
    if (active_level_ <= 0) {
      return std::string();
    }
    frames_++;
    if (frames_ > kWarmupFrames) {
      const bool first = frames_ == kWarmupFrames + 1;
      average_ms_ = first ? elapsed_ms : average_ms_ * 0.95 + elapsed_ms * 0.05;
      gpu_ms_ = first ? gpu_ms : gpu_ms_ * 0.95 + gpu_ms * 0.05;
    }
    if (last_timestamp_us_ >= 0 && timestamp_us >= 0) {
      const double interval = (timestamp_us - last_timestamp_us_) / 1000.0 /
                              (frames > 1 ? frames : 1);
      // Ignores seeks and gaps.
      if (interval > 0 && interval < 200) {
        frame_interval_ms_ = frame_interval_ms_ == 0
                                 ? interval
                                 : frame_interval_ms_ * 0.95 + interval * 0.05;
      }
    }
    last_timestamp_us_ = timestamp_us;
    if (known_interval_ms_ > 0) {
      frame_interval_ms_ = known_interval_ms_;
    }
    if (too_slow_ || frames_ < kFramesBeforeSpeedCheck ||
        frame_interval_ms_ <= 0 ||
        average_ms_ <= frame_interval_ms_ * kMaxShareOfFrameTime) {
      return std::string();
    }
    std::string why = "too slow (" + Decimal(average_ms_) + " ms/frame";
    if (gpu_ms_ > 0) {
      why += ", GPU " + Decimal(gpu_ms_) + " ms";
    }
    why += ", for " + Decimal(frame_interval_ms_) + " ms between frames)";
    if (active_level_ > 1) {
      if (lowered_from_.empty()) {
        lowered_from_ = LevelName(active_level_);
      }
      active_level_--;
      Restart();
      return "lowered to " + std::string(LevelName(active_level_)) + ", " +
             why;
    }
    // Never turned off: it keeps running at the lightest level.
    too_slow_ = true;
    return std::string(LevelName(active_level_)) +
           ", kept on although slower than the video (" + why.substr(10);
  }

  // True when the running status should be shown again.
  bool ShouldRefreshStatus() const {
    return (frames_ == 1 && lowered_from_.empty()) ||
           frames_ % kStatusRefreshFrames == 0;
  }

  // "<level> · <what> (x ms/frame, GPU y ms)[, lowered from <level> ...]".
  std::string Status(const std::string& what) const {
    std::string status = std::string(LevelName(active_level_)) + " · " + what;
    if (frames_ > kWarmupFrames) {
      status += " (" + Decimal(average_ms_) + " ms/frame";
      if (gpu_ms_ > 0) {
        status += ", GPU " + Decimal(gpu_ms_) + " ms";
      }
      status += ")";
    }
    if (!lowered_from_.empty()) {
      status += ", lowered from " + lowered_from_ + " to keep up";
    }
    if (too_slow_ && frame_interval_ms_ > 0) {
      status += ", kept on although slower than the video (" +
                Decimal(frame_interval_ms_) + " ms between frames)";
    }
    return status;
  }

 private:
  void Restart() {
    frames_ = 0;
    average_ms_ = 0;
    gpu_ms_ = 0;
  }

  int level_ = -1;
  int active_level_ = -1;
  std::string lowered_from_;
  bool too_slow_ = false;
  int frames_ = 0;
  double average_ms_ = 0;
  double gpu_ms_ = 0;
  double frame_interval_ms_ = 0;
  double known_interval_ms_ = 0;
  int64_t last_timestamp_us_ = -1;
};

}  // namespace starboard

#endif  // STARBOARD_SHARED_STARBOARD_PLAYER_FILTER_VIDEO_CLEANUP_SPEED_H_
