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

// Runs the Metal kernels of "Picture cleanup" on the CPU. Standalone:
//
//   sed -n '/R"MSL(/,/)MSL"/p' \
//       starboard/tvos/shared/media/video_artifact_filter_kernels.h \
//       | sed '1d;$d' > /tmp/video_artifact_filter_kernels.inc
//   clang++ -std=c++20 -Wall -Wextra -Werror -Wno-unknown-attributes \
//       -I. -I/tmp -Ithird_party/googletest/src/googletest/include \
//       -Ithird_party/googletest/src/googletest \
//       starboard/tvos/shared/media/testing/video_artifact_filter_test.cc \
//       third_party/googletest/src/googletest/src/gtest-all.cc \
//       third_party/googletest/src/googletest/src/gtest_main.cc \
//       -lpthread -o /tmp/video_artifact_filter_test && \
//   /tmp/video_artifact_filter_test

#include <cmath>
#include <cstdint>

#include "gtest/gtest.h"
#include "starboard/tvos/shared/media/testing/video_artifact_filter_cpu.h"

namespace starboard {
namespace testing {
namespace {

constexpr int kWidth = 96;
constexpr int kHeight = 64;
constexpr VideoArtifactDepth k8 = VideoArtifactDepth::kEightBit;
constexpr VideoArtifactDepth k10 = VideoArtifactDepth::kTenBitIn16;

CpuFrame MakeFrame(int width = kWidth, int height = kHeight) {
  return CpuFrame{metal_shim::Plane(width, height, 1),
                  metal_shim::Plane(width / 2, height / 2, 2)};
}

// An 8-bit frame filled by |luma|(x, y) and a neutral chroma.
template <typename F>
CpuFrame EightBitFrame(F luma) {
  CpuFrame frame = MakeFrame();
  for (int y = 0; y < kHeight; y++) {
    for (int x = 0; x < kWidth; x++) {
      *frame.y.at(x, y) = std::round(luma(x, y)) / 255.f;
    }
  }
  for (float& v : frame.uv.data) v = 128.f / 255.f;
  return frame;
}

// 10-bit code of a P010 output value.
float Code10(float unorm) { return unorm * 65535.f / 64.f; }

TEST(VideoArtifactFilterTest, ParamsMatchTheKernelLayout) {
  // Checked at compile time by video_artifact_filter_cpu.h; the offsets of
  // the last fields catch a reordering.
  EXPECT_EQ(offsetof(VideoArtifactParams, sigma_guide),
            offsetof(metal_shim::TTCArtifactParams, sigma_guide));
  EXPECT_EQ(offsetof(VideoArtifactParams, deband_iterations),
            offsetof(metal_shim::TTCArtifactParams, deband_iterations));
  EXPECT_EQ(offsetof(VideoArtifactParams, radius),
            offsetof(metal_shim::TTCArtifactParams, radius));
}

TEST(VideoArtifactFilterTest, FlatPictureIsUnchanged) {
  CpuFrame in = EightBitFrame([](int, int) { return 100.f; });
  for (int level = 0; level <= 3; level++) {
    CpuFrame out = MakeFrame();
    RunCpuFilter(in, out, level, k8, k10);
    for (float v : out.y.data) ASSERT_FLOAT_EQ(Code10(v), 400.f);
    for (float v : out.uv.data) ASSERT_FLOAT_EQ(Code10(v), 512.f);
  }
}

TEST(VideoArtifactFilterTest, OffKeepsEveryPixel) {
  CpuFrame in = EightBitFrame(
      [](int x, int y) { return float((x * 37 + y * 91) % 256); });
  CpuFrame out = MakeFrame();
  RunCpuFilter(in, out, 0, k8, k8);
  for (size_t i = 0; i < in.y.data.size(); i++) {
    ASSERT_FLOAT_EQ(out.y.data[i] * 255.f, in.y.data[i] * 255.f);
  }
}

TEST(VideoArtifactFilterTest, BandsBecomeAGradient) {
  // A slow ramp that 8 bits (and a codec) turned into flat steps of 1 code
  // value every 12 pixels.
  CpuFrame in = EightBitFrame([](int x, int) { return 60.f + x / 12; });
  CpuFrame out = MakeFrame();
  RunCpuFilter(in, out, 2, k8, k10);
  // The ideal ramp, in 10-bit codes, centred on each step.
  double error_in = 0;
  double error_out = 0;
  int distinct_in = 0;
  int distinct_out = 0;
  float previous_in = -1;
  float previous_out = -1;
  const int y = kHeight / 2;
  for (int x = 16; x < kWidth - 16; x++) {
    const double ideal = 4.0 * (60.0 + (x - 5.5) / 12.0);
    const float v_in = *in.y.at(x, y) * 255.f * 4.f;
    const float v_out = Code10(*out.y.at(x, y));
    error_in += std::fabs(v_in - ideal);
    error_out += std::fabs(v_out - ideal);
    distinct_in += v_in != previous_in;
    distinct_out += v_out != previous_out;
    previous_in = v_in;
    previous_out = v_out;
  }
  EXPECT_LT(error_out, error_in * 0.6);
  // More, finer steps: the 10-bit output is used.
  EXPECT_GT(distinct_out, distinct_in * 2);
}

TEST(VideoArtifactFilterTest, StrongEdgesStaySharp) {
  CpuFrame in =
      EightBitFrame([](int x, int) { return x < kWidth / 2 ? 40.f : 200.f; });
  for (int level = 1; level <= 3; level++) {
    CpuFrame out = MakeFrame();
    RunCpuFilter(in, out, level, k8, k10);
    for (int y = 0; y < kHeight; y++) {
      ASSERT_NEAR(Code10(*out.y.at(kWidth / 2 - 1, y)), 160.f, 1.f);
      ASSERT_NEAR(Code10(*out.y.at(kWidth / 2, y)), 800.f, 1.f);
    }
  }
}

TEST(VideoArtifactFilterTest, RingingNextToAnEdgeIsFlattened) {
  // Dark background with +-2 ripples (mosquito noise) next to a bright bar.
  CpuFrame in = EightBitFrame([](int x, int y) {
    if (x >= 40 && x < 48) return 230.f;
    return 30.f + ((x + y) % 2 ? 2.f : -2.f);
  });
  CpuFrame out = MakeFrame();
  RunCpuFilter(in, out, 2, k8, k10);
  double ripple_in = 0;
  double ripple_out = 0;
  for (int y = 8; y < kHeight - 8; y++) {
    for (int x = 30; x < 38; x++) {
      ripple_in += std::fabs(*in.y.at(x, y) * 1020.f - 120.f);
      ripple_out += std::fabs(Code10(*out.y.at(x, y)) - 120.f);
    }
  }
  EXPECT_LT(ripple_out, ripple_in * 0.7);
  // The bar itself is untouched.
  EXPECT_NEAR(Code10(*out.y.at(44, 30)), 920.f, 1.f);
}

TEST(VideoArtifactFilterTest, ColorBlotchesFollowTheLuma) {
  // Neutral picture with a bright square; the chroma has a color blotch that
  // spills one chroma pixel out of the square (color bleeding), plus noise.
  CpuFrame in = EightBitFrame([](int x, int y) {
    return x >= 32 && x < 64 && y >= 16 && y < 48 ? 200.f : 60.f;
  });
  for (int y = 0; y < kHeight / 2; y++) {
    for (int x = 0; x < kWidth / 2; x++) {
      float* uv = in.uv.at(x, y);
      const bool inside = x >= 16 && x < 32 && y >= 8 && y < 24;
      const bool spill = x == 15 && y >= 8 && y < 24;
      const float noise = ((x * 7 + y * 3) % 5 - 2) * 1.f;
      uv[0] = (inside ? 160.f : spill ? 140.f : 128.f + noise) / 255.f;
      uv[1] = 128.f / 255.f;
    }
  }
  CpuFrame out = MakeFrame();
  RunCpuFilter(in, out, 3, k8, k10);
  // Outside, away from the square: the noise is gone.
  double noise_in = 0;
  double noise_out = 0;
  for (int y = 2; y < 6; y++) {
    for (int x = 2; x < 12; x++) {
      noise_in += std::fabs(*in.uv.at(x, y) * 1020.f - 512.f);
      noise_out += std::fabs(Code10(*out.uv.at(x, y)) - 512.f);
    }
  }
  EXPECT_LT(noise_out, noise_in * 0.5);
  // The color that spilled onto the dark side goes back towards neutral.
  EXPECT_LT(Code10(*out.uv.at(15, 16)) - 512.f, (140.f - 128.f) * 4.f * 0.75f);
  // Inside, the color is kept.
  EXPECT_NEAR(Code10(*out.uv.at(24, 16)), 640.f, 4.f);
  for (float v : out.uv.data) ASSERT_TRUE(std::isfinite(v));
}

TEST(VideoArtifactFilterTest, TenBitInputKeepsItsScale) {
  CpuFrame in = MakeFrame();
  for (float& v : in.y.data) v = 700.f * 64.f / 65535.f;
  for (float& v : in.uv.data) v = 512.f * 64.f / 65535.f;
  CpuFrame out = MakeFrame();
  RunCpuFilter(in, out, 3, k10, k10);
  for (float v : out.y.data) ASSERT_NEAR(Code10(v), 700.f, 0.01f);
  for (float v : out.uv.data) ASSERT_NEAR(Code10(v), 512.f, 0.01f);
}

TEST(VideoArtifactFilterTest, EightBitOutputStaysInRange) {
  CpuFrame in = EightBitFrame(
      [](int x, int y) { return (x + y) % 3 ? 255.f : 0.f; });
  CpuFrame out = MakeFrame();
  RunCpuFilter(in, out, 3, k8, k8);
  for (float v : out.y.data) {
    ASSERT_GE(v, 0.f);
    ASSERT_LE(v, 1.f);
    ASSERT_FLOAT_EQ(v * 255.f, std::round(v * 255.f));
  }
}

TEST(VideoArtifactFilterTest, DistancesFollowTheResolution) {
  const VideoArtifactParams p720 =
      MakeVideoArtifactParams(2, 720, false, k8, k10);
  const VideoArtifactParams p2160 =
      MakeVideoArtifactParams(2, 2160, false, k8, k10);
  const VideoArtifactParams chroma =
      MakeVideoArtifactParams(2, 2160, true, k8, k10);
  EXPECT_LT(p720.deband_radius, p2160.deband_radius);
  EXPECT_FLOAT_EQ(chroma.deband_radius * 2, p2160.deband_radius);
  EXPECT_EQ(MakeVideoArtifactParams(0, 1080, false, k8, k8).deband_iterations,
            0);
  EXPECT_EQ(MakeVideoArtifactParams(9, 1080, false, k8, k8).sigma_range,
            MakeVideoArtifactParams(3, 1080, false, k8, k8).sigma_range);
}

// Cost: texture reads per pixel (center, 4 per smoothing ring, 2 per
// deband direction). Above 1080p the levels read less.
int Reads(const VideoArtifactParams& p) {
  return 1 + 4 * p.radius + 2 * p.deband_iterations;
}

TEST(VideoArtifactFilterTest, LighterLevelsReadFewerPixels) {
  const int expected_1080[] = {7, 9, 15};
  const int expected_2160[] = {3, 7, 9};
  for (int level = 1; level <= 3; level++) {
    EXPECT_EQ(Reads(MakeVideoArtifactParams(level, 1080, false, k8, k8)),
              expected_1080[level - 1]);
    EXPECT_EQ(Reads(MakeVideoArtifactParams(level, 1440, false, k8, k8)),
              expected_2160[level - 1]);
    EXPECT_EQ(Reads(MakeVideoArtifactParams(level, 2160, false, k8, k8)),
              expected_2160[level - 1]);
    // Chroma, a quarter of the pixels (plus the luma guide: 1 + 4 per
    // ring): at most 4 reads per luma pixel.
    const VideoArtifactParams chroma =
        MakeVideoArtifactParams(level, 2160, true, k8, k8);
    EXPECT_LE(Reads(chroma) + 1 + 4 * chroma.radius, 14);
  }
}

TEST(VideoArtifactFilterTest, FourKLightStillDebands) {
  // Above 1080p, Light only debands: bands still turn into a gradient and
  // edges stay sharp.
  constexpr int kW = 96;
  constexpr int kH = 1440;
  CpuFrame in = MakeFrame(kW, kH);
  for (int y = 0; y < kH; y++) {
    for (int x = 0; x < kW; x++) {
      *in.y.at(x, y) =
          (x < 80 ? std::round(60.f + x / 24) : 200.f) / 255.f;
    }
  }
  for (float& v : in.uv.data) v = 128.f / 255.f;
  CpuFrame out = MakeFrame(kW, kH);
  RunCpuFilter(in, out, 1, k8, k10);
  int distinct_in = 0;
  int distinct_out = 0;
  float previous_in = -1;
  float previous_out = -1;
  const int y = kH / 2;
  for (int x = 8; x < 72; x++) {
    const float v_in = *in.y.at(x, y);
    const float v_out = Code10(*out.y.at(x, y));
    distinct_in += v_in != previous_in;
    distinct_out += v_out != previous_out;
    previous_in = v_in;
    previous_out = v_out;
  }
  EXPECT_GT(distinct_out, distinct_in * 2);
  EXPECT_NEAR(Code10(*out.y.at(85, y)), 800.f, 1.f);
}

}  // namespace
}  // namespace testing
}  // namespace starboard
