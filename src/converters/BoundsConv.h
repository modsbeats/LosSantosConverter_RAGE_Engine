// BoundsConv.h - GTAConverter
// Bounds (ybn/xbn/cbn) y Bounds Dictionary (ybd/xbd/cbd): conversion Gen7 (2013,
// Xbox 360/PS3, big endian, 32-bit pointers) <-> Gen8 (PC, 64 bits).
// Layouts deduced from real files (see comments in BoundsConv.cpp).
#pragma once
#include <array>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include <cstdint>
#include "../Rsc7.h"
#include "Gen8Reader.h"
#include "Gen7Writer.h"
#include "Gen8Resource.h"
#include "Gen7Builder.h"

namespace gtac::gen8 {

struct BndBvh {
    bool present = false;
    std::vector<uint8_t> nodes;      // 16 bytes per node, Gen8 form (LE)
    uint32_t nodeCap = 0;
    uint32_t bb[5][4] = {};          // min, max, center, quantumInv, quantum (bit patterns)
    std::vector<uint8_t> trees;      // 16 bytes per tree, Gen8 form (LE)
    uint16_t treeCap = 0;
};

struct BndNode;
struct BndChild {
    std::shared_ptr<BndNode> bound;
    uint32_t m[16] = {};             // 4x4 matrix (bit patterns)
    uint32_t flags1 = 0, flags2 = 0;
    uint32_t bb[8] = {};             // AABB (min vec4, max vec4)
};

struct BndNode {
    uint8_t type = 3;
    uint8_t u11 = 0; uint16_t u12 = 0;
    uint32_t radius = 0, boxMax[3] = {}, margin = 0, boxMin[3] = {}, unk3C = 0, boxCenter[3] = {};
    uint8_t material = 0, procId = 0, roomId = 0, unkFlags = 0;
    uint32_t sphereCenter[3] = {};
    uint8_t polyFlags = 0, matColour = 0; uint16_t u5E = 0;
    uint32_t inertia[3] = {}, volume = 0;
    uint32_t ext[4] = {};            // capsule/disc/cylinder: G7 +0x60..0x70 <-> G8 +0x70..0x80
    // Geometry
    uint16_t u80 = 0, u82 = 0;
    uint32_t quantum[3] = {}, unk9C = 0, centerGeom[3] = {}, unkAC = 0;
    std::vector<int16_t> verts, shrunk;      // 3 per vertex
    std::vector<uint8_t> vcol;               // 4 per vertex (optional; Gen8 +0xB8 only)
    std::vector<uint32_t> oct[8];            // octants (polygon indices per octant): G7 +0x94/+0x98 <-> G8 +0xC0/+0xC8
    bool hasOct = false;
    std::vector<std::array<uint8_t, 16>> polys;   // Gen8 form (LE)
    std::vector<std::array<uint8_t, 8>> mats;     // Gen8 form (LE, u64 inverted relative to Gen7)
    std::vector<uint8_t> matColours;         // 4 per material colour
    std::vector<uint8_t> polyMat;            // 1 per polygon
    uint16_t u122 = 0, bvhU140 = 0xFFFF;
    BndBvh bvh;
    // Composite
    std::vector<BndChild> children;
    bool hasFlags = true;            // Gen7: the real composites do not carry flags arrays (null pointers). Gen8: the writer ALWAYS emits them (zeros if there is no data), like the real carbonizzare.yft
    BndBvh compBvh;
};

// Identity cache: one and the same shared bound (e.g. child of the composite and bound of the
// child drawable in a fragment) is read/written only ONCE.
struct BoundCache {
    std::map<uint64_t, std::shared_ptr<BndNode>> rd;
    std::map<const BndNode*, size_t> w8;
    std::map<const BndNode*, int> w7;
};

struct BndFile {
    bool isDict = false;
    std::vector<uint32_t> hashes;
    std::vector<std::shared_ptr<BndNode>> items;   // 1 if it is not a dictionary
};

bool ReadGen7Bounds(const Rsc7File& f, bool dict, BndFile& out, ReadReport& rep);
bool ReadGen8Bounds(const std::vector<uint8_t>& sys, const std::vector<uint8_t>& gfx, bool dict, BndFile& out, ReadReport& rep);
std::vector<uint8_t> BuildGen8BoundsFile(const BndFile& b, WriteReport& rep);
bool BuildGen7BoundsFile(const BndFile& b, gtac::Platform target, gtac::Rsc7File& out, WriteReport& rep);

// Reading/writing of a standalone bound inside another resource (drawable, fragment...).
std::shared_ptr<BndNode> ReadGen7BoundAt(const Rsc7File& f, uint32_t ptr, ReadReport& rep, BoundCache* bc = nullptr);
std::shared_ptr<BndNode> ReadGen8BoundAt(const std::vector<uint8_t>& sys, const std::vector<uint8_t>& gfx, uint64_t ptr, ReadReport& rep, BoundCache* bc = nullptr);
size_t WriteGen8BoundInto(Gen8Writer& w, const BndNode& n, BoundCache* bc = nullptr);          // returns the offset
int WriteGen7BoundInto(Builder& B, const BndNode& n, BoundCache* bc = nullptr);                 // returns the block

} // namespace gtac::gen8
