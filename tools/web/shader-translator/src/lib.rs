//! A CPU-only, standalone WebAssembly shader compiler. No browser or WASI imports.
use naga::{back::wgsl, front, valid};
use regex::Regex;
use std::{collections::{HashMap, HashSet}, slice};

fn validator() -> valid::Validator {
    // Conduit supplies diagnostic(off, derivative_uniformity) on WGSL modules.
    // All other Naga checks stay enabled, with portable WebGPU capabilities.
    valid::Validator::new(
        valid::ValidationFlags::all() - valid::ValidationFlags::CONTROL_FLOW_UNIFORMITY,
        valid::Capabilities::empty(),
    )
}

fn is_depth_name(name: &str) -> bool {
    matches!(name, "depthtex0" | "depthtex1" | "depthtex2" | "gdepthtex" | "shadowtex0" |
        "shadowtex1" | "shadowtex0HW" | "shadowtex1HW" | "watershadow" | "shadow")
}

// Naga emits an ordinary sampled image for sampler2D depth reads. WebGPU
// instead requires texture_depth_2d and returns a scalar. Restore GLSL's
// (depth, 0, 0, 1) result at the call site. All these textures have one mip.
fn depth_reads(source: &str, depth_slots: &HashSet<u32>) -> Result<String, String> {
    let declarations = Regex::new(r"@group\(1\)\s*@binding\((\d+)\)\s*var\s+(\w+)\s*:\s*texture_2d<f32>\s*;").unwrap();
    let mut names = HashSet::new();
    let mut result = declarations.replace_all(source, |c: &regex::Captures<'_>| {
        let binding = c[1].parse::<u32>().unwrap_or(u32::MAX);
        if depth_slots.contains(&binding) {
            names.insert(c[2].to_owned());
            format!("@group(1) @binding({binding}) var {}: texture_depth_2d;", &c[2])
        } else { c[0].to_owned() }
    }).into_owned();
    let calls = Regex::new(r"\b(textureSample(?:Level|Bias|Grad)?|textureLoad|textureGather)\s*\(").unwrap();
    // Work from the inside out so nested sampling expressions are preserved.
    let matches: Vec<_> = calls.captures_iter(&result).map(|c| {
        let m = c.get(0).unwrap(); (m.start(), m.end(), c[1].to_owned())
    }).collect();
    for (start, args_start, func) in matches.into_iter().rev() {
        let mut nesting = 0i32;
        let mut args = Vec::new();
        let mut first = args_start;
        let mut end = None;
        for (off, ch) in result[args_start..].char_indices() {
            let at = args_start + off;
            match ch {
                '(' | '[' | '<' => nesting += 1,
                ')' if nesting == 0 => { args.push(result[first..at].trim().to_owned()); end = Some(at + 1); break; }
                ')' | ']' | '>' => nesting -= 1,
                ',' if nesting == 0 => { args.push(result[first..at].trim().to_owned()); first = at + 1; }
                _ => {}
            }
        }
        let Some(end) = end else { continue; };
        let texture_index = if func == "textureGather" { 1 } else { 0 };
        if !args.get(texture_index).is_some_and(|n| names.contains(n)) { continue; }
        let rewritten = match func.as_str() {
            "textureLoad" if args.len() == 3 => format!("vec4<f32>(textureLoad({}), 0.0, 0.0, 1.0)", args.join(", ")),
            "textureSample" if (3..=4).contains(&args.len()) => {
                args.insert(3, "0i".to_owned());
                format!("vec4<f32>(textureSampleLevel({}), 0.0, 0.0, 1.0)", args.join(", "))
            }
            "textureSampleLevel" | "textureSampleBias" if (4..=5).contains(&args.len()) => {
                args[3] = "0i".to_owned();
                format!("vec4<f32>(textureSampleLevel({}), 0.0, 0.0, 1.0)", args.join(", "))
            }
            "textureSampleGrad" if (5..=6).contains(&args.len()) => {
                args.splice(3..5, ["0i".to_owned()]);
                format!("vec4<f32>(textureSampleLevel({}), 0.0, 0.0, 1.0)", args.join(", "))
            }
            "textureGather" if args.len() >= 4 => {
                let component = args.remove(0);
                match component.as_str() {
                    "0" | "0i" | "0u" => format!("textureGather({})", args.join(", ")),
                    "1" | "1i" | "1u" | "2" | "2i" | "2u" => "vec4<f32>(0.0)".to_owned(),
                    "3" | "3i" | "3u" => "vec4<f32>(1.0)".to_owned(),
                    _ => return Err("nonconstant depth gather component".to_owned()),
                }
            }
            _ => return Err(format!("unsupported depth operation: {func}")),
        };
        result.replace_range(start..end, &rewritten);
    }
    Ok(result)
}

