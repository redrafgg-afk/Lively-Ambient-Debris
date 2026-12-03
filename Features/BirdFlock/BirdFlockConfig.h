#pragma once
#include "BirdFlockTypes.h"

class CBirdFlockConfig {
public:
    static void SaveDefaultConfig(void* filePtr);
    static void LoadConfig(const char* iniPath);
};
