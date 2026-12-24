#version 440

layout(location = 0) in vec2 vUv;
layout(location = 1) in float vMode;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform AudioView
{
    vec4 extent;    // first bin, bin span, displayed rows, ring write position
    vec4 display;   // target pixel width and height, minimum dB, dB span
    vec4 gapColor;
};
layout(binding = 1) uniform sampler2D rows;
layout(binding = 2) uniform sampler2D palette;

void main()
{
    // Match the exact pixel footprint to the FFT and STFT clock. Keep
    // short bursts and interruption markers when showing a long interval.
    ivec2 size = textureSize(rows, 0);
    vec2 span = vec2(extent.y, extent.z);
    vec2 halfStep = 0.5 * span / display.xy;
    vec2 center = vec2(extent.x + 0.5, 0.0) + vUv * span;
    ivec2 first = clamp(ivec2(floor(center - halfStep + 0.0001)), ivec2(0), size - 1);
    ivec2 last = clamp(ivec2(ceil(center + halfStep - 0.0001)) - 1, first, size - 1);
    float db = -300.0;
    for (int i = first.y; i <= last.y; ++i) {
        int row = (int(extent.w) + i) % size.y;
        for (int k = first.x; k <= last.x; ++k)
            db = max(db, texelFetch(rows, ivec2(k, row), 0).r);
    }
    float t = clamp((db - display.z) / display.w, 0.0, 1.0);
    fragColor = db > 1000.0 ? gapColor : vec4(texture(palette, vec2(t, 0.5)).rgb, 1.0);
}
