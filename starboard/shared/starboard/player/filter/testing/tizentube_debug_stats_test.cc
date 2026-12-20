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

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

#include "testing/gtest/include/gtest/gtest.h"

namespace starboard {
namespace {

bool Contains(const std::string& text, const std::string& part) {
  return text.find(part) != std::string::npos;
}

TEST(TizenTubeDebugStatsTest, EscapesJson) {
  EXPECT_EQ(TizenTubeDebugStats::EscapeJson("a\"b\\c\nd\x01"),
            "a\\\"b\\\\c\\nd\\u0001");
  EXPECT_EQ(TizenTubeDebugStats::EscapeJson("1920×1080 · 3 µs"), "1920×1080 · 3 µs");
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

  EXPECT_FALSE(Contains(TizenTubeDebugStats::ToJson(""), "cleanup"));
  TizenTubeDebugStats::ReportVideoCleanup("medium · 1920×1080 in 10 bits");
  EXPECT_TRUE(Contains(TizenTubeDebugStats::ToJson(""),
                       "\"cleanup\":\"medium · 1920×1080 in 10 bits\""));
  TizenTubeDebugStats::ReportVideoCleanup("");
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

TEST(TizenTubeDebugStatsTest, ReportsFrameLeadAndEffectsDelay) {
  TizenTubeDebugStats::SetEnabled(true);
  TizenTubeDebugStats::ToJson("");  // Starts a new interval.
  TizenTubeDebugStats::ReportVideoFrameLead(80'000);
  TizenTubeDebugStats::ReportVideoFrameLead(-3'500);
  TizenTubeDebugStats::ReportAudioLatencyCompensation(21'333);
  std::string json = TizenTubeDebugStats::ToJson("");
  EXPECT_TRUE(Contains(json, "\"leadFrames\":2"));
  EXPECT_TRUE(Contains(json, "\"leadMinMs\":-3.5"));
  EXPECT_TRUE(Contains(json, "\"leadLateFrames\":1"));
  EXPECT_TRUE(Contains(json, "\"latencyMs\":21.3"));
  json = TizenTubeDebugStats::ToJson("");
  EXPECT_FALSE(Contains(json, "leadFrames"));
  TizenTubeDebugStats::ReportAudioLatencyCompensation(0);
  TizenTubeDebugStats::SetEnabled(false);
}

TEST(TizenTubeDebugStatsTest, MeasuresRealAudioBitrate) {
  TizenTubeDebugStats::SetEnabled(true);
  TizenTubeDebugStats::ReportAudioPath("PCM", "2 ch, 48000 Hz", "opus");
  // 20 ms Opus packets of 400 bytes = 160 kb/s.
  for (int i = 0; i < 100; ++i) {
    TizenTubeDebugStats::ReportEncodedAudio(400, i * 20'000);
  }
  std::string json = TizenTubeDebugStats::ToJson("");
  EXPECT_TRUE(Contains(json, "\"encodedKbps\":160.0")) << json;
  EXPECT_TRUE(Contains(json, "\"encodedAvgKbps\":160.0")) << json;

  // A seek (backwards, then forwards by minutes) is not counted as audio,
  // and the next second only has 64 kb/s packets.
  TizenTubeDebugStats::ReportEncodedAudio(160, 0);
  TizenTubeDebugStats::ReportEncodedAudio(160, 300'000'000);
  for (int i = 1; i <= 50; ++i) {
    TizenTubeDebugStats::ReportEncodedAudio(160, 300'000'000 + i * 20'000);
  }
  json = TizenTubeDebugStats::ToJson("");
  EXPECT_TRUE(Contains(json, "\"encodedKbps\":64.0")) << json;
  // (99 x 400 + 50 x 160 bytes) over 1.98 + 1 s.
  EXPECT_TRUE(Contains(json, "\"encodedAvgKbps\":127.8")) << json;

  // A new playback starts from scratch.
  TizenTubeDebugStats::ReportAudioPath("PCM", "2 ch, 48000 Hz", "aac");
  json = TizenTubeDebugStats::ToJson("");
  EXPECT_FALSE(Contains(json, "encodedAvgKbps")) << json;
  TizenTubeDebugStats::SetEnabled(false);
}

// Writes an AudioSpecificConfig bit by bit.
class BitWriter {
 public:
  void Write(int value, int bits) {
    for (int i = bits - 1; i >= 0; --i) {
      if (count_ % 8 == 0) {
        bytes_.push_back(0);
      }
      if ((value >> i) & 1) {
        bytes_.back() |= 0x80 >> (count_ % 8);
      }
      ++count_;
    }
  }
  const std::vector<uint8_t>& bytes() const { return bytes_; }

 private:
  std::vector<uint8_t> bytes_;
  int count_ = 0;
};

TEST(TizenTubeDebugStatsTest, DescribesAacProfiles) {
  // YouTube's itag 140: AAC-LC, 44.1 kHz, stereo.
  EXPECT_EQ(TizenTubeDebugStats::DescribeAacConfig({0x12, 0x10}), "AAC-LC");

  // Explicit HE-AAC (object type 5), 22.05 kHz core, 44.1 kHz output.
  BitWriter explicit_sbr;
  explicit_sbr.Write(5, 5);
  explicit_sbr.Write(7, 4);
  explicit_sbr.Write(2, 4);
  explicit_sbr.Write(4, 4);
  explicit_sbr.Write(2, 5);
  explicit_sbr.Write(0, 3);
  EXPECT_EQ(TizenTubeDebugStats::DescribeAacConfig(explicit_sbr.bytes()),
            "HE-AAC (SBR)");

  // HE-AAC v2 (object type 29).
  BitWriter explicit_ps;
  explicit_ps.Write(29, 5);
  explicit_ps.Write(7, 4);
  explicit_ps.Write(1, 4);
  explicit_ps.Write(4, 4);
  explicit_ps.Write(2, 5);
  explicit_ps.Write(0, 3);
  EXPECT_EQ(TizenTubeDebugStats::DescribeAacConfig(explicit_ps.bytes()),
            "HE-AAC v2 (SBR+PS)");

  // Backward compatible signaling: AAC-LC, then the 0x2b7 sync extension.
  BitWriter compatible;
  compatible.Write(2, 5);
  compatible.Write(7, 4);
  compatible.Write(2, 4);
  compatible.Write(0, 3);  // GASpecificConfig.
  compatible.Write(0x2b7, 11);
  compatible.Write(5, 5);
  compatible.Write(1, 1);
  compatible.Write(4, 4);
  EXPECT_EQ(TizenTubeDebugStats::DescribeAacConfig(compatible.bytes()),
            "HE-AAC (SBR)");

  EXPECT_EQ(TizenTubeDebugStats::DescribeAacConfig({}), "");
}

TEST(TizenTubeDebugStatsTest, DescribesOpusPackets) {
  // Configuration 31 (CELT, fullband, 20 ms), stereo.
  EXPECT_EQ(TizenTubeDebugStats::DescribeOpusToc(31 << 3 | 4),
            "CELT, band 20 kHz, 20 ms frames, stereo");
  // Configuration 16 (CELT, narrowband, 2.5 ms), mono.
  EXPECT_EQ(TizenTubeDebugStats::DescribeOpusToc(16 << 3),
            "CELT, band 4 kHz, 2.5 ms frames, mono");
  // Configuration 13 (hybrid, super wideband, 20 ms).
  EXPECT_EQ(TizenTubeDebugStats::DescribeOpusToc(13 << 3 | 4),
            "hybrid, band 12 kHz, 20 ms frames, stereo");
  // Configuration 10 (SILK, wideband, 40 ms).
  EXPECT_EQ(TizenTubeDebugStats::DescribeOpusToc(10 << 3),
            "SILK (voice), band 8 kHz, 40 ms frames, mono");
}

// Stereo noise made of sines every 97 Hz up to |top_hz|.
std::vector<float> Tones(int frames, double top_hz, int sample_rate) {
  std::vector<float> pcm(frames * 2, 0.f);
  int count = 0;
  for (double f = 97; f <= top_hz; f += 97) {
    ++count;
  }
  double phase_seed = 1;
  for (double f = 97; f <= top_hz; f += 97) {
    phase_seed = std::fmod(phase_seed * 7.31 + 0.17, 6.283);
    for (int i = 0; i < frames; ++i) {
      const float v = static_cast<float>(
          0.5 / count * std::sin(2 * M_PI * f * i / sample_rate + phase_seed));
      pcm[2 * i] += v;
      pcm[2 * i + 1] += v;
    }
  }
  return pcm;
}

TEST(TizenTubeDebugStatsTest, MeasuresAudioBandwidth) {
  constexpr int kRate = 48000;
  TizenTubeBandwidthMeter meter;
  EXPECT_EQ(meter.TakeBandwidthHz(), -1);  // Nothing yet.

  // Content up to 16 kHz, like a lossy codec's cut: measured within a band.
  std::vector<float> pcm = Tones(kRate, 16000, kRate);
  for (int i = 0; i < kRate; i += 480) {
    meter.Add(pcm.data() + 2 * i, 480, 2, kRate);
  }
  double bandwidth = meter.TakeBandwidthHz();
  EXPECT_GT(bandwidth, 15800);
  EXPECT_LT(bandwidth, 16600);

  // Up to 11 kHz, at 44.1 kHz.
  pcm = Tones(44100, 11000, 44100);
  meter.Add(pcm.data(), 44100, 2, 44100);
  bandwidth = meter.TakeBandwidthHz();
  EXPECT_GT(bandwidth, 10800);
  EXPECT_LT(bandwidth, 11600);

  // Silence: no measurement.
  std::vector<float> silence(kRate * 2, 0.f);
  meter.Add(silence.data(), kRate, 2, kRate);
  EXPECT_EQ(meter.TakeBandwidthHz(), -1);

  // Through the stats: before and after the effects.
  TizenTubeDebugStats::SetEnabled(true);
  TizenTubeDebugStats::ToJson("");
  pcm = Tones(kRate, 16000, kRate);
  TizenTubeDebugStats::AnalyzeAudio(false, pcm.data(), kRate, 2, kRate);
  std::string json = TizenTubeDebugStats::ToJson("");
  EXPECT_TRUE(Contains(json, "\"bandwidth\":{\"inHz\":16")) << json;
  EXPECT_TRUE(Contains(json, "\"outHz\":-1}")) << json;
  TizenTubeDebugStats::SetEnabled(false);
}

}  // namespace
}  // namespace starboard
