#version 330 core

in vec2 vUv;
in vec4 vUvMeta;
in vec4 vCornerMeta;

uniform sampler2D uHeightTex; // R = heightPx, G = visibility [0..1]
uniform float uBandHeight;
uniform float uBottomPad;
uniform float uBrightness;
uniform float uTime;

out vec4 fragColor;

const float TWO_PI = 6.28318530718;

float hash12(vec2 p)
{
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

float hash11(float p)
{
    p = fract(p * 0.1031);
    p *= p + 33.33;
    p *= p + p;
    return fract(p);
}

float valueNoise1D(float x)
{
    float i = floor(x);
    float f = fract(x);
    float u = f * f * (3.0 - 2.0 * f);
    return mix(hash11(i), hash11(i + 1.0), u) * 2.0 - 1.0;
}

void main()
{
    float rowV = vUvMeta.x;
    float uOffset = vUvMeta.y;
    float uScale = vUvMeta.z;
    float surfaceWidth = vUvMeta.w;
    float worldXOffset = vCornerMeta.x;
    vec2 cornerRadii = vCornerMeta.yz;

    // Sample height & visibility with a 5-tap horizontal filter so bin transitions stay curved
    float sampleU = uOffset + vUv.x * uScale;
    vec2 hvCenter = texture(uHeightTex, vec2(sampleU, rowV)).rg;
    float baseH = 0.0;
    if (hvCenter.g > 0.01) {
        float texW = float(max(textureSize(uHeightTex, 0).x, 1));
        float stepU = 1.0 / texW;
        float uMin = uOffset;
        float uMax = uOffset + uScale;
        const float tapW[5] = float[5](0.12, 0.22, 0.32, 0.22, 0.12);
        float wSum = 0.0;
        float hSum = 0.0;
        for (int i = -2; i <= 2; ++i) {
            float u = clamp(sampleU + float(i) * stepU, uMin, uMax);
            vec2 tap = texture(uHeightTex, vec2(u, rowV)).rg;
            if (tap.g > 0.5) {
                float w = tapW[i + 2];
                hSum += tap.r * w;
                wSum += w;
            }
        }
        baseH = (wSum > 0.01 ? (hSum / wSum) : hvCenter.r) * hvCenter.g;
    }

    float cornerDrop = 0.0;
    float invX = 1.0 - vUv.x;
    float surfW = max(surfaceWidth, 1.0);

    if ((cornerRadii.x > 0.5 || cornerRadii.y > 0.5) && surfaceWidth > 1.0) {
        float distLeft = vUv.x * surfaceWidth;
        if (cornerRadii.x > 0.5 && distLeft < cornerRadii.x) {
            float dx = cornerRadii.x - distLeft;
            float rSq = cornerRadii.x * cornerRadii.x;
            cornerDrop = max(cornerDrop, cornerRadii.x - sqrt(max(0.0, rSq - dx * dx)));
            baseH *= smoothstep(2.0, cornerRadii.x + 2.0, distLeft);
        }
        float distRight = invX * surfaceWidth;
        if (cornerRadii.y > 0.5 && distRight < cornerRadii.y) {
            float dx = cornerRadii.y - distRight;
            float rSq = cornerRadii.y * cornerRadii.y;
            cornerDrop = max(cornerDrop, cornerRadii.y - sqrt(max(0.0, rSq - dx * dx)));
            baseH *= smoothstep(2.0, cornerRadii.y + 2.0, distRight);
        }
    }

    if (baseH <= 0.02) {
        discard;
    }

    // Irregular multi-octave noise contour in pixel-space for consistent snowdrifts across widths
    float worldX = worldXOffset + vUv.x * surfW;
    float seed = rowV * 47.0;
    float n1 = valueNoise1D(worldX * 0.015 + seed);
    float n2 = valueNoise1D(worldX * 0.040 + seed * 1.7);
    float driftWave = 0.55 * n1 + 0.25 * n2;
    float snowH = max(0.0, baseH + driftWave * min(1.5, baseH * 0.20));

    // vUv.y == 0 at top of band, 1 at bottom of band; hug rounded window corners gently downward
    float heightAboveBase = (1.0 - vUv.y) * uBandHeight - uBottomPad + cornerDrop * 0.55;

    float thinFade = smoothstep(0.02, 0.35, baseH);
    float topAlpha = 1.0 - smoothstep(snowH - 0.55, snowH + 0.55, heightAboveBase);
    float botAlpha = smoothstep(-uBottomPad, 0.25, heightAboveBase);

    float alpha = topAlpha * botAlpha * thinFade * 0.96;
    if (alpha < 0.005) {
        discard;
    }

    float heightRatio = clamp(heightAboveBase / max(snowH, 1.0), 0.0, 1.0);
    vec3 baseShadow = vec3(0.80, 0.88, 0.97);
    vec3 crestBright = vec3(0.99, 0.995, 1.0);
    vec3 color = mix(baseShadow, crestBright, smoothstep(0.0, 0.75, heightRatio));

    // Subtle crystalline micro-sparkle in pixel-space (~4px cells regardless of surface width)
    vec2 cell = floor(vec2(worldX * 0.25, heightAboveBase * 1.4));
    float rnd = hash12(cell);
    float sparkle = 0.0;
    if (rnd >= 0.975) {
        sparkle = 0.5 + 0.5 * sin(uTime * 3.5 + rnd * TWO_PI);
    }
    color = mix(color, vec3(1.0), sparkle * 0.45);

    fragColor = vec4(clamp(color * uBrightness, 0.0, 1.0), alpha);
}
