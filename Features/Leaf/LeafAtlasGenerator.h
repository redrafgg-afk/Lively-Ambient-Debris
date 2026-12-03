#pragma once
#include "RenderWare.h"

class CLeafAtlasGenerator {
public:
    static RwTexture* CreateProceduralAtlasTexture(RwRaster*& outRaster);
    static void CreateSingleDecalTextures(RwRaster* atlasRaster, RwTexture* outTextures[16], RwRaster* outRasters[16]);
};
