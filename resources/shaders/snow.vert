#version 330 core

layout(location = 0) in vec2 aQuad;       // [-0.5, 0.5]
layout(location = 1) in vec4 aPosSizeRot; // x, y (px), size (px), rotation (rad)
layout(location = 2) in vec4 aStyle;      // alpha, softness, spriteIdx/seed, depth [0..1]

uniform vec2 uViewportSize;
uniform int uHasTexture;
uniform int uFlakeStyle; // 0 = Auto (Mixed), 1 = Crystals Only, 2 = Soft Puffs Only
uniform float uSpriteCount;
uniform float uSpriteAspect;
uniform vec2 uDepthRange;

out vec2 vLocalUv;
out float vLayer;
out float vUseSprite;
out float vAlpha;
out float vSoftness;
out float vSeed;
out float vDepth;

void main()
{
    if (aStyle.w < uDepthRange.x || aStyle.w >= uDepthRange.y) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        return;
    }

    float c = cos(aPosSizeRot.w);
    float s = sin(aPosSizeRot.w);

    // Custom PNGs (1) texture flakes unless Soft Puffs is chosen; built-in crystal array (2)
    // renders small (< 10.5 px) crisp flakes as crystals in Auto mode or all flakes in Crystals Only.
    bool allowSprite = (aStyle.w >= -0.5) && (uFlakeStyle != 2);
    bool builtInMatch = (uFlakeStyle == 1) || (aStyle.y <= 0.65 && aPosSizeRot.z < 10.5);
    bool useSprite = allowSprite &&
                     ((uHasTexture == 1) || (uHasTexture == 2 && builtInMatch));
    float quadSize = aPosSizeRot.z;
    vec2 localQuad = aQuad;
    if (useSprite) {
        quadSize *= mix(1.25, 1.55, clamp(aStyle.w, 0.0, 1.0));
        float safeAspect = max(0.1, uSpriteAspect);
        vec2 aspectScale = (safeAspect >= 1.0)
                               ? vec2(1.0, 1.0 / safeAspect)
                               : vec2(safeAspect, 1.0);
        localQuad *= aspectScale;
    }

    vec2 rotated = vec2(
        localQuad.x * c - localQuad.y * s,
        localQuad.x * s + localQuad.y * c
    );

    vec2 worldPx = aPosSizeRot.xy + rotated * quadSize;
    vec2 ndc = vec2(
        (worldPx.x / uViewportSize.x) * 2.0 - 1.0,
        1.0 - (worldPx.y / uViewportSize.y) * 2.0
    );

    gl_Position = vec4(ndc, 0.0, 1.0);

    vLocalUv = aQuad + 0.5;
    float totalLayers = max(1.0, uSpriteCount);
    vLayer = mod(floor(max(0.0, aStyle.z)), totalLayers);
    vUseSprite = useSprite ? 1.0 : 0.0;

    vAlpha = aStyle.x;
    vSoftness = aStyle.y;
    vSeed = aStyle.z;
    vDepth = aStyle.w;
}
