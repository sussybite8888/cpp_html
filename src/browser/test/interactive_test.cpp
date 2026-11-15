// browser-interactive-web tests (docs/design/browser.md §8): display list damage and scroll blits, the SDL event mapping, the
// address strip's editing and URL normalization, and the InteractiveWindow on an offscreen presenter (events, relayout, the
// clipboard, cursors, the title). The scripted end-to-end check is `html_view --smoke`.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "base/event_loop.h"
#include "browser/editing/editor.h"
#include "browser/engine.h"
#include "browser/focus/focus_controller.h"
#include "browser/frame.h"
#include "browser/interactive/address_strip.h"
#include "browser/interactive/damage.h"
#include "browser/interactive/interactive_window.h"
#include "browser/input/key_tables.h"
#include "browser/interactive/sdl_input.h"
#include "browser/page.h"
#include "dom/document.h"
#include "framework/test.h"
#include "layout/layout_view.h"
#include "layout/scroll/scrollable_area.h"
#include "paint/display_list.h"
#if CPP_HTML_HAVE_BINDINGS
#include "bindings/bindings.h"
#endif

using namespace web;
using namespace web::browser;

namespace {

using paint::DisplayListBuilder;

gfx::Paint solid(float r, float g, float b) { return gfx::Paint::solid(gfx::Color(r, g, b, 1)); }

// A page of `rows` stripes, each 20 px tall, scrolled by `scroll`, with a background, and an overlay thumb at `thumbY`.
RefPtr<const paint::DisplayList> scrolled(float scroll, int rows = 24, float thumbY = 10, float stripe0 = 0.5f) {
  DisplayListBuilder b;
  b.fillRect(gfx::Rect(0, 0, 200, 300), solid(1, 1, 1));
  b.save();
  b.transform(gfx::AffineTransform::translation(0, -scroll));
  for (int i = 0; i < rows; ++i) b.fillRect(gfx::Rect(10, static_cast<float>(i * 20), 100, 15), solid(i == 0 ? stripe0 : 0.2f, 0.3f, static_cast<float>(i) / 30));
  b.restore();
  b.fillRoundedRect(gfx::RoundedRect{gfx::Rect(190, thumbY, 6, 40), {3, 3}, {3, 3}, {3, 3}, {3, 3}}, solid(0, 0, 0));
  return b.finish();
}

int64_t area(const std::vector<gfx::IntRect>& rects) {
  int64_t total = 0;
  for (const gfx::IntRect& r : rects) total += static_cast<int64_t>(r.width) * r.height;
  return total;
}

bool covers(const DamageResult& d, gfx::IntRect r) {
  // Every pixel of r lies in some rectangle of the damage.
  for (int y = r.y; y < r.bottom(); ++y)
    for (int x = r.x; x < r.right(); ++x) {
      bool in = false;
      for (const gfx::IntRect& q : d.rects) in |= q.contains(gfx::IntPoint(x, y));
      if (!in) return false;
    }
  return true;
}

SDL_Event keyEvent(bool down, SDL_Scancode sc, SDL_Keycode sym, uint16_t mod = 0, bool repeat = false) {
  SDL_Event e{};
  e.type = down ? SDL_KEYDOWN : SDL_KEYUP;
  e.key.keysym.scancode = sc;
  e.key.keysym.sym = sym;
  e.key.keysym.mod = mod;
  e.key.repeat = repeat;
  return e;
}

}  // namespace

// --- damage -------------------------------------------------------------------------------------------------------------

TEST(Damage, FirstUpdateIsFullAndAnIdenticalListDamagesNothing) {
  DisplayListDamage damage;
  DamageResult first = damage.update(scrolled(0), gfx::IntSize(200, 300), 1);
  EXPECT_TRUE(first.kind == DamageResult::Kind::Full);
  EXPECT_EQ(area(first.rects), 200 * 300);
  DamageResult second = damage.update(scrolled(0), gfx::IntSize(200, 300), 1);
  EXPECT_TRUE(second.kind == DamageResult::Kind::None);
  EXPECT_TRUE(second.rects.empty());
}

TEST(Damage, OneChangedItemDamagesOnlyItsRectangle) {
  DisplayListDamage damage;
  damage.update(scrolled(0), gfx::IntSize(200, 300), 1);
  DamageResult d = damage.update(scrolled(0, 24, 10, 0.9f), gfx::IntSize(200, 300), 1);
  EXPECT_TRUE(d.kind == DamageResult::Kind::Partial);
  EXPECT_TRUE(covers(d, gfx::IntRect(10, 0, 100, 15)));
  EXPECT_TRUE(area(d.rects) < 100 * 15 + 4 * 400);
}

TEST(Damage, ScaleFactorAndSizeChangesRepaintEverything) {
  DisplayListDamage damage;
  damage.update(scrolled(0), gfx::IntSize(200, 300), 1);
  EXPECT_TRUE(damage.update(scrolled(0), gfx::IntSize(200, 300), 2).kind == DamageResult::Kind::Full);
  EXPECT_TRUE(damage.update(scrolled(0), gfx::IntSize(220, 300), 2).kind == DamageResult::Kind::Full);
  damage.reset();
  EXPECT_TRUE(damage.update(scrolled(0), gfx::IntSize(220, 300), 2).kind == DamageResult::Kind::Full);
}

TEST(Damage, AScrollTranslationMovesPixelsAndPaintsOnlyWhatRemains) {
  DisplayListDamage damage;
  damage.update(scrolled(0, 40), gfx::IntSize(200, 300), 1);
  DamageResult d = damage.update(scrolled(40, 40, 30), gfx::IntSize(200, 300), 1);
  EXPECT_TRUE(d.kind == DamageResult::Kind::ScrollBlit);
  ASSERT_TRUE(d.blit.has_value());
  EXPECT_EQ(d.blit->dx, 0);
  EXPECT_EQ(d.blit->dy, -40);
  // The pixels that survive are moved; the strip the scroll exposed and the thumb (which did not scroll) are painted again.
  EXPECT_EQ(d.blit->dest.height, 260);
  EXPECT_TRUE(covers(d, gfx::IntRect(0, 260, 200, 40)));
  EXPECT_TRUE(covers(d, gfx::IntRect(190, 10, 6, 40)));
  EXPECT_TRUE(covers(d, gfx::IntRect(190, 30, 6, 40)));
  EXPECT_TRUE(area(d.rects) < 200 * 300 / 2);
}

TEST(Damage, ScrollBlitAtTwiceTheScale) {
  DisplayListDamage damage;
  damage.update(scrolled(0, 40), gfx::IntSize(200, 300), 2);
  DamageResult d = damage.update(scrolled(25, 40, 10), gfx::IntSize(200, 300), 2);
  ASSERT_TRUE(d.blit.has_value());
  EXPECT_EQ(d.blit->dy, -50);
  EXPECT_TRUE(covers(d, gfx::IntRect(0, 600 - 50, 400, 50)));
}

TEST(Damage, AScrollByAFractionOfADevicePixelIsNotBlitted) {
  DisplayListDamage damage;
  damage.update(scrolled(0), gfx::IntSize(200, 300), 1);
  DamageResult d = damage.update(scrolled(0.5f), gfx::IntSize(200, 300), 1);
  EXPECT_TRUE(!d.blit.has_value());
  EXPECT_TRUE(covers(d, gfx::IntRect(10, 20, 100, 15)));
}

TEST(Damage, ChangedClipOrTransformDamagesTheDrawsBelowIt) {
  auto list = [](float clipHeight) {
    DisplayListBuilder b;
    b.save();
    b.clipRect(gfx::Rect(0, 0, 100, clipHeight));
    b.fillRect(gfx::Rect(0, 0, 100, 100), solid(1, 0, 0));
    b.restore();
    b.fillRect(gfx::Rect(0, 150, 100, 20), solid(0, 1, 0));
    return b.finish();
  };
  DisplayListDamage damage;
  damage.update(list(50), gfx::IntSize(200, 200), 1);
  DamageResult d = damage.update(list(80), gfx::IntSize(200, 200), 1);
  EXPECT_TRUE(covers(d, gfx::IntRect(0, 50, 100, 30)));
  EXPECT_TRUE(!covers(d, gfx::IntRect(0, 150, 100, 20)));
}

