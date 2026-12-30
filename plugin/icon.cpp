#include "icon.h"
#include <algorithm>
#include <math.h>
#include <memory>
#include <stdio.h>
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_MAX_DIMENSIONS 2048
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "stb_image.h"
#pragma GCC diagnostic pop

static constexpr int MaxSide = 1024, HueCount = 36;

static uint32_t GetShade(float hue, float lightness, float saturation, float* light)
{
    const float range = (1 - fabsf(2 * lightness - 1)) * saturation;
    uint32_t color = 0;
    *light = 0;
    for (const auto& [offset, weight] : { std::pair(0.0f, 0.2126f), { 8.0f, 0.7152f }, { 4.0f, 0.0722f } })
    {
        const float k = fmodf(offset + hue * 12, 12), c = lightness - range / 2 * std::max(-1.0f, std::min({ k - 3, 9 - k, 1.0f }));
        *light += weight * (c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f));
        color = color << 8 | (uint32_t)lroundf(c * 255);
    }
    return color;
}

uint32_t Icon_GetColor(const uint8_t* jpeg, size_t size)
{
    int width, height, channels;
    if (!stbi_info_from_memory(jpeg, size, &width, &height, &channels) || width > MaxSide || height > MaxSide)
        return 0;
    const std::unique_ptr<stbi_uc, void (*)(void*)> pixels(stbi_load_from_memory(jpeg, size, &width, &height, &channels, 3), stbi_image_free);
    if (pixels == nullptr)
        return 0;
    // what stands out most counts, in a small version of it
    static constexpr int columns = 96, rows = 54;
    float parts[HueCount] = {};
    for (int row = 0; row < rows; row++)
        for (int column = 0; column < columns; column++)
        {
            const int x0 = column * width / columns, x1 = std::max(x0 + 1, (column + 1) * width / columns);
            const int y0 = row * height / rows, y1 = std::max(y0 + 1, (row + 1) * height / rows);
            float c[3] = {};
            for (int y = y0; y < y1; y++)
                for (int x = x0; x < x1; x++)
                    for (int i = 0; i < 3; i++)
                        c[i] += pixels.get()[(y * width + x) * 3 + i];
            for (float& part : c)
                part /= 255.0f * (x1 - x0) * (y1 - y0);
            const float high = std::max({ c[0], c[1], c[2] }), range = high - std::min({ c[0], c[1], c[2] });
            if (range <= 0)
                continue;
            float hue = high == c[0] ? (c[1] - c[2]) / range : high == c[1] ? 2 + (c[2] - c[0]) / range : 4 + (c[0] - c[1]) / range;
            hue = hue < 0 ? hue + 6 : hue;
            parts[(int)(hue / 6 * HueCount) % HueCount] += range * range; // saturation * brightness
        }
    int best = 0;
    float most = 0;
    for (int i = 0; i < HueCount; i++)
        if (const float value = parts[i] + 0.6f * (parts[(i + HueCount - 1) % HueCount] + parts[(i + 1) % HueCount]); value > most)
        {
            best = i;
            most = value;
        }
    if (*std::max_element(parts, parts + HueCount) < 1) // it's almost gray
        return Icon_DefaultColor;
    float light;
    uint32_t color = 0;
    for (float lightness = 0.5f; lightness > 0; lightness -= 0.005f)
    {
        color = GetShade((best + 0.5f) / HueCount, lightness, 0.72f, &light);
        if (1.05f / (light + 0.05f) >= 5)
            break;
    }
    return color;
}

#ifndef ICON_TEST
uint32_t Icon_FindColor(uint64_t title)
{
    static constexpr size_t max_size = 0x100000;
    char path[64];
    snprintf(path, sizeof(path), "sdmc:/nx2-flow/cache/%016lx.jpg", (unsigned long)title);
    FILE* f = fopen(path, "rb");
    if (f == nullptr)
        return 0;
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    uint32_t color = 0;
    if (size > 0 && (size_t)size <= max_size)
    {
        const std::unique_ptr<uint8_t[]> data(new uint8_t[size]);
        rewind(f);
        if (fread(data.get(), 1, size, f) == (size_t)size)
            color = Icon_GetColor(data.get(), size);
    }
    fclose(f);
    return color;
}
#endif
