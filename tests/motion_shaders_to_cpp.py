"""Makes the motion_*.comp shaders readable for a C++ compiler (tests/glsl_on_pc.h): python3 motion_shaders_to_cpp.py <folder>."""
import re
import sys
from pathlib import Path

SHADERS = Path(__file__).resolve().parents[1] / 'gpu/shadps4/video_core/host_shaders'


def convert(name):
    text = (SHADERS / f'motion_{name}.comp').read_text()
    common = (SHADERS / 'motion_common.glsl').read_text()
    common = re.sub(r'layout\(push_constant\).*?\} p;', '', common, flags=re.S)
    text = text.replace('#include "motion_common.glsl"', common)
    text = re.sub(r'^#(version|extension).*$', '', text, flags=re.M)
    text = re.sub(r'^layout\(local_size.*$', '', text, flags=re.M)
    text = re.sub(r'layout\([^)]*\)\s*uniform\s+(writeonly\s+)?', 'static ', text)
    text = re.sub(r'^(bool|float|void|vec\d) (\w+)\(', r'static \1 \2(', text, flags=re.M)
    text = re.sub(r'^float costs', 'static float costs', text, flags=re.M)
    return re.sub(r'(?<![\w.])(\d+\.\d+)(?![\w.])', r'\1f', text)


if __name__ == '__main__':
    for shader in ('luma', 'search', 'smooth', 'check', 'between'):
        (Path(sys.argv[1]) / f'motion_{shader}.inc').write_text(convert(shader))