TEST(Damage, ABlurredLayerDamagesItsWholeExtent) {
  auto list = [](float shade) {
    DisplayListBuilder b;
    paint::LayerParams p;
    gfx::FilterOp blur;
    blur.kind = gfx::FilterOp::Kind::Blur;
    blur.amount = 4;
    p.filters.push_back(blur);
    p.bounds = gfx::Rect(20, 20, 60, 60);
    b.beginLayer(p);
    b.fillRect(gfx::Rect(30, 30, 10, 10), solid(shade, 0, 0));
    b.fillRect(gfx::Rect(60, 60, 10, 10), solid(0, 0, 1));
    b.endLayer();
    return b.finish();
  };
  DisplayListDamage damage;
  damage.update(list(0.2f), gfx::IntSize(200, 200), 1);
  DamageResult d = damage.update(list(0.8f), gfx::IntSize(200, 200), 1);
  EXPECT_TRUE(covers(d, gfx::IntRect(20, 20, 60, 60)));  // the blur spreads the change over the layer
}

TEST(Damage, SolidFillsGradientsAndImagesCompareByContent) {
  auto gradientFill = [](float second) {
    auto g = std::make_shared<gfx::Gradient>();
    g->stops = {{0, gfx::Color(1, 1, 1, 1)}, {1, gfx::Color(second, 0, 0, 1)}};
    gfx::Paint p;
    p.kind = gfx::Paint::Kind::Gradient;
    p.gradient = g;
    paint::FillRectItem item{gfx::Rect(0, 0, 10, 10), p};
    return paint::DisplayItem(item);
  };
  EXPECT_TRUE(displayItemsEqual(gradientFill(0.5f), gradientFill(0.5f)));
  EXPECT_TRUE(!displayItemsEqual(gradientFill(0.5f), gradientFill(0.6f)));
  EXPECT_TRUE(!displayItemsEqual(paint::DisplayItem(paint::SaveItem{}), paint::DisplayItem(paint::RestoreItem{})));
  paint::DrawCanvasBitmapItem canvas;
  EXPECT_TRUE(!displayItemsEqual(paint::DisplayItem(canvas), paint::DisplayItem(canvas)));  // a canvas draws in place: always changed
}

// The builder's way with the root scroller: every state segment of the scrolled content is a save, its own whole transform
// and a restore, and only the rows in view are recorded (the paint cull rect is the viewport).
RefPtr<const paint::DisplayList> segmented(float scroll, float thumbY = 10) {
  DisplayListBuilder b;
  b.fillRect(gfx::Rect(0, 0, 200, 300), solid(1, 1, 1));
  for (int i = 0; i < 40; ++i) {
    const float top = static_cast<float>(i * 20) - scroll;
    if (top + 15 < 0 || top > 300) continue;
    b.save();
    b.transform(gfx::AffineTransform::translation(0, -scroll));
    b.fillRect(gfx::Rect(10, static_cast<float>(i * 20), 100, 15), solid(0.2f, 0.3f, static_cast<float>(i) / 40));
    b.restore();
  }
  b.fillRoundedRect(gfx::RoundedRect{gfx::Rect(190, thumbY, 6, 40), {3, 3}, {3, 3}, {3, 3}, {3, 3}}, solid(0, 0, 0));
  return b.finish();
}

TEST(Damage, ARootScrollMovesEveryScrolledSegment) {
  DisplayListDamage damage;
  damage.update(segmented(0), gfx::IntSize(200, 300), 1, gfx::Point(0, 0));
  DamageResult d = damage.update(segmented(40, 30), gfx::IntSize(200, 300), 1, gfx::Point(0, 40));
  ASSERT_TRUE(d.kind == DamageResult::Kind::ScrollBlit && d.blit.has_value());
  EXPECT_EQ(d.blit->dy, -40);
  EXPECT_TRUE(covers(d, gfx::IntRect(0, 260, 200, 40)));   // what the scroll exposed
  EXPECT_TRUE(covers(d, gfx::IntRect(190, 0, 6, 10)));     // the thumb, which did not scroll, where the blit moved it
  EXPECT_TRUE(covers(d, gfx::IntRect(190, 30, 6, 40)));    // and where it is
  EXPECT_TRUE(area(d.rects) < 200 * 300 / 3);
  // Back up, by the same offsets.
  DamageResult back = damage.update(segmented(0), gfx::IntSize(200, 300), 1, gfx::Point(0, 0));
  ASSERT_TRUE(back.blit.has_value());
  EXPECT_EQ(back.blit->dy, 40);
  EXPECT_TRUE(covers(back, gfx::IntRect(0, 0, 200, 40)));
  EXPECT_TRUE(area(back.rects) < 200 * 300 / 3);
}

TEST(Damage, AnItemThatComesOrGoesDoesNotShiftTheOthers) {
  // A hover underline removed near the top and another added near the bottom damage those two places only.
  auto list = [](int underlined) {
    DisplayListBuilder b;
    for (int i = 0; i < 14; ++i) {
      b.fillRect(gfx::Rect(10, static_cast<float>(i * 20), 100, 15), solid(0.2f, 0.3f, static_cast<float>(i) / 14));
      if (i == underlined) b.fillRect(gfx::Rect(10, static_cast<float>(i * 20 + 16), 100, 1), solid(0, 0, 1));
    }
    return b.finish();
  };
  DisplayListDamage damage;
  damage.update(list(1), gfx::IntSize(200, 300), 1);
  DamageResult d = damage.update(list(12), gfx::IntSize(200, 300), 1);
  EXPECT_TRUE(d.kind == DamageResult::Kind::Partial);
  EXPECT_TRUE(covers(d, gfx::IntRect(10, 36, 100, 1)));
  EXPECT_TRUE(covers(d, gfx::IntRect(10, 256, 100, 1)));
  EXPECT_TRUE(area(d.rects) < 2 * 110 * 10);
}

TEST(Damage, ARecordingOfALargerAreaDamagesOnlyWhatItAdds) {
  // A larger interest rect records 900 more rows below and 300 above the 600 it had, and one row in the middle changed: far
  // more edits than one edit script takes. The rows recorded both times are not damaged (they kept their tiles).
  auto list = [](int first, int last, int changed) {
    DisplayListBuilder b;
    for (int i = first; i < last; ++i)
      b.fillRect(gfx::Rect(10, static_cast<float>(i * 20), 100, 15), solid(0.2f, i == changed ? 0.9f : 0.3f, static_cast<float>(i % 7) / 7));
    return b.finish();
  };
  DisplayListDamage damage;
  damage.changedRects(list(300, 900, -1));
  const std::vector<gfx::Rect> changed = damage.changedRects(list(0, 1800, 500));
  gfx::Rect inside;
  for (const gfx::Rect& r : changed)
    if (r.intersects(gfx::Rect(0, 300 * 20, 200, 600 * 20))) inside = inside.isEmpty() ? r : inside.unionRect(r);
  EXPECT_TRUE(inside == gfx::Rect(10, 500 * 20, 100, 15));
}

TEST(Damage, NothingInsideAGroupAtOpacityZeroDamages) {
  auto list = [](float shade, float opacity) {
    DisplayListBuilder b;
    b.fillRect(gfx::Rect(0, 0, 200, 300), solid(1, 1, 1));
    paint::LayerParams p;
    p.opacity = opacity;
    p.backdropFilters.push_back(gfx::FilterOp{gfx::FilterOp::Kind::Blur, 10});
    p.keepWhenEmpty = true;
    b.beginLayer(std::move(p));
    b.fillRect(gfx::Rect(20, 20, 50, 50), solid(shade, 0, 0));
    b.endLayer();
    b.fillRect(gfx::Rect(100, 200, 20, 20), solid(0, shade, 0));
    return b.finish();
  };
  DisplayListDamage damage;
  damage.update(list(0.2f, 0), gfx::IntSize(200, 300), 1);
  DamageResult d = damage.update(list(0.8f, 0), gfx::IntSize(200, 300), 1);
  // The hidden group's content changed and so did the square below: only the square, whatever the group's backdrop blur covers.
  EXPECT_TRUE(d.kind == DamageResult::Kind::Partial);
  EXPECT_TRUE(covers(d, gfx::IntRect(100, 200, 20, 20)));
  EXPECT_TRUE(area(d.rects) < 30 * 30);
  // Shown, the group damages what it holds.
  DamageResult shown = damage.update(list(0.8f, 1), gfx::IntSize(200, 300), 1);
  EXPECT_TRUE(covers(shown, gfx::IntRect(20, 20, 50, 50)));
}

