#pragma once
// Fast integer color conversion, geometry transforms, and standby frame renderer.
// Designed for low CPU overhead on older/low-performance laptops.

#include <stdint.h>
#include <string.h>
#include <algorithm>

namespace usbcam {

inline uint8_t ClampByte(int v) {
    if (v < 0) return 0;
    if (v > 255) return 255;
    return static_cast<uint8_t>(v);
}

// Fast NV12 -> BGRA32 (BT.601 studio swing Y:16..235, UV:16..240)
// If flipY is true, writes bottom-up (required for positive-height DirectShow RGB32 DIBs).
inline void NV12ToBGRA32(const uint8_t* nv12, uint32_t width, uint32_t height,
                         uint8_t* dstBGRA, uint32_t dstStrideBytes, bool flipY = false) {
    const uint8_t* yPlane  = nv12;
    const uint8_t* uvPlane = nv12 + static_cast<size_t>(width) * height;

    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t* yRow  = yPlane + static_cast<size_t>(y) * width;
        const uint8_t* uvRow = uvPlane + static_cast<size_t>(y >> 1) * width;
        uint32_t outY = flipY ? (height - 1u - y) : y;
        uint8_t* dst = dstBGRA + static_cast<size_t>(outY) * dstStrideBytes;

        for (uint32_t x = 0; x < width; x += 2) {
            int u = static_cast<int>(uvRow[x])     - 128;
            int v = static_cast<int>(uvRow[x + 1]) - 128;

            int rDiff = (409 * v) >> 8;
            int gDiff = (-100 * u - 208 * v) >> 8;
            int bDiff = (516 * u) >> 8;

            int y0 = static_cast<int>(yRow[x]) - 16;
            if (y0 < 0) y0 = 0;
            int c0 = (298 * y0 + 128) >> 8;
            dst[0] = ClampByte(c0 + bDiff);
            dst[1] = ClampByte(c0 + gDiff);
            dst[2] = ClampByte(c0 + rDiff);
            dst[3] = 255;

            if (x + 1 < width) {
                int y1 = static_cast<int>(yRow[x + 1]) - 16;
                if (y1 < 0) y1 = 0;
                int c1 = (298 * y1 + 128) >> 8;
                dst[4] = ClampByte(c1 + bDiff);
                dst[5] = ClampByte(c1 + gDiff);
                dst[6] = ClampByte(c1 + rDiff);
                dst[7] = 255;
            }
            dst += 8;
        }
    }
}

// Fast NV12 -> YUY2 (4:2:2 packed Y0 U Y1 V)
inline void NV12ToYUY2(const uint8_t* nv12, uint32_t width, uint32_t height,
                       uint8_t* dstYUY2, uint32_t dstStrideBytes) {
    const uint8_t* yPlane  = nv12;
    const uint8_t* uvPlane = nv12 + static_cast<size_t>(width) * height;

    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t* yRow  = yPlane + static_cast<size_t>(y) * width;
        const uint8_t* uvRow = uvPlane + static_cast<size_t>(y >> 1) * width;
        uint8_t* dst = dstYUY2 + static_cast<size_t>(y) * dstStrideBytes;

        for (uint32_t x = 0; x + 1 < width; x += 2) {
            dst[0] = yRow[x];
            dst[1] = uvRow[x];
            dst[2] = yRow[x + 1];
            dst[3] = uvRow[x + 1];
            dst += 4;
        }
    }
}

