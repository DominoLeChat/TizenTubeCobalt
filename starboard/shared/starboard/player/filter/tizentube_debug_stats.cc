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

#include <dirent.h>
#include <fcntl.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <utility>
#include <vector>

namespace starboard {

std::atomic<bool> TizenTubeDebugStats::enabled_{false};

namespace {

struct State {
  std::mutex mutex;

  std::string audio_path;
  std::string audio_format;
  std::string audio_codec;
  std::string audio_decoder;
  std::string audio_effect_detail;
  std::string video_decoder;
  bool video_ndk = false;
  std::string video_codec;
  std::string video_output_mode;
  bool video_tunnel = false;
  std::string video_upscale;
  std::string video_cleanup;
  std::string audio_codec_detail;
  std::string audio_output;
  int64_t audio_latency_us = 0;

  // Compressed audio given to the decoder: since the last ToJson(), and
  // since the overlay was shown (or the playback started).
  int64_t encoded_bytes = 0;
  int64_t encoded_us = 0;
  int64_t encoded_total_bytes = 0;
  int64_t encoded_total_us = 0;
  int64_t encoded_last_ts = -1;

  // Audio processing since the last ToJson().
  float peak_in = 0;
  float peak_out = 0;
  int64_t processing_ns = 0;
  double audio_seconds = 0;
  double limited_seconds = 0;
  float limiter_min_gain = 1;
  int64_t buffers = 0;
  // Picture vs sound offset of the frames shown since the last ToJson().
  int64_t av_frames = 0;
  int64_t av_sum_us = 0;
  int64_t av_worst_us = 0;
  int64_t av_late_frames = 0;
  // Frames handed to a display that keeps them on the audio clock (tvOS).
  int64_t lead_frames = 0;
  int64_t lead_min_us = 0;
  int64_t lead_late_frames = 0;

