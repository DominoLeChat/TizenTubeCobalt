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
// Two passes per plane (luma Y, then chroma CbCr at half resolution):
//  1. "smooth": a small edge-preserving (bilateral) filter. Its range is
//     a few code values, so it flattens what low-bitrate VP9 adds around
//     edges and on block borders (mosquito noise, ringing, small steps)
//     while real edges, which differ by more, are kept. For chroma, the
//     luma guides it too: colors stop bleeding over the luma's edges.
//  2. "deband": compares the pixel with 4 pixels at a random distance (up
//     to a large radius) in a few directions; where they all differ by less
//     than a threshold, the area is meant to be a smooth gradient that the
//     codec turned into flat bands or blocks, and the pixel takes their
//     average. Finally the result is rounded to the output with a fixed
//     dither, to 10 bits when possible, so that new bands don't appear.
//
// Values are handled in 10-bit code units (0..1023) whatever the input
// depth. Pixels the filter leaves alone come out unchanged.
//
// The body has no #include: video_artifact_filter.mm adds the Metal
// preamble, and the CPU test (testing/video_artifact_filter_test.cc, next to this file)
// compiles the same text as C++ with small stand-ins for the Metal types.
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
  // Bilateral filter: spatial and range sigmas (pixels, code units).
  float sigma_space;
  float sigma_range;
  // Deband: threshold (code units) and largest distance (pixels).
  float deband_threshold;
  float deband_radius;
  // Chroma only: luma difference sigma of the guided smoothing.
  float sigma_guide;
  // Deband directions tried, 0 = deband off.
  int deband_iterations;
  // Bilateral window radius (pixels of the plane): 1 = 3x3, 2 = 5x5.
  int radius;
  int padding2;
};

static inline int2 ttc_clamp_coord(int2 p, int w, int h) {
  return int2(clamp(p.x, 0, w - 1), clamp(p.y, 0, h - 1));
}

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

