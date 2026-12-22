// Runs the Android "Picture cleanup" shaders
// (starboard/android/shared/video_cleanup_gl_shaders.h) in WebGL 2, the
// same GLSL ES 3.00, on synthetic frames. The decoder's external texture is
// replaced by a plain RGBA8 texture.
//
// Run: node .github/tizentube/tests/video_cleanup_gl_test.js (needs
// Playwright's Chromium).

const fs = require('fs');
const path = require('path');
const assert = require('assert');
const { chromium } = require('playwright');

const header = fs.readFileSync(path.join(
    __dirname, '../../../starboard/android/shared/video_cleanup_gl_shaders.h'),
    'utf8');

function shader(name) {
  const re = new RegExp('k' + name + '\\[\\] = R"GLSL\\(([\\s\\S]*?)\\)GLSL"');
  const m = header.match(re);
  assert.ok(m, 'shader ' + name);
  return m[1];
}

const sources = {
  vertex: shader('TizenTubeCleanupVertexShader'),
  // WebGL has no external textures: the same declarations with sampler2D.
  sourceHeader: shader('TizenTubeCleanupOesHeader')
                    .replace(/#extension[^\n]*\n/, '')
                    .replace('samplerExternalOES', 'sampler2D'),
  header: shader('TizenTubeCleanupHeader'),
  common: shader('TizenTubeCleanupCommon'),
  copy: shader('TizenTubeCleanupCopyShader'),
  fused: shader('TizenTubeCleanupFusedShader'),
};

// At 1080p, as video_cleanup_gl.cc sets them from MakeVideoArtifactParams():
// luma [outer ring weight, sigma_range, rings], chroma [center weight,
// sigma_range, sigma_guide], deband [luma threshold, chroma threshold,
// radius, iterations].
const LIGHT = {
  luma: [0.5, 6, 1], chroma: [0.25, 12, 8], deband: [6, 6, 12, 1],
};
const MEDIUM = {
  luma: [0.5, 10, 1], chroma: [0.25, 24, 10], deband: [8, 10, 16, 2],
};
const STRONG = {
  luma: [0.5, 14, 2], chroma: [0.25, 40, 12], deband: [12, 14, 20, 3],
};
// Above 1080p, Light: no smoothing, one deband direction.
const LIGHT_4K = {
  luma: [0.5, 6, 0], chroma: [0.25, 12, 8], deband: [6, 6, 24, 1],
};
const OFF = {
  luma: [0.5, 0, 0], chroma: [0.25, 0, 0], deband: [8, 10, 2, 0],
};

// In the page: runs the fused filter (or the copy) on an RGBA8 image.
function runInPage({sources, width, height, pixels, params, copy}) {
  const canvas = document.createElement('canvas');
  canvas.width = width;
  canvas.height = height;
  const gl = canvas.getContext('webgl2');
  function program(fragment) {
    const p = gl.createProgram();
    for (const [type, text] of [[gl.VERTEX_SHADER, sources.vertex],
                                [gl.FRAGMENT_SHADER, fragment]]) {
      const s = gl.createShader(type);
      gl.shaderSource(s, text);
      gl.compileShader(s);
      if (!gl.getShaderParameter(s, gl.COMPILE_STATUS)) {
        throw new Error(gl.getShaderInfoLog(s));
      }
      gl.attachShader(p, s);
    }
    gl.linkProgram(p);
    if (!gl.getProgramParameter(p, gl.LINK_STATUS)) {
      throw new Error(gl.getProgramInfoLog(p));
    }
    return p;
  }
  function texture(internal, format, type, data, filter) {
    const t = gl.createTexture();
    gl.bindTexture(gl.TEXTURE_2D, t);
    gl.texImage2D(gl.TEXTURE_2D, 0, internal, width, height, 0, format, type,
                  data);
    // The decoder's texture is sampled with GL_LINEAR, like on the device.
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, filter || gl.NEAREST);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, filter || gl.NEAREST);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
    return t;
  }
  function target(t) {
    const f = gl.createFramebuffer();
    gl.bindFramebuffer(gl.FRAMEBUFFER, f);
    gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0,
                            gl.TEXTURE_2D, t, 0);
    return f;
  }
  const identity = [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1];
  const source = texture(gl.RGBA8, gl.RGBA, gl.UNSIGNED_BYTE,
                         new Uint8Array(pixels), gl.LINEAR);
  const output = texture(gl.RGBA8, gl.RGBA, gl.UNSIGNED_BYTE, null);
  gl.viewport(0, 0, width, height);
  gl.bindVertexArray(gl.createVertexArray());
  function draw(p, input, uniforms, fbo) {
    gl.useProgram(p);
    gl.bindFramebuffer(gl.FRAMEBUFFER, fbo);
    gl.activeTexture(gl.TEXTURE0);
    gl.bindTexture(gl.TEXTURE_2D, input);
    for (const [name, value] of Object.entries(uniforms)) {
      const loc = gl.getUniformLocation(p, name);
      if (name === 'u_transform') gl.uniformMatrix4fv(loc, false, value);
      else if (value.length === 2) gl.uniform2fv(loc, value);
      else if (value.length === 3) gl.uniform3fv(loc, value);
      else if (value.length === 4) gl.uniform4fv(loc, value);
      else gl.uniform1i(loc, value);
    }
    gl.drawArrays(gl.TRIANGLES, 0, 3);
  }
  if (copy) {
    const p = program(sources.sourceHeader + sources.common + sources.copy);
    draw(p, source, {u_source: 0, u_transform: identity}, target(output));
  } else {
    // One pass, as on the device.
    draw(program(sources.sourceHeader + sources.common + sources.fused),
         source, {u_source: 0, u_transform: identity,
                  u_texel: [1 / width, 1 / height], u_luma: params.luma,
                  u_chroma: params.chroma, u_deband: params.deband},
         target(output));
  }
  const result = new Uint8Array(width * height * 4);
  gl.readPixels(0, 0, width, height, gl.RGBA, gl.UNSIGNED_BYTE, result);
  return Array.from(result);
}

