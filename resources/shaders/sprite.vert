#version 330 core

layout(location = 0) in vec2 aQuad; // [-0.5, 0.5]

uniform vec2 uViewportSize;
uniform vec2 uPos;       // center px
uniform vec2 uSize;      // width, height px
uniform float uRotation; // radians
uniform float uFlipX;    // 1.0 or -1.0

out vec2 vUv;

void main()
{
    float c = cos(uRotation);
    float s = sin(uRotation);
    vec2 scaled = aQuad * uSize;
    vec2 rotated = vec2(
        scaled.x * c - scaled.y * s,
        scaled.x * s + scaled.y * c
    );

    vec2 worldPx = uPos + rotated;
    vec2 ndc = vec2(
        (worldPx.x / uViewportSize.x) * 2.0 - 1.0,
        1.0 - (worldPx.y / uViewportSize.y) * 2.0
    );

    gl_Position = vec4(ndc, 0.0, 1.0);

    vec2 uv = aQuad + 0.5;
    if (uFlipX < 0.0) {
        uv.x = 1.0 - uv.x;
    }
    vUv = uv;
}
