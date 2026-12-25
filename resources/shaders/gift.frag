#version 330 core

in vec2 vUv;

uniform int uStyle;
uniform int uRibbonStyle;
uniform int uChuteStyle;
uniform int uChuteColor;
uniform float uAlpha;
uniform float uLandProgress; // 0.0 = falling with canopy, 0..1 = canopy drops & collapses to snow, >1.3 = gone
uniform float uBrightness;
uniform float uTime;
uniform float uOpenPulse;    // 0 -> 1 click zoom & bright Christmas burst flash
uniform float uHover;        // 0..1 subtle hover glow boost

out vec4 fragColor;

// -----------------------------------------------------------------------------
// Math, Porter-Duff Straight-Alpha Compositing & Exact 2D SDF Helpers
// -----------------------------------------------------------------------------

vec2 rotVec(vec2 v, float a)
{
    float c = cos(a);
    float s = sin(a);
    return vec2(v.x * c - v.y * s, v.x * s + v.y * c);
}

// Straight-alpha "over" compositing (prevents dark AA fringes on transparent backdrops)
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

float sdSegment(vec2 p, vec2 a, vec2 b)
{
    vec2 pa = p - a;
    vec2 ba = b - a;
    float h = clamp(dot(pa, ba) / max(1e-5, dot(ba, ba)), 0.0, 1.0);
    return length(pa - ba * h);
}

