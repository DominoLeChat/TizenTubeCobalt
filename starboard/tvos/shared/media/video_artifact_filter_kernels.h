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

#ifndef STARBOARD_TVOS_SHARED_MEDIA_VIDEO_ARTIFACT_FILTER_KERNELS_H_
#define STARBOARD_TVOS_SHARED_MEDIA_VIDEO_ARTIFACT_FILTER_KERNELS_H_

namespace starboard {

// The Metal kernels of "Picture cleanup" (video_artifact_filter.mm),
// compiled at run time, so that the build needs no Metal toolchain step.
//
// One pass per plane (luma Y, then chroma CbCr at half resolution), from
// the decoded frame straight to the output frame, with no work texture:
//  1. smoothing: an edge-preserving filter. The 3x3 neighbourhood is read
//     as 4 bilinear samples (each the mean of a 2x2 block that includes the
//     pixel), so the hardware averages 4 pixels for the price of one read;
//     each block counts only when it is within a few code values of the
//     pixel. That flattens what low-bitrate VP9 adds around edges and on
//     block borders (mosquito noise, ringing, small steps) while real
//     edges, which differ by more, are kept. For chroma, the luma guides it
//     too: colors stop bleeding over the luma's edges.
//  2. deband: compares the result with 2 pixels on either side at a random
//     distance (up to a large radius), in 1 to 3 directions; where they
//     differ by less than a threshold, the area is meant to be a smooth
//     gradient that the codec turned into flat bands or blocks, and the
//     pixel moves to their average. Finally the result is rounded to the
//     output with a fixed dither, to 10 bits when possible, so that new
//     bands don't appear.
//
// Weights are (1 - d^2 / 4 sigma^2)^2, close to a Gaussian, without exp().
// Values are handled in 10-bit code units (0..1023) whatever the input
// depth. Pixels the filter leaves alone come out unchanged.
//
// The body has no #include: video_artifact_filter.mm adds the Metal
// preamble, and the CPU test (testing/video_artifact_filter_test.cc, next to
// this file) compiles the same text as C++ with small stand-ins for the
// Metal types.
inline constexpr char kVideoArtifactFilterKernels[] = R"MSL(
struct TTCArtifactParams {
  // Input unorm value -> 10-bit code units.
  float to_code;
  // 10-bit code units per output code (1 for 10-bit output, 4 for 8-bit).
  float out_step;
  // Output code -> output unorm value.
  float out_unit;
  // Largest output code.
  float out_max;
  // Weight of the outer smoothing ring next to the inner one.
  float outer_weight;
  // Smoothing: range sigma (code units).
  float sigma_range;
  // Deband: threshold (code units) and largest distance (pixels).
  float deband_threshold;
  float deband_radius;
  // Chroma only: luma difference sigma of the guided smoothing.
  float sigma_guide;
  // Deband directions tried (2 reads each), 0 = deband off.
  int deband_iterations;
  // Smoothing rings: 0 = off, 1 = 3x3, 2 = out to 5x5.
  int radius;
  // Weight of the pixel itself in the smoothing (the blocks weigh 1).
  float center_weight;
};

constexpr sampler ttc_linear(coord::normalized, address::clamp_to_edge,
                             filter::linear);

static inline uint ttc_hash(uint x) {
  x ^= x >> 16;
  x *= 0x7feb352du;
  x ^= x >> 15;
  x *= 0x846ca68bu;
  x ^= x >> 16;
  return x;
}

// Uniform in [0, 1), stable for a pixel (no flicker from frame to frame).
static inline float ttc_random(uint2 gid, uint salt) {
  uint h = ttc_hash(gid.x * 0x9e3779b1u ^ ttc_hash(gid.y + salt * 0x85ebca77u));
  return float(h >> 8) * (1.0f / 16777216.0f);
}

// Interleaved gradient noise: a fine, even dither pattern in [0, 1).
static inline float ttc_dither(uint2 gid) {
  return fract(52.9829189f * fract(0.06711056f * float(gid.x) +
                                   0.00583715f * float(gid.y)));
}

static inline float ttc_diff(float a, float b) { return abs(a - b); }
static inline float ttc_diff(float2 a, float2 b) {
  return max(abs(a.x - b.x), abs(a.y - b.y));
}

// 1 at d = 0, 0 from d = 2 sigma on (k = 1 / (4 sigma^2)).
static inline float ttc_weight(float d, float k) {
  const float t = clamp(1.0f - d * d * k, 0.0f, 1.0f);
  return t * t;
}

// The exact pixel.
static inline float ttc_get(texture2d<float, access::sample> t, uint2 p,
                            float scale, float) {
  return t.read(p).x * scale;
}
static inline float2 ttc_get(texture2d<float, access::sample> t, uint2 p,
                             float scale, float2) {
  float4 v = t.read(p);
  return float2(v.x * scale, v.y * scale);
}

// Bilinear sample at |uv| (normalized coordinates).
static inline float ttc_sample(texture2d<float, access::sample> t, float2 uv,
                               float scale, float) {
  return t.sample(ttc_linear, uv).x * scale;
}
static inline float2 ttc_sample(texture2d<float, access::sample> t,
                                float2 uv, float scale, float2) {
  float4 v = t.sample(ttc_linear, uv);
  return float2(v.x * scale, v.y * scale);
}

static inline void ttc_put(texture2d<float, access::write> t, uint2 p,
                           float v) {
  t.write(float4(v, 0.0f, 0.0f, 1.0f), p);
}
static inline void ttc_put(texture2d<float, access::write> t, uint2 p,
                           float2 v) {
  t.write(float4(v.x, v.y, 0.0f, 1.0f), p);
}

// |v| is first snapped to 1/256 of a code: float rounding (e.g. 699.99994
// for a pixel at 700) must not move a pixel that was on a code.
static inline float ttc_quantize(float v, float n, float top) {
  return clamp(floor(round(v * 256.0f) * (1.0f / 256.0f) + n), 0.0f, top);
}
static inline float2 ttc_quantize(float2 v, float n, float top) {
  return float2(ttc_quantize(v.x, n, top), ttc_quantize(v.y, fract(n + 0.5f), top));
}

// Offset (pixels) of smoothing read |i|: 0-3 the inner ring (2x2 blocks
// around the pixel, 3x3 in all), 4-7 the outer ring (pairs of pixels 1 and
// 2 away, out to 5x5).
static inline float2 ttc_ring_offset(int i) {
  if (i < 4) {
    return float2((i & 1) != 0 ? 0.5f : -0.5f, (i & 2) != 0 ? 0.5f : -0.5f);
  }
  if (i < 6) return float2(i == 4 ? -1.5f : 1.5f, 0.0f);
  return float2(0.0f, i == 6 ? -1.5f : 1.5f);
}

// The whole filter for one pixel of a plane. |guide| is the luma plane for
// chroma (sigma_guide > 0), unused for luma.
template <typename T>
static inline void ttc_clean(texture2d<float, access::sample> source,
                             texture2d<float, access::sample> guide,
                             texture2d<float, access::write> output,
                             constant TTCArtifactParams& p, uint2 gid) {
  const uint w = source.get_width();
  const uint h = source.get_height();
  if (gid.x >= w || gid.y >= h) return;
  const float2 texel = float2(1.0f / float(w), 1.0f / float(h));
  const float2 pos = float2(float(gid.x) + 0.5f, float(gid.y) + 0.5f);
  const T c = ttc_get(source, gid, p.to_code, T(0.0f));
  T value = c;

  // 1. Smoothing.
  const int rings = p.sigma_range > 0.0f ? min(p.radius, 2) : 0;
  if (rings > 0) {
    const float k = 0.25f / (p.sigma_range * p.sigma_range);
    const bool guided = p.sigma_guide > 0.0f;
    const float kg = guided ? 0.25f / (p.sigma_guide * p.sigma_guide) : 0.0f;
    // The luma at the chroma pixel: the mean of its 2x2 luma pixels.
    const float lc = guided ? ttc_sample(guide, pos * texel, p.to_code, 0.0f)
                            : 0.0f;
    T sum = c * p.center_weight;
    float weights = p.center_weight;
    for (int i = 0; i < 8; i++) {
      if (i >= 4 * rings) break;
      const float2 uv = (pos + ttc_ring_offset(i)) * texel;
      const T v = ttc_sample(source, uv, p.to_code, T(0.0f));
      float weight = (i < 4 ? 1.0f : p.outer_weight) *
                     ttc_weight(ttc_diff(v, c), k);
      if (guided) {
        weight *= ttc_weight(ttc_sample(guide, uv, p.to_code, 0.0f) - lc, kg);
      }
      sum += v * weight;
      weights += weight;
    }
    value = weights > 0.0f ? sum / weights : c;
  }

  // 2. Deband.
  const int iterations = min(p.deband_iterations, 3);
  for (int i = 1; i <= 3; i++) {
    if (i > iterations) break;
    const float radius = p.deband_radius * float(i) / float(iterations);
    const float angle = ttc_random(gid, uint(2 * i)) * 6.2831853f;
    const float reach =
        max(1.0f, radius * (0.5f + 0.5f * ttc_random(gid, uint(2 * i + 1))));
    // Whole pixels: a read that straddles an edge would blend a little of
    // the other side in, under the threshold.
    const float2 o = float2(round(cos(angle) * reach), round(sin(angle) * reach));
    const T a = ttc_sample(source, (pos + o) * texel, p.to_code, T(0.0f));
    const T b = ttc_sample(source, (pos - o) * texel, p.to_code, T(0.0f));
    const float worst = max(ttc_diff(a, value), ttc_diff(b, value));
    // Soft: full effect well under the threshold, none above it.
    const float t = clamp(2.0f - 2.0f * worst / p.deband_threshold, 0.0f,
                          1.0f);
    // The two reads are raw pixels (noisy where the smoothing is not):
    // the result keeps half of the smoothed value.
    value += ((a + b) * 0.25f - value * 0.5f) * t;
  }

  // Rounding to the output depth with a fixed dither. A pixel already on an
  // output code (one the filter left alone) stays exactly as it was.
  const float n = ttc_dither(gid);
  value = value * (1.0f / p.out_step);
  ttc_put(output, gid, ttc_quantize(value, n, p.out_max) * p.out_unit);
}

kernel void ttc_clean_luma(
    texture2d<float, access::sample> source [[texture(0)]],
    texture2d<float, access::write> output [[texture(1)]],
    constant TTCArtifactParams& p [[buffer(0)]],
    uint2 gid [[thread_position_in_grid]]) {
  ttc_clean<float>(source, source, output, p, gid);
}

kernel void ttc_clean_chroma(
    texture2d<float, access::sample> source [[texture(0)]],
    texture2d<float, access::write> output [[texture(1)]],
    texture2d<float, access::sample> luma [[texture(2)]],
    constant TTCArtifactParams& p [[buffer(0)]],
    uint2 gid [[thread_position_in_grid]]) {
  ttc_clean<float2>(source, luma, output, p, gid);
}
)MSL";

}  // namespace starboard

#endif  // STARBOARD_TVOS_SHARED_MEDIA_VIDEO_ARTIFACT_FILTER_KERNELS_H_