TEST(Damage, RectangleAlgebra) {
  std::vector<gfx::IntRect> parts = subtractRect(gfx::IntRect(0, 0, 100, 100), gfx::IntRect(20, 20, 30, 30));
  EXPECT_EQ(parts.size(), 4u);
  EXPECT_EQ(area(parts), 100 * 100 - 30 * 30);
  EXPECT_EQ(subtractRect(gfx::IntRect(0, 0, 10, 10), gfx::IntRect(50, 50, 5, 5)).size(), 1u);
  EXPECT_TRUE(subtractRect(gfx::IntRect(0, 0, 10, 10), gfx::IntRect(-5, -5, 50, 50)).empty());
  std::vector<gfx::IntRect> rects{{0, 0, 10, 10}, {5, 5, 10, 10}, {100, 100, 4, 4}, {200, 0, 4, 4}, {0, 200, 4, 4}};
  mergeRects(rects, 8);
  EXPECT_EQ(rects.size(), 4u);  // only the two that overlap become one
  mergeRects(rects, 2);
  EXPECT_EQ(rects.size(), 2u);
  std::vector<gfx::IntRect> empties{{0, 0, 0, 5}, {1, 1, 4, 4}};
  mergeRects(empties, 3);
  EXPECT_EQ(empties.size(), 1u);
  // A wide strip and a tall column touching it would make a union of mostly undamaged pixels: they stay two.
  std::vector<gfx::IntRect> strip{{0, 0, 1000, 100}, {0, 100, 100, 900}};
  mergeRects(strip, 6);
  EXPECT_EQ(strip.size(), 2u);
  std::vector<gfx::IntRect> inside{{0, 0, 100, 100}, {10, 10, 5, 5}};
  mergeRects(inside, 6);
  EXPECT_EQ(inside.size(), 1u);
}

// --- SDL mapping --------------------------------------------------------------------------------------------------------

TEST(SdlInput, LettersAreRawKeydownsWithTheirTextToCome) {
  PlatformKeyEvent a = sdlinput::keyEvent(keyEvent(true, SDL_SCANCODE_A, SDLK_a).key);
  EXPECT_TRUE(a.type == PlatformKeyEvent::RawDown);
  EXPECT_EQ(a.key, String("a"));
  EXPECT_EQ(a.code, String("KeyA"));
  EXPECT_EQ(a.legacyKeyCode, 65);
  PlatformKeyEvent shifted = sdlinput::keyEvent(keyEvent(true, SDL_SCANCODE_A, SDLK_a, KMOD_LSHIFT).key);
  EXPECT_EQ(shifted.key, String("A"));
  EXPECT_EQ(shifted.modifiers, static_cast<uint32_t>(kModifierShift));
  PlatformKeyEvent caps = sdlinput::keyEvent(keyEvent(true, SDL_SCANCODE_A, SDLK_a, KMOD_CAPS).key);
  EXPECT_EQ(caps.key, String("A"));
  PlatformKeyEvent bang = sdlinput::keyEvent(keyEvent(true, SDL_SCANCODE_1, SDLK_1, KMOD_LSHIFT).key);
  EXPECT_EQ(bang.key, String("!"));
  EXPECT_EQ(bang.code, String("Digit1"));
}

TEST(SdlInput, NamedKeysEnterAndShortcutsAreDownEvents) {
  PlatformKeyEvent enter = sdlinput::keyEvent(keyEvent(true, SDL_SCANCODE_RETURN, SDLK_RETURN).key);
  EXPECT_TRUE(enter.type == PlatformKeyEvent::Down);
  EXPECT_EQ(enter.key, String("Enter"));
  EXPECT_EQ(enter.text, String("\r"));
  PlatformKeyEvent left = sdlinput::keyEvent(keyEvent(true, SDL_SCANCODE_LEFT, SDLK_LEFT).key);
  EXPECT_TRUE(left.type == PlatformKeyEvent::Down);
  EXPECT_EQ(left.key, String("ArrowLeft"));
  EXPECT_TRUE(left.text.isEmpty());
  PlatformKeyEvent copy = sdlinput::keyEvent(keyEvent(true, SDL_SCANCODE_C, SDLK_c, KMOD_LGUI).key);
  EXPECT_TRUE(copy.type == PlatformKeyEvent::Down);  // a command key types nothing
  EXPECT_EQ(copy.modifiers, static_cast<uint32_t>(kModifierMeta));
  PlatformKeyEvent shiftKey = sdlinput::keyEvent(keyEvent(true, SDL_SCANCODE_LSHIFT, SDLK_LSHIFT, KMOD_LSHIFT).key);
  EXPECT_EQ(shiftKey.key, String("Shift"));
  EXPECT_EQ(shiftKey.location, 1u);
  PlatformKeyEvent f5 = sdlinput::keyEvent(keyEvent(true, SDL_SCANCODE_F5, SDLK_F5).key);
  EXPECT_EQ(f5.key, String("F5"));
  PlatformKeyEvent up = sdlinput::keyEvent(keyEvent(false, SDL_SCANCODE_A, SDLK_a).key);
  EXPECT_TRUE(up.type == PlatformKeyEvent::Up);
  PlatformKeyEvent repeat = sdlinput::keyEvent(keyEvent(true, SDL_SCANCODE_A, SDLK_a, 0, true).key);
  EXPECT_TRUE(repeat.repeat);
}

TEST(SdlInput, ForeignLayoutKeysUseTheKeycode) {
  PlatformKeyEvent e = sdlinput::keyEvent(keyEvent(true, SDL_SCANCODE_LEFTBRACKET, 0x00e9).key);  // e acute on a French layout
  EXPECT_EQ(e.code, String("BracketLeft"));
  EXPECT_EQ(e.key, String(u"é"));
  PlatformKeyEvent emoji = sdlinput::keyEvent(keyEvent(true, SDL_SCANCODE_A, 0x1F600).key);
  EXPECT_EQ(emoji.key.length(), 2u);  // a surrogate pair
}

TEST(SdlInput, TextEventsCarryThePrecedingKey) {
  PlatformKeyEvent key = sdlinput::keyEvent(keyEvent(true, SDL_SCANCODE_H, SDLK_h).key);
  PlatformKeyEvent text = sdlinput::textEvent("h", &key, 0);
  EXPECT_TRUE(text.type == PlatformKeyEvent::Char);
  EXPECT_EQ(text.text, String("h"));
  EXPECT_EQ(text.code, String("KeyH"));
  EXPECT_EQ(text.legacyKeyCode, 72);
  PlatformKeyEvent bare = sdlinput::textEvent("\xE2\x82\xAC", nullptr, 0);  // the euro sign
  EXPECT_EQ(bare.text, String(u"€"));
  EXPECT_TRUE(bare.code.isEmpty());
}

TEST(SdlInput, ButtonsAndModifiers) {
  EXPECT_EQ(sdlinput::pointerButton(SDL_BUTTON_LEFT), 0);
  EXPECT_EQ(sdlinput::pointerButton(SDL_BUTTON_MIDDLE), 1);
  EXPECT_EQ(sdlinput::pointerButton(SDL_BUTTON_RIGHT), 2);
  EXPECT_EQ(sdlinput::pointerButton(SDL_BUTTON_X1), 3);
  EXPECT_EQ(sdlinput::pointerButton(SDL_BUTTON_X2), 4);
  EXPECT_EQ(sdlinput::buttonsFrom(SDL_BUTTON_LMASK | SDL_BUTTON_RMASK), 3);  // left 1, right 2
  EXPECT_EQ(sdlinput::buttonsFrom(SDL_BUTTON_MMASK | SDL_BUTTON_X2MASK), 4 | 16);
  EXPECT_EQ(sdlinput::modifiersFrom(KMOD_LSHIFT | KMOD_RALT | KMOD_LGUI | KMOD_RCTRL), static_cast<uint32_t>(kModifierShift | kModifierAlt | kModifierMeta | kModifierControl));
  EXPECT_TRUE(sdlinput::hasPrimaryModifier(
#ifdef __APPLE__
      KMOD_LGUI
#else
      KMOD_LCTRL
#endif
      ));
}

