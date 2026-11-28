/*
 * Copyright (c) 2020-2026 Samuel Ugochukwu <sammycageagle@gmail.com>
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
*/

/*
 * Integration tests for SVG group opacity rendering rules.
 *
 * SVG compositing rules under test:
 *
 * 1. A group with `opacity` is rendered into an isolated offscreen canvas:
 *    overlapping children composite with each other according to their draw
 *    order first, and the resulting group image is then blended onto the
 *    existing backdrop as a whole. The overlap color therefore depends on the
 *    in-group paint order, not on a per-shape application of the group opacity.
 *
 * 2. Nested groups each apply their own opacity to their own rendered result.
 *    Exclusive regions carry the product of the enclosing group opacities,
 *    while an overlap region keeps the color/alpha produced by compositing the
 *    child group over its siblings before the outer opacity is applied.
 *
 * All test documents use a 12x12 viewport with axis-aligned, integer-coordinate
 * rectangles, so sampled pixel centers are either fully covered or fully
 * uncovered (no anti-aliasing). Expected values below are derived analytically
 * from the source-over compositing formula; a small tolerance absorbs 8-bit
 * premultiplied quantization in the rasterizer.
 */

#include <lunasvg.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

using namespace lunasvg;

namespace {

constexpr int kCanvasSize = 12;
constexpr int kChannelTolerance = 3;

struct RGBA {
    int r, g, b, a;
};

int g_failureCount = 0;
int g_checkCount = 0;

RGBA samplePixel(const Bitmap& bitmap, int x, int y)
{
    auto data = bitmap.data();
    auto offset = static_cast<size_t>(y) * bitmap.stride() + static_cast<size_t>(x) * 4;
    // Bitmap::convertToRGBA() leaves plain RGBA bytes in memory.
    return RGBA{ data[offset + 0], data[offset + 1], data[offset + 2], data[offset + 3] };
}

Bitmap renderDocument(const std::string& svg, uint32_t backgroundColor = 0x00000000)
{
    auto document = Document::loadFromData(svg);
    if(document == nullptr) {
        std::fprintf(stderr, "Failed to parse SVG document:\n%s\n", svg.c_str());
        return Bitmap();
    }

    auto bitmap = document->renderToBitmap(kCanvasSize, kCanvasSize, backgroundColor);
    if(bitmap.isNull()) {
        std::fprintf(stderr, "Failed to render SVG document:\n%s\n", svg.c_str());
        return bitmap;
    }

    bitmap.convertToRGBA();
    return bitmap;
}

bool channelClose(int actual, int expected)
{
    return std::abs(actual - expected) <= kChannelTolerance;
}

void expectPixel(const Bitmap& bitmap, int x, int y, const RGBA& expected, const char* label)
{
    ++g_checkCount;
    auto actual = samplePixel(bitmap, x, y);
    if(channelClose(actual.r, expected.r)
        && channelClose(actual.g, expected.g)
        && channelClose(actual.b, expected.b)
        && channelClose(actual.a, expected.a)) {
        return;
    }

    ++g_failureCount;
    std::fprintf(stderr,
        "  [FAIL] %s at (%d,%d): expected rgba(%d,%d,%d,%d), got rgba(%d,%d,%d,%d)\n",
        label, x, y, expected.r, expected.g, expected.b, expected.a,
        actual.r, actual.g, actual.b, actual.a);
}

// ---------------------------------------------------------------------------
// Test 1: single translucent group over an opaque background.
//
// Background: opaque white. The group has opacity 0.5 and contains an opaque
// red rectangle followed by a 50% opaque green rectangle that partially
// overlaps it. Inside the isolated group canvas:
//
//   red-only region : red, alpha 1.0
//   green-only region: green, alpha 0.5
//   overlap (green painted after red): source-over of green (a = 0.5) on red
//                     -> rgb(128, 64, 0), alpha 1.0
//
// The group result is then multiplied by 0.5 and blended onto white.
// ---------------------------------------------------------------------------

constexpr const char* kGroupOverWhiteSvg = R"SVG(
<svg xmlns="http://www.w3.org/2000/svg" width="12" height="12" viewBox="0 0 12 12">
  <rect width="12" height="12" fill="#ffffff"/>
  <g opacity="0.5">
    <rect x="0" y="0" width="8" height="8" fill="red"/>
    <rect x="4" y="4" width="8" height="8" fill="green" fill-opacity="0.5"/>
  </g>
</svg>
)SVG";

// Same geometry with the paint order reversed: the opaque red rectangle is
// painted last and fully covers the green one in the overlap.
constexpr const char* kGroupOverWhiteReversedSvg = R"SVG(
<svg xmlns="http://www.w3.org/2000/svg" width="12" height="12" viewBox="0 0 12 12">
  <rect width="12" height="12" fill="#ffffff"/>
  <g opacity="0.5">
    <rect x="4" y="4" width="8" height="8" fill="green" fill-opacity="0.5"/>
    <rect x="0" y="0" width="8" height="8" fill="red"/>
  </g>
</svg>
)SVG";

