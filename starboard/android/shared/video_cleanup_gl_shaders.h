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
// The decoder's frames arrive as an external (OES) texture in RGB; one pass
// ("fused") turns each tap into BT.709 Y'CbCr, smooths, debands and writes
// the 8-bit result straight into the video surface.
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

// The whole filter in one pass, from the decoder's texture straight to the
// screen (no intermediate texture, a fraction of the memory traffic of the
// passes above): one window of taps serves the luma smoothing, the
// luma-guided chroma smoothing and, for its center, the deband, which
// compares the smoothed center with raw pixels further away.
inline constexpr char kTizenTubeCleanupFusedShader[] = R"GLSL(
const int kMaxRadius = 2;
const int kMaxIterations = 4;
uniform mat4 u_transform;
// One pixel of the frame, in v_uv units.
uniform vec2 u_texel;
// Luma: sigma_space, sigma_range, radius. Chroma: sigma_space,
// sigma_range, sigma_guide, radius. A range of 0 leaves the plane alone.
uniform vec3 u_luma;
uniform vec4 u_chroma;
// Luma threshold, chroma threshold (code units), radius (pixels),
// iterations (0 = off).
uniform vec4 u_deband;
in vec2 v_uv;
out vec4 o_color;

vec3 ttc_tap(vec2 offset) {
  vec2 uv = (u_transform * vec4(v_uv + offset * u_texel, 0.0, 1.0)).xy;
  return ttc_to_ycc(clamp(texture(u_source, uv).rgb, 0.0, 1.0)) * kToCode;
}

uint ttc_hash(uint x) {
  x ^= x >> 16;
  x *= 0x7feb352du;
  x ^= x >> 15;
  x *= 0x846ca68bu;
  x ^= x >> 16;
  return x;
}

float ttc_random(uvec2 p, uint salt) {
  uint h = ttc_hash(p.x * 0x9e3779b1u ^ ttc_hash(p.y + salt * 0x85ebca77u));
  return float(h >> 8) * (1.0 / 16777216.0);
}

float ttc_dither(vec2 p) {
  return fract(52.9829189 * fract(0.06711056 * p.x + 0.00583715 * p.y));
}

float ttc_chroma_diff(vec3 a, vec3 b) {
  return max(abs(a.y - b.y), abs(a.z - b.z));
}

void main() {
  vec3 center = ttc_tap(vec2(0.0));
  int luma_r = u_luma.y > 0.0 ? clamp(int(u_luma.z), 0, kMaxRadius) : 0;
  int chroma_r =
      u_chroma.y > 0.0 ? clamp(int(u_chroma.w), 0, kMaxRadius) : 0;
  int r = max(luma_r, chroma_r);
  float luma_space = -0.5 / (u_luma.x * u_luma.x);
  float luma_range = u_luma.y > 0.0 ? -0.5 / (u_luma.y * u_luma.y) : 0.0;
  float chroma_space = -0.5 / (u_chroma.x * u_chroma.x);
  float chroma_range =
      u_chroma.y > 0.0 ? -0.5 / (u_chroma.y * u_chroma.y) : 0.0;
  float guide = u_chroma.z > 0.0 ? -0.5 / (u_chroma.z * u_chroma.z) : 0.0;
  float y_sum = center.x;
  float y_weights = 1.0;
  vec2 uv_sum = center.yz;
  float uv_weights = 1.0;
  // Constant loop bounds: some TV GPU drivers mishandle loops bounded by a
  // uniform. Taps outside the window are skipped.
  for (int dy = -kMaxRadius; dy <= kMaxRadius; dy++) {
    for (int dx = -kMaxRadius; dx <= kMaxRadius; dx++) {
      if ((dx == 0 && dy == 0) || abs(dx) > r || abs(dy) > r) continue;
      vec3 v = ttc_tap(vec2(float(dx), float(dy)));
      float distance2 = float(dx * dx + dy * dy);
      float l = v.x - center.x;
      if (abs(dx) <= luma_r && abs(dy) <= luma_r) {
        float w = exp(distance2 * luma_space + l * l * luma_range);
        y_sum += v.x * w;
        y_weights += w;
      }
      if (abs(dx) <= chroma_r && abs(dy) <= chroma_r) {
        float d = ttc_chroma_diff(v, center);
        float w = exp(distance2 * chroma_space + d * d * chroma_range +
                      l * l * guide);
        uv_sum += v.yz * w;
        uv_weights += w;
      }
    }
  }
  vec3 value = vec3(y_sum / y_weights, uv_sum / uv_weights);

  uvec2 seed = uvec2(ivec2(gl_FragCoord.xy));
  int iterations = clamp(int(u_deband.w), 0, kMaxIterations);
  for (int i = 1; i <= kMaxIterations; i++) {
    if (i > iterations) break;
    float radius = u_deband.z * float(i) / float(iterations);
    uint salt = uint(2 * i);
    float angle = ttc_random(seed, salt) * 6.2831853;
    float reach =
        max(1.0, radius * (0.5 + 0.5 * ttc_random(seed, salt + 1u)));
    vec2 o = round(vec2(cos(angle), sin(angle)) * reach);
    vec3 a = ttc_tap(o);
    vec3 b = ttc_tap(-o);
    vec3 e = ttc_tap(vec2(-o.y, o.x));
    vec3 f = ttc_tap(vec2(o.y, -o.x));
    vec3 average = (a + b + e + f) * 0.25;
    float worst_y = max(max(abs(a.x - value.x), abs(b.x - value.x)),
                        max(abs(e.x - value.x), abs(f.x - value.x)));
    float worst_uv =
        max(max(ttc_chroma_diff(a, value), ttc_chroma_diff(b, value)),
            max(ttc_chroma_diff(e, value), ttc_chroma_diff(f, value)));
    float t_y = clamp(2.0 - 2.0 * worst_y / max(u_deband.x, 1e-3), 0.0, 1.0);
    float t_uv =
        clamp(2.0 - 2.0 * worst_uv / max(u_deband.y, 1e-3), 0.0, 1.0);
    value += (average - value) * vec3(t_y, t_uv, t_uv);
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
