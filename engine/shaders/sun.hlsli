// Included after the Frame constants, shadowMap and shadowSampler in scene.hlsl.
// Only the sun has an orthographic map. Its depth is linear along the light ray.
float2 sunBlocker(float2 pixel, float z, float2 slope, float2 offset, float scale) {
    // Load a single stored depth. Interpolating across a silhouette would
    // invent a blocker between the caster and the background. Evaluate the
    // receiver at the texel center actually fetched, including the snap.
    float2 cell = floor(pixel + offset);
    float stored = shadowMap.Load(int3(int2(cell), 0));
    float receiver = saturate(z + dot(cell + .5 - pixel, slope));
    float gap = receiver - stored;
    // Bound each estimate so one distant layer cannot dominate a nearby one.
    return float2(clamp(gap * scale, 0, 24), gap > 0 ? 1 : 0);
}

float sunComparePair(float2 uv, float z, float2 slope, float2 texel, float2 offset) {
    float dz = dot(offset, slope);
    float2 duv = offset * texel;
    return shadowMap.SampleCmpLevelZero(shadowSampler, uv + duv, saturate(z + dz)) +
           shadowMap.SampleCmpLevelZero(shadowSampler, uv - duv, saturate(z - dz));
}

// z already includes the hard filter's receiver-plane margin. Both filters
// operate before the common map-edge fade. All offsets here are in texels.
float softSunVisibility(float2 uv, float z, float2 slope, float2 texel, float hard) {
    float2 size = round(rcp(texel));
    float2 pixel = uv * size;
    float scale = sunlight.w * size.x; // tan(half angle) * depth range / world texel size
    // Keep all raw loads inside the map, even at its outermost texels.
    float2 border = min(pixel, size - pixel) - .5;
    float search = min(min(border.x, border.y), min(24, z * scale));
    float visibility = hard;
    // Even the shallowest caster must be far enough from this receiver
    // to produce a wider filter. Bound depth change over the entire search,
    // including the rounding of blocker taps to texel centers.
    float maximumGap = z - post.w + (search + .5) * (abs(slope.x) + abs(slope.y));
    [branch] if (search > 1.75 && maximumGap * scale > 1.75) {
        // Probe both sides of an edge even when all nine center taps agree.
        // A small inner cross catches narrow casters inside the outer octagon.
        static const float2 probes[6] = {
            float2(.183, .071), float2(-.071, .183),
            float2(1, 0), float2(0, 1),
            float2(.7071, .7071), float2(-.7071, .7071)
        };
        float2 blockers = sunBlocker(pixel, z, slope, float2(0, 0), scale);
        [loop] for (int i = 0; i < 6; ++i) {
            float2 offset = probes[i] * search;
            blockers += sunBlocker(pixel, z, slope, offset, scale);
            blockers += sunBlocker(pixel, z, slope, -offset, scale);
        }
        float radius = min(search, blockers.x / max(1, blockers.y));
        [branch] if (radius > 1.75) {
            // Six points and their quarter turns form a fixed, centered 24-tap disk.
            // The projected sample positions approximate uniform-disk quantiles
            // across edge directions. No screen-space noise or frame rotation.
            static const float2 disk[6] = {
                float2(.22277, .12064), float2(-.20315, -.48558),
                float2(.36538, .79937), float2(-.69771, -.05070),
                float2(.55084, .43416), float2(-.87081, -.32397)
            };
            float sum = 0;
            [loop] for (int j = 0; j < 6; ++j) {
                float2 tap = disk[j] * radius;
                sum += sunComparePair(uv, z, slope, texel, tap);
                sum += sunComparePair(uv, z, slope, texel, float2(-tap.y, tap.x));
            }
            // The existing 3x3 kernel already spans about a two-texel disk radius.
            visibility = lerp(hard, sum / 24, smoothstep(1.75, 2.75, radius));
        }
    }
    return visibility;
}