void testGroupOpacityOverOpaqueBackground()
{
    std::printf("testGroupOpacityOverOpaqueBackground\n");
    auto bitmap = renderDocument(kGroupOverWhiteSvg, 0xffffffff);
    if(bitmap.isNull()) {
        ++g_failureCount;
        return;
    }

    // Red only: rgb(255,0,0) at group alpha 0.5 over white -> (255,128,128).
    expectPixel(bitmap, 2, 2, RGBA{ 255, 128, 128, 255 }, "red-only");

    // Green only: rgb(0,128,0), effective alpha 0.5 * 0.5 = 0.25 over white
    // -> (191,223,191).
    expectPixel(bitmap, 10, 10, RGBA{ 191, 223, 191, 255 }, "green-only");

    // Overlap: in-group result rgb(128,64,0) at group alpha 0.5 over white
    // -> ~(191,160,128). A per-shape (non-isolated) implementation would
    // instead produce roughly (143,175,143) here.
    expectPixel(bitmap, 6, 6, RGBA{ 191, 160, 128, 255 }, "overlap: green over red");

    auto reversed = renderDocument(kGroupOverWhiteReversedSvg, 0xffffffff);
    if(reversed.isNull()) {
        ++g_failureCount;
        return;
    }

    // With red painted last it hides the green in the overlap, so the overlap
    // must equal the red-only result rather than the mixed color above.
    expectPixel(reversed, 6, 6, RGBA{ 255, 128, 128, 255 }, "overlap: red over green");
    expectPixel(reversed, 2, 2, RGBA{ 255, 128, 128, 255 }, "red-only");
    expectPixel(reversed, 10, 10, RGBA{ 191, 223, 191, 255 }, "green-only");
}

// ---------------------------------------------------------------------------
// Test 2: nested translucent groups on a transparent backdrop.
//
// Outer group opacity 0.5; inner group (green rectangle) opacity 0.5. The red
// rectangle is a direct child of the outer group.
//
// Correct isolated compositing:
//   red-only  : red at 0.5                       -> rgba(255,  0,  0,128)
//   green-only: green at 0.5 * 0.5 = 0.25        -> rgba(  0,128,  0, 64)
//   overlap   : inner group paints green (a=0.5) over red in the outer
//               offscreen canvas, giving rgb(128,64,0) alpha 1.0; the outer
//               opacity then halves it           -> rgba(128, 64,  0,128)
//
// A flattened implementation that multiplies every shape's alpha by the group
// opacities would keep the exclusive regions identical but produce a different
// overlap, roughly rgba(51,51,0,160), which the overlap assertions reject.
// ---------------------------------------------------------------------------

constexpr const char* kNestedGroupsSvg = R"SVG(
<svg xmlns="http://www.w3.org/2000/svg" width="12" height="12" viewBox="0 0 12 12">
  <g opacity="0.5">
    <rect x="0" y="0" width="8" height="8" fill="red"/>
    <g opacity="0.5">
      <rect x="4" y="4" width="8" height="8" fill="green"/>
    </g>
  </g>
</svg>
)SVG";

void testNestedGroupOpacityTransparentBackdrop()
{
    std::printf("testNestedGroupOpacityTransparentBackdrop\n");
    auto bitmap = renderDocument(kNestedGroupsSvg);
    if(bitmap.isNull()) {
        ++g_failureCount;
        return;
    }

    // Uncovered area stays fully transparent.
    expectPixel(bitmap, 1, 11, RGBA{ 0, 0, 0, 0 }, "empty");

    // Exclusive regions carry the product of the enclosing group opacities.
    expectPixel(bitmap, 2, 2, RGBA{ 255, 0, 0, 128 }, "red-only");
    expectPixel(bitmap, 10, 10, RGBA{ 0, 128, 0, 64 }, "green-only");

    // Overlap keeps the in-group blend; only the outer 0.5 opacity applies.
    expectPixel(bitmap, 6, 6, RGBA{ 128, 64, 0, 128 }, "nested overlap");
}

// ---------------------------------------------------------------------------
// Test 3: the same nested groups composited onto an existing opaque white
// background, exercising the final whole-group blend for every region:
//
//   red-only  (a=128):            -> (255,128,128)
//   green-only (a=64):            -> (191,223,191)
//   overlap rgba(128,64,0,a=128): -> ~(191,160,128)
// ---------------------------------------------------------------------------

void testNestedGroupOpacityOverOpaqueBackground()
{
    std::printf("testNestedGroupOpacityOverOpaqueBackground\n");
    auto bitmap = renderDocument(kNestedGroupsSvg, 0xffffffff);
    if(bitmap.isNull()) {
        ++g_failureCount;
        return;
    }

    expectPixel(bitmap, 2, 2, RGBA{ 255, 128, 128, 255 }, "red-only");
    expectPixel(bitmap, 10, 10, RGBA{ 191, 223, 191, 255 }, "green-only");
    expectPixel(bitmap, 6, 6, RGBA{ 191, 160, 128, 255 }, "nested overlap");
    expectPixel(bitmap, 1, 11, RGBA{ 255, 255, 255, 255 }, "background-only");
}

} // namespace

int main()
{
    testGroupOpacityOverOpaqueBackground();
    testNestedGroupOpacityTransparentBackdrop();
    testNestedGroupOpacityOverOpaqueBackground();

    std::printf("\n%d pixel checks, %d failures\n", g_checkCount, g_failureCount);
    return g_failureCount == 0 ? 0 : 1;
}
