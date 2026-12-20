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

// TizenTube "Picture cleanup" on Android: OpenGL ES 3.0 shaders. Same
// filters as the Apple TV Metal kernels (video_artifact_filter_kernels.h):
// edge-preserving smoothing of luma, luma-guided smoothing of chroma, then
// deband and dithered rounding to the 8-bit output.
//
// The decoder's frames arrive as an external (OES) texture in RGB; they are
// turned into BT.709 Y'CbCr (pass "convert"), smoothed (pass "smooth") and
// debanded into the video surface (pass "deband"). Chroma, upsampled by the
// sampler, is filtered with taps 2 pixels apart, like the half-resolution
// plane on Apple TV.
//
// The fragment shaders' first line is the source sampler declaration
// (kTizenTubeCleanupOesSampler on the device); the test in
// .github/tizentube/tests/video_cleanup_gl_test.js runs them in WebGL 2 with
// a plain sampler2D.

#ifndef STARBOARD_ANDROID_SHARED_VIDEO_CLEANUP_GL_SHADERS_H_
#define STARBOARD_ANDROID_SHARED_VIDEO_CLEANUP_GL_SHADERS_H_

namespace starboard {

inline constexpr char kTizenTubeCleanupVertexShader[] = R"GLSL(#version 300 es
// One triangle covering the viewport; v_uv is 0..1 on the visible part.
out vec2 v_uv;
void main() {
  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
  v_uv = p;
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)GLSL";

// Placed first in the shaders that read the decoder's texture.
inline constexpr char kTizenTubeCleanupOesHeader[] = R"GLSL(#version 300 es
#extension GL_OES_EGL_image_external_essl3 : require
precision highp float;
uniform samplerExternalOES u_source;
)GLSL";

// Placed first in the other shaders.
inline constexpr char kTizenTubeCleanupHeader[] = R"GLSL(#version 300 es
precision highp float;
precision highp int;
)GLSL";

// Shared by all passes.
inline constexpr char kTizenTubeCleanupCommon[] = R"GLSL(
const vec3 kLumaWeights = vec3(0.2126, 0.7152, 0.0722);
// 8-bit code values times 4, like the 10-bit codes of the Apple TV filter:
// the strength tables are shared.
const float kToCode = 1020.0;

vec3 ttc_to_ycc(vec3 rgb) {
  float y = dot(rgb, kLumaWeights);
  return vec3(y, (rgb.b - y) / 1.8556 + 0.5, (rgb.r - y) / 1.5748 + 0.5);
}

vec3 ttc_to_rgb(vec3 ycc) {
  float r = ycc.x + 1.5748 * (ycc.z - 0.5);
  float b = ycc.x + 1.8556 * (ycc.y - 0.5);
  float g = (ycc.x - 0.2126 * r - 0.0722 * b) / 0.7152;
  return vec3(r, g, b);
}
)GLSL";

// Decoder texture -> Y'CbCr (0..1) in a float texture.
inline constexpr char kTizenTubeCleanupConvertShader[] = R"GLSL(
uniform mat4 u_transform;
in vec2 v_uv;
out vec4 o_color;
void main() {
  vec3 rgb = texture(u_source, (u_transform * vec4(v_uv, 0.0, 1.0)).xy).rgb;
  o_color = vec4(ttc_to_ycc(clamp(rgb, 0.0, 1.0)), 1.0);
}
)GLSL";

// Decoder texture -> screen, untouched (cleanup off or too slow).
inline constexpr char kTizenTubeCleanupCopyShader[] = R"GLSL(
uniform mat4 u_transform;
in vec2 v_uv;
out vec4 o_color;
void main() {
  o_color = vec4(texture(u_source,
                         (u_transform * vec4(v_uv, 0.0, 1.0)).xy).rgb, 1.0);
}
)GLSL";

// Pass 1: edge-preserving smoothing (bilateral, 5x5). Output in code units.
inline constexpr char kTizenTubeCleanupSmoothShader[] = R"GLSL(
uniform sampler2D u_ycc;
// Luma: sigma_space, sigma_range. Chroma: sigma_space, sigma_range,
// sigma_guide (luma difference). A range of 0 leaves the plane alone.
uniform vec2 u_luma;
uniform vec3 u_chroma;
out vec4 o_color;
void main() {
  ivec2 size = textureSize(u_ycc, 0);
  ivec2 c = ivec2(gl_FragCoord.xy);
  vec3 center = texelFetch(u_ycc, c, 0).xyz * kToCode;
  float y = center.x;
  vec2 uv = center.yz;
  if (u_luma.y > 0.0) {
    float space = -0.5 / (u_luma.x * u_luma.x);
    float range = -0.5 / (u_luma.y * u_luma.y);
    float sum = center.x;
    float weights = 1.0;
    for (int dy = -2; dy <= 2; dy++) {
      for (int dx = -2; dx <= 2; dx++) {
        if (dx == 0 && dy == 0) continue;
        ivec2 q = clamp(c + ivec2(dx, dy), ivec2(0), size - 1);
        float v = texelFetch(u_ycc, q, 0).x * kToCode;
        float d = v - center.x;
        float w = exp(float(dx * dx + dy * dy) * space + d * d * range);
        sum += v * w;
        weights += w;
      }
    }
    y = sum / weights;
  }
  if (u_chroma.y > 0.0) {
    float space = -0.5 / (u_chroma.x * u_chroma.x);
    float range = -0.5 / (u_chroma.y * u_chroma.y);
    float guide =
        u_chroma.z > 0.0 ? -0.5 / (u_chroma.z * u_chroma.z) : 0.0;
    vec2 sum = center.yz;
    float weights = 1.0;
    for (int dy = -2; dy <= 2; dy++) {
      for (int dx = -2; dx <= 2; dx++) {
        if (dx == 0 && dy == 0) continue;
        ivec2 q = clamp(c + 2 * ivec2(dx, dy), ivec2(0), size - 1);
        vec3 v = texelFetch(u_ycc, q, 0).xyz * kToCode;
        float d = max(abs(v.y - center.y), abs(v.z - center.z));
        float l = v.x - center.x;
        float w = exp(float(dx * dx + dy * dy) * space + d * d * range +
                      l * l * guide);
        sum += v.yz * w;
        weights += w;
      }
    }
    uv = sum / weights;
  }
  o_color = vec4(y, uv, 1.0);
}
)GLSL";

