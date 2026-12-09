#pragma once
float perlinPostDither(float2 pixel)
{
    return (fract(sin(dot(pixel, float2(12.9898, 78.233))) * 43758.5453) - 0.5) * (1.5 / 255.0);
}