// Nearest/box-free fast NV12 scale (used only when VCam negotiated size differs from phone stream size).
inline void ScaleNV12(const uint8_t* src, uint32_t srcW, uint32_t srcH,
                      uint8_t* dst, uint32_t dstW, uint32_t dstH) {
    if (srcW == dstW && srcH == dstH) {
        memcpy(dst, src, static_cast<size_t>(srcW) * srcH * 3u / 2u);
        return;
    }

    const uint8_t* srcY  = src;
    const uint8_t* srcUV = src + static_cast<size_t>(srcW) * srcH;
    uint8_t* dstY        = dst;
    uint8_t* dstUV       = dst + static_cast<size_t>(dstW) * dstH;

    // Aspect-preserving letterbox/pillarbox with #0B0F14 background (Y=16, UV=128)
    memset(dstY, 16, static_cast<size_t>(dstW) * dstH);
    memset(dstUV, 128, static_cast<size_t>(dstW) * (dstH / 2u));

    uint64_t scaleX = (static_cast<uint64_t>(srcW) << 16) / dstW;
    uint64_t scaleY = (static_cast<uint64_t>(srcH) << 16) / dstH;
    uint64_t scale = (scaleX > scaleY) ? scaleX : scaleY;

    uint32_t fitW = static_cast<uint32_t>((static_cast<uint64_t>(srcW) << 16) / scale) & ~1u;
    uint32_t fitH = static_cast<uint32_t>((static_cast<uint64_t>(srcH) << 16) / scale) & ~1u;
    if (fitW == 0) fitW = dstW;
    if (fitH == 0) fitH = dstH;
    if (fitW > dstW) fitW = dstW;
    if (fitH > dstH) fitH = dstH;

    uint32_t offX = ((dstW - fitW) / 2u) & ~1u;
    uint32_t offY = ((dstH - fitH) / 2u) & ~1u;

    for (uint32_t y = 0; y < fitH; ++y) {
        uint32_t sy = static_cast<uint32_t>((static_cast<uint64_t>(y) * srcH) / fitH);
        const uint8_t* sRow = srcY + static_cast<size_t>(sy) * srcW;
        uint8_t* dRow = dstY + static_cast<size_t>(y + offY) * dstW + offX;
        for (uint32_t x = 0; x < fitW; ++x) {
            uint32_t sx = static_cast<uint32_t>((static_cast<uint64_t>(x) * srcW) / fitW);
            dRow[x] = sRow[sx];
        }
    }

    uint32_t fitUVH = fitH / 2u;
    uint32_t srcUVH = srcH / 2u;
    uint32_t offUVY = offY / 2u;
    for (uint32_t y = 0; y < fitUVH; ++y) {
        uint32_t sy = static_cast<uint32_t>((static_cast<uint64_t>(y) * srcUVH) / fitUVH);
        const uint8_t* sRow = srcUV + static_cast<size_t>(sy) * srcW;
        uint8_t* dRow = dstUV + static_cast<size_t>(y + offUVY) * dstW + offX;
        for (uint32_t x = 0; x + 1 < fitW; x += 2) {
            uint32_t sx = (static_cast<uint32_t>((static_cast<uint64_t>(x) * srcW) / fitW)) & ~1u;
            dRow[x]     = sRow[sx];
            dRow[x + 1] = sRow[sx + 1];
        }
    }
}

