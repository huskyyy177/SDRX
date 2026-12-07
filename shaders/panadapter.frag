#version 440

layout(location = 0) in vec2 vUv;
layout(location = 1) in float vMode;

layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform Params
{
    vec4 p0; // split fraction, dB min, dB max, spectrum pixel height
    vec4 p1; // pixel width, color trace enabled, peak hold enabled, waterfall write fraction
    vec4 p2;
};

layout(binding = 1) uniform sampler2D uSpectrum;
layout(binding = 2) uniform sampler2D uWaterfall;
layout(binding = 3) uniform sampler2D uColormap;
layout(binding = 4) uniform sampler2D uPeak;
layout(binding = 5) uniform sampler2D uSpectrumColors;

float curveY(float db)
{
    return (1.0 - clamp((db - p0.y) / max(p0.z - p0.y, 0.001), 0.0, 1.0)) * p0.w;
}

float segmentDistance(vec2 point, vec2 begin, vec2 end)
{
    vec2 direction = end - begin;
    float t = clamp(dot(point - begin, direction) / max(dot(direction, direction), 0.0001), 0.0, 1.0);
    return length(point - begin - direction * t);
}

float traceCoverage(sampler2D signalTexture, vec2 uv)
{
    float dx = 1.0 / max(p1.x, 1.0);
    float previous = curveY(texture(signalTexture, vec2(max(0.0, uv.x - dx), 0.5)).r);
    float current = curveY(texture(signalTexture, vec2(uv.x, 0.5)).r);
    float next = curveY(texture(signalTexture, vec2(min(1.0, uv.x + dx), 0.5)).r);
    vec2 point = vec2(0.0, uv.y * p0.w);
    float distancePx = min(segmentDistance(point, vec2(-1.0, previous), vec2(0.0, current)),
                           segmentDistance(point, vec2(0.0, current), vec2(1.0, next)));
    return 1.0 - smoothstep(0.35, 1.35, distancePx);
}

void main()
{
    if (vMode < 0.5) {
        float db = texture(uSpectrum, vec2(vUv.x, 0.5)).r;
        float y = curveY(db);
        float fill = smoothstep(y - 0.5, y + 1.0, vUv.y * p0.w);
        float strength = clamp((db - p0.y) / max(p0.z - p0.y, 0.001), 0.0, 1.0);
        vec3 background = mix(vec3(0.031, 0.045, 0.064), vec3(0.017, 0.026, 0.041), vUv.y);
        if (p2.x > 1.5) background = mix(vec3(0.86, 0.90, 0.94), vec3(0.97, 0.98, 0.99), vUv.y);
        else if (p2.x > 0.5) background = mix(vec3(0.080, 0.084, 0.098), vec3(0.036, 0.038, 0.045), vUv.y);
        vec3 color = background;
        if (p1.y > 0.5) {
            float paletteX = p1.y < 1.5 ? strength : (p1.y < 2.5 ? 1.0 - vUv.y : 0.70);
            vec3 fillColor = texture(uSpectrumColors, vec2(paletteX, 0.5)).rgb;
            color = mix(background, fillColor, fill * (p1.y < 2.5 ? 0.88 : 0.58));
        }
        if (p1.z > 0.5) {
            color = mix(color, vec3(0.94, 0.70, 0.28), traceCoverage(uPeak, vUv) * 0.78);
        }
        vec3 traceColor = p1.y > 0.5 ? vec3(0.90, 0.96, 1.0) : vec3(0.58, 0.91, 0.81);
        if (p2.x > 1.5) traceColor = vec3(0.03, 0.24, 0.30);
        else if (p2.x > 0.5 && p1.y <= 0.5) traceColor = vec3(0.64, 0.80, 1.0);
        color = mix(color, traceColor, traceCoverage(uSpectrum, vUv));
        fragColor = vec4(color, 1.0);
    } else {
        // Address the ring explicitly and sample row centers to avoid wrap seams.
        float rows = float(textureSize(uWaterfall, 0).y);
        float row = floor(vUv.y * rows);
        float historyY = fract(p1.w - (row + 0.5) / rows);
        float db = texture(uWaterfall, vec2(vUv.x, historyY)).r;
        float t = clamp((db - p2.y) / max(p2.z - p2.y, 0.001), 0.0, 1.0);
        fragColor = vec4(texture(uColormap, vec2(t, 0.5)).rgb, 1.0);
    }
}
