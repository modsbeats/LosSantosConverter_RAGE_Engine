// ClipConv.h - GTAConverter
// Clip Dictionary (xcd/ycd): Gen7 (2013, Xbox 360, big endian, 32-bit pointers) conversion
// <-> Gen8 (PC, little endian, 64-bit pointers). Layouts deduced from real files
// (maude_mcs_1-5.xcd Xbox 360 and p_cargo_chute_s.ycd PC) and cross-checked with CodeWalker (Clip.cs).
//
// Key fact (verified with the 6 Sequences of the real .xcd): the data of each Sequence on
// Xbox 360 are 32-bit big endian words in the static values zone + frames
// [0, FrameOffset + FrameLength*NumFrames); after that come the channel list and their data (u16 BE) and
// the root motion references (6 bytes: u8, u8, u16, u16 BE).
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "../Rsc7.h"
#include "Gen8Reader.h"
#include "Gen8Resource.h"
#include "Gen7Builder.h"
#include "Gen7Writer.h"

namespace gtac::gen8 {

struct ClSeq {
    uint32_t unk00 = 0, frameOffset = 0, rmOffset = 0;
    uint16_t numFrames = 0, frameLength = 0, iqInts = 0, qBits = 0;
    uint8_t chunk = 0, rmCounts = 0;
    std::vector<uint8_t> data;          // Gen8 form (little endian)
};
struct ClBone { uint16_t id = 0; uint8_t unk0 = 0, track = 0; };
struct ClAnim {
    uint16_t u10 = 0;
    uint16_t frames = 0, limit = 0;
    float duration = 0;
    uint32_t unk1C = 0, maxSeq = 0, usage = 0;
    std::vector<ClSeq> seqs;
    std::vector<ClBone> bones;
    uint16_t seqCap = 0, boneCap = 0;
};
struct ClAttr {
    uint32_t type = 0, nameHash = 0;
    uint32_t v[4] = {};                  // value (bit patterns): float/int/bool/hash = v[0]; vec3 = v[0..2] (+v[3]); vec4
    std::string str;                     // type 4 (String)
    uint16_t strLen = 0, strCap = 0;
};
struct ClProp {
    uint32_t nameHash = 0, unkHash = 0;
    std::vector<ClAttr> attrs;
    uint16_t attrCap = 0;
    bool isTag = false;
    float start = 0, end = 0;            // tags only
};
struct ClTagList {
    std::vector<ClProp> tags;
    uint16_t count2 = 0;
    uint8_t hasBlockTag[4] = {};         // raw bytes
};
struct ClPropEntry { uint32_t hash = 0; ClProp prop; };
struct ClPropMap {
    uint16_t cap = 0;
    uint8_t flag[4] = {};                // raw bytes (+0xC Gen8 / +8 Gen7)
    std::vector<std::vector<ClPropEntry>> buckets;   // cap buckets; each bucket = chain
};
struct ClClip {
    uint32_t type = 1;
    std::string name;
    uint16_t nameLen = 0, nameCap = 0;
    bool hasTags = false; ClTagList tags;
    bool hasProps = false; ClPropMap props;
    int anim = -1;
    float start = 0, end = 0, rate = 1;
    uint32_t unk30 = 1;                  // Gen8 +0x30 / Gen7 +0x18
    // type 2 (ClipAnimationList): list of {start, end, rate, animation}
    struct ListEntry { float start = 0, end = 0, rate = 1; int anim = -1; uint32_t unk0C = 0; };
    std::vector<ListEntry> list;
    uint16_t listCount2 = 0;
    float duration = 0;
    uint8_t listRaw[4] = { 1, 0, 0, 0 };  // Gen8 +0x64 (=1) / Gen7 +0x34 (raw bytes)
};
struct ClMapRef { uint32_t hash = 0; int idx = -1; };
struct ClipDict {
    uint8_t rootFlagA[4] = {}, rootFlagB[4] = {};
    uint8_t amFlagA[4] = {}, amFlagB[4] = {};
    uint16_t animCap = 0, clipCap = 0;
    std::vector<std::vector<ClMapRef>> animBuckets, clipBuckets;
    std::vector<ClAnim> anims;
    std::vector<ClClip> clips;
};

bool ReadGen7Clips(const Rsc7File& f, ClipDict& out, ReadReport& rep);
bool ReadGen8Clips(const std::vector<uint8_t>& sys, ClipDict& out, ReadReport& rep);
std::vector<uint8_t> BuildGen8ClipsFile(const ClipDict& d, WriteReport& rep);
bool BuildGen7ClipsFile(const ClipDict& d, gtac::Platform target, gtac::Rsc7File& out, WriteReport& rep);

} // namespace gtac::gen8