TEST(SdlInput, WheelLinesPixelsAndDirection) {
  sdlinput::WheelMapper mapper;
  SDL_MouseWheelEvent e{};
  e.preciseY = -2;  // a notch away from the user: the page scrolls down
  PlatformWheelEvent lines = mapper.map(e, gfx::Point(5, 6), 1, 0, 100.0);
  EXPECT_TRUE(!lines.precise);
  EXPECT_EQ(lines.deltaY, 2.0);
  EXPECT_EQ(lines.position.x, 5.f);
  EXPECT_EQ(lines.buttons, 1);
  e.preciseY = 0.75f;  // a trackpad delta, scaled by SDL's 0.1: 7.5 CSS pixels
  e.preciseX = 0.3f;
  PlatformWheelEvent pixels = mapper.map(e, gfx::Point(), 0, 0, 200.0);
  EXPECT_TRUE(pixels.precise);
  EXPECT_EQ(pixels.deltaY, -7.5);
  EXPECT_TRUE(std::fabs(pixels.deltaX - 3.0) < 1e-4);
  // A rapid run of whole-number notches stays lines, however fast, and a large whole delta too.
  sdlinput::WheelMapper run;
  e.preciseX = 0;
  e.preciseY = -1;
  bool precise = false;
  for (int i = 0; i < 8; ++i) precise |= run.map(e, gfx::Point(), 0, 0, 300.0 + i * 0.005).precise;
  EXPECT_TRUE(!precise);
  e.preciseY = -40;
  PlatformWheelEvent big = run.map(e, gfx::Point(), 0, 0, 1.0);
  EXPECT_TRUE(!big.precise);
  EXPECT_EQ(big.deltaY, 40.0);
}

TEST(SdlInput, CursorKeywords) {
  EXPECT_TRUE(sdlinput::cursorFor(u"pointer").cursor == SDL_SYSTEM_CURSOR_HAND);
  EXPECT_TRUE(sdlinput::cursorFor(u"text").cursor == SDL_SYSTEM_CURSOR_IBEAM);
  EXPECT_TRUE(sdlinput::cursorFor(u"col-resize").cursor == SDL_SYSTEM_CURSOR_SIZEWE);
  EXPECT_TRUE(sdlinput::cursorFor(u"nwse-resize").cursor == SDL_SYSTEM_CURSOR_SIZENWSE);
  EXPECT_TRUE(sdlinput::cursorFor(u"not-allowed").cursor == SDL_SYSTEM_CURSOR_NO);
  EXPECT_TRUE(sdlinput::cursorFor(u"none").hidden);
  EXPECT_TRUE(sdlinput::cursorFor(u"default").cursor == SDL_SYSTEM_CURSOR_ARROW);
  EXPECT_TRUE(sdlinput::cursorFor(u"no-such-cursor").cursor == SDL_SYSTEM_CURSOR_ARROW);
}

TEST(SdlInput, ScancodeTable) {
  EXPECT_EQ(std::string(sdlinput::codeForScancode(SDL_SCANCODE_Z)), "KeyZ");
  EXPECT_EQ(std::string(sdlinput::codeForScancode(SDL_SCANCODE_0)), "Digit0");
  EXPECT_EQ(std::string(sdlinput::codeForScancode(SDL_SCANCODE_F24)), "F24");
  EXPECT_EQ(std::string(sdlinput::codeForScancode(SDL_SCANCODE_KP_7)), "Numpad7");
  EXPECT_EQ(std::string(sdlinput::codeForScancode(SDL_SCANCODE_RGUI)), "MetaRight");
  EXPECT_TRUE(sdlinput::codeForScancode(SDL_SCANCODE_UNKNOWN) == nullptr);
  // Every code the table names is one the key tables know.
  for (int s = 0; s < SDL_NUM_SCANCODES; ++s)
    if (s < SDL_SCANCODE_F13 || s > SDL_SCANCODE_F24)  // F13 to F24 are not in the key tables: the code is the key
    if (const char* code = sdlinput::codeForScancode(static_cast<SDL_Scancode>(s))) {
      EXPECT_TRUE(keys::infoForCode(String(code).view()) != nullptr) << code;
    }
}

// --- the address strip --------------------------------------------------------------------------------------------------

TEST(AddressStrip, LocationFromTypedText) {
  auto loc = [](const char* s) { return locationFromInput(String::fromUtf8(s)); };
  EXPECT_EQ(*loc("example.com"), "https://example.com");
  EXPECT_TRUE(!loc("  example.com/a b ").has_value());  // whitespace inside: not an address
  EXPECT_EQ(*loc("example.com/path?q=1#f"), "https://example.com/path?q=1#f");
  EXPECT_EQ(*loc("localhost:8080/x"), "http://localhost:8080/x");
  EXPECT_EQ(*loc("127.0.0.1:3000"), "http://127.0.0.1:3000");
  EXPECT_EQ(*loc("example.com:8443"), "https://example.com:8443");
  EXPECT_EQ(*loc("http://a.example/"), "http://a.example/");
  EXPECT_EQ(*loc("https://a.example"), "https://a.example");
  EXPECT_EQ(*loc("about:blank"), "about:blank");
  EXPECT_EQ(*loc("file:///tmp/x.html"), "file:///tmp/x.html");
  EXPECT_EQ(*loc("/tmp/x.html"), "/tmp/x.html");
  EXPECT_EQ(*loc("data:text/html,hello world"), "data:text/html,hello world");
  EXPECT_TRUE(!loc("").has_value());
  EXPECT_TRUE(!loc("   ").has_value());
  EXPECT_TRUE(!loc("two words").has_value());
}

namespace {
struct Strip {
  String clipboard;
  AddressStrip strip{{[this] { return clipboard; }, [this](const String& s) { clipboard = s; }}};
  Strip() {
    strip.setWidth(600);
    strip.setLocation(String("https://example.com/"));
  }
  AddressStrip::KeyResult key(const char* name, uint32_t mods = 0) {
    PlatformKeyEvent e;
    e.type = PlatformKeyEvent::Down;
    e.key = String(name);
    e.modifiers = mods;
    return strip.handleKey(e);
  }
};
}  // namespace

TEST(AddressStrip, EditingSelectsTypesAndNavigates) {
  Strip s;
  EXPECT_TRUE(!s.key("a").consumed);  // not editing: the page gets keys
  s.strip.beginEditing(true);
  EXPECT_TRUE(s.strip.editing());
  EXPECT_EQ(s.strip.selectedText(), String("https://example.com/"));
  s.strip.insertText(String("rust-lang.org"));
  EXPECT_EQ(s.strip.text(), String("rust-lang.org"));
  s.key("ArrowLeft");
  s.key("Backspace");
  EXPECT_EQ(s.strip.text(), String("rust-lang.og"));
  AddressStrip::KeyResult r = s.key("Enter");
  ASSERT_TRUE(r.navigate.has_value());
  EXPECT_EQ(*r.navigate, "https://rust-lang.og");
  EXPECT_TRUE(!s.strip.editing());
}

TEST(AddressStrip, EscapeRestoresTheAddress) {
  Strip s;
  s.strip.beginEditing(true);
  s.strip.insertText(String("garbage"));
  AddressStrip::KeyResult r = s.key("Escape");
  EXPECT_TRUE(r.cancelled);
  EXPECT_TRUE(!s.strip.editing());
  EXPECT_EQ(s.strip.text(), String("https://example.com/"));
  s.strip.setLocation(String("https://b.example/"));
  EXPECT_EQ(s.strip.text(), String("https://b.example/"));
}

