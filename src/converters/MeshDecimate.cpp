// MeshDecimate.cpp - GTAConverter: simplification by edge collapse with quadric error metric (QEM).
//
// - Work is done on WELDED positions (vertices with the same position = a single node), but each triangle
//   corner keeps its original vertex (normal, UV, color, tangent...), so that UV seams and
//   hard edges do not break.
// - Open-border, non-manifold (>2 triangles per edge) and seam (distinct UV / normal) nodes are
//   LOCKED: they do not move. An edge only collapses towards one end.
// - Any collapse that flips a triangle or violates the link condition (topology) is rejected.
#include "MeshDecimate.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <queue>
#include <unordered_map>

namespace gtac::gen8 {

int g_maxTrisHigh = 30000;

namespace {

struct Q { double a[10] = {}; };   // xx xy xz xw yy yz yw zz zw ww
static void QAdd(Q& q, const Q& o) { for (int i = 0; i < 10; i++) q.a[i] += o.a[i]; }
static Q PlaneQ(double nx, double ny, double nz, double d, double w) {
    Q q;
    q.a[0] = w * nx * nx; q.a[1] = w * nx * ny; q.a[2] = w * nx * nz; q.a[3] = w * nx * d;
    q.a[4] = w * ny * ny; q.a[5] = w * ny * nz; q.a[6] = w * ny * d;
    q.a[7] = w * nz * nz; q.a[8] = w * nz * d; q.a[9] = w * d * d;
    return q;
}
static double QEval(const Q& q, const double* p) {
    const double x = p[0], y = p[1], z = p[2];
    return q.a[0] * x * x + 2 * q.a[1] * x * y + 2 * q.a[2] * x * z + 2 * q.a[3] * x
         + q.a[4] * y * y + 2 * q.a[5] * y * z + 2 * q.a[6] * y
         + q.a[7] * z * z + 2 * q.a[8] * z + q.a[9];
}

struct Tri { int p[3]; int c[3]; bool dead = false; };

static inline void Sub(const double* a, const double* b, double* o) { o[0] = a[0] - b[0]; o[1] = a[1] - b[1]; o[2] = a[2] - b[2]; }
static inline void Cross(const double* a, const double* b, double* o) {
    o[0] = a[1] * b[2] - a[2] * b[1]; o[1] = a[2] * b[0] - a[0] * b[2]; o[2] = a[0] * b[1] - a[1] * b[0];
}
static inline double Dot(const double* a, const double* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

struct Edge { double cost; int a, b; unsigned va, vb; bool operator<(const Edge& o) const { return cost > o.cost; } };

struct Mesh {
    std::vector<double> pos;                 // 3 * nodes
    std::vector<Tri> tris;
    std::vector<std::vector<int>> vt;        // triangles per node (may contain dead ones)
    std::vector<Q> q;
    std::vector<char> locked;
    std::vector<unsigned> ver;
    size_t live = 0;

    const double* P(int i) const { return &pos[(size_t)i * 3]; }

    void Neighbors(int v, std::vector<int>& out) {
        out.clear();
        for (int t : vt[v]) { const Tri& T = tris[t]; if (T.dead) continue; for (int k = 0; k < 3; k++) if (T.p[k] != v) out.push_back(T.p[k]); }
        std::sort(out.begin(), out.end()); out.erase(std::unique(out.begin(), out.end()), out.end());
    }
    void Compact(int v) {
        auto& l = vt[v]; size_t w = 0;
        for (size_t i = 0; i < l.size(); i++) if (!tris[l[i]].dead) l[w++] = l[i];
        l.resize(w);
    }

    // ---- can m -> k be collapsed? (k stays, m disappears) ----
    bool CanCollapse(int m, int k, std::vector<int>& nm, std::vector<int>& nk) {
        Compact(m); Compact(k);
        int shared = 0;
        for (int t : vt[m]) { const Tri& T = tris[t]; if (T.p[0] == k || T.p[1] == k || T.p[2] == k) shared++; }
        if (shared == 0 || shared > 2) return false;
        Neighbors(m, nm); Neighbors(k, nk);
        int common = 0;
        { size_t i = 0, j = 0; while (i < nm.size() && j < nk.size()) { if (nm[i] == nk[j]) { common++; i++; j++; } else if (nm[i] < nk[j]) i++; else j++; } }
        if (common != shared) return false;                    // link condition
        const double* pk = P(k);
        for (int t : vt[m]) {
            const Tri& T = tris[t];
            if (T.p[0] == k || T.p[1] == k || T.p[2] == k) continue;   // disappears
            double a[3], b[3], n0[3], n1[3];
            const double* v0 = P(T.p[0]); const double* v1 = P(T.p[1]); const double* v2 = P(T.p[2]);
            Sub(v1, v0, a); Sub(v2, v0, b); Cross(a, b, n0);
            const double* w[3] = { v0, v1, v2 };
            for (int c = 0; c < 3; c++) if (T.p[c] == m) w[c] = pk;
            Sub(w[1], w[0], a); Sub(w[2], w[0], b); Cross(a, b, n1);
            double l0 = std::sqrt(Dot(n0, n0)), l1 = std::sqrt(Dot(n1, n1));
            if (l1 < 1e-14) return false;                       // degenerate triangle
            if (l0 > 1e-14 && Dot(n0, n1) / (l0 * l1) < 0.2) return false;   // flip or strong fold
        }
        return true;
    }

    void Push(std::priority_queue<Edge>& pq, int a, int b) {
        if (locked[a] && locked[b]) return;
        Q s = q[a]; QAdd(s, q[b]);
        double ea = locked[a] ? 1e300 : 0, eb = locked[b] ? 1e300 : 0;
        // collapse b -> a (a stays): error at the position of a; if a is free and b locked, it is not valid
        double ca = QEval(s, P(a)), cb = QEval(s, P(b));
        double dx = P(a)[0] - P(b)[0], dy = P(a)[1] - P(b)[1], dz = P(a)[2] - P(b)[2];
        double len2 = dx * dx + dy * dy + dz * dz;
        // 'a stays' requires b NOT to be locked; 'b stays' requires a NOT to be locked
        double costKeepA = locked[b] ? 1e300 : ca + 1e-6 * len2 + ea * 0;
        double costKeepB = locked[a] ? 1e300 : cb + 1e-6 * len2 + eb * 0;
        if (costKeepA <= costKeepB) { if (costKeepA < 1e299) pq.push({ costKeepA, a, b, ver[a], ver[b] }); }   // (a stays, b is removed)
        else { if (costKeepB < 1e299) pq.push({ costKeepB, b, a, ver[b], ver[a] }); }
    }
};

} // namespace

bool DecimateGeometry(Gen8Geometry& g, size_t targetTris, int relax) {
    const size_t nv = g.vertices.size(), ni = g.indices.size();
    if (ni < 3 || ni % 3 || nv < 4) return false;
    const size_t nt0 = ni / 3;
    if (nt0 <= targetTris || targetTris < 4) return false;
    for (uint16_t i : g.indices) if (i >= nv) return false;

    // ---- 1. position welding ----
    struct KeyHash { size_t operator()(const std::array<long long, 3>& k) const { return (size_t)(k[0] * 73856093LL ^ k[1] * 19349663LL ^ k[2] * 83492791LL); } };
    std::unordered_map<std::array<long long, 3>, int, KeyHash> pmap;
    pmap.reserve(nv * 2);
    std::vector<int> pidOf(nv);
    Mesh M;
    for (size_t i = 0; i < nv; i++) {
        const Gen8Vertex& v = g.vertices[i];
        std::array<long long, 3> k = { llround((double)v.px * 1e5), llround((double)v.py * 1e5), llround((double)v.pz * 1e5) };
        auto it = pmap.find(k);
        if (it == pmap.end()) { int id = (int)(M.pos.size() / 3); pmap[k] = id; M.pos.push_back(v.px); M.pos.push_back(v.py); M.pos.push_back(v.pz); pidOf[i] = id; }
        else pidOf[i] = it->second;
    }
    const size_t np = M.pos.size() / 3;
    M.vt.assign(np, {}); M.q.assign(np, Q{}); M.locked.assign(np, 0); M.ver.assign(np, 0);
    M.tris.reserve(nt0);
    for (size_t t = 0; t < nt0; t++) {
        Tri T; for (int k = 0; k < 3; k++) { T.c[k] = g.indices[t * 3 + k]; T.p[k] = pidOf[T.c[k]]; }
        if (T.p[0] == T.p[1] || T.p[1] == T.p[2] || T.p[0] == T.p[2]) continue;       // already degenerate: discarded
        int id = (int)M.tris.size(); M.tris.push_back(T);
        for (int k = 0; k < 3; k++) M.vt[T.p[k]].push_back(id);
    }
    M.live = M.tris.size();
    if (M.live <= targetTris) return false;

    // ---- 2. quadrics, borders, seams ----
    std::map<std::pair<int, int>, int> edgeCount;
    for (const Tri& T : M.tris) {
        const double* a = M.P(T.p[0]); const double* b = M.P(T.p[1]); const double* c = M.P(T.p[2]);
        double e1[3], e2[3], n[3]; Sub(b, a, e1); Sub(c, a, e2); Cross(e1, e2, n);
        double len = std::sqrt(Dot(n, n)); if (len < 1e-18) continue;
        double area = len * 0.5; n[0] /= len; n[1] /= len; n[2] /= len;
        double d = -Dot(n, a);
        Q pq = PlaneQ(n[0], n[1], n[2], d, area);
        for (int k = 0; k < 3; k++) QAdd(M.q[T.p[k]], pq);
        for (int k = 0; k < 3; k++) { int u = T.p[k], v = T.p[(k + 1) % 3]; edgeCount[{ std::min(u, v), std::max(u, v) }]++; }
    }
    for (auto& kv : edgeCount) if (kv.second != 2) { M.locked[kv.first.first] = 1; M.locked[kv.first.second] = 1; }
    // seams: a node with original vertices of distinct UV0 / normal is locked
    {
        std::vector<int> first(np, -1);
        for (const Tri& T : M.tris) for (int k = 0; k < 3; k++) {
            int p = T.p[k], c = T.c[k];
            if (first[p] < 0) { first[p] = c; continue; }
            if (first[p] == c) continue;
            const Gen8Vertex& a = g.vertices[first[p]]; const Gen8Vertex& b = g.vertices[c];
            bool uvDiff = std::fabs(a.uv[0][0] - b.uv[0][0]) > 1e-4f || std::fabs(a.uv[0][1] - b.uv[0][1]) > 1e-4f;
            if (g.numUV > 1) uvDiff = uvDiff || std::fabs(a.uv[1][0] - b.uv[1][0]) > 1e-4f || std::fabs(a.uv[1][1] - b.uv[1][1]) > 1e-4f;
            double nd = (double)a.nx * b.nx + (double)a.ny * b.ny + (double)a.nz * b.nz;
            bool blDiff = relax < 2 && g.hasBlend && (a.weightsRaw != b.weightsRaw || a.indicesRaw != b.indicesRaw);   // skin seam: it does not move
            if (relax >= 1) uvDiff = false;
            if (uvDiff || blDiff || (relax < 1 && nd < 0.97)) M.locked[p] = 1;
        }
    }

    // ---- 3. priority queue ----
    std::priority_queue<Edge> pq;
    for (auto& kv : edgeCount) M.Push(pq, kv.first.first, kv.first.second);

    std::vector<int> nm, nk, tmp;
    while (M.live > targetTris && !pq.empty()) {
        Edge e = pq.top(); pq.pop();
        int keep = e.a, rem = e.b;
        if (M.ver[keep] != e.va || M.ver[rem] != e.vb) continue;           // obsoleta
        if (M.locked[rem]) continue;
        if (!M.CanCollapse(rem, keep, nm, nk)) continue;
        // collapse: rem -> keep
        M.Compact(rem); M.Compact(keep);
        std::vector<int> rt = M.vt[rem];
        for (int t : rt) {
            Tri& T = M.tris[t];
            bool hasKeep = (T.p[0] == keep || T.p[1] == keep || T.p[2] == keep);
            if (hasKeep) { T.dead = true; M.live--; continue; }
            for (int k = 0; k < 3; k++) if (T.p[k] == rem) T.p[k] = keep;
            M.vt[keep].push_back(t);
        }
        M.vt[rem].clear();
        QAdd(M.q[keep], M.q[rem]);
        M.ver[keep]++; M.ver[rem]++;
        M.Neighbors(keep, tmp);
        for (int nb : tmp) { M.ver[nb]++; }
        for (int nb : tmp) M.Push(pq, keep, nb);
        for (int nb : tmp) { std::vector<int> nn; M.Neighbors(nb, nn); for (int x : nn) if (x != keep) M.Push(pq, nb, x); }
    }
    if (M.live >= nt0) return false;

    // ---- 4. rebuild the geometry (each corner keeps its original vertex; the position is that of the node) ----
    std::map<std::pair<int, int>, uint16_t> remap;
    std::vector<Gen8Vertex> nvv; std::vector<uint16_t> nidx;
    nvv.reserve(nv); nidx.reserve(M.live * 3);
    for (const Tri& T : M.tris) {
        if (T.dead) continue;
        uint16_t id3[3];
        for (int k = 0; k < 3; k++) {
            auto key = std::make_pair(T.c[k], T.p[k]);
            auto it = remap.find(key);
            if (it == remap.end()) {
                if (nvv.size() >= 65535) return false;
                Gen8Vertex v = g.vertices[T.c[k]];
                const double* pp = M.P(T.p[k]); v.px = (float)pp[0]; v.py = (float)pp[1]; v.pz = (float)pp[2];
                it = remap.emplace(key, (uint16_t)nvv.size()).first; nvv.push_back(v);
            }
            id3[k] = it->second;
        }
        if (id3[0] == id3[1] || id3[1] == id3[2] || id3[0] == id3[2]) continue;
        nidx.push_back(id3[0]); nidx.push_back(id3[1]); nidx.push_back(id3[2]);
    }
    if (nidx.size() < 3) return false;
    g.vertices.swap(nvv); g.indices.swap(nidx);
    return true;
}

size_t ReduceDrawableForConsole(Gen8Drawable& d, std::vector<std::string>& warnings) {
    if (g_maxTrisHigh <= 0) return 0;
    std::vector<Gen8Model>* lods[4] = { &d.modelsHigh, &d.modelsMed, &d.modelsLow, &d.modelsVLow };
    const size_t caps[4] = { (size_t)g_maxTrisHigh, (size_t)g_maxTrisHigh / 2, (size_t)g_maxTrisHigh / 4, (size_t)g_maxTrisHigh / 8 };
    size_t removed = 0;
    for (int l = 0; l < 4; l++) {
        size_t total = 0;
        for (auto& m : *lods[l]) for (auto& g : m.geometries) total += g.indices.size() / 3;
        if (total <= caps[l]) continue;
        double ratio = std::max(0.03, std::min(1.0, (double)caps[l] / (double)total));
        size_t before = total, after = 0;
        for (auto& m : *lods[l]) for (auto& g : m.geometries) {
            size_t t = g.indices.size() / 3;
            if (t > 64) {
                size_t target = std::max<size_t>(32, (size_t)(t * ratio));
                for (int relax = 0; relax < 3 && g.indices.size() / 3 > target + target / 10; relax++) DecimateGeometry(g, target, relax);   // if the seams prevent reaching it, they are relaxed in steps
            }
            after += g.indices.size() / 3;
        }
        removed += before - after;
        char b[200];
        snprintf(b, sizeof b, "LOD%d: %zu -> %zu triangles (console limit %zu; --max-tris N to change it, 0 = no limit).", l, before, after, caps[l]);
        warnings.push_back(b);
        if (after > caps[l] + caps[l] / 4)
            warnings.push_back("LOD" + std::to_string(l) + ": could not reach the limit even relaxing seams (locked open borders); the model is still heavy for Xbox 360.");
    }
    return removed;
}

} // namespace gtac::gen8
