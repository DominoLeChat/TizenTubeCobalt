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


#include "starboard/shared/starboard/player/filter/video_upscale_settings.h"

#include "testing/gtest/include/gtest/gtest.h"

namespace starboard {
namespace {

TEST(VideoUpscaleSettingsTest, IsOnByDefaultAndToggles) {
  EXPECT_TRUE(IsVideoUpscaleEnabled());
  SetVideoUpscaleEnabled(false);
  EXPECT_FALSE(IsVideoUpscaleEnabled());
  SetVideoUpscaleEnabled(true);
  EXPECT_TRUE(IsVideoUpscaleEnabled());
}

TEST(VideoUpscaleSettingsTest, CleanupIsMediumByDefaultAndClamped) {
  EXPECT_EQ(GetVideoCleanupLevel(), 2);
  SetVideoCleanupLevel(0);
  EXPECT_EQ(GetVideoCleanupLevel(), 0);
  SetVideoCleanupLevel(3);
  EXPECT_EQ(GetVideoCleanupLevel(), 3);
  SetVideoCleanupLevel(7);
  EXPECT_EQ(GetVideoCleanupLevel(), 3);
  SetVideoCleanupLevel(-1);
  EXPECT_EQ(GetVideoCleanupLevel(), 0);
  SetVideoCleanupLevel(2);
}

TEST(VideoUpscaleSettingsTest, ReachesTheScreenWithoutOvershooting) {
  const std::vector<float> two = {2.f};
  const std::vector<float> many = {1.5f, 2.f, 3.f, 4.f};
  // 4K screen.
  EXPECT_EQ(ChooseVideoUpscaleFactor(1080, 2160, two), 2.f);
  EXPECT_EQ(ChooseVideoUpscaleFactor(720, 2160, many), 3.f);
  EXPECT_EQ(ChooseVideoUpscaleFactor(720, 2160, two), 2.f);  // 1440p.
  EXPECT_EQ(ChooseVideoUpscaleFactor(480, 2160, many), 4.f);
  EXPECT_EQ(ChooseVideoUpscaleFactor(1440, 2160, many), 1.5f);
  // 1440p x2 = 2880p would be scaled down again: not worth it.
  EXPECT_EQ(ChooseVideoUpscaleFactor(1440, 2160, two), 0.f);
  // A few pixels less than 1080 (cropped videos) still count.
  EXPECT_EQ(ChooseVideoUpscaleFactor(1072, 2160, two), 2.f);
  EXPECT_EQ(ChooseVideoUpscaleFactor(1140, 2160, two), 0.f);
  // 1080p screen.
  EXPECT_EQ(ChooseVideoUpscaleFactor(1080, 1080, many), 0.f);
  EXPECT_EQ(ChooseVideoUpscaleFactor(720, 1080, many), 1.5f);
  EXPECT_EQ(ChooseVideoUpscaleFactor(480, 1080, many), 2.f);
}

TEST(VideoUpscaleSettingsTest, IgnoresInvalidInput) {
  EXPECT_EQ(ChooseVideoUpscaleFactor(2160, 2160, {2.f}), 0.f);
  EXPECT_EQ(ChooseVideoUpscaleFactor(0, 2160, {2.f}), 0.f);
  EXPECT_EQ(ChooseVideoUpscaleFactor(720, 0, {2.f}), 0.f);
  EXPECT_EQ(ChooseVideoUpscaleFactor(720, 2160, {}), 0.f);
  EXPECT_EQ(ChooseVideoUpscaleFactor(720, 2160, {1.f, 0.5f}), 0.f);
}

}  // namespace
}  // namespace starboard
