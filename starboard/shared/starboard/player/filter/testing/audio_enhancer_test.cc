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

#include "starboard/shared/starboard/player/filter/audio_enhancer.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "testing/gtest/include/gtest/gtest.h"

namespace starboard {
namespace {

constexpr int kSampleRate = 48000;
constexpr double kPi = 3.14159265358979;

std::vector<float> MakeStereoSine(double frequency,
                                  double amplitude,
                                  int frames) {
  std::vector<float> samples(frames * 2);
  for (int i = 0; i < frames; ++i) {
    const float value = static_cast<float>(
        amplitude * std::sin(2 * kPi * frequency * i / kSampleRate));
    samples[2 * i] = samples[2 * i + 1] = value;
  }
  return samples;
}

// Gain in dB of a sine through the enhancer, measured on its second half.
double SineGainDb(double frequency, const AudioEnhancerSettings& settings) {
  const int frames = kSampleRate;
  std::vector<float> input = MakeStereoSine(frequency, 0.05, frames);
  std::vector<float> output = input;
  AudioEnhancer enhancer(2, kSampleRate);
  enhancer.Process(output.data(), frames, settings);
  double input_energy = 0;
  double output_energy = 0;
  for (int i = frames / 2; i < frames; ++i) {
    input_energy += input[2 * i] * input[2 * i];
    output_energy += output[2 * i] * output[2 * i];
  }
  return 10 * std::log10(output_energy / input_energy);
}

// Runs |samples| through |enhancer| in 960-frame buffers, like the renderer.
void RunEnhancer(AudioEnhancer* enhancer,
                 std::vector<float>* samples,
                 int channels,
                 const AudioEnhancerSettings& settings) {
  const int frames = static_cast<int>(samples->size()) / channels;
  for (int offset = 0; offset < frames; offset += 960) {
    enhancer->Process(samples->data() + static_cast<size_t>(offset) * channels,
                      std::min(960, frames - offset), settings);
  }
}

// RMS level in dB of channel |channel| over the second half of the buffer.
double LevelDb(const std::vector<float>& samples, int channel) {
  const int frames = static_cast<int>(samples.size()) / 2;
  double energy = 0;
  for (int i = frames / 2; i < frames; ++i) {
    energy += samples[2 * i + channel] * samples[2 * i + channel];
  }
  return 10 * std::log10(energy / (frames - frames / 2) + 1e-30);
}

// Level in dB of the |frequency| component of the left channel over the
// second half of the buffer (Goertzel).
double ToneDb(const std::vector<float>& samples, double frequency) {
  const int frames = static_cast<int>(samples.size()) / 2;
  const int start = frames / 2;
  const double coefficient = 2 * std::cos(2 * kPi * frequency / kSampleRate);
  double s1 = 0;
  double s2 = 0;
  for (int i = start; i < frames; ++i) {
    const double s0 = samples[2 * i] + coefficient * s1 - s2;
    s2 = s1;
    s1 = s0;
  }
  const double power = s1 * s1 + s2 * s2 - coefficient * s1 * s2;
  return 10 * std::log10(power + 1e-30);
}

AudioEnhancerSettings On() {
  AudioEnhancerSettings settings;
  settings.enabled = true;
  return settings;
}

TEST(AudioEnhancerTest, DisabledIsBitExact) {
  std::vector<float> input = MakeStereoSine(440, 0.5, 4800);
  std::vector<float> output = input;
  AudioEnhancerSettings settings = On();
  settings.enabled = false;
  settings.bass_db = 9;
  settings.eq_db[3] = 6;
  AudioEnhancer enhancer(2, kSampleRate);
  enhancer.Process(output.data(), 4800, settings);
  EXPECT_EQ(input, output);
}

TEST(AudioEnhancerTest, EnabledWithoutEffectIsBitExact) {
  std::vector<float> input = MakeStereoSine(440, 0.5, 4800);
  std::vector<float> output = input;
  AudioEnhancer enhancer(2, kSampleRate);
  enhancer.Process(output.data(), 4800, On());
  EXPECT_EQ(input, output);
}

TEST(AudioEnhancerTest, EqualizerBandsMatchTheirGain) {
  AudioEnhancerSettings settings = On();
  settings.eq_db[5] = 6;   // 1 kHz.
  settings.eq_db[2] = -6;  // 125 Hz.
  EXPECT_NEAR(SineGainDb(1000, settings), 6, 0.3);
  EXPECT_NEAR(SineGainDb(125, settings), -6, 0.3);
  EXPECT_NEAR(SineGainDb(8000, settings), 0, 0.5);
}

TEST(AudioEnhancerTest, NaturalBassShelf) {
  AudioEnhancerSettings settings = On();
  settings.bass_db = 9;
  settings.bass_hz = 100;
  EXPECT_NEAR(SineGainDb(30, settings), 9, 0.6);
  EXPECT_NEAR(SineGainDb(2000, settings), 0, 0.2);
}

TEST(AudioEnhancerTest, DynamicBassBacksOffWhenLoud) {
  AudioEnhancerSettings settings = On();
  settings.bass_mode = AudioEnhancerSettings::kBassDynamic;
  settings.bass_db = 12;
  settings.bass_hz = 100;
  settings.preamp_db = -12;  // Keep the limiter out of the measure.
  auto gain = [&](double amplitude) {
    std::vector<float> samples = MakeStereoSine(40, amplitude, kSampleRate);
    std::vector<float> input = samples;
    AudioEnhancer enhancer(2, kSampleRate);
    RunEnhancer(&enhancer, &samples, 2, settings);
    return LevelDb(samples, 0) - LevelDb(input, 0) + 12;
  };
  const double quiet = gain(0.02);
  const double loud = gain(0.9);
  EXPECT_GT(quiet, 8);
  EXPECT_LT(loud, quiet - 3);
}

TEST(AudioEnhancerTest, PsychoacousticBassAddsHarmonics) {
  AudioEnhancerSettings settings = On();
  settings.bass_mode = AudioEnhancerSettings::kBassPsychoacoustic;
  settings.bass_db = 12;
  settings.bass_hz = 100;
  std::vector<float> samples = MakeStereoSine(50, 0.3, kSampleRate);
  const double before = ToneDb(samples, 150);
  AudioEnhancer enhancer(2, kSampleRate);
  RunEnhancer(&enhancer, &samples, 2, settings);
  EXPECT_GT(ToneDb(samples, 150), before + 30);
}

TEST(AudioEnhancerTest, ClarityPreampAndOutputGains) {
  AudioEnhancerSettings settings = On();
  settings.clarity_db = 6;
  settings.clarity_hz = 2000;
  EXPECT_NEAR(SineGainDb(2000, settings), 6, 0.3);
  EXPECT_NEAR(SineGainDb(100, settings), 0, 0.3);
  settings = On();
  settings.preamp_db = -6;
  EXPECT_NEAR(SineGainDb(1000, settings), -6, 0.1);
  settings.preamp_db = -9;
  settings.output_db = 3;
  EXPECT_NEAR(SineGainDb(1000, settings), -6, 0.1);
}

TEST(AudioEnhancerTest, TrebleRestorationAddsHarmonics) {
  AudioEnhancerSettings settings = On();
  settings.treble_db = -10;
  settings.treble_hz = 10000;
  std::vector<float> samples = MakeStereoSine(7000, 0.3, kSampleRate / 2);
  const double before = ToneDb(samples, 14000);
  AudioEnhancer enhancer(2, kSampleRate);
  RunEnhancer(&enhancer, &samples, 2, settings);
  EXPECT_GT(ToneDb(samples, 14000), before + 40);
}

TEST(AudioEnhancerTest, ExciterAddsHarmonicsAboveFiveKilohertz) {
  std::vector<float> clean = MakeStereoSine(3500, 0.1, kSampleRate / 2);
  double previous = ToneDb(clean, 7000);
  for (int level = 1; level <= AudioEnhancerSettings::kMaxLevel; ++level) {
    AudioEnhancerSettings settings = On();
    settings.exciter = level;
    std::vector<float> samples = clean;
    AudioEnhancer enhancer(2, kSampleRate);
    RunEnhancer(&enhancer, &samples, 2, settings);
    const double octave = ToneDb(samples, 7000);
    SCOPED_TRACE(level);
    EXPECT_GT(octave, previous + 3);
    // Quiet next to the tone itself: between -30 and -12 dB.
    const double relative = octave - ToneDb(samples, 3500);
    EXPECT_GT(relative, -36);
    EXPECT_LT(relative, -12);
    previous = octave;
  }
  // Nothing added under the 3 kHz source band.
  AudioEnhancerSettings settings = On();
  settings.exciter = 3;
  std::vector<float> low = MakeStereoSine(500, 0.3, kSampleRate / 2);
  AudioEnhancer enhancer(2, kSampleRate);
  RunEnhancer(&enhancer, &low, 2, settings);
  EXPECT_LT(ToneDb(low, 1000) - ToneDb(low, 500), -60);
}

TEST(AudioEnhancerTest, SonicBoostsQuietTrebleAndDelaysTheBass) {
  // Quiet treble: boosted by about the level's gain (+6 dB at level 2).
  AudioEnhancerSettings settings = On();
  settings.sonic = 2;
  EXPECT_NEAR(SineGainDb(8000, settings), 6, 1);
  // The mids stay where they are.
  EXPECT_NEAR(SineGainDb(700, settings), 0, 1.5);
  // Loud treble gets less.
  std::vector<float> loud = MakeStereoSine(8000, 0.8, kSampleRate);
  std::vector<float> input = loud;
  AudioEnhancer enhancer(2, kSampleRate);
  RunEnhancer(&enhancer, &loud, 2, settings);
  EXPECT_LT(LevelDb(loud, 0) - LevelDb(input, 0), 3);

  // The bass comes out 2.5 ms (120 frames) after the treble: an impulse's
  // low band peaks later than with the effect off.
  const int frames = 4800;
  std::vector<float> impulse(frames * 2, 0.f);
  impulse[2 * 1000] = impulse[2 * 1000 + 1] = 0.5f;
  std::vector<float> processed = impulse;
  AudioEnhancer sonic(2, kSampleRate);
  RunEnhancer(&sonic, &processed, 2, settings);
  // Centre of gravity of the energy after the impulse moves later.
  auto centre = [&](const std::vector<float>& s) {
    double weighted = 0, total = 0;
    for (int i = 1000; i < frames; ++i) {
      weighted += (i - 1000) * s[2 * i] * s[2 * i];
      total += s[2 * i] * s[2 * i];
    }
    return weighted / total;
  };
  EXPECT_GT(centre(processed), centre(impulse) + 1);
  for (float sample : processed) {
    ASSERT_TRUE(std::isfinite(sample));
  }
}

TEST(AudioEnhancerTest, UpscalerDelaysAndKeepsLowFrequencies) {
  AudioEnhancerSettings settings = On();
  settings.upscaler = 2;
  std::vector<float> input = MakeStereoSine(1000, 0.3, kSampleRate);
  std::vector<float> output = input;
  AudioEnhancer enhancer(2, kSampleRate);
  RunEnhancer(&enhancer, &output, 2, settings);
  // A pure 1 kHz tone is below the processed range: only the 1024-frame
  // delay.
  float error = 0;
  for (int i = kSampleRate / 2; i < kSampleRate; ++i) {
    error = std::max(error, std::fabs(output[2 * i] - input[2 * (i - 1024)]));
  }
  EXPECT_LT(error, 1e-3f);
  // The delay is reported, so that the player can play the sound earlier.
  EXPECT_EQ(enhancer.latency_frames(), 1024);
  // Switched off with the rest of the chain: back to bit-exact.
  AudioEnhancerSettings off = settings;
  off.enabled = false;
  std::vector<float> after = MakeStereoSine(440, 0.3, 2 * kSampleRate);
  std::vector<float> expected = after;
  RunEnhancer(&enhancer, &after, 2, off);
  EXPECT_TRUE(std::equal(expected.begin() + 2 * kSampleRate, expected.end(),
                         after.begin() + 2 * kSampleRate));
  EXPECT_EQ(enhancer.latency_frames(), 0);
}

TEST(AudioEnhancerTest, WidthBoostsTheSideSignal) {
  const int frames = kSampleRate / 2;
  std::vector<float> samples(frames * 2);
  for (int i = 0; i < frames; ++i) {
    samples[2 * i] = 0.1f;
    samples[2 * i + 1] = -0.1f;
  }
  AudioEnhancerSettings settings = On();
  settings.width_db = 6;
  AudioEnhancer enhancer(2, kSampleRate);
  RunEnhancer(&enhancer, &samples, 2, settings);
  EXPECT_NEAR(samples[2 * (frames - 1)], 0.1f * std::pow(10.f, 6.f / 20.f),
              1e-3);
}

TEST(AudioEnhancerTest, CrossfeedFeedsTheOtherEar) {
  const int frames = kSampleRate;
  std::vector<float> samples(frames * 2, 0.f);
  for (int i = 0; i < frames; ++i) {
    samples[2 * i] =
        static_cast<float>(0.3 * std::sin(2 * kPi * 200 * i / kSampleRate));
  }
  AudioEnhancerSettings settings = On();
  settings.crossfeed = AudioEnhancerSettings::kCrossfeedChuMoy;
  AudioEnhancer enhancer(2, kSampleRate);
  RunEnhancer(&enhancer, &samples, 2, settings);
  // A low tone hard left reaches the right ear about 6 dB down.
  EXPECT_NEAR(LevelDb(samples, 1) - LevelDb(samples, 0), -6, 1.5);
}

TEST(AudioEnhancerTest, CompressorReducesLoudPassages) {
  AudioEnhancerSettings settings = On();
  settings.comp_threshold_db = -20;
  settings.comp_ratio = 4;
  auto output_db = [&](double amplitude) {
    std::vector<float> samples = MakeStereoSine(1000, amplitude, kSampleRate);
    AudioEnhancer enhancer(2, kSampleRate);
    RunEnhancer(&enhancer, &samples, 2, settings);
    return LevelDb(samples, 0);
  };
  // 20 dB more input above the threshold gives 5 dB more output at 4:1.
  const double soft = output_db(0.1);  // Peak -20 dBFS.
  const double loud = output_db(0.5);  // Peak -6 dBFS.
  EXPECT_NEAR(loud - soft, 14 / 4.0, 1.0);
}

TEST(AudioEnhancerTest, NormalizationRaisesQuietAudioUpToTheMaxGain) {
  AudioEnhancerSettings settings = On();
  settings.agc_target_db = -20;
  settings.agc_max_gain_db = 12;
  // -43 dBFS RMS: 23 dB below the target, so the gain stops at +12 dB.
  std::vector<float> samples = MakeStereoSine(500, 0.01, kSampleRate * 30);
  std::vector<float> input = samples;
  AudioEnhancer enhancer(2, kSampleRate);
  RunEnhancer(&enhancer, &samples, 2, settings);
  EXPECT_NEAR(enhancer.agc_gain_db(), 12, 0.5);
  EXPECT_NEAR(LevelDb(samples, 0) - LevelDb(input, 0), 12, 0.5);
}

TEST(AudioEnhancerTest, LimiterKeepsPeaksBelowFullScale) {
  std::vector<float> samples = MakeStereoSine(50, 0.95, kSampleRate);
  AudioEnhancerSettings settings = On();
  settings.bass_db = 18;
  settings.clarity_db = 12;
  settings.treble_db = 0;
  settings.width_db = 12;
  for (float& gain : settings.eq_db) {
    gain = 12;
  }
  settings.output_db = 12;
  AudioEnhancer enhancer(2, kSampleRate);
  RunEnhancer(&enhancer, &samples, 2, settings);
  for (float sample : samples) {
    ASSERT_TRUE(std::isfinite(sample));
    ASSERT_LE(std::fabs(sample), 0.9f);
  }
}

TEST(AudioEnhancerTest, ReportsWhatTheLimiterDid) {
  AudioEnhancerSettings settings = On();
  settings.preamp_db = -1;
  AudioEnhancer enhancer(2, kSampleRate);
  int limited_frames = -1;
  float min_gain = 0;

  // Quiet: the limiter never acts.
  std::vector<float> quiet = MakeStereoSine(1000, 0.5, kSampleRate);
  RunEnhancer(&enhancer, &quiet, 2, settings);
  enhancer.TakeLimiterStats(&limited_frames, &min_gain);
  EXPECT_EQ(limited_frames, 0);
  EXPECT_FLOAT_EQ(min_gain, 1.f);

  // A full scale sine after a -1 dB preamp, plus 6 dB of output gain: about
  // 6 dB above the -1 dBFS ceiling, all the time.
  settings.output_db = 6;
  std::vector<float> loud = MakeStereoSine(1000, 1.0, kSampleRate);
  RunEnhancer(&enhancer, &loud, 2, settings);
  enhancer.TakeLimiterStats(&limited_frames, &min_gain);
  EXPECT_GT(limited_frames, kSampleRate * 9 / 10);
  EXPECT_NEAR(20 * std::log10(min_gain), -6.0, 0.3);

  // Each call reports the time since the previous one.
  enhancer.TakeLimiterStats(&limited_frames, &min_gain);
  EXPECT_EQ(limited_frames, 0);
  EXPECT_FLOAT_EQ(min_gain, 1.f);
}

TEST(AudioEnhancerTest, ReturnsToBitExactAfterBeingSwitchedOff) {
  AudioEnhancer enhancer(2, kSampleRate);
  AudioEnhancerSettings on = On();
  on.preamp_db = -3;
  on.bass_db = 12;
  on.width_db = 6;
  on.comp_ratio = 4;
  on.comp_threshold_db = -20;
  std::vector<float> loud = MakeStereoSine(60, 0.9, kSampleRate);
  RunEnhancer(&enhancer, &loud, 2, on);

  AudioEnhancerSettings off = on;
  off.enabled = false;
  std::vector<float> input = MakeStereoSine(440, 0.5, 2 * kSampleRate);
  std::vector<float> output = input;
  RunEnhancer(&enhancer, &output, 2, off);
  EXPECT_TRUE(std::equal(input.begin() + 2 * kSampleRate, input.end(),
                         output.begin() + 2 * kSampleRate));
}

TEST(AudioEnhancerTest, FromValuesFollowsTheDocumentedOrder) {
  std::vector<double> values(AudioEnhancerSettings::kValueCount);
  for (size_t i = 0; i < values.size(); ++i) {
    values[i] = 0;
  }
  values[0] = 1;       // enabled
  values[1] = -3;      // preamp
  values[2 + 9] = 4;   // eq 16 kHz
  values[12] = 1;      // bass mode
  values[13] = 6;      // bass dB
  values[14] = 60;     // bass Hz
  values[15] = 2;      // clarity dB
  values[16] = 2500;   // clarity Hz
  values[17] = -21;    // treble dB
  values[18] = 10000;  // treble Hz
  values[19] = -18;    // comp threshold
  values[20] = 3;      // comp ratio
  values[21] = -16;    // agc target
  values[22] = 9;      // agc max
  values[23] = 2;      // width
  values[24] = 3;      // crossfeed
  values[25] = 1.5;    // output
  values[26] = 2;      // upscaler
  values[27] = 1;      // sonic
  values[28] = 3;      // exciter
  AudioEnhancerSettings s =
      AudioEnhancerSettings::FromValues(values.data(), values.size());
  EXPECT_TRUE(s.enabled);
  EXPECT_EQ(s.preamp_db, -3);
  EXPECT_EQ(s.eq_db[9], 4);
  EXPECT_EQ(s.bass_mode, AudioEnhancerSettings::kBassDynamic);
  EXPECT_EQ(s.bass_db, 6);
  EXPECT_EQ(s.bass_hz, 60);
  EXPECT_EQ(s.clarity_db, 2);
  EXPECT_EQ(s.clarity_hz, 2500);
  EXPECT_EQ(s.treble_db, -21);
  EXPECT_EQ(s.treble_hz, 10000);
  EXPECT_EQ(s.comp_threshold_db, -18);
  EXPECT_EQ(s.comp_ratio, 3);
  EXPECT_EQ(s.agc_target_db, -16);
  EXPECT_EQ(s.agc_max_gain_db, 9);
  EXPECT_EQ(s.width_db, 2);
  EXPECT_EQ(s.crossfeed, AudioEnhancerSettings::kCrossfeedBs2b);
  EXPECT_EQ(s.output_db, 1.5);
  EXPECT_EQ(s.upscaler, 2);
  EXPECT_EQ(s.sonic, 1);
  EXPECT_EQ(s.exciter, 3);
  // Pages that predate these three settings leave them off.
  AudioEnhancerSettings old = AudioEnhancerSettings::FromValues(values.data(), 26);
  EXPECT_EQ(old.upscaler, 0);
  EXPECT_EQ(old.sonic, 0);
  EXPECT_EQ(old.exciter, 0);
}

TEST(AudioEnhancerTest, SettingsAreClamped) {
  AudioEnhancerSettings settings = On();
  settings.bass_db = 40;
  settings.bass_hz = 5;
  settings.clarity_db = -4;
  settings.treble_db = -45;
  settings.eq_db[0] = 30;
  settings.width_db = std::nanf("");
  settings.crossfeed = 9;
  settings.upscaler = 7;
  settings.sonic = -1;
  settings.exciter = 4;
  SetAudioEnhancerSettings(settings);
  AudioEnhancerSettings stored = GetAudioEnhancerSettings();
  EXPECT_TRUE(stored.enabled);
  EXPECT_EQ(stored.bass_db, 18);
  EXPECT_EQ(stored.bass_hz, 30);
  EXPECT_EQ(stored.clarity_db, 0);
  EXPECT_FALSE(stored.IsTrebleOn());
  EXPECT_EQ(stored.eq_db[0], 12);
  EXPECT_EQ(stored.width_db, 0);
  EXPECT_EQ(stored.crossfeed, 3);
  EXPECT_EQ(stored.upscaler, 3);
  EXPECT_EQ(stored.sonic, 0);
  EXPECT_EQ(stored.exciter, 3);
  SetAudioEnhancerSettings(AudioEnhancerSettings());
}

TEST(AudioEnhancerTest, UnsupportedFormatsAreLeftAlone) {
  AudioEnhancer enhancer(2, 22050);
  EXPECT_FALSE(enhancer.is_supported());
  std::vector<float> input = MakeStereoSine(440, 0.5, 480);
  std::vector<float> output = input;
  AudioEnhancerSettings settings = On();
  settings.bass_db = 9;
  enhancer.Process(output.data(), 480, settings);
  EXPECT_EQ(input, output);
}

TEST(AudioEnhancerTest, MultichannelAudioStaysFinite) {
  AudioEnhancerSettings settings = On();
  settings.bass_mode = AudioEnhancerSettings::kBassPsychoacoustic;
  settings.bass_db = 12;
  settings.treble_db = -10;
  settings.comp_ratio = 4;
  settings.comp_threshold_db = -20;
  settings.agc_target_db = -16;
  for (int channels : {1, 6}) {
    std::vector<float> samples(static_cast<size_t>(kSampleRate) * channels);
    for (size_t i = 0; i < samples.size(); ++i) {
      samples[i] = static_cast<float>(0.3 * std::sin(0.01 * i));
    }
    AudioEnhancer enhancer(channels, kSampleRate);
    RunEnhancer(&enhancer, &samples, channels, settings);
    for (float sample : samples) {
      ASSERT_TRUE(std::isfinite(sample)) << channels << " channels";
    }
  }
}

}  // namespace
}  // namespace starboard
