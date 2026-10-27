/// @file backdrop.cpp
/// A frame's backdrop: its nine textures, placed and cut as the client does (docs/re/ui.md "Backdrops").

#include "ow/ui/frame_script.hpp"
#include "ow/ui/widget.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace ow::ui {

namespace {

// The edge file holds eight pieces side by side; each is cut one sixteenth of a piece in from its
// sides and one sixteenth of the height in from top and bottom, whatever the file's size (checked
// against a 64x8, a 128x16 and a 256x32 file, T-0218).
constexpr float kPieceInsetU = 1.0f / 128.0f;
constexpr float kInsetV = 1.0f / 16.0f;

// The pieces in Backdrop::pieces order; the edge file holds them from Left on, so a piece's place in it
// is its index - 1.
enum class Piece : std::uint8_t { Background, Left, Right, Top, Bottom, TopLeft, TopRight, BottomLeft, BottomRight };

std::size_t at(Piece piece) { return std::to_underlying(piece); }
std::size_t edgeIndex(Piece piece) { return at(piece) - 1; }

float pieceU0(std::size_t edge) { return (static_cast<float>(edge) / 8.0f) + kPieceInsetU; }
float pieceU1(std::size_t edge) { return (static_cast<float>(edge + 1) / 8.0f) - kPieceInsetU; }

// A piece upright: v runs down from `v0` to `v1`.
void cutUpright(Region& region, Piece piece, float v0, float v1) {
    const float u0 = pieceU0(edgeIndex(piece)), u1 = pieceU1(edgeIndex(piece));
    region.texCoord = {u0, v0, u0, v1, u1, v0, u1, v1};
}
// A piece turned on its side (the top and bottom edges): v runs left to right, from `v1` to `v0`.
void cutSideways(Region& region, Piece piece, float v0, float v1) {
    const float u0 = pieceU0(edgeIndex(piece)), u1 = pieceU1(edgeIndex(piece));
    region.texCoord = {u0, v1, u1, v1, u0, v0, u1, v0};
}

void anchor(Region& region, FramePoint point, float x, float y) {
    region.layout.point(point) = Anchor{.relativePoint = point, .x = x, .y = y};
}

} // namespace

// orig: SetBackdrop 0x004905A0 -> 0x004A2E00. The background goes in BACKGROUND, the edges in BORDER.
void FrameScript::setBackdrop(Frame& frame, std::optional<Backdrop> backdrop) const {
    if (frame.backdrop) {
        for (Region* piece : frame.backdrop->pieces) {
            if (piece != nullptr) {
                frame.removeRegion(*piece);
            }
        }
    }
    frame.backdrop = std::move(backdrop);
    if (!frame.backdrop) {
        return;
    }
    Backdrop& b = *frame.backdrop;
    b.pieces = {};
    const auto make = [&](Piece piece, const std::string& file, DrawLayer layer) -> Region& {
        Region& region = m_registry.createRegion("Texture", {}, frame);
        region.layer = layer;
        setTexture(region, file);
        region.blend = b.blend;
        region.setVertexColor(piece == Piece::Background ? b.color : b.borderColor);
        b.pieces.at(at(piece)) = &region;
        return region;
    };
    if (!b.bgFile.empty()) {
        Region& bg = make(Piece::Background, b.bgFile, DrawLayer::Background);
        bg.horizTile = bg.vertTile = b.tile;
        anchor(bg, FramePoint::TopLeft, b.insetLeft, -b.insetTop);
        anchor(bg, FramePoint::TopRight, -b.insetRight, -b.insetTop);
        anchor(bg, FramePoint::BottomLeft, b.insetLeft, b.insetBottom);
        anchor(bg, FramePoint::BottomRight, -b.insetRight, b.insetTop); // sic: the client's offset
    }
    if (b.edgeFile.empty()) {
        return;
    }
    const float e = b.edgeSize;
    const auto edge = [&](Piece piece, FramePoint a, float ax, float ay, FramePoint z, float zx, float zy) {
        Region& region = make(piece, b.edgeFile, DrawLayer::Border);
        region.horizTile = region.vertTile = true;
        (piece == Piece::Left || piece == Piece::Right ? region.layout.width : region.layout.height) = e;
        anchor(region, a, ax, ay);
        anchor(region, z, zx, zy);
    };
    edge(Piece::Left, FramePoint::TopLeft, 0.0f, -e, FramePoint::BottomLeft, 0.0f, e);
    edge(Piece::Right, FramePoint::TopRight, 0.0f, -e, FramePoint::BottomRight, 0.0f, e);
    edge(Piece::Top, FramePoint::TopLeft, e, 0.0f, FramePoint::TopRight, -e, 0.0f);
    edge(Piece::Bottom, FramePoint::BottomLeft, e, 0.0f, FramePoint::BottomRight, -e, 0.0f);
    constexpr std::array<std::pair<Piece, FramePoint>, 4> kCorners{{{Piece::TopLeft, FramePoint::TopLeft},
                                                                    {Piece::TopRight, FramePoint::TopRight},
                                                                    {Piece::BottomLeft, FramePoint::BottomLeft},
                                                                    {Piece::BottomRight, FramePoint::BottomRight}}};
    for (const auto& [piece, point] : kCorners) {
        Region& corner = make(piece, b.edgeFile, DrawLayer::Border);
        corner.layout.width = corner.layout.height = e;
        anchor(corner, point, 0.0f, 0.0f);
        cutUpright(corner, piece, kInsetV, 1.0f - kInsetV);
    }
}

// The client recuts the background and the edges when a shown frame changes size; a frame that was
// never shown keeps 0..1 (checked live, T-0218).
void updateBackdropCoords(Frame& frame, float width, float height) {
    if (!frame.backdrop) {
        return;
    }
    const Backdrop& b = *frame.backdrop;
    const auto& pieces = b.pieces;
    if (Region* bg = pieces.at(at(Piece::Background)); bg != nullptr && b.tile && b.tileSize > 0.0f) {
        const float u = width / b.tileSize, v = height / b.tileSize;
        bg->texCoord = {0.0f, 0.0f, 0.0f, v, u, 0.0f, u, v};
    }
    if (b.edgeSize <= 0.0f) {
        return;
    }
    const float across = ((height - (2.0f * b.edgeSize)) / b.edgeSize) - kInsetV;
    const float along = ((width - (2.0f * b.edgeSize)) / b.edgeSize) - kInsetV;
    for (const Piece piece : {Piece::Left, Piece::Right}) {
        if (Region* region = pieces.at(at(piece))) {
            cutUpright(*region, piece, kInsetV, across);
        }
    }
    for (const Piece piece : {Piece::Top, Piece::Bottom}) {
        if (Region* region = pieces.at(at(piece))) {
            cutSideways(*region, piece, kInsetV, along);
        }
    }
}

} // namespace ow::ui
