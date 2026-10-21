#include "ow/world/scene_collision.hpp"

#include "ow/core/strings.hpp"
#include "ow/vfs/filesystem.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <utility>

namespace ow::world {

Placement placementToWorld(const std::array<float, 3>& p, const std::array<float, 3>& rotDeg) {
    // Placement space: (x, y = up, z), origin at the map corner, axes flipped relative to the
    // world. Rotation: R = Rz(rot.y + 180°) * Ry(rot.x) * Rx(rot.z) (the 180° accounts for the
    // x/y flip). Reference: AzerothCore's vmap extractor (read, not copied); docs/formats/wmo.md.
    Placement out;
    out.position = {32.0 * formats::kTileSize - p[2], 32.0 * formats::kTileSize - p[0], p[1]};
    glm::mat4 r(1.0f);
    r = glm::rotate(r, glm::radians(rotDeg[1] + 180.0f), glm::vec3(0, 0, 1));
    r = glm::rotate(r, glm::radians(rotDeg[0]), glm::vec3(0, 1, 0));
    r = glm::rotate(r, glm::radians(rotDeg[2]), glm::vec3(1, 0, 0));
    out.rotation = glm::mat3(r);
    return out;
}

// --- WMO ---------------------------------------------------------------------------------------

WmoCollision::WmoCollision(const formats::WmoRoot& root)
    : groupSlot(root.groupCount, -1), portalRefs(root.portalRefs) {}

void WmoCollision::addGroup(std::uint32_t index, formats::WmoGroup& group) {
    if (index >= groupSlot.size()) return;
    for (const auto& p : group.positions) {
        boundsMin = glm::min(boundsMin, glm::vec3(p[0], p[1], p[2]));
        boundsMax = glm::max(boundsMax, glm::vec3(p[0], p[1], p[2]));
    }
    formats::WmoGroup c;
    c.flags = group.flags;
    c.bounds = group.bounds;
    c.portalStart = group.portalStart;
    c.portalCount = group.portalCount;
    c.positions = std::move(group.positions);
    c.indices = std::move(group.indices);
    c.bspNodes = std::move(group.bspNodes);
    c.bspFaces = std::move(group.bspFaces);
    c.faceFlags = std::move(group.faceFlags);
    groupSlot[index] = static_cast<int>(groups.size());
    groups.push_back(std::move(c));
}

std::expected<WmoCollision, std::string> loadWmoCollision(const vfs::FileSystem& fs, std::string_view path) {
    const auto rootBytes = fs.read(path);
    if (!rootBytes) return std::unexpected(std::format("{} not found", path));
    const auto root = formats::parseWmoRoot(*rootBytes);
    if (!root) return std::unexpected(std::format("{}: {}", path, root.error()));
    WmoCollision out(*root);
    for (std::uint32_t g = 0; g < root->groupCount; ++g) {
        const auto groupPath = formats::wmoGroupPath(path, g);
        const auto bytes = fs.read(groupPath);
        if (!bytes) return std::unexpected(std::format("{} not found", groupPath));
        auto group = formats::parseWmoGroup(*bytes);
        if (!group) return std::unexpected(std::format("{}: {}", groupPath, group.error()));
        out.addGroup(g, *group);
    }
    return out;
}

namespace {

// The placed model's bounding sphere, for culling.
std::pair<glm::dvec3, double> sphereOf(const glm::vec3& lo, const glm::vec3& hi, const glm::dvec3& position,
                                       const glm::mat3& rotationScale) {
    return {position + glm::dvec3(rotationScale * ((lo + hi) * 0.5f)),
            glm::length(hi - lo) * 0.5 * glm::length(rotationScale[0])};
}

bool contains(const std::array<float, 6>& b, const glm::vec3& q) {
    return q.x >= b[0] && q.y >= b[1] && q.z >= b[2] && q.x <= b[3] && q.y <= b[4] && q.z <= b[5];
}

} // namespace

std::optional<WmoSpot> locate(const WmoCollision& wmo, const Placement& at, const glm::dvec3& point) {
    const auto [centre, radius] = sphereOf(wmo.boundsMin, wmo.boundsMax, at.position, at.rotation);
    if (glm::length(point - centre) > radius) return std::nullopt;
    const glm::vec3 q = glm::transpose(at.rotation) * glm::vec3(point - at.position);
    const formats::WmoGroup* best = nullptr;
    float bestDrop = std::numeric_limits<float>::max();
    for (const auto& g : wmo.groups) {
        if (!contains(g.bounds, q)) continue;
        const auto floor = g.floorBelow({q.x, q.y, q.z});
        if (!floor || q.z - *floor >= bestDrop) continue;
        bestDrop = q.z - *floor;
        best = &g;
    }
    if (!best) return std::nullopt;
    WmoSpot out{bestDrop};
    out.interior = best->interior() && !best->exterior();
    if (!out.interior) return out;
    // Outdoors stays visible when a portal of this group leads straight to an exterior group.
    out.outdoorVisible = false;
    for (std::size_t i = best->portalStart;
         i < std::size_t{best->portalStart} + best->portalCount && i < wmo.portalRefs.size(); ++i) {
        const auto other = wmo.portalRefs[i].group;
        if (other >= wmo.groupSlot.size() || wmo.groupSlot[other] < 0) continue;
        if (wmo.groups[static_cast<std::size_t>(wmo.groupSlot[other])].exterior()) out.outdoorVisible = true;
    }
    return out;
}

std::optional<double> floorBelow(const WmoCollision& wmo, const Placement& at, const glm::dvec3& point) {
    const auto [centre, radius] = sphereOf(wmo.boundsMin, wmo.boundsMax, at.position, at.rotation);
    if (glm::length(point - centre) > radius) return std::nullopt;
    const glm::vec3 q = glm::transpose(at.rotation) * glm::vec3(point - at.position);
    std::optional<double> best;
    for (const auto& g : wmo.groups) {
        const auto& b = g.bounds;
        if (q.x < b[0] || q.y < b[1] || q.x > b[3] || q.y > b[4] || q.z < b[2]) continue;
        const auto floor = g.floorBelow({q.x, q.y, std::min(q.z, b[5])});
        if (!floor) continue;
        const double z = (at.position + glm::dvec3(at.rotation * glm::vec3(q.x, q.y, *floor))).z;
        if (!best || z > *best) best = z;
    }
    return best;
}

void collisionTriangles(const WmoCollision& wmo, const Placement& at, const glm::dvec3& origin, const glm::vec3& lo,
                        const glm::vec3& hi, std::vector<CollisionTriangle>& out) {
    const auto [centre, radius] = sphereOf(wmo.boundsMin, wmo.boundsMax, at.position, at.rotation);
    if (glm::length(origin + glm::dvec3((lo + hi) * 0.5f) - centre) > radius + glm::length(hi - lo) * 0.5) return;
    // The box in model space (WMO placements only rotate): bounds of its rotated corners.
    const glm::mat3 toModel = glm::transpose(at.rotation);
    const glm::vec3 offset(origin - at.position);
    glm::vec3 mlo(std::numeric_limits<float>::max()), mhi(std::numeric_limits<float>::lowest());
    for (int i = 0; i < 8; ++i) {
        const glm::vec3 corner((i & 1) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y, (i & 4) ? hi.z : lo.z);
        const glm::vec3 m = toModel * (offset + corner);
        mlo = glm::min(mlo, m);
        mhi = glm::max(mhi, m);
    }
    const glm::vec3 shift(at.position - origin);
    for (const auto& c : wmo.groups) {
        const auto& b = c.bounds;
        if (mhi.x < b[0] || mhi.y < b[1] || mhi.z < b[2] || mlo.x > b[3] || mlo.y > b[4] || mlo.z > b[5]) continue;
        c.forEachFaceInBox({mlo.x, mlo.y, mlo.z}, {mhi.x, mhi.y, mhi.z}, [&](std::size_t face) {
            const std::size_t i = face * 3;
            if (i + 2 >= c.indices.size() || !c.collides(face)) return;
            const auto world = [&](std::size_t k) {
                const auto& p = c.positions[c.indices[i + k]];
                return at.rotation * glm::vec3(p[0], p[1], p[2]) + shift;
            };
            if (auto t = CollisionTriangle::make(world(0), world(1), world(2))) out.push_back(*t);
        });
    }
}

// --- M2 ----------------------------------------------------------------------------------------

M2Collision M2Collision::from(const formats::M2Model& m2) {
    M2Collision out;
    for (const auto i : m2.collisionIndices) {
        if (i >= m2.collisionPositions.size()) return {}; // a broken mesh collides with nothing
        const auto& p = m2.collisionPositions[i];
        out.triangles.emplace_back(p[0], p[1], p[2]);
    }
    out.triangles.resize(out.triangles.size() / 3 * 3);
    if (out.triangles.empty()) return out;
    out.boundsMin = out.boundsMax = out.triangles.front();
    for (const auto& v : out.triangles) {
        out.boundsMin = glm::min(out.boundsMin, v);
        out.boundsMax = glm::max(out.boundsMax, v);
    }
    return out;
}

std::expected<M2Collision, std::string> loadM2Collision(const vfs::FileSystem& fs, std::string_view path) {
    const auto key = formats::m2Path(path);
    const auto bytes = fs.read(key);
    if (!bytes) return std::unexpected(std::format("{} not found", key));
    const auto m2 = formats::parseM2(*bytes);
    if (!m2) return std::unexpected(std::format("{}: {}", key, m2.error()));
    return M2Collision::from(*m2);
}

std::optional<double> floorBelow(const M2Collision& m2, const glm::dvec3& position, const glm::mat3& rotationScale,
                                 const glm::dvec3& point) {
    if (m2.empty()) return std::nullopt;
    const auto [centre, radius] = sphereOf(m2.boundsMin, m2.boundsMax, position, rotationScale);
    const glm::dvec2 d(point.x - centre.x, point.y - centre.y);
    if (glm::dot(d, d) > radius * radius || point.z < centre.z - radius) return std::nullopt;
    // Cast the downward ray in model space (placements may tilt and scale): Moller-Trumbore.
    const glm::mat3 inv = glm::inverse(rotationScale);
    const glm::vec3 origin = inv * glm::vec3(point - position);
    const glm::vec3 dir = inv * glm::vec3(0.0f, 0.0f, -1.0f); // world displacement (0, 0, -t)
    const auto& tri = m2.triangles;
    std::optional<double> best;
    for (std::size_t i = 0; i + 2 < tri.size(); i += 3) {
        const glm::vec3 e1 = tri[i + 1] - tri[i], e2 = tri[i + 2] - tri[i];
        const glm::vec3 p = glm::cross(dir, e2);
        const float det = glm::dot(e1, p);
        if (std::abs(det) < 1e-8f) continue;
        const glm::vec3 s = origin - tri[i];
        const float u = glm::dot(s, p) / det;
        if (u < 0.0f || u > 1.0f) continue;
        const glm::vec3 q = glm::cross(s, e1);
        const float v = glm::dot(dir, q) / det;
        if (v < 0.0f || u + v > 1.0f) continue;
        const float t = glm::dot(e2, q) / det;
        if (t < 0.0f) continue;
        const double z = point.z - t;
        if (!best || z > *best) best = z;
    }
    return best;
}

void collisionTriangles(const M2Collision& m2, const glm::dvec3& position, const glm::mat3& rotationScale,
                        const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                        std::vector<CollisionTriangle>& out) {
    if (m2.empty()) return;
    const auto [centre, radius] = sphereOf(m2.boundsMin, m2.boundsMax, position, rotationScale);
    if (glm::length(origin + glm::dvec3((lo + hi) * 0.5f) - centre) > radius + glm::length(hi - lo) * 0.5) return;
    const glm::vec3 shift(position - origin);
    const auto& tri = m2.triangles;
    for (std::size_t i = 0; i + 2 < tri.size(); i += 3) {
        const glm::vec3 a = rotationScale * tri[i] + shift, b = rotationScale * tri[i + 1] + shift,
                        c = rotationScale * tri[i + 2] + shift;
        const glm::vec3 tLo = glm::min(glm::min(a, b), c), tHi = glm::max(glm::max(a, b), c);
        if (glm::any(glm::lessThan(tHi, lo)) || glm::any(glm::greaterThan(tLo, hi))) continue;
        if (auto t = CollisionTriangle::make(a, b, c)) out.push_back(*t);
    }
}

// --- terrain -----------------------------------------------------------------------------------

void TerrainCollision::addTile(int tx, int ty, const formats::AdtFile& adt) {
    std::vector<Chunk> chunks(256);
    for (const auto& c : adt.chunks)
        if (c.indexX < 16 && c.indexY < 16) chunks[c.indexY * 16 + c.indexX] = {c.position, c.heights, c.holes};
    m_tiles[formats::TileCoord{tx, ty}.key()] = std::move(chunks);
}

void TerrainCollision::removeTile(int tx, int ty) { m_tiles.erase(formats::TileCoord{tx, ty}.key()); }

bool TerrainCollision::hasTileAt(double x, double y) const {
    return m_tiles.contains(formats::TileCoord::chunkAt(x, y).tile.key());
}

std::optional<double> TerrainCollision::height(double x, double y) const {
    const auto at = formats::TileCoord::chunkAt(x, y);
    const auto it = m_tiles.find(at.tile.key());
    if (it == m_tiles.end()) return std::nullopt;
    const auto& c = it->second[at.index()];
    const auto h = formats::terrainHeight(c.position, c.heights, c.holes, static_cast<float>(x), static_cast<float>(y));
    return h ? std::optional<double>(*h) : std::nullopt;
}

void TerrainCollision::collisionTriangles(const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                                          std::vector<CollisionTriangle>& out) const {
    constexpr double kTile = 1600.0 / 3.0, kUnit = formats::kUnitSize;
    const double x0 = origin.x + lo.x, x1 = origin.x + hi.x, y0 = origin.y + lo.y, y1 = origin.y + hi.y;
    // Global chunk rows count down from the map's high x (rows) and high y (columns).
    constexpr int kLast = formats::kTilesPerRow * 16 - 1;
    const auto chunkIndex = [](double w) {
        return static_cast<int>(std::floor((formats::kTilesPerRow / 2.0 - w / kTile) * 16.0));
    };
    for (int row = std::max(chunkIndex(x1), 0); row <= std::min(chunkIndex(x0), kLast); ++row) {
        for (int col = std::max(chunkIndex(y1), 0); col <= std::min(chunkIndex(y0), kLast); ++col) {
            const auto it = m_tiles.find(formats::TileCoord{col / 16, row / 16}.key());
            if (it == m_tiles.end()) continue;
            const auto& c = it->second[static_cast<std::size_t>((row % 16) * 16 + col % 16)];
            const auto cell = [&](float corner, double w) {
                return std::clamp(static_cast<int>(std::floor((corner - w) / kUnit)), 0, 7);
            };
            const auto vertex = [&](float r, float q, std::size_t i) {
                return glm::vec3(static_cast<float>(c.position[0] - r * kUnit - origin.x),
                                 static_cast<float>(c.position[1] - q * kUnit - origin.y),
                                 static_cast<float>(c.position[2] + c.heights[i] - origin.z));
            };
            for (int r = cell(c.position[0], x1); r <= cell(c.position[0], x0); ++r) {
                for (int q = cell(c.position[1], y1); q <= cell(c.position[1], y0); ++q) {
                    if (c.holes & (1u << ((r / 2) * 4 + (q / 2)))) continue;
                    const auto rf = static_cast<float>(r), qf = static_cast<float>(q);
                    const auto outer = [&](int dr, int dq) {
                        return vertex(rf + static_cast<float>(dr), qf + static_cast<float>(dq),
                                      static_cast<std::size_t>((r + dr) * 17 + q + dq));
                    };
                    const glm::vec3 centre = vertex(rf + 0.5f, qf + 0.5f, static_cast<std::size_t>(r * 17 + 9 + q));
                    const std::array<glm::vec3, 4> ring{outer(0, 0), outer(0, 1), outer(1, 1), outer(1, 0)};
                    for (std::size_t k = 0; k < 4; ++k) {
                        auto t = CollisionTriangle::make(centre, ring[k], ring[(k + 1) % 4]);
                        if (t && t->normal.z < 0.0f) t = CollisionTriangle::make(centre, ring[(k + 1) % 4], ring[k]);
                        if (t) out.push_back(*t);
                    }
                }
            }
        }
    }
}

} // namespace ow::world
