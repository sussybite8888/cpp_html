// html_compare: compares layout JSON files and PNG screenshots (ARCHITECTURE.md sections 14.3 and 14.4).
//
//   html_compare layout <ours.json> <ref.json> [--tolerance 1] [--json] [--max-report 20]
//   html_compare image  <ours.png>  <ref.png>  [--channel-tolerance 24] [--threshold 0.02] [--diff diff.png]
//                                              [--json]
//   html_compare page   <dir/name>  [same options]   # name.actual.{json,png} against name.ref.{json,png};
//                                                    # the diff PNG goes to name.diff.png
//   html_compare selftest                            # built-in checks of the metrics, exit 0 when they pass
//
// Exit codes: 0 pass, 1 the comparison failed, 2 usage error or unreadable/invalid input.
// `layout` passes when nodePassRate == 1 && textPassRate == 1 && documentPass. `image` passes when the differing
// pixel fraction is at most --threshold. `page` passes when its layout comparison passes; the image result is
// reported (and included in --json) but thresholded separately by tools/run_pages.py.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "base/file.h"
#include "base/json.h"
#include "compare_image.h"
#include "compare_layout.h"
#include "selftest.h"

namespace {

using namespace web;
using namespace web::compare;

struct Options {
  std::vector<std::string> positional;
  double tolerance = 1.0;
  int channelTolerance = 24;
  double threshold = 0.02;
  size_t maxReport = 20;
  std::string diffPath;
  bool json = false;
};

int usage(const std::string& message = "") {
  if (!message.empty()) std::fprintf(stderr, "html_compare: %s\n", message.c_str());
  std::fputs(
      "usage: html_compare layout <ours.json> <ref.json> [--tolerance 1] [--json] [--max-report 20]\n"
      "       html_compare image  <ours.png> <ref.png> [--channel-tolerance 24] [--threshold 0.02] [--diff diff.png] [--json]\n"
      "       html_compare page   <dir/name> [options of layout and image]\n"
      "       html_compare selftest\n",
      stderr);
  return 2;
}

// Returns an error message, or empty on success.
std::string parseOptions(int argc, char** argv, int first, Options& o) {
  auto number = [&](int& i, const char* name, double& out) -> std::string {
    if (i + 1 >= argc) return std::string(name) + " needs a value";
    char* end = nullptr;
    out = std::strtod(argv[i + 1], &end);
    if (end == argv[i + 1] || *end != '\0' || !std::isfinite(out) || out < 0) return std::string(name) + " needs a non-negative number";
    ++i;
    return "";
  };
  for (int i = first; i < argc; ++i) {
    std::string a = argv[i];
    std::string err;
    double v = 0;
    if (a == "--tolerance") err = number(i, "--tolerance", o.tolerance);
    else if (a == "--channel-tolerance") { err = number(i, "--channel-tolerance", v); if (err.empty()) { if (v > 255) err = "--channel-tolerance must be at most 255"; else o.channelTolerance = static_cast<int>(v); } }
    else if (a == "--threshold") err = number(i, "--threshold", o.threshold);
    else if (a == "--max-report") { err = number(i, "--max-report", v); if (err.empty()) { if (v > 1e9) err = "--max-report is too large"; else o.maxReport = static_cast<size_t>(v); } }
    else if (a == "--diff") {
      if (i + 1 >= argc) return "--diff needs a path";
      o.diffPath = argv[++i];
    } else if (a == "--json") o.json = true;
    else if (a.size() > 1 && a[0] == '-') return "unknown option " + a;
    else o.positional.push_back(a);
    if (!err.empty()) return err;
  }
  return "";
}

LayoutFile loadLayout(const std::string& path) {
  auto text = readTextFile(path);
  if (!text) throw CompareError("cannot read " + path);
  try {
    return parseLayout(*text);
  } catch (const CompareError& e) {
    throw CompareError(path + ": " + e.what());
  }
}

int runLayout(const Options& o) {
  if (o.positional.size() != 2) return usage("layout needs <ours.json> <ref.json>");
  LayoutFile ours = loadLayout(o.positional[0]);
  LayoutFile ref = loadLayout(o.positional[1]);
  LayoutReport r = compareLayout(ours, ref, o.tolerance);
  if (o.json) std::puts(toJson(r, o.maxReport).serialize().c_str());
  else std::fputs(formatReport(r, o.maxReport).c_str(), stdout);
  return r.pass() ? 0 : 1;
}

ImageReport imageReport(const std::string& oursPath, const std::string& refPath, const Options& o, const std::string& diffPath) {
  std::string error;
  auto ours = loadPng(oursPath, &error);
  if (!ours) throw CompareError(error);
  auto ref = loadPng(refPath, &error);
  if (!ref) throw CompareError(error);
  RefPtr<gfx::Bitmap> diff;
  ImageReport r = compareImages(*ours, *ref, o.channelTolerance, o.threshold, diffPath.empty() ? nullptr : &diff);
  if (diff && !writeDiffPng(diffPath, *diff)) throw CompareError("cannot write " + diffPath);
  return r;
}

int runImage(const Options& o) {
  if (o.positional.size() != 2) return usage("image needs <ours.png> <ref.png>");
  ImageReport r = imageReport(o.positional[0], o.positional[1], o, o.diffPath);
  if (o.json) std::puts(toJson(r).serialize().c_str());
  else std::fputs(formatReport(r).c_str(), stdout);
  return r.pass() ? 0 : 1;
}

int runPage(const Options& o) {
  if (o.positional.size() != 1) return usage("page needs <dir/name>");
  const std::string& base = o.positional[0];
  bool haveLayout = fileExists(base + ".actual.json") && fileExists(base + ".ref.json");
  bool haveImage = fileExists(base + ".actual.png") && fileExists(base + ".ref.png");
  if (!haveLayout && !haveImage) {
    throw CompareError("neither " + base + ".actual.json/.ref.json nor " + base + ".actual.png/.ref.png exist");
  }
  bool pass = true;
  JsonValue out = JsonValue::object();
  if (haveLayout) {
    LayoutReport r = compareLayout(loadLayout(base + ".actual.json"), loadLayout(base + ".ref.json"), o.tolerance);
    pass = r.pass();
    if (o.json) out.set("layout", toJson(r, o.maxReport));
    else std::fputs(formatReport(r, o.maxReport).c_str(), stdout);
  }
  if (haveImage) {
    ImageReport r = imageReport(base + ".actual.png", base + ".ref.png", o, o.diffPath.empty() ? base + ".diff.png" : o.diffPath);
    if (o.json) out.set("image", toJson(r));
    else std::fputs(formatReport(r).c_str(), stdout);
  }
  if (o.json) {
    out.set("pass", pass);
    std::puts(out.serialize().c_str());
  }
  return pass ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) return usage();
  std::string cmd = argv[1];
  if (cmd == "selftest") return runSelfTest();
  if (cmd != "layout" && cmd != "image" && cmd != "page") return usage("unknown subcommand " + cmd);
  Options o;
  std::string err = parseOptions(argc, argv, 2, o);
  if (!err.empty()) return usage(err);
  try {
    if (cmd == "layout") return runLayout(o);
    if (cmd == "image") return runImage(o);
    return runPage(o);
  } catch (const CompareError& e) {
    std::fprintf(stderr, "html_compare: %s\n", e.what());
    return 2;
  }
}