// Fast NV12 transform (flipH, flipV, rotation 0/90/180/270, Y brightness -100..100, contrast -100..100)
// Writes tightly packed NV12 to dst; returns output dimensions via outW / outH.
inline void TransformNV12(const uint8_t* src, uint32_t srcW, uint32_t srcH, uint32_t srcStride,
                          uint8_t* dst, uint32_t& outW, uint32_t& outH,
                          bool flipH, bool flipV, int rotationDeg,
                          int brightness, int contrast) {
    int rot = ((rotationDeg % 360) + 360) % 360;
    bool swapWH = (rot == 90 || rot == 270);
    outW = swapWH ? srcH : srcW;
    outH = swapWH ? srcW : srcH;

    // Fast identity copy path
    if (!flipH && !flipV && rot == 0 && brightness == 0 && contrast == 0) {
        const uint8_t* sY = src;
        uint8_t* dY = dst;
        for (uint32_t y = 0; y < srcH; ++y) {
            memcpy(dY + static_cast<size_t>(y) * srcW, sY + static_cast<size_t>(y) * srcStride, srcW);
        }
        const uint8_t* sUV = src + static_cast<size_t>(srcStride) * srcH;
        uint8_t* dUV = dst + static_cast<size_t>(srcW) * srcH;
        for (uint32_t y = 0; y < srcH / 2u; ++y) {
            memcpy(dUV + static_cast<size_t>(y) * srcW, sUV + static_cast<size_t>(y) * srcStride, srcW);
        }
        return;
    }

    // Build Y lookup table for brightness/contrast (zero per-pixel multiply!)
    uint8_t yLut[256];
    float cFactor = 1.0f + (contrast / 100.0f);
    if (cFactor < 0.2f) cFactor = 0.2f;
    float bOffset = brightness * 1.28f;
    for (int i = 0; i < 256; ++i) {
        float val = (static_cast<float>(i) - 128.0f) * cFactor + 128.0f + bOffset;
        if (val < 16.0f) val = 16.0f;
        if (val > 235.0f) val = 235.0f;
        yLut[i] = static_cast<uint8_t>(val + 0.5f);
    }

    const uint8_t* sY  = src;
    const uint8_t* sUV = src + static_cast<size_t>(srcStride) * srcH;
    uint8_t* dY  = dst;
    uint8_t* dUV = dst + static_cast<size_t>(outW) * outH;

    // Fast path: rot==0, no flip, only brightness/contrast
    if (!flipH && !flipV && rot == 0) {
        for (uint32_t y = 0; y < srcH; ++y) {
            const uint8_t* sRow = sY + static_cast<size_t>(y) * srcStride;
            uint8_t* dRow = dY + static_cast<size_t>(y) * srcW;
            for (uint32_t x = 0; x < srcW; ++x) dRow[x] = yLut[sRow[x]];
        }
        for (uint32_t y = 0; y < srcH / 2u; ++y) {
            memcpy(dUV + static_cast<size_t>(y) * srcW, sUV + static_cast<size_t>(y) * srcStride, srcW);
        }
        return;
    }

    // General geometric transform for Y plane
    bool useLut = (brightness != 0 || contrast != 0);
    for (uint32_t dy = 0; dy < outH; ++dy) {
        uint8_t* dRow = dY + static_cast<size_t>(dy) * outW;
        for (uint32_t dx = 0; dx < outW; ++dx) {
            uint32_t sx, sy;
            switch (rot) {
                case 90:  sx = dy;              sy = srcH - 1u - dx; break;
                case 180: sx = srcW - 1u - dx;  sy = srcH - 1u - dy; break;
                case 270: sx = srcW - 1u - dy;  sy = dx;             break;
                default:  sx = dx;              sy = dy;             break;
            }
            if (flipH) sx = srcW - 1u - sx;
            if (flipV) sy = srcH - 1u - sy;
            uint8_t v = sY[static_cast<size_t>(sy) * srcStride + sx];
            dRow[dx] = useLut ? yLut[v] : v;
        }
    }

    // General geometric transform for UV plane (2x2 subsampled pairs)
    uint32_t outUVH = outH / 2u;
    uint32_t outUVW = outW / 2u;
    uint32_t srcUVH = srcH / 2u;
    uint32_t srcUVW = srcW / 2u;
    for (uint32_t dy = 0; dy < outUVH; ++dy) {
        uint8_t* dRow = dUV + static_cast<size_t>(dy) * outW;
        for (uint32_t dx = 0; dx < outUVW; ++dx) {
            uint32_t sx, sy;
            switch (rot) {
                case 90:  sx = dy;                sy = srcUVH - 1u - dx; break;
                case 180: sx = srcUVW - 1u - dx;  sy = srcUVH - 1u - dy; break;
                case 270: sx = srcUVW - 1u - dy;  sy = dx;               break;
                default:  sx = dx;                sy = dy;               break;
            }
            if (flipH) sx = srcUVW - 1u - sx;
            if (flipV) sy = srcUVH - 1u - sy;
            size_t sOff = static_cast<size_t>(sy) * srcStride + (sx << 1);
            dRow[dx << 1]       = sUV[sOff];
            dRow[(dx << 1) + 1] = sUV[sOff + 1];
        }
    }
}

