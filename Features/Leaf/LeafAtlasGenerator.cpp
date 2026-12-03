#include "LeafAtlasGenerator.h"
#include "../../Core/MathUtils.h"
#include <cstring>
#include <cmath>

namespace {
    inline void SetAtlasPixel(unsigned int* pixels, int stride, int cellX, int cellY, int px, int py, unsigned char r, unsigned char g, unsigned char b, unsigned char a) {
        int gx = cellX * 64 + px;
        int gy = cellY * 64 + py;
        if (gx >= 0 && gx < 256 && gy >= 0 && gy < 256) {
            pixels[gy * stride + gx] = (static_cast<unsigned int>(a) << 24) |
                (static_cast<unsigned int>(r) << 16) |
                (static_cast<unsigned int>(g) << 8) |
                static_cast<unsigned int>(b);
        }
    }
}

RwTexture* CLeafAtlasGenerator::CreateProceduralAtlasTexture(RwRaster*& outRaster) {
    outRaster = RwRasterCreate(256, 256, 32, rwRASTERTYPETEXTURE | rwRASTERFORMAT8888);
    if (!outRaster) return nullptr;

    RwUInt8* locked = RwRasterLock(outRaster, 0, rwRASTERLOCKWRITE);
    if (!locked) {
        RwRasterDestroy(outRaster);
        outRaster = nullptr;
        return nullptr;
    }

    int stride = RwRasterGetStride(outRaster) / 4;
    unsigned int* pixels = reinterpret_cast<unsigned int*>(locked);
    std::memset(pixels, 0, 256 * stride * sizeof(unsigned int));

    for (int slot = 0; slot < 16; ++slot) {
        int cx = slot % 4;
        int cy = slot / 4;

        for (int y = 0; y < 64; ++y) {
            for (int x = 0; x < 64; ++x) {
                float u = (x - 31.5f) / 30.5f;
                float v = (y - 31.5f) / 30.5f;
                float dist = std::sqrt(u * u + v * v);

                if (slot <= 2) {
                    float wave = std::sin(v * 3.14159f) * 0.12f;
                    float widthLimit = (1.0f - v * v) * 0.58f;
                    float du = std::fabs(u - wave);
                    if (std::fabs(v) < 0.88f && du < widthLimit) {
                        float vein = (du < 0.04f || std::fabs(std::sin((v + du * 1.4f) * 14.0f)) > 0.92f) ? 0.78f : 1.0f;
                        float grad = 0.85f + 0.15f * (1.0f - du / (widthLimit + 0.01f));
                        unsigned char r = 110, g = 140, b = 55;
                        if (slot == 1) { r = 155; g = 105; b = 50; }
                        else if (slot == 2) { r = 185; g = 145; b = 45; }
                        SetAtlasPixel(pixels, stride, cx, cy, x, y,
                            static_cast<unsigned char>(r * vein * grad),
                            static_cast<unsigned char>(g * vein * grad),
                            static_cast<unsigned char>(b * vein * grad), 245);
                    }
                }
                else if (slot == 3) {
                    float crinkle = std::sin(u * 6.0f) * 0.04f;
                    if (std::fabs(u) < 0.76f + crinkle && std::fabs(v) < 0.62f - crinkle) {
                        bool isHeadline = (v > -0.48f && v < -0.32f && std::fabs(u) < 0.62f);
                        bool isTextLine = ((y % 4 == 0) && std::fabs(u) < 0.65f && std::fabs(u) > 0.06f);
                        unsigned char shade = isHeadline ? 85 : (isTextLine ? 130 : 215);
                        SetAtlasPixel(pixels, stride, cx, cy, x, y, shade, shade - 4, shade - 12, 242);
                    }
                }
                else if (slot == 4) {
                    float bagShape = std::fabs(u) + std::sin(v * 4.0f) * 0.08f;
                    bool handleCut = (v < -0.45f && std::fabs(u) < 0.28f);
                    if (!handleCut && bagShape < 0.68f && std::fabs(v) < 0.82f) {
                        float fold = 0.85f + 0.15f * std::sin((u + v) * 18.0f);
                        unsigned char alpha = static_cast<unsigned char>(135 * fold);
                        SetAtlasPixel(pixels, stride, cx, cy, x, y, 225, 238, 250, alpha);
                    }
                }
                else if (slot == 5) {
                    if (std::fabs(u) < 0.34f && std::fabs(v) < 0.58f) {
                        float cylShade = 0.65f + 0.35f * std::cos(u * 4.2f);
                        bool isLabel = std::fabs(v) < 0.38f;
                        unsigned char r = isLabel ? 195 : 185;
                        unsigned char g = isLabel ? 45 : 190;
                        unsigned char b = isLabel ? 45 : 198;
                        SetAtlasPixel(pixels, stride, cx, cy, x, y,
                            static_cast<unsigned char>(r * cylShade),
                            static_cast<unsigned char>(g * cylShade),
                            static_cast<unsigned char>(b * cylShade), 255);
                    }
                }
                else if (slot == 6) {
                    float poly = std::fabs(u * 0.9f + v * 0.3f) + std::fabs(v * 0.85f - u * 0.25f);
                    if (poly < 0.62f) {
                        float facet = (u + v > 0.0f) ? 1.0f : 0.72f;
                        SetAtlasPixel(pixels, stride, cx, cy, x, y,
                            static_cast<unsigned char>(158 * facet),
                            static_cast<unsigned char>(98 * facet),
                            static_cast<unsigned char>(82 * facet), 255);
                    }
                }
                else if (slot == 7) {
                    if (std::fabs(u) < 0.14f && std::fabs(v) < 0.68f) {
                        bool isFilter = (v > 0.22f);
                        bool isAsh = (v < -0.52f);
                        unsigned char r = isAsh ? 60 : (isFilter ? 210 : 230);
                        unsigned char g = isAsh ? 55 : (isFilter ? 145 : 225);
                        unsigned char b = isAsh ? 55 : (isFilter ? 75 : 215);
                        SetAtlasPixel(pixels, stride, cx, cy, x, y, r, g, b, 255);
                    }
                }
                else if (slot == 8) {
                    if (u > -0.45f && v > -0.45f && (u + v * 1.3f) < 0.35f) {
                        float glint = (std::fabs(u - v) < 0.12f) ? 255.0f : 195.0f;
                        SetAtlasPixel(pixels, stride, cx, cy, x, y,
                            static_cast<unsigned char>(glint * 0.85f),
                            static_cast<unsigned char>(glint * 0.96f),
                            static_cast<unsigned char>(glint), 165);
                    }
                }
                else if (slot == 9) {
                    float curve = u - std::sin(v * 2.2f) * 0.14f;
                    float w = (1.0f - v * v) * 0.32f;
                    if (std::fabs(v) < 0.85f && std::fabs(curve) < w) {
                        float alpha = (1.0f - std::fabs(curve) / (w + 0.01f)) * 220.0f;
                        SetAtlasPixel(pixels, stride, cx, cy, x, y, 242, 242, 238, static_cast<unsigned char>(alpha));
                    }
                }
                else if (slot == 10) {
                    if (dist < 0.88f) {
                        float web1 = std::sin((u * 14.0f) + std::cos(v * 11.0f) * 2.5f);
                        float web2 = std::cos((v * 15.0f) - std::sin(u * 12.0f) * 2.5f);
                        if (std::fabs(web1) > 0.72f || std::fabs(web2) > 0.75f) {
                            float shade = 0.75f + 0.25f * (1.0f - dist);
                            SetAtlasPixel(pixels, stride, cx, cy, x, y,
                                static_cast<unsigned char>(168 * shade),
                                static_cast<unsigned char>(132 * shade),
                                static_cast<unsigned char>(82 * shade), 240);
                        }
                    }
                }
                else if (slot == 11) {
                    bool thorax = (u * u * 11.0f + v * v * 2.4f) < 0.30f;
                    bool foreWing = (v < 0.08f && v > -0.52f && std::fabs(u) > 0.10f && std::fabs(u) < 0.84f && (std::fabs(u) + std::fabs(v + 0.18f) * 0.85f) < 0.96f);
                    bool hindWing = (v >= 0.05f && v < 0.56f && std::fabs(u) > 0.08f && std::fabs(u) < 0.64f && (std::fabs(u) + (v - 0.12f) * 0.9f) < 0.72f);
                    bool antenna = (v < -0.45f && v > -0.78f && std::fabs(std::fabs(u) - (-v - 0.42f) * 0.55f) < 0.045f);

                    if (thorax || antenna) {
                        SetAtlasPixel(pixels, stride, cx, cy, x, y, 42, 34, 28, 255);
                    }
                    else if (foreWing || hindWing) {
                        float pattern = 0.82f + 0.18f * std::cos(u * 12.0f + v * 9.0f);
                        SetAtlasPixel(pixels, stride, cx, cy, x, y,
                            static_cast<unsigned char>(218 * pattern),
                            static_cast<unsigned char>(182 * pattern),
                            static_cast<unsigned char>(118 * pattern), 220);
                    }
                }
                else if (slot == 12) {
                    if (dist < 1.0f) {
                        float falloff = (1.0f - dist) * (1.0f - dist);
                        SetAtlasPixel(pixels, stride, cx, cy, x, y, 235, 228, 210, static_cast<unsigned char>(falloff * 210.0f));
                    }
                }
                else if (slot == 13) {
                    bool body = (u * u * 14.0f + v * v * 2.2f) < 0.34f;
                    bool wing = (v > -0.25f && v < 0.35f && std::fabs(u) > 0.12f && std::fabs(u) < 0.52f && (std::fabs(u) + std::fabs(v) * 0.6f) < 0.65f);
                    float glowDist = std::sqrt(u * u * 3.0f + (v - 0.32f) * (v - 0.32f) * 3.0f);

                    if (glowDist < 0.55f) {
                        float gFade = 1.0f - (glowDist / 0.55f);
                        SetAtlasPixel(pixels, stride, cx, cy, x, y,
                            static_cast<unsigned char>(210 + 45 * gFade),
                            static_cast<unsigned char>(240 + 15 * gFade),
                            static_cast<unsigned char>(95 * gFade),
                            static_cast<unsigned char>(160 + 95 * gFade));
                    }
                    else if (body) {
                        SetAtlasPixel(pixels, stride, cx, cy, x, y, 48, 42, 34, 255);
                    }
                    else if (wing) {
                        SetAtlasPixel(pixels, stride, cx, cy, x, y, 165, 175, 155, 145);
                    }
                }
                else if (slot == 14) {
                    bool abdomen = (std::fabs(u) < 0.065f && v > -0.65f && v < 0.78f);
                    bool head = (u * u + (v + 0.66f) * (v + 0.66f)) < 0.018f;
                    bool upperWing = (std::fabs(v + 0.24f) < 0.085f && std::fabs(u) > 0.06f && std::fabs(u) < 0.92f);
                    bool lowerWing = (std::fabs(v + 0.04f) < 0.075f && std::fabs(u) > 0.06f && std::fabs(u) < 0.78f);

                    if (abdomen || head) {
                        SetAtlasPixel(pixels, stride, cx, cy, x, y, 48, 128, 145, 255);
                    }
                    else if (upperWing || lowerWing) {
                        float shimmer = 0.85f + 0.15f * std::sin(u * 20.0f);
                        SetAtlasPixel(pixels, stride, cx, cy, x, y,
                            static_cast<unsigned char>(210 * shimmer),
                            static_cast<unsigned char>(235 * shimmer),
                            static_cast<unsigned char>(245 * shimmer), 155);
                    }
                }
                else if (slot == 15) {
                    bool shell = (u * u * 5.2f + v * v * 3.4f) < 0.36f;
                    bool wing = (v > -0.15f && v < 0.38f && std::fabs(u) > 0.15f && std::fabs(u) < 0.62f && (u * u * 2.2f + v * v * 2.2f) < 0.55f);
                    if (shell) {
                        float sheen = (u < 0.0f && v < 0.0f) ? 1.35f : 0.95f;
                        SetAtlasPixel(pixels, stride, cx, cy, x, y,
                            static_cast<unsigned char>(ClampFloat(52.0f * sheen, 0.0f, 255.0f)),
                            static_cast<unsigned char>(ClampFloat(44.0f * sheen, 0.0f, 255.0f)),
                            static_cast<unsigned char>(ClampFloat(38.0f * sheen, 0.0f, 255.0f)), 255);
                    }
                    else if (wing) {
                        SetAtlasPixel(pixels, stride, cx, cy, x, y, 195, 195, 190, 130);
                    }
                }
            }
        }

        // Extrude 1-pixel edge border for each 64x64 tile to eliminate linear-filter atlas bleeding
        for (int i = 1; i < 63; ++i) {
            pixels[(cy * 64 + 0) * stride + (cx * 64 + i)] = pixels[(cy * 64 + 1) * stride + (cx * 64 + i)];
            pixels[(cy * 64 + 63) * stride + (cx * 64 + i)] = pixels[(cy * 64 + 62) * stride + (cx * 64 + i)];
            pixels[(cy * 64 + i) * stride + (cx * 64 + 0)] = pixels[(cy * 64 + i) * stride + (cx * 64 + 1)];
            pixels[(cy * 64 + i) * stride + (cx * 64 + 63)] = pixels[(cy * 64 + i) * stride + (cx * 64 + 62)];
        }
    }

    RwRasterUnlock(outRaster);

    RwTexture* pTexture = RwTextureCreate(outRaster);
    if (pTexture) {
        RwTextureSetFilterMode(pTexture, rwFILTERLINEAR);
        RwTextureSetAddressing(pTexture, rwTEXTUREADDRESSCLAMP);
    }
    return pTexture;
}

