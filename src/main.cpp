#include <functional>
// main.cpp - LosSantosConverter
//
// CLI:
//   LosSantosConverter.exe <input_file> <target_platform> [output]
//
//   target_platform: pc | xenon | cell
//
// Examples:
//   LosSantosConverter.exe des_vaultdoor001_skin001.ydr xenon
//       -> des_vaultdoor001_skin001.xdr   (RSC7 container repack)
//   LosSantosConverter.exe prop_test_bed.cdr pc
//       -> prop_test_bed.ydr
//
// IMPORTANT (read before use):
//   This build performs the conversion at the RSC7 CONTAINER level: it decompresses
//   the physical/virtual block of the source platform and compresses it
//   again for the target platform, with the header (magic/version/
//   flags) correctly adapted to the endianness of each platform.
//
//   What it STILL does NOT do generically (because it is not generic: each
//   format has its own struct layout, see cdr2ydr/fivefury) is
//   flip the endianness of the INTERNAL FIELDS of the payload when crossing
//   between PC (Little Endian) and Xenon/Cell (Big Endian). That is:
//     - Cell <-> Xenon : FULLY WORKS, because both are Big Endian
//       (Xenon/PowerPC and Cell/PowerPC share endianness); only
//       the compression algorithm changes (LZX vs zlib), which IS solved.
//     - PC <-> Xenon / PC <-> Cell : the container comes out perfect, but
//       the internal content (floats, pointers, uint16/uint32 of each
//       struct) needs to go through a format-specific converter
//       to be 100% valid. See src/converters/ and the README for the
//       pattern to follow (based on cdr2ydr, which already solves complete Drawable/YDR
//       and TXD/YTD).
#include <iostream>
#include "converters/MeshDecimate.h"
#include "converters/NavConv.h"
#include <map>
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <cstring>
#include "Rsc7.h"
#include "FormatTable.h"
#include "converters/Bound.h"
#include "converters/Drawable.h"
#include "converters/ShaderModel.h"
#include "converters/VertexXenos.h"
#include "converters/Geometry.h"
#include "converters/Skeleton.h"
#include "converters/Dictionary.h"
#include "converters/TextureDict.h"
#include "converters/BoundsConv.h"
#include "converters/ClipConv.h"
#include "converters/ClothConv.h"
#include "converters/FragConv.h"
#include "converters/RecConv.h"
#include "converters/ScriptConv.h"
#include "converters/MetaConv.h"
#include "converters/EdConv.h"
#include "converters/PsoConv.h"
#include "converters/Gen7Reader.h"
#include "converters/Gen7Writer.h"
#include "VersionMap.h"
#include "converters/Gen8Reader.h"

namespace fs = std::filesystem;
using namespace gtac;

// ---------------------------------------------------------------------
// --versionmap mode: scans a folder (recursively) looking for RSC7 files
// and writes a CSV with: path, logical format, platform detected
// by extension, Version, physical size, virtual size. Intended to
// generate a reference map of which Version each resource type uses
// on each platform (useful to detect the structure type when reading
// a file without knowing its origin beforehand).
// ---------------------------------------------------------------------
// ---------------------------------------------------------------------
// --repair mode: repairs PC files (ydr/ydd) that were converted by
// ANOTHER tool with the same bug that we already found and fixed in
// GTAConverter (Geometry/VertexBufferDesc/IndexBufferDesc headers
// left as big-endian inside an otherwise correctly
// little-endian file). It does not need the original Xenon/Cell file -- it detects
// the corruption by checking whether the pointers of each Geometry only resolve
// as valid when read as Big Endian (they should be valid in Little
// Endian, since the rest of the file is fine).
//
// DECISION PER FILE, NOT PER GEOMETRY: some corrupt values
// coincidentally match the valid pattern in BOTH readings (e.g.
// a pointer starting with 0x6... matches the "virtual" tag in both
// LE and BE) -- that is why we do not decide geometry by geometry, but
// instead count how many geometries of the file show the
// unambiguous corruption pattern (invalid in LE, valid in BE) and, if there is
// AT LEAST ONE, we assume ALL the geometries of that Drawable
// share the same corruption (more likely that a conversion bug
// affects the whole file equally, than that a single geometry
// is really different).
// ---------------------------------------------------------------------
static bool LooksLikeValidPtr(uint32_t v) {
    uint32_t tag = v & 0xF0000000u;
    return tag == PG_SYSTEM_BASE || tag == PG_GRAPHICS_BASE;
}

static int RunRepair(const std::string& inPath, const std::string& outPath) {
    Rsc7File file;
    std::string err;
    fs::path inFsPath(inPath);
    std::string ext = inFsPath.extension().string();
    if (!ext.empty() && ext[0] == '.') ext = ext.substr(1);
    std::string logicalName;
    Platform sourcePlatform = PlatformFromExtension(ext, &logicalName);

    if (sourcePlatform != Platform::PC) {
        std::cerr << "--repair is for PC files that were already converted (by this or another\n"
            << "tool) and ended up with geometries in the wrong endianness.\n"
            << "This file was detected as " << (sourcePlatform == Platform::Xenon ? "Xenon" : "Cell")
            << " by its extension -- use the normal conversion instead.\n";
        return 1;
    }

    if (!LoadRsc7(inPath, sourcePlatform, file, err)) {
        std::cerr << "Error reading: " << err << "\n";
        return 1;
    }
    if (logicalName != "Drawable" && logicalName != "Drawable Dictionary") {
        std::cerr << "--repair is only implemented for Drawable/Drawable Dictionary for now.\n";
        return 1;
    }

    PgBase pg(file.Physical, file.Virtual, Platform::PC);

    // Collect ALL the Geometry pointers of the Drawable (assumes a
    // single Drawable at offset 0; for a Drawable Dictionary the dictionary
    // would have to be resolved first -- not implemented yet).
    std::vector<uint8_t*> geometryPtrs;
    if (logicalName == "Drawable") {
        DrawableHeader dh = ReadDrawableHeader(pg, file.Physical.data());
        uint8_t* modelsArrHdr = pg.Resolve(dh.AllModelsPtr);
        if (modelsArrHdr) {
            PgArrayHeader modelsArr = ReadPgArrayHeader(pg, modelsArrHdr);
            uint8_t* modelPtrArr = pg.Resolve(modelsArr.ArrayPtr);
            for (uint16_t mi = 0; modelPtrArr && mi < modelsArr.Count && mi < 64; mi++) {
                uint8_t* mPtr = pg.Resolve(pg.ReadU32(modelPtrArr + mi * 4));
                if (!mPtr) continue;
                Model m = ReadModel(pg, mPtr);
                if (m.Geometries.ArrayPtr == 0 || m.Geometries.Count == 0 || m.Geometries.Count > 64) continue;
                uint8_t* geoPtrArr = pg.Resolve(m.Geometries.ArrayPtr);
                if (!geoPtrArr) continue;
                for (uint16_t gi = 0; gi < m.Geometries.Count; gi++) {
                    uint8_t* gPtr = pg.Resolve(pg.ReadU32(geoPtrArr + gi * 4));
                    if (gPtr) geometryPtrs.push_back(gPtr);
                }
            }
        }
    }

    if (geometryPtrs.empty()) {
        std::cout << "No geometries found (or the file is already fine / it is a case\n"
            << "not supported yet). Nothing was modified.\n";
        return 0;
    }

    // Diagnostic: count how many show the unambiguous corruption pattern
    // (invalid in LE, valid in BE).
    int corruptCount = 0;
    for (uint8_t* gPtr : geometryPtrs) {
        uint32_t vbdLE, vbdBE;
        memcpy(&vbdLE, gPtr + 0x0C, 4);
        vbdBE = Swap32(vbdLE); // the raw value in memory is already "native LE" for the host
        bool leOk = LooksLikeValidPtr(vbdLE);
        bool beOk = LooksLikeValidPtr(vbdBE);
        if (!leOk && beOk) corruptCount++;
    }

    std::cout << "Geometries found: " << geometryPtrs.size()
        << ", with a clear corruption pattern: " << corruptCount << "\n";

    if (corruptCount == 0) {
        std::cout << "No geometry shows the known corruption pattern.\n"
            << "Nothing was modified (the file may already be fine, or the\n"
            << "problem may be something other than what --repair knows how to fix).\n";
        return 0;
    }

    std::cout << "ALL the geometries of this file are assumed to share the\n"
        << "same corruption (Geometry/VertexBufferDesc/IndexBufferDesc headers\n"
        << "in big-endian) and all of them are repaired equally.\n\n";

    ResetGeometryConversionState();
    int repaired = 0, vtxFixed = 0;
    for (uint8_t* gPtr : geometryPtrs) {
        // sourceBE=true: THIS particular geometry is in BE (even though the
        // rest of the file, and the very pointer that led here,
        // are in LE). targetBE=false: we want to leave it in LE.
        GeometryConvertResult r = ConvertGeometryBuffersInPlace(
            file.Physical, file.Virtual, gPtr, /*sourceBE=*/true, /*targetBE=*/false);
        repaired++;
        if (r.VertexBufferConverted) vtxFixed++;
    }
    std::cout << "Geometries repaired: " << repaired << "/" << geometryPtrs.size()
        << " (vertex buffer fixed in " << vtxFixed << ", only already validated strides)\n";

    // --- Additional surgical pass: sweep the rest of Physical
    // looking for loose 4-byte words that follow the SAME corruption
    // pattern (invalid in LE, valid in BE) outside the
    // already mapped structures -- found in the user's real
    // file: a loose pointer at offset 0x8c, right before
    // ShaderGroup, with no direct relation to Geometry/VertexBufferDesc/
    // IndexBufferDesc. This pass is SAFE because it only acts on
    // words that ALREADY fail validation in LE (it never touches a pointer
    // that is already fine) and discards runs of ASCII text (shader/material
    // names have no endianness, they are never touched).
    auto looksLikePtr = [](uint32_t v) { return (v >> 24) == 0x50 || (v >> 24) == 0x60; };
    auto isTextWord = [](const uint8_t* p) {
        for (int i = 0; i < 4; i++) if (!((p[i] >= 32 && p[i] < 127) || p[i] == 0)) return false;
        return true;
    };
    int swept = 0;
    for (size_t off = 0; off + 4 <= file.Physical.size(); off += 4) {
        uint8_t* p = file.Physical.data() + off;
        if (isTextWord(p)) continue;
        uint32_t le; memcpy(&le, p, 4);
        uint32_t be = Swap32(le);
        if (!looksLikePtr(le) && looksLikePtr(be)) {
            memcpy(p, &be, 4);
            swept++;
        }
    }
    if (swept > 0)
        std::cout << "Additional pass (loose pointers outside Geometry): " << swept << " fixed\n";

    if (!SaveRsc7(outPath, file, Platform::PC, err)) {
        std::cerr << "Error saving: " << err << "\n";
        return 1;
    }
    std::cout << "\nDone -> " << outPath << "\n";
    return 0;
}static int RunVersionMap(const std::string& folder, const std::string& outCsv) {
    std::ofstream csv(outCsv);
    if (!csv) {
        std::cerr << "Could not create " << outCsv << "\n";
        return 1;
    }
    csv << "Path,Format,Platform,Version,PhysicalSize,VirtualSize,Error\n";

    int total = 0, ok = 0;
    for (auto& entry : fs::recursive_directory_iterator(folder)) {
        if (!entry.is_regular_file()) continue;
        std::string ext = entry.path().extension().string();
        if (!ext.empty() && ext[0] == '.') ext = ext.substr(1);

        std::string logicalName;
        Platform sourcePlatform = PlatformFromExtension(ext, &logicalName);
        if (logicalName.empty()) continue; // unrecognized extension, skip

        total++;
        Rsc7File file;
        std::string err;
        std::string path = entry.path().string();
        if (!LoadRsc7(path, sourcePlatform, file, err)) {
            csv << "\"" << path << "\"," << logicalName << ",,,,," << err << "\n";
            continue;
        }
        ok++;
        const char* platName = sourcePlatform == Platform::PC ? "PC" :
            sourcePlatform == Platform::Xenon ? "Xenon" : "Cell";
        csv << "\"" << path << "\"," << logicalName << "," << platName << ","
            << "0x" << std::hex << file.Header.Version << std::dec << ","
            << file.Physical.size() << "," << file.Virtual.size() << ",\n";
    }

    std::cout << "Scanned " << total << " recognized files, " << ok
        << " read successfully.\nMap saved to " << outCsv << "\n";
    return 0;
}

