#version 330 core

in vec2 vUv;

uniform int uHasLightsTex;
uniform int uRenderPass; // 0 = full procedural, 1 = bake static garland+sockets tile, 2 = pre-baked tile + bulb twinkle
uniform int uLightsTheme; // 0 = Classic, 1 = Warm White, 2 = Ice Blue, 3 = Candy Cane, 4 = KDE Accent
uniform int uLightsPattern; // 0 = Twinkle, 1 = Chase Wave, 2 = Steady Glow, 3 = Audio Pulse
uniform vec3 uAccentColor;
uniform float uBrightness;
uniform sampler2D uLightsTex;
uniform vec2 uStripSize;    // width, height px
uniform float uTileWidth;   // px per horizontal repeat
uniform float uOriginPx;    // horizontal offset in px so occluded window spans stay anchored
uniform vec4 uGarlandClip;  // (minPx, maxPx, taperLeftPx, taperRightPx) in unscaled px when maxPx > minPx
uniform float uTime;
uniform float uTwinkleSpeed;
uniform float uWindBias;
uniform float uAudioLevel;
uniform float uAudioBass;

out vec4 fragColor;

const float FESTOON_WIDTH = 108.0;
const float TWO_PI = 6.2831853;

mat2 rot2(float a)
{
    float c = cos(a);
    float s = sin(a);
    return mat2(c, -s, s, c);
}

int posMod(int a, int b)
{
    int m = a % b;
    return (m < 0) ? (m + b) : m;
}

float garlandY(float x)
{
    float localX = mod(x, FESTOON_WIDTH) / FESTOON_WIDTH;
    float sag = 4.0 * localX * (1.0 - localX);
    return 3.2 + sag * 5.8;
}

float bulbTilt(int idx)
{
    float side = ((idx & 1) == 0) ? 1.0 : -1.0;
    return side * 0.11 + 0.04 * sin(float(idx) * 1.73);
}

vec3 bulbPalette(int idx)
{
    if (uLightsTheme == 1) { // Warm White & Candlelight Gold
        int m = posMod(idx, 3);
        if (m == 0) return vec3(1.00, 0.84, 0.50);
        if (m == 1) return vec3(1.00, 0.94, 0.78);
        return vec3(1.00, 0.74, 0.36);
    }
    if (uLightsTheme == 2) { // Ice Blue & Frost Silver
        int m = posMod(idx, 3);
        if (m == 0) return vec3(0.32, 0.76, 1.00);
        if (m == 1) return vec3(0.90, 0.96, 1.00);
        return vec3(0.52, 0.88, 1.00);
    }
    if (uLightsTheme == 3) { // Candy Cane
        return (posMod(idx, 2) == 0) ? vec3(1.00, 0.14, 0.18) : vec3(1.00, 0.96, 0.92);
    }
    if (uLightsTheme == 4) { // KDE Accent + Festive Gold/White
        int m = posMod(idx, 3);
        if (m == 0) return clamp(uAccentColor, vec3(0.15), vec3(1.0));
        if (m == 1) return mix(uAccentColor, vec3(1.0, 0.93, 0.76), 0.58);
        return mix(uAccentColor, vec3(1.0, 0.28, 0.25), 0.32);
    }
    // Classic Jewel-Toned Christmas C7
    int m = posMod(idx, 5);
    if (m == 0) return vec3(1.00, 0.16, 0.16); // Ruby red
    if (m == 1) return vec3(1.00, 0.78, 0.22); // Warm gold
    if (m == 2) return vec3(0.16, 0.90, 0.38); // Festive emerald
    if (m == 3) return vec3(0.22, 0.62, 1.00); // Winter sapphire
    return vec3(1.00, 0.88, 0.62);             // Incandescent warm white
}

