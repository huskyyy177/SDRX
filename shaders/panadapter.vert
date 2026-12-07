#version 440

layout(location = 0) in vec2 aPosition;
layout(location = 1) in vec2 aUv;
layout(location = 2) in float aMode;

layout(location = 0) out vec2 vUv;
layout(location = 1) out float vMode;

void main()
{
    gl_Position = vec4(aPosition, 0.0, 1.0);
    vUv = aUv;
    vMode = aMode;
}
