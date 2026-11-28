// SPDX-License-Identifier: MIT
//
// Integration tests for vertex markers on SVG geometry (path/polyline/polygon).
//
// These tests are end-to-end: they load SVG documents through the public
// lunasvg API, rasterize them with the software rasterizer and inspect the
// produced pixels. No private headers are included, so the tests exercise the
// exact behaviour a map editor would observe.
//
// Two behaviours are covered:
//
//   1. Marker orientation.  An arrowhead marker carries three coloured probe
//      dots (tail, tip and a dot placed inside the arrow's notch) at known
//      positions in marker space.  The tail->tip vector recovers the marker's
//      rotation, and the signed cross product of that vector with the notch
//      vector recovers which side of the travel direction the notch sits on.
//      Adding a mirror transform must flip that cross product.
//
//   2. Bounding-box coverage.  A geometry element reports its painted bounding
//      box through Element::getGlobalBoundingBox().  Everything the element
//      actually paints -- including the marker bodies -- must lie inside that
//      box (an overshoot of at most a couple of pixels of antialiasing is
//      tolerated).  The box is allowed to be conservative.
//
// The expected angles were cross-checked against an independent SVG user agent
// (Blink) rendering of the same documents.

#include "lunasvg.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <sstream>
#include <string>

namespace {

constexpr int kCanvas = 640;
constexpr double kAngleTolerance = 2.5;   // degrees
constexpr double kCoverageSlack = 1.5;    // pixels of antialiasing tolerance

struct Color {
    int r, g, b;
};

// Probe dot colours used inside the marker definitions.
constexpr Color kBackDot = {0, 0, 255};
constexpr Color kTipDot = {255, 0, 0};
constexpr Color kNotchDot = {0, 255, 0};

struct Cluster {
    bool found = false;
    double x = 0.0;
    double y = 0.0;
    long count = 0;
};

struct InkBox {
    bool any = false;
    int left = 0;
    int top = 0;
    int right = -1;
    int bottom = -1;
};

// Bitmaps handed out by lunasvg are premultiplied ARGB32.  Undo the
// premultiplication so colours can be compared against the values written in
// the SVG source.
void unpremultiply(uint32_t pixel, int& r, int& g, int& b, int& a)
{
    a = static_cast<int>((pixel >> 24) & 0xff);
    r = static_cast<int>((pixel >> 16) & 0xff);
    g = static_cast<int>((pixel >> 8) & 0xff);
    b = static_cast<int>(pixel & 0xff);
    if(a > 0) {
        r = std::min(255, (r * 255 + a / 2) / a);
        g = std::min(255, (g * 255 + a / 2) / a);
        b = std::min(255, (b * 255 + a / 2) / a);
    }
}

uint32_t dataAt(const lunasvg::Bitmap& bitmap, int x, int y)
{
    const uint8_t* row = bitmap.data() + static_cast<size_t>(y) * bitmap.stride();
    return reinterpret_cast<const uint32_t*>(row)[x];
}

// Alpha-weighted centroid of every pixel close enough to the requested colour.
// Fully transparent pixels are ignored; the alpha threshold keeps antialiased
// fringes from dragging the centroid around.
Cluster findCluster(const lunasvg::Bitmap& bitmap, Color color, int tolerance = 70)
{
    Cluster cluster;
    const long toleranceSquared = static_cast<long>(tolerance) * tolerance;
    double sumX = 0.0;
    double sumY = 0.0;
    long count = 0;
    for(int y = 0; y < bitmap.height(); ++y) {
        for(int x = 0; x < bitmap.width(); ++x) {
            int r, g, b, a;
            unpremultiply(dataAt(bitmap, x, y), r, g, b, a);
            if(a < 200)
                continue;
            const long dr = r - color.r;
            const long dg = g - color.g;
            const long db = b - color.b;
            if(dr * dr + dg * dg + db * db <= toleranceSquared) {
                sumX += x;
                sumY += y;
                ++count;
            }
        }
    }

    if(count > 0) {
        cluster.found = true;
        cluster.x = sumX / count;
        cluster.y = sumY / count;
        cluster.count = count;
    }

    return cluster;
}

InkBox findInkBox(const lunasvg::Bitmap& bitmap)
{
    InkBox box;
    int left = 1 << 30;
    int top = 1 << 30;
    int right = -1;
    int bottom = -1;
    for(int y = 0; y < bitmap.height(); ++y) {
        for(int x = 0; x < bitmap.width(); ++x) {
            int r, g, b, a;
            unpremultiply(dataAt(bitmap, x, y), r, g, b, a);
            if(a == 0)
                continue;
            left = std::min(left, x);
            top = std::min(top, y);
            right = std::max(right, x);
            bottom = std::max(bottom, y);
        }
    }

    if(right >= 0) {
        box.any = true;
        box.left = left;
        box.top = top;
        box.right = right;
        box.bottom = bottom;
    }

    return box;
}

std::unique_ptr<lunasvg::Document> load(const std::string& svg)
{
    return lunasvg::Document::loadFromData(svg);
}

bool rasterize(const std::string& svg, lunasvg::Bitmap& bitmap)
{
    auto document = load(svg);
    if(!document)
        return false;
    bitmap = lunasvg::Bitmap(kCanvas, kCanvas);
    if(bitmap.isNull())
        return false;
    bitmap.clear(0);
    document->render(bitmap, lunasvg::Matrix());
    return true;
}

double normalizeDegrees(double angle)
{
    while(angle <= -180.0) angle += 360.0;
    while(angle > 180.0) angle -= 360.0;
    return angle;
}

// A map-editor arrowhead.  The grey body has a V-shaped notch cut into its
// upper edge, and three coloured dots mark points fixed in marker space (before
// orient and refX/refY are applied):
//
//   marker space, viewBox 0 0 40 20, refX/refY = (0,10)
//
//     y=6   +-----------+              body top edge (notch dips to y=11)
//           |  (18,8)   |
//     back  (3,10)      |        tip  (35,10)
//           |           |               |
//     y=16  +--------------------------------
//           x=0         x=18             x=40
//
// The back dot sits on the reference point, the tip dot near the point, and the
// notch dot sits inside the notch cavity, two units above the centre line.  The
// tail->tip vector gives the rotation; the notch dot breaks the arrow's
// left/right symmetry so a mirror can be detected.
std::string markerDefinition(const char* id, const char* orient)
{
    std::ostringstream definition;
    definition
        << "<marker id='" << id << "'"
        << " viewBox='0 0 40 20'"
        << " refX='0' refY='10'"
        << " markerWidth='40' markerHeight='40'"
        << " markerUnits='userSpaceOnUse'"
        << " orient='" << orient << "'"
        << " overflow='visible'>"
        << "<path d='M0 6 L12 6 L18 11 L24 6 L40 10 L24 16 L0 16 Z' fill='#808080'/>"
        << "<circle cx='3' cy='10' r='2.5' fill='#0000ff'/>"
        << "<circle cx='35' cy='10' r='2.5' fill='#ff0000'/>"
        << "<circle cx='18' cy='8' r='2' fill='#00ff00'/>"
        << "</marker>";
    return definition.str();
}

// Builds a document with the auto-oriented and auto-start-reverse arrowheads,
// then drops `shape` (a complete element/group) inside a transformed group.
std::string orientationDocument(const std::string& shape, const std::string& transform)
{
    std::ostringstream svg;
    svg
        << "<svg xmlns='http://www.w3.org/2000/svg'"
        << " width='" << kCanvas << "' height='" << kCanvas << "'"
        << " viewBox='0 0 " << kCanvas << " " << kCanvas << "'>"
        << "<defs>"
        << markerDefinition("auto", "auto")
        << markerDefinition("reverse", "auto-start-reverse")
        << "</defs>"
        << "<g transform='" << transform << "'>"
        << shape
        << "</g>"
        << "</svg>";
    return svg.str();
}

std::string pathShape(const std::string& data, const std::string& markerProperties)
{
    std::ostringstream shape;
    shape
        << "<path id='shape' d='" << data << "'"
        << " fill='none' stroke='none' " << markerProperties
        << "/>";
    return shape.str();
}

struct Orientation {
    bool valid = false;
    double angle = 0.0;   // degrees, screen coordinates (y grows down)
    int notchSide = 0;    // +1 or -1: side of travel the notch lies on
};

Orientation measureOrientation(const std::string& svg)
{
    Orientation orientation;
    lunasvg::Bitmap bitmap;
    if(!rasterize(svg, bitmap))
        return orientation;

    const auto tail = findCluster(bitmap, kBackDot);
    const auto tip = findCluster(bitmap, kTipDot);
    const auto notch = findCluster(bitmap, kNotchDot);
    if(!tail.found || !tip.found || !notch.found)
        return orientation;

    const double dx = tip.x - tail.x;
    const double dy = tip.y - tail.y;
    constexpr double kRadiansToDegrees = 57.29577951308232;
    orientation.angle = normalizeDegrees(std::atan2(dy, dx) * kRadiansToDegrees);

    // Signed area of the triangle (tail, tip, notch) tells us on which side of
    // the travel direction the notch sits.  A mirroring transform flips it.
    const double cross = dx * (notch.y - tail.y) - dy * (notch.x - tail.x);
    orientation.notchSide = cross > 0.0 ? 1 : -1;
    orientation.valid = true;
    return orientation;
}

int gFailures = 0;
int gChecks = 0;

void report(bool passed, const std::string& name, const std::string& detail)
{
    if(passed) {
        std::printf("PASS  %-38s %s\n", name.c_str(), detail.c_str());
    } else {
        std::printf("FAIL  %-38s %s\n", name.c_str(), detail.c_str());
        ++gFailures;
    }
}

void checkOrientation(const std::string& name, const std::string& svg,
                      double expectedAngle, int expectedNotchSide)
{
    ++gChecks;
    const auto orientation = measureOrientation(svg);
    if(!orientation.valid) {
        report(false, name, "could not locate marker probe dots");
        return;
    }

    const double angleError = std::fabs(normalizeDegrees(orientation.angle - expectedAngle));
    std::ostringstream detail;
    detail << "angle=" << orientation.angle << " (expected " << expectedAngle << ")"
           << " notchSide=" << orientation.notchSide;
    if(expectedNotchSide != 0)
        detail << " (expected " << expectedNotchSide << ")";

    const bool angleOk = angleError <= kAngleTolerance;
    const bool notchOk = expectedNotchSide == 0 || orientation.notchSide == expectedNotchSide;
    report(angleOk && notchOk, name, detail.str());
}

// Builds a document with a marker on both ends of a horizontal segment.  The
// marker body points along +x, so the arrowheads line up with the segment.
std::string arrowDocument(const std::string& markerAttributes,
                          const std::string& markerBody,
                          const std::string& transform,
                          float lineWidth)
{
    std::ostringstream svg;
    svg
        << "<svg xmlns='http://www.w3.org/2000/svg'"
        << " width='" << kCanvas << "' height='" << kCanvas << "'"
        << " viewBox='0 0 " << kCanvas << " " << kCanvas << "'>"
        << "<defs><marker id='m' " << markerAttributes
        << " orient='auto' overflow='visible'>" << markerBody << "</marker></defs>"
        << "<g transform='" << transform << "'>"
        << "<path id='shape' d='M-100 0 L100 0' fill='none' stroke='none'"
        << " stroke-width='" << lineWidth << "'"
        << " marker-start='url(#m)' marker-end='url(#m)'/>"
        << "</g>"
        << "</svg>";
    return svg.str();
}

// Asserts that the element's reported global bounding box covers every painted
// pixel, allowing a little antialiasing slack.  The reported box may be larger
// than the painted ink (it is allowed to be conservative).
void checkBoxCoversInk(const std::string& name, const std::string& svg)
{
    ++gChecks;
    auto document = load(svg);
    if(!document) {
        report(false, name, "document did not parse");
        return;
    }

    const auto element = document->getElementById("shape");
    if(element.isNull()) {
        report(false, name, "shape element missing");
        return;
    }

    const auto box = element.getGlobalBoundingBox();

    lunasvg::Bitmap bitmap(kCanvas, kCanvas);
    bitmap.clear(0);
    document->render(bitmap, lunasvg::Matrix());
    const auto ink = findInkBox(bitmap);
    if(!ink.any) {
        report(false, name, "nothing was painted");
        return;
    }

    // If the paint touches the canvas border the test cannot distinguish a real
    // overflow from canvas clipping, so treat it as inconclusive-failure.
    const bool clipped = ink.left <= 1 || ink.top <= 1
        || ink.right >= kCanvas - 2 || ink.bottom >= kCanvas - 2;

    const double right = static_cast<double>(box.x) + box.w;
    const double bottom = static_cast<double>(box.y) + box.h;
    double overshoot = 0.0;
    overshoot = std::max(overshoot, static_cast<double>(box.x) - ink.left);
    overshoot = std::max(overshoot, static_cast<double>(box.y) - ink.top);
    overshoot = std::max(overshoot, (ink.right + 1.0) - right);
    overshoot = std::max(overshoot, (ink.bottom + 1.0) - bottom);

    std::ostringstream detail;
    detail << "box=(" << box.x << "," << box.y << "," << box.w << "," << box.h
           << ") ink=[" << ink.left << "," << ink.top << ".." << ink.right << ","
           << ink.bottom << "] overshoot=" << overshoot;
    if(clipped)
        detail << " (paint reached the canvas edge)";

    report(!clipped && overshoot <= kCoverageSlack, name, detail.str());
}

void testOpenSubpathOrientation()
{
    // An open subpath is oriented along the travel direction.
    checkOrientation("open subpath / marker-start",
        orientationDocument(pathShape("M-100 0 L100 0", "marker-start='url(#auto)'"),
            "translate(320 320)"), 0.0, -1);
    checkOrientation("open subpath / marker-end",
        orientationDocument(pathShape("M-100 0 L100 0", "marker-end='url(#auto)'"),
            "translate(320 320)"), 0.0, -1);
    checkOrientation("open subpath / marker-end diagonal",
        orientationDocument(pathShape("M-100 100 L100 -100", "marker-end='url(#auto)'"),
            "translate(320 320)"), -45.0, -1);

    // The middle vertex uses the bisector between the incoming and outgoing
    // segments.
    checkOrientation("open subpath / marker-mid bisector",
        orientationDocument(pathShape("M-80 0 L0 0 L0 80", "marker-mid='url(#auto)'"),
            "translate(320 320)"), 45.0, -1);

    // auto-start-reverse flips only marker-start.
    checkOrientation("open subpath / auto-start-reverse",
        orientationDocument(pathShape("M-100 0 L100 0", "marker-start='url(#reverse)'"),
            "translate(320 320)"), 180.0, -1);
}

void testLayerTransformOrientation()
{
    // A rotation on the layer rotates the arrow together with the route.
    checkOrientation("layer rotate / marker-end",
        orientationDocument(pathShape("M-100 0 L100 0", "marker-end='url(#auto)'"),
            "translate(320 320) rotate(30)"), 30.0, -1);
    checkOrientation("layer rotate 90 / marker-end",
        orientationDocument(pathShape("M-100 0 L100 0", "marker-end='url(#auto)'"),
            "translate(320 320) rotate(90)"), 90.0, -1);

    // A mirror transform must also mirror the notch (the arrow is chiral).
    checkOrientation("layer mirror-x / marker-end",
        orientationDocument(pathShape("M-100 0 L100 0", "marker-end='url(#auto)'"),
            "translate(320 320) scale(-1 1)"), 180.0, 1);
    checkOrientation("layer mirror-y / marker-end",
        orientationDocument(pathShape("M-100 0 L100 0", "marker-end='url(#auto)'"),
            "translate(320 320) scale(1 -1)"), 0.0, 1);
}

void testClosedSubpathOrientation()
{
    // For a closed subpath the first vertex is shared by the closing segment and
    // the first segment; marker-start, marker-mid and marker-end at that vertex
    // use the bisector of those two directions, exactly like any other join.
    const std::string square = "M-60 -60 L60 -60 L60 60 L-60 60 Z";
    checkOrientation("closed square / marker-start at join",
        orientationDocument(pathShape(square, "marker-start='url(#auto)'"),
            "translate(320 320)"), -45.0, -1);
    checkOrientation("closed square / marker-end at join",
        orientationDocument(pathShape(square, "marker-end='url(#auto)'"),
            "translate(320 320)"), -45.0, -1);
    // Mirroring a closed subpath flips the join arrow's notch too.
    checkOrientation("closed square / mirrored join",
        orientationDocument(pathShape(square, "marker-start='url(#auto)'"),
            "translate(320 320) scale(-1 1)"), -135.0, 1);

    checkOrientation("closed triangle / marker-start at join",
        orientationDocument(pathShape("M-60 0 L60 0 L0 -60 Z", "marker-start='url(#auto)'"),
            "translate(320 320)"), 67.5, -1);
    checkOrientation("closed triangle / marker-end at join",
        orientationDocument(pathShape("M-60 0 L60 0 L0 -60 Z", "marker-end='url(#auto)'"),
            "translate(320 320)"), 67.5, -1);

    // A polygon has no explicit closing segment in its path data but behaves as
    // a closed subpath: marker-start lands on the shared first vertex, sideways
    // to the bisector of the closing and opening edges.  Only marker-start is
    // set here so the two coincident markers do not overlap.
    const std::string polygon =
        "<polygon id='shape' points='-60,0 60,0 0,-60' fill='none' stroke='none' "
        "marker-start='url(#auto)'/>";
    checkOrientation("polygon / marker-start at join",
        orientationDocument(polygon, "translate(320 320)"), 67.5, -1);
    checkOrientation("closed square / marker-end rotated layer",
        orientationDocument(pathShape(square, "marker-end='url(#auto)'"),
            "translate(320 320) rotate(90)"), 45.0, -1);

    // A single path can mix an open subpath and a closed one.  marker-end marks
    // the end of the whole path (the shared vertex of the closed subpath), while
    // the open subpath keeps its own start marker.  This is the "route drawn as
    // several SVG paths, with arrows also at joints" case from a map editor.
    checkOrientation("mixed open+closed / marker-start on open subpath",
        orientationDocument(
            pathShape("M-260 0 L-120 0 M40 0 L120 0 L40 -80 Z", "marker-start='url(#auto)'"),
            "translate(320 320)"), 0.0, -1);
    checkOrientation("mixed open+closed / marker-end on closed subpath",
        orientationDocument(
            pathShape("M-260 0 L-120 0 M40 0 L120 0 L40 -80 Z", "marker-end='url(#auto)'"),
            "translate(320 320)"), 45.0, -1);
}

void testBoundingBoxIncludesFilledArrow()
{
    // Filled arrowheads scale with stroke-width through markerUnits="strokeWidth".
    const std::string attributes =
        "viewBox='0 0 10 10' refX='0' refY='5' markerWidth='6' markerHeight='6' "
        "markerUnits='strokeWidth'";
    const std::string body = "<path d='M0 0 L10 5 L0 10 Z' fill='red'/>";

    for(float lineWidth : {1.0f, 4.0f, 12.0f}) {
        std::ostringstream name;
        name << "bbox / filled arrow stroke-width=" << lineWidth;
        checkBoxCoversInk(name.str(),
            arrowDocument(attributes, body, "translate(320 320)", lineWidth));
    }
}

void testBoundingBoxIncludesStrokedArrow()
{
    // A stroked arrow body has a painted extent larger than its fill, and a
    // non-uniform marker viewport (preserveAspectRatio="none") stretches the
    // stroke unevenly.  The reported bounds must still cover all of it.
    const std::string body =
        "<path d='M0 0 L20 5 L0 10' fill='none' stroke='red' stroke-width='4'/>";

    const std::string nonUniformStrokeUnits =
        "viewBox='0 0 20 10' preserveAspectRatio='none' refX='20' refY='5' "
        "markerWidth='1' markerHeight='16' markerUnits='strokeWidth'";
    for(float lineWidth : {2.0f, 8.0f, 16.0f}) {
        std::ostringstream name;
        name << "bbox / stretched arrow stroke-width=" << lineWidth;
        checkBoxCoversInk(name.str(),
            arrowDocument(nonUniformStrokeUnits, body, "translate(320 320)", lineWidth));
    }

    const std::string nonUniformUserSpace =
        "viewBox='0 0 20 10' preserveAspectRatio='none' refX='20' refY='5' "
        "markerWidth='1' markerHeight='16' markerUnits='userSpaceOnUse'";
    // Here markerUnits is userSpaceOnUse, so the line width does not scale the
    // marker; a heavier marker stroke makes the outline stick out further.
    const std::string heavierBody =
        "<path d='M0 0 L20 5 L0 10' fill='none' stroke='red' stroke-width='12'/>";
    for(float lineWidth : {1.0f, 8.0f}) {
        std::ostringstream name;
        name << "bbox / userSpace arrow stroke-width=" << lineWidth;
        checkBoxCoversInk(name.str(),
            arrowDocument(nonUniformUserSpace, heavierBody, "translate(320 320)", lineWidth));
    }
}

void testBoundingBoxIncludesMiterSpike()
{
    // A miter join produces a long spike that can extend far beyond the arrow
    // body; it must be covered too.
    const std::string attributes =
        "viewBox='0 0 20 10' preserveAspectRatio='none' refX='20' refY='5' "
        "markerWidth='1' markerHeight='16' markerUnits='userSpaceOnUse'";
    const std::string body =
        "<path d='M0 0 L20 5 L0 10' fill='none' stroke='red' stroke-width='5' "
        "stroke-miterlimit='30'/>";
    for(float lineWidth : {1.0f, 6.0f}) {
        std::ostringstream name;
        name << "bbox / miter spike stroke-width=" << lineWidth;
        checkBoxCoversInk(name.str(),
            arrowDocument(attributes, body, "translate(320 320)", lineWidth));
    }
}

void testBoundingBoxWithReferencePointOffsets()
{
    // The reference point (refX/refY) shifts the arrow away from the vertex, so
    // the painted outline can extend well past the route itself.  The reported
    // box must follow the shifted arrow, not just the route endpoints.
    const std::string body = "<path d='M0 0 L10 5 L0 10 Z' fill='red'/>";

    const struct {
        const char* name;
        const char* attributes;
    } cases[] = {
        {"refX past tip", "viewBox='0 0 10 10' refX='20' refY='5' markerWidth='6' markerHeight='6' markerUnits='strokeWidth'"},
        {"refX before tail", "viewBox='0 0 10 10' refX='-20' refY='5' markerWidth='6' markerHeight='6' markerUnits='strokeWidth'"},
        {"refY above", "viewBox='0 0 10 10' refX='0' refY='-30' markerWidth='6' markerHeight='6' markerUnits='strokeWidth'"},
        {"refY below", "viewBox='0 0 10 10' refX='0' refY='40' markerWidth='6' markerHeight='6' markerUnits='strokeWidth'"},
    };

    for(const auto& item : cases)
        checkBoxCoversInk(std::string("bbox / ") + item.name,
            arrowDocument(item.attributes, body, "translate(320 320)", 4.0f));
}

void testBoundingBoxIncludesTransformedArrow()
{
    // Non-uniform layer transforms distort a stroked arrow body; the reported
    // bounds live in global space and must account for that.
    const std::string attributes =
        "viewBox='0 0 10 10' refX='0' refY='5' markerWidth='6' markerHeight='6' "
        "markerUnits='strokeWidth'";
    const std::string body =
        "<path d='M0 0 L10 5 L0 10' fill='none' stroke='red' stroke-width='4'/>";

    for(float lineWidth : {4.0f, 8.0f, 12.0f}) {
        std::ostringstream name;
        name << "bbox / layer scale(1.4,0.7) stroke-width=" << lineWidth;
        checkBoxCoversInk(name.str(),
            arrowDocument(attributes, body, "translate(320 320) scale(1.4 0.7)", lineWidth));
    }
    checkBoxCoversInk("bbox / layer skewX(30)",
        arrowDocument(attributes, body, "translate(320 320) skewX(30)", 8.0f));
}

} // namespace

int main()
{
    testOpenSubpathOrientation();
    testLayerTransformOrientation();
    testClosedSubpathOrientation();
    testBoundingBoxIncludesFilledArrow();
    testBoundingBoxIncludesStrokedArrow();
    testBoundingBoxIncludesMiterSpike();
    testBoundingBoxWithReferencePointOffsets();
    testBoundingBoxIncludesTransformedArrow();

    std::printf("\n%d checks, %d failure(s)\n", gChecks, gFailures);
    return gFailures == 0 ? 0 : 1;
}