// Pass 2: deband (luma and chroma), back to RGB, dithered 8-bit rounding.
inline constexpr char kTizenTubeCleanupDebandShader[] = R"GLSL(
uniform sampler2D u_smoothed;
// threshold (code units), radius (pixels), iterations (0 = off).
uniform vec3 u_deband_luma;
uniform vec3 u_deband_chroma;
out vec4 o_color;

uint ttc_hash(uint x) {
  x ^= x >> 16;
  x *= 0x7feb352du;
  x ^= x >> 15;
  x *= 0x846ca68bu;
  x ^= x >> 16;
  return x;
}

// Uniform in [0, 1), stable for a pixel (no flicker from frame to frame).
float ttc_random(uvec2 p, uint salt) {
  uint h = ttc_hash(p.x * 0x9e3779b1u ^ ttc_hash(p.y + salt * 0x85ebca77u));
  return float(h >> 8) * (1.0 / 16777216.0);
}

// Interleaved gradient noise: a fine, even dither pattern in [0, 1).
float ttc_dither(vec2 p) {
  return fract(52.9829189 * fract(0.06711056 * p.x + 0.00583715 * p.y));
}

vec3 ttc_fetch(ivec2 q, ivec2 size) {
  return texelFetch(u_smoothed, clamp(q, ivec2(0), size - 1), 0).xyz;
}

void main() {
  ivec2 size = textureSize(u_smoothed, 0);
  ivec2 c = ivec2(gl_FragCoord.xy);
  uvec2 seed = uvec2(c);
  vec3 value = ttc_fetch(c, size);
  // Luma: channel x. Chroma: channels y and z, with other random draws.
  for (int plane = 0; plane < 2; plane++) {
    vec3 p = plane == 0 ? u_deband_luma : u_deband_chroma;
    int iterations = int(p.z);
    for (int i = 1; i <= iterations; i++) {
      float radius = p.y * float(i) / float(iterations);
      uint salt = uint(2 * i + 16 * plane);
      float angle = ttc_random(seed, salt) * 6.2831853;
      float reach =
          max(1.0, radius * (0.5 + 0.5 * ttc_random(seed, salt + 1u)));
      ivec2 o = ivec2(round(vec2(cos(angle), sin(angle)) * reach));
      vec3 a = ttc_fetch(c + o, size);
      vec3 b = ttc_fetch(c - o, size);
      vec3 e = ttc_fetch(c + ivec2(-o.y, o.x), size);
      vec3 f = ttc_fetch(c + ivec2(o.y, -o.x), size);
      if (plane == 0) {
        float worst = max(max(abs(a.x - value.x), abs(b.x - value.x)),
                          max(abs(e.x - value.x), abs(f.x - value.x)));
        float t = clamp(2.0 - 2.0 * worst / p.x, 0.0, 1.0);
        value.x += ((a.x + b.x + e.x + f.x) * 0.25 - value.x) * t;
      } else {
        vec4 d = vec4(max(abs(a.y - value.y), abs(a.z - value.z)),
                      max(abs(b.y - value.y), abs(b.z - value.z)),
                      max(abs(e.y - value.y), abs(e.z - value.z)),
                      max(abs(f.y - value.y), abs(f.z - value.z)));
        float worst = max(max(d.x, d.y), max(d.z, d.w));
        float t = clamp(2.0 - 2.0 * worst / p.x, 0.0, 1.0);
        value.yz += ((a.yz + b.yz + e.yz + f.yz) * 0.25 - value.yz) * t;
      }
    }
  }
  vec3 rgb = clamp(ttc_to_rgb(value / kToCode), 0.0, 1.0) * 255.0;
  // A value already on a code (float rounding aside) stays on it.
  rgb = round(rgb * 256.0) / 256.0;
  float n = ttc_dither(gl_FragCoord.xy);
  vec3 dither = vec3(n, fract(n + 0.3333333), fract(n + 0.6666667));
  o_color = vec4(clamp(floor(rgb + dither), 0.0, 255.0) / 255.0, 1.0);
}
)GLSL";

}  // namespace starboard

#endif  // STARBOARD_ANDROID_SHARED_VIDEO_CLEANUP_GL_SHADERS_H_
