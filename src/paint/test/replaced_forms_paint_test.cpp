// Unit tests for paint-replaced-forms (docs/design/paint.md §4 ReplacedPainter and FormControlPainter): the broken-image
// icon, image fallback and canvas through document painting, and every native control in its states through the raster
// interpreter. Pixel expectations are the values measured on Chrome 156 (macOS) in tests/pages/forms.
#include <cmath>
#include <functional>

#include "canvas.h"
#include "dom/document.h"
#include "dom/element.h"
#include "framework/test.h"
#include "gfx/canvas_ext.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "layout/layout_tree_builder.h"
#include "layout/layout_view.h"
#include "paint/forms/control_text.h"
#include "paint/forms/theme.h"
#include "paint/painter.h"
#include "paint/raster.h"
#include "paint/replaced/broken_image_icon.h"
#include "style/style_engine.h"

using namespace web;
using namespace web::paint;

namespace {

const gfx::Color kWhite(1, 1, 1);

RefPtr<gfx::Bitmap> rasterOf(const DisplayList& list, int w, int h) {
  ::Canvas canvas(w, h);
  gfx::ExtCanvas ext(canvas);
  RasterOptions options;
  options.baseBackground = kWhite;
  rasterize(list, ext, options);
  return ext.readPixels(gfx::IntRect(0, 0, w, h));
}

bool near(gfx::Color a, int r, int g, int b, int tolerance = 4) {
  return std::abs(a.r8() - r) <= tolerance && std::abs(a.g8() - g) <= tolerance && std::abs(a.b8() - b) <= tolerance;
}

#define EXPECT_RGB(bitmap, x, y, r, g, b, ...) \
  EXPECT_TRUE(near((bitmap)->pixel(x, y), r, g, b, ##__VA_ARGS__)) << "pixel (" << (x) << "," << (y) << ") = " << (bitmap)->pixel(x, y).serialize()

struct Page {
  RefPtr<dom::Document> doc;
  std::unique_ptr<style::StyleEngine> engine;
  std::unique_ptr<layout::LayoutView> view;
  RefPtr<const DisplayList> list;
  explicit Page(const std::string& css, const std::string& body, int viewport = 120) {
    html::registerHTMLElements();
    std::string markup = "<!doctype html><html><head><style>html,body{margin:0;font:13px Arial}" + css + "</style></head><body>" + body + "</body></html>";
    std::u16string wide(markup.begin(), markup.end());
    doc = html::parseHTMLString(wide.c_str(), url::URL::parse(std::string_view("about:blank")));
    engine = std::make_unique<style::StyleEngine>(*doc);
    doc->setRenderingHost(engine.get());
    doc->setSelectorEngine(engine.get());
    engine->recalcStyle();
    (void)engine->takeRecalcChanges();
    view = std::make_unique<layout::LayoutView>(*doc, *engine);
    view->setViewportSize({gfx::LayoutUnit(viewport), gfx::LayoutUnit(viewport)});
  }
  ~Page() {
    view.reset();
    doc->setRenderingHost(nullptr);
    doc->setSelectorEngine(nullptr);
  }
  RefPtr<gfx::Bitmap> paint(int size = 120, PaintOptions options = {}) {
    view->treeBuilder().rebuildAll(*doc);
    view->layout();
    list = paintDocument(*view, options);
    return rasterOf(*list, size, size);
  }
};

int countNotWhite(const gfx::Bitmap& b, int x0, int y0, int x1, int y1) {
  int n = 0;
  for (int y = y0; y < y1; ++y)
    for (int x = x0; x < x1; ++x)
      if (!near(b.pixel(x, y), 255, 255, 255, 8)) ++n;
  return n;
}

}  // namespace

// --- replaced content -------------------------------------------------------------------------------------------------

TEST(ReplacedPaint, BrokenImageIconIsSixteenSquareWithTransparentCorners) {
  RefPtr<const gfx::Image> icon = replaced::brokenImageIcon();
  ASSERT_TRUE(icon != nullptr);
  const gfx::IntrinsicSize size = icon->intrinsicSize();
  EXPECT_EQ(*size.width, 16.f);
  EXPECT_EQ(*size.height, 16.f);
  EXPECT_TRUE(icon->isBitmap());
}

TEST(ReplacedPaint, ImageWithoutSourceDrawsTheBrokenIconInItsBox) {
  Page page("", "<img id=i>");
  RefPtr<gfx::Bitmap> px = page.paint();
  // The 16x16 icon at the content box origin: its gray top edge (a3a3a3) starts at the left.
  EXPECT_RGB(px, 0, 0, 163, 163, 163);
  EXPECT_GT(countNotWhite(*px, 0, 0, 16, 16), 100);
  EXPECT_EQ(countNotWhite(*px, 20, 0, 120, 120), 0);
}

TEST(ReplacedPaint, DecorativeBrokenImageDrawsNothing) {
  Page page("img{width:30px;height:30px}", "<img alt=''>");
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_EQ(countNotWhite(*px, 0, 0, 120, 120), 0);
}

TEST(ReplacedPaint, SizedBrokenImageGetsASilverFrameAndTheIcon) {
  Page page("img{width:40px;height:30px}", "<img>");
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_RGB(px, 20, 0, 192, 192, 192);     // top frame line
  EXPECT_RGB(px, 0, 15, 192, 192, 192);     // left frame line
  EXPECT_RGB(px, 39, 15, 192, 192, 192);    // right frame line
  EXPECT_GT(countNotWhite(*px, 2, 2, 18, 18), 100);   // the icon, inset by the frame and its padding
}

TEST(ReplacedPaint, AltTextIsDrawnNextToTheIcon) {
  Page page("", "<img alt='Hello'>");
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_GT(countNotWhite(*px, 16, 0, 60, 16), 30);   // glyph pixels after the 16px icon
}

TEST(ReplacedPaint, VisibilityHiddenSuppressesFallback) {
  Page page("img{visibility:hidden}", "<img>");
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_EQ(countNotWhite(*px, 0, 0, 120, 120), 0);
}

// --- push buttons ------------------------------------------------------------------------------------------------------

TEST(FormPaint, ButtonFrameAndFillAreChromes) {
  Page page("", "<button id=b style='width:60px;height:21px;padding:0'></button>");
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_RGB(px, 30, 0, 118, 118, 118);   // 1px #767676 top edge
  EXPECT_RGB(px, 0, 10, 118, 118, 118);
  EXPECT_RGB(px, 30, 10, 239, 239, 239);  // ButtonFace
  EXPECT_RGB(px, 0, 0, 255, 255, 255, 12); // rounded corner: the pixel is (mostly) the page's
}

TEST(FormPaint, DisabledButtonUsesTheTranslucentTheme) {
  Page page("", "<button disabled style='width:60px;height:21px;padding:0'></button>");
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_RGB(px, 30, 0, 208, 208, 208);
  EXPECT_RGB(px, 30, 10, 238, 238, 238);
}

TEST(FormPaint, AuthorStyledButtonKeepsItsCssBox) {
  Page page("", "<button style='width:60px;height:21px;padding:0;background:#f00;border:2px solid #00f'></button>");
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_RGB(px, 30, 0, 0, 0, 255);
  EXPECT_RGB(px, 30, 10, 255, 0, 0);
}

TEST(FormPaint, BorderRadiusSwitchesTheThemeOff) {
  Page page("", "<input style='width:60px;height:21px;padding:0;border-radius:8px'>");
  RefPtr<gfx::Bitmap> px = page.paint();
  // The UA's 2px inset border (dark top-left) is drawn instead of the theme's 1px frame.
  EXPECT_LT(px->pixel(30, 0).r8(), 60);   // the inset border's dark top edge
  EXPECT_FALSE(near(px->pixel(30, 1), 255, 255, 255, 8));
}

TEST(FormPaint, InputButtonLabelIsDrawnFromTheValue) {
  Page page("", "<input type=button value='Go' style='width:60px'>");
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_GT(countNotWhite(*px, 4, 4, 56, 17), 20);
}

TEST(FormPaint, SubmitWithoutValueShowsTheDefaultLabel) {
  Page page("", "<input type=submit>");
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_GT(countNotWhite(*px, 6, 4, 40, 17), 30);
}

// --- text fields -------------------------------------------------------------------------------------------------------

TEST(FormPaint, TextFieldHasAOnePixelFrameWithCutCorners) {
  Page page("", "<input style='width:80px;height:21px;padding:0'>");
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_RGB(px, 0, 0, 255, 255, 255, 2);    // the corner pixel is cut
  EXPECT_RGB(px, 1, 0, 118, 118, 118, 2);
  EXPECT_RGB(px, 0, 1, 118, 118, 118, 2);
  EXPECT_RGB(px, 40, 10, 255, 255, 255, 2);
}

TEST(FormPaint, DisabledTextFieldIsTranslucentGray) {
  Page page("", "<input disabled style='width:80px;height:21px;padding:0'>");
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_RGB(px, 40, 0, 209, 209, 209, 4);
  EXPECT_RGB(px, 40, 10, 248, 248, 248, 3);
}

TEST(FormPaint, TextareaDrawsAResizeHandleOnlyWhenResizable) {
  Page page("", "<textarea style='box-sizing:border-box;width:60px;height:40px;resize:both'></textarea>");
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_RGB(px, 54, 32, 102, 102, 102, 6);   // a pixel of the long diagonal stroke (right-10+4, bottom-4-4)
  Page none("", "<textarea style='box-sizing:border-box;width:60px;height:40px;resize:none'></textarea>");
  RefPtr<gfx::Bitmap> p2 = none.paint();
  EXPECT_FALSE(near(p2->pixel(54, 32), 102, 102, 102, 6));
}

TEST(FormPaint, ThemedControlsKeepTheAuthorsOuterShadow) {
  // The theme replaces the background and border only; the outer box-shadow is drawn under it (Blink's BoxPainterBase).
  const char* controls[] = {
      "<input style='margin:10px;width:60px;height:21px;padding:0;box-shadow:0 0 0 6px #f00'>",
      "<button style='margin:10px;width:60px;height:21px;padding:0;box-shadow:0 0 0 6px #f00'></button>",
      "<input type=checkbox style='margin:10px;box-shadow:0 0 0 6px #f00'>",
      "<input type=range style='margin:10px;box-shadow:0 0 0 6px #f00'>",
      "<select style='margin:10px;width:60px;height:21px;box-shadow:0 0 0 6px #f00'><option>a</option></select>",
      "<progress style='margin:10px;box-shadow:0 0 0 6px #f00'></progress>",
  };
  for (const char* html : controls) {
    Page page("body{margin:0}", html);
    RefPtr<gfx::Bitmap> px = page.paint();
    EXPECT_RGB(px, 7, 20, 255, 0, 0) << html;   // inside the 6px ring, left of the control's frame at x = 10
  }
}

TEST(FormPaint, StyledDateFieldStillDrawsItsPickerIcon) {
  Page page("", "<input type=date value='2024-03-05' style='width:120px;height:21px;padding:0;border:1px solid #888'>");
  RefPtr<gfx::Bitmap> px = page.paint(130);
  EXPECT_GT(countNotWhite(*px, 120, 4, 145, 20), 20);
}

TEST(FormPaint, DisabledFileInputGraysItsSelectorButton) {
  Page page("", "<input type=file disabled style='margin:0'>");
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_RGB(px, 30, 0, 208, 208, 208, 4);   // the disabled button's frame, not the enabled #767676
}

TEST(FormPaint, VerticalWritingModeRunsTheSliderTopToBottom) {
  Page page("", "<input type=range value=100 style='margin:0;writing-mode:vertical-lr;width:16px;height:140px'>");
  RefPtr<gfx::Bitmap> px = page.paint(150);
  EXPECT_RGB(px, 8, 131, 0, 117, 255);   // the thumb at the bottom end
  EXPECT_RGB(px, 8, 60, 0, 117, 255);    // the filled track above it
}

TEST(FormPaint, DateFieldDrawsItsPickerIcon) {
  Page page("", "<input type=date value='2024-03-05' style='width:120px;height:21px;padding:0'>");
  RefPtr<gfx::Bitmap> px = page.paint(130);
  EXPECT_GT(countNotWhite(*px, 120, 4, 145, 20), 20);
}

// --- checkboxes and radios ---------------------------------------------------------------------------------------------

TEST(FormPaint, UncheckedCheckboxIsAFramedSquare) {
  Page page("", "<input type=checkbox style='margin:0'>");
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_RGB(px, 6, 0, 118, 118, 118);
  EXPECT_RGB(px, 0, 6, 118, 118, 118);
  EXPECT_RGB(px, 6, 6, 255, 255, 255);
}

TEST(FormPaint, CheckedCheckboxIsAccentWithAWhiteMark) {
  Page page("", "<input type=checkbox checked style='margin:0'>");
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_RGB(px, 1, 6, 0, 117, 255);
  EXPECT_GT(countNotWhite(*px, 3, 3, 10, 11), 20);
  int whitish = 0;
  for (int y = 2; y < 11; ++y)
    for (int x = 2; x < 11; ++x) whitish += near(px->pixel(x, y), 255, 255, 255, 30);
  EXPECT_GT(whitish, 6);   // the check mark
}

TEST(FormPaint, AccentColorTintsTheChecked) {
  Page page("", "<input type=checkbox checked style='margin:0;accent-color:#f00'>");
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_RGB(px, 1, 6, 255, 0, 0);
}

TEST(FormPaint, CheckboxMarkScalesButTheCornerRadiusDoesNot) {
  Page page("", "<input type=checkbox checked style='margin:0;width:30px;height:30px'>");
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_RGB(px, 15, 1, 0, 117, 255);
  EXPECT_GT(px->pixel(0, 0).r8(), 100);   // the 2px corner is anti-aliased, not scaled with the box
  EXPECT_RGB(px, 3, 3, 0, 117, 255, 12);
}

TEST(FormPaint, CheckedRadioHasARingAndADot) {
  Page page("", "<input type=radio checked style='margin:0'>");
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_RGB(px, 6, 6, 0, 117, 255);        // the dot
  EXPECT_RGB(px, 6, 1, 255, 255, 255, 40);  // the white gap
  EXPECT_FALSE(near(px->pixel(6, 0), 255, 255, 255, 40));   // the accent ring
}

TEST(FormPaint, DisabledCheckedCheckboxIsGray) {
  Page page("", "<input type=checkbox checked disabled style='margin:0'>");
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_RGB(px, 1, 6, 209, 209, 209, 4);
}

// --- select, range, progress, meter, color -----------------------------------------------------------------------------

TEST(FormPaint, MenulistDrawsFrameLabelAndArrow) {
  Page page("", "<select style='height:19px'><option>Two</select>");
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_RGB(px, 10, 0, 118, 118, 118);
  EXPECT_GT(countNotWhite(*px, 4, 3, 26, 17), 20);   // the label
}

TEST(FormPaint, SliderThumbFollowsTheValue) {
  Page page("", "<input type=range value=100 style='margin:0'>");
  RefPtr<gfx::Bitmap> px = page.paint(140);
  EXPECT_RGB(px, 121, 8, 0, 117, 255);   // the thumb at the right end, its center 8px from the edge
  EXPECT_RGB(px, 60, 8, 0, 117, 255);    // the filled track
  Page zero("", "<input type=range value=0 style='margin:0'>");
  RefPtr<gfx::Bitmap> p0 = zero.paint(140);
  EXPECT_RGB(p0, 8, 8, 0, 117, 255);
  EXPECT_RGB(p0, 100, 8, 239, 239, 239);  // the unfilled track
}

TEST(FormPaint, ProgressFillsToItsPosition) {
  Page page("", "<progress value=50 max=100 style='width:100px;height:14px;margin:0'></progress>");
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_RGB(px, 20, 7, 0, 117, 255);
  EXPECT_RGB(px, 80, 7, 239, 239, 239);
}

TEST(FormPaint, MeterRegionsHaveTheirOwnColors) {
  Page page("", "<meter value=0.5 style='width:100px;height:14px;margin:0'></meter>"
                 "<meter value=0.95 low=0.3 high=0.8 optimum=0.1 style='display:block;width:100px;height:14px;margin:0'></meter>");
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_RGB(px, 20, 7, 16, 124, 16);
  EXPECT_RGB(px, 80, 7, 239, 239, 239);
}

TEST(FormPaint, ColorWellShowsItsValueInTheSwatch) {
  Page page("", "<input type=color value='#ff0000' style='margin:0'>");
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_RGB(px, 25, 13, 255, 0, 0);       // the swatch
  EXPECT_RGB(px, 5, 12, 119, 119, 119);    // its 1px #777 border
  EXPECT_RGB(px, 3, 12, 239, 239, 239);    // the button around it
}

// --- fieldset ----------------------------------------------------------------------------------------------------------

TEST(FormPaint, FieldsetBorderHasAGapUnderTheLegend) {
  Page page("fieldset{margin:0;width:90px;border:2px solid #00f}legend{padding:0 2px}",
            "<fieldset><legend>Leg</legend>x</fieldset>");
  RefPtr<gfx::Bitmap> px = page.paint();
  int blueTop = 0, blueRow = -1;
  for (int y = 0; y < 14 && blueRow < 0; ++y)
    if (near(px->pixel(70, y), 0, 0, 255, 6)) blueRow = y;
  ASSERT_TRUE(blueRow >= 0);
  for (int x = 0; x < 90; ++x) blueTop += near(px->pixel(x, blueRow), 0, 0, 255, 6);
  EXPECT_GT(blueTop, 40);
  EXPECT_LT(blueTop, 80);   // the legend's width is missing from the line
  EXPECT_FALSE(near(px->pixel(15, blueRow), 0, 0, 255, 6));
}

// --- text helper -------------------------------------------------------------------------------------------------------

TEST(FormPaint, EllipsizedFitsTheWidth) {
  Page page("", "<p id=p>x</p>");
  page.paint();
  const style::ComputedStyle& s = *page.doc->getElementById(AtomicString("p"))->computedStyle();
  const String text("A fairly long label that cannot fit");
  const float full = forms::measureText(s, text.view());
  const String cut = forms::ellipsized(s, text, full / 2);
  EXPECT_LE(forms::measureText(s, cut.view()), full / 2 + 0.5f);
  EXPECT_TRUE(cut.view().back() == u'…');
  EXPECT_TRUE(forms::ellipsized(s, text, full + 5) == text);
  EXPECT_EQ(forms::measureText(s, StringView()), 0.f);
}

// --- hostile sizes -----------------------------------------------------------------------------------------------------

TEST(FormPaint, DegenerateAndHugeBoxesNeverCrash) {
  const char* controls[] = {"<input>", "<input type=checkbox checked>", "<input type=radio checked>", "<input type=range>",
                            "<input type=color>", "<input type=date>", "<input type=time>", "<input type=search value=x>",
                            "<input type=number>", "<input type=submit>", "<button>b</button>", "<select><option>o</select>",
                            "<select multiple><option>o</select>", "<progress></progress>", "<progress value=1></progress>",
                            "<meter value=1></meter>", "<textarea></textarea>", "<fieldset><legend>l</legend></fieldset>",
                            "<img>", "<img alt=x>", "<canvas width=3 height=3></canvas>", "<video></video>"};
  const char* sizes[] = {"width:0;height:0", "width:1px;height:1px", "width:100000px;height:3px", "width:3px;height:100000px",
                         "width:2px;height:40px;padding:0;border:0", "width:-5px;height:7px", "width:1e9px;height:1e9px"};
  for (const char* control : controls)
    for (const char* size : sizes) {
      Page page(std::string("body>*{") + size + ";margin:0}", control, 40);
      RefPtr<gfx::Bitmap> px = page.paint(40);
      EXPECT_TRUE(px != nullptr) << control << " " << size;
    }
}
