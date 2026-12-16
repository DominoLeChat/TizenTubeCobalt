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

#include "starboard/shared/starboard/player/filter/tizentube_debug_stats.h"

#include <string>

#include "testing/gtest/include/gtest/gtest.h"

namespace starboard {
namespace {

bool Contains(const std::string& text, const std::string& part) {
  return text.find(part) != std::string::npos;
}

TEST(TizenTubeDebugStatsTest, EscapesJson) {
  EXPECT_EQ(TizenTubeDebugStats::EscapeJson("a\"b\\c\nd\x01"),
            "a\\\"b\\\\c\\nd\\u0001");
  EXPECT_EQ(TizenTubeDebugStats::EscapeJson("Désactivé"), "Désactivé");
}

TEST(TizenTubeDebugStatsTest, ConvertsToDbfs) {
  EXPECT_DOUBLE_EQ(TizenTubeDebugStats::ToDbfs(1.0), 0.0);
  EXPECT_NEAR(TizenTubeDebugStats::ToDbfs(0.5), -6.02, 0.01);
  EXPECT_DOUBLE_EQ(TizenTubeDebugStats::ToDbfs(0), -120);
}

TEST(TizenTubeDebugStatsTest, ComputesPeak) {
  const float samples[] = {0.1f, -0.7f, 0.3f, 0.5f};
  EXPECT_FLOAT_EQ(TizenTubeDebugStats::Peak(samples, 4), 0.7f);
  EXPECT_FLOAT_EQ(TizenTubeDebugStats::Peak(samples, 0), 0.f);
}

TEST(TizenTubeDebugStatsTest, ReportsMediaStateAndResetsLevels) {
  TizenTubeDebugStats::SetEnabled(true);
  TizenTubeDebugStats::ReportAudioPath("PCM", "2 ch, 48000 Hz", "opus");
  TizenTubeDebugStats::ReportVideoDecoder("OMX.Nvidia.vp9.decode", false);
  TizenTubeDebugStats::ReportVideoPipeline("vp9", "punch-out", false);
  TizenTubeDebugStats::ReportAudioProcessing(0.5f, 1.0f, 48000, 4800, 48000);

  std::string json = TizenTubeDebugStats::ToJson("enabled=1");
  EXPECT_EQ(json.front(), '{');
  EXPECT_EQ(json.back(), '}');
  EXPECT_TRUE(Contains(json, "\"path\":\"PCM\""));
  EXPECT_TRUE(Contains(json, "\"effects\":\"enabled=1\""));
  EXPECT_TRUE(Contains(json, "\"peakInDb\":-6.0"));
  EXPECT_TRUE(Contains(json, "\"peakOutDb\":0.0"));
  // 48 us of processing for 100 ms of audio.
  EXPECT_TRUE(Contains(json, "\"dspLoad\":0.05"));
  // No limiting reported.
  EXPECT_TRUE(Contains(json, "\"limiterDb\":0.0"));
  EXPECT_TRUE(Contains(json, "\"limiterPct\":0.0"));
  EXPECT_TRUE(Contains(json, "\"hardware\":true"));
  EXPECT_TRUE(Contains(json, "\"cpu\":{"));
  EXPECT_TRUE(Contains(json, "\"memory\":{"));

  // Levels describe the time since the previous call.
  json = TizenTubeDebugStats::ToJson("");
  EXPECT_TRUE(Contains(json, "\"buffers\":0"));
  EXPECT_FALSE(Contains(json, "peakInDb"));

  // Limiter: 1200 of 9600 frames, down to -3 dB at most.
  TizenTubeDebugStats::ReportAudioProcessing(0.5f, 0.9f, 0, 4800, 48000, 1200,
                                             0.708f);
  TizenTubeDebugStats::ReportAudioProcessing(0.5f, 0.9f, 0, 4800, 48000, 0,
                                             0.9f);
  json = TizenTubeDebugStats::ToJson("");
  EXPECT_TRUE(Contains(json, "\"limiterDb\":-3.0"));
  EXPECT_TRUE(Contains(json, "\"limiterPct\":12.5"));

  TizenTubeDebugStats::ReportVideoDecoder("c2.android.av1.decoder", false);
  EXPECT_TRUE(Contains(TizenTubeDebugStats::ToJson(""), "\"hardware\":false"));

  // The upscaler status only shows on platforms that report one.
  EXPECT_FALSE(Contains(TizenTubeDebugStats::ToJson(""), "upscale"));
  TizenTubeDebugStats::ReportVideoUpscale("1280×720 → 2560×1440 (x2)");
  EXPECT_TRUE(Contains(TizenTubeDebugStats::ToJson(""),
                       "\"upscale\":\"1280×720 → 2560×1440 (x2)\""));
  TizenTubeDebugStats::ReportVideoUpscale("");
  TizenTubeDebugStats::SetEnabled(false);
}

TEST(TizenTubeDebugStatsTest, ReportsPictureVsSoundOffset) {
  TizenTubeDebugStats::SetEnabled(true);
  TizenTubeDebugStats::ToJson("");  // Starts a new interval.
  // On time, 2 ms early, then 12 ms late.
  TizenTubeDebugStats::ReportVideoFrameRelease(1'000'000, 1'000'000);
  TizenTubeDebugStats::ReportVideoFrameRelease(2'000'000, 0);
  TizenTubeDebugStats::ReportVideoFrameRelease(0, 12'000'000);

  std::string json = TizenTubeDebugStats::ToJson("");
  EXPECT_TRUE(Contains(json, "\"syncFrames\":3"));
  EXPECT_TRUE(Contains(json, "\"avOffsetMs\":3.3"));
  EXPECT_TRUE(Contains(json, "\"avWorstMs\":12.0"));
  EXPECT_TRUE(Contains(json, "\"avLateFrames\":1"));

  json = TizenTubeDebugStats::ToJson("");
  EXPECT_TRUE(Contains(json, "\"syncFrames\":0"));
  EXPECT_FALSE(Contains(json, "avOffsetMs"));
  TizenTubeDebugStats::SetEnabled(false);
}

}  // namespace
}  // namespace starboard