// Render sleek dark standby NV12 frame (#0B0F14 background, subtle #3B82F6 border & status emblem)
// Used by the DirectShow virtual camera only when no Android camera stream is active.
inline void GenerateStandbyNV12(uint8_t* dst, uint32_t width, uint32_t height, uint64_t tickMs) {
    // Dark slate background (#0B0F14 approx Y=22, U=132, V=126)
    uint8_t* yPlane  = dst;
    uint8_t* uvPlane = dst + static_cast<size_t>(width) * height;
    memset(yPlane, 22, static_cast<size_t>(width) * height);
    for (uint32_t i = 0; i < (width * height) / 2u; i += 2) {
        uvPlane[i]     = 132;
        uvPlane[i + 1] = 126;
    }

    auto setPixel = [&](uint32_t x, uint32_t y, uint8_t Y, uint8_t U, uint8_t V) {
        if (x >= width || y >= height) return;
        yPlane[static_cast<size_t>(y) * width + x] = Y;
        size_t uvIdx = static_cast<size_t>(y >> 1) * width + (x & ~1u);
        uvPlane[uvIdx]     = U;
        uvPlane[uvIdx + 1] = V;
    };

    // Subtle accent border (#3B82F6 approx Y=120, U=198, V=92)
    uint32_t pad = width / 24u;
    uint32_t thick = 2u;
    for (uint32_t x = pad; x < width - pad; ++x) {
        for (uint32_t t = 0; t < thick; ++t) {
            setPixel(x, pad + t, 85, 165, 108);
            setPixel(x, height - pad - 1u - t, 85, 165, 108);
        }
    }
    for (uint32_t y = pad; y < height - pad; ++y) {
        for (uint32_t t = 0; t < thick; ++t) {
            setPixel(pad + t, y, 85, 165, 108);
            setPixel(width - pad - 1u - t, y, 85, 165, 108);
        }
    }

    // Center camera glyph (minimal rounded lens circle)
    int cx = static_cast<int>(width / 2u);
    int cy = static_cast<int>(height / 2u);
    int rOuter = static_cast<int>(height / 9u);
    int rInner = static_cast<int>(height / 14u);
    int pulse  = static_cast<int>((tickMs / 40u) % 60u);
    uint8_t glowY = static_cast<uint8_t>(110 + (pulse < 30 ? pulse * 2 : (60 - pulse) * 2));

    for (int dy = -rOuter - 2; dy <= rOuter + 2; ++dy) {
        for (int dx = -rOuter - 2; dx <= rOuter + 2; ++dx) {
            int d2 = dx * dx + dy * dy;
            if (d2 >= (rOuter - 3) * (rOuter - 3) && d2 <= (rOuter + 2) * (rOuter + 2)) {
                setPixel(static_cast<uint32_t>(cx + dx), static_cast<uint32_t>(cy + dy), glowY, 192, 96);
            } else if (d2 >= (rInner - 2) * (rInner - 2) && d2 <= (rInner + 2) * (rInner + 2)) {
                setPixel(static_cast<uint32_t>(cx + dx), static_cast<uint32_t>(cy + dy), 160, 140, 122);
            }
        }
    }

    // Minimal 5x7 bitmap font renderer for crisp status text: "USB CAM STUDIO"
    static const char* LINE1 = "USB CAM STUDIO";
    static const char* LINE2 = "CONNECT ANDROID VIA USB";

    auto glyph5x7 = [](char c, uint8_t rows[7]) {
        memset(rows, 0, 7);
        switch (c) {
            case 'A': { uint8_t g[7]={0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}; memcpy(rows,g,7); break; }
            case 'B': { uint8_t g[7]={0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}; memcpy(rows,g,7); break; }
            case 'C': { uint8_t g[7]={0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}; memcpy(rows,g,7); break; }
            case 'D': { uint8_t g[7]={0x1C,0x12,0x11,0x11,0x11,0x12,0x1C}; memcpy(rows,g,7); break; }
            case 'E': { uint8_t g[7]={0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}; memcpy(rows,g,7); break; }
            case 'I': { uint8_t g[7]={0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}; memcpy(rows,g,7); break; }
            case 'M': { uint8_t g[7]={0x11,0x1B,0x15,0x15,0x11,0x11,0x11}; memcpy(rows,g,7); break; }
            case 'N': { uint8_t g[7]={0x11,0x19,0x15,0x13,0x11,0x11,0x11}; memcpy(rows,g,7); break; }
            case 'O': { uint8_t g[7]={0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}; memcpy(rows,g,7); break; }
            case 'R': { uint8_t g[7]={0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}; memcpy(rows,g,7); break; }
            case 'S': { uint8_t g[7]={0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}; memcpy(rows,g,7); break; }
            case 'T': { uint8_t g[7]={0x1F,0x04,0x04,0x04,0x04,0x04,0x04}; memcpy(rows,g,7); break; }
            case 'U': { uint8_t g[7]={0x11,0x11,0x11,0x11,0x11,0x11,0x0E}; memcpy(rows,g,7); break; }
            case 'V': { uint8_t g[7]={0x11,0x11,0x11,0x11,0x11,0x0A,0x04}; memcpy(rows,g,7); break; }
            default: break;
        }
    };

    auto drawText = [&](const char* txt, int centerY, int scale, uint8_t Y, uint8_t U, uint8_t V) {
        int len = static_cast<int>(strlen(txt));
        int totalW = len * 6 * scale - scale;
        int startX = cx - totalW / 2;
        for (int i = 0; i < len; ++i) {
            uint8_t rows[7];
            glyph5x7(txt[i], rows);
            for (int r = 0; r < 7; ++r) {
                for (int c = 0; c < 5; ++c) {
                    if (rows[r] & (1u << (4 - c))) {
                        for (int sy = 0; sy < scale; ++sy) {
                            for (int sx = 0; sx < scale; ++sx) {
                                setPixel(static_cast<uint32_t>(startX + i * 6 * scale + c * scale + sx),
                                         static_cast<uint32_t>(centerY + r * scale + sy), Y, U, V);
                            }
                        }
                    }
                }
            }
        }
    };

    int scale1 = (width >= 1280) ? 5 : (width >= 640 ? 3 : 2);
    int scale2 = (width >= 1280) ? 3 : 2;
    drawText(LINE1, cy + rOuter + static_cast<int>(height / 20u), scale1, 225, 128, 128);
    drawText(LINE2, cy + rOuter + static_cast<int>(height / 20u) + 10 * scale1, scale2, 130, 145, 120);
}

} // namespace usbcam