static inline float ttc_get(texture2d<float, access::read> t, int2 p,
                            float scale, float) {
  return t.read(uint2(p)).x * scale;
}
static inline float2 ttc_get(texture2d<float, access::read> t, int2 p,
                             float scale, float2) {
  float4 v = t.read(uint2(p));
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

// Pass 1, luma: edge-preserving smoothing, 5x5. |source| is the decoded
// plane, |smoothed| a 16-bit float texture in code units (whole codes stay
// exact).
static inline void ttc_smooth_y(texture2d<float, access::read> source,
                                texture2d<float, access::write> smoothed,
                                constant TTCArtifactParams& p, uint2 gid) {
  const int w = int(source.get_width());
  const int h = int(source.get_height());
  if (int(gid.x) >= w || int(gid.y) >= h) return;
  const int2 center = int2(gid);
  const float c = ttc_get(source, center, p.to_code, 0.0f);
  if (p.sigma_range <= 0.0f) {
    ttc_put(smoothed, gid, c);
    return;
  }
  const float space = -0.5f / (p.sigma_space * p.sigma_space);
  const float range = -0.5f / (p.sigma_range * p.sigma_range);
  float sum = c;
  float weights = 1.0f;
  const int r = p.radius;
  for (int dy = -r; dy <= r; dy++) {
    for (int dx = -r; dx <= r; dx++) {
      if (dx == 0 && dy == 0) continue;
      const float v =
          ttc_get(source, ttc_clamp_coord(center + int2(dx, dy), w, h),
                  p.to_code, 0.0f);
      const float d = v - c;
      const float weight =
          exp(float(dx * dx + dy * dy) * space + d * d * range);
      sum += v * weight;
      weights += weight;
    }
  }
  ttc_put(smoothed, gid, sum / weights);
}

// Luma (code units) at a chroma position: the mean of its 2x2 luma pixels.
static inline float ttc_luma_at(texture2d<float, access::read> luma, int2 q,
                                float scale) {
  const int w = int(luma.get_width());
  const int h = int(luma.get_height());
  const int2 a = int2(q.x * 2, q.y * 2);
  return 0.25f * (ttc_get(luma, ttc_clamp_coord(a, w, h), scale, 0.0f) +
                  ttc_get(luma, ttc_clamp_coord(a + int2(1, 0), w, h), scale,
                          0.0f) +
                  ttc_get(luma, ttc_clamp_coord(a + int2(0, 1), w, h), scale,
                          0.0f) +
                  ttc_get(luma, ttc_clamp_coord(a + int2(1, 1), w, h), scale,
                          0.0f));
}

// Pass 1, chroma: smoothing guided by the luma. Low bitrates leave color
// blotches and color bleeding around edges (chroma has a quarter of the
// pixels and few bits); neighbors are averaged when their color is close
// AND their brightness is close, so colors follow the luma's edges.
static inline void ttc_smooth_uv(texture2d<float, access::read> source,
                                 texture2d<float, access::read> guide,
                                 texture2d<float, access::write> smoothed,
                                 constant TTCArtifactParams& p, uint2 gid) {
  const int w = int(source.get_width());
  const int h = int(source.get_height());
  if (int(gid.x) >= w || int(gid.y) >= h) return;
  const int2 center = int2(gid);
  const float2 c = ttc_get(source, center, p.to_code, float2(0.0f));
  if (p.sigma_range <= 0.0f) {
    ttc_put(smoothed, gid, c);
    return;
  }
  const float lc = ttc_get(guide, center, 1.0f, 0.0f);
  const float space = -0.5f / (p.sigma_space * p.sigma_space);
  const float range = -0.5f / (p.sigma_range * p.sigma_range);
  const float guide_range =
      p.sigma_guide > 0.0f ? -0.5f / (p.sigma_guide * p.sigma_guide) : 0.0f;
  float2 sum = c;
  float weights = 1.0f;
  const int r = p.radius;
  for (int dy = -r; dy <= r; dy++) {
    for (int dx = -r; dx <= r; dx++) {
      if (dx == 0 && dy == 0) continue;
      const int2 q = ttc_clamp_coord(center + int2(dx, dy), w, h);
      const float2 v = ttc_get(source, q, p.to_code, float2(0.0f));
      const float d = ttc_diff(v, c);
      const float l = ttc_get(guide, q, 1.0f, 0.0f) - lc;
      const float weight = exp(float(dx * dx + dy * dy) * space +
                               d * d * range + l * l * guide_range);
      sum += v * weight;
      weights += weight;
    }
  }
  ttc_put(smoothed, gid, sum / weights);
}

// Pass 2: deband, then rounding to the output with dither.
template <typename T>
static inline void ttc_deband(texture2d<float, access::read> smoothed,
                              texture2d<float, access::write> output,
                              constant TTCArtifactParams& p, uint2 gid) {
  const int w = int(smoothed.get_width());
  const int h = int(smoothed.get_height());
  if (int(gid.x) >= w || int(gid.y) >= h) return;
  const int2 center = int2(gid);
  T value = ttc_get(smoothed, center, 1.0f, T(0.0f));
  for (int i = 1; i <= p.deband_iterations; i++) {
    const float radius =
        p.deband_radius * float(i) / float(p.deband_iterations);
    const float angle = ttc_random(gid, uint(2 * i)) * 6.2831853f;
    const float reach =
        max(1.0f, radius * (0.5f + 0.5f * ttc_random(gid, uint(2 * i + 1))));
    const int ox = int(round(cos(angle) * reach));
    const int oy = int(round(sin(angle) * reach));
    const T a = ttc_get(smoothed, ttc_clamp_coord(center + int2(ox, oy), w, h),
                        1.0f, T(0.0f));
    const T b = ttc_get(smoothed, ttc_clamp_coord(center - int2(ox, oy), w, h),
                        1.0f, T(0.0f));
    const T c = ttc_get(smoothed,
                        ttc_clamp_coord(center + int2(-oy, ox), w, h), 1.0f,
                        T(0.0f));
    const T d = ttc_get(smoothed,
                        ttc_clamp_coord(center + int2(oy, -ox), w, h), 1.0f,
                        T(0.0f));
    const float worst = max(max(ttc_diff(a, value), ttc_diff(b, value)),
                            max(ttc_diff(c, value), ttc_diff(d, value)));
    // Soft: full effect well under the threshold, none above it.
    const float t = clamp(2.0f - 2.0f * worst / p.deband_threshold, 0.0f,
                          1.0f);
    const T average = (a + b + c + d) * 0.25f;
    value += (average - value) * t;
  }
  // Rounding to the output depth with a fixed dither. A pixel already on an
  // output code (one the filter left alone) stays exactly as it was.
  const float n = ttc_dither(gid);
  value = value * (1.0f / p.out_step);
  ttc_put(output, gid, ttc_quantize(value, n, p.out_max) * p.out_unit);
}

kernel void ttc_smooth_luma(
    texture2d<float, access::read> source [[texture(0)]],
    texture2d<float, access::write> smoothed [[texture(1)]],
    constant TTCArtifactParams& p [[buffer(0)]],
    uint2 gid [[thread_position_in_grid]]) {
  ttc_smooth_y(source, smoothed, p, gid);
}

// The luma at chroma resolution (code units), read by ttc_smooth_chroma:
// computed once, instead of 4 luma reads for each of its 25 taps.
kernel void ttc_guide(
    texture2d<float, access::read> luma [[texture(0)]],
    texture2d<float, access::write> guide [[texture(1)]],
    constant TTCArtifactParams& p [[buffer(0)]],
    uint2 gid [[thread_position_in_grid]]) {
  if (gid.x >= guide.get_width() || gid.y >= guide.get_height()) return;
  ttc_put(guide, gid, ttc_luma_at(luma, int2(gid), p.to_code));
}

kernel void ttc_smooth_chroma(
    texture2d<float, access::read> source [[texture(0)]],
    texture2d<float, access::write> smoothed [[texture(1)]],
    texture2d<float, access::read> guide [[texture(2)]],
    constant TTCArtifactParams& p [[buffer(0)]],
    uint2 gid [[thread_position_in_grid]]) {
  ttc_smooth_uv(source, guide, smoothed, p, gid);
}

kernel void ttc_deband_luma(
    texture2d<float, access::read> smoothed [[texture(0)]],
    texture2d<float, access::write> output [[texture(1)]],
    constant TTCArtifactParams& p [[buffer(0)]],
    uint2 gid [[thread_position_in_grid]]) {
  ttc_deband<float>(smoothed, output, p, gid);
}

kernel void ttc_deband_chroma(
    texture2d<float, access::read> smoothed [[texture(0)]],
    texture2d<float, access::write> output [[texture(1)]],
    constant TTCArtifactParams& p [[buffer(0)]],
    uint2 gid [[thread_position_in_grid]]) {
  ttc_deband<float2>(smoothed, output, p, gid);
}
)MSL";

}  // namespace starboard

#endif  // STARBOARD_TVOS_SHARED_MEDIA_VIDEO_ARTIFACT_FILTER_KERNELS_H_