static int RealMain(int argc, char** argv);
static const char* PlatformName(Platform p);
static Platform ParsePlatformArg(const std::string& s);

// --dump <input> <pc|xenon|cell> <prefix>: writes the already
// decompressed blocks (prefix.sys / prefix.gfx) exactly as they are in memory
// (endianness of the source platform). Useful for inspecting and comparing.
static int RunDump(const std::string& in, const std::string& plat, const std::string& prefix) {
    Rsc7File f; std::string err;
    if (!LoadRsc7(in, ParsePlatformArg(plat), f, err)) { std::cerr << "Error: " << err << "\n"; return 2; }
    auto wr = [&](const std::string& p, const std::vector<uint8_t>& v) {
        std::ofstream o(p, std::ios::binary); o.write((const char*)v.data(), (std::streamsize)v.size());
    };
    wr(prefix + ".sys", f.Physical); wr(prefix + ".gfx", f.Virtual);
    std::cout << "sys=" << f.Physical.size() << " gfx=" << f.Virtual.size() << " version=0x" << std::hex << f.Header.Version << std::dec << "\n";
    return 0;
}

// --dump8 <input.ydr>: reads a Gen8 Drawable (modern PC ydr) and shows what
// the reader understands (shaders, parameters, geometries, vertices).
static void PrintDrawable8(const gen8::Gen8Drawable& d, const gen8::ReadReport& rep, const Rsc7File& f, bool verbose) {
    std::cout << "Drawable Gen8 '" << d.name << "'  version=0x" << std::hex << f.Header.Version << std::dec
        << "  system=" << f.Physical.size() << " graphics=" << f.Virtual.size() << "\n"
        << "  bbox min=(" << d.bboxMin.x << "," << d.bboxMin.y << "," << d.bboxMin.z << ") max=("
        << d.bboxMax.x << "," << d.bboxMax.y << "," << d.bboxMax.z << ")\n"
        << "  models=" << rep.models << " geometries=" << rep.geometries << " shaders=" << rep.shaders
        << " vertices=" << rep.vertices << " indices=" << rep.indices << "\n";
    for (auto& t : d.textures) std::cout << "  embedded texture '" << t.name << "' " << t.width << "x" << t.height << " mips=" << (int)t.levels << " fmt=" << (int)t.fmt << " hash=0x" << std::hex << t.hash << std::dec << "\n";
    if (d.bound) std::cout << "  bound: type " << (int)d.bound->type << " children=" << d.bound->children.size() << "\n";
    for (auto& w : rep.warnings) std::cout << "  WARNING: " << w << "\n";
    for (size_t i = 0; i < d.shaders.size(); i++) {
        auto& s = d.shaders[i];
        std::cout << "  shader[" << i << "] nameHash=0x" << std::hex << s.nameHash << " fileHash=0x" << s.fileHash << std::dec
            << " bucket=" << (int)s.renderBucket << " params=" << s.params.size() << "\n";
        for (auto& p : s.params) {
            std::cout << "    0x" << std::hex << p.hash << std::dec << (p.isTexture ? "  tex '" + p.textureName + "'" :
                "  vec4(" + std::to_string(p.vec4[0]) + "," + std::to_string(p.vec4[1]) + "," + std::to_string(p.vec4[2]) + "," + std::to_string(p.vec4[3]) + ")"
                + (p.extraVec4.empty() ? "" : " +" + std::to_string(p.extraVec4.size() / 4) + " vec4")) << "\n";
        }
    }
    for (size_t mi = 0; mi < d.modelsHigh.size(); mi++)
        for (size_t gi = 0; gi < d.modelsHigh[mi].geometries.size(); gi++) {
            auto& g = d.modelsHigh[mi].geometries[gi];
            std::cout << "  model " << mi << " geo " << gi << ": verts=" << g.vertices.size() << " idx=" << g.indices.size()
                << " shader=" << g.shaderIndex << " uv=" << (int)g.numUV << (g.hasColour0 ? " col0" : "") << (g.hasColour1 ? " col1" : "")
                << (g.hasTangent ? " tan" : "") << (g.hasBlend ? " blend" : "") << "\n";
            if (verbose) {
                double sp = 0, sn = 0, su = 0; uint64_t si = 0;
                for (auto& v : g.vertices) { sp += v.px + v.py + v.pz; sn += v.nx + v.ny + v.nz; su += v.uv[0][0] + v.uv[0][1]; }
                for (auto ix : g.indices) si += ix;
                std::cout << "    SUM pos=" << sp << " nrm=" << sn << " uv0=" << su << " idx=" << si << "\n";
                if (g.hasBlend) {
                    std::map<std::string, int> bwc, bic;
                    auto hex = [](uint32_t v) { char b[16]; const uint8_t* p = (const uint8_t*)&v; snprintf(b, sizeof b, "%02x%02x%02x%02x", p[0], p[1], p[2], p[3]); return std::string(b); };
                    for (auto& v : g.vertices) { bwc[hex(v.weightsRaw)]++; bic[hex(v.indicesRaw)]++; }
                    std::cout << "    BW(bytes in memory):"; int k = 0; for (auto& kv : bwc) { if (k++ >= 4) break; std::cout << " " << kv.first << "x" << kv.second; }
                    std::cout << "\n    BI(bytes in memory):"; k = 0; for (auto& kv : bic) { if (k++ >= 4) break; std::cout << " " << kv.first << "x" << kv.second; }
                    std::cout << "\n";
                }
            }
        }
    for (auto& w : rep.warnings) std::cout << "  WARNING: " << w << "\n";
}



static int RunDump8(const std::string& in, bool verbose = false) {
    Rsc7File f; std::string err;
    if (!LoadRsc7(in, Platform::PC, f, err)) { std::cerr << "Error: " << err << "\n"; return 2; }
    gen8::Gen8Drawable d; gen8::ReadReport rep;
    if (gen8::ReadGen8Drawable(f.Physical, f.Virtual, d, rep)) { PrintDrawable8(d, rep, f, verbose); return 0; }
    std::vector<gen8::Gen8DictEntry> ents; gen8::ReadReport rd;
    if (!gen8::ReadGen8Dictionary(f.Physical, f.Virtual, ents, rd)) { std::cerr << "Error: " << rep.error << "\n"; return 3; }
    std::cout << "Drawable Dictionary Gen8: " << ents.size() << " drawables\n";
    for (auto& e : ents) {
        std::cout << "== hash 0x" << std::hex << e.hash << std::dec << "\n";
        gen8::ReadReport one; one.models = 0;
        for (auto& m : e.drawable.modelsHigh) { one.models++; one.geometries += (int)m.geometries.size(); for (auto& g : m.geometries) { one.vertices += g.vertices.size(); one.indices += g.indices.size(); } }
        one.shaders = (int)e.drawable.shaders.size();
        PrintDrawable8(e.drawable, one, f, verbose);
    }
    return 0;
}

// --rewrite8 <in.ydr> <out.ydr>: reads a Gen8 and writes it again with the
// own writer. Serves as a round-trip test (validate with fivefury).
static int RunRewrite8(const std::string& in, const std::string& out) {
    Rsc7File f; std::string err;
    if (!LoadRsc7(in, Platform::PC, f, err)) { std::cerr << "Error: " << err << "\n"; return 2; }
    gen8::Gen8Drawable d; gen8::ReadReport rep;
    if (!gen8::ReadGen8Drawable(f.Physical, f.Virtual, d, rep)) { std::cerr << "Error: " << rep.error << "\n"; return 3; }
    for (auto& w : rep.warnings) std::cout << "WARNING: " << w << "\n";
    auto bytes = gen8::BuildGen8DrawableFile(d, f.Header.Version);
    std::ofstream o(out, std::ios::binary); o.write((const char*)bytes.data(), (std::streamsize)bytes.size());
    std::cout << "Written " << out << " (" << bytes.size() << " bytes), skeleton: " << (d.hadSkeleton ? std::to_string(d.skeleton.bones.size()) + " bones" : "no") << "\n";
    return 0;
}

