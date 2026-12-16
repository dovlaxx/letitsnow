#version 330 core

in vec2 vUv;

uniform int uHasTreeTex;
uniform int uRenderPass; // 0 = full procedural, 1 = bake static tree base, 2 = pre-baked base + dynamic ornaments/star, 3 = companion snowman
uniform int uUseAccent;
uniform vec3 uAccentColor;
uniform float uBrightness;
uniform float uWindBias;
uniform sampler2D uTreeTex;
uniform float uTime;
uniform float uTwinkleSpeed;

out vec4 fragColor;

// -----------------------------------------------------------------------------
// Math, Compositing & Signed Distance Field (SDF) Helpers
// -----------------------------------------------------------------------------

float hash21(vec2 p)
{
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

vec2 rotVec(vec2 v, float a)
{
    float c = cos(a);
    float s = sin(a);
    return vec2(v.x * c - v.y * s, v.x * s + v.y * c);
}

// Straight-alpha Porter-Duff "over" compositing (prevents dark AA fringes on transparent backgrounds)
void blendOver(inout vec3 dstRgb, inout float dstA, vec3 srcRgb, float srcA)
{
    float a = clamp(srcA, 0.0, 1.0);
    if (a <= 0.0001) return;
    float outA = a + dstA * (1.0 - a);
    if (outA > 0.0001) {
        dstRgb = (srcRgb * a + dstRgb * dstA * (1.0 - a)) / outA;
    }
    dstA = outA;
}

float sdRoundBox(vec2 p, vec2 b, float r)
{
    vec2 q = abs(p) - b + r;
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

vec2 sdTaperedCapsule(vec2 p, vec2 a, vec2 b, float r1, float r2)
{
    vec2 pa = p - a;
    vec2 ba = b - a;
    float h = clamp(dot(pa, ba) / max(1e-5, dot(ba, ba)), 0.0, 1.0);
    float r = mix(r1, r2, h);
    return vec2(length(pa - ba * h) - r, h);
}

// Exact Euclidean SDF for a 5-pointed star (apex pointing +Y)
float sdStar5(vec2 p, float r, float rf)
{
    const vec2 k1 = vec2(0.809016994375, -0.587785252292);
    const vec2 k2 = vec2(-k1.x, k1.y);
    p.x = abs(p.x);
    p -= 2.0 * max(dot(k1, p), 0.0) * k1;
    p -= 2.0 * max(dot(k2, p), 0.0) * k2;
    p.x = abs(p.x);
    p.y -= r;
    vec2 ba = rf * vec2(-k1.y, k1.x) - vec2(0.0, 1.0);
    float h = clamp(dot(p, ba) / dot(ba, ba), 0.0, r);
    return length(p - ba * h) * sign(p.y * ba.x - p.x * ba.y);
}

// Gradient-normalized Euclidean distance approximation for an axis-aligned ellipse
float sdEllipseApprox(vec2 p, vec2 ctr, vec2 rad)
{
    vec2 rel = (p - ctr) / rad;
    float k0 = length(rel);
    if (k0 < 1e-5) return -min(rad.x, rad.y);
    float k1 = length(rel / rad);
    return k0 * (k0 - 1.0) / max(k1, 1e-5);
}

float smin(float a, float b, float k)
{
    float h = clamp(0.5 + 0.5 * (b - a) / max(k, 1e-5), 0.0, 1.0);
    return mix(b, a, h) - k * h * (1.0 - h);
}

// -----------------------------------------------------------------------------
// Reusable Illustrated 2D Components
// -----------------------------------------------------------------------------

// Flat 2D front-facing illustrated Christmas gift box (fully anti-aliased SDFs)
void drawGift2D(vec2 p, vec2 baseCtr, float w, float h,
                vec3 paperCol, vec3 ribbonCol, int patternMode, float aa, inout vec3 rgb, inout float alpha)
{
    float halfW = w * 0.5;
    float lidHalfW = halfW + 0.0055;
    float lidH = h * 0.25;
    float yBot = baseCtr.y;
    float yTop = baseCtr.y - h;
    float yLidBot = yTop + lidH;

    if (abs(p.x - baseCtr.x) > lidHalfW + 0.040 || p.y < yTop - 0.045 || p.y > yBot + 0.015) {
        return;
    }

    float dx = p.x - baseCtr.x;

    // 1. Main flat 2D box body (crisp slightly-rounded vector corners)
    float bodyH = (yBot - yLidBot) * 0.5;
    float bodyCy = yLidBot + bodyH;
    float dBody = sdRoundBox(vec2(dx, p.y - bodyCy), vec2(halfW, bodyH), 0.0032);
    float bodyMask = 1.0 - smoothstep(-aa, aa, dBody);
    if (bodyMask > 0.001) {
        float u = clamp((dx + halfW) / max(0.001, w), 0.0, 1.0);
        float v = clamp((p.y - yTop) / max(0.001, h), 0.0, 1.0);
        vec3 col = paperCol * mix(1.05, 0.91, u);

        if (patternMode == 1) {
            float st = smoothstep(0.35, 0.62, sin((u * 4.0 + v * 2.6) * 6.2831853));
            col = mix(col, col * 1.18 + vec3(0.03), st * 0.45);
        } else if (patternMode == 2) {
            vec2 cell = fract(vec2(u * 4.5, v * 3.5)) - 0.5;
            float dotM = 1.0 - smoothstep(0.15, 0.27, length(cell));
            col = mix(col, mix(col, vec3(0.95, 0.98, 1.0), 0.55), dotM);
        }

        // Smooth drop shadow directly under lid overhang
        float lidShadow = 1.0 - smoothstep(0.0055, 0.0095, p.y - yLidBot);
        col *= mix(1.0, 0.72, lidShadow);

        // Smooth anti-aliased vertical & horizontal satin ribbon
        float ribHalfW = w * 0.095;
        float ribHalfH = h * 0.095;
        float ribCy = yLidBot + (yBot - yLidBot) * 0.46;
        float rV = 1.0 - smoothstep(ribHalfW - aa, ribHalfW + aa, abs(dx));
        float rH = 1.0 - smoothstep(ribHalfH - aa, ribHalfH + aa, abs(p.y - ribCy));
        float rM = max(rV, rH);
        if (rM > 0.001) {
            float sheen = (rV >= rH)
                ? (0.90 + 0.16 * (1.0 - clamp(abs(dx) / max(0.001, ribHalfW), 0.0, 1.0)))
                : (0.90 + 0.16 * (1.0 - clamp(abs(p.y - ribCy) / max(0.001, ribHalfH), 0.0, 1.0)));
            col = mix(col, clamp(ribbonCol * sheen, 0.0, 1.0), rM);
        }

        blendOver(rgb, alpha, clamp(col, 0.0, 1.0), bodyMask * 0.995);
    }

    // 2. Slightly wider flat 2D lid cap
    float lidHalfH = lidH * 0.5;
    float lidCy = yTop + lidHalfH;
    float dLid = sdRoundBox(vec2(dx, p.y - lidCy), vec2(lidHalfW, lidHalfH), 0.0032);
    float lidMask = 1.0 - smoothstep(-aa, aa, dLid);
    if (lidMask > 0.001) {
        float u = clamp((dx + lidHalfW) / max(0.001, lidHalfW * 2.0), 0.0, 1.0);
        vec3 col = paperCol * mix(1.12, 0.99, u);
        float topHi = 1.0 - smoothstep(0.0022, 0.0052, p.y - yTop);
        col = mix(col, vec3(1.0), topHi * 0.16);

        float ribHalfW = w * 0.095;
        float rV = 1.0 - smoothstep(ribHalfW - aa, ribHalfW + aa, abs(dx));
        if (rV > 0.001) {
            col = mix(col, clamp(ribbonCol * 1.05, 0.0, 1.0), rV);
        }
        blendOver(rgb, alpha, clamp(col, 0.0, 1.0), lidMask * 0.995);
    }

    // 3. Cute flat 2D twin-loop bow + center knot resting cleanly on top of lid
    float bowSc = clamp(w * 7.2, 0.55, 1.15);
    vec2 bp = (p - vec2(baseCtr.x, yTop - 0.007 * bowSc)) / bowSc;
    float aaBow = aa / bowSc;
    if (abs(bp.x) < 0.038 && abs(bp.y) < 0.024) {
        float ax = abs(bp.x);
        vec2 lp = vec2(ax - 0.013, bp.y + 0.15 * ax);
        float dLoop = sdEllipseApprox(lp, vec2(0.0), vec2(0.014, 0.0085));
        float lMask = 1.0 - smoothstep(-aaBow, aaBow, dLoop);
        if (lMask > 0.001) {
            float ld = length(vec2(lp.x / 0.014, lp.y / 0.0085));
            float innerHole = 1.0 - smoothstep(0.22, 0.50, ld);
            vec3 loopCol = mix(ribbonCol * 1.03, ribbonCol * 0.72, innerHole * 0.55);
            blendOver(rgb, alpha, clamp(loopCol, 0.0, 1.0), lMask * 0.995);
        }
        float dKnot = sdEllipseApprox(bp, vec2(0.0), vec2(0.0062, 0.0055));
        float kMask = 1.0 - smoothstep(-aaBow, aaBow, dKnot);
        if (kMask > 0.001) {
            blendOver(rgb, alpha, clamp(ribbonCol * 1.12, 0.0, 1.0), kMask * 0.995);
        }
    }
}

// 2-leaf holly sprig + 3 glossy berries (smooth AA)
void drawHollySprig(vec2 p, vec2 c, float sc, float aa, inout vec3 rgb, inout float alpha)
{
    vec2 h = (p - c) / sc;
    float aaH = aa / sc;
    if (abs(h.x) > 0.046 || abs(h.y) > 0.034) {
        return;
    }
    for (int side = -1; side <= 1; side += 2) {
        vec2 lp = rotVec(h - vec2(float(side) * 0.015, 0.002), float(side) * 0.34);
        float scallop = 0.08 * sin(lp.x * 240.0);
        float dLeaf = sdEllipseApprox(lp, vec2(0.0), vec2(0.0175, 0.0082 + scallop * 0.0026));
        float lMask = 1.0 - smoothstep(-aaH, aaH, dLeaf);
        if (lMask > 0.001) {
            float vein = 1.0 - smoothstep(0.0, 0.0024, abs(lp.y));
            vec3 leafCol = mix(vec3(0.035, 0.24, 0.085), vec3(0.13, 0.46, 0.17), smoothstep(0.007, -0.007, lp.y));
            leafCol += vec3(0.07, 0.14, 0.05) * vein;
            blendOver(rgb, alpha, clamp(leafCol, 0.0, 1.0), lMask * 0.99);
        }
    }
    vec2 bOff[3] = vec2[3](vec2(-0.0066, 0.0040), vec2(0.0066, 0.0040), vec2(0.0, -0.0046));
    for (int i = 0; i < 3; ++i) {
        vec2 bd = h - bOff[i];
        float r = length(bd);
        float bMask = 1.0 - smoothstep(0.0058 - aaH, 0.0058 + aaH, r);
        if (bMask > 0.001) {
            float shade = clamp(1.0 - r * 75.0, 0.35, 1.0);
            float spec = 1.0 - smoothstep(0.001, 0.0032, length(bd - vec2(-0.0018, -0.0020)));
            vec3 berryCol = mix(vec3(0.48, 0.02, 0.05), vec3(0.95, 0.10, 0.14), shade) + vec3(0.92) * spec * 0.72;
            blendOver(rgb, alpha, clamp(berryCol, 0.0, 1.0), bMask * 0.995);
        }
    }
}

// Knitted winter mitten with fluffy cream wool cuff & properly oriented thumb (smooth AA)
void drawMitten(vec2 p, vec2 wrist, vec2 dir, vec2 upPerp, vec3 knitCol, float aa, inout vec3 rgb, inout float alpha)
{
    vec2 rel = p - wrist;
    vec2 m = vec2(dot(rel, dir), dot(rel, upPerp));
    if (m.x < -0.028 || m.x > 0.090 || abs(m.y) > 0.058) {
        return;
    }

    float dPalm = sdEllipseApprox(m, vec2(0.036, -0.002), vec2(0.034, 0.024));
    vec2 thA = vec2(0.018, 0.010);
    vec2 thB = vec2(0.038, 0.030);
    float dThumb = sdTaperedCapsule(m, thA, thB, 0.0115, 0.0095).x;
    float dCuff = sdEllipseApprox(m, vec2(0.003, -0.001), vec2(0.012, 0.022));

    float dBody = min(dPalm, dThumb);
    float bodyMask = 1.0 - smoothstep(-aa, aa, dBody);
    if (bodyMask > 0.001) {
        float palmMask = 1.0 - smoothstep(-aa, aa, dPalm);
        float lightY = clamp(0.66 + m.y * 12.0, 0.38, 1.10);
        float lightX = clamp(0.96 - (m.x - 0.032) * 3.8, 0.75, 1.06);
        float knitTex = 0.94 + 0.06 * sin(m.x * 240.0) * cos(m.y * 240.0);
        float thumbCrease = 1.0 - 0.18 * (1.0 - smoothstep(0.002, 0.010, abs(dThumb))) * palmMask;
        vec3 mCol = knitCol * lightY * lightX * knitTex * thumbCrease;
        float palmNorm = length((m - vec2(0.036, -0.002)) / vec2(0.034, 0.024));
        float rim = smoothstep(0.60, 0.98, palmNorm) * smoothstep(-0.01, 0.022, m.y);
        mCol += vec3(0.14, 0.12, 0.12) * rim;
        blendOver(rgb, alpha, clamp(mCol, 0.0, 1.0), bodyMask * 0.995);
    }

    float cuffMask = 1.0 - smoothstep(-aa, aa, dCuff);
    if (cuffMask > 0.001) {
        float woolFluff = 0.94 + 0.06 * sin(m.y * 260.0 + m.x * 150.0);
        float cuffShade = mix(0.80, 1.02, smoothstep(-0.022, 0.018, m.y));
        vec3 cuffCol = vec3(0.97, 0.96, 0.94) * cuffShade * woolFluff;
        blendOver(rgb, alpha, clamp(cuffCol, 0.0, 1.0), cuffMask * 0.995);
    }
}

// Crisp 2D illustrated glass bauble with gold cap, crescent shading & curved highlight (smooth AA)
void drawBauble2D(vec2 p, vec2 ctr, float rad, vec3 col, bool hasBand, float glintBoost, float aa,
                  inout vec3 rgb, inout float alpha)
{
    vec2 d = p - ctr;
    if (abs(d.x) > rad * 1.50 || abs(d.y) > rad * 1.60) {
        return;
    }

    // Soft 2D contact shadow on foliage behind bauble
    float shD = length((d - vec2(0.0025, 0.0035)) / (rad * 1.08));
    if (shD < 1.0 && alpha > 0.25) {
        rgb *= mix(1.0, 0.64, (1.0 - smoothstep(0.50, 1.0, shD)) * 0.52);
    }

    // Smooth anti-aliased gold crown cap
    vec2 capP = d - vec2(0.0, -rad * 1.02);
    float dCap = sdRoundBox(capP, vec2(rad * 0.28, rad * 0.19), 0.0016);
    float capMask = 1.0 - smoothstep(-aa, aa, dCap);
    if (capMask > 0.001) {
        float capShade = 0.78 + 0.28 * cos(clamp(capP.x / max(0.001, rad * 0.28), -1.0, 1.0) * 1.3);
        blendOver(rgb, alpha, vec3(0.92, 0.74, 0.26) * capShade, capMask * 0.995);
    }

    float dist = length(d) - rad;
    float mask = 1.0 - smoothstep(-aa, aa, dist);
    if (mask > 0.001) {
        vec2 rel = d / rad;
        vec3 base = col;
        if (hasBand) {
            float bandW = 0.18;
            float aaRel = aa / rad;
            float band = 1.0 - smoothstep(bandW - aaRel, bandW + aaRel, abs(rel.y));
            base = mix(base, vec3(0.99, 0.86, 0.38), band * 0.82);
        }

        // Clean 2D illustrated crescent shading
        float cres = smoothstep(-0.35, 0.65, dot(rel, normalize(vec2(0.62, 0.78))));
        vec3 bCol = mix(base * 1.06, base * 0.56, cres);

        // Crisp smooth curved white specular highlight in upper-left
        float spec = 1.0 - smoothstep(0.16, 0.32, length((rel - vec2(-0.32, -0.32)) * vec2(1.15, 0.85)));
        float specDot = 1.0 - smoothstep(0.07, 0.17, length(rel - vec2(-0.14, -0.48)));
        bCol = mix(bCol, vec3(1.0, 0.99, 0.97), clamp(spec * (0.78 + 0.16 * glintBoost) + specDot * 0.55, 0.0, 0.94));

        blendOver(rgb, alpha, clamp(bCol, 0.0, 1.0), mask * 0.995);
    }
}

void main()
{
    // Uniform, branch-free screen-space pixel width for silky-smooth anti-aliasing at any zoom/FBO size
    float pxSize = max(length(vec2(dFdx(vUv.x), dFdy(vUv.x))),
                       length(vec2(dFdx(vUv.y), dFdy(vUv.y))));
    float aa = clamp(pxSize * 1.15, 0.0012, 0.0055);

    // =========================================================================
    // PASS 3: COMPANION SNOWMAN (FULLY ANTI-ALIASED + FLAT 2D GIFT)
    // =========================================================================
    if (uRenderPass == 3) {
        vec2 p = vec2(vUv.x - 0.5, vUv.y);
        vec3 col = vec3(0.0);
        float a = 0.0;

        float windMag = abs(uWindBias);
        float sway = clamp(uWindBias * 0.0012, -0.06, 0.06)
                   + (0.015 + clamp(windMag * 0.00025, 0.0, 0.025))
                     * sin(uTime * 2.4);

        // 1. Smoothly anti-aliased 2D drifted snowbank under snowman & flat 2D gift
        vec2 baseCtr = vec2(0.02, 0.955);
        vec2 baseRad = vec2(0.43, 0.060);
        float baseWave = 0.0040 * sin(p.x * 20.0 + 0.6) + 0.0020 * cos(p.x * 42.0);
        float dBase = sdEllipseApprox(vec2(p.x, p.y + baseWave), baseCtr, baseRad);
        float bEdge = 1.0 - smoothstep(-aa, aa, dBase);
        if (bEdge > 0.001) {
            float baseRelY = (p.y - baseCtr.y) / baseRad.y;
            float crest = clamp((-baseRelY + 0.65) * 0.72, 0.0, 1.0);
            vec3 driftSnow = mix(vec3(0.76, 0.87, 0.97), vec3(0.985, 0.992, 1.0), smoothstep(0.05, 0.85, crest));
            blendOver(col, a, driftSnow, bEdge * 0.99);
        }

        // 2. Articulated wooden twig arms (pure isotropic p-space)
        float waveCycle = fract(uTime * 0.14 + 0.20);
        float waveEnv = smoothstep(0.0, 0.14, waveCycle) * (1.0 - smoothstep(0.42, 0.58, waveCycle));
        float foreWave = waveEnv * (0.28 * sin(uTime * 6.0));
        float gentleBob = 0.04 * sin(uTime * 1.9);

        vec2 shL = vec2(-0.148, 0.515);
        vec2 elL = shL + rotVec(vec2(-0.085, -0.015), gentleBob * 0.6);
        vec2 wrL = elL + rotVec(vec2(-0.072, -0.062), foreWave);

        vec2 shR = vec2(0.142, 0.520);
        vec2 elR = shR + rotVec(vec2(0.082, 0.018), -gentleBob * 0.5);
        vec2 wrR = elR + rotVec(vec2(0.070, -0.042), -gentleBob * 0.8);

        // Far-side (right) arm behind torso
        vec2 dUpperR = sdTaperedCapsule(p, shR, elR, 0.013, 0.010);
        vec2 dForeR  = sdTaperedCapsule(p, elR, wrR, 0.010, 0.008);
        float dArmR  = min(dUpperR.x, dForeR.x);
        float mArmR  = 1.0 - smoothstep(-aa, aa, dArmR);
        if (mArmR > 0.001) {
            float bark = 0.86 + 0.14 * sin(p.x * 130.0 + p.y * 95.0);
            blendOver(col, a, vec3(0.38, 0.22, 0.11) * bark, mArmR * 0.995);
        }

        // 3. Smoothly anti-aliased shaded snowballs
        vec2 cBot  = vec2( 0.004, 0.778);
        vec2 cMid  = vec2( 0.000, 0.522);
        vec2 cHead = vec2(-0.004, 0.302);

        for (int k = 0; k < 3; ++k) {
            vec2 ctr = (k == 0) ? cBot : ((k == 1) ? cMid : cHead);
            vec2 rad = (k == 0) ? vec2(0.268, 0.198) : ((k == 1) ? vec2(0.188, 0.158) : vec2(0.134, 0.128));
            float dBall = sdEllipseApprox(p, ctr, rad);
            float edge = 1.0 - smoothstep(-aa, aa, dBall);
            if (edge > 0.001) {
                vec2 rel = (p - ctr) / rad;
                vec2 nxy = clamp(rel * 0.86, vec2(-0.96), vec2(0.96));
                float nz = sqrt(max(0.08, 1.0 - dot(nxy, nxy)));
                vec3 norm = normalize(vec3(nxy, nz));
                float key = max(0.0, dot(norm, normalize(vec3(-0.56, -0.48, 0.67))));

                float ao = 1.0;
                if (k == 0) {
                    float underMid = length((p - vec2(0.002, 0.650)) / vec2(0.175, 0.055));
                    ao *= mix(0.78, 1.0, smoothstep(0.30, 1.0, underMid));
                } else if (k == 1) {
                    ao *= mix(0.80, 1.0, smoothstep(0.415, 0.480, p.y));
                } else {
                    ao *= mix(0.82, 1.0, smoothstep(0.195, 0.238, p.y));
                }

                vec3 snowHi     = vec3(0.992, 0.996, 1.000);
                vec3 snowShadow = vec3(0.74,  0.85,  0.97);
                vec3 snowCol = mix(snowShadow, snowHi, 0.38 + 0.62 * key) * ao;
                blendOver(col, a, clamp(snowCol, 0.0, 1.0), edge * 0.995);
            }
        }

        // Near-side (left) articulated wooden arm
        vec2 dUpperL = sdTaperedCapsule(p, shL, elL, 0.0135, 0.0105);
        vec2 dForeL  = sdTaperedCapsule(p, elL, wrL, 0.0105, 0.0085);
        float dArmL  = min(dUpperL.x, dForeL.x);
        float mArmL  = 1.0 - smoothstep(-aa, aa, dArmL);
        if (mArmL > 0.001) {
            float bark = 0.86 + 0.14 * sin(p.x * 130.0 + p.y * 95.0);
            blendOver(col, a, vec3(0.42, 0.25, 0.13) * bark, mArmL * 0.995);
        }

        // Knitted mittens on both wrists
        vec3 knitCol = (uUseAccent == 1) ? mix(vec3(0.86, 0.14, 0.20), uAccentColor, 0.65)
                                         : vec3(0.88, 0.14, 0.20);
        vec2 dirL = normalize(wrL - elL);
        vec2 upL  = vec2(dirL.y, -dirL.x);
        if (upL.y > 0.0) upL = -upL;
        drawMitten(p, wrL, dirL, upL, knitCol, aa, col, a);

        vec2 dirR = normalize(wrR - elR);
        vec2 upR  = vec2(-dirR.y, dirR.x);
        if (upR.y > 0.0) upR = -upR;
        drawMitten(p, wrR, dirR, upR, knitCol, aa, col, a);

        // 4. Rosy winter cheeks
        float cL = length((p - vec2(-0.076, 0.318)) / vec2(0.022, 0.016));
        float cR = length((p - vec2( 0.044, 0.320)) / vec2(0.025, 0.016));
        float blush = max(1.0 - smoothstep(0.22, 1.0, cL), 1.0 - smoothstep(0.22, 1.0, cR));
        if (blush > 0.01 && a > 0.3) {
            col = mix(col, vec3(0.97, 0.50, 0.58), blush * 0.52);
        }

        // 5. Smoothly anti-aliased striped knit scarf + fluttering fringed tail
        vec3 scarfBase  = knitCol;
        vec3 scarfCream = vec3(0.97, 0.95, 0.88);
        vec3 scarfGold  = vec3(0.96, 0.82, 0.32);

        // Scarf tail first so neck wrap sits cleanly on top (kept inside chest silhouette, clear of right arm)
        vec2 tailOrigin = vec2(0.042, 0.422);
        vec2 tp = p - tailOrigin;
        float liftAngle = 0.92 - clamp(windMag * 0.0020, 0.0, 0.24) + sway * 0.65;
        vec2 tr = rotVec(tp, -liftAngle);
        float tailLen = 0.165;
        float tailAlong = tr.x;
        float tipBend = sin(uTime * 2.8 - tailAlong * 15.0)
                      * (0.003 + clamp(windMag * 0.00008, 0.0, 0.007))
                      * smoothstep(0.03, tailLen, tailAlong);
        float tailPerp = tr.y + tipBend;
        float dTailBox = sdRoundBox(vec2(tailAlong - tailLen * 0.5, tailPerp), vec2(tailLen * 0.5, 0.020), 0.004);
        float tailMask = 1.0 - smoothstep(-aa, aa, dTailBox);
        if (tailMask > 0.001) {
            float fringeMask = 1.0;
            if (tailAlong > tailLen - 0.030) {
                float strand = abs(fract(tailPerp * 95.0) - 0.5);
                fringeMask = 1.0 - smoothstep(0.18, 0.42, strand);
            }
            float stripe = smoothstep(-0.18, 0.18, sin(tailAlong * 105.0));
            vec3 tCol = mix(scarfBase * 0.92, scarfCream * 0.94, stripe * 0.52);
            if (tailAlong > tailLen - 0.030) {
                tCol = mix(scarfCream, scarfGold, 0.38);
            }
            blendOver(col, a, tCol, tailMask * fringeMask);
        }

        // Neck scarf band (smooth rounded SDF)
        float neckY = 0.414 + 0.011 * cos(p.x * 11.0);
        float dNeck = sdRoundBox(vec2(p.x, p.y - neckY), vec2(0.138, 0.031), 0.012);
        float neckMask = 1.0 - smoothstep(-aa, aa, dNeck);
        if (neckMask > 0.001) {
            float xNorm = clamp(p.x / 0.138, -1.0, 1.0);
            float cyl = 0.76 + 0.28 * cos((xNorm + 0.12) * 1.25);
            float stripe = smoothstep(-0.22, 0.22, sin(p.x * 118.0));
            float goldLine = 1.0 - smoothstep(0.0022, 0.0052, abs(abs(p.y - neckY) - 0.021));
            vec3 sCol = mix(scarfBase, scarfCream, stripe * 0.45);
            sCol = mix(sCol, scarfGold, goldLine * 0.72);
            blendOver(col, a, clamp(sCol * cyl, 0.0, 1.0), neckMask * 0.995);
        }

        // 6. Smoothly anti-aliased tilted top hat with ribbon band, buckle, snow cap & holly sprig
        float hatWindTilt = clamp(uWindBias * 0.00032, -0.028, 0.028);
        vec2 hp = rotVec(p - vec2(-0.002, 0.186), -0.075 + hatWindTilt);

        // Hat crown (rounded box SDF in rotated hat coordinates)
        float dCrown = sdRoundBox(hp - vec2(0.0, -0.070), vec2(0.092, 0.060), 0.006);
        float crownMask = 1.0 - smoothstep(-aa, aa, dCrown);
        if (crownMask > 0.001) {
            float crownShade = smoothstep(0.09, -0.065, hp.x);
            vec3 hatCol = mix(vec3(0.11, 0.12, 0.17), vec3(0.26, 0.28, 0.35), crownShade);

            // Smooth ribbon band along lower crown
            float bandMask = smoothstep(-0.040 - aa, -0.040 + aa, hp.y);
            vec3 bandCol = scarfBase * (0.86 + 0.22 * crownShade);
            hatCol = mix(hatCol, bandCol, bandMask);

            // Smooth gold buckle frame on ribbon
            vec2 bkP = hp - vec2(-0.010, -0.0255);
            float dBkOuter = sdRoundBox(bkP, vec2(0.020, 0.0125), 0.0022);
            float dBkInner = sdRoundBox(bkP, vec2(0.013, 0.0070), 0.0012);
            float bkMask = (1.0 - smoothstep(-aa, aa, dBkOuter)) * smoothstep(-aa, aa, dBkInner);
            vec3 goldBk = mix(vec3(0.86, 0.64, 0.18), vec3(1.0, 0.93, 0.56), smoothstep(0.02, -0.02, hp.x));
            hatCol = mix(hatCol, goldBk, bkMask);

            // Smooth snow dusting resting on top of crown
            float snowLine = -0.110 + 0.005 * sin(hp.x * 42.0 + 0.6);
            float capSnow = 1.0 - smoothstep(snowLine - aa * 1.4, snowLine + aa * 1.4, hp.y);
            vec3 capCol = mix(vec3(0.84, 0.91, 0.99), vec3(0.99, 0.996, 1.0), smoothstep(snowLine, -0.130, hp.y));
            hatCol = mix(hatCol, capCol, capSnow);

            blendOver(col, a, hatCol, crownMask * 0.995);
        }

        // Hat brim (smooth rounded pill SDF)
        float dBrim = sdRoundBox(hp - vec2(0.0, 0.003), vec2(0.152, 0.0145), 0.0085);
        float brimMask = 1.0 - smoothstep(-aa, aa, dBrim);
        if (brimMask > 0.001) {
            float brimShade = smoothstep(0.15, -0.11, hp.x);
            vec3 brimCol = mix(vec3(0.10, 0.11, 0.15), vec3(0.24, 0.26, 0.33), brimShade);
            float brimSnow = smoothstep(0.002, -0.010, hp.y) * smoothstep(0.072, 0.108, abs(hp.x));
            brimCol = mix(brimCol, vec3(0.95, 0.98, 1.0), brimSnow * 0.85);
            blendOver(col, a, brimCol, brimMask * 0.995);
        }

        drawHollySprig(hp, vec2(0.068, -0.025), 1.05, aa, col, a);

        // 7. Smoothly anti-aliased coal eyes with catchlights, smile & 3 buttons
        vec2 eyeL = vec2(-0.056, 0.275);
        vec2 eyeR = vec2( 0.024, 0.276);
        float e1 = length(p - eyeL);
        float e2 = length(p - eyeR);
        float b1 = length(p - vec2(-0.016, 0.492));
        float b2 = length(p - vec2(-0.022, 0.568));
        float b3 = length(p - vec2(-0.018, 0.646));
        float smileMin = 1.0;
        for (int s = -2; s <= 2; ++s) {
            float sx = -0.018 + float(s) * 0.0132;
            float sy = 0.340 - float(s * s) * 0.0024;
            smileMin = min(smileMin, length(p - vec2(sx, sy)));
        }
        float dMainCoal = min(min(e1, e2), min(b1, min(b2, b3))) - 0.0145;
        float dSmile = smileMin - 0.0062;
        float cMask = 1.0 - smoothstep(-aa, aa, min(dMainCoal, dSmile));
        if (cMask > 0.001) {
            blendOver(col, a, vec3(0.09, 0.10, 0.13), cMask * 0.995);
        }
        float g1 = min(length(p - (eyeL + vec2(-0.0042, -0.0045))), length(p - (eyeR + vec2(-0.0042, -0.0045)))) - 0.0042;
        float g2 = min(length(p - (eyeL + vec2( 0.0038,  0.0038))), length(p - (eyeR + vec2( 0.0038,  0.0038)))) - 0.0022;
        float gm1 = 1.0 - smoothstep(-aa, aa, g1);
        float gm2 = 1.0 - smoothstep(-aa, aa, g2);
        if (gm1 > 0.001) col = mix(col, vec3(0.99, 0.995, 1.0), gm1);
        if (gm2 > 0.001) col = mix(col, vec3(0.85, 0.92, 1.0), gm2 * 0.78);

        // 8. Tapered carrot nose (smooth AA)
        vec2 nBase = vec2(-0.020, 0.304);
        vec2 nTip  = vec2(-0.116, 0.312);
        vec2 nCap = sdTaperedCapsule(p, nBase, nTip, 0.0145, 0.0032);
        float nMask = 1.0 - smoothstep(-aa, aa, nCap.x);
        if (nMask > 0.001) {
            float ny = (p.y - mix(nBase.y, nTip.y, nCap.y)) / max(0.004, mix(0.0145, 0.0032, nCap.y));
            float shade = 0.78 + 0.28 * smoothstep(0.9, -0.9, ny);
            blendOver(col, a, clamp(vec3(0.98, 0.48, 0.12) * shade, 0.0, 1.0), nMask * 0.995);
        }

        // 9. Flat 2D front-facing green gift box next to snowman
        float smShad = length((p - vec2(0.300, 0.958)) / vec2(0.068, 0.014));
        if (smShad < 1.0 && a > 0.2) {
            col = mix(col, vec3(0.62, 0.75, 0.90), (1.0 - smoothstep(0.30, 1.0, smShad)) * 0.45);
        }
        drawGift2D(p, vec2(0.300, 0.954), 0.098, 0.070,
                   vec3(0.13, 0.60, 0.31), vec3(0.99, 0.85, 0.28), 0, aa, col, a);

        if (a < 0.004) {
            discard;
        }
        fragColor = vec4(col * uBrightness, a);
        return;
    }

    // =========================================================================
    // PASSES 0, 1, 2: CRISP 2D ILLUSTRATED 5-TIER CHRISTMAS TREE + FRESH SNOW
    // =========================================================================
    vec2 bentUv = vUv;
    if (uRenderPass != 1) {
        float hFrac = clamp((0.92 - vUv.y) / 0.85, 0.0, 1.0);
        float windNorm = uWindBias / 85.0;
        float windLean = (windNorm / (1.0 + 0.45 * abs(windNorm))) * 0.048;
        float gentleSway = sin(uTime * 1.45) * clamp(abs(uWindBias) * 0.00009, 0.0, 0.007);
        bentUv.x -= (windLean + gentleSway) * (hFrac * hFrac);
        if (bentUv.x < 0.0 || bentUv.x > 1.0) {
            discard;
        }
    }

    if (uHasTreeTex == 1) {
        vec4 tex = texture(uTreeTex, bentUv);
        if (tex.a < 0.004) {
            discard;
        }
        fragColor = vec4(tex.rgb * uBrightness, tex.a);
        return;
    }

    vec2 p = vec2(bentUv.x - 0.5, bentUv.y);
    vec3 outRgb = vec3(0.0);
    float outAlpha = 0.0;

    if (uRenderPass == 2) {
        vec4 baked = texture(uTreeTex, vec2(bentUv.x, 1.0 - bentUv.y));
        outAlpha = baked.a;
        outRgb = (baked.a > 0.002) ? clamp(baked.rgb / baked.a, 0.0, 1.0) : vec3(0.0);
    } else {
        // 1. Clean flat 2D cedar trunk (smooth AA SDF box)
        float dTrunk = sdRoundBox(p - vec2(0.0, 0.868), vec2(0.062, 0.088), 0.004);
        float trunkMask = 1.0 - smoothstep(-aa, aa, dTrunk);
        if (trunkMask > 0.001) {
            float u = clamp((p.x + 0.062) / 0.124, 0.0, 1.0);
            float grain = 0.92 + 0.08 * sin(p.x * 165.0);
            vec3 trunkCol = mix(vec3(0.42, 0.24, 0.12), vec3(0.26, 0.14, 0.07), smoothstep(0.15, 0.92, u)) * grain;
            float topShadow = smoothstep(0.79, 0.865, p.y);
            trunkCol *= mix(0.56, 1.0, topShadow);
            blendOver(outRgb, outAlpha, trunkCol, trunkMask * 0.995);
        }

        // 2. 5 Bold, Crisp 2D Vector-Illustrated Spruce Tiers with Exact Slope-Corrected AA & Light Snow
        float tTopY[5]  = float[5](0.585, 0.455, 0.335, 0.220, 0.100);
        float tBotY[5]  = float[5](0.835, 0.695, 0.560, 0.430, 0.305);
        float tHalfW[5] = float[5](0.435, 0.365, 0.295, 0.225, 0.152);
        float tLobes[5] = float[5](4.0,   4.0,   3.0,   3.0,   2.0);

        bool insideFoliage = false;

        for (int t = 0; t < 5; ++t) {
            float topY = tTopY[t];
            float botY = tBotY[t];
            float halfW = tHalfW[t];
            float lobes = tLobes[t];

            if (p.y < topY - 0.018 || p.y > botY + 0.045 || abs(p.x) > halfW + 0.035) {
                continue;
            }

            float ax = clamp(abs(p.x) / halfW, 0.0, 1.25);

            // Conical 2D storybook perspective: center sits lower (+0.022), outer corners lift perkily UPWARD (-0.032)
            float archLift = 0.022 * (1.0 - ax * ax) - 0.032 * pow(max(ax, 0.0001), 2.1);

            // Crisp symmetric scalloped evergreen boughs (finite derivative everywhere for silky-smooth AA)
            float lobePhase = fract(ax * lobes);
            float scallopArch = sin(lobePhase * 3.14159265);
            float scallopDepth = mix(0.019, 0.012, float(t) / 4.0) * (1.0 - 0.18 * ax);
            float lowerEdgeY = botY + archLift - scallopDepth * scallopArch;

            // Analytic gradient normalization for bottom scallop curve -> exact Euclidean distance
            float dArch_dax = -0.044 * ax - 0.032 * 2.1 * pow(max(ax, 0.0001), 1.1);
            float dScal_dax = -scallopDepth * lobes * 3.14159265 * cos(lobePhase * 3.14159265);
            float dBot_dx   = (dArch_dax + dScal_dax) / halfW;
            float dBotEuclid = (p.y - lowerEdgeY) / sqrt(1.0 + dBot_dx * dBot_dx);

            // Sleek concave outer slope flaring crisply outward to perkily upward-lifted corner tips
            float ySpan = max(0.01, (botY - 0.032) - topY);
            float relYRaw = clamp((p.y - topY) / ySpan, 0.0, 1.18);
            float allowedW = halfW * pow(max(relYRaw, 0.0001), 1.18);

            // Analytic gradient normalization for outer slope -> exact Euclidean distance
            float dW_dy = (halfW * 1.18 * pow(max(relYRaw, 0.005), 0.18)) / ySpan;
            float dSideEuclid = (abs(p.x) - allowedW) / sqrt(1.0 + dW_dy * dW_dy);
            float dTopEuclid = topY - p.y;

            // Crisp graphic 2D drop-shadow band cast by this tier onto the tier below it
            if (outAlpha > 0.25 && dBotEuclid > -aa && dBotEuclid < 0.022 && dSideEuclid < 0.008) {
                float shMask = smoothstep(-aa, aa * 2.0, dBotEuclid)
                             * (1.0 - smoothstep(0.011, 0.022, dBotEuclid))
                             * (1.0 - smoothstep(-0.004, 0.006, dSideEuclid));
                outRgb *= mix(1.0, 0.62, shMask * 0.80);
            }

            // Combined silky-smooth anti-aliased tier coverage
            float mTop  = 1.0 - smoothstep(-aa, aa, dTopEuclid);
            float mSide = 1.0 - smoothstep(-aa, aa, dSideEuclid);
            float mBot  = 1.0 - smoothstep(-aa, aa, dBotEuclid);
            float edge  = mTop * mSide * mBot;

            if (edge > 0.001) {
                float relY = clamp((p.y - topY) / max(0.01, lowerEdgeY - topY), 0.0, 1.0);
                float xNorm = clamp(p.x / halfW, -1.0, 1.0);

                // Clean 2D graphic pine shading (zero noisy static)
                vec3 deepPine   = vec3(0.04, 0.24, 0.15);
                vec3 midGreen   = vec3(0.08, 0.44, 0.22);
                vec3 brightPine = vec3(0.18, 0.60, 0.28);

                float lightDir = smoothstep(0.75, -0.75, xNorm * 0.85 + (relY - 0.35) * 0.45);
                vec3 treeCol = mix(deepPine, midGreen, 0.35 + 0.65 * lightDir);
                treeCol = mix(treeCol, brightPine, smoothstep(0.55, 0.98, lightDir) * smoothstep(0.95, 0.15, relY) * 0.55);

                // Subtle broad frond-rib shading aligned 1:1 with the bough lobes
                float rib = smoothstep(0.15, 0.85, scallopArch);
                treeCol *= mix(0.92, 1.06, rib * smoothstep(0.25, 0.85, relY));

                // ---- TASTEFUL LIGHT 2D SNOW ON THE TREE ----
                // (a) Crisp fresh snow hugging the sky-facing outer slopes & curling onto upturned corner tips
                float tipRamp = smoothstep(0.28, 0.95, relY);
                float waveEdge = 0.0038 * sin(relY * 15.0 + float(t) * 2.3 + p.x * 6.0)
                               + 0.0020 * cos(relY * 27.0 - float(t) * 1.6);
                float sideBias = mix(1.12, 0.84, smoothstep(-0.4, 0.4, xNorm));
                float slopeSnowThick = (0.005 + 0.022 * tipRamp + waveEdge) * sideBias * smoothstep(0.16, 0.40, relY);
                float dSlopeSnow = (-dSideEuclid) - slopeSnowThick;

                // (b) Cute little scalloped snow puffs resting gently on the outer bough tips along the bottom rim
                float puffBell = smoothstep(0.12, 0.82, scallopArch);
                float outerReach = smoothstep(0.32, 0.78, ax);
                float puffH = (0.010 + 0.009 * outerReach) * puffBell * smoothstep(0.22, 0.52, ax);
                float dBoughSnow = (-dBotEuclid) - puffH;

                float dSnow = smin(dSlopeSnow, dBoughSnow, 0.010);

                // (c) Tiny charming snow crown dusting at the very peak of the top tier
                if (t == 4) {
                    float crownSnowH = 0.022 + 0.004 * cos(p.x * 75.0);
                    float dCrownSnow = (p.y - topY) - crownSnowH;
                    dSnow = smin(dSnow, dCrownSnow, 0.008);
                }

                // Soft pine contact shadow directly beneath the snow puffs
                float snowShadow = smoothstep(-aa, 0.006, dSnow) * (1.0 - smoothstep(0.006, 0.016, dSnow));
                treeCol *= mix(1.0, 0.72, snowShadow * 0.55);

                // Crisp anti-aliased snow color (pure alpine white with soft ice-blue underside shade)
                float snowMask = 1.0 - smoothstep(-aa * 1.1, aa * 1.1, dSnow);
                if (snowMask > 0.001) {
                    float snowShade = smoothstep(-0.002, -0.016, dSnow);
                    vec3 snowUnder = vec3(0.77, 0.88, 0.98);
                    vec3 snowTop   = vec3(0.985, 0.994, 1.000);
                    vec3 snowTint  = mix(snowUnder, snowTop, 0.42 + 0.58 * snowShade * mix(1.0, 0.82, smoothstep(-0.5, 0.6, xNorm)));
                    treeCol = mix(treeCol, snowTint, snowMask * 0.94);
                }

                blendOver(outRgb, outAlpha, clamp(treeCol, 0.0, 1.0), edge * 0.995);
                insideFoliage = insideFoliage || (edge > 0.45);
            }
        }

        // 2b. 4 Clean Catenary Gold-Beaded Garlands draped across the tiers (smooth AA)
        if (insideFoliage) {
            float gY[4]    = float[4](0.265, 0.405, 0.545, 0.700);
            float gW[4]    = float[4](0.125, 0.205, 0.275, 0.365);
            float gSag[4]  = float[4](0.022, 0.032, 0.038, 0.044);
            float gTilt[4] = float[4](0.06, -0.05, 0.05, -0.04);

            for (int i = 0; i < 4; ++i) {
                float u = clamp(p.x / gW[i], -1.0, 1.0);
                float drapeY = gY[i] + gSag[i] * (1.0 - u * u) + p.x * gTilt[i];
                float dy = p.y - drapeY;
                if (abs(dy) < 0.018 && abs(p.x) < gW[i] * 0.97) {
                    float shM = 1.0 - smoothstep(0.003, 0.011, abs(dy - 0.005));
                    outRgb *= mix(1.0, 0.68, shM * 0.52);

                    float beadFreq = 128.0;
                    float beadCell = fract(p.x * beadFreq / 6.2831853 + float(i) * 0.37) - 0.5;
                    float beadDist = length(vec2(beadCell * 0.049, dy)) - 0.0062;
                    float beadMask = 1.0 - smoothstep(-aa, aa, beadDist);
                    if (beadMask > 0.001) {
                        float rNorm = clamp((beadDist + 0.0062) / 0.0062, 0.0, 1.0);
                        float spec = 1.0 - smoothstep(0.0012, 0.0032, length(vec2(beadCell * 0.049 + 0.0018, dy + 0.0018)));
                        vec3 goldCol = mix(vec3(0.84, 0.62, 0.14), vec3(1.00, 0.92, 0.52), 0.55 + 0.45 * (1.0 - rNorm));
                        goldCol = mix(goldCol, vec3(1.0, 0.99, 0.92), spec * 0.85);
                        outRgb = mix(outRgb, clamp(goldCol, 0.0, 1.0), beadMask);
                    }
                }
            }
        }

        // 3. Clean 2D layered alpine snowbank under the tree (smooth AA)
        vec2 mCtr = vec2(0.0, 0.956);
        vec2 mRad = vec2(0.45, 0.058);
        float mWave = 0.0044 * sin(p.x * 18.0 + 0.7) + 0.0022 * cos(p.x * 38.0 - 0.4);
        float dMound = sdEllipseApprox(vec2(p.x, p.y + mWave), mCtr, mRad);
        float mEdge = 1.0 - smoothstep(-aa, aa, dMound);
        if (mEdge > 0.001) {
            float mRelY = (p.y - mCtr.y) / mRad.y;
            float crest = clamp((-mRelY + 0.65) * 0.72, 0.0, 1.0);
            vec3 snowCol = mix(vec3(0.75, 0.86, 0.97), vec3(0.99, 0.996, 1.0), smoothstep(0.08, 0.85, crest));
            blendOver(outRgb, outAlpha, snowCol, mEdge * 0.995);
        }

        // 3b. Grounded contact shadows + 3 Flat 2D Front-Facing Christmas Gifts (smooth AA)
        float s1 = length((p - vec2(-0.215, 0.968)) / vec2(0.105, 0.015));
        float s2 = length((p - vec2( 0.215, 0.964)) / vec2(0.072, 0.013));
        float s3 = length((p - vec2( 0.085, 0.968)) / vec2(0.055, 0.012));
        float pShad = max(max(1.0 - smoothstep(0.30, 1.0, s1), 1.0 - smoothstep(0.30, 1.0, s2)),
                          1.0 - smoothstep(0.30, 1.0, s3));
        if (pShad > 0.01 && outAlpha > 0.2) {
            outRgb = mix(outRgb, vec3(0.60, 0.74, 0.89), pShad * 0.46);
        }

        drawGift2D(p, vec2(-0.215, 0.962), 0.165, 0.112,
                   vec3(0.88, 0.14, 0.20), vec3(0.99, 0.85, 0.28), 1, aa, outRgb, outAlpha);
        vec3 blueGift = (uUseAccent == 1) ? mix(vec3(0.16, 0.48, 0.90), uAccentColor, 0.65) : vec3(0.16, 0.48, 0.90);
        drawGift2D(p, vec2( 0.215, 0.958), 0.112, 0.082,
                   blueGift, vec3(0.96, 0.20, 0.25), 2, aa, outRgb, outAlpha);
        drawGift2D(p, vec2( 0.085, 0.966), 0.088, 0.064,
                   vec3(0.14, 0.66, 0.36), vec3(0.99, 0.86, 0.30), 0, aa, outRgb, outAlpha);

        if (uRenderPass == 1) {
            if (outAlpha < 0.004) {
                discard;
            }
            // Output premultiplied RGB into bake FBO so GL_LINEAR downsampling stays halo-free
            fragColor = vec4(outRgb * outAlpha, outAlpha);
            return;
        }
    }

    // =========================================================================
    // DYNAMIC LAYER (PASS 0 & PASS 2): 12 CRISP 2D BAUBLES, 20 FAIRY LIGHTS,
    // SNOW SPARKLES & EXACT-SDF FACETED 5-POINTED GOLDEN STAR
    // =========================================================================

    // 4a. 12 Crisp 2D Illustrated Glass Baubles (fixed holiday colors — NO color shifting)
    if (p.y >= 0.18 && p.y <= 0.83 && abs(p.x) <= 0.41) {
        vec2 oPos[12] = vec2[12](
            vec2( 0.025, 0.235),
            vec2(-0.075, 0.340), vec2( 0.085, 0.360),
            vec2(-0.135, 0.470), vec2( 0.015, 0.490), vec2( 0.155, 0.485),
            vec2(-0.195, 0.605), vec2(-0.035, 0.625), vec2( 0.135, 0.620),
            vec2(-0.255, 0.745), vec2(-0.065, 0.765), vec2( 0.215, 0.750)
        );
        float oRad[12] = float[12](
            0.019, 0.021, 0.021, 0.022, 0.023, 0.022, 0.023, 0.024, 0.023, 0.024, 0.024, 0.023
        );
        vec3 oCol[12] = vec3[12](
            vec3(0.90, 0.12, 0.18),
            vec3(0.96, 0.74, 0.18),
            vec3(0.18, 0.50, 0.92),
            vec3(0.84, 0.90, 0.96),
            vec3(0.90, 0.12, 0.18),
            vec3(0.96, 0.74, 0.18),
            vec3(0.18, 0.50, 0.92),
            vec3(0.96, 0.74, 0.18),
            vec3(0.90, 0.12, 0.18),
            vec3(0.90, 0.12, 0.18),
            vec3(0.84, 0.90, 0.96),
            vec3(0.18, 0.50, 0.92)
        );
        for (int i = 0; i < 12; ++i) {
            vec3 bc = (uUseAccent == 1 && (i % 4 == 2)) ? mix(oCol[i], uAccentColor, 0.70) : oCol[i];
            float glint = 0.5 + 0.5 * sin(uTime * (uTwinkleSpeed * 0.8 + 0.4) + float(i) * 2.1);
            drawBauble2D(p, oPos[i], oRad[i], bc, (i % 3 == 0), glint, aa, outRgb, outAlpha);
        }
    }

    // 4b. 20 Crisp Twinkling Warm-White Fairy Lights with Tight Halos & 4-Point Sparkles
    if (p.y >= 0.16 && p.y <= 0.82 && abs(p.x) <= 0.42) {
        vec2 bulbPos[20] = vec2[20](
            vec2(-0.045, 0.275), vec2( 0.048, 0.282),
            vec2(-0.115, 0.415), vec2(-0.012, 0.432), vec2( 0.105, 0.422),
            vec2(-0.185, 0.548), vec2(-0.072, 0.570), vec2( 0.055, 0.578), vec2( 0.185, 0.562),
            vec2(-0.245, 0.688), vec2(-0.125, 0.715), vec2( 0.005, 0.728), vec2( 0.145, 0.718), vec2( 0.265, 0.692),
            vec2(-0.055, 0.205), vec2( 0.068, 0.315), vec2(-0.165, 0.455), vec2( 0.165, 0.455),
            vec2(-0.295, 0.775), vec2( 0.285, 0.770)
        );

        vec3 warmGlow = vec3(1.00, 0.88, 0.55);
        vec3 warmCore = vec3(1.00, 0.98, 0.90);

        for (int i = 0; i < 20; ++i) {
            vec2 fp = p - bulbPos[i];
            float dSq = dot(fp, fp);
            if (dSq < 0.0018) {
                float fi = float(i);
                float wave = 0.5 + 0.5 * sin(uTime * (uTwinkleSpeed * 1.3 + 0.4) + fi * 1.85);
                float pulse = 0.42 + 0.58 * wave;
                float d = sqrt(dSq);

                float fade = smoothstep(0.042, 0.010, d);
                float halo = exp(-dSq * 2400.0) * 0.46 * pulse * fade;
                if (halo > 0.002) {
                    vec3 addHalo = clamp(outRgb + warmGlow * halo, 0.0, 1.0);
                    outRgb = mix(warmGlow, addHalo, smoothstep(0.0, 0.35, outAlpha));
                    outAlpha = max(outAlpha, halo * 0.72);
                }

                float starPow = pow(pulse, 2.2);
                float ray = (exp(-abs(fp.x) * 320.0) * exp(-abs(fp.y) * 58.0)
                           + exp(-abs(fp.y) * 320.0) * exp(-abs(fp.x) * 58.0)) * starPow * 0.75 * fade;
                if (ray > 0.002) {
                    vec3 addRay = clamp(outRgb + warmCore * ray, 0.0, 1.0);
                    outRgb = mix(warmCore, addRay, smoothstep(0.0, 0.35, outAlpha));
                    outAlpha = max(outAlpha, ray * 0.85);
                }

                float orb = 1.0 - smoothstep(0.0095 - aa, 0.0095 + aa, d);
                if (orb > 0.001) {
                    vec3 bCol = mix(warmGlow, warmCore, 0.55 + 0.45 * pulse);
                    blendOver(outRgb, outAlpha, bCol, orb * 0.995);
                }
            }
        }
    }

    // Subtle snowbank sparkle glints
    if (p.y > 0.90 && outAlpha > 0.5) {
        float h = hash21(floor(p * 175.0));
        if (h > 0.965) {
            float tw = pow(0.5 + 0.5 * sin(uTime * (uTwinkleSpeed * 1.6 + 0.7) + h * 85.0), 3.0);
            outRgb = clamp(outRgb + vec3(1.0, 0.98, 0.90) * tw * 0.38, 0.0, 1.0);
        }
    }

    // 5. Exact-SDF Faceted 5-Pointed Golden Star Topper (silky-smooth AA tips & facet seams)
    vec2 sp = p - vec2(0.0, 0.088);
    float srSq = dot(sp, sp);
    if (srSq < 0.022) {
        float sr = sqrt(srSq);
        float dStar = sdStar5(vec2(sp.x, -sp.y), 0.056, 0.43);
        float starMask = 1.0 - smoothstep(-aa, aa, dStar);

        float ang = atan(sp.y, sp.x) + 1.5707963;
        float sector = mod(ang + 0.6283185, 1.256637) - 0.6283185;
        float creaseBlend = smoothstep(-aa * 1.2, aa * 1.2, sector * max(sr, 0.008));

        vec3 brightGold  = vec3(1.00, 0.90, 0.34);
        vec3 antiqueGold = vec3(0.86, 0.62, 0.14);
        vec3 starCol = mix(antiqueGold, brightGold, creaseBlend);
        starCol = mix(starCol, vec3(1.00, 0.98, 0.84), exp(-srSq * 2600.0) * 0.55);

        float pulse = 0.82 + 0.18 * sin(uTime * (uTwinkleSpeed * 1.1 + 0.35));
        float haloFade = smoothstep(0.142, 0.042, sr);
        float rayCross = exp(-abs(sp.x) * 140.0) * exp(-abs(sp.y) * 22.0)
                       + exp(-abs(sp.y) * 140.0) * exp(-abs(sp.x) * 22.0);
        float starGlow = (exp(-srSq * 420.0) * 0.52 + clamp(rayCross, 0.0, 1.0) * 0.45) * pulse * haloFade;

        if (starGlow > 0.002) {
            vec3 glowCol = vec3(1.00, 0.88, 0.44);
            vec3 addGlow = clamp(outRgb + glowCol * starGlow, 0.0, 1.0);
            outRgb = mix(glowCol, addGlow, smoothstep(0.0, 0.35, outAlpha));
            outAlpha = max(outAlpha, clamp(starGlow * 0.76, 0.0, 1.0));
        }

        if (starMask > 0.001) {
            blendOver(outRgb, outAlpha, clamp(starCol, 0.0, 1.0), starMask * 0.995);
        }
    }

    if (outAlpha < 0.004) {
        discard;
    }
    fragColor = vec4(outRgb * uBrightness, outAlpha);
}