fn translate(input: &[u8]) -> Result<String, String> {
    let module = front::spv::parse_u8_slice(input, &front::spv::Options {
        adjust_coordinate_space: true,
        strict_capabilities: true,
        ..Default::default()
    }).map_err(|e| format!("SPIR-V reader: {e}"))?;
    let mut depth_slots = HashSet::new();
    for (_, g) in module.global_variables.iter() {
        if let Some(b) = &g.binding {
            // The initial browser path supports graphics shader packs, not
            // arbitrary writable images or SSBOs (which need separate layouts).
            if b.group > 1 { return Err("WebGPU shader pack storage resources are not supported yet".into()); }
            if b.group == 1 && b.binding % 2 == 0 {
                if let Some(name) = g.name.as_deref().and_then(|n| n.strip_suffix("_iris_t")) {
                    if is_depth_name(name) { depth_slots.insert(b.binding); }
                }
                if let naga::TypeInner::Image { class: naga::ImageClass::Sampled { kind, .. }, .. } = &module.types[g.ty].inner {
                    if *kind != naga::ScalarKind::Float { return Err("WebGPU shader pack integer textures are not supported yet".into()); }
                }
            }
        }
    }
    let info = validator().validate(&module).map_err(|e| format!("SPIR-V validation: {e:?}"))?;
    let source = wgsl::write_string(&module, &info, wgsl::WriterFlags::empty()).map_err(|e| format!("WGSL writer: {e}"))?;
    let source = depth_reads(&source, &depth_slots)?;
    // Reflector expects a resource declaration on a single line. Normalize
    // resource attributes emitted by different compiler versions.
    let layout = Regex::new(r"(@group\(\d+\))\s+(@binding\(\d+\))\s+(var)").unwrap();
    let source = layout.replace_all(&source, "$1 $2 $3").into_owned();
    // Naga may retain declarations of statically unused GLSL resources. Drop
    // those before reflection so the backend never requires dummy bindings.
    let words = Regex::new(r"\b[A-Za-z_]\w*\b").unwrap();
    let mut uses = HashMap::new();
    for m in words.find_iter(&source) { *uses.entry(m.as_str()).or_insert(0usize) += 1; }
    let decl = Regex::new(r"@group\(\d+\) @binding\(\d+\) var(?:<[^>]+>)?\s+(\w+)\s*:[^;]+;").unwrap();
    let source = decl.replace_all(&source, |c: &regex::Captures<'_>| {
        if uses.get(&c[1]).copied().unwrap_or(0) == 1 { String::new() } else { c[0].to_owned() }
    }).into_owned();
    let parsed = front::wgsl::parse_str(&source).map_err(|e| e.emit_to_string(&source))?;
    validator().validate(&parsed).map_err(|e| format!("WGSL validation: {e:?}"))?;
    Ok(source)
}

// Fixed ABI: JS owns the input allocation, the result allocation is kept until
// the next compile or explicit release. Each compiler worker has its own module.
static mut OUTPUT: Option<Box<[u8]>> = None;
#[no_mangle]
pub extern "C" fn alloc(n: usize) -> *mut u8 { Box::into_raw(vec![0u8; n].into_boxed_slice()) as *mut u8 }
#[no_mangle]
pub unsafe extern "C" fn release(p: *mut u8, n: usize) { drop(Box::from_raw(std::ptr::slice_from_raw_parts_mut(p, n))); }
#[no_mangle]
pub unsafe extern "C" fn convert(p: *const u8, n: usize) -> i32 {
    let (ok, result) = match translate(slice::from_raw_parts(p, n)) { Ok(s) => (true, s), Err(s) => (false, s) };
    let bytes = result.into_bytes().into_boxed_slice();
    let len = bytes.len() as i32;
    OUTPUT = Some(bytes);
    if ok { len } else { -len }
}
#[no_mangle]
pub unsafe extern "C" fn output_ptr() -> *const u8 { (*std::ptr::addr_of!(OUTPUT)).as_ref().map_or(std::ptr::null(), |b| b.as_ptr()) }
#[no_mangle]
pub unsafe extern "C" fn clear_output() { OUTPUT = None; }

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn depth_ops() {
        let slots = HashSet::from([2]);
        let s = depth_reads("@group(1) @binding(2)\nvar d: texture_2d<f32>;\nlet c = textureSampleLevel(d, s, uv, 0.0).r;\nlet z = textureLoad(d, vec2<i32>(1, 2), 0).r;", &slots).unwrap();
        assert!(s.contains("var d: texture_depth_2d;"));
        assert!(s.contains("vec4<f32>(textureSampleLevel(d, s, uv, 0i), 0.0, 0.0, 1.0).r"));
        assert!(s.contains("vec4<f32>(textureLoad(d, vec2<i32>(1, 2), 0), 0.0, 0.0, 1.0).r"));
    }
}
