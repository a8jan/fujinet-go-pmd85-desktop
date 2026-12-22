#version 440

// Sharp bilinear (mode.x 1, with the linear sampler): nearest-neighbour
// inside each emulated pixel and a blend of about one screen pixel at its
// edges, so a non-integer stretch shows even pixels with no shimmer and no
// blur -- what the GNOME frontend's integer blow-up plus linear filter does,
// on the GPU. The same sum as fujinet-go-coco-desktop's Windows display.
// Otherwise the sampler alone: nearest or smooth.
//
// Alpha is forced to 1: the session's pixels are 0x00RRGGBB, and a window
// composited with alpha 0 shows what is behind it (KWin does).
layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 fragColor;
layout(binding = 1) uniform sampler2D tex;

layout(std140, binding = 0) uniform Params {
    vec4 rect;
    vec4 sizes;
    vec4 mode;
};

void main()
{
    vec2 uv = vUv;
    if (mode.x > 0.5) {
        vec2 texel = vUv * sizes.xy;
        vec2 scale = max(floor(sizes.zw / sizes.xy), vec2(1.0));
        vec2 d = fract(texel) - 0.5;
        vec2 range = 0.5 - 0.5 / scale;
        vec2 p = floor(texel) + (d - clamp(d, -range, range)) * scale + 0.5;
        uv = clamp(p, vec2(0.5), sizes.xy - 0.5) / sizes.xy;
    }
    fragColor = vec4(texture(tex, uv).rgb, 1.0);
}
