#include "WgslResources.hpp"
#include <cassert>
#include <iostream>
using namespace perlin::jshader;
int main() {
    std::string shader=R"(
@binding(2)
@group(1) var depth : texture_2d<f32>;
@group(1)
@binding(0) var color: texture_2d<f32>;
@group(1) @binding(1) var samp: sampler;
@group(1) @binding(6) var unused: texture_2d<f32>;
@group(1) @binding(4) var shadow: texture_depth_2d;
@group(1) @binding(5) var cmp: sampler_comparison;
fn read() -> vec4<f32> {
  let value = textureLoad(depth, vec2<i32>(0, 0), 0i);
  let f = textureSampleLevel(depth, samp, vec2<f32>(0.0, 0.0), 2.0);
  let n = textureSample(color, samp, vec2<f32>(textureLoad(depth, vec2<i32>(1, 2), 0i).x));
  let g = textureGather(0i, depth, samp, vec2<f32>(0.0));
  let s = textureSampleCompare(shadow, cmp, vec2<f32>(0.0), 0.0);
  return n + f + g + value + vec4<f32>(s);
})";
    std::string error;
    assert(AdaptWgslResources(shader,{2,4},error));
    assert(shader.find("@group(1) @binding(2) var depth: texture_depth_2d;")!=std::string::npos);
    assert(shader.find("@group(1) @binding(0) var color: texture_2d<f32>;")!=std::string::npos);
    assert(shader.find("vec4<f32>(textureLoad(depth, vec2<i32>(0, 0), 0i), 0.0, 0.0, 1.0)")!=std::string::npos);
    assert(shader.find("textureSampleLevel(depth, samp, vec2<f32>(0.0, 0.0), 0i)")!=std::string::npos);
    assert(shader.find("textureSample(color, samp, vec2<f32>(vec4<f32>(textureLoad(depth")!=std::string::npos);
    assert(shader.find("textureGather(depth, samp, vec2<f32>(0.0))")!=std::string::npos);
    assert(shader.find("textureSampleCompare(shadow, cmp,")!=std::string::npos);
    assert(shader.find("var unused")==std::string::npos);
    std::string bad="@group(1) @binding(2) var depth: texture_2d<f32>; fn f() { let v = textureGather(index, depth, samp, uv); }";
    assert(!AdaptWgslResources(bad,{2},error));
    std::cout << "WGSL resource adaptation passed\n";
}