// --to-gen8 <input> <pc|xenon|cell> <output.ydr>: converts a 2013 Drawable
// (xdr/cdr/ydr 2013) to the Gen8 format read by Sollumz/CodeWalker.
static int RunToGen8(const std::string& in, const std::string& plat, const std::string& out) {
    Rsc7File f; std::string err;
    Platform p = ParsePlatformArg(plat);
    if (!LoadRsc7(in, p, f, err)) { std::cerr << "Error: " << err << "\n"; return 2; }
    gen8::Gen8Drawable d; gen8::ReadReport rep;
    if (!gen8::ReadGen7Drawable(f, 0, d, rep)) { std::cerr << "Error: " << rep.error << "\n"; return 3; }
    for (auto& w : rep.warnings) std::cout << "WARNING: " << w << "\n";
    auto bytes = gen8::BuildGen8DrawableFile(d, 0xa5);
    std::ofstream o(out, std::ios::binary); o.write((const char*)bytes.data(), (std::streamsize)bytes.size());
    std::cout << "Gen8 written: " << out << " (" << bytes.size() << " bytes) -- models=" << rep.models
        << " geometries=" << rep.geometries << " shaders=" << rep.shaders << " vertices=" << rep.vertices
        << " indices=" << rep.indices << " skeleton=" << (d.hadSkeleton ? std::to_string(d.skeleton.bones.size()) + " bones" : "no") << "\n";
    return 0;
}

// --to-gen7 <input.ydr(Gen8)> <xenon|pc> <output>: Gen8 -> 2013 Drawable.
static int RunToGen7(const std::string& in, const std::string& plat, const std::string& out) {
    Rsc7File f; std::string err;
    if (!LoadRsc7(in, Platform::PC, f, err)) { std::cerr << "Error: " << err << "\n"; return 2; }
    Platform p = ParsePlatformArg(plat);
    Rsc7File o; gen8::WriteReport wr;
    gen8::Gen8Drawable d; gen8::ReadReport rep;
    std::string ext = fs::path(in).extension().string();
    for (auto& c : ext) c = (char)tolower((unsigned char)c);
    bool ok = false, isDict = false;
    if (ext == ".ydd") isDict = true;
    if (!isDict) {
        ok = gen8::ReadGen8Drawable(f.Physical, f.Virtual, d, rep);
        if (!ok) { std::vector<gen8::Gen8DictEntry> t; gen8::ReadReport r2; if (gen8::ReadGen8Dictionary(f.Physical, f.Virtual, t, r2)) isDict = true; }
    }
    if (isDict) {
        std::vector<gen8::Gen8DictEntry> ents;
        if (!gen8::ReadGen8Dictionary(f.Physical, f.Virtual, ents, rep)) { std::cerr << "Error: " << rep.error << "\n"; return 3; }
        for (auto& w : rep.warnings) std::cout << "WARNING: " << w << "\n";
        if (!gen8::BuildGen7DictionaryFile(ents, p, o, wr)) { std::cerr << "Error: " << wr.error << "\n"; return 4; }
        std::cout << "Dictionary with " << ents.size() << " drawables.\n";
    } else {
        if (!ok) { std::cerr << "Error: " << rep.error << "\n"; return 3; }
        for (auto& w : rep.warnings) std::cout << "WARNING: " << w << "\n";
        if (!gen8::BuildGen7DrawableFile(d, p, o, wr)) { std::cerr << "Error: " << wr.error << "\n"; return 4; }
    }
    for (auto& w : wr.warnings) std::cout << "WARNING: " << w << "\n";
    if (!SaveRsc7(out, o, p, err)) { std::cerr << "Error: " << err << "\n"; return 5; }
    std::cout << "Gen7 written: " << out << " (version 0x" << std::hex << o.Header.Version << std::dec << ", phys=" << wr.physicalSize << " virt=" << wr.virtualSize << ")\n";
    return 0;
}

// Folder mode: GTAConverter.exe <input_folder> <pc|xenon|cell> [output_folder]
// Recursively converts all files with a known extension; each one in a separate process
// (a failure does not stop the rest). The subfolder structure is preserved.
static int RunFolder(const char* exe, const std::string& inDir, const std::string& target, const std::string& outDirArg) {
    Platform tp;
    try { tp = ParsePlatformArg(target); } catch (const std::exception& e) { std::cerr << "Error: " << e.what() << "\n"; return 1; }
    fs::path in(inDir), out = outDirArg.empty() ? (in / ("converted_" + target)) : fs::path(outDirArg);
    std::error_code ec; fs::create_directories(out, ec);
    int ok = 0, fail = 0, skip = 0;
    std::vector<fs::path> files;
    for (auto& e : fs::recursive_directory_iterator(in, ec)) {
        if (!e.is_regular_file()) continue;
        fs::path p = e.path();
        if (p.string().find(out.string()) == 0) continue;   // do not reconvert the output folder
        files.push_back(p);
    }
    std::sort(files.begin(), files.end());
    for (auto& p : files) {
        std::string ext = p.extension().string(); if (!ext.empty()) ext = ext.substr(1);
        std::string logical; Platform sp = PlatformFromExtension(ext, &logical);
        if (logical.empty()) { skip++; continue; }
        if (sp == tp) { std::cout << "[skipped, already " << PlatformName(tp) << "] " << p.filename().string() << "\n"; skip++; continue; }
        fs::path rel = fs::relative(p.parent_path(), in, ec);
        fs::path od = out / rel; fs::create_directories(od, ec);
        fs::path o = od / (p.stem().string() + "." + TranslateExtension(ext, tp));
        std::string cmd = "\"\"" + std::string(exe) + "\" --max-tex " + std::to_string(gtac::gen8::g_maxTexSize) + " --tex-budget " + std::to_string(gtac::gen8::g_texBudgetKB) +
            " --max-tris " + std::to_string(gtac::gen8::g_maxTrisHigh) + " \"" + p.string() + "\" " + target + " \"" + o.string() + "\" > \"" + o.string() + ".log\" 2>&1\"";
        std::cout << "[" << (ok + fail + 1) << "] " << p.filename().string() << " -> " << o.filename().string() << " ... " << std::flush;
        int rc = std::system(cmd.c_str());
        if (rc == 0 && fs::exists(o)) { std::cout << "OK\n"; ok++; fs::remove(fs::path(o.string() + ".log"), ec); }
        else { std::cout << "ERROR (ver " << o.filename().string() << ".log)\n"; fail++; }
    }
    std::cout << "\nFolder: " << ok << " converted, " << fail << " with errors, " << skip << " skipped. Output: " << out.string() << "\n";
    return fail ? 3 : 0;
}

// Classifies the textures of a .ytd by the shader slot that uses them (DiffuseSampler 20 / BumpSampler 22 / SpecSampler 23) by reading the
// sibling .yft/.ydr/.ydd: without usage 22/23 the 2013 engine does not apply the normal/spec swizzle and they come out black on console.
static void PreloadTexRoles(const fs::path& ytdPath) {
    std::string st = ytdPath.stem().string(); fs::path dir = ytdPath.parent_path();
    std::vector<std::string> stems = { st };
    if (st.size() > 3 && st.compare(st.size() - 3, 3, "_hi") == 0) stems.push_back(st.substr(0, st.size() - 3));
    else { stems.push_back(st + "_hi"); stems.push_back(st + "hi"); }
    int savedTris = gtac::gen8::g_maxTrisHigh; gtac::gen8::g_maxTrisHigh = 300;       // only the shaders matter: no deep decimation
    int found = 0;
    for (auto& sn : stems) for (const char* ext : { ".yft", ".ydr", ".ydd" }) {
        fs::path fp = dir / (sn + ext); std::error_code ec; if (!fs::exists(fp, ec)) continue;
        Rsc7File f; std::string e;
        if (!LoadRsc7(fp.string(), Platform::PC, f, e)) continue;
        try {
            if (std::string(ext) == ".yft") { Rsc7File o; std::vector<std::string> ws; std::string fe; if (gen8::ConvertFragGen8ToGen7(f, o, ws, fe, Platform::Xenon)) found++; }
            else if (std::string(ext) == ".ydr") { gen8::Gen8Drawable d; gen8::ReadReport rr; Rsc7File o; gen8::WriteReport wr; if (gen8::ReadGen8Drawable(f.Physical, f.Virtual, d, rr) && gen8::BuildGen7DrawableFile(d, Platform::Xenon, o, wr)) found++; }
            else { std::vector<gen8::Gen8DictEntry> ents; gen8::ReadReport rr; Rsc7File o; gen8::WriteReport wr; if (gen8::ReadGen8Dictionary(f.Physical, f.Virtual, ents, rr) && gen8::BuildGen7DictionaryFile(ents, Platform::Xenon, o, wr)) found++; }
        } catch (...) {}
    }
    gtac::gen8::g_maxTrisHigh = savedTris;
    if (found) std::cout << "INFO: texture usage (diffuse/normal/spec) taken from " << found << " sibling model(s); " << gtac::gen8::g_texUsageHint.size() << " texture(s) classified by shader slot.\n";
}

