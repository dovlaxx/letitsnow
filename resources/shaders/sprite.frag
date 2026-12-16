#version 330 core

in vec2 vUv;

uniform sampler2D uSpriteTex;
uniform float uAlpha;
uniform float uTime;
uniform float uBrightness;
uniform int uFrameCount;

out vec4 fragColor;

void main()
{
    int frames = max(1, uFrameCount);
    float fIdx = mod(floor(uTime * 13.0), float(frames));
    float frameV = clamp(vUv.y, 0.01, 0.99);
    vec2 sampleUv = vec2(vUv.x, (fIdx + frameV) / float(frames));

    vec4 tex = texture(uSpriteTex, sampleUv);
    if (tex.a < 0.004) {
        discard;
    }

    // Subtle shimmer only on bright opaque details (no haze on soft alpha edges)
    float coreMask = smoothstep(0.35, 0.90, tex.a);
    float shimmer = 1.0 + 0.06 * coreMask * sin(uTime * 5.2 + vUv.x * 22.0 + vUv.y * 8.0);
    float warmPulse = 1.0 + 0.20 * coreMask * sin(uTime * 6.5) * smoothstep(0.55, 0.95, tex.r - tex.b * 0.6);
    vec3 rgb = clamp(tex.rgb * shimmer * warmPulse * uBrightness, 0.0, 1.0);
    fragColor = vec4(rgb, tex.a * uAlpha);
}
