/*
 * Baseline positioning tests for SVG text (<text>/<tspan>).
 *
 * The library does not expose text fragments through its public API, so the
 * position of every glyph relative to the current text baseline is observed
 * the same way a user sees it: by rasterizing the document and locating the
 * inked rows inside a column. Each segment is placed at an explicit `x`, so
 * the column under test never depends on glyph advances or font metrics.
 *
 * Conventions used below:
 *   - SVG y grows downward, so a positive `baseline-shift` (super, %, em,
 *     explicit length) moves glyphs UP and every inked row index decreases.
 *   - Every shifted segment is compared against an unshifted reference
 *     document that renders the identical glyph at the identical font size.
 *     Assertions therefore check the shift itself rather than absolute glyph
 *     metrics, which vary across the system fonts available on a machine.
 */

#include <lunasvg.h>

#include <cstdint>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

namespace {

constexpr int kSurfaceWidth = 600;
constexpr int kSurfaceHeight = 300;
constexpr int kInkThreshold = 200;
constexpr int kTolerance = 2;

int g_checksRun = 0;
int g_checksFailed = 0;
std::string g_currentTest;

struct InkSpan {
    int top = -1;
    int bottom = -1;

    bool isEmpty() const { return top < 0; }
};

std::string wrapSvg(const std::string& body)
{
    return "<svg xmlns='http://www.w3.org/2000/svg' width='" + std::to_string(kSurfaceWidth) +
        "' height='" + std::to_string(kSurfaceHeight) + "' viewBox='0 0 " +
        std::to_string(kSurfaceWidth) + " " + std::to_string(kSurfaceHeight) +
        "' font-family='sans-serif' fill='black'>" + body + "</svg>";
}

// Returns the inclusive row range that contains ink within [columnLeft, columnRight).
InkSpan columnInk(const std::string& body, int columnLeft, int columnRight)
{
    auto document = lunasvg::Document::loadFromData(wrapSvg(body));
    InkSpan span;
    if(!document)
        return span;
    auto bitmap = document->renderToBitmap(kSurfaceWidth, kSurfaceHeight, 0xFFFFFFFFu);
    if(bitmap.isNull())
        return span;
    bitmap.convertToRGBA();
    const int stride = bitmap.stride();
    const std::uint8_t* pixels = bitmap.data();
    for(int y = 0; y < kSurfaceHeight; ++y) {
        bool hasInk = false;
        for(int x = columnLeft; x < columnRight; ++x) {
            const std::uint8_t* pixel = pixels + y * stride + x * 4;
            if(pixel[0] < kInkThreshold) {
                hasInk = true;
                break;
            }
        }

        if(hasInk) {
            if(span.top < 0)
                span.top = y;
            span.bottom = y;
        }
    }

    return span;
}

// Vertical displacement (in rows) of a shifted glyph column relative to the
// same column rendered without the shift. A negative value means the glyph
// moved up, which is what a positive baseline-shift must produce.
int bottomRowDelta(const std::string& shifted, const std::string& reference, int left, int right)
{
    return columnInk(shifted, left, right).bottom - columnInk(reference, left, right).bottom;
}

int topRowDelta(const std::string& shifted, const std::string& reference, int left, int right)
{
    return columnInk(shifted, left, right).top - columnInk(reference, left, right).top;
}

void reportFailure(const char* expression, const char* file, int line)
{
    ++g_checksFailed;
    std::printf("  [FAIL] %s\n         %s:%d: %s\n", g_currentTest.c_str(), file, line, expression);
}

#define CHECK(condition)                                                                          \
    do {                                                                                          \
        ++g_checksRun;                                                                            \
        if(!(condition))                                                                          \
            reportFailure(#condition, __FILE__, __LINE__);                                        \
    } while(0)

#define CHECK_NEAR(actual, expected, tolerance)                                                   \
    do {                                                                                          \
        ++g_checksRun;                                                                            \
        long long checkValue = static_cast<long long>(actual);                                    \
        long long checkExpected = static_cast<long long>(expected);                              \
        long long checkDiff = checkValue - checkExpected;                                         \
        if(checkDiff < 0)                                                                         \
            checkDiff = -checkDiff;                                                               \
        if(checkDiff > static_cast<long long>(tolerance))                                         \
            reportFailure(#actual " ~= " #expected, __FILE__, __LINE__);                          \
    } while(0)

// Column geometry: every segment gets an explicit `x` so the tested column is
// independent of glyph advances and therefore of the installed font.
constexpr int kColA = 30;   // parent text segment column
constexpr int kColB = 120;  // first tspan column
constexpr int kColC = 210;  // second / nested tspan column
constexpr int kColD = 300;  // segment after the inner text closes
constexpr int kColWidth = 50;

// ---------------------------------------------------------------------------
// Keyword shifts
// ---------------------------------------------------------------------------

void superKeywordRaisesGlyphAboveCurrentBaseline()
{
    // baseline-shift: super resolves to +font.height()/2 of the tspan's own
    // font, so the whole glyph (top and bottom rows) moves upward.
    const std::string shifted =
        "<text x='30' y='200' font-size='40'>A"
        "<tspan x='120' baseline-shift='super' font-size='24'>2</tspan></text>";
    const std::string reference =
        "<text x='30' y='200' font-size='40'>A"
        "<tspan x='120' font-size='24'>2</tspan></text>";

    const int bottomDelta = bottomRowDelta(shifted, reference, kColB, kColB + kColWidth);
    const int topDelta = topRowDelta(shifted, reference, kColB, kColB + kColWidth);
    CHECK(bottomDelta < 0);
    CHECK(topDelta < 0);
    // The keyword is relative to the tspan font (24px), not the parent 40px:
    // the shift must be clearly smaller than half of the parent font size.
    CHECK(static_cast<long long>(bottomDelta) > -20);
}

void subKeywordLowersGlyphBelowCurrentBaseline()
{
    const std::string shifted =
        "<text x='30' y='200' font-size='40'>A"
        "<tspan x='120' baseline-shift='sub' font-size='24'>2</tspan></text>";
    const std::string reference =
        "<text x='30' y='200' font-size='40'>A"
        "<tspan x='120' font-size='24'>2</tspan></text>";

    CHECK(bottomRowDelta(shifted, reference, kColB, kColB + kColWidth) > 0);
    CHECK(topRowDelta(shifted, reference, kColB, kColB + kColWidth) > 0);
}

void keywordShiftScalesWithRelativeFontSize()
{
    // The same `super` keyword must travel further at a larger font size.
    const std::string small =
        "<text x='30' y='200' font-size='40'>"
        "<tspan x='120' baseline-shift='super' font-size='16'>2</tspan></text>";
    const std::string smallRef =
        "<text x='30' y='200' font-size='40'>"
        "<tspan x='120' font-size='16'>2</tspan></text>";
    const std::string large =
        "<text x='30' y='200' font-size='40'>"
        "<tspan x='120' baseline-shift='super' font-size='32'>2</tspan></text>";
    const std::string largeRef =
        "<text x='30' y='200' font-size='40'>"
        "<tspan x='120' font-size='32'>2</tspan></text>";

    const int smallDelta = bottomRowDelta(small, smallRef, kColB, kColB + kColWidth);
    const int largeDelta = bottomRowDelta(large, largeRef, kColB, kColB + kColWidth);
    CHECK(smallDelta < 0);
    CHECK(largeDelta < 0);
    CHECK(largeDelta < smallDelta);
}

// ---------------------------------------------------------------------------
// Relative lengths (percentage, em, ex) combine with the relative font size
// ---------------------------------------------------------------------------

void percentageShiftResolvesAgainstOwnFontSize()
{
    // 50% of the tspan's own 24px font = 12px upward.
    const std::string shifted =
        "<text x='30' y='200' font-size='40'>A"
        "<tspan x='120' baseline-shift='50%' font-size='24'>2</tspan></text>";
    const std::string reference =
        "<text x='30' y='200' font-size='40'>A"
        "<tspan x='120' font-size='24'>2</tspan></text>";

    CHECK_NEAR(bottomRowDelta(shifted, reference, kColB, kColB + kColWidth), -12, kTolerance);
    CHECK_NEAR(topRowDelta(shifted, reference, kColB, kColB + kColWidth), -12, kTolerance);
}

void percentageShiftScalesWhenFontSizeChangesMidLine()
{
    // 50% at font-size 20px = 10px; the parent is still 40px, proving the
    // percentage is evaluated against the element carrying the shift.
    const std::string shifted =
        "<text x='30' y='200' font-size='40'>H"
        "<tspan x='120' baseline-shift='50%' font-size='20'>2</tspan></text>";
    const std::string reference =
        "<text x='30' y='200' font-size='40'>H"
        "<tspan x='120' font-size='20'>2</tspan></text>";

    CHECK_NEAR(bottomRowDelta(shifted, reference, kColB, kColB + kColWidth), -10, kTolerance);
}

void emShiftResolvesAgainstOwnFontSize()
{
    // 0.5em of 24px = 12px upward.
    const std::string shifted =
        "<text x='30' y='200' font-size='40'>A"
        "<tspan x='120' baseline-shift='0.5em' font-size='24'>2</tspan></text>";
    const std::string reference =
        "<text x='30' y='200' font-size='40'>A"
        "<tspan x='120' font-size='24'>2</tspan></text>";

    CHECK_NEAR(bottomRowDelta(shifted, reference, kColB, kColB + kColWidth), -12, kTolerance);
}

void exShiftResolvesAsHalfEm()
{
    // 1ex is defined as half the font size in this library: 24px / 2 = 12px.
    const std::string shifted =
        "<text x='30' y='200' font-size='40'>A"
        "<tspan x='120' baseline-shift='1ex' font-size='24'>2</tspan></text>";
    const std::string reference =
        "<text x='30' y='200' font-size='40'>A"
        "<tspan x='120' font-size='24'>2</tspan></text>";

    CHECK_NEAR(bottomRowDelta(shifted, reference, kColB, kColB + kColWidth), -12, kTolerance);
}

// ---------------------------------------------------------------------------
// Explicit lengths
// ---------------------------------------------------------------------------

void explicitPixelLengthShiftsByGivenDistance()
{
    // A unitless length is in user units (px here) and is independent of the
    // font size: 15px upward regardless of the 24px tspan font.
    const std::string shifted =
        "<text x='30' y='200' font-size='40'>A"
        "<tspan x='120' baseline-shift='15' font-size='24'>2</tspan></text>";
    const std::string reference =
        "<text x='30' y='200' font-size='40'>A"
        "<tspan x='120' font-size='24'>2</tspan></text>";

    CHECK_NEAR(bottomRowDelta(shifted, reference, kColB, kColB + kColWidth), -15, kTolerance);
    CHECK_NEAR(topRowDelta(shifted, reference, kColB, kColB + kColWidth), -15, kTolerance);
}

void negativeExplicitLengthShiftsDownward()
{
    const std::string shifted =
        "<text x='30' y='200' font-size='40'>A"
        "<tspan x='120' baseline-shift='-18' font-size='24'>2</tspan></text>";
    const std::string reference =
        "<text x='30' y='200' font-size='40'>A"
        "<tspan x='120' font-size='24'>2</tspan></text>";

    CHECK_NEAR(bottomRowDelta(shifted, reference, kColB, kColB + kColWidth), 18, kTolerance);
}

void relativeAndExplicitLengthsCombineAcrossNestedTspans()
{
    // Outer tspan: keyword super at 24px (relative). Inner tspan: explicit 8px.
    // Baseline offsets accumulate while walking up to the <text> ancestor, so
    // the inner glyph ends up (superOffset + 8px) above the parent baseline.
    const std::string nested =
        "<text x='30' y='200' font-size='40'>A"
        "<tspan x='120' baseline-shift='super' font-size='24'>2"
        "<tspan x='210' baseline-shift='8' font-size='16'>3</tspan></tspan></text>";
    const std::string reference =
        "<text x='210' y='200' font-size='16'>3</text>";

    const int delta = bottomRowDelta(nested, reference, kColC, kColC + kColWidth);
    // Measured super offset of the 24px font is ~13px; plus the explicit 8px.
    CHECK(delta < -18);
    CHECK_NEAR(delta, -21, 3);
}

// ---------------------------------------------------------------------------
// Nested superscript/subscript (chemical formulas)
// ---------------------------------------------------------------------------

void nestedSubInsideSuperAccumulatesOffsets()
{
    // Chemical-style nesting: the outer superscript itself contains a
    // subscript. The inner glyph position is the SUM of the two offsets,
    // i.e. it stays above the parent baseline but below the outer glyph.
    const std::string formula =
        "<text x='30' y='200' font-size='40'>X"
        "<tspan x='120' baseline-shift='super' font-size='24'>2"
        "<tspan x='210' baseline-shift='sub' font-size='16'>3</tspan></tspan></text>";
    const std::string innerReference =
        "<text x='210' y='200' font-size='16'>3</text>";
    const std::string outerReference =
        "<text x='120' y='200' font-size='24'>2</text>";

    const auto innerInk = columnInk(formula, kColC, kColC + kColWidth);
    const auto outerInk = columnInk(formula, kColB, kColB + kColWidth);
    const auto innerRefInk = columnInk(innerReference, kColC, kColC + kColWidth);
    const auto outerRefInk = columnInk(outerReference, kColB, kColB + kColWidth);

    // Inner glyph remains above the parent baseline (its reference sits on it).
    CHECK(innerInk.bottom < innerRefInk.bottom);
    // But the sub pulls it below the outer superscript glyph.
    CHECK(innerInk.bottom > outerInk.bottom);
    // The accumulated upward distance is smaller than the outer super alone.
    const int innerDelta = innerInk.bottom - innerRefInk.bottom;
    const int outerDelta = outerInk.bottom - outerRefInk.bottom;
    CHECK(innerDelta < 0);
    CHECK(outerDelta < 0);
    CHECK(innerDelta > outerDelta);
}

void segmentAfterClosingInnerTextResumesParentBaseline()
{
    // After the nested tspan closes, the following sibling segment must be
    // laid out from the parent <text> baseline again, with no inherited shift.
    const std::string formula =
        "<text x='30' y='200' font-size='40'>X"
        "<tspan x='120' baseline-shift='super' font-size='24'>2"
        "<tspan x='210' baseline-shift='sub' font-size='16'>3</tspan></tspan>"
        "<tspan x='300'>Y</tspan></text>";
    const std::string reference =
        "<text x='300' y='200' font-size='40'>Y</text>";

    const auto trailing = columnInk(formula, kColD, kColD + kColWidth);
    const auto baseline = columnInk(reference, kColD, kColD + kColWidth);
    CHECK(!trailing.isEmpty());
    CHECK_NEAR(trailing.top, baseline.top, kTolerance);
    CHECK_NEAR(trailing.bottom, baseline.bottom, kTolerance);

    // The leading parent segment and the trailing segment share one baseline.
    const auto leading = columnInk(formula, kColA, kColA + kColWidth);
    CHECK_NEAR(leading.top, trailing.top, kTolerance);
    CHECK_NEAR(leading.bottom, trailing.bottom, kTolerance);
}

void simpleSuperThenSiblingReturnsToParentBaseline()
{
    // Single-level nesting: the sibling following a superscript tspan resumes
    // the parent baseline even though the font size changed mid-line.
    const std::string content =
        "<text x='30' y='200' font-size='40'>A"
        "<tspan x='120' baseline-shift='25' font-size='24'>2</tspan>"
        "<tspan x='210'>B</tspan></text>";
    const std::string reference =
        "<text x='210' y='200' font-size='40'>B</text>";

    const auto sibling = columnInk(content, kColC, kColC + kColWidth);
    const auto baseline = columnInk(reference, kColC, kColC + kColWidth);
    CHECK_NEAR(sibling.top, baseline.top, kTolerance);
    CHECK_NEAR(sibling.bottom, baseline.bottom, kTolerance);
}

// ---------------------------------------------------------------------------
// Font-size changes without a shift must not move the baseline
// ---------------------------------------------------------------------------

void fontSizeChangeAloneKeepsCurrentBaseline()
{
    const std::string content =
        "<text x='30' y='200' font-size='40'>H"
        "<tspan x='120' font-size='20'>x</tspan></text>";
    const std::string reference =
        "<text x='120' y='200' font-size='20'>x</text>";

    const auto inlineGlyph = columnInk(content, kColB, kColB + kColWidth);
    const auto standaloneGlyph = columnInk(reference, kColB, kColB + kColWidth);
    CHECK_NEAR(inlineGlyph.bottom, standaloneGlyph.bottom, kTolerance);
    CHECK_NEAR(inlineGlyph.top, standaloneGlyph.top, kTolerance);
}

void fontSizeChangeDoesNotResetAccumulatedBaselineOffset()
{
    // Two equally shifted tspans at different font sizes: the baseline offset
    // comes from the explicit length while the font size only scales glyphs.
    const std::string content =
        "<text x='30' y='200' font-size='40'>"
        "<tspan x='120' baseline-shift='18' font-size='24'>2</tspan>"
        "<tspan x='210' baseline-shift='18' font-size='16'>3</tspan></text>";
    const std::string ref24 =
        "<text x='120' y='200' font-size='24'>2</text>";
    const std::string ref16 =
        "<text x='210' y='200' font-size='16'>3</text>";

    CHECK_NEAR(bottomRowDelta(content, ref24, kColB, kColB + kColWidth), -18, kTolerance);
    CHECK_NEAR(bottomRowDelta(content, ref16, kColC, kColC + kColWidth), -18, kTolerance);
}

// ---------------------------------------------------------------------------
// Baseline keyword (`baseline-shift: baseline`) and the default (no shift)
// ---------------------------------------------------------------------------

void baselineKeywordIsNoOp()
{
    const std::string content =
        "<text x='30' y='200' font-size='40'>A"
        "<tspan x='120' baseline-shift='baseline' font-size='24'>2</tspan></text>";
    const std::string reference =
        "<text x='30' y='200' font-size='40'>A"
        "<tspan x='120' font-size='24'>2</tspan></text>";

    CHECK_NEAR(bottomRowDelta(content, reference, kColB, kColB + kColWidth), 0, kTolerance);
    CHECK_NEAR(topRowDelta(content, reference, kColB, kColB + kColWidth), 0, kTolerance);
}

void defaultShiftLeavesGlyphOnParentBaseline()
{
    const std::string content =
        "<text x='30' y='200' font-size='40'>A<tspan x='120' font-size='24'>2</tspan></text>";
    const std::string reference =
        "<text x='120' y='200' font-size='24'>2</text>";

    CHECK_NEAR(bottomRowDelta(content, reference, kColB, kColB + kColWidth), 0, kTolerance);
}

// ---------------------------------------------------------------------------
// Alignment baselines position glyphs relative to the current baseline
//
// The library derives these from the font metrics exposed by its font
// backend (ascent is reported positive, descent negative), so each keyword
// produces a fixed, repeatable displacement from the default alphabetic
// baseline. The assertions pin that observed contract.
// ---------------------------------------------------------------------------

void alignmentBaselineMathematicalDisplacesFromAlphabeticBaseline()
{
    // mathematical resolves to offset -= font.ascent()/2 in
    // calculateBaselineOffset(), which displaces the whole glyph relative to
    // the default alphabetic baseline.
    const std::string content =
        "<text x='30' y='200' font-size='40'>A"
        "<tspan x='120' alignment-baseline='mathematical' font-size='24'>2</tspan></text>";
    const std::string reference =
        "<text x='30' y='200' font-size='40'>A"
        "<tspan x='120' font-size='24'>2</tspan></text>";

    const int delta = bottomRowDelta(content, reference, kColB, kColB + kColWidth);
    CHECK(delta != 0);
    // Top and bottom rows move together: the whole glyph shifts, it is not
    // merely resized.
    CHECK_NEAR(topRowDelta(content, reference, kColB, kColB + kColWidth), delta, kTolerance);
}

void alignmentBaselineTextAfterEdgeDisplacesFromAlphabeticBaseline()
{
    // text-after-edge resolves to offset -= font.descent(); with the font
    // backend's negative descent this moves the glyph upward.
    const std::string content =
        "<text x='30' y='200' font-size='40'>A"
        "<tspan x='120' alignment-baseline='text-after-edge' font-size='24'>2</tspan></text>";
    const std::string reference =
        "<text x='30' y='200' font-size='40'>A"
        "<tspan x='120' font-size='24'>2</tspan></text>";

    const int delta = bottomRowDelta(content, reference, kColB, kColB + kColWidth);
    CHECK(delta < 0);
    CHECK_NEAR(topRowDelta(content, reference, kColB, kColB + kColWidth), delta, kTolerance);
}

void dominantAndAlignmentBaselineProduceSamePosition()
{
    // For horizontal text, dominant-baseline is mapped to the same alignment
    // baseline resolution, so the two attributes must position the glyph
    // identically.
    const std::string viaAlignment =
        "<text x='30' y='200' font-size='40'>A"
        "<tspan x='120' alignment-baseline='mathematical' font-size='24'>2</tspan></text>";
    const std::string viaDominant =
        "<text x='30' y='200' font-size='40'>A"
        "<tspan x='120' dominant-baseline='mathematical' font-size='24'>2</tspan></text>";

    const auto alignmentInk = columnInk(viaAlignment, kColB, kColB + kColWidth);
    const auto dominantInk = columnInk(viaDominant, kColB, kColB + kColWidth);
    CHECK_NEAR(alignmentInk.top, dominantInk.top, kTolerance);
    CHECK_NEAR(alignmentInk.bottom, dominantInk.bottom, kTolerance);
}

struct TestCase {
    const char* name;
    std::function<void()> fn;
};

const std::vector<TestCase>& testCases()
{
    static const std::vector<TestCase> cases = {
        {"superKeywordRaisesGlyphAboveCurrentBaseline", superKeywordRaisesGlyphAboveCurrentBaseline},
        {"subKeywordLowersGlyphBelowCurrentBaseline", subKeywordLowersGlyphBelowCurrentBaseline},
        {"keywordShiftScalesWithRelativeFontSize", keywordShiftScalesWithRelativeFontSize},
        {"percentageShiftResolvesAgainstOwnFontSize", percentageShiftResolvesAgainstOwnFontSize},
        {"percentageShiftScalesWhenFontSizeChangesMidLine", percentageShiftScalesWhenFontSizeChangesMidLine},
        {"emShiftResolvesAgainstOwnFontSize", emShiftResolvesAgainstOwnFontSize},
        {"exShiftResolvesAsHalfEm", exShiftResolvesAsHalfEm},
        {"explicitPixelLengthShiftsByGivenDistance", explicitPixelLengthShiftsByGivenDistance},
        {"negativeExplicitLengthShiftsDownward", negativeExplicitLengthShiftsDownward},
        {"relativeAndExplicitLengthsCombineAcrossNestedTspans", relativeAndExplicitLengthsCombineAcrossNestedTspans},
        {"nestedSubInsideSuperAccumulatesOffsets", nestedSubInsideSuperAccumulatesOffsets},
        {"segmentAfterClosingInnerTextResumesParentBaseline", segmentAfterClosingInnerTextResumesParentBaseline},
        {"simpleSuperThenSiblingReturnsToParentBaseline", simpleSuperThenSiblingReturnsToParentBaseline},
        {"fontSizeChangeAloneKeepsCurrentBaseline", fontSizeChangeAloneKeepsCurrentBaseline},
        {"fontSizeChangeDoesNotResetAccumulatedBaselineOffset", fontSizeChangeDoesNotResetAccumulatedBaselineOffset},
        {"baselineKeywordIsNoOp", baselineKeywordIsNoOp},
        {"defaultShiftLeavesGlyphOnParentBaseline", defaultShiftLeavesGlyphOnParentBaseline},
        {"alignmentBaselineMathematicalDisplacesFromAlphabeticBaseline", alignmentBaselineMathematicalDisplacesFromAlphabeticBaseline},
        {"alignmentBaselineTextAfterEdgeDisplacesFromAlphabeticBaseline", alignmentBaselineTextAfterEdgeDisplacesFromAlphabeticBaseline},
        {"dominantAndAlignmentBaselineProduceSamePosition", dominantAndAlignmentBaselineProduceSamePosition},
    };
    return cases;
}

} // namespace

int main()
{
    for(const auto& testCase : testCases()) {
        g_currentTest = testCase.name;
        std::printf("[ RUN  ] %s\n", testCase.name);
        testCase.fn();
    }

    if(g_checksFailed == 0) {
        std::printf("[ PASS ] %d checks across %zu baseline positioning tests.\n",
            g_checksRun, testCases().size());
        return EXIT_SUCCESS;
    }

    std::printf("[ FAIL ] %d of %d checks failed.\n", g_checksFailed, g_checksRun);
    return EXIT_FAILURE;
}
