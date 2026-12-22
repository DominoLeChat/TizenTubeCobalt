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

#include "starboard/shared/starboard/player/filter/video_cleanup_speed.h"

#include "testing/gtest/include/gtest/gtest.h"

namespace starboard {
namespace {

// Feeds |count| frames 40 ms apart (25 fps), each taking |ms|.
std::string Feed(VideoCleanupSpeed* speed, int count, double ms,
                 int64_t* time_us) {
  std::string last;
  for (int i = 0; i < count; ++i) {
    std::string change = speed->OnFrame(ms, ms * 0.9, *time_us);
    if (!change.empty()) {
      last = change;
    }
    *time_us += 40'000;
  }
  return last;
}

TEST(VideoCleanupSpeedTest, UpToNinetyPercentOfTheFrameTimeIsFine) {
  // 4K at 24 fps on Apple TV: 30.8 ms for 41.7 ms between frames played
  // without a dropped frame.
  VideoCleanupSpeed speed;
  speed.Start(3);
  int64_t time = 0;
  EXPECT_EQ(Feed(&speed, 300, 35.5, &time), "");
  EXPECT_EQ(speed.active_level(), 3);
}

TEST(VideoCleanupSpeedTest, FastEnoughKeepsTheLevel) {
  VideoCleanupSpeed speed;
  speed.Start(2);
  int64_t time = 0;
  EXPECT_EQ(Feed(&speed, 200, 25.0, &time), "");
  EXPECT_EQ(speed.active_level(), 2);
  EXPECT_EQ(speed.Status("1920×1080"),
            "medium · 1920×1080 (25.0 ms/frame, GPU 22.5 ms)");
}

TEST(VideoCleanupSpeedTest, WarmupFramesAreNotCounted) {
  VideoCleanupSpeed speed;
  speed.Start(2);
  int64_t time = 0;
  // Very slow at first (GPU warming up), then fast.
  Feed(&speed, VideoCleanupSpeed::kWarmupFrames, 200.0, &time);
  EXPECT_EQ(Feed(&speed, 100, 10.0, &time), "");
  EXPECT_EQ(speed.active_level(), 2);
}

TEST(VideoCleanupSpeedTest, TooSlowGoesOneLevelLighterButNeverOff) {
  VideoCleanupSpeed speed;
  speed.Start(3);
  int64_t time = 0;
  EXPECT_EQ(Feed(&speed, 60, 38.0, &time),
            "lowered to medium, too slow (38.0 ms/frame, GPU 34.2 ms, for 40.0 "
            "ms between frames)");
  EXPECT_EQ(speed.active_level(), 2);
  EXPECT_TRUE(speed.lowered());
  EXPECT_EQ(Feed(&speed, 60, 38.0, &time).rfind("lowered to light", 0), 0u);
  EXPECT_EQ(Feed(&speed, 60, 38.0, &time),
            "light, kept on although slower than the video (38.0 ms/frame, "
            "GPU 34.2 ms, for 40.0 ms between frames)");
  EXPECT_TRUE(speed.too_slow());
  // Never off.
  EXPECT_EQ(speed.active_level(), 1);
  // Said once; the running status says it too.
  EXPECT_EQ(Feed(&speed, 100, 38.0, &time), "");
  EXPECT_EQ(speed.active_level(), 1);
  EXPECT_NE(speed.Status("3840×2160").find(
                "kept on although slower than the video (40.0 ms between "
                "frames)"),
            std::string::npos);
  // A new stream starts again at the chosen level.
  speed.Start(3);
  EXPECT_EQ(speed.active_level(), 3);
  EXPECT_FALSE(speed.lowered());
}

TEST(VideoCleanupSpeedTest, LoweredStatusSaysSo) {
  VideoCleanupSpeed speed;
  speed.Start(3);
  int64_t time = 0;
  Feed(&speed, 60, 38.0, &time);
  Feed(&speed, 30, 20.0, &time);
  EXPECT_EQ(speed.Status("1920×1080"),
            "medium · 1920×1080 (20.0 ms/frame, GPU 18.0 ms), lowered from "
            "strong to keep up");
}

TEST(VideoCleanupSpeedTest, SeeksDoNotCountAsFrameIntervals) {
  VideoCleanupSpeed speed;
  speed.Start(2);
  int64_t time = 0;
  Feed(&speed, 30, 25.0, &time);
  time += 60'000'000;  // A seek one minute later.
  EXPECT_EQ(Feed(&speed, 100, 25.0, &time), "");
  EXPECT_EQ(speed.active_level(), 2);
}

TEST(VideoCleanupSpeedTest, SkippedFramesDoNotHideTheRealFrameRate) {
  // 60 fps, but every other frame skipped: timestamps 33.3 ms apart.
  VideoCleanupSpeed speed;
  speed.Start(2);
  int64_t time = 0;
  std::string change;
  for (int i = 0; i < 80 && change.empty(); ++i) {
    change = speed.OnFrame(25.0, 0, time, 2);
    time += 33'333;
  }
  EXPECT_EQ(change, "lowered to light, too slow (25.0 ms/frame, for 16.7 ms "
                    "between frames)");
}

TEST(VideoCleanupSpeedTest, LostFramesDoNotHideTheRealFrameRate) {
  // 1440p60 on a SHIELD: frames lost before the filter saw them (replaced
  // in the SurfaceTexture), so the frames it draws are 33.3 ms apart and
  // each looks like the only one. The decoder's input timestamps say 60 fps.
  VideoCleanupSpeed speed;
  speed.Start(2);
  int64_t time = 0;
  std::string change;
  for (int i = 0; i < 80 && change.empty(); ++i) {
    speed.SetKnownFrameIntervalMs(16.683);
    change = speed.OnFrame(17.1, 0, time, 1);
    time += 33'367;
  }
  EXPECT_EQ(change, "lowered to light, too slow (17.1 ms/frame, for 16.7 ms "
                    "between frames)");
}

TEST(VideoCleanupSpeedTest, UnknownFrameIntervalFallsBackToTheMeasuredOne) {
  VideoCleanupSpeed speed;
  speed.Start(2);
  speed.SetKnownFrameIntervalMs(0);
  int64_t time = 0;
  EXPECT_EQ(Feed(&speed, 100, 25.0, &time), "");
  EXPECT_EQ(speed.active_level(), 2);
}

}  // namespace
}  // namespace starboard
