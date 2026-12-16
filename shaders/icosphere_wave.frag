#version 440

layout(location = 0) in vec4 v_color;
layout(location = 1) flat in uint v_firstCell;
layout(location = 2) flat in float v_waveScale;
layout(location = 3) flat in float v_flatWater;
layout(location = 4) flat in uint v_childLevelShift;

layout(binding = 1) uniform sampler2D waveEta;

layout(location = 0) out vec4 fragColor;

vec3 wavePalette(float normalizedHeight)
{
    const vec3 deepTrough = vec3(0.294118, 0.000000, 0.800000);
    const vec3 trough = vec3(0.384314, 0.219608, 1.000000);
    const vec3 shallowTrough = vec3(0.000000, 0.470588, 1.000000);
    const vec3 nearZeroTrough = vec3(0.000000, 0.811765, 1.000000);
    const vec3 zeroWater = vec3(0.447059, 0.839216, 0.898039);
    const vec3 nearZeroCrest = vec3(1.000000, 0.941176, 0.000000);
    const vec3 shallowCrest = vec3(1.000000, 0.509804, 0.000000);
    const vec3 crest = vec3(1.000000, 0.094118, 0.219608);
    const vec3 highCrest = vec3(0.815686, 0.000000, 0.435294);

    float value = clamp(normalizedHeight, -1.0, 1.0);
    if (value < -0.30)
        return mix(deepTrough, trough, (value + 1.0) / 0.70);
    if (value < -0.05)
        return mix(trough, shallowTrough, (value + 0.30) / 0.25);
    if (value < -0.0025)
        return mix(shallowTrough, nearZeroTrough, (value + 0.05) / 0.0475);
    if (value < 0.0)
        return mix(nearZeroTrough, zeroWater, (value + 0.0025) / 0.0025);
    if (value < 0.0025)
        return mix(zeroWater, nearZeroCrest, value / 0.0025);
    if (value < 0.05)
        return mix(nearZeroCrest, shallowCrest, (value - 0.0025) / 0.0475);
    if (value < 0.30)
        return mix(shallowCrest, crest, (value - 0.05) / 0.25);
    return mix(crest, highCrest, (value - 0.30) / 0.70);
}

void main()
{
    const uint cellId = v_firstCell + uint(gl_PrimitiveID);
    const ivec2 dimensions = textureSize(waveEta, 0);
    const uint textureWidth = uint(dimensions.x);
    const uint shift = min(v_childLevelShift, 4u);
    const uint childCount = 1u << shift;
    const uint firstChild = cellId << shift;
    float packedValue = 0.0;
    bool hasWater = false;
    for (uint child = 0u; child < 16u; ++child) {
        if (child >= childCount)
            break;
        const uint sampleCell = firstChild + child;
        const ivec2 coordinate = ivec2(int(sampleCell % textureWidth),
                                       int(sampleCell / textureWidth));
        const float candidate = texelFetch(waveEta, coordinate, 0).r;
        if (abs(candidate) > 1.0e20)
            continue;
        if (!hasWater || abs(candidate) > abs(packedValue))
            packedValue = candidate;
        hasWater = true;
    }
    if (!hasWater) {
        fragColor = vec4(v_color.rgb, 1.0);
        return;
    }
    const float normalizedHeight = packedValue / max(v_waveScale, 1.0e-6);
    const vec3 waveColor = wavePalette(normalizedHeight);
    if (v_flatWater > 0.5) {
        fragColor = vec4(waveColor, 1.0);
    } else {
        const float overlay = clamp(abs(normalizedHeight) * 5.0, 0.0, 1.0);
        fragColor = vec4(mix(v_color.rgb, waveColor, overlay), 1.0);
    }
}
