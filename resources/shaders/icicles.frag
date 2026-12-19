#version 330 core

in vec2 vUv;

uniform vec2 uStripSize; // width, height (px)
uniform float uGrowth;   // [0..1]
uniform float uOriginPx;    // X offset within full surface (px)
uniform float uWindowWidth; // full surface width (px)
uniform float uEdgeInsetPx; // inset near rounded window corners
uniform float uSeed;
uniform float uTime;
uniform float uBrightness;
uniform float uWindBias = 0.0;
uniform float uMeltBoost = 0.0;

out vec4 fragColor;

float hash11(float p)
{
    p = fract(p * 0.1031);
    p *= p + 33.33;
    p *= p + p;
    return fract(p);
}

void main()
{
    if (uGrowth <= 0.02) {
        discard;
    }

    float localPx = vUv.x * uStripSize.x;
    float px = uOriginPx + localPx;
    float fullW = max(uStripSize.x, uWindowWidth);
    float edgeMask = 1.0;
    if (uEdgeInsetPx > 0.5) {
        float distEdge = min(px, fullW - px);
        edgeMask = smoothstep(uEdgeInsetPx * 0.45, uEdgeInsetPx * 1.45, distEdge);
        if (edgeMask <= 0.02) {
            discard;
        }
    }

    // Irregular multi-scale crystal icicle spacing
    float cellW = 13.0;
    float cellIdx = floor(px / cellW);
    float bendPx = clamp(uWindBias * 0.015, -2.5, 2.5) * vUv.y * vUv.y;
    float localU = (fract((px - bendPx) / cellW) - 0.5) * 2.0; // [-1, 1]

    float rnd1 = hash11(cellIdx + uSeed * 19.7);
    float rnd2 = hash11(cellIdx * 2.13 + uSeed * 7.3);
    float rnd3 = hash11(cellIdx * 4.71 + uSeed * 11.1);

    // Thin organic ice bridge / meniscus lip frozen along the sill edge
    float lipMod = 0.55 + 0.45 * sin(px * 0.19 + uSeed * 5.0);
    float lipDepth = (0.09 + 0.07 * lipMod) * uGrowth * edgeMask;
    float lipAlpha = (1.0 - smoothstep(max(0.0, lipDepth - 0.04), lipDepth + 0.03, vUv.y)) *
                     smoothstep(0.0, 0.03, vUv.y) * 0.52;

    float spikeAlpha = 0.0;
    vec3 spikeRgb = vec3(0.75, 0.90, 1.0);

    if (rnd1 >= 0.22) {
        float widthScale = mix(0.26, 0.62, rnd2);
        float lenFactor = mix(0.24, 0.98, rnd1 * 0.72 + rnd3 * 0.28) * uGrowth * edgeMask;
        if (vUv.y <= lenFactor) {
            float yRel = clamp(vUv.y / max(0.05, lenFactor), 0.0, 1.0);

            // Concave meniscus shoulder + slender undulating crystal shaft + terminal water bead
            float shoulder = 0.44 * exp(-yRel * 4.6);
            float shaft = 0.56 * pow(max(0.0, 1.0 - yRel), 1.48);
            float ribs = 0.10 * sin(yRel * 20.0 + rnd2 * 14.0) * (1.0 - yRel * 0.65);
            float dropBead = 0.09 * exp(-pow((yRel - 0.90) * 14.0, 2.0));
            float halfWidth = max(0.04, widthScale * (shoulder + shaft + ribs + dropBead));

            float dist = abs(localU);
            if (dist <= halfWidth + 0.06) {
                float uNorm = clamp(localU / max(0.05, halfWidth), -1.0, 1.0);
                float edgeAlpha = 1.0 - smoothstep(max(0.0, halfWidth - 0.11), halfWidth + 0.06, dist);
                float rootAlpha = smoothstep(0.0, 0.06, vUv.y);

                // Translucent ice core + off-center refraction streak + crisp Fresnel rim + bead glint
                float specFilament = exp(-pow(uNorm + 0.34, 2.0) * 11.0) * (0.65 + 0.35 * (1.0 - yRel));
                float rim = pow(abs(uNorm), 2.3) * 0.42;
                float interiorFacet = 0.5 + 0.5 * sin(yRel * 15.0 + uNorm * 3.5 + rnd3 * 8.0);
                float tipGlisten = exp(-pow((yRel - 0.91) * 12.0, 2.0)) *
                                   (0.65 + 0.35 * sin(uTime * 2.2 + cellIdx * 2.7));
                float dripPhase = fract(uTime * 0.42 + cellIdx * 0.37);
                float dripGlint = (uMeltBoost > 0.05)
                                      ? (exp(-pow((yRel - dripPhase) * 14.0, 2.0)) *
                                         clamp(uMeltBoost, 0.0, 1.0) * 0.48)
                                      : 0.0;

                vec3 deepIce = vec3(0.55, 0.80, 0.98);
                vec3 midIce = vec3(0.76, 0.91, 1.00);
                vec3 brightIce = vec3(0.97, 0.995, 1.0);

                spikeRgb = mix(deepIce, midIce, 0.35 + 0.40 * interiorFacet);
                spikeRgb = mix(spikeRgb, brightIce, clamp(specFilament * 0.82 + rim * 0.55 + tipGlisten * 0.70 + dripGlint, 0.0, 1.0));
                spikeRgb *= (0.88 + 0.12 * sin(uTime * 1.6 + cellIdx * 3.1)) * uBrightness;

                float crystalDensity = mix(0.46, 0.78, clamp(abs(uNorm) * 0.6 + specFilament * 0.5 + (1.0 - yRel) * 0.25, 0.0, 1.0));
                spikeAlpha = edgeAlpha * rootAlpha * crystalDensity * uGrowth;
            }
        }
    }

    float alpha = max(lipAlpha, spikeAlpha);
    if (alpha < 0.004) {
        discard;
    }
    vec3 lipRgb = vec3(0.80, 0.92, 1.0) * uBrightness;
    vec3 outRgb = mix(lipRgb, spikeRgb, clamp(spikeAlpha / max(0.001, alpha), 0.0, 1.0));
    fragColor = vec4(outRgb, clamp(alpha, 0.0, 0.84));
}