int main(int argc, char** argv) {
    // --max-tex N : texture side limit when writing Xbox 360 / PS3 (default 512; 0 = no limit). Also GTAC_MAX_TEX.
    if (const char* e = getenv("GTAC_MAX_TEX")) gtac::gen8::g_maxTexSize = atoi(e);
    if (const char* e = getenv("GTAC_MAX_TRIS")) gtac::gen8::g_maxTrisHigh = atoi(e);
    for (int i = 1; i + 1 < argc;) {
        if (std::string(argv[i]) == "--max-tris") { gtac::gen8::g_maxTrisHigh = atoi(argv[i + 1]); for (int k = i; k + 2 < argc; k++) argv[k] = argv[k + 2]; argc -= 2; }
        else if (std::string(argv[i]) == "--tex-budget") { gtac::gen8::g_texBudgetKB = atoi(argv[i + 1]); for (int k = i; k + 2 < argc; k++) argv[k] = argv[k + 2]; argc -= 2; }
        else if (std::string(argv[i]) == "--only-used") {
            Rsc7File uf; std::string uerr;
            if (LoadRsc7(argv[i + 1], Platform::PC, uf, uerr) || LoadRsc7(argv[i + 1], Platform::Xenon, uf, uerr)) {
                std::string blob((const char*)uf.Physical.data(), uf.Physical.size()); blob.append((const char*)uf.Virtual.data(), uf.Virtual.size());
                for (auto& c : blob) c = (char)tolower((unsigned char)c);
                gtac::gen8::g_texKeepBlob = blob;
            } else std::cerr << "WARNING: --only-used: could not read " << argv[i + 1] << ": " << uerr << "\n";
            for (int k = i; k + 2 < argc; k++) argv[k] = argv[k + 2]; argc -= 2; }
        else if (std::string(argv[i]) == "--max-tex") { gtac::gen8::g_maxTexSize = atoi(argv[i + 1]); for (int k = i; k + 2 < argc; k++) argv[k] = argv[k + 2]; argc -= 2; }
        else i++;
    }
    if (argc >= 3 && argv[1][0] != '-' && fs::is_directory(argv[1]))
        return RunFolder(argv[0], argv[1], argv[2], argc >= 4 ? argv[3] : "");
    if (argc >= 2 && std::string(argv[1]) == "--dump8") {
        if (argc < 3) { std::cout << "Usage: GTAConverter.exe --dump8 <input.ydr>\n"; return 1; }
        return RunDump8(argv[2], argc >= 4 && std::string(argv[3]) == "-v");
    }
    if (argc >= 2 && std::string(argv[1]) == "--to-gen8") {
        if (argc < 5) { std::cout << "Usage: GTAConverter.exe --to-gen8 <input> <pc|xenon|cell> <output.ydr>\n"; return 1; }
        try { return RunToGen8(argv[2], argv[3], argv[4]); } catch (const std::exception& e) { std::cerr << "Error: " << e.what() << "\n"; return 2; }
    }
    // --stress-gen7 <in.ydd> <copies> <out.xdd>: load test (replicates the drawables).
    if (argc >= 5 && std::string(argv[1]) == "--stress-gen7") {
        Rsc7File f; std::string err;
        if (!LoadRsc7(argv[2], Platform::PC, f, err)) { std::cerr << err << "\n"; return 2; }
        std::vector<gen8::Gen8DictEntry> ents, big; gen8::ReadReport rep;
        if (!gen8::ReadGen8Dictionary(f.Physical, f.Virtual, ents, rep)) { std::cerr << rep.error << "\n"; return 3; }
        int n = atoi(argv[3]);
        for (int c = 0; c < n; c++) for (auto e : ents) { e.hash += (uint32_t)c * 7919u; big.push_back(e); }
        Rsc7File o; gen8::WriteReport wr;
        if (!gen8::BuildGen7DictionaryFile(big, Platform::Xenon, o, wr)) { std::cerr << "Error: " << wr.error << "\n"; return 4; }
        std::cout << "drawables=" << big.size() << " phys=" << wr.physicalSize << " virt=" << wr.virtualSize << " flags=" << std::hex << o.Header.FlagsPhys << "/" << o.Header.FlagsVirt << std::dec << "\n";
        return SaveRsc7(argv[4], o, Platform::Xenon, err) ? 0 : 5;
    }
    if (argc >= 2 && std::string(argv[1]) == "--to-gen7") {
        if (argc < 5) { std::cout << "Usage: GTAConverter.exe --to-gen7 <input.ydr> <xenon|pc> <output>\n"; return 1; }
        try { return RunToGen7(argv[2], argv[3], argv[4]); } catch (const std::exception& e) { std::cerr << "Error: " << e.what() << "\n"; return 2; }
    }
    if (argc >= 2 && std::string(argv[1]) == "--rewrite8") {
        if (argc < 4) { std::cout << "Usage: GTAConverter.exe --rewrite8 <input.ydr> <output.ydr>\n"; return 1; }
        return RunRewrite8(argv[2], argv[3]);
    }
    if (argc >= 2 && std::string(argv[1]) == "--versionmap") {
        if (argc < 3) {
            std::cout << "Usage: GTAConverter.exe --versionmap <folder> [output.csv]\n";
            return 1;
        }
        std::string outCsv = argc >= 4 ? argv[3] : "versionmap.csv";
        return RunVersionMap(argv[2], outCsv);
    }
    if (argc >= 2 && std::string(argv[1]) == "--bnd-info") {
        // --bnd-info <file> <pc|xenon|cell> <bn|bd>: summary of the bounds model
        if (argc < 5) { std::cout << "Usage: --bnd-info <file> <pc|xenon|cell> <bn|bd>\n"; return 1; }
        Rsc7File f; std::string err; Platform pl = ParsePlatformArg(argv[3]);
        if (!LoadRsc7(argv[2], pl, f, err)) { std::cerr << "Error: " << err << "\n"; return 2; }
        gen8::BndFile bf; gen8::ReadReport rr; bool dict = std::string(argv[4]) == "bd";
        bool ok = pl == Platform::PC ? gen8::ReadGen8Bounds(f.Physical, f.Virtual, dict, bf, rr) : gen8::ReadGen7Bounds(f, dict, bf, rr);
        for (auto& w : rr.warnings) std::cout << "WARNING: " << w << "\n";
        if (!ok) { std::cerr << "Error: " << rr.error << "\n"; return 3; }
        std::function<void(const gen8::BndNode&, int)> pr = [&](const gen8::BndNode& n, int d) {
            auto cs = [](const void* p, size_t n) { uint32_t h = 2166136261u; for (size_t i = 0; i < n; i++) { h ^= ((const uint8_t*)p)[i]; h *= 16777619u; } return h; };
            std::cout << std::string(d * 2, ' ') << "type=" << (int)n.type << " verts=" << n.verts.size() / 3 << " polys=" << n.polys.size() << " mats=" << n.mats.size()
                << " bvhNodes=" << n.bvh.nodes.size() / 16 << " trees=" << n.bvh.trees.size() / 16 << " children=" << n.children.size()
                << std::hex << " hv=" << cs(n.verts.data(), n.verts.size() * 2) << " hp=" << cs(n.polys.data(), n.polys.size() * 16)
                << " hn=" << cs(n.bvh.nodes.data(), n.bvh.nodes.size()) << " hm=" << cs(n.mats.data(), n.mats.size() * 8) << " hh=" << cs(&n.radius, 4) << std::dec << "\n";
            for (auto& c : n.children) { std::cout << std::string(d * 2 + 1, ' ') << "xf="; std::cout << std::hex << cs(c.m, 64) << " fl=" << c.flags1 << "," << c.flags2 << std::dec << "\n"; pr(*c.bound, d + 1); }
        };
        for (size_t i = 0; i < bf.items.size(); i++) { if (dict) std::cout << "hash 0x" << std::hex << bf.hashes[i] << std::dec << "\n"; pr(*bf.items[i], 0); }
        return 0;
    }
    if (argc >= 2 && std::string(argv[1]) == "--dump-tex") {
        // --dump-tex <ytd|xtd> <pc|xenon> <prefix>: extracts each texture as .dds
        if (argc < 5) { std::cout << "Usage: GTAConverter.exe --dump-tex <input> <pc|xenon> <prefix>\n"; return 1; }
        Rsc7File f; std::string err; Platform pl = ParsePlatformArg(argv[3]);
        if (!LoadRsc7(argv[2], pl, f, err)) { std::cerr << "Error: " << err << "\n"; return 2; }
        std::vector<gen8::Gen8Texture> tx; gen8::ReadReport rr;
        bool ok = pl == Platform::PC ? gen8::ReadGen8TexDict(f.Physical, f.Virtual, tx, rr) : gen8::ReadGen7TexDict(f, tx, rr);
        for (auto& w : rr.warnings) std::cout << "WARNING: " << w << "\n";
        if (!ok) { std::cerr << "Error: " << rr.error << "\n"; return 3; }
        for (auto& t : tx) {
            auto dds = gen8::MakeDds(t);
            std::ofstream o(std::string(argv[4]) + t.name + ".dds", std::ios::binary);
            o.write((const char*)dds.data(), (std::streamsize)dds.size());
            std::cout << t.name << " " << t.width << "x" << t.height << " mips=" << (int)t.levels << " fmt=" << (int)t.fmt << " usage=" << t.usage << " hash=0x" << std::hex << t.hash << std::dec << "\n";
        }
        return 0;
    }
    if (argc >= 2 && std::string(argv[1]) == "--dump") {
        if (argc < 5) { std::cout << "Usage: GTAConverter.exe --dump <input> <pc|xenon|cell> <prefix>\n"; return 1; }
        return RunDump(argv[2], argv[3], argv[4]);
    }
    if (argc >= 2 && std::string(argv[1]) == "--repair") {
        if (argc < 4) {
            std::cout << "Usage: GTAConverter.exe --repair <input.ydr> <output.ydr>\n";
            return 1;
        }
        return RunRepair(argv[2], argv[3]);
    }
    return RealMain(argc, argv);
}

static Platform ParsePlatformArg(const std::string& s) {
    std::string l = s;
    for (auto& c : l) c = (char)tolower((unsigned char)c);
    if (l == "pc") return Platform::PC;
    if (l == "xenon" || l == "x360" || l == "xbox360" || l == "xbox") return Platform::Xenon;
    if (l == "cell" || l == "ps3") return Platform::Cell;
    throw std::runtime_error("Unknown platform: " + s + " (use pc | xenon | cell)");
}

static const char* PlatformName(Platform p) {
    switch (p) {
        case Platform::PC: return "PC";
        case Platform::Xenon: return "Xenon (Xbox 360)";
        case Platform::Cell: return "Cell (PS3)";
    }
    return "?";
}

