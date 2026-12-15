#pragma once
#include "FishSchoolTypes.h"

class CFishSchoolConfig {
public:
    static void SaveDefaultConfig(void* filePtr);
    static void LoadConfig(const char* iniPath);
};