void CLeafAtlasGenerator::CreateSingleDecalTextures(RwRaster* atlasRaster, RwTexture* outTextures[16], RwRaster* outRasters[16]) {
    for (int i = 0; i < 16; ++i) {
        outTextures[i] = nullptr;
        outRasters[i] = nullptr;
    }
    if (!atlasRaster) return;

    RwUInt8* srcLocked = RwRasterLock(atlasRaster, 0, rwRASTERLOCKREAD);
    if (!srcLocked) return;

    int srcStride = RwRasterGetStride(atlasRaster) / 4;
    const unsigned int* srcPixels = reinterpret_cast<const unsigned int*>(srcLocked);

    for (int slot = 0; slot < 16; ++slot) {
        RwRaster* subRaster = RwRasterCreate(64, 64, 32, rwRASTERTYPETEXTURE | rwRASTERFORMAT8888);
        if (!subRaster) continue;

        RwUInt8* dstLocked = RwRasterLock(subRaster, 0, rwRASTERLOCKWRITE);
        if (!dstLocked) {
            RwRasterDestroy(subRaster);
            continue;
        }

        int dstStride = RwRasterGetStride(subRaster) / 4;
        unsigned int* dstPixels = reinterpret_cast<unsigned int*>(dstLocked);

        int cx = slot % 4;
        int cy = slot / 4;
        for (int y = 0; y < 64; ++y) {
            const unsigned int* srcRow = srcPixels + ((cy * 64 + y) * srcStride) + (cx * 64);
            unsigned int* dstRow = dstPixels + (y * dstStride);
            std::memcpy(dstRow, srcRow, 64 * sizeof(unsigned int));
        }

        RwRasterUnlock(subRaster);

        RwTexture* tex = RwTextureCreate(subRaster);
        if (tex) {
            RwTextureSetFilterMode(tex, rwFILTERLINEAR);
            RwTextureSetAddressing(tex, rwTEXTUREADDRESSCLAMP);
            outRasters[slot] = subRaster;
            outTextures[slot] = tex;
        }
        else {
            RwRasterDestroy(subRaster);
        }
    }

    RwRasterUnlock(atlasRaster);
}
