#pragma once
#include "LeafTypes.h"

class CLeafConfig {
public:
    static void SaveDefaultConfig(void* filePtr);
    static void LoadConfig(const char* iniPath);
};