// Evaluates the static Christmas garland (pine boughs, snow frost, gold tinsel, bows, holly, sockets)
vec4 renderStaticGarland(vec2 px, float bulbSpacing)
{
    float wireY = garlandY(px.x);
    float dy = px.y - wireY;
    float phaseX = (px.x / FESTOON_WIDTH) * TWO_PI;

    vec3 rgb = vec3(0.0);
    float alpha = 0.0;

    // 1. Layered evergreen pine garland (seamlessly periodic over FESTOON_WIDTH)
    float bushBack = 3.5 + 0.80 * sin(phaseX * 11.0 + 0.4) + 0.50 * cos(phaseX * 19.0);
    float needle1 = 0.5 + 0.5 * sin(phaseX * 22.0 - abs(dy) * 1.55);
    float needle2 = 0.5 + 0.5 * sin(phaseX * 31.0 - abs(dy) * 1.95 + 1.7);

    float backDist = abs(dy) - bushBack * (0.60 + 0.40 * needle1);
    float backMask = 1.0 - smoothstep(-0.6, 0.9, backDist);

    float bushFront = 2.6 + 0.65 * sin(phaseX * 15.0 + 2.1);
    float frontDist = abs(dy) - bushFront * (0.54 + 0.46 * needle2);
    float frontMask = 1.0 - smoothstep(-0.5, 0.85, frontDist);

    float stemMask = 1.0 - smoothstep(0.55, 1.35, abs(dy));

    vec3 pineDark = vec3(0.04, 0.14, 0.06);
    vec3 pineMid = vec3(0.09, 0.28, 0.12);
    vec3 pineTip = vec3(0.16, 0.42, 0.17);

    vec3 garlandCol = mix(pineDark, pineMid, 0.35 + 0.65 * needle1);
    garlandCol = mix(garlandCol, pineTip, frontMask * (0.35 + 0.65 * needle2));
    garlandCol = mix(garlandCol, vec3(0.06, 0.11, 0.06), stemMask * 0.65);

    // Subtle snow-frosted needle tips along upper edge (dy < 0 is top of strip)
    float frost = smoothstep(-0.2, -2.5, dy) * smoothstep(0.45, 0.92, needle2) * backMask;
    garlandCol = mix(garlandCol, vec3(0.88, 0.94, 0.99), frost * 0.55);

    rgb = garlandCol;
    alpha = max(backMask * 0.96, stemMask * 0.98);

    // 2. Woven gold metallic tinsel strand wrapping around the garland
    float ribbonWave = sin(phaseX * 5.0);
    float ribbonInFront = smoothstep(-0.18, 0.28, cos(phaseX * 5.0));
    float ribbonDist = abs(dy - ribbonWave * 2.05);
    float ribbonMask = (1.0 - smoothstep(0.42, 1.10, ribbonDist)) * ribbonInFront * smoothstep(0.08, 0.45, alpha);
    float ribbonSheen = 1.0 - smoothstep(0.0, 0.55, ribbonDist);
    vec3 goldCol = mix(vec3(0.70, 0.48, 0.10), vec3(1.00, 0.90, 0.52), ribbonSheen);
    rgb = mix(rgb, goldCol, ribbonMask * 0.92);
    alpha = max(alpha, ribbonMask * 0.95);

    // 3. Holly berry cluster at the bottom dip of each festoon (x = 54, 162, ...)
    float dipDx = mod(px.x, FESTOON_WIDTH) - FESTOON_WIDTH * 0.5;
    vec2 hp = vec2(dipDx, px.y - 9.0);
    if (abs(hp.x) < 6.5 && abs(hp.y) < 5.5) {
        // Tiny flanking holly leaves
        vec2 leafP = vec2(abs(hp.x) - 2.6, hp.y - 0.1 * abs(hp.x));
        float leafMask = 1.0 - smoothstep(0.75, 1.05, length(vec2(leafP.x / 2.4, leafP.y / 1.15)));
        vec3 hollyLeafCol = mix(vec3(0.04, 0.22, 0.08), vec3(0.12, 0.40, 0.16), smoothstep(0.8, -0.8, leafP.y));
        rgb = mix(rgb, hollyLeafCol, leafMask * 0.95);
        alpha = max(alpha, leafMask * 0.96);

        // 3 glossy crimson berries
        vec2 bOff[3] = vec2[3](vec2(-1.45, 0.75), vec2(1.45, 0.75), vec2(0.0, -1.05));
        for (int i = 0; i < 3; i++) {
            vec2 bd = hp - bOff[i];
            float r = length(bd);
            float bMask = 1.0 - smoothstep(1.15, 1.55, r);
            if (bMask > 0.001) {
                float shade = clamp(1.0 - r * 0.45, 0.25, 1.0);
                float spec = 1.0 - smoothstep(0.15, 0.65, length(bd - vec2(-0.42, -0.45)));
                vec3 berryCol = mix(vec3(0.45, 0.02, 0.04), vec3(0.95, 0.10, 0.12), shade) + vec3(0.85) * spec * 0.7;
                rgb = mix(rgb, clamp(berryCol, 0.0, 1.0), bMask);
                alpha = max(alpha, bMask * 0.98);
            }
        }
    }

    // 4. Festive crimson velvet bow at each festoon pinch point (x = 0, 108, ...)
    float pinchDx = mod(px.x + FESTOON_WIDTH * 0.5, FESTOON_WIDTH) - FESTOON_WIDTH * 0.5;
    vec2 bp = vec2(pinchDx, px.y - 3.6);
    if (abs(bp.x) < 7.5 && abs(bp.y) < 7.5) {
        // Ribbon tails hanging down
        float tailCenter = 0.75 + max(bp.y, 0.0) * 0.36;
        float tailW = 1.0 - smoothstep(0.65, 1.15, abs(abs(bp.x) - tailCenter));
        float tailY = smoothstep(0.3, 1.0, bp.y) * (1.0 - smoothstep(4.6, 5.8, bp.y));
        float tailMask = tailW * tailY;
        vec3 tailCol = mix(vec3(0.50, 0.03, 0.06), vec3(0.82, 0.09, 0.12), 1.0 - clamp(bp.y / 6.0, 0.0, 1.0));
        rgb = mix(rgb, tailCol, tailMask * 0.96);
        alpha = max(alpha, tailMask * 0.96);

        // Symmetric bow loops
        float ax = abs(bp.x);
        float flare = mix(0.65, 1.25, clamp((ax - 0.6) / 4.2, 0.0, 1.0));
        vec2 lp = vec2(ax - 2.8, bp.y + 0.12 * ax);
        float lDist = length(vec2(lp.x / 2.55, lp.y / (1.75 * flare)));
        float loopMask = 1.0 - smoothstep(0.80, 1.08, lDist);
        float crease = smoothstep(0.15, 0.85, abs(lp.y) / (1.5 * flare));
        float loopHi = (1.0 - smoothstep(0.0, 0.85, lDist)) * smoothstep(0.8, -0.8, lp.y);
        vec3 loopCol = mix(vec3(0.55, 0.03, 0.06), vec3(0.95, 0.13, 0.16), 0.35 + 0.45 * crease + 0.35 * loopHi);
        rgb = mix(rgb, loopCol, loopMask * 0.98);
        alpha = max(alpha, loopMask * 0.98);

        // Center bow knot
        float kDist = length(bp / vec2(1.35, 1.10));
        float knotMask = 1.0 - smoothstep(0.80, 1.10, kDist);
        vec3 knotCol = mix(vec3(0.58, 0.03, 0.06), vec3(1.00, 0.22, 0.22), 1.0 - clamp(kDist, 0.0, 1.0));
        rgb = mix(rgb, knotCol, knotMask);
        alpha = max(alpha, knotMask * 0.99);
    }

    // 5. Tilted bulb socket with dark green body and brass collar
    float bulbIdxFloat = floor(px.x / bulbSpacing);
    int bulbIdx = int(bulbIdxFloat);
    float bulbCenterX = (bulbIdxFloat + 0.5) * bulbSpacing;
    vec2 anchor = vec2(bulbCenterX, garlandY(bulbCenterX) + 0.9);
    vec2 sp = rot2(-bulbTilt(bulbIdx)) * (px - anchor);

    if (abs(sp.x) < 3.0 && sp.y > -1.0 && sp.y < 4.0) {
        float halfW = mix(1.65, 1.95, smoothstep(1.6, 2.8, sp.y));
        float sx = 1.0 - smoothstep(halfW - 0.35, halfW + 0.35, abs(sp.x));
        float sy = smoothstep(-0.35, 0.25, sp.y) * (1.0 - smoothstep(2.75, 3.30, sp.y));
        float socketMask = sx * sy;
        if (socketMask > 0.001) {
            float cylShade = 0.55 + 0.45 * cos(clamp(sp.x / halfW, -1.0, 1.0) * 1.4);
            float collar = smoothstep(2.05, 2.35, sp.y);
            vec3 bodyCol = vec3(0.08, 0.16, 0.10) * cylShade;
            vec3 brassCol = vec3(0.76, 0.58, 0.22) * (0.65 + 0.45 * cylShade);
            vec3 socketCol = mix(bodyCol, brassCol, collar);
            rgb = mix(rgb, socketCol, socketMask * 0.98);
            alpha = max(alpha, socketMask * 0.98);
        }
    }

    return vec4(rgb, alpha);
}