TEST(AddressStrip, CaretMotionSelectionAndWords) {
  Strip s;
  s.strip.beginEditing(false);
  s.strip.setSelection(0, 0);
  s.key("ArrowRight", kModifierAlt);  // a word right: past "https"
  EXPECT_EQ(s.strip.caret(), 5u);
  s.key("ArrowRight", kModifierShift);
  EXPECT_EQ(s.strip.anchor(), 5u);
  EXPECT_EQ(s.strip.caret(), 6u);
  EXPECT_EQ(s.strip.selectedText(), String(":"));
  s.key("End");
  EXPECT_EQ(s.strip.caret(), s.strip.text().length());
  s.key("ArrowLeft", kModifierMeta);
  EXPECT_EQ(s.strip.caret(), 0u);
  s.key("Delete", kModifierAlt);  // delete a word forward
  EXPECT_EQ(s.strip.text(), String("://example.com/"));
  s.key("a", kModifierMeta);
  EXPECT_EQ(s.strip.selectedText(), s.strip.text());
}

TEST(AddressStrip, ClipboardAndSurrogates) {
  Strip s;
  s.strip.beginEditing(true);
  s.key("c", kModifierMeta);
  EXPECT_EQ(s.clipboard, String("https://example.com/"));
  s.key("x", kModifierMeta);
  EXPECT_EQ(s.strip.text(), String(""));
  s.clipboard = String("pasted\ntext");
  s.key("v", kModifierMeta);
  EXPECT_EQ(s.strip.text(), String("pastedtext"));  // control characters are dropped
  s.strip.insertText(String(u"\U0001F600"));       // one code point, two code units
  EXPECT_EQ(s.strip.caret(), 12u);
  s.key("Backspace");
  EXPECT_EQ(s.strip.text(), String("pastedtext"));
  s.strip.insertText(String(u"é"));  // a letter with a combining accent is one character
  s.key("Backspace");
  EXPECT_EQ(s.strip.text(), String("pastedtext"));
}

TEST(AddressStrip, PointerHitTestingAndButtons) {
  Strip s;
  EXPECT_TRUE(s.strip.hitTest(gfx::Point(22, 20)) == StripPart::Back);
  EXPECT_TRUE(s.strip.hitTest(gfx::Point(54, 20)) == StripPart::Forward);
  EXPECT_TRUE(s.strip.hitTest(gfx::Point(86, 20)) == StripPart::Reload);
  EXPECT_TRUE(s.strip.hitTest(gfx::Point(300, 20)) == StripPart::Field);
  EXPECT_TRUE(s.strip.hitTest(gfx::Point(300, 2)) == StripPart::None);
  s.strip.mouseDown(gfx::Point(22, 20), 1);
  EXPECT_TRUE(s.strip.mouseUp(gfx::Point(22, 20)) == StripPart::Back);
  s.strip.mouseDown(gfx::Point(22, 20), 1);
  EXPECT_TRUE(s.strip.mouseUp(gfx::Point(300, 20)) == StripPart::None);  // released elsewhere: no click
  s.strip.mouseDown(gfx::Point(300, 20), 1);
  EXPECT_TRUE(s.strip.editing());  // the first click in the field selects the address
  EXPECT_EQ(s.strip.selectedText(), String("https://example.com/"));
  s.strip.mouseUp(gfx::Point(300, 20));
  s.strip.mouseDown(gfx::Point(136, 20), 1);  // a click inside the text places the caret
  EXPECT_EQ(s.strip.anchor(), s.strip.caret());
  EXPECT_TRUE(s.strip.caret() > 0 && s.strip.caret() < s.strip.text().length());
  s.strip.mouseMove(gfx::Point(400, 20), true);
  EXPECT_TRUE(s.strip.anchor() != s.strip.caret());  // dragging selects
  s.strip.mouseUp(gfx::Point(400, 20));
}

TEST(AddressStrip, PaintsAndAnimates) {
  Strip s;
  StripState state;
  RefPtr<const paint::DisplayList> idle = s.strip.paint(state);
  ASSERT_TRUE(idle != nullptr);
  EXPECT_TRUE(idle->items().size() >= 8);
  EXPECT_EQ(s.strip.animationPhase(state), -1);
  state.loading = true;
  s.strip.setTime(1.0);
  int a = s.strip.animationPhase(state);
  s.strip.setTime(1.1);
  EXPECT_TRUE(s.strip.animationPhase(state) != a);
  RefPtr<const paint::DisplayList> loading = s.strip.paint(state);
  EXPECT_TRUE(loading->items().size() > idle->items().size());  // the indicator bar
  state.loading = false;
  s.strip.beginEditing(true);
  s.strip.setComposition(String(u"あ"));
  EXPECT_TRUE(s.strip.composing());
  s.strip.setTime(0);
  RefPtr<const paint::DisplayList> editing = s.strip.paint(state);
  EXPECT_TRUE(editing->items().size() > 10);
  s.strip.insertText(String("x"));
  EXPECT_TRUE(!s.strip.composing());
  s.strip.setWidth(50);  // a width that leaves no room for the field must not crash
  EXPECT_TRUE(s.strip.paint(state) != nullptr);
  s.strip.setWidth(0);
  EXPECT_TRUE(s.strip.paint(state) != nullptr);
}

// --- the window ---------------------------------------------------------------------------------------------------------

namespace {
struct Win {
  InteractiveWindow window;
  OffscreenPresenter* off = nullptr;
  uint64_t rastered = 0;
  static InteractiveOptions options() {
    InteractiveOptions o;
    o.smoke = true;
    o.windowWidth = 400;
    o.windowHeight = 340;
    return o;
  }
  Win() : window(options()) {
    initializeEngine();
    std::unique_ptr<OffscreenPresenter> p = createOffscreenPresenter(gfx::IntSize(400, 340), 2);
    off = p.get();
    window.attachPresenter(std::move(p));
  }
  void load(const std::string& html) {
    window.page().loadHTML(String::fromUtf8(html), url::URL::parse(std::string_view("file:///tmp/")));
    window.pumpUntil([&] { return window.page().isLoadComplete(); }, 10);
    window.renderNow();
  }
  SDL_Event motion(int x, int y) {
    SDL_Event e{};
    e.type = SDL_MOUSEMOTION;
    e.motion.x = x;
    e.motion.y = y;
    return e;
  }
};
}  // namespace

TEST(InteractiveWindow, PaintsAtTheDrawableSizeBelowTheStrip) {
  Win w;
  w.load("<body style='margin:0;background:#c00'><p>hello</p>");
  EXPECT_EQ(w.window.deviceScaleFactor(), 2.f);
  EXPECT_EQ(w.window.viewportSize(), gfx::IntSize(400, 300));
  RefPtr<gfx::Bitmap> c = w.window.composite();
  ASSERT_TRUE(c != nullptr);
  EXPECT_EQ(c->width(), 800);
  EXPECT_EQ(c->height(), 680);
  gfx::Color page = c->pixel(400, 400);
  EXPECT_TRUE(page.r > 0.7f && page.g < 0.2f);  // the page's red
  gfx::Color strip = c->pixel(700, 20);
  EXPECT_TRUE(strip.g > 0.9f && strip.b > 0.9f);  // the strip's own colours above it
  EXPECT_TRUE(w.off->presentCount() > 0);
  EXPECT_EQ(w.window.fullRepaintDifference(), 0u);
}

TEST(InteractiveWindow, ResizeRelaysOutWithoutLosingTheContent) {
  Win w;
  w.load("<body style='margin:0;background:#080'><p id=p>hello</p>");
  w.off->resizeWindow(gfx::IntSize(500, 440));
  SDL_Event e{};
  e.type = SDL_WINDOWEVENT;
  e.window.event = SDL_WINDOWEVENT_SIZE_CHANGED;
  w.window.handleEvent(e);
  w.window.step();
  EXPECT_EQ(w.window.viewportSize(), gfx::IntSize(500, 400));
  RefPtr<gfx::Bitmap> c = w.window.composite();
  EXPECT_EQ(c->width(), 1000);
  EXPECT_EQ(c->height(), 880);
  gfx::Color corner = c->pixel(990, 870);
  EXPECT_TRUE(corner.g > 0.4f && corner.r < 0.1f);  // the new area is painted, not left blank
  EXPECT_EQ(w.window.fullRepaintDifference(), 0u);
}

