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

#ifndef STARBOARD_TVOS_SHARED_MEDIA_TESTING_METAL_KERNEL_SHIM_H_
#define STARBOARD_TVOS_SHARED_MEDIA_TESTING_METAL_KERNEL_SHIM_H_

// Just enough of the Metal Shading Language, in C++, to run the kernels of
// video_artifact_filter_kernels.h on the CPU in tests: vector types,
// textures, the math functions they use. Not a general emulation.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace metal_shim {

typedef uint32_t uint;

struct float4 {
  float x, y, z, w;
  float4(float a, float b, float c, float d) : x(a), y(b), z(c), w(d) {}
};

struct float2 {
  float x, y;
  float2() : x(0), y(0) {}
  explicit float2(float v) : x(v), y(v) {}
  float2(float a, float b) : x(a), y(b) {}
  float2 operator+(const float2& o) const { return float2(x + o.x, y + o.y); }
  float2 operator-(const float2& o) const { return float2(x - o.x, y - o.y); }
  float2 operator*(float s) const { return float2(x * s, y * s); }
  float2 operator/(float s) const { return float2(x / s, y / s); }
  float2 operator*(const float2& o) const { return float2(x * o.x, y * o.y); }
  float2& operator+=(const float2& o) {
    x += o.x;
    y += o.y;
    return *this;
  }
};

struct uint2;
struct int2 {
  int x, y;
  int2(int a, int b) : x(a), y(b) {}
  explicit int2(const uint2& u);
  int2 operator+(const int2& o) const { return int2(x + o.x, y + o.y); }
  int2 operator-(const int2& o) const { return int2(x - o.x, y - o.y); }
};

struct uint2 {
  uint x, y;
  uint2(uint a, uint b) : x(a), y(b) {}
  explicit uint2(const int2& i) : x(uint(i.x)), y(uint(i.y)) {}
};

inline int2::int2(const uint2& u) : x(int(u.x)), y(int(u.y)) {}

enum class access { read, write, sample };

// Samplers: only the one the kernels use (normalized coordinates, clamp to
// edge, bilinear).
enum class coord { normalized };
enum class address { clamp_to_edge };
enum class filter { linear };
struct sampler {
  constexpr sampler(coord, address, filter) {}
};

// A plane: |channels| floats per pixel, as a Metal texture would return
// them (unorm values in [0, 1], or raw floats for float textures).
struct Plane {
  int width = 0;
  int height = 0;
  int channels = 1;
  // A 16-bit float texture (R16Float, RG16Float): written values are
  // rounded to half precision.
  bool half_float = false;
  std::vector<float> data;
  Plane() = default;
  Plane(int w, int h, int c)
      : width(w), height(h), channels(c), data(size_t(w) * h * c, 0.f) {}
  float* at(int x, int y) { return &data[(size_t(y) * width + x) * channels]; }
};

template <typename T, access A>
struct texture2d {
  Plane* plane;
  texture2d(Plane* p) : plane(p) {}  // NOLINT: implicit, like a binding.
  uint get_width() const { return uint(plane->width); }
  uint get_height() const { return uint(plane->height); }
  float4 read(uint2 p) const {
    const float* v = plane->at(int(p.x), int(p.y));
    return float4(v[0], plane->channels > 1 ? v[1] : 0.f, 0.f, 1.f);
  }
  // Bilinear, clamped to the edge, like the GPU's linear filter.
  float4 sample(const sampler&, float2 uv) const {
    const float fx = uv.x * plane->width - 0.5f;
    const float fy = uv.y * plane->height - 0.5f;
    const int x0 = int(std::floor(fx));
    const int y0 = int(std::floor(fy));
    const float ax = fx - x0;
    const float ay = fy - y0;
    float out[2] = {0.f, 0.f};
    for (int c = 0; c < std::min(plane->channels, 2); c++) {
      auto at = [&](int x, int y) {
        x = std::min(std::max(x, 0), plane->width - 1);
        y = std::min(std::max(y, 0), plane->height - 1);
        return plane->at(x, y)[c];
      };
      const float top = at(x0, y0) * (1 - ax) + at(x0 + 1, y0) * ax;
      const float bottom = at(x0, y0 + 1) * (1 - ax) + at(x0 + 1, y0 + 1) * ax;
      out[c] = top * (1 - ay) + bottom * ay;
    }
    return float4(out[0], out[1], 0.f, 1.f);
  }
  void write(float4 value, uint2 p) const {
    float* v = plane->at(int(p.x), int(p.y));
    // Like a unorm texture: stored values are clamped to [0, 1] and, for
    // the tests' unorm planes, rounded by the caller's checks.
    v[0] = Store(value.x);
    if (plane->channels > 1) v[1] = Store(value.y);
  }
  float Store(float value) const {
    return plane->half_float ? static_cast<float>(static_cast<_Float16>(value))
                             : value;
  }
};

inline float abs(float v) { return std::fabs(v); }
inline float exp(float v) { return std::exp(v); }
inline float cos(float v) { return std::cos(v); }
inline float sin(float v) { return std::sin(v); }
inline float floor(float v) { return std::floor(v); }
inline float round(float v) { return std::round(v); }
inline float fract(float v) { return v - std::floor(v); }
inline float max(float a, float b) { return std::max(a, b); }
inline float min(float a, float b) { return std::min(a, b); }
inline float clamp(float v, float lo, float hi) {
  return std::min(std::max(v, lo), hi);
}
inline int min(int a, int b) { return std::min(a, b); }
inline int clamp(int v, int lo, int hi) {
  return std::min(std::max(v, lo), hi);
}

}  // namespace metal_shim

#endif  // STARBOARD_TVOS_SHARED_MEDIA_TESTING_METAL_KERNEL_SHIM_H_