void main()
{
    if (uHasLightsTex == 1) {
        vec2 tiledUv = vec2((vUv.x * uStripSize.x + uOriginPx) / max(uTileWidth, 16.0), vUv.y);
        float softTexW = uWindBias / (75.0 + 0.85 * abs(uWindBias));
        if (abs(uWindBias) > 0.5) {
            float period = mod(tiledUv.x, 1.0);
            float arch = 4.0 * period * (1.0 - period);
            float flutter = sin(uTime * 2.1 + floor(tiledUv.x) * 1.73) * clamp(abs(softTexW) * 0.012, 0.0, 0.012);
            tiledUv.x -= arch * (softTexW * 0.020 + flutter) * smoothstep(0.15, 0.85, 1.0 - vUv.y);
        }
        vec4 tex = texture(uLightsTex, tiledUv);
        if (tex.a < 0.004) {
            discard;
        }

        float bulbSegment = floor(tiledUv.x * 6.0);
        if (uGarlandClip.y > uGarlandClip.x) {
            float texScale = max(0.25, uStripSize.y / 38.0);
            float localPxX = (vUv.x * uStripSize.x + uOriginPx) / texScale;
            if (localPxX < uGarlandClip.x || localPxX > uGarlandClip.y) {
                discard;
            }
            float texFade = 1.0;
            if (uGarlandClip.z > 0.05) {
                texFade *= smoothstep(uGarlandClip.x, uGarlandClip.x + uGarlandClip.z, localPxX);
            }
            if (uGarlandClip.w > 0.05) {
                texFade *= smoothstep(uGarlandClip.y, uGarlandClip.y - uGarlandClip.w, localPxX);
            }
            tex.a *= texFade;
            if (tex.a < 0.004) {
                discard;
            }
        }
        float phase = (uLightsPattern == 1) ? (-bulbSegment * 0.85) : (bulbSegment * 2.39996);
        float speed = (uLightsPattern == 1) ? (uTwinkleSpeed * 1.45) : uTwinkleSpeed;
        float wave = 0.5 + 0.5 * sin(uTime * speed + phase);
        float shimmer = 0.5 + 0.5 * sin(uTime * speed * 1.7 + phase * 1.9);
        float audioWave = 0.5 + 0.5 * sin(uTime * max(1.2, uTwinkleSpeed * 1.35) - bulbSegment * 0.72);
        float twinkle = (uLightsPattern == 3)
                            ? clamp(0.18 + uAudioBass * 0.68 + uAudioLevel * (0.28 + 0.35 * audioWave), 0.14, 1.35)
                            : ((uLightsPattern == 2) ? (0.85 + 0.15 * wave) : smoothstep(0.10, 0.92, wave));
        if (uLightsPattern != 3 && (uAudioLevel > 0.001 || uAudioBass > 0.001)) {
            twinkle = clamp(twinkle + uAudioLevel * 0.22 + uAudioBass * 0.32, 0.12, 1.35);
        }

        float lum = dot(tex.rgb, vec3(0.299, 0.587, 0.114));
        float bulbMask = smoothstep(0.22, 0.72, lum);
        float glowBoost = mix(1.0, 0.35 + 1.20 * twinkle + 0.15 * shimmer * twinkle, bulbMask);
        vec3 warmLift = vec3(1.0, 0.94, 0.80) * pow(twinkle, 2.4) * bulbMask * 0.18;
        vec3 litRgb = clamp((tex.rgb * glowBoost + warmLift) * uBrightness, 0.0, 1.0);
        float litAlpha = clamp(tex.a * mix(1.0, 0.74 + 0.26 * twinkle, bulbMask), 0.0, 1.0);
        fragColor = vec4(litRgb, litAlpha);
        return;
    }

    float lightsScale = max(0.25, uStripSize.y / 38.0);
    vec2 px = vec2(vUv.x * uStripSize.x + uOriginPx, vUv.y * uStripSize.y) / lightsScale;
    float bulbSpacing = FESTOON_WIDTH / 4.0;

    float absWind = abs(uWindBias);
    float softWind = uWindBias / (75.0 + 0.85 * absWind);
    vec2 wirePx = px;
    if (uRenderPass != 1 && absWind > 0.5) {
        float periodX = mod(px.x, FESTOON_WIDTH) / FESTOON_WIDTH;
        float loopIdx = floor(px.x / FESTOON_WIDTH);
        float arch = 4.0 * periodX * (1.0 - periodX);
        float gustFlutter = sin(uTime * 2.1 + loopIdx * 1.73) * clamp(abs(softWind) * 1.1, 0.0, 1.1);
        float shiftX = arch * (softWind * 3.0 + gustFlutter);
        float shiftY = arch * clamp(abs(softWind) * 1.1, 0.0, 1.1) * smoothstep(0.0, 2.5, px.y);
        wirePx = vec2(px.x - shiftX, px.y + shiftY);
    }

    vec3 outRgb = vec3(0.0);
    float outAlpha = 0.0;

    if (uRenderPass == 2) {
        vec4 bakedWire = texture(uLightsTex, vec2(wirePx.x / FESTOON_WIDTH, 1.0 - clamp(wirePx.y / 38.0, 0.0, 1.0)));
        outRgb = bakedWire.rgb;
        outAlpha = bakedWire.a;
        if (px.y > 38.0) {
            if (outAlpha < 0.004) {
                discard;
            }
            fragColor = vec4(outRgb, outAlpha);
            return;
        }
    } else {
        vec4 staticGarland = renderStaticGarland(wirePx, bulbSpacing);
        outRgb = staticGarland.rgb;
        outAlpha = staticGarland.a;

        if (uRenderPass == 1) {
            if (outAlpha < 0.004) {
                discard;
            }
            fragColor = vec4(outRgb, outAlpha);
            return;
        }
    }

    bool hasClipBounds = (uRenderPass != 1 && uGarlandClip.y > uGarlandClip.x);
    float garlandMask = 1.0;
    if (hasClipBounds) {
        if (px.x < uGarlandClip.x || px.x > uGarlandClip.y) {
            garlandMask = 0.0;
        } else {
            if (uGarlandClip.z > 0.05) {
                garlandMask *= smoothstep(uGarlandClip.x, uGarlandClip.x + uGarlandClip.z, px.x);
            }
            if (uGarlandClip.w > 0.05) {
                garlandMask *= smoothstep(uGarlandClip.y, uGarlandClip.y - uGarlandClip.w, px.x);
            }
        }
    }
    outRgb *= garlandMask;
    outAlpha *= garlandMask;

    // Dynamic C7 stained-glass bulbs, overlapping bloom halos, and 4-point Christmas sparkles
    int baseBulbIdx = int(floor(px.x / bulbSpacing));

    vec3 accumHaloRgb = vec3(0.0);
    float accumHaloAlpha = 0.0;
    vec3 accumStarRgb = vec3(0.0);
    float accumStarAlpha = 0.0;

    vec3 topBulbRgb = vec3(0.0);
    float topBulbMask = 0.0;

    for (int o = -1; o <= 1; o++) {
        int idx = baseBulbIdx + o;
        float idxF = float(idx);
        float cx = (idxF + 0.5) * bulbSpacing;
        if (hasClipBounds && (cx < uGarlandClip.x + 5.5 || cx > uGarlandClip.y - 5.5)) {
            continue;
        }
        float bulbPeriod = (float(posMod(idx, 4)) + 0.5) * 0.25;
        float bulbArch = 4.0 * bulbPeriod * (1.0 - bulbPeriod);
        float loopIdx = floor(cx / FESTOON_WIDTH);
        float bulbFlutter = sin(uTime * 2.1 + loopIdx * 1.73) * clamp(abs(softWind) * 1.1, 0.0, 1.1);
        float bShiftX = (absWind > 0.5) ? bulbArch * (softWind * 3.0 + bulbFlutter) : 0.0;
        float bShiftY = (absWind > 0.5) ? bulbArch * clamp(abs(softWind) * 1.1, 0.0, 1.1) : 0.0;
        float pendulum = (absWind > 0.5)
            ? (softWind * 0.22 +
               sin(uTime * 2.35 + idxF * 1.93) * clamp(abs(softWind) * 0.10, 0.0, 0.10))
            : 0.0;
        float tilt = bulbTilt(idx) - pendulum;
        vec2 anchor = vec2(cx + bShiftX, garlandY(cx) + 0.9 - bShiftY);

        // World-space center of the glowing glass bulb
        vec2 bulbWorldCenter = anchor + rot2(tilt) * vec2(0.0, 6.4);
        vec2 dHalo = px - bulbWorldCenter;
        if (abs(dHalo.x) > 22.0 || abs(dHalo.y) > 22.0) {
            continue;
        }

        float phase = (uLightsPattern == 1) ? (-idxF * 0.85) : (idxF * 2.17);
        float speed = (uLightsPattern == 1) ? (uTwinkleSpeed * 1.45) : uTwinkleSpeed;
        float w1 = 0.5 + 0.5 * sin(uTime * speed + phase);
        float w2 = 0.5 + 0.5 * sin(uTime * speed * 1.63 + phase * 1.7 + 1.1);
        float wave = (uLightsPattern == 0) ? mix(w1, w2, 0.28) : w1;

        float twinkle = (uLightsPattern == 2) ? (0.86 + 0.14 * wave)
                      : ((uLightsPattern == 1) ? smoothstep(0.10, 0.92, wave) : smoothstep(0.06, 0.92, wave));
        float audioBoost = uAudioLevel * 0.22 + uAudioBass * 0.32;
        float intensity;
        if (uLightsPattern == 3) {
            float ripple = 0.5 + 0.5 * sin(uTime * max(1.2, uTwinkleSpeed * 1.4) - idxF * 0.65);
            intensity = clamp(0.18 + uAudioBass * 0.68 + uAudioLevel * (0.28 + 0.35 * ripple), 0.14, 1.35);
        } else {
            intensity = (uLightsPattern == 2) ? (0.82 + 0.18 * twinkle) : (0.16 + 0.84 * twinkle);
            if (uAudioLevel > 0.001 || uAudioBass > 0.001) {
                intensity = clamp(intensity + audioBoost, 0.14, 1.35);
            }
        }

        vec3 bColor = bulbPalette(idx) * uBrightness;

        // Soft multi-layer bloom halo with smooth fade to zero before cutoff
        float distHalo = length(dHalo);
        float edgeFade = smoothstep(21.5, 9.0, distHalo);
        float haloRadiusScale = 1.0 + uAudioBass * 0.28;
        float rOuterSq = (distHalo * distHalo) / (225.0 * haloRadiusScale * haloRadiusScale);
        float rInnerSq = (distHalo * distHalo) / (42.25 * haloRadiusScale);
        float halo = (exp(-rOuterSq * 2.5) * 0.62 + exp(-rInnerSq * 2.4) * 0.45) *
                     intensity * (1.0 + uAudioBass * 0.35) * edgeFade;

        vec3 haloTint = mix(bColor * 1.12, vec3(1.0, 0.95, 0.82), 0.16 * clamp(intensity, 0.0, 1.2));
        accumHaloRgb += haloTint * halo;
        accumHaloAlpha = max(accumHaloAlpha, clamp(halo * 0.78, 0.0, 0.92));

        // Crisp 4-point Christmas starburst glint at high brightness
        float starPower = pow(clamp(intensity + uAudioBass * 0.22, 0.0, 1.25), 2.4);
        if (starPower > 0.15 && distHalo < 13.0) {
            float rayX = exp(-abs(dHalo.y) * 1.55) * exp(-abs(dHalo.x) * 0.24);
            float rayY = exp(-abs(dHalo.x) * 1.55) * exp(-abs(dHalo.y) * 0.24);
            float coreGlint = exp(-distHalo * distHalo * 0.22);
            float star = (rayX + rayY) * 0.42 + coreGlint * 0.35;
            star *= starPower * smoothstep(12.5, 4.0, distHalo);
            vec3 starCol = mix(bColor, vec3(1.0, 0.98, 0.90), 0.78);
            accumStarRgb += starCol * star;
            accumStarAlpha = max(accumStarAlpha, star * 0.75);
        }

        // Classic tapered C7 teardrop glass bulb
        vec2 bp = rot2(-tilt) * (px - anchor);
        if (abs(bp.x) < 4.5 && bp.y > 2.2 && bp.y < 12.2) {
            float t = clamp((bp.y - 2.8) / 8.6, 0.0, 1.0);
            float taper = mix(1.10, 0.42, t);
            vec2 q = vec2(bp.x / (3.05 * taper), (bp.y - 6.7) / 4.4);
            float rBulbSq = dot(q, q);
            float rBulb = sqrt(rBulbSq);
            float glassBody = 1.0 - smoothstep(0.76, 1.04, rBulb);

            if (glassBody > topBulbMask) {
                float filament = exp(-dot(q - vec2(0.0, -0.10), q - vec2(0.0, -0.10)) * 7.5);
                float edgeDepth = smoothstep(0.25, 0.98, rBulb);
                float glassSpec = exp(-dot((q - vec2(-0.36, -0.32)) * vec2(2.6, 1.5),
                                           (q - vec2(-0.36, -0.32)) * vec2(2.6, 1.5)) * 2.4);

                vec3 dimGlass = bColor * (0.30 + 0.55 * intensity) * (1.0 - 0.28 * edgeDepth);
                vec3 litCore = mix(bColor * 1.05, vec3(1.0, 0.97, 0.86), filament * (0.55 + 0.40 * intensity));
                vec3 bulbCol = mix(dimGlass, litCore, intensity);
                bulbCol += vec3(1.0, 0.98, 0.95) * glassSpec * (0.28 + 0.35 * intensity);

                topBulbRgb = clamp(bulbCol, 0.0, 1.0);
                topBulbMask = glassBody;
            }
        }
    }

    // Composite bloom halo behind garland AND add soft colored bounce light onto pine needles
    if (accumHaloAlpha > 0.004) {
        vec3 haloRgb = clamp(accumHaloRgb / max(accumHaloAlpha, 0.28), 0.0, 1.0);
        vec3 bouncedGarland = clamp(outRgb + accumHaloRgb * 0.42, 0.0, 1.0);
        outRgb = mix(haloRgb, bouncedGarland, smoothstep(0.0, 0.45, outAlpha));
        outAlpha = max(outAlpha, clamp(accumHaloAlpha, 0.0, 0.88));
    }

    // Composite vivid C7 stained-glass bulb on top
    if (topBulbMask > 0.004) {
        outRgb = mix(outRgb, topBulbRgb, topBulbMask);
        outAlpha = max(outAlpha, topBulbMask * 0.99);
    }

    // Add 4-point holiday starburst sparkle over the lit core
    if (accumStarAlpha > 0.004) {
        outRgb = clamp(outRgb + accumStarRgb * 0.72, 0.0, 1.0);
        outAlpha = max(outAlpha, clamp(accumStarAlpha, 0.0, 0.92));
    }

    if (hasClipBounds) {
        float quadStartPx = uOriginPx / lightsScale;
        float quadEndPx = (uOriginPx + uStripSize.x) / lightsScale;
        float outerGlowFade = 1.0;
        if (uGarlandClip.z > 0.05 && quadStartPx < uGarlandClip.x - 0.5) {
            outerGlowFade *= smoothstep(quadStartPx, uGarlandClip.x, px.x);
        }
        if (uGarlandClip.w > 0.05 && quadEndPx > uGarlandClip.y + 0.5) {
            outerGlowFade *= smoothstep(quadEndPx, uGarlandClip.y, px.x);
        }
        outAlpha *= mix(1.0, outerGlowFade, 1.0 - garlandMask);
    }

    if (outAlpha < 0.004) {
        discard;
    }
    fragColor = vec4(outRgb, outAlpha);
}