float sdRoundBox(vec2 p, vec2 b, float r)
{
    vec2 q = abs(p) - b + vec2(r);
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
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

// 2-segment slightly bowed cord (taut when airborne, gently slackening as canopy lands)
float sdSlackCord(vec2 p, vec2 a, vec2 b, vec2 slackOffset)
{
    vec2 mid = 0.5 * (a + b) + slackOffset;
    return min(sdSegment(p, a, mid), sdSegment(p, mid, b));
}

// Tiny crisp 3-berry holly accent for festive canopy trim
void drawTinyHolly(vec2 uv, vec2 ctr, float sc, float aa, inout vec3 rgb, inout float alpha)
{
    vec2 h = (uv - ctr) / sc;
    float aaH = aa / sc;
    if (abs(h.x) > 0.048 || abs(h.y) > 0.036) return;

    for (int side = -1; side <= 1; side += 2) {
        vec2 lp = rotVec(h - vec2(float(side) * 0.015, 0.002), float(side) * 0.34);
        float dLeaf = sdEllipseApprox(lp, vec2(0.0), vec2(0.018, 0.0085));
        float lm = 1.0 - smoothstep(-aaH, aaH, dLeaf);
        if (lm > 0.001) {
            vec3 leafCol = mix(vec3(0.04, 0.28, 0.11), vec3(0.14, 0.52, 0.21), smoothstep(0.007, -0.007, lp.y));
            blendOver(rgb, alpha, leafCol, lm * 0.99);
        }
    }
    vec2 bOff[3] = vec2[3](vec2(-0.0068, 0.0040), vec2(0.0068, 0.0040), vec2(0.0, -0.0048));
    for (int i = 0; i < 3; ++i) {
        vec2 bd = h - bOff[i];
        float r = length(bd);
        float bm = 1.0 - smoothstep(0.0060 - aaH, 0.0060 + aaH, r);
        if (bm > 0.001) {
            float spec = 1.0 - smoothstep(0.001, 0.0032, length(bd - vec2(-0.002, -0.002)));
            vec3 bCol = mix(vec3(0.55, 0.04, 0.06), vec3(0.96, 0.12, 0.16), clamp(1.0 - r * 70.0, 0.35, 1.0));
            bCol += vec3(0.95) * spec * 0.7;
            blendOver(rgb, alpha, clamp(bCol, 0.0, 1.0), bm * 0.995);
        }
    }
}

void main()
{
    // Branch-free screen-space pixel width for silky-smooth anti-aliasing at any scale/DPI
    float pxUv = max(length(vec2(dFdx(vUv.x), dFdy(vUv.x))),
                     length(vec2(dFdx(vUv.y), dFdy(vUv.y))));
    float aaUv = clamp(pxUv * 1.15, 0.0012, 0.0060);

    // Keep slight soft margin only at extreme quad edges so bursts/canopy never hard-clip
    if (abs(vUv.x - 0.5) > 0.495 || (uLandProgress > 1.45 && vUv.y < 0.34 && uOpenPulse < 0.005)) {
        discard;
    }

    vec3 outRgb = vec3(0.0);
    float outAlpha = 0.0;

    // =========================================================================
    // 1. CRISP 2D ILLUSTRATED CHRISTMAS PARACHUTE CANOPY & SUSPENSION CORDS
    // =========================================================================
    float chuteFade = 1.0 - smoothstep(0.88, 1.45, uLandProgress);
    if (chuteFade > 0.005) {
        // 3 curated classic Christmas parachute palettes
        vec3 chuteMain = vec3(0.90, 0.13, 0.20);   // Candy Apple Crimson
        vec3 chuteTrim = vec3(0.985, 0.965, 0.92); // Warm Snow Cream
        vec3 chuteGold = vec3(0.99, 0.84, 0.28);   // Sleigh Bell Gold
        if (uChuteColor == 1) {
            chuteMain = vec3(0.09, 0.55, 0.26);    // Holly Evergreen
            chuteTrim = vec3(0.99, 0.85, 0.30);    // Warm Gold
            chuteGold = vec3(0.92, 0.14, 0.20);    // Crimson Accent
        } else if (uChuteColor == 2) {
            chuteMain = vec3(0.78, 0.10, 0.19);    // Santa Suit Velvet Red
            chuteTrim = vec3(0.99, 0.86, 0.34);    // Sleigh Bell Gold
            chuteGold = vec3(0.99, 0.98, 0.95);    // Snow Trim
        }

        float collapse = smoothstep(0.0, 0.88, uLandProgress);
        float floatCurve = 1.0 - pow(1.0 - collapse, 1.55);
        float gentleAirSway = 0.009 * sin(uTime * 2.2) * (1.0 - collapse);
        float driftSway = 0.032 * sin(collapse * 4.2) * (1.0 - collapse);

        // Keep collapsed canopy neatly inside the quad (no right-edge clipping)
        float centerY = mix(0.285, 0.835, floatCurve);
        float centerX = mix(0.50, 0.60, collapse) + driftSway + gentleAirSway;
        float baseRx = (uChuteStyle == 2) ? 0.415 : ((uChuteStyle == 3) ? 0.385 : 0.400);
        float baseRy = (uChuteStyle == 1) ? 0.235 : ((uChuteStyle == 2) ? 0.205 : 0.220);
        float rx = mix(baseRx, 0.295, collapse);
        float ry = mix(baseRy, 0.056, collapse);

        // 4 scalloped suspension points along the front skirt
        float archCycles = (uChuteStyle == 3) ? 4.0 : 3.0;
        float archAmpUv  = ((uChuteStyle == 3) ? 0.16 : 0.13) * ry * (1.0 - collapse * 0.72);

        // 1a. 4 Warm-Gold Twine Suspension Cords (cleanly connected to the gift lid corners)
        float cordFade = (1.0 - smoothstep(0.18, 0.72, uLandProgress)) * chuteFade;
        if (cordFade > 0.005) {
            float slack = collapse * 0.045;
            vec2 topPts[4] = vec2[4](
                vec2(centerX - rx * 0.95, centerY + 0.002),
                vec2(centerX - rx * 0.32, centerY - 0.006),
                vec2(centerX + rx * 0.32, centerY - 0.006),
                vec2(centerX + rx * 0.95, centerY + 0.002)
            );
            vec2 botPts[4] = vec2[4](
                vec2(0.325, 0.592),
                vec2(0.415, 0.592),
                vec2(0.585, 0.592),
                vec2(0.675, 0.592)
            );
            float dCords = 1e5;
            for (int i = 0; i < 4; ++i) {
                float dir = (i < 2) ? -1.0 : 1.0;
                vec2 bowOff = vec2(dir * slack * 0.75, slack * 0.95);
                dCords = min(dCords, sdSlackCord(vUv, topPts[i], botPts[i], bowOff));
            }
            float cordW = 0.0046;
            float cm = (1.0 - smoothstep(cordW - aaUv, cordW + aaUv, dCords)) * cordFade;
            if (cm > 0.001) {
                vec3 cordCol = vec3(0.95, 0.87, 0.66) * uBrightness;
                blendOver(outRgb, outAlpha, cordCol, cm * 0.95);
            }
        }

        // 1b. Hollow Curved Underside Cavity Shadow behind the scalloped front skirt
        vec2 cRel = vec2((vUv.x - centerX) / rx, (vUv.y - centerY) / ry);
        float skirtWaveX = clamp(cRel.x, -1.0, 1.0);
        // Smooth scalloped arch: dips down at the 4 cord attachment tips, arches softly up between them
        float skirtWave = abs(sin((skirtWaveX * 0.5 + 0.5) * archCycles * 3.14159265));
        float frontSkirtY = centerY - archAmpUv * skirtWave;

        // Analytic slope of frontSkirtY for exact pixel-uniform Euclidean AA along the scallops
        float rawPhase = (skirtWaveX * 0.5 + 0.5) * archCycles * 3.14159265;
        float sgnSin = (sin(rawPhase) >= 0.0) ? 1.0 : -1.0;
        float dSkirt_dx = -archAmpUv * sgnSin * cos(rawPhase) * (0.5 * archCycles * 3.14159265 / rx);
        float dSkirtEuclid = (vUv.y - frontSkirtY) / sqrt(1.0 + dSkirt_dx * dSkirt_dx);

        // Back-lip cavity oval visible just beneath the raised front scallops
        float cavRy = max(0.012, ry * 0.22 * (1.0 - collapse * 0.82));
        float dCav = sdEllipseApprox(vUv, vec2(centerX, centerY + cavRy * 0.05), vec2(rx * 0.975, cavRy));
        float cavMask = (1.0 - smoothstep(-aaUv, aaUv, dCav)) * (1.0 - smoothstep(-aaUv, aaUv, -dSkirtEuclid - 0.002));
        if (cavMask > 0.001) {
            float depthGrad = smoothstep(-0.9, 0.8, cRel.x);
            vec3 cavCol = mix(chuteMain * 0.42, chuteMain * 0.24, depthGrad) * uBrightness;
            blendOver(outRgb, outAlpha, clamp(cavCol, 0.0, 1.0), cavMask * 0.92 * chuteFade);
        }

        // 1c. Smooth Anti-Aliased Quilted 2D Parachute Dome
        float dDomeOuter = sdEllipseApprox(vUv, vec2(centerX, centerY), vec2(rx, ry));
        float domeMask = (1.0 - smoothstep(-aaUv, aaUv, dDomeOuter))
                       * (1.0 - smoothstep(-aaUv, aaUv, dSkirtEuclid));

        if (domeMask > 0.001) {
            vec2 pp = cRel; // pp.x in [-1, 1], pp.y in [-1, 0]
            vec3 chuteCol = chuteMain;
            float seamShade = 1.0;

            // Curved spherical gore coordinate (maps flat 2D ellipse onto curved canopy ribs)
            float goreSpan = sqrt(max(0.08, 1.0 - pp.y * pp.y * 0.58));
            float goreU = pp.x / goreSpan; // approx [-1..1]

            if (uChuteStyle == 0) {
                // Style 0: Classic Candy-Cane Curved Gores (5 crisp anti-aliased panels + double gold hem)
                float panelFreq = 2.5;
                float wave = sin(goreU * panelFreq * 3.14159265);
                float dWaveDx = abs(cos(goreU * panelFreq * 3.14159265)) * (panelFreq * 3.14159265 / (rx * goreSpan));
                float aaWave = max(0.03, aaUv * dWaveDx * 1.15);
                float altStripe = smoothstep(-aaWave, aaWave, wave);
                chuteCol = mix(chuteMain, chuteTrim, altStripe);

                // Subtle stitched seam shadow right along panel borders
                float seamLine = 1.0 - smoothstep(0.0, max(0.12, aaWave * 2.5), abs(wave));
                seamShade = 1.0 - 0.14 * seamLine;

                // Crisp gleaming gold braid hem hugging the scalloped bottom skirt
                float hemMask = 1.0 - smoothstep(0.022 - aaUv, 0.022 + aaUv, -dSkirtEuclid);
                float hemPin = 1.0 - smoothstep(0.0025 - aaUv, 0.0025 + aaUv, abs(-dSkirtEuclid - 0.022));
                vec3 goldHem = mix(vec3(0.86, 0.64, 0.14), vec3(1.0, 0.92, 0.48), smoothstep(0.022, 0.003, -dSkirtEuclid));
                chuteCol = mix(chuteCol, goldHem, hemMask);
                chuteCol = mix(chuteCol, vec3(0.55, 0.36, 0.06), hemPin * 0.55);

            } else if (uChuteStyle == 1) {
                // Style 1: Santa's Starry Velvet Dome + Plush Scalloped White Fur Trim
                float ribs = abs(sin(goreU * 2.5 * 3.14159265));
                seamShade = 0.88 + 0.12 * smoothstep(0.0, 0.30, ribs);

                // Crisp twinkling 4-point gold stars in neat curved rows
                vec2 starGrid = vec2(goreU * 2.6 + 0.5, pp.y * 2.4);
                vec2 sId = floor(starGrid);
                vec2 sCell = fract(starGrid) - 0.5;
                float sTw = 0.72 + 0.28 * sin(uTime * 3.0 + sId.x * 2.3 + sId.y * 4.1);
                float star4 = max(
                    exp(-abs(sCell.x) * 16.0) * exp(-abs(sCell.y) * 5.2),
                    exp(-abs(sCell.y) * 16.0) * exp(-abs(sCell.x) * 5.2)
                );
                float starCore = 1.0 - smoothstep(0.06, 0.14, length(sCell));
                float starM = clamp(smoothstep(0.22, 0.62, star4) + starCore * 0.75, 0.0, 1.0)
                            * smoothstep(-0.92, -0.78, pp.y);
                vec3 goldStar = mix(vec3(1.0, 0.86, 0.32), vec3(1.0, 0.98, 0.85), sTw * 0.55);
                chuteCol = mix(chuteCol, goldStar, starM * 0.95);

                // Plush bumpy white fur cuff along the scalloped bottom edge
                float furPuff = 0.0055 * abs(sin(pp.x * 22.0));
                float dFur = (-dSkirtEuclid) - (0.028 + furPuff);
                float furShadow = smoothstep(-aaUv, 0.007, dFur) * (1.0 - smoothstep(0.007, 0.017, dFur));
                chuteCol *= mix(1.0, 0.68, furShadow * 0.60);
                float furMask = 1.0 - smoothstep(-aaUv, aaUv, dFur);
                vec3 furCol = mix(vec3(0.84, 0.90, 0.97), vec3(0.99, 0.995, 1.0), smoothstep(0.002, 0.024, -dSkirtEuclid));
                chuteCol = mix(chuteCol, furCol, furMask);

            } else if (uChuteStyle == 2) {
                // Style 2: Festive Sunburst Crown & Scalloped Holly Bell Canopy
                float ribs = abs(sin(goreU * 3.0 * 3.14159265));
                seamShade = 0.86 + 0.14 * smoothstep(0.0, 0.25, ribs);

                // Scalloped golden sunburst crown medallion at top of dome
                float ang = atan(pp.y + 0.98, pp.x);
                float crownDist = length(vec2(pp.x * 0.92, (pp.y + 0.98) * 1.15));
                float rayWave = sin(ang * 10.0);
                float crownRad = 0.42 + 0.045 * rayWave;
                float crownMask = 1.0 - smoothstep(crownRad - 0.025, crownRad + 0.025, crownDist);
                float crownRing = 1.0 - smoothstep(0.015, 0.032, abs(crownDist - crownRad));
                chuteCol = mix(chuteCol, chuteTrim, crownMask * 0.95);
                chuteCol = mix(chuteCol, chuteGold, crownRing * 0.85);

                // Warm gold hem border
                float hemMask = 1.0 - smoothstep(0.022 - aaUv, 0.022 + aaUv, -dSkirtEuclid);
                chuteCol = mix(chuteCol, vec3(0.99, 0.85, 0.30), hemMask * 0.95);

            } else {
                // Style 3: Cozy Nordic Holiday Lattice & Snowflake Knit Dome
                vec2 kn = vec2(goreU * 3.2, pp.y * 2.8);
                vec2 cell = fract(kn) - 0.5;
                float diamond = abs(cell.x) + abs(cell.y);
                float latLine = 1.0 - smoothstep(0.045, 0.095, abs(diamond - 0.48));
                float dotSnow = 1.0 - smoothstep(0.08, 0.14, length(cell));
                float pat = max(latLine * 0.85, dotSnow * 0.95) * smoothstep(-0.92, -0.75, pp.y);
                chuteCol = mix(chuteCol, chuteTrim, pat);

                // Crisp cream & gold knit border along scalloped hem
                float hemMask = 1.0 - smoothstep(0.024 - aaUv, 0.024 + aaUv, -dSkirtEuclid);
                float hemStripe = 1.0 - smoothstep(0.005 - aaUv, 0.005 + aaUv, abs(-dSkirtEuclid - 0.012));
                vec3 hemCol = mix(chuteTrim, chuteGold, hemStripe);
                chuteCol = mix(chuteCol, hemCol, hemMask);
            }

            // Clean 2D illustrated top-left sheen + soft rim depth
            float keyLight = smoothstep(0.85, -0.80, pp.x * 0.72 + (pp.y + 0.45) * 0.55);
            float domeShade = mix(0.76, 1.08, keyLight);
            float specArc = 1.0 - smoothstep(0.18, 0.52, length((pp - vec2(-0.34, -0.56)) * vec2(1.1, 1.45)));
            chuteCol = chuteCol * domeShade * seamShade;
            chuteCol = mix(chuteCol, vec3(1.0, 0.99, 0.96), specArc * 0.16);

            blendOver(outRgb, outAlpha, clamp(chuteCol * uBrightness, 0.0, 1.0), domeMask * 0.99 * chuteFade);
        }

        // 1d. Festive Trim Details on Canopy (Holly sprigs on Style 2 & Crown Pom-Pom / Finial)
        if (uChuteStyle == 2 && collapse < 0.75) {
            float hollyVis = (1.0 - smoothstep(0.45, 0.75, collapse)) * chuteFade;
            vec3 hRgb = outRgb;
            float hA = outAlpha;
            drawTinyHolly(vUv, vec2(centerX - rx * 0.33, centerY - archAmpUv * 0.25), 0.78, aaUv, hRgb, hA);
            drawTinyHolly(vUv, vec2(centerX + rx * 0.33, centerY - archAmpUv * 0.25), 0.78, aaUv, hRgb, hA);
            outRgb = mix(outRgb, hRgb, hollyVis);
            outAlpha = mix(outAlpha, hA, hollyVis);
        }

        // Cute top crown finial button / fluffy pom-pom at the very apex of the parachute
        vec2 apexCtr = vec2(centerX, centerY - ry - 0.008 * (1.0 - collapse * 0.5));
        float apexRad = mix(0.022, 0.014, collapse) * ((uChuteStyle == 1 || uChuteStyle == 3) ? 1.15 : 0.85);
        float dApex = length(vUv - apexCtr) - apexRad;
        float apexMask = 1.0 - smoothstep(-aaUv, aaUv, dApex);
        if (apexMask > 0.001) {
            vec2 ar = (vUv - apexCtr) / max(apexRad, 0.001);
            float aLight = smoothstep(0.75, -0.65, ar.x * 0.65 + ar.y * 0.75);
            vec3 apexBase = (uChuteStyle == 1 || uChuteStyle == 3)
                ? mix(vec3(0.80, 0.88, 0.97), vec3(0.995, 0.998, 1.0), aLight)
                : mix(vec3(0.80, 0.56, 0.12), vec3(1.00, 0.93, 0.54), aLight);
            blendOver(outRgb, outAlpha, clamp(apexBase * uBrightness, 0.0, 1.0), apexMask * 0.995 * chuteFade);
        }
    }

    // =========================================================================
    // 2. WARM FESTIVE HALO, OPEN BURST & CRISP FLAT 2D ILLUSTRATED GIFT BOX
    // =========================================================================
    if (vUv.y >= 0.30 || uOpenPulse > 0.005) {
        // Normalized gift space (1:1 isotropic scaling so circles & bows stay perfectly round)
        vec2 boxCtrUv = vec2(0.50, 0.725);
        float boxScale = 0.295;
        float popScale = 1.0 + 0.13 * sin(clamp(uOpenPulse, 0.0, 1.0) * 3.14159265);
        vec2 p = (vUv - boxCtrUv) / (boxScale * popScale);
        float aa = aaUv / (boxScale * popScale);

        // Curated Gift Wrap Palettes (fixed crisp holiday colors — zero color shifting)
        vec3 boxCol = vec3(0.88, 0.14, 0.20);         // 0: Ruby Red
        vec3 patCol = vec3(0.98, 0.34, 0.36);
        if (uStyle == 1) {
            boxCol = vec3(0.11, 0.60, 0.31);          // 1: Pine Evergreen
            patCol = vec3(0.96, 0.98, 1.00);
        } else if (uStyle == 2) {
            boxCol = vec3(0.15, 0.48, 0.88);          // 2: Winter Sapphire
            patCol = vec3(0.45, 0.74, 0.98);
        } else if (uStyle == 3) {
            boxCol = vec3(0.64, 0.15, 0.52);          // 3: Royal Berry Plum
            patCol = vec3(0.92, 0.44, 0.78);
        }

        // 4 Independent Satin Ribbon Palettes (all use the classic single cross ribbon)
        vec3 ribCol = vec3(0.99, 0.84, 0.28);         // 0: Gold Satin
        if (uRibbonStyle == 1) {
            ribCol = vec3(0.95, 0.97, 1.00);          // 1: Snow Silver
        } else if (uRibbonStyle == 2) {
            ribCol = vec3(0.92, 0.14, 0.21);          // 2: Ruby Red
        } else if (uRibbonStyle == 3) {
            ribCol = vec3(0.28, 0.88, 0.76);          // 3: Ice Mint
        }

        // 2a. Soft Warm Radiant Golden Glow behind the Gift Box (straight-alpha safe)
        vec2 gp = p - vec2(0.0, -0.02);
        float rSq = dot(gp, gp);
        float rLen = sqrt(rSq);
        float pulseGlow = 0.88 + 0.12 * sin(uTime * 3.4 + float(uStyle) * 1.4);
        // Smoothly taper glow before quad bounds so bottom/side edges never clip sharply.
        float quadEdgeFade = smoothstep(0.005, 0.08, vUv.x) * smoothstep(0.995, 0.92, vUv.x)
                           * smoothstep(0.005, 0.08, vUv.y) * smoothstep(0.995, 0.86, vUv.y);
        float haloFade = smoothstep(1.30, 0.38, rLen) * quadEdgeFade;
        float halo = exp(-rSq * 1.95) * 0.48 * pulseGlow * (1.0 + 0.45 * uHover + 1.25 * uOpenPulse) * haloFade;

        // Crisp celebratory 8-ray golden Christmas starburst during uOpenPulse
        float burstRays = 0.0;
        if (uOpenPulse > 0.005) {
            float burstEnv = sin(clamp(uOpenPulse, 0.0, 1.0) * 3.14159265);
            vec2 rp = rotVec(gp, uOpenPulse * 0.45);
            vec2 rp45 = rotVec(gp, uOpenPulse * 0.45 + 0.785398);
            float r1 = exp(-abs(rp.x) * 16.0) * exp(-abs(rp.y) * 1.6)
                     + exp(-abs(rp.y) * 16.0) * exp(-abs(rp.x) * 1.6);
            float r2 = (exp(-abs(rp45.x) * 20.0) * exp(-abs(rp45.y) * 2.2)
                     +  exp(-abs(rp45.y) * 20.0) * exp(-abs(rp45.x) * 2.2)) * 0.72;
            burstRays = clamp(r1 + r2, 0.0, 1.25) * burstEnv * 0.85 * smoothstep(1.35, 0.30, rLen) * quadEdgeFade;
        }

        float totalHaloA = clamp(halo * 0.72 + burstRays * 0.78, 0.0, 0.92);
        if (totalHaloA > 0.003) {
            vec3 haloRgb = mix(vec3(1.00, 0.88, 0.46), vec3(1.00, 0.97, 0.86), clamp(burstRays, 0.0, 1.0)) * uBrightness;
            vec3 addBehind = clamp(outRgb + haloRgb * totalHaloA * 0.55, 0.0, 1.0);
            outRgb = mix(haloRgb, addBehind, smoothstep(0.0, 0.45, outAlpha));
            outAlpha = max(outAlpha, totalHaloA);
        }

        // 2b. Flat 2D Front-Facing Gift Box Body (clean rounded corners, smooth AA)
        float bodyW = 0.55;
        float bodyH = 0.43;
        vec2 bodyCtr = vec2(0.0, 0.23);
        float dBox = sdRoundBox(p - bodyCtr, vec2(bodyW, bodyH), 0.055);
        float boxMask = 1.0 - smoothstep(-aa, aa, dBox);

        // Lid geometry (slightly wider overhanging flat 2D cap)
        float lidW = 0.61;
        float lidH = 0.145;
        vec2 lidCtr = vec2(0.0, -0.22);
        float yLidBot = lidCtr.y + lidH;
        float dLid = sdRoundBox(p - lidCtr, vec2(lidW, lidH), 0.048);
        float lidMask = 1.0 - smoothstep(-aa, aa, dLid);

        // Classic single crisp cross ribbon (shared cleanly across body and lid)
        float vRibMask = 1.0 - smoothstep(0.095 - aa, 0.095 + aa, abs(p.x));
        float hRibMask = 1.0 - smoothstep(0.085 - aa, 0.085 + aa, abs(p.y - bodyCtr.y));
        float vSheenDist = abs(p.x) / 0.095;
        float hSheenDist = abs(p.y - bodyCtr.y) / 0.085;

        // Compute silky satin ribbon color with soft highlight sheen and fine stitched edge
        float rEdgeV = 1.0 - smoothstep(0.76, 0.90, vSheenDist);
        float rEdgeH = 1.0 - smoothstep(0.76, 0.90, hSheenDist);
        vec3 ribColV = clamp(ribCol * (0.90 + 0.18 * (1.0 - clamp(vSheenDist, 0.0, 1.0))), 0.0, 1.0);
        vec3 ribColH = clamp(ribCol * (0.90 + 0.18 * (1.0 - clamp(hSheenDist, 0.0, 1.0))), 0.0, 1.0);
        vec3 pipeTint = (uRibbonStyle == 0) ? vec3(1.0, 0.96, 0.78) : vec3(1.0, 0.92, 0.56);
        ribColV = mix(ribColV, pipeTint, (1.0 - rEdgeV) * 0.25);
        ribColH = mix(ribColH, pipeTint, (1.0 - rEdgeH) * 0.25);

        // Composite Box Body
        if (boxMask > 0.001) {
            float u = clamp((p.x + bodyW) / (2.0 * bodyW), 0.0, 1.0);

            // Clean 2D flat graphic gradient (lit softly from left)
            vec3 paper = boxCol * mix(1.07, 0.89, u);

            // Crisp AA Wrapping Paper Motifs per uStyle
            if (uStyle == 0) {
                // Crisp vertical candy stripes
                float sWave = sin(p.x * 20.0);
                float aaSt = max(0.05, aa * 20.0 * 1.15);
                float st = smoothstep(-aaSt, aaSt, sWave);
                paper = mix(paper, patCol * mix(1.05, 0.90, u), st * 0.34);
            } else if (uStyle == 1) {
                // Crisp winter polka-dots
                vec2 cell = fract(p * 3.4 + vec2(0.25, 0.15)) - 0.5;
                float dDot = length(cell) - 0.16;
                float aaDot = aa * 3.4;
                float dotM = 1.0 - smoothstep(-aaDot, aaDot, dDot);
                paper = mix(paper, mix(paper, patCol, 0.65), dotM);
            } else if (uStyle == 2) {
                // Crisp holiday tartan plaid with fine gold overcheck
                vec2 tc = fract(p * 2.8 + 0.5) - 0.5;
                float aaT = aa * 2.8;
                float bandX = 1.0 - smoothstep(0.11 - aaT, 0.11 + aaT, abs(tc.x));
                float bandY = 1.0 - smoothstep(0.11 - aaT, 0.11 + aaT, abs(tc.y));
                float plaid = clamp(bandX * 0.42 + bandY * 0.42, 0.0, 0.72);
                float goldCheck = max(1.0 - smoothstep(0.022 - aaT, 0.022 + aaT, abs(tc.x)),
                                      1.0 - smoothstep(0.022 - aaT, 0.022 + aaT, abs(tc.y)));
                paper = mix(paper, patCol * mix(1.04, 0.90, u), plaid);
                paper = mix(paper, vec3(0.99, 0.86, 0.36), goldCheck * 0.55);
            } else {
                // Crisp festive horizontal holiday bands + tiny diamond sparkles
                float bWave = sin(p.y * 18.0);
                float aaB = max(0.05, aa * 18.0 * 1.15);
                float bands = smoothstep(-aaB, aaB, bWave);
                paper = mix(paper, patCol * mix(1.05, 0.90, u), bands * 0.32);
                vec2 dc = fract(vec2(p.x * 3.6, p.y * 2.86)) - 0.5;
                float dDia = (abs(dc.x) + abs(dc.y)) - 0.16;
                float diaM = 1.0 - smoothstep(-aa * 3.5, aa * 3.5, dDia);
                paper = mix(paper, vec3(1.0, 0.90, 0.52), diaM * 0.48);
            }

            // Smooth horizontal ribbon first, then vertical ribbon cleanly over it
            paper = mix(paper, ribColH, hRibMask);
            paper = mix(paper, ribColV, vRibMask);

            // Clean flat 2D drop shadow directly under overhanging lid
            float lidShad = 1.0 - smoothstep(0.02, 0.11, p.y - yLidBot);
            paper *= mix(1.0, 0.68, lidShad * 0.85);

            // Subtle bright warm celebration flash on uOpenPulse
            paper = mix(paper, vec3(1.0, 0.97, 0.86), uOpenPulse * 0.52);

            blendOver(outRgb, outAlpha, clamp(paper * uBrightness, 0.0, 1.0), boxMask * 0.995);
        }

        // 2c. Overhanging Flat 2D Lid Cap (smooth AA)
        if (lidMask > 0.001) {
            float u = clamp((p.x + lidW) / (2.0 * lidW), 0.0, 1.0);
            vec3 lidPaper = boxCol * mix(1.13, 0.96, u);
            float topHi = 1.0 - smoothstep(0.015, 0.055, p.y - (lidCtr.y - lidH));
            lidPaper = mix(lidPaper, vec3(1.0), topHi * 0.16);

            // Vertical ribbon continues cleanly across the lid
            lidPaper = mix(lidPaper, clamp(ribColV * 1.05, 0.0, 1.0), vRibMask);

            // Subtle touch of crisp snow dusting resting on lid corners once landed in the snow
            float landedSnow = smoothstep(0.68, 1.05, uLandProgress);
            if (landedSnow > 0.01) {
                float snowThick = (0.042 + 0.015 * sin(p.x * 16.0)) * smoothstep(0.16, 0.38, abs(p.x));
                float dLidSnow = (p.y - (lidCtr.y - lidH)) - snowThick;
                float sm = (1.0 - smoothstep(-aa, aa, dLidSnow)) * landedSnow;
                vec3 snowCol = mix(vec3(0.84, 0.92, 0.99), vec3(0.99, 0.996, 1.0), smoothstep(snowThick, 0.0, p.y - (lidCtr.y - lidH)));
                lidPaper = mix(lidPaper, snowCol, sm * 0.92);
            }

            lidPaper = mix(lidPaper, vec3(1.0, 0.97, 0.86), uOpenPulse * 0.52);
            blendOver(outRgb, outAlpha, clamp(lidPaper * uBrightness, 0.0, 1.0), lidMask * 0.995);
        }

        // 2d. Charming 2D Illustrated Satin Bow (tails, plump twin loops, inner folds & central knot)
        vec2 t1a = vec2(-0.04, -0.35), t1b = vec2(-0.23, -0.17);
        vec2 t2a = vec2( 0.04, -0.35), t2b = vec2( 0.23, -0.17);
        float dTail1 = sdSegment(p, t1a, t1b) - 0.044;
        float dTail2 = sdSegment(p, t2a, t2b) - 0.044;
        float dTails = min(dTail1, dTail2);
        // Subtle V-notch cutout at the ends of the tails
        float dNotch1 = length(p - (t1b + vec2(-0.035, 0.035))) - 0.034;
        float dNotch2 = length(p - (t2b + vec2( 0.035, 0.035))) - 0.034;
        dTails = max(dTails, -min(dNotch1, dNotch2));
        float tailMask = 1.0 - smoothstep(-aa, aa, dTails);
        if (tailMask > 0.001) {
            vec3 tCol = mix(ribCol * 0.94, vec3(1.0, 0.97, 0.86), uOpenPulse * 0.45);
            blendOver(outRgb, outAlpha, clamp(tCol * uBrightness, 0.0, 1.0), tailMask * 0.995);
        }

        // Symmetrical plump twin bow loops sitting cleanly on top of the lid
        vec2 bowP = p - vec2(0.0, -0.455);
        if (abs(bowP.x) < 0.44 && abs(bowP.y) < 0.28) {
            float ax = abs(bowP.x);
            vec2 lp = rotVec(vec2(ax - 0.175, bowP.y + 0.015), -0.24);
            float dLoop = sdEllipseApprox(lp, vec2(0.0), vec2(0.185, 0.112));
            float loopMask = 1.0 - smoothstep(-aa, aa, dLoop);
            if (loopMask > 0.001) {
                float dFold = sdEllipseApprox(lp - vec2(-0.015, 0.012), vec2(0.0), vec2(0.095, 0.048));
                float foldMask = 1.0 - smoothstep(-aa * 1.4, aa * 1.4, dFold);
                float topGlow = smoothstep(0.10, -0.10, lp.y);
                vec3 loopCol = mix(ribCol * 0.86, ribCol * 1.12, topGlow);
                loopCol = mix(loopCol, ribCol * 0.62, foldMask * 0.72);
                loopCol = mix(loopCol, vec3(1.0, 0.97, 0.86), uOpenPulse * 0.48);
                blendOver(outRgb, outAlpha, clamp(loopCol * uBrightness, 0.0, 1.0), loopMask * 0.995);
            }
        }

        // Cute cream Christmas Gift Tag hanging diagonally off the right bow loop
        vec2 tagOrigin = vec2(0.07, -0.37);
        vec2 tagCtr = vec2(0.245, -0.235);
        float dTagStr = sdSegment(p, tagOrigin, tagCtr - vec2(0.075, 0.055)) - 0.009;
        float strMask = 1.0 - smoothstep(-aa, aa, dTagStr);
        if (strMask > 0.001) {
            blendOver(outRgb, outAlpha, vec3(0.96, 0.84, 0.38) * uBrightness, strMask * 0.96);
        }
        vec2 tRot = rotVec(p - tagCtr, -0.50);
        float dTag = sdRoundBox(tRot, vec2(0.115, 0.072), 0.018);
        float tagMask = 1.0 - smoothstep(-aa, aa, dTag);
        if (tagMask > 0.001) {
            vec3 tagCol = mix(vec3(0.995, 0.985, 0.945), vec3(0.94, 0.91, 0.84), smoothstep(-0.08, 0.09, tRot.y));
            float dBorder = abs(sdRoundBox(tRot, vec2(0.092, 0.050), 0.010)) - 0.006;
            float bMask = 1.0 - smoothstep(-aa, aa, dBorder);
            tagCol = mix(tagCol, vec3(0.86, 0.18, 0.22), bMask * 0.55);

            // Tiny festive red emblem in center of tag
            float dDot = length(tRot - vec2(0.015, 0.0)) - 0.022;
            float dotM = 1.0 - smoothstep(-aa, aa, dDot);
            tagCol = mix(tagCol, vec3(0.90, 0.15, 0.20), dotM * 0.92);

            // Punched brass eyelet ring on left side of tag
            float holeDist = length(tRot - vec2(-0.072, 0.0));
            float ringM = 1.0 - smoothstep(0.006 - aa, 0.006 + aa, abs(holeDist - 0.018));
            tagCol = mix(tagCol, vec3(0.90, 0.70, 0.20), ringM * 0.90);
            float punchCut = 1.0 - smoothstep(0.013 - aa, 0.013 + aa, holeDist);

            tagCol = mix(tagCol, vec3(1.0, 0.97, 0.88), uOpenPulse * 0.45);
            blendOver(outRgb, outAlpha, clamp(tagCol * uBrightness, 0.0, 1.0), tagMask * (1.0 - punchCut) * 0.995);
        }

        // Plump central satin bow knot sitting on top of loops & tag string
        float dKnot = sdRoundBox(p - vec2(0.0, -0.395), vec2(0.075, 0.064), 0.036);
        float knotMask = 1.0 - smoothstep(-aa, aa, dKnot);
        if (knotMask > 0.001) {
            float kHi = smoothstep(0.06, -0.06, p.y + 0.395);
            vec3 kCol = mix(ribCol * 0.92, ribCol * 1.15, kHi);
            kCol = mix(kCol, vec3(1.0, 0.98, 0.88), uOpenPulse * 0.50);
            blendOver(outRgb, outAlpha, clamp(kCol * uBrightness, 0.0, 1.0), knotMask * 0.998);
        }

        // 2e. Twinkling festive sparkles orbiting outward on uOpenPulse
        if (uOpenPulse > 0.005) {
            float burstEnv = sin(clamp(uOpenPulse, 0.0, 1.0) * 3.14159265);
            float spread = 0.42 + 0.78 * uOpenPulse;
            for (int i = 0; i < 6; ++i) {
                float ang = float(i) * 1.0471975 + 0.35 + uOpenPulse * 0.35;
                vec2 spCtr = vec2(cos(ang), sin(ang)) * spread + vec2(0.0, 0.02);
                vec2 dSp = p - spCtr;
                float spStar = exp(-abs(dSp.x) * 42.0) * exp(-abs(dSp.y) * 10.0)
                             + exp(-abs(dSp.y) * 42.0) * exp(-abs(dSp.x) * 10.0);
                float spM = clamp(spStar * burstEnv * 1.15, 0.0, 1.0);
                if (spM > 0.01) {
                    vec3 spCol = ((i & 1) == 0) ? vec3(1.0, 0.95, 0.65) : vec3(1.0, 0.99, 0.96);
                    blendOver(outRgb, outAlpha, spCol * uBrightness, spM * 0.92);
                }
            }
        }
    }

    outRgb = clamp(outRgb * (1.0 + 0.11 * uHover), 0.0, 1.0);
    outAlpha *= uAlpha;

    if (outAlpha < 0.004) {
        discard;
    }
    fragColor = vec4(outRgb, outAlpha);
}
