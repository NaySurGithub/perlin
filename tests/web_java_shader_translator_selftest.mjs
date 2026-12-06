// Exercise the exact standalone WASM shipped with the browser build.
import assert from 'node:assert/strict';
import { readFileSync, writeFileSync, mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { execFileSync } from 'node:child_process';
const bytes = readFileSync(process.argv[2]);
const mod = new WebAssembly.Module(bytes);
assert.deepEqual(WebAssembly.Module.imports(mod), [], 'standalone compiler must not depend on JS/WASI');
const x = new WebAssembly.Instance(mod, {}).exports;
const decoder = new TextDecoder();
function convert(input) {
  const p = x.alloc(input.length) >>> 0;
  try {
    new Uint8Array(x.memory.buffer, p, input.length).set(input);
    const len = x.convert(p, input.length);
    assert.notEqual(len, 0);
    const output = decoder.decode(new Uint8Array(x.memory.buffer, x.output_ptr() >>> 0, Math.abs(len)));
    x.clear_output();
    return {len, output};
  } finally { x.release(p, input.length); }
}
const dir = mkdtempSync(join(tmpdir(), 'perlin-wgsl-'));
try {
  function shader(stage, source) {
    const src = join(dir, 'test.' + stage), out = src + '.spv';
    writeFileSync(src, source);
    execFileSync('glslangValidator', ['-V', '--target-env', 'vulkan1.1', '-S', stage, '-o', out, src], {stdio: 'pipe'});
    const r = convert(readFileSync(out));
    assert.ok(r.len > 0, r.output);
    return r.output;
  }
  assert.ok(convert(new Uint8Array([1,2,3,4])).len < 0);
  const v = shader('vert', `#version 450
layout(location=0) in vec3 position;
layout(location=0) out vec2 uv;
layout(set=0,binding=0,std140) uniform Params { mat4 mvp; } params;
void main(){gl_Position=params.mvp*vec4(position,1.0);uv=position.xy;}`);
  assert.match(v, /@vertex\s+fn main\b/);
  assert.match(v, /@group\(0\) @binding\(0\) var/);
  const f = shader('frag', `#version 450
layout(location=0) in vec2 uv;
layout(location=0) out vec4 color;
layout(location=1) out vec4 aux;
layout(set=1,binding=0) uniform texture2D colortex0_iris_t;
layout(set=1,binding=1) uniform sampler colortex0_iris_s;
layout(set=1,binding=2) uniform texture2D depthtex0_iris_t;
layout(set=1,binding=3) uniform sampler depthtex0_iris_s;
layout(set=1,binding=4) uniform texture2D shadowtex0_iris_t;
layout(set=1,binding=5) uniform samplerShadow shadowtex0_iris_s;
void main(){float d=textureLod(sampler2D(depthtex0_iris_t,depthtex0_iris_s),uv,0.0).r;
float e=texelFetch(sampler2D(depthtex0_iris_t,depthtex0_iris_s),ivec2(0),0).r;
float s=texture(sampler2DShadow(shadowtex0_iris_t,shadowtex0_iris_s),vec3(uv,d));
color=texture(sampler2D(colortex0_iris_t,colortex0_iris_s),uv)*s;aux=vec4(d,e,0,1);}`);
  assert.match(f, /@fragment\s+fn main\b/);
  assert.match(f, /@group\(1\) @binding\(2\) var\s+\w+\s*:\s*texture_depth_2d/);
  assert.match(f, /sampler_comparison/);
  assert.match(f, /textureLoad/);
  assert.match(f, /textureSampleLevel/);
  console.log('WebGPU Java shader WASM translation passed');
} finally { rmSync(dir, {recursive: true, force: true}); }