// Converts ONE Drawable (header + ShaderGroup + Models + Skeleton + geometry
// buffers) that starts at `off` within Physical. Used by .ydr and
// by each entry of a .ydd.
static void ConvertDrawableAt(Rsc7File& file, size_t off, bool sourceBE, bool targetBE,
    Platform targetPlatform, const std::string& label) {
    {
        ConvertDrawableHeaderInPlace(file.Physical, off, sourceBE, targetBE);
        std::cout << "Structural converter applied: Drawable " << label << " (offset 0x" << std::hex << off << std::dec << ")\n"
            << "converted from " << PlatformName(file.SourcePlatform) << " to "
            << PlatformName(targetPlatform) << ".\n";

        DrawableHeader dh = ReadDrawableHeader(
            PgBase(file.Physical, file.Virtual, targetPlatform), file.Physical.data() + off);
        bool shOk = ConvertShaderGroupChainInPlace(file.Physical, file.Virtual,
            dh.ShaderGroupPtr, sourceBE, targetBE);
        bool moOk = ConvertModelArrayChainInPlace(file.Physical, file.Virtual,
            dh.AllModelsPtr, sourceBE, targetBE);
        SkeletonConvertStats skStats;
        bool skOk = dh.SkeletonPtr != 0 &&
            ConvertSkeletonInPlace(file.Physical, file.Virtual, dh.SkeletonPtr, sourceBE, targetBE, &skStats);
        std::cout << "  ShaderGroup/Shaders/Parameters converted: " << (shOk ? "yes" : "no (invalid pointer)") << "\n"
            << "  Models (headers) converted: " << (moOk ? "yes" : "no (invalid pointer)") << "\n";
        if (dh.SkeletonPtr != 0)
            std::cout << "  Skeleton converted: " << (skOk ? "yes" : "no") << " (" << skStats.bones << " bones, "
                << skStats.tags << " bone-tags" << (skStats.skippedOverlaps ? ", WARNING: overlapping structures skipped" : "") << ")\n";

        // Walk through Models -> Geometries and convert their real vertex/index
        // buffers (see converters/Geometry.h). The Model headers
        // are ALREADY in target endianness (just converted above
        // by ConvertModelArrayChainInPlace); the array-of-pointers-to-
        // geometries of EACH model, and the geometries themselves, are still
        // in SOURCE endianness -- they are read/written taking care
        // not to mix the two.
        int geosOk = 0, geosTotal = 0, idxOk = 0, vtxOk = 0, declOk = 0;
        std::vector<uint32_t> unsupportedStrides;
        if (moOk && dh.AllModelsPtr != 0) {
            PgBase pgTarget(file.Physical, file.Virtual, targetPlatform);
            PgBase pgSource(file.Physical, file.Virtual, file.SourcePlatform);
            uint8_t* modelsArrHdr = pgTarget.Resolve(dh.AllModelsPtr);
            if (modelsArrHdr) {
                PgArrayHeader modelsArr = ReadPgArrayHeader(pgTarget, modelsArrHdr);
                uint8_t* modelPtrArr = pgTarget.Resolve(modelsArr.ArrayPtr);
                for (uint16_t mi = 0; modelPtrArr && mi < modelsArr.Count && mi < 64; mi++) {
                    uint32_t modelPtr = pgTarget.ReadU32(modelPtrArr + mi * 4);
                    uint8_t* mPtr = pgTarget.Resolve(modelPtr);
                    if (!mPtr) continue;
                    Model m = ReadModel(pgTarget, mPtr); // header already in target endianness

                    if (m.Geometries.ArrayPtr == 0 || m.Geometries.Count == 0 || m.Geometries.Count > 64)
                        continue;
                    // The array-of-pointers-to-geometries is still in
                    // SOURCE endianness (nobody has touched it yet).
                    uint8_t* geoPtrArr = pgSource.Resolve(m.Geometries.ArrayPtr);
                    if (!geoPtrArr) continue;

                    for (uint16_t gi = 0; gi < m.Geometries.Count; gi++) {
                        uint32_t geoPtrRaw = pgSource.ReadU32(geoPtrArr + gi * 4);
                        uint8_t* geoPtr = pgSource.Resolve(geoPtrRaw);
                        if (!geoPtr) continue;
                        geosTotal++;

                        GeometryConvertResult gr = ConvertGeometryBuffersInPlace(
                            file.Physical, file.Virtual, geoPtr, sourceBE, targetBE);
                        if (gr.AlreadyConverted) {
                            // already processed via another model: count it as ok
                            idxOk++; vtxOk++; geosOk++;
                            pgTarget.WriteU32(geoPtrArr + gi * 4, geoPtrRaw, targetBE);
                            continue;
                        }
                        if (gr.IndexBufferConverted) idxOk++;
                        if (gr.ConvertedByDecl) declOk++;
                        if (gr.FetchEndian >= 0 && gr.FetchEndian != 2)
                            std::cout << "  WARNING: the vertex buffer fetch constant uses endian mode "
                                << gr.FetchEndian << " (not 8in32); the per-word swap may be incorrect.\n";
                        if (gr.VertexBufferConverted) { vtxOk++; geosOk++; }
                        else if (gr.VertexStride != 0) unsupportedStrides.push_back(gr.VertexStride);

                        // Rewrite the pointer of this entry in target
                        // endianness (the value does not change, only its
                        // byte representation).
                        pgTarget.WriteU32(geoPtrArr + gi * 4, geoPtrRaw, targetBE);
                    }
                }
            }
        }

        std::cout << "  Geometries found: " << geosTotal << "\n"
            << "  Index buffer converted in: " << idxOk << "/" << geosTotal << " (always safe)\n"
            << "  Vertex buffer converted in: " << vtxOk << "/" << geosTotal
            << " (" << declOk << " guided by the real VertexDeclaration; the rest, only strides 36/44)\n";
        if (!unsupportedStrides.empty()) {
            std::cout << "  WARNING: " << (geosTotal - geosOk) << " geometry(ies) with a stride NOT supported yet (";
            for (size_t i = 0; i < unsupportedStrides.size(); i++)
                std::cout << unsupportedStrides[i] << (i+1<unsupportedStrides.size() ? ", " : "");
            std::cout << " bytes) -- its vertex buffer was left UNCONVERTED (indices yes).\n";
        }
        std::cout << "\n";
    }
}

