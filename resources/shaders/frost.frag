#version 330 core

in vec2 vUv;

uniform float uOpacity;
uniform float uTime;

out vec4 fragColor;

float hash21(vec2 p)
{
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

float valueNoise2D(vec2 uv)
{
    vec2 i = floor(uv);
    vec2 f = fract(uv);
    vec2 u = f * f * (3.0 - 2.0 * f);
    float a = hash21(i);
    float b = hash21(i + vec2(1.0, 0.0));
    float c = hash21(i + vec2(0.0, 1.0));
    float d = hash21(i + vec2(1.0, 1.0));
    return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);
}

void main()
{
    // Corner anchored at vUv = (0, 0), rotated per monitor corner; stretch crystal fronds tightly along glass edges
    float r = length(vUv);
    if (r > 1.0) {
        discard;
    }

    float minEdge = min(vUv.x, vUv.y);
    float theta = atan(vUv.y, vUv.x);

    // Feathery ice fern needles radiating from corner and creeping along window edges
    float warp = valueNoise2D(vUv * 8.5 + vec2(0.7, 1.9)) * 0.45;
    float rayNeedles = abs(sin((theta + warp) * 14.0));
    float crossNeedles = abs(cos((vUv.x - vUv.y) * 28.0 + warp * 8.0));
    float fineGrain = valueNoise2D(vUv * 36.0 + vec2(3.1, 4.7));
    float fernPattern = 0.50 * pow(rayNeedles, 1.4) + 0.30 * crossNeedles + 0.20 * fineGrain;

    // Organic crystalline boundary: fingers reach farthest right along the two frame edges
    float edgeReach = exp(-minEdge * 7.2) * (1.0 - smoothstep(0.45, 0.96, max(vUv.x, vUv.y)));
    float cornerReach = pow(clamp(1.0 - r * 1.15, 0.0, 1.0), 1.8);
    float iceGrowth = max(cornerReach, edgeReach * 0.85);

    float frostMask = smoothstep(0.38, 0.72, fernPattern * 0.68 + iceGrowth * 0.56) * iceGrowth;
    float rimGlint = smoothstep(0.84, 0.98, fineGrain) * (0.55 + 0.45 * sin(uTime * 1.6 + rayNeedles * 12.0));

    float alpha = clamp(frostMask * 1.15 * uOpacity, 0.0, 0.88);
    if (alpha < 0.004) {
        discard;
    }

    vec3 deepIce = vec3(0.72, 0.89, 1.0);
    vec3 rimeWhite = vec3(0.97, 0.99, 1.0);
    vec3 iceColor = mix(deepIce, rimeWhite, smoothstep(0.25, 0.85, fernPattern) * 0.75 + rimGlint * 0.25);
    fragColor = vec4(iceColor, alpha);
}
