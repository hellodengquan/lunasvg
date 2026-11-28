/*
 * Integration tests for SVG pattern painting.
 *
 * Pixel expectations follow SVG paint coordinates:
 *   - Each document viewport is rendered into a bitmap of the same size using
 *     an identity matrix, so one user unit maps to one device pixel and sampled
 *     pixel centres sit inside the geometric regions being asserted.
 *   - `patternUnits` selects the coordinate system of the tile rectangle
 *     (`userSpaceOnUse` absolute units, `objectBoundingBox` fractions of the
 *     painted shape's bounding box).
 *   - When a `viewBox` is present the tile is a viewport and its contents are
 *     placed with `preserveAspectRatio` (`align` + `meet`/`slice`); without a
 *     `viewBox` the contents use `patternContentUnits`.
 *   - Pixels are premultiplied ARGB32; fully opaque primaries are 0xFFRRGGBB.
 */

#include "lunasvg.h"

#include <cstdint>
#include <cstdio>
#include <string>

namespace {

using lunasvg::Bitmap;
using lunasvg::Document;
using lunasvg::Matrix;

struct ExpectedColor {
    uint32_t argb;
    const char* name;
};

constexpr ExpectedColor kRed{0xffff0000u, "red"};
constexpr ExpectedColor kBlue{0xff0000ffu, "blue"};
constexpr ExpectedColor kLime{0xff00ff00u, "lime"};
constexpr ExpectedColor kTransparent{0x00000000u, "transparent"};

int g_failures = 0;
int g_checks = 0;
std::string g_test;

void fail(const std::string& message)
{
    std::printf("FAIL [%s] %s\n", g_test.c_str(), message.c_str());
    ++g_failures;
}

uint32_t pixelAt(const Bitmap& bitmap, int x, int y)
{
    const auto* row = reinterpret_cast<const uint32_t*>(bitmap.data() + y * bitmap.stride());
    return row[x];
}

bool render(const char* testName, const std::string& svg, int width, int height, Bitmap& bitmap)
{
    g_test = testName;
    auto document = Document::loadFromData(svg);
    if(!document) {
        fail("document failed to parse");
        return false;
    }

    bitmap = Bitmap(width, height);
    if(bitmap.isNull()) {
        fail("failed to allocate bitmap");
        return false;
    }

    bitmap.clear(0x00000000u);
    document->render(bitmap, Matrix());
    return true;
}

bool channelsMatch(uint32_t actual, uint32_t expected, int tolerance)
{
    for(int shift = 0; shift < 32; shift += 8) {
        int actualChannel = static_cast<int>((actual >> shift) & 0xFFu);
        int expectedChannel = static_cast<int>((expected >> shift) & 0xFFu);
        int difference = actualChannel - expectedChannel;
        if(difference < 0)
            difference = -difference;
        if(difference > tolerance)
            return false;
    }

    return true;
}

void expectColor(const Bitmap& bitmap, int x, int y, const ExpectedColor& color)
{
    ++g_checks;
    if(x < 0 || y < 0 || x >= bitmap.width() || y >= bitmap.height()) {
        char buffer[160];
        std::snprintf(buffer, sizeof(buffer), "pixel (%d,%d) is outside the %dx%d bitmap",
                      x, y, bitmap.width(), bitmap.height());
        fail(buffer);
        return;
    }

    auto actual = pixelAt(bitmap, x, y);
    if(!channelsMatch(actual, color.argb, 4)) {
        char buffer[192];
        std::snprintf(buffer, sizeof(buffer), "pixel (%d,%d): expected %s 0x%08X, got 0x%08X",
                      x, y, color.name, color.argb, actual);
        fail(buffer);
    }
}

// Asserts that the same colour at (x, y) repeats across one tile step (dx, dy)
// in both directions, i.e. the tile extent is (dx, dy).
void expectPeriod(const Bitmap& bitmap, int x, int y, int dx, int dy, const ExpectedColor& color)
{
    expectColor(bitmap, x, y, color);
    expectColor(bitmap, x + dx, y, color);
    expectColor(bitmap, x, y + dy, color);
    expectColor(bitmap, x + dx, y + dy, color);
}

// patternUnits=userSpaceOnUse: the tile is 24x12 user units on shapes of very
// different aspect ratios, so the tiling period must be identical (24, 12) and
// the markers keep their user-space offsets inside every tile.
void testUserSpaceTileExtentIsIndependentOfShapeAspectRatio()
{
    const std::string wide =
        R"svg(<svg xmlns="http://www.w3.org/2000/svg" width="120" height="40">)svg"
        R"svg(<defs><pattern id="p" patternUnits="userSpaceOnUse" width="24" height="12">)svg"
        R"svg(<rect x="0" y="0" width="24" height="12" fill="red"/>)svg"
        R"svg(<rect x="0" y="0" width="6" height="4" fill="blue"/>)svg"
        R"svg(<rect x="18" y="8" width="6" height="4" fill="lime"/>)svg"
        R"svg(</pattern></defs><rect x="0" y="0" width="120" height="40" fill="url(#p)"/></svg>)svg";

    Bitmap bitmap;
    if(render("userSpace tile extent (wide shape)", wide, 120, 40, bitmap)) {
        // Origin marker and far marker repeat every 24 px horizontally and 12 px vertically.
        expectPeriod(bitmap, 2, 2, 24, 12, kBlue);
        expectPeriod(bitmap, 20, 9, 24, 12, kLime);
        expectColor(bitmap, 12, 6, kRed);
        expectColor(bitmap, 36, 6, kRed);
        expectColor(bitmap, 60, 6, kRed);
        // Tile boundary at x = 24: red at 23, next tile's origin marker at 24.
        expectColor(bitmap, 23, 2, kRed);
        expectColor(bitmap, 24, 2, kBlue);
    }

    const std::string tall =
        R"svg(<svg xmlns="http://www.w3.org/2000/svg" width="40" height="140">)svg"
        R"svg(<defs><pattern id="p" patternUnits="userSpaceOnUse" width="24" height="12">)svg"
        R"svg(<rect x="0" y="0" width="24" height="12" fill="red"/>)svg"
        R"svg(<rect x="0" y="0" width="6" height="4" fill="blue"/>)svg"
        R"svg(<rect x="18" y="8" width="6" height="4" fill="lime"/>)svg"
        R"svg(</pattern></defs><rect x="0" y="0" width="40" height="140" fill="url(#p)"/></svg>)svg";

    if(render("userSpace tile extent (tall shape)", tall, 40, 140, bitmap)) {
        // Same 24x12 tiling despite the transposed shape aspect ratio.
        expectPeriod(bitmap, 2, 2, 24, 12, kBlue);
        expectColor(bitmap, 20, 9, kLime);
        expectColor(bitmap, 20, 21, kLime);
        expectColor(bitmap, 20, 33, kLime);
        expectColor(bitmap, 12, 6, kRed);
        expectColor(bitmap, 36, 6, kRed);
        expectColor(bitmap, 23, 2, kRed);
        expectColor(bitmap, 24, 2, kBlue);
    }
}

// patternUnits=objectBoundingBox: the same 0.25 x 0.25 tile becomes 30x15 on a
// 120x60 shape and 15x30 on a transposed 60x120 shape. Contents use
// patternContentUnits=objectBoundingBox so markers are bbox fractions too.
void testObjectBoundingBoxTileExtentScalesWithShape()
{
    const std::string wide =
        R"svg(<svg xmlns="http://www.w3.org/2000/svg" width="120" height="60">)svg"
        R"svg(<defs><pattern id="p" patternUnits="objectBoundingBox" patternContentUnits="objectBoundingBox")svg"
        R"svg( width="0.25" height="0.25">)svg"
        R"svg(<rect x="0" y="0" width="0.25" height="0.25" fill="red"/>)svg"
        R"svg(<rect x="0" y="0" width="0.05" height="0.05" fill="blue"/>)svg"
        R"svg(<rect x="0.2" y="0.2" width="0.05" height="0.05" fill="lime"/>)svg"
        R"svg(</pattern></defs><rect x="0" y="0" width="120" height="60" fill="url(#p)"/></svg>)svg";

    Bitmap bitmap;
    if(render("objectBoundingBox tile extent (wide shape)", wide, 120, 60, bitmap)) {
        // 0.25 * 120 = 30 px, 0.25 * 60 = 15 px.
        expectPeriod(bitmap, 2, 1, 30, 15, kBlue);
        expectPeriod(bitmap, 26, 13, 30, 15, kLime);
        expectColor(bitmap, 15, 7, kRed);
        expectColor(bitmap, 45, 7, kRed);
    }

    const std::string tall =
        R"svg(<svg xmlns="http://www.w3.org/2000/svg" width="60" height="120">)svg"
        R"svg(<defs><pattern id="p" patternUnits="objectBoundingBox" patternContentUnits="objectBoundingBox")svg"
        R"svg( width="0.25" height="0.25">)svg"
        R"svg(<rect x="0" y="0" width="0.25" height="0.25" fill="red"/>)svg"
        R"svg(<rect x="0" y="0" width="0.05" height="0.05" fill="blue"/>)svg"
        R"svg(<rect x="0.2" y="0.2" width="0.05" height="0.05" fill="lime"/>)svg"
        R"svg(</pattern></defs><rect x="0" y="0" width="60" height="120" fill="url(#p)"/></svg>)svg";

    if(render("objectBoundingBox tile extent (tall shape)", tall, 60, 120, bitmap)) {
        // 0.25 * 60 = 15 px, 0.25 * 120 = 30 px: extent follows the shape box.
        expectPeriod(bitmap, 1, 2, 15, 30, kBlue);
        expectPeriod(bitmap, 13, 26, 15, 30, kLime);
        expectColor(bitmap, 7, 15, kRed);
        expectColor(bitmap, 22, 15, kRed);
    }
}

// With viewBox="0 0 10 10" scaled into a 40x20 tile, preserveAspectRatio
// controls both the scale and where the 20x20 fitted content lands inside the
// tile. Contents: red 10x10, blue 5x5 at the viewBox origin.
void testViewBoxPreserveAspectRatioAlignsContentInTile()
{
    auto makePattern = [](const char* preserveAspectRatio) {
        std::string svg =
            R"svg(<svg xmlns="http://www.w3.org/2000/svg" width="80" height="20"><defs>)svg"
            R"svg(<pattern id="p" patternUnits="userSpaceOnUse" width="40" height="20" viewBox="0 0 10 10")svg";
        svg += preserveAspectRatio;
        svg += R"svg(><rect x="0" y="0" width="10" height="10" fill="red"/>)svg"
               R"svg(<rect x="0" y="0" width="5" height="5" fill="blue"/></pattern></defs>)svg"
               R"svg(<rect x="0" y="0" width="80" height="20" fill="url(#p)"/></svg>)svg";
        return svg;
    };

    Bitmap bitmap;
    // xMinYMin meet: content occupies x [0,20) of the 40 px tile, blue x [0,10).
    if(render("viewBox xMinYMin meet", makePattern(R"svg( preserveAspectRatio="xMinYMin meet")svg"), 80, 20, bitmap)) {
        expectColor(bitmap, 5, 5, kBlue);
        expectColor(bitmap, 45, 5, kBlue);
        expectColor(bitmap, 12, 5, kRed);
        expectColor(bitmap, 52, 5, kRed);
        expectColor(bitmap, 25, 5, kTransparent);
        expectColor(bitmap, 35, 5, kTransparent);
        expectColor(bitmap, 75, 5, kTransparent);
    }

    // Omitted preserveAspectRatio defaults to xMidYMid meet: content x [10,30).
    if(render("viewBox default xMidYMid meet", makePattern(""), 80, 20, bitmap)) {
        expectColor(bitmap, 5, 5, kTransparent);
        expectColor(bitmap, 12, 5, kBlue);
        expectColor(bitmap, 25, 5, kRed);
        expectColor(bitmap, 35, 5, kTransparent);
        expectColor(bitmap, 45, 5, kTransparent);
        expectColor(bitmap, 52, 5, kBlue);
        expectColor(bitmap, 65, 5, kRed);
        expectColor(bitmap, 75, 5, kTransparent);
    }

    // xMaxYMid meet: content pushed to x [20,40), blue x [20,30).
    if(render("viewBox xMaxYMid meet", makePattern(R"svg( preserveAspectRatio="xMaxYMid meet")svg"), 80, 20, bitmap)) {
        expectColor(bitmap, 5, 5, kTransparent);
        expectColor(bitmap, 12, 5, kTransparent);
        expectColor(bitmap, 25, 5, kBlue);
        expectColor(bitmap, 35, 5, kRed);
        expectColor(bitmap, 45, 5, kTransparent);
        expectColor(bitmap, 65, 5, kBlue);
        expectColor(bitmap, 75, 5, kRed);
    }
}

// A non-matching viewBox aspect ratio letterboxes vertically; xMidYMid meet
// centres the 40x20 fitted content in the 40x40 tile (y [10,30)).
void testViewBoxLetterboxingCentersContentInTile()
{
    const std::string svg =
        R"svg(<svg xmlns="http://www.w3.org/2000/svg" width="80" height="40"><defs>)svg"
        R"svg(<pattern id="p" patternUnits="userSpaceOnUse" width="40" height="40" viewBox="0 0 10 5">)svg"
        R"svg(<rect x="0" y="0" width="10" height="5" fill="red"/>)svg"
        R"svg(<rect x="0" y="0" width="2" height="2" fill="blue"/></pattern></defs>)svg"
        R"svg(<rect x="0" y="0" width="80" height="40" fill="url(#p)"/></svg>)svg";

    Bitmap bitmap;
    if(render("viewBox letterbox centring", svg, 80, 40, bitmap)) {
        expectColor(bitmap, 2, 12, kBlue);
        expectColor(bitmap, 42, 12, kBlue);
        expectColor(bitmap, 12, 12, kRed);
        expectColor(bitmap, 2, 25, kRed);
        expectColor(bitmap, 42, 25, kRed);
        expectColor(bitmap, 2, 8, kTransparent);
        expectColor(bitmap, 2, 35, kTransparent);
    }
}

// slice scales until the viewBox covers the tile and crops the overflow, so the
// 10x10 viewBox becomes 40x40 in a 40x20 tile and content is visible edge to edge.
void testViewBoxSliceFillsTileAndCrops()
{
    const std::string svg =
        R"svg(<svg xmlns="http://www.w3.org/2000/svg" width="80" height="20"><defs>)svg"
        R"svg(<pattern id="p" patternUnits="userSpaceOnUse" width="40" height="20" viewBox="0 0 10 10")svg"
        R"svg( preserveAspectRatio="xMidYMid slice">)svg"
        R"svg(<rect x="0" y="0" width="10" height="10" fill="red"/>)svg"
        R"svg(<rect x="0" y="4" width="2" height="2" fill="blue"/></pattern></defs>)svg"
        R"svg(<rect x="0" y="0" width="80" height="20" fill="url(#p)"/></svg>)svg";

    Bitmap bitmap;
    if(render("viewBox xMidYMid slice", svg, 80, 20, bitmap)) {
        expectColor(bitmap, 2, 8, kBlue);
        expectColor(bitmap, 42, 8, kBlue);
        expectColor(bitmap, 12, 8, kRed);
        expectColor(bitmap, 2, 2, kRed);
        expectColor(bitmap, 2, 18, kRed);
        expectColor(bitmap, 42, 18, kRed);
    }
}

// Removing the viewBox changes the interpretation of the same pattern contents
// from viewBox-fit coordinates back to patternContentUnits (user space here).
// The tile origin markers and the seams between adjacent tiles stay visible.
void testRemovingViewBoxRestoresContentUnits()
{
    // With a viewBox the 40x20 content is scaled 2x (xMinYMin meet) and clipped
    // to the tile: blue covers 12x12 and the far lime marker is cropped away.
    const std::string withViewBox =
        R"svg(<svg xmlns="http://www.w3.org/2000/svg" width="80" height="20"><defs>)svg"
        R"svg(<pattern id="p" patternUnits="userSpaceOnUse" width="40" height="20")svg"
        R"svg( viewBox="0 0 10 10" preserveAspectRatio="xMinYMin meet">)svg"
        R"svg(<rect x="0" y="0" width="40" height="20" fill="red"/>)svg"
        R"svg(<rect x="0" y="0" width="6" height="6" fill="blue"/>)svg"
        R"svg(<rect x="34" y="14" width="6" height="6" fill="lime"/></pattern></defs>)svg"
        R"svg(<rect x="0" y="0" width="80" height="20" fill="url(#p)"/></svg>)svg";

    Bitmap bitmap;
    if(render("pattern with viewBox", withViewBox, 80, 20, bitmap)) {
        expectColor(bitmap, 2, 2, kBlue);
        expectColor(bitmap, 8, 8, kBlue);
        expectColor(bitmap, 14, 5, kRed);
        // The far marker sits outside the scaled viewBox and must be clipped.
        expectColor(bitmap, 36, 16, kRed);
    }

    // Without the viewBox the same children are read in content units: the red
    // rectangle fills the 40x20 tile, the blue marker is 6x6 at the tile origin
    // and the lime marker is 6x6 at the far corner.
    const std::string withoutViewBox =
        R"svg(<svg xmlns="http://www.w3.org/2000/svg" width="80" height="60"><defs>)svg"
        R"svg(<pattern id="p" patternUnits="userSpaceOnUse" patternContentUnits="userSpaceOnUse")svg"
        R"svg( width="40" height="20">)svg"
        R"svg(<rect x="0" y="0" width="40" height="20" fill="red"/>)svg"
        R"svg(<rect x="0" y="0" width="6" height="6" fill="blue"/>)svg"
        R"svg(<rect x="34" y="14" width="6" height="6" fill="lime"/></pattern></defs>)svg"
        R"svg(<rect x="0" y="0" width="80" height="60" fill="url(#p)"/></svg>)svg";

    if(render("pattern without viewBox", withoutViewBox, 80, 60, bitmap)) {
        // Origin markers repeat on the 40x20 tiling grid.
        expectPeriod(bitmap, 2, 2, 40, 20, kBlue);
        // Content now spans the whole tile, so the far marker is visible again;
        // the same point was red in the viewBox case.
        expectColor(bitmap, 8, 8, kRed);
        expectColor(bitmap, 36, 16, kLime);
        expectColor(bitmap, 76, 16, kLime);
        expectColor(bitmap, 14, 8, kRed);
        expectColor(bitmap, 39, 8, kRed);
        // Seam at x = 40: the tile's red interior meets the next tile's blue
        // origin marker, then red resumes one marker-width later.
        expectColor(bitmap, 39, 3, kRed);
        expectColor(bitmap, 40, 3, kBlue);
        expectColor(bitmap, 45, 3, kBlue);
        expectColor(bitmap, 46, 3, kRed);
        // Seam at the far edge of the content: the lime corner marker of this
        // tile meets the red start of the next tile row.
        expectColor(bitmap, 39, 16, kLime);
        expectColor(bitmap, 40, 16, kRed);
    }
}

} // namespace

int main()
{
    testUserSpaceTileExtentIsIndependentOfShapeAspectRatio();
    testObjectBoundingBoxTileExtentScalesWithShape();
    testViewBoxPreserveAspectRatioAlignsContentInTile();
    testViewBoxLetterboxingCentersContentInTile();
    testViewBoxSliceFillsTileAndCrops();
    testRemovingViewBoxRestoresContentUnits();

    std::printf("pattern_test: %d checks, %d failure(s)\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
