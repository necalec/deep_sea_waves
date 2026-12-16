#version 440

layout(location = 0) in vec3 position;
layout(location = 1) in vec4 color;

layout(location = 0) out vec4 v_color;
layout(location = 1) flat out uint v_firstCell;
layout(location = 2) flat out float v_waveScale;
layout(location = 3) flat out float v_flatWater;
layout(location = 4) flat out uint v_childLevelShift;

layout(std140, binding = 0) uniform buf {
    mat4 mvp;
    vec4 gridParameters;
    vec4 waveParameters;
};

void main()
{
    v_color = color;
    v_firstCell = gl_InstanceIndex;
    v_waveScale = max(gridParameters.w, 1.0e-6);
    v_flatWater = gridParameters.z;
    v_childLevelShift = uint(max(waveParameters.x, 0.0) + 0.5);
    gl_Position = mvp * vec4(position, 1.0);
}