static int RealMain(int argc, char** argv) {
    std::cout << "LosSantosConverter - PC x64 <-> Xbox360 (Xenon) <-> PS3 (Cell)\n";
    std::cout << "RSC7 container conversion (RAGE / GTA V)\n\n";

    if (argc < 3) {
#ifdef _WIN32
        if (argc == 1) {   // double click: open the graphical interface if it is next to the exe
            std::error_code gec; fs::path gui = fs::absolute(fs::path(argv[0]), gec).parent_path() / "GTAConverterGUI.exe";
            if (!gec && fs::exists(gui, gec)) { std::string c = "\"start \"\" \"" + gui.string() + "\"\""; if (std::system(c.c_str()) == 0) return 0; }
        }
#endif
        std::cout << "Usage: LosSantosConverter.exe <input_file> <pc|xenon|cell> [output]\n";
        return 1;
    }

    std::string inPath = argv[1];
    Platform targetPlatform;
    try {
        targetPlatform = ParsePlatformArg(argv[2]);
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
        return 1;
    }

    fs::path inFsPath(inPath);
    std::string ext = inFsPath.extension().string();
    if (!ext.empty() && ext[0] == '.') ext = ext.substr(1);

    std::string logicalName;
    Platform sourcePlatform = PlatformFromExtension(ext, &logicalName);

    std::string outPath;
    if (argc >= 4) {
        outPath = argv[3];
    } else {
        std::string newExt = TranslateExtension(ext, targetPlatform);
        outPath = (inFsPath.parent_path() / (inFsPath.stem().string() + "." + newExt)).string();
    }

    std::cout << "Input   : " << inPath << "  (" << (logicalName.empty() ? "unknown format" : logicalName)
        << ", extension ." << ext << ")\n";
    std::cout << "Target  : " << outPath << "  (" << PlatformName(targetPlatform) << ")\n\n";

    {   // PSO ("PSIN"): ymt/ymf/xmt/xmf/cmt/cmf -- always big endian; only the layout changes (4/8-byte pointers)
        std::ifstream pf(inPath, std::ios::binary | std::ios::ate);
        if (pf) {
            size_t sz = (size_t)pf.tellg(); pf.seekg(0); std::vector<uint8_t> raw(sz); pf.read((char*)raw.data(), (std::streamsize)sz);
            if (gen8::LooksLikePsoBytes(raw)) {
                bool srcG8 = (sourcePlatform == Platform::PC), dstG8 = (targetPlatform == Platform::PC);
                std::vector<uint8_t> o; std::vector<std::string> ws; std::string perr;
                if (srcG8 == dstG8 && sourcePlatform == targetPlatform) { std::cerr << "Source and target are the same platform.\n"; return 2; }
                if (gen8::ConvertPso(raw, srcG8, dstG8, o, ws, perr)) {
                    for (auto& w : ws) std::cout << "WARNING: " << w << "\n";
                    std::ofstream of(outPath, std::ios::binary); of.write((const char*)o.data(), (std::streamsize)o.size());
                    std::cout << "Full PSO metadata conversion (re-layout guided by the schema).\nDone -> " << outPath << "\n";
                    return 0;
                }
                std::cerr << "Error PSO: " << perr << "\n"; return 2;
            }
        }
    }

    Rsc7File file;
    std::string err;
    if (!LoadRsc7(inPath, sourcePlatform, file, err)) {
        std::cerr << "Error reading RSC7: " << err << "\n";
        return 2;
    }

    std::cout << "Platform detected in the source file: " << PlatformName(file.SourcePlatform) << "\n";
    std::cout << "  Version        : 0x" << std::hex << file.Header.Version << std::dec << "\n";
    std::cout << "  Physical block: " << file.Physical.size() << " bytes\n";
    std::cout << "  Virtual block : " << file.Virtual.size() << " bytes\n\n";

    bool isBoundsFormat = (logicalName == "Bounds");
    bool isDrawableFormat = (logicalName == "Drawable");
    bool isDictionaryFormat = (logicalName == "Drawable Dictionary");

    if ((file.SourcePlatform == Platform::PC && targetPlatform != Platform::PC) ||
        (targetPlatform == Platform::PC && file.SourcePlatform != Platform::PC)) {
        if (isBoundsFormat || isDrawableFormat || isDictionaryFormat) {
            std::cout << "WARNING: conversion " << PlatformName(file.SourcePlatform) << " <-> "
                << PlatformName(targetPlatform) << " crosses Little/Big Endian.\n"
                << "       There is a real structural converter for this format (see details below),\n"
                << "       but it is still partial -- it does not cover 100% of the internal content.\n\n";
        } else {
            std::cout << "WARNING: conversion " << PlatformName(file.SourcePlatform) << " <-> "
                << PlatformName(targetPlatform) << " crosses Little/Big Endian.\n"
                << "       The RSC7 container is written correctly, but the internal\n"
                << "       CONTENT of the resource (\"" << logicalName << "\") needs a\n"
                << "       format-specific converter to have its fields (floats,\n"
                << "       pointers, integers) in the correct byte order. See README.md\n"
                << "       -> section \"Extending to a new format\".\n\n";
        }
    }

    // PC Gen8 Drawable (0xA5) <-> 2013 Drawable (0xA4 Xbox 360): FULL
    // content conversion and version change. If the file is not of the
    // expected format (e.g. PC 2013 or PS3/SPU) it falls back to the structural converter.
    if (isDrawableFormat && file.SourcePlatform != targetPlatform) {
        if (file.SourcePlatform == Platform::PC && targetPlatform != Platform::PC) {
            gen8::Gen8Drawable d; gen8::ReadReport rr;
            if (gen8::ReadGen8Drawable(file.Physical, file.Virtual, d, rr)) {
                Rsc7File o; gen8::WriteReport wr;
                if (gen8::BuildGen7DrawableFile(d, targetPlatform, o, wr)) {
                    for (auto& w : wr.warnings) std::cout << "WARNING: " << w << "\n";
                    if (!SaveRsc7(outPath, o, targetPlatform, err)) { std::cerr << "Error writing RSC7: " << err << "\n"; return 3; }
                    std::cout << "Full conversion Gen8 -> 2013 (" << PlatformName(targetPlatform) << "): version 0x" << std::hex << file.Header.Version
                        << " -> 0x" << o.Header.Version << std::dec << "\nDone -> " << outPath << "\n";
                    return 0;
                }
                std::cout << "WARNING: Gen8 -> 2013 could not be completed (" << wr.error << "); the structural converter is used.\n";
            }
        } else if ((file.SourcePlatform == Platform::Xenon || file.SourcePlatform == Platform::Cell) && targetPlatform == Platform::PC) {
            gen8::Gen8Drawable d; gen8::ReadReport rr;
            if (gen8::ReadGen7Drawable(file, 0, d, rr)) {
                for (auto& w : rr.warnings) std::cout << "WARNING: " << w << "\n";
                auto bytes = gen8::BuildGen8DrawableFile(d, RemapVersion(ext, file.Header.Version, file.SourcePlatform, targetPlatform));
                std::ofstream of(outPath, std::ios::binary);
                of.write((const char*)bytes.data(), (std::streamsize)bytes.size());
                std::cout << "Full conversion 2013 (" << PlatformName(file.SourcePlatform) << ") -> Gen8 (PC): version 0x" << std::hex << file.Header.Version
                    << " -> 0xa5" << std::dec << "\nDone -> " << outPath << "\n";
                return 0;
            }
            std::cout << "WARNING: 2013 -> Gen8 could not be completed (" << rr.error << "); the structural converter is used.\n";
        }
    }

    // Drawable Dictionary (ydd/xdd): same idea as the standalone Drawable.
    if (isDictionaryFormat && file.SourcePlatform != targetPlatform) {
        if (file.SourcePlatform == Platform::PC && targetPlatform != Platform::PC) {
            std::vector<gen8::Gen8DictEntry> ents; gen8::ReadReport rr;
            if (gen8::ReadGen8Dictionary(file.Physical, file.Virtual, ents, rr)) {
                Rsc7File o; gen8::WriteReport wr;
                if (gen8::BuildGen7DictionaryFile(ents, targetPlatform, o, wr)) {
                    for (auto& w : rr.warnings) std::cout << "WARNING: " << w << "\n";
                    for (auto& w : wr.warnings) std::cout << "WARNING: " << w << "\n";
                    if (!SaveRsc7(outPath, o, targetPlatform, err)) { std::cerr << "Error writing RSC7: " << err << "\n"; return 3; }
                    std::cout << "Full conversion Gen8 -> 2013 (" << PlatformName(targetPlatform) << "), " << ents.size() << " drawables: version 0x" << std::hex
                        << file.Header.Version << " -> 0x" << o.Header.Version << std::dec << "\nDone -> " << outPath << "\n";
                    return 0;
                }
                std::cout << "WARNING: Gen8 -> 2013 could not be completed (" << wr.error << "); the structural converter is used.\n";
            }
        } else if ((file.SourcePlatform == Platform::Xenon || file.SourcePlatform == Platform::Cell) && targetPlatform == Platform::PC) {
            std::vector<gen8::Gen8DictEntry> ents; gen8::ReadReport rr;
            if (gen8::ReadGen7Dictionary(file, ents, rr)) {
                for (auto& w : rr.warnings) std::cout << "WARNING: " << w << "\n";
                auto bytes = gen8::BuildGen8DictionaryFile(ents, 0xa5);
                std::ofstream of(outPath, std::ios::binary);
                of.write((const char*)bytes.data(), (std::streamsize)bytes.size());
                std::cout << "Full conversion 2013 (" << PlatformName(file.SourcePlatform) << ") -> Gen8 (PC), " << ents.size() << " drawables: version 0x" << std::hex
                    << file.Header.Version << " -> 0xa5" << std::dec << "\nDone -> " << outPath << "\n";
                return 0;
            }
            std::cout << "WARNING: 2013 -> Gen8 could not be completed (" << rr.error << "); the structural converter is used.\n";
        }
    }

    // Texture Dictionary (ytd/xtd): full content conversion (mips, tiling, swap).
    if (logicalName == "Texture Dictionary" && file.SourcePlatform != targetPlatform) {
        if (file.SourcePlatform == Platform::PC && targetPlatform != Platform::PC) {
            std::vector<gen8::Gen8Texture> tx; gen8::ReadReport rr;
            PreloadTexRoles(fs::path(inPath));
            if (gen8::ReadGen8TexDict(file.Physical, file.Virtual, tx, rr)) {
                Rsc7File o; gen8::WriteReport wr;
                for (auto& w : rr.warnings) std::cout << "WARNING: " << w << "\n";
                { std::vector<std::string> add; int na = gen8::SynthesizeMissingMaps(tx, &add); for (auto& a2 : add) std::cout << "INFO: texture generated (the .ytd does not have it and the model uses it): " << a2 << "\n"; (void)na; }
                if (gen8::BuildGen7TexDictFile(tx, targetPlatform, o, wr)) {
                    if (!SaveRsc7(outPath, o, targetPlatform, err)) { std::cerr << "Error writing RSC7: " << err << "\n"; return 3; }
                    std::cout << "Full conversion Gen8 -> 2013 (" << PlatformName(targetPlatform) << "), " << tx.size() << " textures.\nDone -> " << outPath << "\n";
                    return 0;
                }
                std::cout << "WARNING: Gen8 -> 2013 could not be completed (" << wr.error << ").\n";
            } else std::cout << "WARNING: " << rr.error << "\n";
        } else if ((file.SourcePlatform == Platform::Xenon || file.SourcePlatform == Platform::Cell) && targetPlatform == Platform::PC) {
            std::vector<gen8::Gen8Texture> tx; gen8::ReadReport rr;
            if (gen8::ReadGen7TexDict(file, tx, rr)) {
                for (auto& w : rr.warnings) std::cout << "WARNING: " << w << "\n";
                gen8::WriteReport wr;
                auto bytes = gen8::BuildGen8TexDictFile(tx, wr);
                std::ofstream of(outPath, std::ios::binary);
                of.write((const char*)bytes.data(), (std::streamsize)bytes.size());
                std::cout << "Full conversion 2013 (" << PlatformName(file.SourcePlatform) << ") -> Gen8 (PC), " << tx.size() << " textures.\nDone -> " << outPath << "\n";
                return 0;
            }
            std::cout << "WARNING: " << rr.error << "\n";
        }
    }

    // Fragment Type (yft/xft/cft): Xbox 360 (2013) -> PC.
    if (logicalName == "Fragment Type" && file.SourcePlatform != targetPlatform) {
        if (file.SourcePlatform == Platform::PC) {
            if (targetPlatform != Platform::PC) {
                Rsc7File o; std::vector<std::string> ws; std::string ferr;
                {   // sibling ytd (casco.yft -> casco.ytd / casco_hi.yft -> casco_hi.ytd | casco.ytd): references to nonexistent textures -> NULL
                    fs::path ip(inPath); std::string st = ip.stem().string(); std::vector<std::string> cand = { st };
                    if (st.size() > 3 && st.compare(st.size() - 3, 3, "_hi") == 0) { cand.push_back(st.substr(0, st.size() - 3) + "hi"); cand.push_back(st.substr(0, st.size() - 3)); }
                    bool found = false;
                    for (auto& c : cand) {
                        fs::path yp = ip.parent_path() / (c + ".ytd"); Rsc7File tf; std::string terr;
                        if (fs::exists(yp) && LoadRsc7(yp.string(), Platform::PC, tf, terr)) {
                            std::string blob((const char*)tf.Physical.data(), tf.Physical.size()); blob.append((const char*)tf.Virtual.data(), tf.Virtual.size());
                            for (auto& ch : blob) ch = (char)tolower((unsigned char)ch);
                            gen8::SetTextureResolver(true, blob); found = true; break;
                        }
                    }
                    if (!found) gen8::SetTextureResolver(false, "");
                }
                bool fragOk = gen8::ConvertFragGen8ToGen7(file, o, ws, ferr, targetPlatform);
                gen8::SetTextureResolver(false, "");
                if (fragOk) {
                    for (auto& w : ws) std::cout << "WARNING: " << w << "\n";
                    if (!SaveRsc7(outPath, o, targetPlatform, err)) { std::cerr << "Error writing RSC7: " << err << "\n"; return 3; }
                    std::cout << "Full conversion Gen8 (PC) -> 2013 (" << PlatformName(targetPlatform) << "), fragment.\nDone -> " << outPath << "\n";
                    return 0;
                }
                std::cout << "WARNING: " << ferr << "\n";
            }
        } else if (targetPlatform == Platform::PC) {
            std::vector<uint8_t> bytes; std::vector<std::string> ws; std::string ferr;
            if (gen8::ConvertFragGen7ToGen8(file, bytes, ws, ferr)) {
                for (auto& w : ws) std::cout << "WARNING: " << w << "\n";
                std::ofstream of(outPath, std::ios::binary);
                of.write((const char*)bytes.data(), (std::streamsize)bytes.size());
                std::cout << "Full conversion 2013 -> Gen8 (PC), fragment.\nDone -> " << outPath << "\n";
                return 0;
            }
            std::cout << "WARNING: " << ferr << "\n";
        }
    }

    // Vehicle Record (yvr/xvr) and Waypoint Record (ywr/xwr): full conversion.
    if ((logicalName == "Vehicle Record" || logicalName == "Waypoint Record") && file.SourcePlatform != targetPlatform &&
        ((file.SourcePlatform == Platform::PC && targetPlatform != Platform::PC) || (file.SourcePlatform != Platform::PC && targetPlatform == Platform::PC))) {
        bool veh = logicalName == "Vehicle Record"; std::string rerr;
        if (file.SourcePlatform == Platform::PC) {
            Rsc7File o;
            if (gen8::ConvertRecordGen8ToGen7(file, veh, o, rerr)) {
                if (!SaveRsc7(outPath, o, targetPlatform, err)) { std::cerr << "Error writing RSC7: " << err << "\n"; return 3; }
                std::cout << "Full conversion Gen8 -> 2013 (" << PlatformName(targetPlatform) << "), " << logicalName << ".\nDone -> " << outPath << "\n";
                return 0;
            }
        } else {
            std::vector<uint8_t> bytes;
            if (gen8::ConvertRecordGen7ToGen8(file, veh, bytes, rerr)) {
                std::ofstream of(outPath, std::ios::binary);
                of.write((const char*)bytes.data(), (std::streamsize)bytes.size());
                std::cout << "Full conversion 2013 -> Gen8 (PC), " << logicalName << ".\nDone -> " << outPath << "\n";
                return 0;
            }
        }
        std::cout << "WARNING: " << rerr << "\n";
    }

    // Script (ysc <-> xsc/csc): full conversion (header, code, natives by name).
    if (logicalName == "Script" && file.SourcePlatform != targetPlatform &&
        ((file.SourcePlatform == Platform::PC) != (targetPlatform == Platform::PC))) {
        std::string serr; std::vector<std::string> ws;
        if (file.SourcePlatform == Platform::PC) {
            Rsc7File o;
            if (gen8::ConvertScriptGen8ToGen7(file, o, ws, serr)) {
                for (auto& w : ws) std::cout << "WARNING: " << w << "\n";
                if (!SaveRsc7(outPath, o, targetPlatform, err)) { std::cerr << "Error writing RSC7: " << err << "\n"; return 3; }
                std::cout << "Full conversion Gen8 -> 2013 (" << PlatformName(targetPlatform) << "), script.\nDone -> " << outPath << "\n";
                return 0;
            }
        } else {
            std::vector<uint8_t> bytes;
            if (gen8::ConvertScriptGen7ToGen8(file, bytes, ws, serr)) {
                for (auto& w : ws) std::cout << "WARNING: " << w << "\n";
                std::ofstream of(outPath, std::ios::binary); of.write((const char*)bytes.data(), (std::streamsize)bytes.size());
                std::cout << "Full conversion 2013 -> Gen8 (PC), script.\nDone -> " << outPath << "\n";
                return 0;
            }
        }
        std::cerr << "ERROR: script no convertible: " << serr << "\n";
        return 4;
    }

    // Nav Mesh (ynv <-> xnv/cnv)
    if (logicalName == "Nav Mesh" && file.SourcePlatform != targetPlatform) {
        std::string ferr; bool done = false; std::vector<std::string> ws;
        if (file.SourcePlatform == Platform::PC) {
            Rsc7File o;
            if (gen8::ConvertNavGen8ToGen7(file, targetPlatform == Platform::Cell, o, ws, ferr)) {
                if (!SaveRsc7(outPath, o, targetPlatform, err)) { std::cerr << "Error writing RSC7: " << err << "\n"; return 3; }
                done = true;
            }
        } else if (targetPlatform == Platform::PC) {
            std::vector<uint8_t> bytes;
            if (gen8::ConvertNavGen7ToGen8(file, bytes, ws, ferr)) {
                std::ofstream of(outPath, std::ios::binary); of.write((const char*)bytes.data(), (std::streamsize)bytes.size()); done = true;
            }
        } else {
            std::vector<uint8_t> bytes; Rsc7File o;   // Xbox 360 <-> PS3: both Big Endian with the same layout
            ferr = "";
        }
        for (auto& w : ws) std::cout << "WARNING: " << w << "\n";
        if (done) { std::cout << "Full Nav Mesh conversion (polygons, edges, sectors, points, portals).\nDone -> " << outPath << "\n"; return 0; }
        if (!ferr.empty()) std::cout << "WARNING: Nav Mesh: " << ferr << "\n";
    }

    // Expression Dictionary (yed <-> xed/ced)
    if (logicalName == "Expression Dictionary" && file.SourcePlatform != targetPlatform) {
        std::string ferr; bool done = false;
        if (file.SourcePlatform == Platform::PC) {
            Rsc7File o;
            if (gen8::ConvertExprGen8ToGen7(file, targetPlatform == Platform::Cell, o, ferr)) {
                if (!SaveRsc7(outPath, o, targetPlatform, err)) { std::cerr << "Error writing RSC7: " << err << "\n"; return 3; }
                done = true;
            }
        } else if (targetPlatform == Platform::PC) {
            std::vector<uint8_t> bytes;
            if (gen8::ConvertExprGen7ToGen8(file, bytes, ferr)) {
                std::ofstream of(outPath, std::ios::binary); of.write((const char*)bytes.data(), (std::streamsize)bytes.size()); done = true;
            }
        }
        if (done) { std::cout << "Full Expression Dictionary conversion (instruction streams with endian swap).\nDone -> " << outPath << "\n"; return 0; }
        if (!ferr.empty()) std::cout << "WARNING: Expression Dictionary: " << ferr << "\n";
    }

    // Meta RSC (ymap/ytyp/ymt with structure tables and their Xbox 360 / PS3 equivalents): table-guided conversion.
    if (file.SourcePlatform != targetPlatform && gen8::LooksLikeMetaRsc(file.Physical)) {
        std::vector<std::string> ws; std::string ferr; Rsc7File o;
        bool ok = false, toPC = false;
        if (file.SourcePlatform == Platform::PC) ok = gen8::ConvertMetaGen8ToGen7(file, targetPlatform == Platform::Cell, o, ws, ferr);
        else if (targetPlatform == Platform::PC) {
            std::vector<uint8_t> bytes;
            ok = gen8::ConvertMetaGen7ToGen8(file, bytes, ws, ferr); toPC = true;
            if (ok) {
                for (auto& w : ws) std::cout << "WARNING: " << w << "\n";
                std::ofstream of(outPath, std::ios::binary);
                of.write((const char*)bytes.data(), (std::streamsize)bytes.size());
                std::cout << "Full conversion 2013 -> Gen8 (PC), table-guided Meta.\nDone -> " << outPath << "\n";
                return 0;
            }
        } else ok = gen8::ConvertMetaGen7ToGen7(file, targetPlatform == Platform::Cell, o, ws, ferr);
        if (ok && !toPC) {
            for (auto& w : ws) std::cout << "WARNING: " << w << "\n";
            if (!SaveRsc7(outPath, o, targetPlatform, err)) { std::cerr << "Error writing RSC7: " << err << "\n"; return 3; }
            std::cout << "Full table-guided Meta conversion.\nDone -> " << outPath << "\n";
            return 0;
        }
        std::cout << "WARNING: Meta: " << ferr << "\n";
    }

    // Cloth Dictionary (yld/xld/cld): Xbox 360 (2013) <-> PC.
    if (logicalName == "Cloth Dictionary" && file.SourcePlatform != targetPlatform) {
        if (file.SourcePlatform == Platform::PC && targetPlatform == Platform::Xenon) {
            Rsc7File o; std::vector<std::string> ws; std::string cerr2;
            if (gen8::ConvertClothGen8ToGen7(file, o, ws, cerr2)) {
                for (auto& w : ws) std::cout << "WARNING: " << w << "\n";
                std::string serr;
                if (!SaveRsc7(outPath, o, Platform::Xenon, serr)) { std::cerr << "Error: " << serr << "\n"; return 5; }
                std::cout << "Full conversion Gen8 -> 2013 (" << PlatformName(targetPlatform) << "), cloth dictionary.\nDone -> " << outPath << "\n";
                return 0;
            }
            std::cout << "WARNING: " << cerr2 << "\n";
        } else if (targetPlatform == Platform::PC) {
            std::vector<uint8_t> bytes; std::vector<std::string> ws; std::string cerr2;
            if (gen8::ConvertClothGen7ToGen8(file, bytes, ws, cerr2)) {
                for (auto& w : ws) std::cout << "WARNING: " << w << "\n";
                std::ofstream of(outPath, std::ios::binary);
                of.write((const char*)bytes.data(), (std::streamsize)bytes.size());
                std::cout << "Full conversion 2013 -> Gen8 (PC), cloth dictionary.\nDone -> " << outPath << "\n";
                return 0;
            }
            std::cout << "WARNING: " << cerr2 << "\n";
        }
    }

    // Clip Dictionary (ycd/xcd): full content conversion.
    if (logicalName == "Clip Dictionary" && file.SourcePlatform != targetPlatform &&
        ((file.SourcePlatform == Platform::PC && targetPlatform != Platform::PC) || (file.SourcePlatform != Platform::PC && targetPlatform == Platform::PC))) {
        gen8::ClipDict cd; gen8::ReadReport rr; bool ok;
        if (file.SourcePlatform == Platform::PC) ok = gen8::ReadGen8Clips(file.Physical, cd, rr);
        else ok = gen8::ReadGen7Clips(file, cd, rr);
        for (auto& w : rr.warnings) std::cout << "WARNING: " << w << "\n";
        if (!ok) std::cout << "WARNING: " << rr.error << "\n";
        else if (file.SourcePlatform == Platform::PC) {
            Rsc7File o; gen8::WriteReport wr;
            if (gen8::BuildGen7ClipsFile(cd, targetPlatform, o, wr)) {
                if (!SaveRsc7(outPath, o, targetPlatform, err)) { std::cerr << "Error writing RSC7: " << err << "\n"; return 3; }
                std::cout << "Full conversion Gen8 -> 2013 (" << PlatformName(targetPlatform) << "), " << cd.clips.size() << " clips, " << cd.anims.size() << " animations.\nDone -> " << outPath << "\n";
                return 0;
            }
            std::cout << "WARNING: Gen8 -> 2013 could not be completed (" << wr.error << ").\n";
        } else {
            gen8::WriteReport wr;
            auto bytes = gen8::BuildGen8ClipsFile(cd, wr);
            std::ofstream of(outPath, std::ios::binary);
            of.write((const char*)bytes.data(), (std::streamsize)bytes.size());
            std::cout << "Full conversion 2013 -> Gen8 (PC), " << cd.clips.size() << " clips, " << cd.anims.size() << " animations.\nDone -> " << outPath << "\n";
            return 0;
        }
    }

    // Bounds (ybn/xbn/cbn) and Bounds Dictionary (ybd/xbd/cbd): full content conversion.
    if ((logicalName == "Bounds" || logicalName == "Bounds Dictionary") && file.SourcePlatform != targetPlatform &&
        ((file.SourcePlatform == Platform::PC && targetPlatform != Platform::PC) || (file.SourcePlatform != Platform::PC && targetPlatform == Platform::PC))) {
        bool dict = logicalName == "Bounds Dictionary";
        gen8::BndFile bf; gen8::ReadReport rr; bool ok;
        if (file.SourcePlatform == Platform::PC) ok = gen8::ReadGen8Bounds(file.Physical, file.Virtual, dict, bf, rr);
        else ok = gen8::ReadGen7Bounds(file, dict, bf, rr);
        for (auto& w : rr.warnings) std::cout << "WARNING: " << w << "\n";
        if (!ok) std::cout << "WARNING: " << rr.error << "\n";
        else if (file.SourcePlatform == Platform::PC) {
            Rsc7File o; gen8::WriteReport wr;
            if (gen8::BuildGen7BoundsFile(bf, targetPlatform, o, wr)) {
                if (!SaveRsc7(outPath, o, targetPlatform, err)) { std::cerr << "Error writing RSC7: " << err << "\n"; return 3; }
                std::cout << "Full conversion Gen8 -> 2013 (" << PlatformName(targetPlatform) << "), " << bf.items.size() << " bound(s).\nDone -> " << outPath << "\n";
                return 0;
            }
            std::cout << "WARNING: Gen8 -> 2013 could not be completed (" << wr.error << ").\n";
        } else {
            gen8::WriteReport wr;
            auto bytes = gen8::BuildGen8BoundsFile(bf, wr);
            std::ofstream of(outPath, std::ios::binary);
            of.write((const char*)bytes.data(), (std::streamsize)bytes.size());
            std::cout << "Full conversion 2013 -> Gen8 (PC), " << bf.items.size() << " bound(s).\nDone -> " << outPath << "\n";
            return 0;
        }
    }

    // REAL STRUCTURAL converter (not just container) for the common header
    // of Bounds (ybn/xbn/cbn) -- see converters/Bound.h/.cpp. Validated
    // against real data (byte-identical round-trip BE->LE->BE).
    // For Sphere/Capsule/Box this leaves the resource 100% converted; for
    // Geometry/GeometryBVH/Composite the geometry/BVH/children are missing (see
    // TODO in converters/Bound.cpp).
    if (isBoundsFormat && file.SourcePlatform != targetPlatform && !file.Physical.empty()) {
        bool sourceBE = IsBigEndian(file.SourcePlatform);
        bool targetBE = IsBigEndian(targetPlatform);
        ConvertBoundHeaderInPlace(file.Physical, 0, sourceBE, targetBE);
        std::cout << "Structural converter applied: common Bound header (96 bytes)\n"
            << "converted from " << PlatformName(file.SourcePlatform) << " to "
            << PlatformName(targetPlatform) << ".\n";
        BoundHeader h = ReadBoundHeader(
            PgBase(file.Physical, file.Virtual, targetPlatform), file.Physical.data());
        if ((int)h.Type <= 15) {
            std::cout << "  Type=" << (int)h.Type
                << " (0=Sphere,1=Capsule,3=Box,4=Geometry,8=GeometryBVH,10=Composite,...)\n";
            if (h.Type != BoundsType::Sphere && h.Type != BoundsType::Capsule && h.Type != BoundsType::Box) {
                std::cout << "  WARNING: this type carries additional geometry/BVH/children after the\n"
                    << "  header that are STILL NOT converted (see TODO in converters/Bound.cpp).\n";
            }
        }
        std::cout << "\n";
    }

    // REAL STRUCTURAL converter for the root Drawable header
    // (ydr/xdr/cdr) -- see converters/Drawable.h/.cpp. Validated against
    // the real w_ar_carbinerifle.xdr (5 valid pointers + correct bounding
    // box after the swap, byte-identical round-trip BE->LE->BE).
    if (isDrawableFormat && file.SourcePlatform != targetPlatform && !file.Physical.empty()) {
        bool sourceBE = IsBigEndian(file.SourcePlatform);
        bool targetBE = IsBigEndian(targetPlatform);
        ResetGeometryConversionState();
        ConvertDrawableAt(file, 0, sourceBE, targetBE, targetPlatform, "(root)");
    }
    if (isDictionaryFormat && file.SourcePlatform != targetPlatform && !file.Physical.empty()) {
        bool sourceBE = IsBigEndian(file.SourcePlatform);
        bool targetBE = IsBigEndian(targetPlatform);
        ResetGeometryConversionState();
        DictionaryInfo di = ConvertDictionaryHeaderInPlace(file.Physical, sourceBE, targetBE);
        if (!di.ok) {
            std::cout << "WARNING: invalid Drawable Dictionary header; only the container is written.\n\n";
        } else {
            std::cout << "Structural converter applied: Drawable Dictionary (" << di.drawableCount
                << " drawables, " << di.hashCount << " hashes)\n\n";
            for (size_t i = 0; i < di.drawablePtrs.size(); i++) {
                uint32_t ptr = di.drawablePtrs[i];
                if ((ptr & 0xF0000000u) != PG_SYSTEM_BASE || (ptr & 0x0FFFFFFFu) + DrawableHeader::SIZE > file.Physical.size()) {
                    std::cout << "WARNING: drawable pointer #" << i << " invalid; skipped.\n";
                    continue;
                }
                ConvertDrawableAt(file, ptr & 0x0FFFFFFFu, sourceBE, targetBE, targetPlatform, "#" + std::to_string(i));
            }
        }
    }

    const bool cellInvolved = (file.SourcePlatform == Platform::Cell) != (targetPlatform == Platform::Cell) && (file.SourcePlatform == Platform::PC || targetPlatform == Platform::PC);
    if (((file.SourcePlatform == Platform::PC) != (targetPlatform == Platform::PC)) && !isBoundsFormat && (cellInvolved || (!isDrawableFormat && !isDictionaryFormat))) {
        // No content converter managed to produce an output: writing only the container would generate a
        // corrupt resource (e.g. OpenIV closes with an access violation). It is rejected.
        if (ext == ".xpt" || ext == ".ypt" || ext == ".cpt")
            std::cerr << "NOTE: Gen7 and Gen8 particles (ptx) are different versions of the format (ParticleRule 144 vs 576 bytes, different behaviours); PC <-> Xbox/PS3 particle conversion is not implemented (only .xpt <-> .cpt).\n";
        if (cellInvolved && (isDrawableFormat || isDictionaryFormat))
            std::cerr << (targetPlatform == Platform::Cell
                ? "NOTE: could not generate the PS3 geometry for this file (see previous WARNING); it is rejected instead of writing a corrupt file.\n"
                : "NOTE: this PS3 file could not be read as a drawable/SPU dictionary (see previous WARNING); it is rejected instead of writing a corrupt file.\n");
        std::cerr << "ERROR: there is no content converter for \"" << logicalName << "\" in this direction ("
            << PlatformName(file.SourcePlatform) << " -> " << PlatformName(targetPlatform) << "); no file is written.\n";
        return 4;
    }

    {
        bool known = false;
        uint32_t nv = RemapVersion(ext, file.Header.Version, file.SourcePlatform, targetPlatform, &known);
        if (nv != file.Header.Version) {
            std::cout << "Version RSC7: 0x" << std::hex << file.Header.Version << " -> 0x" << nv << std::dec
                << " (" << PlatformName(file.SourcePlatform) << " -> " << PlatformName(targetPlatform) << ")\n";
            SetHeaderVersion(file, nv);
        } else if (file.SourcePlatform != targetPlatform &&
                   (file.SourcePlatform == Platform::PC || targetPlatform == Platform::PC) && !known) {
            std::cout << "WARNING: family/version without a known mapping; version 0x" << std::hex
                << file.Header.Version << std::dec << ".\n";
        }
    }

    if (!SaveRsc7(outPath, file, targetPlatform, err)) {
        std::cerr << "Error writing RSC7: " << err << "\n";
        return 3;
    }

    std::cout << "Done -> " << outPath << "\n";
    return 0;
}
