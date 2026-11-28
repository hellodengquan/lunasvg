// Integration tests for the fill and stroke that end up on the canvas when a
// symbol is referenced more than once through <use>.
//
// The tests only look at rendered pixels: every case builds an SVG document,
// rasterizes it with Document::renderToBitmap() and checks the color of a few
// well-covered pixels. They therefore cover the whole pipeline (stylesheet
// cascade, presentation attributes, <use> expansion, currentColor resolution
// and the final paint).

#include <lunasvg.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

using namespace lunasvg;

namespace {

constexpr uint32_t Red = 0xffff0000;
constexpr uint32_t Green = 0xff00ff00;
constexpr uint32_t Blue = 0xff0000ff;
constexpr uint32_t Yellow = 0xffffff00;
constexpr uint32_t Cyan = 0xff00ffff;
constexpr uint32_t Navy = 0xff123456;
constexpr uint32_t Orange = 0xffff8800;
constexpr uint32_t Brown = 0xff804000;
constexpr uint32_t Steel = 0xff336699;

class TestCase {
public:
    TestCase(const char* name, const Bitmap& bitmap)
        : m_name(name), m_bitmap(bitmap)
    {}

    // Checks one pixel of the rendered document. Pixels are stored as
    // premultiplied ARGB32, which matches the 0xAARRGGBB constants above for
    // fully opaque colors.
    void expect(int x, int y, uint32_t expected, const char* what)
    {
        ++m_checks;
        auto actual = pixelAt(x, y);
        if(actual == expected)
            return;
        ++m_failures;
        std::fprintf(stderr, "FAIL %s: %s at (%d,%d): expected 0x%08x, got 0x%08x\n",
            m_name, what, x, y, expected, actual);
    }

    int checks() const { return m_checks; }
    int failures() const { return m_failures; }

private:
    uint32_t pixelAt(int x, int y) const
    {
        if(x < 0 || y < 0 || x >= m_bitmap.width() || y >= m_bitmap.height())
            return 0xdeadbeef;
        auto data = m_bitmap.data();
        if(data == nullptr)
            return 0xdeadbeef;
        return *reinterpret_cast<const uint32_t*>(data + y * m_bitmap.stride() + x * 4);
    }