TEST(InteractiveWindow, TitleCursorFocusAndQuit) {
  Win w;
  w.load("<title>Hello title</title><body style='margin:0'><a id=a href='#x' style='display:block;height:50px'>link</a>");
  w.window.step();
  EXPECT_EQ(w.off->title(), "Hello title");
  SDL_Event over = w.motion(10, 40 + 10);
  w.window.handleEvent(over);
  w.window.step();
  EXPECT_TRUE(w.off->cursor().cursor == SDL_SYSTEM_CURSOR_HAND);
  SDL_Event strip = w.motion(300, 20);  // the field of the strip
  w.window.handleEvent(strip);
  w.window.step();
  EXPECT_TRUE(w.off->cursor().cursor == SDL_SYSTEM_CURSOR_IBEAM);
  SDL_Event lost{};
  lost.type = SDL_WINDOWEVENT;
  lost.window.event = SDL_WINDOWEVENT_FOCUS_LOST;
  w.window.handleEvent(lost);
  EXPECT_TRUE(!w.window.page().focusController().isFocused());
  lost.window.event = SDL_WINDOWEVENT_FOCUS_GAINED;
  w.window.handleEvent(lost);
  EXPECT_TRUE(w.window.page().focusController().isFocused());
  SDL_Event quit{};
  quit.type = SDL_QUIT;
  w.window.handleEvent(quit);
  EXPECT_TRUE(w.window.quitRequested());
}

TEST(InteractiveWindow, AddressShortcutsAndTheClipboard) {
  Win w;
  w.load("<title>T</title><body>x");
  const uint16_t primary =
#ifdef __APPLE__
      KMOD_LGUI;
#else
      KMOD_LCTRL;
#endif
  w.window.handleEvent(keyEvent(true, SDL_SCANCODE_L, SDLK_l, primary));
  EXPECT_TRUE(w.window.strip().editing());
  EXPECT_TRUE(!w.window.page().focusController().isFocused());
  SDL_Event text{};
  text.type = SDL_TEXTINPUT;
  std::strcpy(text.text.text, "abc");
  w.window.handleEvent(text);
  EXPECT_EQ(w.window.strip().text(), String("abc"));
  w.window.handleEvent(keyEvent(true, SDL_SCANCODE_ESCAPE, SDLK_ESCAPE));
  EXPECT_TRUE(!w.window.strip().editing());
  // What the page copies reaches the system clipboard, and the page pastes what the system holds.
  Editor::setClipboardText(String("from the page"));
  w.window.step();
  EXPECT_EQ(w.off->clipboardText(), "from the page");
  w.off->setClipboardText("from the system");
  w.window.handleEvent(keyEvent(true, SDL_SCANCODE_V, SDLK_v, primary));
  EXPECT_EQ(Editor::clipboardText(), String("from the system"));
  w.window.handleEvent(keyEvent(true, SDL_SCANCODE_Q, SDLK_q, primary));
  EXPECT_TRUE(w.window.quitRequested());
}

TEST(InteractiveWindow, IncrementalPaintingEqualsAFullRepaint) {
  Win w;
  w.load("<body style='margin:0'><div id=d style='height:2000px;background:linear-gradient(#fff,#8af)'>"
         "<p style='margin:20px'>text</p><a href='#z' style='display:block;margin:20px;width:100px;background:#eee'>hover me</a></div>");
  for (int i = 0; i < 3; ++i) {
    SDL_Event e = w.motion(30, 40 + 100 + i * 3);
    w.window.handleEvent(e);
    w.window.renderNow();
  }
  SDL_Event wheel{};
  wheel.type = SDL_MOUSEWHEEL;
  wheel.wheel.preciseY = -30.5f;  // pixels, as a trackpad
  wheel.wheel.mouseX = 100;
  wheel.wheel.mouseY = 100;
  w.window.handleEvent(wheel);
  w.window.pumpUntil([] { return false; }, 0.3);
  w.window.renderNow();
  EXPECT_EQ(w.window.fullRepaintDifference(), 0u);
  EXPECT_TRUE(w.window.stats().frames > 3);
}

// html_view paints with the viewport as cull rect: a filter whose output reaches into the viewport from content outside it
// must still be painted (a drop shadow offset into view; scrolled so that the source lies above the viewport).
namespace {
void expectGreenShadowInView(const std::string& source) {
  Win w;
  w.load("<body style='margin:0;height:6000px'>" + source);
  Frame& frame = w.window.page().mainFrame();
  frame.layoutView().viewportScroller().setScrollOffset(gfx::Point(0, 1500), layout::ScrollType::Programmatic);
  frame.invalidatePaint();
  w.window.renderNow();
  EXPECT_EQ(w.window.cullDifference(), 0u);
  EXPECT_EQ(w.window.fullRepaintDifference(), 0u);
  gfx::Color shadow = w.window.composite()->pixel(40, (1670 - 1500 + 40) * 2);  // document y 1670, below the strip
  EXPECT_TRUE(shadow.g > 0.4f && shadow.r < 0.1f);
}
}  // namespace

TEST(InteractiveWindow, ViewportCullingKeepsAnHTMLFilterReachingIn) {
  expectGreenShadowInView("<div style='position:absolute;top:1250px;width:40px;height:40px;background:red;filter:drop-shadow(0 400px 0 green)'></div>");
}

TEST(InteractiveWindow, ViewportCullingKeepsAnSVGFilterReachingIn) {
  expectGreenShadowInView("<svg style='position:absolute;top:1300px' width=300 height=900 overflow=visible>"
                          "<rect x=0 y=-50 width=40 height=40 fill=red style='filter:drop-shadow(0 400px 0 green)'/></svg>");
}

TEST(InteractiveWindow, NewWindowRequestsAreRecordedNotLostInSmokeMode) {
  Win w;
  w.load("<body>x");
  w.window.openNewWindow(url::URL::parse(std::string_view("https://example.com/")));
  ASSERT_EQ(w.window.newWindowRequests().size(), 1u);
  EXPECT_EQ(w.window.newWindowRequests()[0], "https://example.com/");
}

// --- compositing (docs/design/compositor.md): the window's own compositor on one thread -----------------------------------

namespace {

// A trackpad wheel of `pixels` CSS px down (negative: up) at the middle of the page, taken by the compositor when it can; then
// the engine's rendering update that learns the offset and commits.
void wheelAndSettle(Win& w, float pixels, int x = 200, int y = 180) {
  SDL_Event e{};
  e.type = SDL_MOUSEWHEEL;
  e.wheel.preciseY = -pixels / 10.0f;
  if (std::fabs(e.wheel.preciseY - std::round(e.wheel.preciseY)) < 0.01f) e.wheel.preciseY += pixels > 0 ? -0.025f : 0.025f;  // a pixel delta
  e.wheel.mouseX = x;
  e.wheel.mouseY = y;
  w.window.handleEvent(e);
  w.window.renderNow();
  w.window.renderNow();   // the frame after the scroll pauses: the patches over the overlay layers (compositor.md §3)
}

int scrollTop(Win& w) { return static_cast<int>(w.window.page().mainFrame().layoutView().viewportScroller().scrollOffset().y); }

std::vector<compositor::LayerKind> layerKinds(Win& w) {
  std::vector<compositor::LayerKind> kinds;
  for (const compositor::LayerSpec& l : w.window.compositor()->lastCommit().layers) kinds.push_back(l.kind);
  return kinds;
}

// After each scroll settles, the composed frame is exactly a full repaint at that offset and the recording culled to the
// interest rect paints what an unculled paint does (the brief's adversarial pages).
void expectExactWhileScrolling(Win& w, std::initializer_list<float> steps) {
  for (float step : steps) {
    wheelAndSettle(w, step);
    gfx::IntRect where;
    const uint64_t repaint = w.window.fullRepaintDifference(&where);
    if (repaint) std::fprintf(stderr, "  scrollTop %d: %llu px differ from a full repaint in %d,%d %dx%d\n", scrollTop(w),
                              static_cast<unsigned long long>(repaint), where.x, where.y, where.width, where.height);
    EXPECT_EQ(repaint, 0u);
    const uint64_t cull = w.window.cullDifference(&where);
    if (cull) std::fprintf(stderr, "  scrollTop %d: %llu px differ from an unculled paint in %d,%d %dx%d\n", scrollTop(w),
                           static_cast<unsigned long long>(cull), where.x, where.y, where.width, where.height);
    EXPECT_EQ(cull, 0u);
  }
}

}  // namespace

