#version 330 core

layout(location = 0) in vec2 aQuad;        // [-0.5, 0.5]
layout(location = 1) in vec4 aSurfaceRect; // x, topY, width, height (px)
layout(location = 2) in vec4 aUvMeta;      // rowV, uOffset, uScale, surfaceWidth
layout(location = 3) in vec4 aCornerMeta;  // worldXOffset, leftCornerR, rightCornerR, pad

uniform vec2 uViewportSize;

out vec2 vUv;
out vec4 vUvMeta;
out vec4 vCornerMeta;

void main()
{
    vec2 uv = aQuad + 0.5; // [0, 1]
    vec2 worldPx = vec2(
        aSurfaceRect.x + uv.x * aSurfaceRect.z,
        aSurfaceRect.y + uv.y * aSurfaceRect.w
    );

    vec2 ndc = vec2(
        (worldPx.x / uViewportSize.x) * 2.0 - 1.0,
        1.0 - (worldPx.y / uViewportSize.y) * 2.0
    );

    gl_Position = vec4(ndc, 0.0, 1.0);
    vUv = uv;
    vUvMeta = aUvMeta;
    vCornerMeta = aCornerMeta;
}