    const char* m_name;
    const Bitmap& m_bitmap;
    int m_checks = 0;
    int m_failures = 0;
};

int g_checks = 0;
int g_failures = 0;

// Renders `svg` and hands the result to `body`. A parse or rasterization
// failure is reported once and the body is skipped, so the remaining tests
// still run.
void run(const char* name, const std::string& svg, void (*body)(TestCase&))
{
    auto document = Document::loadFromData(svg);
    if(!document) {
        ++g_failures;
        std::fprintf(stderr, "FAIL %s: document failed to parse\n", name);
        return;
    }

    auto bitmap = document->renderToBitmap();
    if(bitmap.isNull()) {
        ++g_failures;
        std::fprintf(stderr, "FAIL %s: document produced an empty bitmap\n", name);
        return;
    }

    TestCase testCase(name, bitmap);
    body(testCase);
    g_checks += testCase.checks();
    g_failures += testCase.failures();
}

// 1. Presentation attributes and stylesheet declarations inside a symbol are
//    resolved one property at a time by the CSS cascade. The winning
//    declaration must be the one that reaches the canvas.

// Presentation attributes lose against any stylesheet selector, while plain
// type, class, id and !important declarations rank in the usual order. The
// symbol is referenced twice so the cascade is exercised per reference.
void cascadeFill(TestCase& t)
{
    t.expect(2, 5, Red, "type+class rule beats fill attribute");
    t.expect(7, 5, Blue, "class rule beats fill attribute");
    t.expect(12, 5, Green, "id rule beats class rule");
    t.expect(17, 5, Navy, "later rule of equal weight wins");
    t.expect(22, 5, Orange, "!important beats id rule");
    t.expect(27, 5, Yellow, "bare fill attribute is kept");
    t.expect(32, 5, Red, "second reference, type+class rule");
    t.expect(37, 5, Blue, "second reference, class rule");
    t.expect(42, 5, Green, "second reference, id rule");
    t.expect(47, 5, Navy, "second reference, later rule");
    t.expect(52, 5, Orange, "second reference, !important");
    t.expect(57, 5, Yellow, "second reference, bare attribute");
}

// The same cascade ranking applies to strokes.
void cascadeStroke(TestCase& t)
{
    t.expect(4, 10, Red, "type rule applies");
    t.expect(28, 10, Blue, "class rule beats type rule");
    t.expect(52, 10, Green, "id rule beats class rule");
    t.expect(76, 10, Navy, "later rule of equal weight wins");
    t.expect(100, 10, Orange, "!important beats id rule");
    t.expect(124, 10, Red, "type rule beats stroke attribute");
}

// A stylesheet !important declaration outranks a normal inline style.
void cascadeInlineStyle(TestCase& t)
{
    t.expect(5, 5, Green, "!important beats inline style");
}

// fill and stroke are resolved independently: one may be won by a class rule,
// the other by an !important rule, on the same shape and in every reference.
void cascadePerProperty(TestCase& t)
{
    t.expect(5, 5, Red, "fill from class rule");
    t.expect(2, 5, Blue, "stroke from !important rule");
    t.expect(25, 5, Red, "second reference fill");
    t.expect(22, 5, Blue, "second reference stroke");
}

// 2. currentColor paints with the color inherited at the element that uses it.
//    Each <use> has its own color, so the same symbol gets different paints.

void currentColorFill(TestCase& t)
{
    t.expect(5, 5, Red, "first reference fill");
    t.expect(25, 5, Green, "second reference fill");
}

void currentColorStroke(TestCase& t)
{
    t.expect(5, 2, Red, "first reference stroke");
    t.expect(25, 2, Blue, "second reference stroke");
}

// fill and stroke currentColor both follow the inherited color.
void currentColorFillAndStroke(TestCase& t)
{
    t.expect(5, 5, Red, "first reference fill");
    t.expect(2, 5, Red, "first reference stroke");
    t.expect(25, 5, Blue, "second reference fill");
    t.expect(22, 5, Blue, "second reference stroke");
}

// The theme color may itself come from a stylesheet rule.
void currentColorFromStylesheet(TestCase& t)
{
    t.expect(5, 5, Red, "class themed first fill");
    t.expect(25, 5, Green, "class themed second fill");
}

// The color inherited through a nested <use> reaches the inner strokes, so a
// glyph that only declares currentColor is themed by the outer legend.
void nestedCurrentColor(TestCase& t)
{
    t.expect(2, 5, Red, "first reference inner stroke");
    t.expect(15, 5, Red, "first reference outer fill");
    t.expect(22, 5, Green, "second reference inner stroke");
    t.expect(35, 5, Green, "second reference outer fill");
}

// An inner <use> may override the inherited color for its own subtree.
void nestedColorOverride(TestCase& t)
{
    t.expect(2, 5, Green, "inner override stroke");
    t.expect(15, 5, Red, "outer theme fill");
    t.expect(22, 5, Green, "second inner override stroke");
    t.expect(35, 5, Blue, "second outer theme fill");
}

// A subtree that declares its own color paints with that color, while the
// surrounding symbol content keeps following the referencing theme.
void ownColorSubtree(TestCase& t)
{
    t.expect(5, 5, Red, "first themed fill");
    t.expect(15, 5, Brown, "first own-color fill");
    t.expect(11, 5, Brown, "first own-color stroke");
    t.expect(25, 5, Red, "first themed fill after subtree");
    t.expect(35, 5, Green, "second themed fill");
    t.expect(45, 5, Brown, "second own-color fill");
    t.expect(41, 5, Brown, "second own-color stroke");
    t.expect(55, 5, Green, "second themed fill after subtree");
}

// The same works when the subtree color is declared through a stylesheet.
void ownColorSubtreeFromStylesheet(TestCase& t)
{
    t.expect(5, 5, Red, "first themed fill");
    t.expect(15, 5, Brown, "first stylesheet-color fill");
    t.expect(25, 5, Green, "second themed fill");
    t.expect(35, 5, Brown, "second stylesheet-color fill");
}

// Hard-coded colors inside the symbol do not follow currentColor or the theme.
void fixedSymbolColors(TestCase& t)
{
    t.expect(5, 10, Steel, "first fixed fill");
    t.expect(11, 10, Brown, "first fixed stroke");
    t.expect(25, 10, Steel, "second fixed fill");
    t.expect(31, 10, Brown, "second fixed stroke");
}

// Within one element a themed fill and a fixed stroke stay independent, and
// each reference keeps its own themed fill.
void themedFillWithFixedStroke(TestCase& t)
{
    t.expect(5, 5, Red, "first themed fill");
    t.expect(2, 5, Brown, "first fixed stroke");
    t.expect(25, 5, Green, "second themed fill");
    t.expect(22, 5, Brown, "second fixed stroke");
}

// A referenced symbol with no paint of its own takes fill and stroke from the
// <use> element, and each reference keeps its own pair.
void inheritedPaintFromUse(TestCase& t)
{
    t.expect(10, 10, Red, "first fill from use");
    t.expect(2, 10, Blue, "first stroke from use");
    t.expect(40, 10, Green, "second fill from use");
    t.expect(32, 10, Yellow, "second stroke from use");
}

// The referencing <use> may itself be styled, and its paint flows into a
// symbol that declares currentColor.
void themedPaintFromUseClass(TestCase& t)
{
    t.expect(5, 5, Red, "first class themed fill");
    t.expect(5, 2, Blue, "first class themed stroke");
    t.expect(25, 5, Green, "second class themed fill");
    t.expect(25, 2, Cyan, "second class themed stroke");
}

// A symbol's own presentation attribute outranks the paint supplied by <use>.
void symbolAttributeBeatsUse(TestCase& t)
{
    t.expect(5, 5, Blue, "first reference keeps symbol fill");
    t.expect(25, 5, Blue, "second reference keeps symbol fill");
}

} // namespace