const W = 128;
const H = 96;

function image(f) {
  const pixels = [];
  for (let y = 0; y < H; y++) {
    for (let x = 0; x < W; x++) {
      const [r, g, b] = f(x, y);
      pixels.push(r, g, b, 255);
    }
  }
  return pixels;
}

// Deterministic noise in [-1, 1].
function noise(x, y, salt) {
  let h = (x * 374761393 + y * 668265263 + salt * 2147483647) | 0;
  h = Math.imul(h ^ (h >>> 13), 1274126177);
  return (((h ^ (h >>> 16)) >>> 0) / 4294967295) * 2 - 1;
}

function channel(pixels, c) {
  return pixels.filter((_, i) => i % 4 === c);
}

function stdev(values) {
  const mean = values.reduce((a, b) => a + b, 0) / values.length;
  return Math.sqrt(values.reduce((a, b) => a + (b - mean) ** 2, 0) /
                   values.length);
}

let passed = 0;
async function main() {
  const browser = await chromium.launch(
      {args: ['--use-angle=swiftshader', '--enable-unsafe-swiftshader']});
  const page = await browser.newPage();
  const run = (pixels, params, copy) => page.evaluate(
      runInPage, {sources, width: W, height: H, pixels, params, copy});
  async function test(name, body) {
    await body();
    passed++;
    console.log('ok - ' + name);
  }

  await test('the copy shader leaves the frame untouched', async () => {
    const input = image((x, y) => [x * 2, y * 2, (x * y) & 255]);
    assert.deepStrictEqual(await run(input, OFF, true), input);
  });

  await test('off: the filter passes round to the same frame', async () => {
    const input = image((x, y) => [x * 2, y * 2, (x + y) & 255]);
    const output = await run(input, OFF, false);
    let worst = 0;
    input.forEach((v, i) => { worst = Math.max(worst, Math.abs(v - output[i])); });
    assert.ok(worst <= 1, 'worst difference ' + worst);
  });

  for (const [name, params] of [['light', LIGHT], ['medium', MEDIUM],
                                 ['strong', STRONG],
                                 ['light above 1080p', LIGHT_4K]]) {
    await test(name + ': a flat gray frame stays exactly as it was',
               async () => {
      const input = image(() => [128, 128, 128]);
      assert.deepStrictEqual(await run(input, params, false), input);
    });
    await test(name + ': a real edge stays sharp', async () => {
      const input = image((x) => (x < W / 2 ? [40, 40, 40] : [200, 200, 200]));
      const output = await run(input, params, false);
      for (let y = 0; y < H; y++) {
        for (const x of [W / 2 - 1, W / 2]) {
          const i = (y * W + x) * 4 + 1;
          assert.ok(Math.abs(output[i] - input[i]) <= 2,
                    `(${x}, ${y}) ${input[i]} -> ${output[i]}`);
        }
      }
    });
  }

  await test('compression noise on a flat area is smoothed', async () => {
    const input = image((x, y) => {
      const v = Math.round(120 + 3 * noise(x, y, 1));
      return [v, v, v];
    });
    const before = stdev(channel(input, 1));
    // Medium (3x3 window) takes a good part out; Strong (5x5) more.
    const medium = stdev(channel(await run(input, MEDIUM, false), 1));
    assert.ok(medium < before * 0.7, `medium: stdev ${before} -> ${medium}`);
    const strong = stdev(channel(await run(input, STRONG, false), 1));
    assert.ok(strong < before * 0.5, `strong: stdev ${before} -> ${strong}`);
  });

  await test('color blotches are smoothed, colors stay put', async () => {
    const input = image((x, y) => {
      const n = Math.round(6 * noise(x >> 2, y >> 2, 2));
      return [150 + n, 100, 80 - n];
    });
    const before = stdev(channel(input, 0));
    const medium = stdev(channel(await run(input, MEDIUM, false), 0));
    assert.ok(medium < before * 0.8, `medium: red stdev ${before} -> ${medium}`);
    const output = await run(input, STRONG, false);
    const after = stdev(channel(output, 0));
    assert.ok(after < before * 0.7, `strong: red stdev ${before} -> ${after}`);
    const mean = (v) => v.reduce((a, b) => a + b, 0) / v.length;
    assert.ok(Math.abs(mean(channel(output, 0)) - mean(channel(input, 0))) < 1);
  });

  await test('stair-stepped gradients are debanded', async () => {
    // One code step every 16 pixels: visible bands.
    const ideal = (x) => 100 + x / 16;
    const input = image((x) => {
      const v = Math.floor(ideal(x));
      return [v, v, v];
    });
    const output = await run(input, MEDIUM, false);
    const error = (pixels) => {
      let sum = 0;
      for (let y = 8; y < H - 8; y++) {
        for (let x = 24; x < W - 24; x++) {
          sum += Math.abs(pixels[(y * W + x) * 4 + 1] - ideal(x));
        }
      }
      return sum;
    };
    // Columns averaged: a dithered ramp is close to the ideal one.
    const rowMean = (pixels) => {
      let sum = 0;
      for (let x = 24; x < W - 24; x++) {
        let column = 0;
        for (let y = 8; y < H - 8; y++) column += pixels[(y * W + x) * 4 + 1];
        // The steps' smooth version runs half a code under the ramp.
        sum += Math.abs(column / (H - 16) - (ideal(x) - 0.5));
      }
      return sum;
    };
    assert.ok(rowMean(output) < rowMean(input) * 0.75,
              `banding ${rowMean(input)} -> ${rowMean(output)}`);
    assert.ok(error(output) < error(input) * 1.5);
    // Above 1080p, Light (3 reads per pixel) still debands.
    const light4k = await run(input, LIGHT_4K, false);
    assert.ok(rowMean(light4k) < rowMean(input) * 0.9,
              `light 4K banding ${rowMean(input)} -> ${rowMean(light4k)}`);
  });

  await browser.close();
  console.log(passed + ' tests passed');
}

main().catch((e) => {
  console.error(e);
  process.exit(1);
});
