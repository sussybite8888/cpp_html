// Built-in checks of the comparison metrics: `html_compare selftest`.
#pragma once

#include <cstdio>
#include <string>

#include "compare_image.h"
#include "compare_layout.h"

namespace {

inline std::string selfTestDoc(const std::string& boxY, const std::string& fragEnd, bool extraNode, bool frame) {
  std::string s =
      R"J({"format":"cpp_html-layout","version":1,"generator":"test","url":"file:///x.html",)J"
      R"J("viewport":{"width":1280,"height":720,"deviceScaleFactor":1},)J"
      R"J("document":{"scrollWidth":1280,"scrollHeight":720,"scrollX":0,"scrollY":0,"compatMode":"CSS1Compat","title":"t"},)J"
      R"J("styleProperties":["display","color"],"nodes":[)J"
      R"J({"index":0,"parent":-1,"path":"/html[1]","tag":"html","box":[0,0,1280,100],"style":["block","rgb(0, 0, 0)"]},)J"
      R"J({"index":1,"parent":0,"path":"/html[1]/body[1]","tag":"body","box":[8,)J" + boxY + R"J(,1264,50],"style":["block","rgb(0, 0, 0)"],)J"
      R"J("text":[{"child":0,"length":5,"fragments":[[8,8,40,18,0,)J" + fragEnd + R"J(]]}],)J"
      R"J("pseudo":[{"type":"::before","box":[8,8,5,18],"text":[[8,8,5,18]]}]})J";
  if (extraNode) s += R"J(,{"index":2,"parent":1,"path":"/html[1]/body[1]/p[1]","tag":"p","box":null})J";
  s += "]";
  if (frame) {
    s += R"J(,"frames":[{"ownerIndex":1,"document":{"scrollWidth":300,"scrollHeight":150,"scrollX":0,"scrollY":0,)J"
         R"J("compatMode":"CSS1Compat","title":""},"nodes":[{"index":0,"parent":-1,"path":"/html[1]","tag":"html","box":[0,0,300,150]}]}])J";
  }
  return s + "}";
}

inline int runSelfTest() {
  using namespace web;
  using namespace web::compare;
  int failures = 0;
  auto check = [&](bool ok, const char* what) {
    if (!ok) {
      std::fprintf(stderr, "selftest FAIL: %s\n", what);
      ++failures;
    }
  };
  auto cmp = [](const std::string& a, const std::string& b, double tol = 1.0) {
    return compareLayout(parseLayout(a), parseLayout(b), tol);
  };

  const std::string base = selfTestDoc("8", "5", false, false);
  LayoutReport same = cmp(base, base);
  check(same.pass() && same.nodePassRate() == 1 && same.textPassRate() == 1 && same.styleMatchRate() == 1, "identical layouts pass");
  check(same.nodesCompared == 2 && same.textCompared == 2, "identical layouts count nodes and text items");

  LayoutReport shifted = cmp(selfTestDoc("11", "5", false, false), base);
  check(!shifted.pass() && shifted.nodesPassed == 1 && shifted.failures.size() == 1, "3px box shift fails one node");
  check(cmp(selfTestDoc("8.5", "5", false, false), base).pass(), "0.5px shift is within the default tolerance");
  check(!cmp(selfTestDoc("8.5", "5", false, false), base, 0.25).pass(), "0.5px shift fails tolerance 0.25");

  LayoutReport range = cmp(selfTestDoc("8", "4", false, false), base);
  check(!range.pass() && range.textPassed == 1 && range.nodePassRate() < 1, "fragment range mismatch fails the text entry");

  LayoutReport extra = cmp(selfTestDoc("8", "5", true, false), base);
  check(!extra.pass() && extra.unmatchedOurs == 1 && extra.nodesCompared == 3, "extra node in ours is a failure");
  LayoutReport missing = cmp(base, selfTestDoc("8", "5", true, false));
  check(!missing.pass() && missing.unmatchedRef == 1, "missing node in ours is a failure");

  check(cmp(selfTestDoc("8", "5", false, true), selfTestDoc("8", "5", false, true)).pass(), "identical frames pass");
  LayoutReport noFrame = cmp(base, selfTestDoc("8", "5", false, true));
  check(!noFrame.pass() && noFrame.unmatchedRef == 1, "missing frame counts its nodes as unmatched");

  std::string styleChanged = base;
  styleChanged.replace(styleChanged.find("\"block\""), 7, "\"inline\"");
  LayoutReport style = cmp(styleChanged, base);
  check(style.pass() && style.styleMatchRate() < 1, "style differences are reported but do not fail the layout");

  bool threw = false;
  try { parseLayout(base.substr(0, base.size() / 2)); } catch (const CompareError&) { threw = true; }
  check(threw, "truncated JSON throws CompareError");
  threw = false;
  try { std::string v2 = base; v2.replace(v2.find("\"version\":1"), 11, "\"version\":2"); parseLayout(v2); } catch (const CompareError&) { threw = true; }
  check(threw, "version mismatch is refused");
  for (size_t cut = 1; cut < base.size(); cut += 37) {  // truncation sweep: never crashes
    try { parseLayout(base.substr(0, cut)); } catch (const CompareError&) {}
  }

  auto a = gfx::Bitmap::create(4, 4);
  a->fill(gfx::Color::fromRGBA8(255, 255, 255, 255));
  auto b = a->clone();
  check(compareImages(*a, *b, 24, 0.02).differing == 0, "identical images have 0 differing pixels");
  b->setPixel(1, 1, gfx::Color::fromRGBA8(0, 0, 0, 255));
  RefPtr<gfx::Bitmap> diff;
  ImageReport img = compareImages(*a, *b, 24, 0.02, &diff);
  check(img.differing == 1 && !img.pass() && img.maxDiff == 255 && diff && diff->pixel(1, 1).r8() == 255, "one changed pixel is found and fails");
  check(compareImages(*a, *b, 24, 0.1).pass(), "1/16 pixels passes threshold 0.1");
  b->setPixel(1, 1, gfx::Color::fromRGBA8(250, 250, 250, 255));
  check(compareImages(*a, *b, 24, 0).differing == 0, "small channel differences stay below the tolerance");
  auto c = gfx::Bitmap::create(3, 4);
  check(compareImages(*a, *c, 24, 0.02).sizeMismatch, "size mismatch is reported");

  std::fputs(failures == 0 ? "selftest: ok\n" : "selftest: FAILED\n", failures == 0 ? stdout : stderr);
  return failures == 0 ? 0 : 1;
}

}  // namespace