int main()
{
    run("cascade-fill", R"SVG(
<svg xmlns="http://www.w3.org/2000/svg" width="60" height="10">
<style>
rect.typerule { fill: #ff0000; }
.cls { fill: #0000ff; }
#ident { fill: #00ff00; }
.dup { fill: #00ff00; }
.dup { fill: #123456; }
.hot { fill: #ff8800 !important; }
</style>
<defs><symbol id="s" viewBox="0 0 30 10">
<rect x="0" width="5" height="10" class="typerule" fill="#ffff00"/>
<rect x="5" width="5" height="10" class="cls" fill="#ffff00"/>
<rect x="10" width="5" height="10" id="ident" class="cls"/>
<rect x="15" width="5" height="10" class="dup"/>
<rect x="20" width="5" height="10" class="hot"/>
<rect x="25" width="5" height="10" fill="#ffff00"/>
</symbol></defs>
<use href="#s" width="30" height="10"/>
<use href="#s" x="30" width="30" height="10"/>
</svg>)SVG", cascadeFill);

    run("cascade-stroke", R"SVG(
<svg xmlns="http://www.w3.org/2000/svg" width="140" height="20">
<style>
rect { stroke: #ff0000; }
.cls { stroke: #0000ff; }
#ident { stroke: #00ff00; }
.dup { stroke: #00ff00; }
.dup { stroke: #123456; }
.hot { stroke: #ff8800 !important; }
#hotid { stroke: #00ff00; }
</style>
<defs><symbol id="s" viewBox="0 0 140 20">
<rect x="4" y="4" width="12" height="12" fill="none" stroke-width="6"/>
<rect x="28" y="4" width="12" height="12" fill="none" class="cls" stroke-width="6"/>
<rect x="52" y="4" width="12" height="12" fill="none" id="ident" class="cls" stroke-width="6"/>
<rect x="76" y="4" width="12" height="12" fill="none" class="dup" stroke-width="6"/>
<rect x="100" y="4" width="12" height="12" fill="none" id="hotid" class="hot" stroke-width="6"/>
<rect x="124" y="4" width="12" height="12" fill="none" stroke="#ffff00" stroke-width="6"/>
</symbol></defs>
<use href="#s" width="140" height="20"/>
</svg>)SVG", cascadeStroke);

    run("cascade-inline-style", R"SVG(
<svg xmlns="http://www.w3.org/2000/svg" width="10" height="10">
<style>.paint { fill: #00ff00 !important; }</style>
<defs><symbol id="s" viewBox="0 0 10 10"><rect class="paint" width="10" height="10" style="fill:#ff0000"/></symbol></defs>
<use href="#s" width="10" height="10"/>
</svg>)SVG", cascadeInlineStyle);

    run("cascade-per-property", R"SVG(
<svg xmlns="http://www.w3.org/2000/svg" width="40" height="10">
<style>
.themed { fill: #ff0000; stroke: #0000ff !important; }
</style>
<defs><symbol id="s" viewBox="0 0 10 10">
<rect x="2" y="2" width="6" height="6" class="themed" stroke-width="2"/>
</symbol></defs>
<use href="#s" width="10" height="10" fill="#00ff00"/>
<use href="#s" x="20" width="10" height="10" fill="#ffff00"/>
</svg>)SVG", cascadePerProperty);

    run("current-color-fill", R"SVG(
<svg xmlns="http://www.w3.org/2000/svg" width="40" height="10">
<defs><symbol id="s" viewBox="0 0 10 10"><rect width="10" height="10" fill="currentColor"/></symbol></defs>
<use href="#s" width="10" height="10" color="#ff0000"/>
<use href="#s" x="20" width="10" height="10" color="#00ff00"/>
</svg>)SVG", currentColorFill);

    run("current-color-stroke", R"SVG(
<svg xmlns="http://www.w3.org/2000/svg" width="40" height="10">
<defs><symbol id="s" viewBox="0 0 10 10"><rect x="2" y="2" width="6" height="6" fill="none" stroke="currentColor" stroke-width="4"/></symbol></defs>
<use href="#s" width="10" height="10" color="#ff0000"/>
<use href="#s" x="20" width="10" height="10" color="#0000ff"/>
</svg>)SVG", currentColorStroke);

    run("current-color-fill-and-stroke", R"SVG(
<svg xmlns="http://www.w3.org/2000/svg" width="40" height="10">
<defs><symbol id="s" viewBox="0 0 10 10"><rect x="2" y="2" width="6" height="6" fill="currentColor" stroke="currentColor" stroke-width="2"/></symbol></defs>
<use href="#s" width="10" height="10" color="#ff0000"/>
<use href="#s" x="20" width="10" height="10" color="#0000ff"/>
</svg>)SVG", currentColorFillAndStroke);

    run("current-color-from-stylesheet", R"SVG(
<svg xmlns="http://www.w3.org/2000/svg" width="40" height="10">
<style>.first { color: #ff0000; } .second { color: #00ff00; }</style>
<defs><symbol id="s" viewBox="0 0 10 10"><rect width="10" height="10" fill="currentColor"/></symbol></defs>
<use href="#s" class="first" width="10" height="10"/>
<use href="#s" class="second" x="20" width="10" height="10"/>
</svg>)SVG", currentColorFromStylesheet);

    run("nested-current-color", R"SVG(
<svg xmlns="http://www.w3.org/2000/svg" width="40" height="10">
<defs>
<symbol id="leaf" viewBox="0 0 10 10">
<rect x="2" y="2" width="6" height="6" fill="none" stroke="currentColor" stroke-width="2"/>
</symbol>
<symbol id="root" viewBox="0 0 20 10">
<use href="#leaf" width="10" height="10"/>
<rect x="10" y="0" width="10" height="10" fill="currentColor"/>
</symbol>
</defs>
<use href="#root" width="20" height="10" color="#ff0000"/>
<use href="#root" x="20" width="20" height="10" color="#00ff00"/>
</svg>)SVG", nestedCurrentColor);

    run("nested-color-override", R"SVG(
<svg xmlns="http://www.w3.org/2000/svg" width="40" height="10">
<defs>
<symbol id="leaf" viewBox="0 0 10 10">
<rect x="2" y="2" width="6" height="6" fill="none" stroke="currentColor" stroke-width="2"/>
</symbol>
<symbol id="outer" viewBox="0 0 20 10">
<use href="#leaf" width="10" height="10" color="#00ff00"/>
<rect x="10" y="0" width="10" height="10" fill="currentColor"/>
</symbol>
</defs>
<use href="#outer" width="20" height="10" color="#ff0000"/>
<use href="#outer" x="20" width="20" height="10" color="#0000ff"/>
</svg>)SVG", nestedColorOverride);

    run("own-color-subtree", R"SVG(
<svg xmlns="http://www.w3.org/2000/svg" width="60" height="10">
<defs><symbol id="s" viewBox="0 0 30 10">
<rect x="0" y="0" width="10" height="10" fill="currentColor"/>
<g color="#804000">
<rect x="10" y="0" width="10" height="10" fill="currentColor"/>
<rect x="11" y="1" width="8" height="8" fill="none" stroke="currentColor" stroke-width="2"/>
</g>
<rect x="20" y="0" width="10" height="10" fill="currentColor"/>
</symbol></defs>
<use href="#s" width="30" height="10" color="#ff0000"/>
<use href="#s" x="30" width="30" height="10" color="#00ff00"/>
</svg>)SVG", ownColorSubtree);

    run("own-color-subtree-from-stylesheet", R"SVG(
<svg xmlns="http://www.w3.org/2000/svg" width="40" height="10">
<style>#tint { color: #804000; } .tint { fill: currentColor; }</style>
<defs><symbol id="s" viewBox="0 0 20 10">
<rect x="0" width="10" height="10" fill="currentColor"/>
<g id="tint"><rect x="10" width="10" height="10" class="tint"/></g>
</symbol></defs>
<use href="#s" width="20" height="10" color="#ff0000"/>
<use href="#s" x="20" width="20" height="10" color="#00ff00"/>
</svg>)SVG", ownColorSubtreeFromStylesheet);

    run("fixed-symbol-colors", R"SVG(
<svg xmlns="http://www.w3.org/2000/svg" width="40" height="20">
<defs><symbol id="icon" viewBox="0 0 20 20">
<rect x="0" y="0" width="10" height="20" fill="#336699"/>
<rect x="10" y="0" width="10" height="20" fill="none" stroke="#804000" stroke-width="4"/>
</symbol></defs>
<use href="#icon" width="20" height="20" color="#ff0000"/>
<use href="#icon" x="20" width="20" height="20" color="#00ff00"/>
</svg>)SVG", fixedSymbolColors);

    run("themed-fill-with-fixed-stroke", R"SVG(
<svg xmlns="http://www.w3.org/2000/svg" width="40" height="10">
<defs><symbol id="s" viewBox="0 0 10 10">
<rect x="2" y="2" width="6" height="6" fill="currentColor" stroke="#804000" stroke-width="2"/>
</symbol></defs>
<use href="#s" width="10" height="10" color="#ff0000"/>
<use href="#s" x="20" width="10" height="10" color="#00ff00"/>
</svg>)SVG", themedFillWithFixedStroke);

    run("inherited-paint-from-use", R"SVG(
<svg xmlns="http://www.w3.org/2000/svg" width="60" height="20">
<defs><symbol id="plain" viewBox="0 0 20 20"><rect x="2" y="2" width="16" height="16"/></symbol></defs>
<use href="#plain" width="20" height="20" fill="#ff0000" stroke="#0000ff" stroke-width="4"/>
<use href="#plain" x="30" width="20" height="20" fill="#00ff00" stroke="#ffff00" stroke-width="4"/>
</svg>)SVG", inheritedPaintFromUse);

    run("themed-paint-from-use-class", R"SVG(
<svg xmlns="http://www.w3.org/2000/svg" width="40" height="10">
<style>.paint { fill: #ff0000; } .edge { stroke: #0000ff; } .paint2 { fill: #00ff00; } .edge2 { stroke: #00ffff; }</style>
<defs><symbol id="plain" viewBox="0 0 10 10"><rect x="2" y="2" width="6" height="6"/></symbol></defs>
<use href="#plain" class="paint edge" width="10" height="10" stroke-width="4"/>
<use href="#plain" class="paint2 edge2" x="20" width="10" height="10" stroke-width="4"/>
</svg>)SVG", themedPaintFromUseClass);

    run("symbol-attribute-beats-use", R"SVG(
<svg xmlns="http://www.w3.org/2000/svg" width="40" height="10">
<defs><symbol id="s" viewBox="0 0 10 10" fill="#0000ff"><rect x="2" y="2" width="6" height="6"/></symbol></defs>
<use href="#s" width="10" height="10" fill="#ff0000"/>
<use href="#s" x="20" width="10" height="10" fill="#00ff00"/>
</svg>)SVG", symbolAttributeBeatsUse);

    if(g_failures != 0) {
        std::fprintf(stderr, "%d of %d checks failed\n", g_failures, g_checks);
        return EXIT_FAILURE;
    }

    std::printf("all %d checks passed\n", g_checks);
    return EXIT_SUCCESS;
}