  // Since the start of the process. Atomic: reported from the audio sink's
  // real-time callback, which must never wait for |mutex|.
  std::atomic<int64_t> underflows{0};
};

State& GetState() {
  static State* state = new State();
  return *state;
}

// Bandwidth of the decoded audio, before and after the effects. Their own
// lock: the FFT runs on the audio thread and must not hold |State::mutex|.
struct BandwidthState {
  std::mutex mutex;
  TizenTubeBandwidthMeter meters[2];
};

BandwidthState& GetBandwidthState() {
  static BandwidthState* state = new BandwidthState();
  return *state;
}

void ResetEncodedAudio(State* state) {
  state->encoded_bytes = state->encoded_us = 0;
  state->encoded_total_bytes = state->encoded_total_us = 0;
  state->encoded_last_ts = -1;
}

// CPU use since the last ToJson(), with its own lock so that the media
// threads never wait for the /proc reads.
struct CpuState {
  std::mutex mutex;
  int64_t last_wall_ns = 0;
  int64_t last_process_ticks = -1;
  std::map<int, int64_t> last_thread_ticks;
};

CpuState& GetCpuState() {
  static CpuState* state = new CpuState();
  return *state;
}

int64_t NowNs() {
  timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return static_cast<int64_t>(now.tv_sec) * 1000000000 + now.tv_nsec;
}

// Reads a small /proc or /sys file with plain system calls (no base:: file
// helpers, which would assert on the threads where blocking I/O is not
// allowed; these pseudo files are served from memory).
bool ReadSmallFile(const char* path, std::string* out) {
  int fd = open(path, O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    return false;
  }
  char buffer[4096];
  out->clear();
  while (out->size() < 64 * 1024) {
    ssize_t count = read(fd, buffer, sizeof(buffer));
    if (count < 0 && errno == EINTR) {
      continue;
    }
    if (count <= 0) {
      break;
    }
    out->append(buffer, static_cast<size_t>(count));
  }
  close(fd);
  return !out->empty();
}

// utime + stime of a /proc/.../stat line, and the thread or process name.
bool ParseStat(const std::string& stat, int64_t* ticks, std::string* name) {
  size_t open_paren = stat.find('(');
  size_t close_paren = stat.rfind(')');
  if (open_paren == std::string::npos || close_paren == std::string::npos ||
      close_paren < open_paren) {
    return false;
  }
  if (name) {
    *name = stat.substr(open_paren + 1, close_paren - open_paren - 1);
  }
  // Fields after the name, starting with field 3 (state). utime and stime are
  // fields 14 and 15.
  const char* cursor = stat.c_str() + close_paren + 1;
  int64_t utime = 0;
  int64_t stime = 0;
  for (int field = 3; field <= 15; ++field) {
    while (*cursor == ' ') {
      ++cursor;
    }
    if (!*cursor) {
      return false;
    }
    char* end = nullptr;
    long long value = strtoll(cursor, &end, 10);
    if (field == 14) {
      utime = value;
    } else if (field == 15) {
      stime = value;
    }
    while (*cursor && *cursor != ' ') {
      ++cursor;
    }
  }
  *ticks = utime + stime;
  return true;
}

// Value of a "Key:   1234 kB" line of /proc/meminfo or /proc/self/status, in
// kB, or -1.
int64_t FindKb(const std::string& text, const char* key) {
  size_t position = text.find(key);
  if (position == std::string::npos) {
    return -1;
  }
  return strtoll(text.c_str() + position + strlen(key), nullptr, 10);
}

void AppendNumber(std::string* out, double value, int decimals) {
  if (!std::isfinite(value)) {
    out->append("null");
    return;
  }
  char buffer[32];
  snprintf(buffer, sizeof(buffer), "%.*f", decimals, value);
  out->append(buffer);
}

void AppendString(std::string* out, const std::string& value) {
  out->push_back('"');
  out->append(TizenTubeDebugStats::EscapeJson(value));
  out->push_back('"');
}

void AppendKey(std::string* out, const char* key, bool* first) {
  if (!*first) {
    out->push_back(',');
  }
  *first = false;
  out->push_back('"');
  out->append(key);
  out->append("\":");
}

bool IsSoftwareDecoder(const std::string& name) {
  static const char* const kSoftwarePrefixes[] = {"c2.android.", "OMX.google.",
                                                  "c2.google."};
  for (const char* prefix : kSoftwarePrefixes) {
    if (name.compare(0, strlen(prefix), prefix) == 0) {
      return true;
    }
  }
  return name.find("ffmpeg") != std::string::npos ||
         name.find("dav1d") != std::string::npos ||
         name.find("libgav1") != std::string::npos;
}

// CPU part of the JSON.
void AppendCpu(std::string* out) {
  CpuState& state = GetCpuState();
  std::lock_guard lock(state.mutex);
  const long ticks_per_second = sysconf(_SC_CLK_TCK);
  const long cores = std::max(1L, sysconf(_SC_NPROCESSORS_ONLN));
  const int64_t now = NowNs();
  const double elapsed =
      state.last_wall_ns > 0 ? (now - state.last_wall_ns) / 1e9 : 0;

  bool first = true;
  out->append("{");
  AppendKey(out, "cores", &first);
  AppendNumber(out, cores, 0);

  std::string text;
  int64_t process_ticks = -1;
  if (ReadSmallFile("/proc/self/stat", &text) &&
      ParseStat(text, &process_ticks, nullptr)) {
    if (state.last_process_ticks >= 0 && elapsed > 0.05 &&
        ticks_per_second > 0) {
      double busy = (process_ticks - state.last_process_ticks) /
                    static_cast<double>(ticks_per_second);
      // Share of all the cores, and in "top" style (100 = one full core).
      AppendKey(out, "process", &first);
      AppendNumber(out, 100.0 * busy / elapsed / cores, 1);
      AppendKey(out, "processOfOneCore", &first);
      AppendNumber(out, 100.0 * busy / elapsed, 1);
    }
    state.last_process_ticks = process_ticks;
  }

  // The busiest threads (decoders, compositor, JavaScript...).
  std::map<int, int64_t> thread_ticks;
  std::vector<std::pair<double, std::string>> busiest;
  if (DIR* tasks = opendir("/proc/self/task")) {
    while (dirent* entry = readdir(tasks)) {
      int tid = atoi(entry->d_name);
      if (tid <= 0 || thread_ticks.size() >= 512) {
        continue;
      }
      char path[64];
      snprintf(path, sizeof(path), "/proc/self/task/%d/stat", tid);
      int64_t ticks = 0;
      std::string name;
      if (!ReadSmallFile(path, &text) || !ParseStat(text, &ticks, &name)) {
        continue;
      }
      thread_ticks[tid] = ticks;
      auto previous = state.last_thread_ticks.find(tid);
      if (previous != state.last_thread_ticks.end() && elapsed > 0.05 &&
          ticks_per_second > 0) {
        double percent = 100.0 * (ticks - previous->second) /
                         static_cast<double>(ticks_per_second) / elapsed;
        if (percent >= 0.5) {
          busiest.emplace_back(percent, name);
        }
      }
    }
    closedir(tasks);
  }
  state.last_thread_ticks = std::move(thread_ticks);
  std::sort(busiest.begin(), busiest.end(),
            [](const auto& a, const auto& b) { return a.first > b.first; });
  if (busiest.size() > 4) {
    busiest.resize(4);
  }
  AppendKey(out, "threadCount", &first);
  AppendNumber(out, state.last_thread_ticks.size(), 0);
  AppendKey(out, "threads", &first);
  out->append("[");
  for (size_t i = 0; i < busiest.size(); ++i) {
    if (i) {
      out->push_back(',');
    }
    out->append("{\"name\":");
    AppendString(out, busiest[i].second);
    out->append(",\"pct\":");
    AppendNumber(out, busiest[i].first, 1);
    out->append("}");
  }
  out->append("]");

  // Current frequency of each core, in MHz (0 when the core is off).
  AppendKey(out, "freqMhz", &first);
  out->append("[");
  for (long cpu = 0; cpu < std::min(cores, 16L); ++cpu) {
    char path[96];
    snprintf(path, sizeof(path),
             "/sys/devices/system/cpu/cpu%ld/cpufreq/scaling_cur_freq", cpu);
    if (cpu) {
      out->push_back(',');
    }
    AppendNumber(
        out, ReadSmallFile(path, &text) ? atoll(text.c_str()) / 1000 : 0, 0);
  }
  out->append("]");

  // Hottest thermal zone, to spot throttling.
  double hottest = -1;
  std::string hottest_zone;
  for (int zone = 0; zone < 16; ++zone) {
    char path[64];
    snprintf(path, sizeof(path), "/sys/class/thermal/thermal_zone%d/temp",
             zone);
    if (!ReadSmallFile(path, &text)) {
      continue;
    }
    double temperature = atof(text.c_str());
    if (temperature > 1000) {
      temperature /= 1000;  // Millidegrees.
    }
    if (temperature <= 0 || temperature > 150 || temperature <= hottest) {
      continue;
    }
    hottest = temperature;
    snprintf(path, sizeof(path), "/sys/class/thermal/thermal_zone%d/type",
             zone);
    hottest_zone = ReadSmallFile(path, &text) ? text : std::string();
    while (!hottest_zone.empty() &&
           (hottest_zone.back() == '\n' || hottest_zone.back() == ' ')) {
      hottest_zone.pop_back();
    }
  }
  if (hottest > 0) {
    AppendKey(out, "tempC", &first);
    AppendNumber(out, hottest, 1);
    AppendKey(out, "tempZone", &first);
    AppendString(out, hottest_zone);
  }
  out->append("}");

  state.last_wall_ns = now;
}

void AppendMemory(std::string* out) {
  bool first = true;
  out->append("{");
  std::string text;
  if (ReadSmallFile("/proc/self/status", &text)) {
    int64_t rss = FindKb(text, "VmRSS:");
    if (rss >= 0) {
      AppendKey(out, "rssMb", &first);
      AppendNumber(out, rss / 1024.0, 0);
    }
  }
  if (ReadSmallFile("/proc/meminfo", &text)) {
    int64_t total = FindKb(text, "MemTotal:");
    int64_t available = FindKb(text, "MemAvailable:");
    if (total > 0) {
      AppendKey(out, "totalMb", &first);
      AppendNumber(out, total / 1024.0, 0);
    }
    if (available >= 0) {
      AppendKey(out, "availableMb", &first);
      AppendNumber(out, available / 1024.0, 0);
    }
  }
  out->append("}");
}

}  // namespace

// static
void TizenTubeDebugStats::SetEnabled(bool enabled) {
  if (enabled && !IsEnabled()) {
    // Start the measurements from scratch.
    State& state = GetState();
    std::lock_guard lock(state.mutex);
    state.peak_in = state.peak_out = 0;
    state.processing_ns = 0;
    state.audio_seconds = 0;
    state.limited_seconds = 0;
    state.limiter_min_gain = 1;
    state.buffers = 0;
    ResetEncodedAudio(&state);
  }
  enabled_.store(enabled, std::memory_order_relaxed);
}

// static
void TizenTubeDebugStats::ReportAudioPath(const std::string& path,
                                          const std::string& format,
                                          const std::string& codec) {
  State& state = GetState();
  std::lock_guard lock(state.mutex);
  state.audio_path = path;
  state.audio_format = format;
  state.audio_codec = codec;
  // A new playback: its own bitrate. (Its decoder reports the codec detail,
  // maybe before this.)
  ResetEncodedAudio(&state);
}

// static
void TizenTubeDebugStats::ReportEncodedAudio(int bytes, int64_t timestamp_us) {
  if (bytes <= 0) {
    return;
  }
  State& state = GetState();
  std::lock_guard lock(state.mutex);
  const int64_t previous_ts = state.encoded_last_ts;
  const int64_t elapsed_us = timestamp_us - previous_ts;
  state.encoded_last_ts = timestamp_us;
  // A packet's bytes are counted over the time since the previous packet.
  // After a seek or a gap (> 1 s, or backwards), counting starts again.
  if (previous_ts < 0 || elapsed_us <= 0 || elapsed_us > 1'000'000) {
    return;
  }
  state.encoded_bytes += bytes;
  state.encoded_us += elapsed_us;
  state.encoded_total_bytes += bytes;
  state.encoded_total_us += elapsed_us;
}

// static
void TizenTubeDebugStats::ReportAudioCodecDetail(const std::string& detail) {
  State& state = GetState();
  std::lock_guard lock(state.mutex);
  state.audio_codec_detail = detail;
}

// static
void TizenTubeDebugStats::ReportAudioLatencyCompensation(int64_t latency_us) {
  State& state = GetState();
  std::lock_guard lock(state.mutex);
  state.audio_latency_us = latency_us;
}

// static
void TizenTubeDebugStats::ReportAudioOutput(const std::string& output) {
  State& state = GetState();
  std::lock_guard lock(state.mutex);
  state.audio_output = output;
}

// static
void TizenTubeDebugStats::AnalyzeAudio(bool after_effects,
                                       const float* pcm,
                                       int frames,
                                       int channels,
                                       int sample_rate) {
  if (!pcm || frames <= 0 || channels <= 0 || sample_rate <= 0) {
    return;
  }
  BandwidthState& state = GetBandwidthState();
  std::lock_guard lock(state.mutex);
  state.meters[after_effects ? 1 : 0].Add(pcm, frames, channels, sample_rate);
}

// static
std::string TizenTubeDebugStats::DescribeAacConfig(
    const std::vector<uint8_t>& config) {
  // ISO 14496-3 AudioSpecificConfig, read bit by bit.
  size_t position = 0;
  const size_t total = config.size() * 8;
  auto read = [&](int bits) -> int {
    int value = 0;
    for (int i = 0; i < bits; ++i, ++position) {
      if (position >= total) {
        return -1;
      }
      value = (value << 1) | ((config[position / 8] >> (7 - position % 8)) & 1);
    }
    return value;
  };
  auto read_object_type = [&]() -> int {
    int type = read(5);
    if (type == 31) {
      int extension = read(6);
      type = extension < 0 ? -1 : 32 + extension;
    }
    return type;
  };
  auto skip_frequency = [&]() -> bool {
    int index = read(4);
    return index >= 0 && (index != 15 || read(24) >= 0);
  };
  int type = read_object_type();
  if (type < 0 || !skip_frequency() || read(4) < 0) {
    return std::string();
  }
  bool sbr = false;
  bool ps = false;
  if (type == 5 || type == 29) {
    // Explicit, hierarchical signaling: the extension sample rate, then the
    // core's object type.
    sbr = true;
    ps = type == 29;
    if (!skip_frequency()) {
      return "HE-AAC";
    }
    type = read_object_type();
  } else if (type == 2) {
    // GASpecificConfig (frameLengthFlag, dependsOnCoreCoder, extensionFlag),
    // then maybe the backward compatible SBR / PS signaling.
    int frame_length = read(1);
    int depends_on_core = read(1);
    if (frame_length >= 0 && depends_on_core == 1) {
      read(14);
    }
    read(1);
    if (total - std::min(position, total) >= 16 && read(11) == 0x2b7 &&
        read_object_type() == 5) {
      sbr = read(1) == 1;
      if (sbr && skip_frequency() && total - std::min(position, total) >= 12 &&
          read(11) == 0x548) {
        ps = read(1) == 1;
      }
    }
  }
  if (sbr) {
    return ps ? "HE-AAC v2 (SBR+PS)" : "HE-AAC (SBR)";
  }
  switch (type) {
    case 1:
      return "AAC Main";
    case 2:
      return "AAC-LC";
    case 4:
      return "AAC-LTP";
    case 42:
      return "xHE-AAC (USAC)";
    default:
      return "AAC (type " + std::to_string(type) + ")";
  }
}

// static
std::string TizenTubeDebugStats::DescribeOpusToc(uint8_t toc) {
  // RFC 6716 3.1: configurations 0-11 SILK, 12-15 hybrid, 16-31 CELT.
  static const char* const kBandwidths[] = {"4 kHz", "6 kHz", "8 kHz",
                                            "12 kHz", "20 kHz"};
  static const char* const kFrameMs[] = {"2.5", "5", "10", "20", "40", "60"};
  const int config = toc >> 3;
  const char* mode;
  int bandwidth;
  int frame;  // Index in kFrameMs.
  if (config < 12) {
    mode = "SILK (voice)";
    bandwidth = config / 4;
    frame = 2 + config % 4;
  } else if (config < 16) {
    mode = "hybrid";
    bandwidth = 3 + (config - 12) / 2;
    frame = 2 + config % 2;
  } else {
    mode = "CELT";
    const int band = (config - 16) / 4;
    bandwidth = band == 0 ? 0 : band + 1;
    frame = config % 4;
  }
  std::string text = mode;
  text += ", band ";
  text += kBandwidths[bandwidth];
  text += ", ";
  text += kFrameMs[frame];
  text += " ms frames";
  text += (toc & 0x4) ? ", stereo" : ", mono";
  return text;
}

// static
void TizenTubeDebugStats::ReportAudioDecoder(const std::string& decoder_name) {
  State& state = GetState();
  std::lock_guard lock(state.mutex);
  state.audio_decoder = decoder_name;
}

// static
void TizenTubeDebugStats::ReportVideoDecoder(const std::string& decoder_name,
                                             bool ndk) {
  State& state = GetState();
  std::lock_guard lock(state.mutex);
  state.video_decoder = decoder_name;
  state.video_ndk = ndk;
}

// static
void TizenTubeDebugStats::ReportVideoPipeline(const std::string& codec,
                                              const std::string& output_mode,
                                              bool tunnel_mode) {
  State& state = GetState();
  std::lock_guard lock(state.mutex);
  state.video_codec = codec;
  state.video_output_mode = output_mode;
  state.video_tunnel = tunnel_mode;
}

// static
void TizenTubeDebugStats::ReportVideoUpscale(const std::string& status) {
  State& state = GetState();
  std::lock_guard lock(state.mutex);
  state.video_upscale = status;
}

// static
void TizenTubeDebugStats::ReportVideoCleanup(const std::string& status) {
  State& state = GetState();
  std::lock_guard lock(state.mutex);
  state.video_cleanup = status;
}

// static
void TizenTubeDebugStats::ReportAudioProcessing(float peak_in,
                                                float peak_out,
                                                int64_t processing_ns,
                                                int frames,
                                                int sample_rate,
                                                int limited_frames,
                                                float limiter_min_gain) {
  if (sample_rate <= 0 || frames <= 0) {
    return;
  }
  State& state = GetState();
  std::lock_guard lock(state.mutex);
  state.peak_in = std::max(state.peak_in, peak_in);
  state.peak_out = std::max(state.peak_out, peak_out);
  state.processing_ns += processing_ns;
  state.audio_seconds += static_cast<double>(frames) / sample_rate;
  state.limited_seconds += static_cast<double>(limited_frames) / sample_rate;
  state.limiter_min_gain = std::min(state.limiter_min_gain, limiter_min_gain);
  ++state.buffers;
}

// static
void TizenTubeDebugStats::ReportVideoFrameRelease(int64_t ideal_release_ns,
                                                  int64_t actual_release_ns) {
  const int64_t offset_us = (actual_release_ns - ideal_release_ns) / 1000;
  State& state = GetState();
  std::lock_guard lock(state.mutex);
  ++state.av_frames;
  state.av_sum_us += offset_us;
  if (std::llabs(offset_us) > std::llabs(state.av_worst_us)) {
    state.av_worst_us = offset_us;
  }
  // Over half a 60 Hz frame late.
  if (offset_us > 8000) {
    ++state.av_late_frames;
  }
}

// static
void TizenTubeDebugStats::ReportVideoFrameLead(int64_t lead_us) {
  State& state = GetState();
  std::lock_guard lock(state.mutex);
  if (state.lead_frames == 0 || lead_us < state.lead_min_us) {
    state.lead_min_us = lead_us;
  }
  ++state.lead_frames;
  if (lead_us < 0) {
    ++state.lead_late_frames;
  }
}

// static
void TizenTubeDebugStats::ReportAudioUnderflow() {
  GetState().underflows.fetch_add(1, std::memory_order_relaxed);
}

// static
float TizenTubeDebugStats::Peak(const float* samples, int count) {
  float peak = 0;
  for (int i = 0; i < count; ++i) {
    peak = std::max(peak, std::fabs(samples[i]));
  }
  return peak;
}

// static
int64_t TizenTubeDebugStats::MonotonicNowNs() {
  return NowNs();
}

// static
void TizenTubeDebugStats::SetAudioEffectDetail(const std::string& detail) {
  State& state = GetState();
  std::lock_guard lock(state.mutex);
  state.audio_effect_detail = detail;
}

// static
double TizenTubeDebugStats::ToDbfs(double level) {
  if (!(level > 1e-6)) {
    return -120;
  }
  return 20 * std::log10(level);
}

// static
std::string TizenTubeDebugStats::EscapeJson(const std::string& value) {
  std::string out;
  out.reserve(value.size());
  for (unsigned char c : value) {
    switch (c) {
      case '"':
        out.append("\\\"");
        break;
      case '\\':
        out.append("\\\\");
        break;
      case '\n':
        out.append("\\n");
        break;
      case '\r':
        out.append("\\r");
        break;
      case '\t':
        out.append("\\t");
        break;
      default:
        if (c < 0x20) {
          char buffer[8];
          snprintf(buffer, sizeof(buffer), "\\u%04x", c);
          out.append(buffer);
        } else {
          out.push_back(static_cast<char>(c));
        }
    }
  }
  return out;
}

// static
std::string TizenTubeDebugStats::ToJson(const std::string& effects_settings) {
  std::string out;
  out.reserve(2048);
  bool first = true;
  out.append("{");
  AppendKey(&out, "abi", &first);
  AppendString(&out, sizeof(void*) == 8 ? "64 bits" : "32 bits");

  // Media state, under the lock (no I/O there).
  {
    State& state = GetState();
    std::lock_guard lock(state.mutex);

    // Audio.
    AppendKey(&out, "audio", &first);
    {
      bool audio_first = true;
      out.append("{");
      AppendKey(&out, "path", &audio_first);
      AppendString(&out, state.audio_path);
      AppendKey(&out, "format", &audio_first);
      AppendString(&out, state.audio_format);
      AppendKey(&out, "codec", &audio_first);
      AppendString(&out, state.audio_codec);
      AppendKey(&out, "decoder", &audio_first);
      AppendString(&out, state.audio_decoder);
      AppendKey(&out, "effects", &audio_first);
      AppendString(&out, effects_settings);
      AppendKey(&out, "effectDetail", &audio_first);
      AppendString(&out, state.audio_effect_detail);
      AppendKey(&out, "codecDetail", &audio_first);
      AppendString(&out, state.audio_codec_detail);
      AppendKey(&out, "output", &audio_first);
      AppendString(&out, state.audio_output);
      AppendKey(&out, "latencyMs", &audio_first);
      AppendNumber(&out, state.audio_latency_us / 1000.0, 1);
      // Real bitrate of the compressed audio, in kb/s: over the last second
      // and since the overlay was shown.
      if (state.encoded_us > 0) {
        AppendKey(&out, "encodedKbps", &audio_first);
        AppendNumber(&out, 8e3 * state.encoded_bytes / state.encoded_us, 1);
      }
      if (state.encoded_total_us > 0) {
        AppendKey(&out, "encodedAvgKbps", &audio_first);
        AppendNumber(
            &out, 8e3 * state.encoded_total_bytes / state.encoded_total_us, 1);
        AppendKey(&out, "encodedSeconds", &audio_first);
        AppendNumber(&out, state.encoded_total_us / 1e6, 0);
      }
      AppendKey(&out, "underflows", &audio_first);
      AppendNumber(&out, state.underflows.load(std::memory_order_relaxed), 0);
      AppendKey(&out, "buffers", &audio_first);
      AppendNumber(&out, state.buffers, 0);
      if (state.buffers > 0) {
        AppendKey(&out, "peakInDb", &audio_first);
        AppendNumber(&out, ToDbfs(state.peak_in), 1);
        AppendKey(&out, "peakOutDb", &audio_first);
        AppendNumber(&out, ToDbfs(state.peak_out), 1);
        // Processing time as a share of the audio duration (of one core).
        AppendKey(&out, "dspLoad", &audio_first);
        AppendNumber(&out,
                     state.audio_seconds > 0 ? 100.0 * state.processing_ns /
                                                   1e9 / state.audio_seconds
                                             : 0,
                     2);
        AppendKey(&out, "dspUsPerBuffer", &audio_first);
        AppendNumber(&out, state.processing_ns / 1e3 / state.buffers, 0);
        // Peak limiter: deepest gain reduction (dB, <= 0) and share of the
        // audio it turned down (%).
        AppendKey(&out, "limiterDb", &audio_first);
        AppendNumber(&out, std::min(0.0, ToDbfs(state.limiter_min_gain)), 1);
        AppendKey(&out, "limiterPct", &audio_first);
        AppendNumber(&out,
                     state.audio_seconds > 0
                         ? 100.0 * state.limited_seconds / state.audio_seconds
                         : 0,
                     1);
      }
      out.append("}");
    }
    state.peak_in = state.peak_out = 0;
    state.processing_ns = 0;
    state.audio_seconds = 0;
    state.limited_seconds = 0;
    state.limiter_min_gain = 1;
    state.buffers = 0;
    state.encoded_bytes = state.encoded_us = 0;

    // Video.
    AppendKey(&out, "video", &first);
    {
      bool video_first = true;
      out.append("{");
      AppendKey(&out, "decoder", &video_first);
      AppendString(&out, state.video_decoder);
      if (!state.video_decoder.empty()) {
        AppendKey(&out, "hardware", &video_first);
        out.append(IsSoftwareDecoder(state.video_decoder) ? "false" : "true");
        AppendKey(&out, "ndk", &video_first);
        out.append(state.video_ndk ? "true" : "false");
      }
      AppendKey(&out, "codec", &video_first);
      AppendString(&out, state.video_codec);
      AppendKey(&out, "outputMode", &video_first);
      AppendString(&out, state.video_output_mode);
      AppendKey(&out, "tunnel", &video_first);
      out.append(state.video_tunnel ? "true" : "false");
      if (!state.video_upscale.empty()) {
        AppendKey(&out, "upscale", &video_first);
        AppendString(&out, state.video_upscale);
      }
      if (!state.video_cleanup.empty()) {
        AppendKey(&out, "cleanup", &video_first);
        AppendString(&out, state.video_cleanup);
      }
      AppendKey(&out, "syncFrames", &video_first);
      AppendNumber(&out, static_cast<double>(state.av_frames), 0);
      if (state.av_frames > 0) {
        AppendKey(&out, "avOffsetMs", &video_first);
        AppendNumber(
            &out, static_cast<double>(state.av_sum_us) / state.av_frames / 1000,
            1);
        AppendKey(&out, "avWorstMs", &video_first);
        AppendNumber(&out, static_cast<double>(state.av_worst_us) / 1000, 1);
        AppendKey(&out, "avLateFrames", &video_first);
        AppendNumber(&out, static_cast<double>(state.av_late_frames), 0);
      }
      state.av_frames = state.av_sum_us = state.av_worst_us = 0;
      state.av_late_frames = 0;
      if (state.lead_frames > 0) {
        AppendKey(&out, "leadFrames", &video_first);
        AppendNumber(&out, static_cast<double>(state.lead_frames), 0);
        AppendKey(&out, "leadMinMs", &video_first);
        AppendNumber(&out, static_cast<double>(state.lead_min_us) / 1000, 1);
        AppendKey(&out, "leadLateFrames", &video_first);
        AppendNumber(&out, static_cast<double>(state.lead_late_frames), 0);
      }
      state.lead_frames = state.lead_min_us = state.lead_late_frames = 0;
      out.append("}");
    }
  }

  // Bandwidth of the decoded audio, before and after the effects.
  {
    BandwidthState& state = GetBandwidthState();
    double bandwidth_in;
    double bandwidth_out;
    {
      std::lock_guard lock(state.mutex);
      bandwidth_in = state.meters[0].TakeBandwidthHz();
      bandwidth_out = state.meters[1].TakeBandwidthHz();
    }
    AppendKey(&out, "bandwidth", &first);
    out.append("{\"inHz\":");
    AppendNumber(&out, bandwidth_in, 0);
    out.append(",\"outHz\":");
    AppendNumber(&out, bandwidth_out, 0);
    out.append("}");
  }

  // CPU and memory, from /proc and /sys.
  AppendKey(&out, "cpu", &first);
  AppendCpu(&out);
  AppendKey(&out, "memory", &first);
  AppendMemory(&out);
  out.append("}");
  return out;
}

TizenTubeBandwidthMeter::TizenTubeBandwidthMeter()
    : mono_(kFftSize), power_(kFftSize / 2) {}

void TizenTubeBandwidthMeter::Add(const float* pcm,
                                  int frames,
                                  int channels,
                                  int sample_rate) {
  if (sample_rate != sample_rate_) {
    sample_rate_ = sample_rate;
    fill_ = skip_ = spectra_ = 0;
    std::fill(power_.begin(), power_.end(), 0.0);
  }
  for (int i = 0; i < frames; ++i) {
    if (skip_ > 0) {
      --skip_;
      continue;
    }
    float sum = 0;
    for (int c = 0; c < channels; ++c) {
      sum += pcm[i * channels + c];
    }
    mono_[fill_++] = sum / channels;
    if (fill_ == kFftSize) {
      Analyze();
      fill_ = 0;
      // About 3 spectra a second: enough, and nearly free.
      skip_ = sample_rate / 4;
    }
  }
}

void TizenTubeBandwidthMeter::Analyze() {
  // Hann window, then an in-place radix-2 FFT.
  static const std::vector<double>* window = [] {
    auto* values = new std::vector<double>(kFftSize);
    for (int i = 0; i < kFftSize; ++i) {
      (*values)[i] = 0.5 - 0.5 * std::cos(2 * M_PI * i / (kFftSize - 1));
    }
    return values;
  }();
  std::vector<std::complex<double>> x(kFftSize);
  for (int i = 0; i < kFftSize; ++i) {
    x[i] = mono_[i] * (*window)[i];
  }
  for (int i = 1, j = 0; i < kFftSize; ++i) {
    int bit = kFftSize >> 1;
    for (; j & bit; bit >>= 1) {
      j ^= bit;
    }
    j ^= bit;
    if (i < j) {
      std::swap(x[i], x[j]);
    }
  }
  for (int length = 2; length <= kFftSize; length <<= 1) {
    const std::complex<double> step(std::cos(-2 * M_PI / length),
                                    std::sin(-2 * M_PI / length));
    for (int i = 0; i < kFftSize; i += length) {
      std::complex<double> w(1, 0);
      for (int k = 0; k < length / 2; ++k) {
        const std::complex<double> u = x[i + k];
        const std::complex<double> v = x[i + k + length / 2] * w;
        x[i + k] = u + v;
        x[i + k + length / 2] = u - v;
        w *= step;
      }
    }
  }
  for (int k = 0; k < kFftSize / 2; ++k) {
    power_[k] += std::norm(x[k]);
  }
  ++spectra_;
}

double TizenTubeBandwidthMeter::TakeBandwidthHz() {
  if (spectra_ == 0 || sample_rate_ <= 0) {
    return -1;
  }
  // Bands of 16 bins (~190 Hz at 48 kHz), in dB.
  constexpr int kBinsPerBand = 16;
  constexpr int kBands = kFftSize / 2 / kBinsPerBand;
  // Within 70 dB of the loudest band: measured on music, Opus (48 to 160 kb/s)
  // gives ~20.3 kHz, AAC 128 kb/s ~17.4 kHz, hi-res masters 21-24 kHz.
  constexpr double kRangeDb = 70;
  // Quieter than this (dB, relative to a full scale sine's band) is silence.
  constexpr double kSilenceDb = 40;
  const double band_hz =
      static_cast<double>(sample_rate_) / kFftSize * kBinsPerBand;
  double levels[kBands];
  double loudest = -400;
  for (int b = 0; b < kBands; ++b) {
    double sum = 0;
    for (int k = 0; k < kBinsPerBand; ++k) {
      sum += power_[b * kBinsPerBand + k];
    }
    levels[b] = 10 * std::log10(sum / spectra_ + 1e-30);
    const double center = (b + 0.5) * band_hz;
    if (center > 100 && center < 20000) {
      loudest = std::max(loudest, levels[b]);
    }
  }
  spectra_ = 0;
  std::fill(power_.begin(), power_.end(), 0.0);
  // A full scale sine gives |X|^2 ~ (N/4)^2 in its bin, so ~66 dB here.
  if (loudest < 20 * std::log10(kFftSize / 4.0) - kSilenceDb - 30) {
    return -1;
  }
  // The highest pair of neighbouring bands above the threshold (one band
  // alone may be a stray artifact).
  for (int b = kBands - 1; b >= 1; --b) {
    if (levels[b] > loudest - kRangeDb && levels[b - 1] > loudest - kRangeDb) {
      return (b + 1) * band_hz;
    }
  }
  return -1;
}

}  // namespace starboard
