// MeshDecimate.h - GTAConverter: triangle reduction (QEM) for consoles with little RAM.
// Xbox 360 / PS3 can only hold a few MB of geometry per model when streaming; a PC model with
// hundreds of thousands of triangles makes the game lower the LODs / lose textures and end up crashing.
#pragma once
#include "Gen8Drawable.h"
#include <string>
#include <vector>

namespace gtac::gen8 {

// Triangle limit of the HIGH LOD of each drawable when writing Gen7 (MED = /2, LOW = /4, VLOW = /8).
// 0 = no limit. Option --max-tris N (or variable GTAC_MAX_TRIS).
extern int g_maxTrisHigh;

// Reduces the LODs that exceed the limit. Returns the number of triangles removed (0 if it did nothing).
size_t ReduceDrawableForConsole(Gen8Drawable& d, std::vector<std::string>& warnings);

// Reduces a geometry (triangle list) to at most `targetTris` if possible. Returns true if it changed.
// relax: 0 = strict (borders, UV/normal seams and skin locked); 1 = without UV/normal seam locking; 2 = additionally without skin locking
bool DecimateGeometry(Gen8Geometry& g, size_t targetTris, int relax = 0);

} // namespace gtac::gen8
