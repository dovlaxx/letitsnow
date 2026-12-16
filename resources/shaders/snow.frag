#version 330 core

in vec2 vLocalUv;
in float vLayer;
in float vUseSprite;
in float vAlpha;
in float vSoftness;
in float vSeed;
in float vDepth;

uniform float uBrightness;
uniform sampler2DArray uSnowTex;

out vec4 fragColor;

// -----------------------------------------------------------------------------
// Math, Straight-Alpha Porter-Duff Compositing & 2D SDF Helpers
// -----------------------------------------------------------------------------

vec2 rotVec(vec2 v, float a)
{
    float c = cos(a);
    float s = sin(a);
    return vec2(v.x * c - v.y * s, v.x * s + v.y * c);
}

// Straight-alpha Porter-Duff "over" compositing (prevents dark AA fringes)
void blendOver(inout vec3 dstRgb, inout float dstA, vec3 srcRgb, float srcA)
{
    float a = clamp(srcA, 0.0, 1.0);
    if (a <= 0.0001) {
        return;
    }
    float outA = a + dstA * (1.0 - a);
    if (outA > 0.0001) {
        dstRgb = (srcRgb * a + dstRgb * dstA * (1.0 - a)) / outA;
    }
    dstA = outA;
}

float sdRoundBox(vec2 p, vec2 b, float r)
{
    vec2 q = abs(p) - b + vec2(r);
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

float sdEllipseApprox(vec2 p, vec2 ctr, vec2 rad)
{
    vec2 invRad = 1.0 / max(rad, vec2(1e-4));
    vec2 rel = (p - ctr) * invRad;
    float k0 = length(rel);
    if (k0 < 1e-5) {
        return -min(rad.x, rad.y);
    }
    float k1 = length(rel * invRad);
    return k0 * (k0 - 1.0) / max(k1, 1e-5);
}

// Exact Euclidean SDF for a 4-point concave Christmas star
float sdStar4(vec2 p, float r, float pinch)
{
    p = abs(p);
    if (p.y > p.x) {
        p = p.yx;
    }
    vec2 a = vec2(r, 0.0);
    vec2 b = vec2(pinch, pinch);
    vec2 pa = p - a;
    vec2 ba = b - a;
    float h = clamp(dot(pa, ba) / max(1e-5, dot(ba, ba)), 0.0, 1.0);
    float d = length(pa - ba * h);
    float s = (pa.x * ba.y - pa.y * ba.x < 0.0) ? -1.0 : 1.0;
    return d * s;
}

void main()
{
    // Compute pixel-accurate screen-space derivatives before any branch or discard
    vec2 p = vLocalUv * 2.0 - 1.0;
    float pxStep = max(length(vec2(dFdx(p.x), dFdy(p.x))),
                       length(vec2(dFdx(p.y), dFdy(p.y))));
    float aa = clamp(pxStep * 1.10, 0.008, 0.16);

    // =========================================================================
    // 1. METALLIC CHRISTMAS FOIL CONFETTI (vDepth < -1.5)
    // =========================================================================
    if (vDepth < -1.5) {
        float flipAbs = abs(vSoftness);
        float flip = 0.24 + 0.76 * flipAbs;
        bool backFace = (vSoftness < 0.0);

        // 4 festive foil silhouettes selected deterministically from vSeed
        int shapeIdx = int(mod(floor(abs(vSeed) * 4.31), 4.0));
        float dShape = 1.0;
        float emboss = 0.0;
        float stripeMask = 0.0;

        if (shapeIdx == 0) {
            // 0: Gently curled metallic foil ribbon strip
            float bend = 0.11 * sin(p.x * 4.2 + vSeed) * flip;
            vec2 cp = vec2(p.x, p.y - bend);
            float rh = 0.31 * flip;
            dShape = sdRoundBox(cp, vec2(0.76, rh), min(0.08, rh * 0.85));
            emboss = 1.0 - smoothstep(0.0, max(0.08, rh * 0.55), abs(cp.y));
        } else if (shapeIdx == 1) {
            // 1: 4-point Christmas foil star tumbling in 3D
            float sy = max(0.32, flip);
            float invSy = 1.0 / sy;
            dShape = sdStar4(vec2(p.x, p.y * invSy), 0.80, 0.21) * sy;
            emboss = smoothstep(0.0, -0.26 * sy, dShape);
        } else if (shapeIdx == 2) {
            // 2: Glossy festive sequin disc with inner stamped star glint
            float sy = max(0.26, flip);
            float invSy = 1.0 / sy;
            dShape = sdEllipseApprox(p, vec2(0.0), vec2(0.56, 0.56 * sy));
            float innerStar = sdStar4(vec2(p.x, p.y * invSy), 0.34, 0.09) * sy;
            emboss = (1.0 - smoothstep(-aa, aa, innerStar)) * 0.85;
        } else {
            // 3: Classic holiday striped candy-cane / metallic foil rectangle
            float rh = 0.35 * flip;
            dShape = sdRoundBox(p, vec2(0.70, rh), min(0.07, rh * 0.85));
            float invFlip = 1.0 / max(0.25, flip);
            float diag = p.x * 4.4 + (p.y * invFlip) * 1.4;
            float sWave = sin(diag * 3.14159265);
            stripeMask = smoothstep(-0.18, 0.18, sWave);
            emboss = 0.35 * (1.0 - smoothstep(0.0, rh, abs(p.y)));
        }

        if (dShape > aa * 2.5) {
            discard;
        }

        // 5 jewel-toned Christmas foil palettes
        int ci = int(floor(-vDepth + 0.5)) - 2;
        vec3 baseCol = vec3(0.95, 0.14, 0.22);       // 0: Candy Ruby Red
        if (ci == 1) {
            baseCol = vec3(0.10, 0.78, 0.36);        // 1: Holly Emerald
        } else if (ci == 2) {
            baseCol = vec3(1.00, 0.82, 0.20);        // 2: Sleigh Gold Foil
        } else if (ci == 3) {
            baseCol = vec3(0.20, 0.72, 1.00);        // 3: Winter Ice Blue
        } else if (ci >= 4) {
            baseCol = vec3(0.88, 0.22, 0.72);        // 4: Sugarplum Berry
        }

        // Double-sided foil: back side flashes warm gold (or frost-silver for gold foil)
        vec3 foilBack = (ci == 2) ? vec3(0.92, 0.96, 1.00) : vec3(1.00, 0.87, 0.44);
        vec3 faceCol = backFace ? mix(baseCol, foilBack, 0.62) : baseCol;

        // Holiday stripe accent on shape 3
        if (shapeIdx == 3) {
            vec3 stripeCol = (ci == 2) ? vec3(0.96, 0.20, 0.24) : vec3(0.99, 0.97, 0.92);
            faceCol = mix(faceCol, stripeCol, stripeMask * (backFace ? 0.35 : 0.78));
        }

        // 3D tumble shading + sweeping metallic specular reflection band
        float tiltShade = mix(0.68, 1.08, flipAbs);
        float gradLight = 0.92 + 0.16 * clamp(-p.x * 0.5 - p.y * 0.4, -1.0, 1.0);
        float sweepAxis = p.x * 0.72 + p.y * 0.48;
        float sweepCenter = vSoftness * 0.75;
        float specDelta = (sweepAxis - sweepCenter) * 4.2;
        float specBand = exp(-specDelta * specDelta);
        // x^3.25 is within ~0.006 of x^3.2 on [0,1] and avoids a general pow().
        float faceFlash = flipAbs * flipAbs * flipAbs * sqrt(sqrt(flipAbs)) * 0.28;

        // Crisp metallic rim highlight along cut foil edge
        float rimBevel = smoothstep(-aa * 3.8 - 0.05, -0.005, dShape);
        vec3 metalShine = mix(faceCol * 1.25, vec3(1.00, 0.98, 0.90), 0.78);

        vec3 col = faceCol * tiltShade * gradLight;
        col = mix(col, metalShine, clamp(specBand * 0.65 + emboss * 0.32 + faceFlash, 0.0, 0.92));
        col = mix(col, vec3(1.00, 0.99, 0.94), rimBevel * 0.35);

        float shapeMask = 1.0 - smoothstep(-aa, aa, dShape);
        float alpha = clamp(shapeMask * vAlpha, 0.0, 1.0);
        if (alpha < 0.004) {
            discard;
        }
        fragColor = vec4(clamp(col * uBrightness, 0.0, 1.0), alpha);
        return;
    }

    // =========================================================================
    // 2. SOFT SLEIGH & GIFT MAGIC STARDUST TRAIL (vDepth < -0.5)
    // =========================================================================
    if (vDepth < -0.5) {
        float rSq = dot(p, p);
        if (rSq > 1.0) {
            discard;
        }
        float r = sqrt(rSq);
        float edgeFade = smoothstep(1.0, 0.12, r);

        // Subtle per-seed rotation so trail sparkles twinkle organically
        vec2 rp = rotVec(p, vSeed * 0.35);
        // Constant 45-degree rotation from rp without a second sin/cos pair.
        vec2 rp45 = vec2(rp.x - rp.y, rp.x + rp.y) * 0.70710678;

        float dStarMain = sdStar4(rp, 0.74, 0.13);
        float dStarSub  = sdStar4(rp45, 0.40, 0.08);

        // Soft feathered starlight rays + dreamy golden bloom
        float softMain  = max(aa * 2.8, 0.068);
        float softSub   = max(aa * 3.0, 0.078);
        float mainMask  = (1.0 - smoothstep(-softMain * 0.35, softMain, dStarMain)) * edgeFade;
        float mainBloom = exp(-max(dStarMain, 0.0) * 13.5) * 0.46 * edgeFade;
        float subMask   = (1.0 - smoothstep(-softSub * 0.35, softSub, dStarSub)) * edgeFade;

        float warmAura = exp(-rSq * 3.4) * edgeFade;
        float hotHeart = exp(-rSq * 11.0) * edgeFade;

        vec3 outRgb = vec3(0.0);
        float outA = 0.0;
        vec3 deepGold   = vec3(1.00, 0.76, 0.26);
        vec3 brightGold = vec3(1.00, 0.91, 0.58);
        vec3 starWhite  = vec3(1.00, 0.99, 0.92);

        blendOver(outRgb, outA, deepGold, clamp(warmAura * 0.72 + mainBloom * 0.38, 0.0, 0.84));
        blendOver(outRgb, outA, brightGold, clamp(subMask * 0.54, 0.0, 0.68));
        blendOver(outRgb, outA, mix(brightGold, starWhite, smoothstep(0.68, 0.06, r)), clamp(mainMask * 0.80, 0.0, 0.86));
        blendOver(outRgb, outA, starWhite, clamp(hotHeart * 0.82, 0.0, 0.88));

        float alpha = clamp(outA * vAlpha, 0.0, 1.0);
        if (alpha < 0.004) {
            discard;
        }
        fragColor = vec4(clamp(outRgb * uBrightness, 0.0, 1.0), alpha);
        return;
    }

    // =========================================================================
    // 3. TEXTURED SNOWFLAKE PATH (custom PNG or small built-in crystal sprites)
    // =========================================================================
    if (vUseSprite > 0.5) {
        // Sample per-sprite mipmapped array layer with trilinear filtering so thin arms do not snap along one axis.
        vec4 tex = texture(uSnowTex, vec3(vLocalUv, vLayer));
        float a = clamp(tex.a * 1.18, 0.0, 1.0) * vAlpha;
        if (a < 0.004) {
            discard;
        }
        // Unpremultiply after premultiplied-alpha mipmap filtering to prevent dark fringes.
        vec3 rgb = tex.rgb / max(tex.a, 1e-4);
        vec3 tint = mix(vec3(0.88, 0.94, 1.0), vec3(1.0), 0.70 + 0.30 * clamp(vDepth, 0.0, 1.0)) * uBrightness;
        fragColor = vec4(clamp(rgb * tint, 0.0, 1.0), a);
        return;
    }

    // =========================================================================
    // 4. SOFT MAGICAL "LIGHTUP" SNOWFLAKES & LUMINOUS BOKEH (vDepth >= -0.5)
    // =========================================================================
    float rSq = dot(p, p);
    if (rSq > 1.0) {
        discard;
    }
    float r = sqrt(rSq);
    float edgeFade = smoothstep(1.0, 0.24, r);
    float depthT = clamp(vDepth, 0.0, 1.0);

    // Subtle magical Christmas tint: mostly winter diamond-ice, with a gentle fairy-gold glow on ~30% of flakes
    float magicHue = fract(abs(vSeed) * 2.17);
    float warmKiss = smoothstep(0.66, 0.98, magicHue);
    vec3 snowCool  = mix(vec3(0.80, 0.92, 1.00), vec3(0.93, 0.97, 1.00), 0.45 + 0.55 * depthT);
    vec3 glowTint  = mix(vec3(0.76, 0.92, 1.00), vec3(1.00, 0.94, 0.78), warmKiss * 0.50);
    vec3 coreLight = mix(vec3(0.98, 0.995, 1.00), vec3(1.00, 0.98, 0.90), warmKiss * 0.65);

    // Extra-airy radial snow puff cushion
    float falloffExp = mix(3.7, 1.9, vSoftness);
    float puff = exp(-rSq * falloffExp) * edgeFade;

    // 4a. Soft Luminous Bokeh for background/out-of-focus flakes (~34% of flakes)
    if (vSoftness > 0.65) {
        float softT = clamp((vSoftness - 0.65) / 0.35, 0.0, 1.0);
        float bokehFade = smoothstep(1.0, 0.06, r);
        float outerMist = exp(-rSq * mix(2.5, 1.85, softT)) * bokehFade;
        float innerGlow = exp(-rSq * 5.0) * bokehFade * 0.34;
        float bokehAlpha = clamp((outerMist * 0.70 + innerGlow * 0.26) * vAlpha, 0.0, 0.90);
        if (bokehAlpha < 0.004) {
            discard;
        }
        vec3 bokehCol = mix(glowTint, coreLight, clamp(0.32 + 0.54 * exp(-rSq * 3.8) - 0.12 * softT, 0.0, 1.0));
        fragColor = vec4(clamp(bokehCol * uBrightness, 0.0, 1.0), bokehAlpha);
        return;
    }

    // 4b. Fluffy Snow Puff with a Gentle Hint of 6-Fold Starlight & "Lightup" Glow (zero atan)
    vec2 u = p / max(r, 1e-4);
    float rotA = vSeed * 0.43;
    float ca = cos(rotA);
    float sa = sin(rotA);
    float rx = u.x * ca - u.y * sa;
    float cos3 = rx * (4.0 * rx * rx - 3.0);
    float c2 = cos3 * cos3;

    // Subtle organic 6-fold softness (fluffy snow clump with just a whisper of crystal shimmer)
    float radialFade  = smoothstep(0.03, 0.20, r);
    float petalHint   = mix(1.0, mix(0.84, 1.0, c2), radialFade);
    // Cos powers rewritten as sqrt/multiply chains; 1.625 and 2.75 stay within
    // ~0.006 of 1.6 / 2.8 on [0,1] while avoiding two general pow() calls.
    float cSqrt = sqrt(c2);
    float cQuarter = sqrt(cSqrt);
    float cEighth = sqrt(cQuarter);
    float softArms    = c2 * cSqrt * cEighth * exp(-rSq * 3.4) * radialFade * edgeFade;
    float starShimmer = c2 * c2 * cSqrt * cQuarter * exp(-r * 3.8) * radialFade * edgeFade;

    // Softly blooming "lightup" heart so flakes catch holiday light without looking overly geometric
    float lightupBoost = mix(0.86, 1.08, 0.45 * depthT + 0.55 * fract(abs(vSeed) * 3.91));
    float heartGlow = exp(-rSq * 7.8) * edgeFade * lightupBoost;
    float hotPin    = exp(-rSq * 16.0) * edgeFade;

    float crystalMix = clamp((1.0 - vSoftness) * 0.45, 0.0, 0.45);
    float fluffyBase = puff * mix(1.0, petalHint, crystalMix * 0.55);
    float magicShape = max(fluffyBase * 0.94, fluffyBase * 0.72 + softArms * 0.28 + heartGlow * 0.62 + starShimmer * 0.18);
    float shape = mix(puff, magicShape, clamp(0.35 + crystalMix, 0.0, 0.85));

    float alpha = clamp(shape * vAlpha, 0.0, 1.0);
    if (alpha < 0.004) {
        discard;
    }

    // Smooth luminous transition: airy outer glow -> fluffy snow body -> soft warm/ice lightup heart
    float coreMix = clamp(heartGlow * 0.74 + softArms * 0.22 + starShimmer * 0.18, 0.0, 1.0);
    vec3 color = mix(glowTint, snowCool, smoothstep(0.05, 0.65, shape));
    color = mix(color, coreLight, coreMix);
    color = clamp(color + coreLight * (hotPin * 0.22 + starShimmer * 0.12) * lightupBoost, 0.0, 1.0);

    fragColor = vec4(clamp(color * uBrightness, 0.0, 1.0), alpha);
}