TEST(Compositor, AScrollIsTheCompositorsAndPaintsNothing) {
  Win w;
  w.load("<body style='margin:0'><div style='height:6000px;background:linear-gradient(#fff,#468)'><p>top</p></div>");
  ASSERT_TRUE(w.window.compositor() != nullptr);
  EXPECT_TRUE(w.window.compositor()->isLayered());
  const uint64_t paints = w.window.page().mainFrame().paintCount();
  wheelAndSettle(w, 300);
  EXPECT_EQ(scrollTop(w), 300);                                    // the engine learned the compositor's offset
  EXPECT_EQ(w.window.compositor()->scrollOffset().y, 300.0f);
  EXPECT_EQ(w.window.page().mainFrame().paintCount(), paints);     // and recorded nothing: the layers hold the content
  EXPECT_TRUE(w.window.compositor()->isSettled());
  EXPECT_EQ(w.window.fullRepaintDifference(), 0u);
}

TEST(Compositor, FixedStickyAndScrollbarAreLayersOfTheirOwn) {
  Win w;
  w.load("<style>body{margin:0}header{position:fixed;top:0;left:0;right:0;height:40px;background:rgba(20,40,200,.8);z-index:2}"
         "h2{position:sticky;top:40px;background:#fd8;margin:0;height:30px}section{height:900px;border-bottom:1px solid #888}</style>"
         "<header>fixed</header><section><h2>one</h2></section><section><h2>two</h2></section><section><h2>three</h2></section>");
  const std::vector<compositor::LayerKind> kinds = layerKinds(w);
  ASSERT_TRUE(!kinds.empty());
  EXPECT_TRUE(kinds[0] == compositor::LayerKind::Contents);
  EXPECT_TRUE(std::count(kinds.begin(), kinds.end(), compositor::LayerKind::Sticky) == 3);
  EXPECT_TRUE(std::count(kinds.begin(), kinds.end(), compositor::LayerKind::Fixed) >= 1);
  EXPECT_TRUE(std::count(kinds.begin(), kinds.end(), compositor::LayerKind::Scrollbar) == 1);
  expectExactWhileScrolling(w, {150, 700, 655, -400, 1200});
}

TEST(Compositor, FramesThatChangeNothingPaintNothing) {
  // A requestAnimationFrame loop that changes nothing and an animation that holds its value render frames, not paints (many
  // pages keep such a loop running); a loop that changes a style paints every frame.
#if CPP_HTML_HAVE_BINDINGS
  initializeEngine();
  web::bindings::initialize();
#else
  return;
#endif
  for (const bool draw : {false, true}) {
    Win w;
    w.load(std::string("<style>@keyframes hold{from,to{opacity:.5}}#h{animation:hold 1s infinite;height:40px;background:#48c}</style>"
                       "<div id=h></div><p id=c>c</p><script>var n=0;function f(){n++;") +
           (draw ? "document.getElementById('c').style.color=n%2?'red':'blue';" : "") +
           "requestAnimationFrame(f)}requestAnimationFrame(f)</script>");
    w.window.pumpUntil([] { return false; }, 0.15);
    const uint64_t frames = w.window.stats().frames, paints = w.window.page().mainFrame().paintCount();
    w.window.pumpUntil([] { return false; }, 0.3);
    EXPECT_TRUE(w.window.stats().frames >= frames + 5);
    if (draw) EXPECT_TRUE(w.window.page().mainFrame().paintCount() >= paints + 5);
    else EXPECT_EQ(w.window.page().mainFrame().paintCount(), paints);
    EXPECT_EQ(w.window.fullRepaintDifference(), 0u);
  }
}

TEST(Compositor, PatchesOverStickyLayersWaitForTheScrollToPause) {
  Win w;
  w.load("<style>body{margin:0}h2{position:sticky;top:0;background:#fd8;margin:0;height:30px}section{height:900px}</style>"
         "<section><h2>one</h2></section><section><h2>two</h2></section>");
  SDL_Event e{};
  e.type = SDL_MOUSEWHEEL;
  e.wheel.preciseY = -12.025f;
  e.wheel.mouseX = 200;
  e.wheel.mouseY = 180;
  w.window.handleEvent(e);
  w.window.renderNow();   // the engine's frame at the new offset: the sticky heading is drawn from its layer
  EXPECT_TRUE(w.window.compositor()->lastCommit().patchesPartial);
  EXPECT_TRUE(w.window.frameRequested());   // the frame that makes the patches is due once the scroll pauses
  w.window.renderNow();
  EXPECT_TRUE(!w.window.compositor()->lastCommit().patchesPartial);
  EXPECT_EQ(w.window.fullRepaintDifference(), 0u);
}

TEST(Compositor, AScrollerInsideWithStickyItemsStaysExact) {
  Win w;
  w.load("<style>body{margin:0;height:4000px}#s{overflow:auto;height:200px;width:300px;margin:60px 20px}"
         "#s h3{position:sticky;top:0;background:#cfc;margin:0}#s p{height:300px;margin:0}</style>"
         "<div id=s><h3>a</h3><p>1</p><h3>b</h3><p>2</p></div><p>below</p>");
  EXPECT_TRUE(w.window.compositor()->isLayered());
  // A wheel over the inner scroller is the engine's (the compositor scrolls the root alone): the scroller moves, the root not.
  wheelAndSettle(w, 150, 100, static_cast<int>(AddressStrip::kHeight) + 60 + 100);
  EXPECT_EQ(scrollTop(w), 0);
  EXPECT_EQ(w.window.fullRepaintDifference(), 0u);
  EXPECT_EQ(w.window.cullDifference(), 0u);
  expectExactWhileScrolling(w, {120, 333, -90});
}

TEST(Compositor, AWheelAlongAnAxisAScrollerCannotMoveInIsTheCompositors) {
  Win w;
  w.load("<style>body{margin:0;height:4000px}#h{overflow-x:auto;overflow-y:hidden;width:300px;height:120px;margin:60px 20px;"
         "white-space:nowrap}#h div{display:inline-block;width:400px;height:100px;background:#8cf}</style><div id=h><div>a</div><div>b</div></div>");
  EXPECT_TRUE(w.window.compositor()->isLayered());
  const uint64_t toEngine = w.window.compositor()->mainThreadWheels();
  // Vertical, over a scroller that moves only horizontally: it chains to the root, which the compositor scrolls.
  wheelAndSettle(w, 150, 100, static_cast<int>(AddressStrip::kHeight) + 60 + 50);
  EXPECT_EQ(scrollTop(w), 150);
  EXPECT_EQ(w.window.compositor()->mainThreadWheels(), toEngine);
  EXPECT_EQ(w.window.fullRepaintDifference(), 0u);
}

TEST(Compositor, AWheelOverAnOverflowHiddenBoxIsTheCompositors) {
  Win w;   // overflow: hidden scrolls from script only (CSS Overflow 3 §3.1): a wheel over it scrolls the root
  w.load("<style>body{margin:0;height:4000px}#h{overflow:hidden;width:300px;height:120px;margin:60px 20px}"
         "#h div{height:500px;background:#8cf}</style><div id=h><div>a</div></div>");
  const uint64_t toEngine = w.window.compositor()->mainThreadWheels();
  wheelAndSettle(w, 150, 100, static_cast<int>(AddressStrip::kHeight) + 60 + 50);
  EXPECT_EQ(scrollTop(w), 150);
  EXPECT_EQ(w.window.compositor()->mainThreadWheels(), toEngine);
}

TEST(Compositor, ARootThatSnapsScrollsOnTheEngine) {
  Win w;
  w.load("<style>html{scroll-snap-type:y mandatory}body{margin:0}section{height:700px;scroll-snap-align:start;border-bottom:1px solid}</style>"
         "<section>1</section><section>2</section><section>3</section>");
  const uint64_t toEngine = w.window.compositor()->mainThreadWheels();
  wheelAndSettle(w, 150);
  EXPECT_EQ(w.window.compositor()->mainThreadWheels(), toEngine + 1);
  EXPECT_EQ(w.window.compositor()->lastMainThreadReason(), std::string("root scroll snapping"));
}

