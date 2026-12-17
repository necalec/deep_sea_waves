float edgeMetric(uint index, uint edge)
{
    uint packed = edgeData[5u * index + (edge >> 1u)];
    uint quantized = (edge & 1u) == 0u
        ? packed & 0xffffu
        : packed >> 16u;
    return float(quantized) * geometry.x;
}

uint cellIndex()
{
    uint groupIndex = gl_WorkGroupID.y * counts.y + gl_WorkGroupID.x;
    return groupIndex * gl_WorkGroupSize.x + gl_LocalInvocationID.x;
}

bool isWet(uint index)
{
    return (cells[index].neighboursAndFlags.w & 0x80000000u) != 0u;
}

vec3 edgeNormal(uint index, uint edge)
{
    vec2 uv = 2.0 * unpackUnorm2x16(edgeData[5u * index + 2u + edge]) - 1.0;
    vec3 n = vec3(uv, 1.0 - abs(uv.x) - abs(uv.y));
    n.xy -= sign(uv) * max(0.0, -n.z);
    uint flags = edgeData[5u * index + 1u];
    return (flags & (1u << (16u + edge))) == 0u ? normalize(n) : -normalize(n);
}

vec3 parallelTransport(vec3 v, vec3 from, vec3 to)
{
    v -= from * dot(v, from);
    return v - (from + to) * (dot(v, to) / (1.0 + dot(from, to)));
}

vec4 faceState(uint index, uint across, vec4 value, vec4 opposite, vec3 mid)
{
    vec4 upstream = vec4(0.0);
    for (uint i = 0u; i < 3u; ++i) {
        uint other = cells[index].neighboursAndFlags[i];
        if (other == across)
            continue;
        if (!isWet(other))
            return value;
        vec4 neighbour = INPUT_STATE[other];
        neighbour.yzw = parallelTransport(neighbour.yzw, cells[other].centerAndDepth.xyz, mid);
        upstream += neighbour;
    }
    vec4 backward = 2.0 * value - upstream;
    vec4 forward = opposite - value;
    vec4 slope = 0.5 * (sign(backward) + sign(forward))
               * min(abs(backward), abs(forward));
    return value + 0.5 * slope;
}

vec4 spatialOperator(uint index)
{
    CellGpu cell = cells[index];
    vec3 center = cell.centerAndDepth.xyz;
    vec4 value = INPUT_STATE[index];
    float leftDepth = cell.centerAndDepth.w;
    vec4 result = vec4(0.0);

    for (uint edge = 0u; edge < 3u; ++edge) {
        uint other = cell.neighboursAndFlags[edge];
        vec3 rightCenter = cells[other].centerAndDepth.xyz;
        vec3 normal = edgeNormal(index, edge);
        vec3 mid = center + rightCenter;
        mid = normalize(mid - normal * dot(normal, mid));

        vec4 left = value;
        left.yzw = parallelTransport(left.yzw, center, mid);
        vec4 right;
        float rightDepth;
        if (isWet(other)) {
            right = INPUT_STATE[other];
            right.yzw = parallelTransport(right.yzw, rightCenter, mid);
            rightDepth = cells[other].centerAndDepth.w;
            vec4 originalLeft = left;
            left = faceState(index, other, originalLeft, right, mid);
            right = faceState(other, index, right, originalLeft, mid);
        } else {
            right = left;
            right.yzw -= 2.0 * normal * dot(right.yzw, normal);
            rightDepth = leftDepth;
        }

        float dischargeLeft = dot(left.yzw, normal);
        float dischargeRight = dot(right.yzw, normal);
#ifdef NONLINEAR
        float minimumDepth = max(sourceShape.w, 1.0e-4);
        float hLeft = max(minimumDepth, leftDepth + left.x);
        float hRight = max(minimumDepth, rightDepth + right.x);
        vec3 velocityLeft = left.yzw / hLeft;
        vec3 velocityRight = right.yzw / hRight;
        float speed = max(abs(dischargeLeft) / hLeft + sqrt(physics.y * hLeft),
                          abs(dischargeRight) / hRight + sqrt(physics.y * hRight));
        float pressureDepth = max(minimumDepth, leftDepth + value.x);
#else
        float speed = sqrt(physics.y * max(leftDepth, rightDepth));
        float pressureDepth = leftDepth;
#endif
        float massFlux = 0.5 * (dischargeLeft + dischargeRight)
                       - 0.5 * speed * (right.x - left.x);
        vec3 momentumFlux = physics.y * pressureDepth
                          * (0.5 * (left.x + right.x) - value.x) * normal
                          - 0.5 * speed * (right.yzw - left.yzw);
#ifdef NONLINEAR
        momentumFlux += 0.5 * (dischargeLeft * velocityLeft
                             + dischargeRight * velocityRight);
#endif
        result -= edgeMetric(index, edge)
                * vec4(massFlux, parallelTransport(momentumFlux, mid, center));
    }
    return result;
}
