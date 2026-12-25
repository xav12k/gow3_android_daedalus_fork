// SPDX-License-Identifier: GPL-2.0-or-later
// gow3: shared by the passes that make the picture between two pictures of the game (motion_pass.cpp).
// Written so that tests/test_motion_shaders.cpp can run the same text on a PC: no swizzles, no inout.
layout(push_constant) uniform Push {
    ivec2 size; // of the picture that is written
    ivec2 from; // of the pictures that are compared or read
    ivec2 grid; // of the finest field: motions are counted in its cells
    int mode, reach;
} p;
bool Outside(vec2 at) {
    return at.x < 0.0 || at.y < 0.0 || at.x > 1.0 || at.y > 1.0;
}