TEST(Compositor, TransformsAndOpacityStayExact) {
  Win w;
  w.load("<style>body{margin:0;height:5000px}div{width:120px;height:80px;margin:40px;background:#48c}"
         "#r{transform:rotate(17deg)}#p{transform:perspective(300px) rotateY(25deg)}#o{opacity:.45;transition:opacity 3s}</style>"
         "<div id=r>rotated</div><div id=p>3d</div><div id=o>faded</div><div style='height:1000px'></div><div id=r>again</div>");
  EXPECT_TRUE(w.window.compositor()->isLayered());
  expectExactWhileScrolling(w, {90, 260, -125, 811});
}

TEST(Compositor, ALargePathIsExactInATileAndInTheViewport) {
  // GitHub at scrollY 4000: a tall card's rounded border and an SVG scaled 9.65x over it were rasterized one way in a tile,
  // which shows little of them, and another way in the full repaint of the viewport (by visible area: the exact rasteriser or
  // cpp_canvas at float device coordinates). The settled frame was 90 px off along their edges.
  Win w;
  w.load("<style>body{margin:0;height:6000px}#c{position:relative;margin:1213.3px 3px 0;width:385px;height:1900px;"
         "border:1.5px solid #3a7;border-radius:13px;overflow:hidden}#c svg{position:absolute;left:0;top:0;width:28px;height:78px;"
         "transform-origin:0 0;transform:scale(9.6523,9.6522)}</style><div id=c><svg viewBox='0 0 28 78'>"
         "<path d='M.5 3C10-2 20 9 27.5 2L26 77Q14 70 1 76.5Z' fill='#d95' stroke='#555' stroke-width='.4'/></svg></div>");
  EXPECT_TRUE(w.window.compositor()->isLayered());
  expectExactWhileScrolling(w, {1000, 117, 33, -61, 410});
}

TEST(Compositor, WhatTheCompositorCannotTakeIsPaintedFlatWithAReason) {
  {
    Win w;   // mix-blend-mode isolates the root group across every layer
    w.load("<style>body{margin:0;height:4000px}div{width:200px;height:100px;background:#f80;mix-blend-mode:multiply}</style><div></div>");
    EXPECT_TRUE(!w.window.compositor()->isLayered());
    expectExactWhileScrolling(w, {77});
  }
  {
    Win w;   // background-attachment: fixed paints relative to the viewport at every offset
    w.load("<style>body{margin:0;height:4000px}div{height:3000px;background:linear-gradient(red,blue) fixed}</style><div></div>");
    EXPECT_TRUE(!w.window.compositor()->isLayered());
    EXPECT_EQ(w.window.page().mainFrame().compositingReason(), std::string("background-attachment: fixed"));
    expectExactWhileScrolling(w, {200});
  }
}

TEST(Compositor, AnSVGFilterReachingInFromAboveIsRecorded) {
  Win w;
  w.load("<body style='margin:0;height:6000px'><svg style='position:absolute;top:1300px' width=300 height=900 overflow=visible>"
         "<rect x=0 y=-50 width=40 height=40 fill=red style='filter:drop-shadow(0 400px 0 green)'/></svg>");
  expectExactWhileScrolling(w, {1500});
  gfx::Color shadow = w.window.composite()->pixel(40, (1670 - 1500 + 40) * 2);
  EXPECT_TRUE(shadow.g > 0.4f && shadow.r < 0.1f);
}

TEST(Compositor, AHoverRastersOnlyWhatChanged) {
  Win w;
  w.load("<style>body{margin:0;height:3000px}a{display:block;width:120px;height:30px;margin:30px}a:hover{background:#fc0}</style>"
         "<a href='#x'>one</a><a href='#y'>two</a>");
  uint64_t tiles = 0;
  w.window.setFrameObserver([&](const InteractiveWindow::FrameTimes& t) { tiles += t.tiles, w.rastered += t.rasterPixels; });
  SDL_Event e = w.motion(60, 40 + 45);
  w.window.handleEvent(e);
  w.window.renderNow();
  EXPECT_TRUE(w.rastered > 0);
  EXPECT_TRUE(w.rastered < 100u * 1000u);   // the link's part of a tile (cc's partial raster), not whole tiles of 832 x 256 px
  EXPECT_TRUE(tiles <= 2u);
  EXPECT_EQ(w.window.fullRepaintDifference(), 0u);
  w.window.setFrameObserver(nullptr);
}

// The patches (a full repaint over the layers above the bottom one) stay while a hover changes the bottom layer away from
// them, and are made again when it changes what they cover.
TEST(Compositor, AHoverAwayFromTheOverlaysKeepsTheirPatches) {
  Win w;
  w.load("<style>body{margin:0;height:3000px}header{position:fixed;top:0;left:0;right:0;height:50px;background:rgba(20,40,200,.7);pointer-events:none}"
         "a{display:block;width:120px;height:30px;margin:30px}a:hover{background:#fc0}#under{margin-top:10px}</style>"
         "<header>fixed</header><a id=under href='#u'>under</a><div style='height:200px'></div><a href='#x'>away</a>");
  ASSERT_TRUE(w.window.compositor()->isLayered());
  SDL_Event away = w.motion(60, static_cast<int>(AddressStrip::kHeight) + 315);
  w.window.handleEvent(away);
  w.window.renderNow();
  EXPECT_TRUE(w.window.compositor()->lastCommit().keepPatches);
  EXPECT_EQ(w.window.fullRepaintDifference(), 0u);
  SDL_Event under = w.motion(60, static_cast<int>(AddressStrip::kHeight) + 25);
  w.window.handleEvent(under);
  w.window.renderNow();
  EXPECT_TRUE(!w.window.compositor()->lastCommit().keepPatches);
  EXPECT_EQ(w.window.fullRepaintDifference(), 0u);
}

// Wikipedia's sticky sidebars: a sticky box inside a tall column that clips (overflow: clip is no scroll container). The
// column's clip is the sticky layer's clip, applied when the compositor draws it (cc's clip node of the layer).
TEST(Compositor, StickyInsideAClippingColumnHasALayerClip) {
  Win w;
  w.load("<style>body{margin:0}#col{overflow:clip;width:180px;height:2400px;margin-top:50px;background:#eef}"
         "#toc{position:sticky;top:0;height:120px;background:#9c6}"
         "main{position:relative;margin:-2400px 0 0 200px;height:2600px;background:linear-gradient(#fff,#cde)}</style>"
         "<div id=col><nav id=toc>toc</nav></div><main>the article, painted after the sticky column beside it</main>");
  ASSERT_TRUE(w.window.compositor()->isLayered());
  bool clipped = false;
  int contents = 0;
  for (const compositor::LayerSpec& l : w.window.compositor()->lastCommit().layers) {
    if (l.kind == compositor::LayerKind::Sticky) clipped = l.clip.has_value() && l.clipScrolls;
    contents += l.kind == compositor::LayerKind::Contents;
  }
  EXPECT_TRUE(clipped);
  EXPECT_EQ(contents, 1);   // <main> cannot overlap the column at any offset: it joins the bottom layer (overlap testing)
  expectExactWhileScrolling(w, {100, 900, 1500, -700});
}

// A fixed header with a backdrop filter reads what scrolls under it, which the compositor cannot: the layer shows the engine's
// last full repaint of its area (apple.com's navigation bar), exact once the scroll settles.
TEST(Compositor, ABackdropFilterOverScrollingContentShowsTheEnginesRepaint) {
  Win w;
  w.load("<style>body{margin:0;height:4000px;background:repeating-linear-gradient(#fff 0 20px,#9cf 20px 40px)}"
         "header{position:fixed;top:0;width:100%;height:50px;background:rgba(255,255,255,.5);backdrop-filter:blur(6px)}</style><header>h</header>");
  ASSERT_TRUE(w.window.compositor()->isLayered());
  bool fromPatches = false;
  for (const compositor::LayerSpec& l : w.window.compositor()->lastCommit().layers) fromPatches |= l.fromPatches;
  EXPECT_TRUE(fromPatches);
  expectExactWhileScrolling(w, {130, 377, -60});
}
