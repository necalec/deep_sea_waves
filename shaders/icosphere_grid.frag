#version 440

layout(std140, binding = 0) uniform buf {
    mat4 mvp;
    vec4 gridParameters;
};

layout(location = 0) out vec4 fragColor;

void main()
{
    fragColor = vec4(0.006, 0.020, 0.030, gridParameters.x);
}
