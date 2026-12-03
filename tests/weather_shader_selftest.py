"""Check that the dedicated weather program survives adapter generation."""
import pathlib
import sys
import tempfile

sys.dont_write_bytecode = True
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / 'tools'))
import gen_renderdragon_shaders as gen

# Unrelated RenderDragon materials do not affect the local precipitation pass.
gen.upstream = lambda root, family, render_pass, args, name, *unused, **kw: (
    f'vec4 {name}({args}) {{ return vec4_splat(1.0); }}'
)
with tempfile.TemporaryDirectory() as temp:
    root = pathlib.Path(temp)
    gen.generate(root, root / 'out')
    shader = (root / 'out' / 'weather.slang').read_text()
    assert 'rdBase(v_texcoord0) * v_color0' in shader
    assert 'color.a < u_uiParams.x' in shader and 'discard' in shader
    assert 'mix(color.rgb, v_fog.rgb, v_fog.a)' in shader
    assert 'color.a *=' not in shader
    assert 'rdOcclusion' not in shader
print('Weather shader generation regression passed')
