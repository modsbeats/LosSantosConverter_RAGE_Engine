// FormatTable.h - GTAConverter
//
// Table of RAGE extensions per platform: PC (y___) / Xenon (x___) / Cell (c___).
// Each row is the SAME resource structure, only the letter changes depending on
// the target platform (this is a Rockstar convention, cdr2ydr and fivefury already use it
// as-is).
#pragma once
#include <string>
#include <unordered_map>
#include <array>
#include "Endian.h"

namespace gtac {

struct FormatRow {
    const char* name;   // logical name (drawable, drawable dict, bound, etc.)
    const char* pc;      // extension PC     (y...)
    const char* xenon;   // extension Xbox360 (x...)
    const char* cell;    // extension PS3     (c...)
};

// List requested by the user, complete:
inline constexpr FormatRow kFormatTable[] = {
    { "Drawable Dictionary",        "ydd",  "xdd",  "cdd"  },
    { "Drawable",                   "ydr",  "xdr",  "cdr"  },
    { "Bounds",                     "ybn",  "xbn",  "cbn"  },
    { "Bounds Dictionary",          "ybd",  "xbd",  "cbd"  },
    { "Cloth Dictionary",           "yld",  "xld",  "cld"  },
    { "Fragment",                   "yfd",  "xfd",  "cfd"  },
    { "Expression Dictionary",      "yed",  "xed",  "ced"  },
    { "Fragment Type",              "yft",  "xft",  "cft"  },
    { "Meta",                       "ymt",  "xmt",  "cmt"  },
    { "Archetype Types",            "ytyp", "xtyp", "ctyp" },
    { "Map Data",                   "ymap", "xmap", "cmap" },
    { "Path Nodes",                 "ynd",  "xnd",  "cnd"  },
    { "Waypoint Record",            "ywr",  "xwr",  "cwr"  },
    { "Nav Mesh",                   "ynv",  "xnv",  "cnv"  },
    { "Vehicle Record",             "yvr",  "xvr",  "cvr"  },
    { "Manifest",                   "ymf",  "xmf",  "cmf"  },
    { "Clip Dictionary",            "ycd",  "xcd",  "ccd"  },
    { "Script",                     "ysc",  "xsc",  "csc"  },
    { "Population/Ped DB",          "ypdb", "xpdb", "cpdb" },
    { "Texture Dictionary",         "ytd",  "xtd",  "ctd"  },
    { "Particle Effects",           "ypt",  "xpt",  "cpt"  },
};

inline Platform PlatformFromExtension(const std::string& ext, std::string* logicalNameOut = nullptr) {
    std::string e = ext;
    for (auto& c : e) c = (char)tolower((unsigned char)c);
    if (!e.empty() && e[0] == '.') e = e.substr(1);

    for (auto& row : kFormatTable) {
        if (e == row.pc)    { if (logicalNameOut) *logicalNameOut = row.name; return Platform::PC; }
        if (e == row.xenon) { if (logicalNameOut) *logicalNameOut = row.name; return Platform::Xenon; }
        if (e == row.cell)  { if (logicalNameOut) *logicalNameOut = row.name; return Platform::Cell; }
    }
    return Platform::PC; // default / unknown
}

// Given a source extension, returns the equivalent extension on the
// requested platform (e.g.: "ydr" + Xenon -> "xdr").
inline std::string TranslateExtension(const std::string& ext, Platform target) {
    std::string e = ext;
    for (auto& c : e) c = (char)tolower((unsigned char)c);
    if (!e.empty() && e[0] == '.') e = e.substr(1);

    for (auto& row : kFormatTable) {
        if (e == row.pc || e == row.xenon || e == row.cell) {
            switch (target) {
                case Platform::PC:    return row.pc;
                case Platform::Xenon: return row.xenon;
                case Platform::Cell:  return row.cell;
            }
        }
    }
    return ext; // unknown: left unchanged
}

} // namespace gtac
