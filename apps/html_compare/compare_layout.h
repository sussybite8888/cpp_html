// Layout JSON comparison (ARCHITECTURE.md section 14.4). Header-only so apps/html_compare builds from main.cpp alone.
//
// parseLayout() validates a layout JSON (schema version 1, section 14.1) into LayoutDoc and throws CompareError with
// a readable message on malformed input. compareLayout() matches nodes by path, pseudo entries by type and frames by
// owner path and returns the metrics of section 14.4:
//   nodePassRate  = passing nodes / (matched + unmatched on either side)
//   textPassRate  = passing text items / (matched + unmatched), where an item is one Text-node entry (matched by
//                   path and child) or one pseudo entry's generated text
//   styleMatchRate= equal style values / compared style values, by property name over matched nodes (reported only)
//   documentPass  = scrollWidth/scrollHeight within tolerance in every matched document
//   pass          = nodePassRate == 1 && textPassRate == 1 && documentPass
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "base/json.h"
#include "base/string_utils.h"

namespace web::compare {

struct CompareError : std::runtime_error {
  using std::runtime_error::runtime_error;
};

using Rect = std::array<double, 4>;

struct Fragment {
  Rect rect{};
  int start = 0, end = 0;
};
struct TextEntry {
  int child = 0;
  int length = 0;
  std::vector<Fragment> fragments;
};
struct PseudoEntry {
  std::string type;
  std::optional<Rect> box;
  std::vector<Rect> text;
};
struct LayoutNode {
  std::string path, tag;
  std::optional<Rect> box;
  std::vector<Rect> rects;  // defaults to [box]
  std::optional<std::array<double, 6>> scroll;
  std::vector<std::string> style;
  std::vector<TextEntry> text;
  std::vector<PseudoEntry> pseudo;
};
struct LayoutDoc;
struct LayoutFrame;
struct LayoutDoc {
  double scrollWidth = 0, scrollHeight = 0;
  std::vector<std::string> styleProperties;
  std::vector<LayoutNode> nodes;
  std::vector<LayoutFrame> frames;
};
struct LayoutFrame {
  std::string ownerPath;
  LayoutDoc doc;
};

struct LayoutFile {
  std::string generator, url;
  LayoutDoc doc;
};

// ---------------------------------------------------------------------------------------------------------------
// Parsing

namespace detail {

inline double numberAt(const JsonValue& a, size_t i, const char* what) {
  if (!a.isArray() || i >= a.size() || !a[i].isNumber()) throw CompareError(std::string("expected a number in ") + what);
  return a[i].asNumber();
}
// A JSON number that must be a finite integer within int range; otherwise a CompareError (never an out-of-range cast).
inline int checkedInt(double v, const char* what) {
  if (!std::isfinite(v) || v != std::floor(v) || v < -2147483648.0 || v > 2147483647.0) {
    throw CompareError(std::string(what) + " is not a 32-bit integer");
  }
  return static_cast<int>(v);
}
inline int intField(const JsonValue& v, int fallback, const char* what) {
  return v.isNumber() ? checkedInt(v.asNumber(), what) : fallback;
}
inline Rect rectOf(const JsonValue& a, const char* what) {
  if (!a.isArray() || a.size() != 4) throw CompareError(std::string(what) + " must be an array of 4 numbers");
  return {numberAt(a, 0, what), numberAt(a, 1, what), numberAt(a, 2, what), numberAt(a, 3, what)};
}
inline std::optional<Rect> optionalRect(const JsonValue& v, const char* what) {
  if (v.isNull()) return std::nullopt;
  return rectOf(v, what);
}

inline LayoutDoc parseDoc(const JsonValue& root, int depth) {
  if (!root.isObject()) throw CompareError("document must be an object");
  if (depth > 16) throw CompareError("frames nested too deeply");
  LayoutDoc doc;
  const JsonValue& d = root["document"];
  if (!d.isObject()) throw CompareError("missing \"document\" object");
  doc.scrollWidth = d["scrollWidth"].asNumber();
  doc.scrollHeight = d["scrollHeight"].asNumber();
  if (root["styleProperties"].isArray()) {
    for (const auto& s : root["styleProperties"].asArray()) doc.styleProperties.push_back(s.asString(""));
  }
  const JsonValue& nodes = root["nodes"];
  if (!nodes.isArray()) throw CompareError("missing \"nodes\" array");
  for (const JsonValue& n : nodes.asArray()) {
    if (!n.isObject()) throw CompareError("a node is not an object");
    LayoutNode out;
    out.path = n["path"].asString("");
    if (out.path.empty()) throw CompareError("a node has no \"path\"");
    out.tag = n["tag"].asString("");
    out.box = optionalRect(n["box"], "box");
    if (n.has("rects")) {
      if (!n["rects"].isArray()) throw CompareError(out.path + ": rects must be an array");
      for (const auto& r : n["rects"].asArray()) out.rects.push_back(rectOf(r, "rects entry"));
    } else if (out.box) {
      out.rects.push_back(*out.box);
    }
    if (n.has("scroll") && !n["scroll"].isNull()) {
      std::array<double, 6> s{};
      for (size_t i = 0; i < 6; ++i) s[i] = numberAt(n["scroll"], i, "scroll");
      out.scroll = s;
    }
    if (n["style"].isArray()) {
      for (const auto& s : n["style"].asArray()) out.style.push_back(s.asString(""));
    }
    if (n["text"].isArray()) {
      for (const auto& t : n["text"].asArray()) {
        TextEntry e;
        e.child = detail::intField(t["child"], -1, "text child");
        e.length = detail::intField(t["length"], 0, "text length");
        if (!t["fragments"].isArray()) throw CompareError(out.path + ": text entry without fragments");
        for (const auto& f : t["fragments"].asArray()) {
          if (!f.isArray() || f.size() != 6) throw CompareError(out.path + ": a fragment must have 6 numbers");
          Fragment fr;
          fr.rect = {numberAt(f, 0, "fragment"), numberAt(f, 1, "fragment"), numberAt(f, 2, "fragment"), numberAt(f, 3, "fragment")};
          fr.start = checkedInt(numberAt(f, 4, "fragment"), "fragment offset");
          fr.end = checkedInt(numberAt(f, 5, "fragment"), "fragment offset");
          e.fragments.push_back(fr);
        }
        out.text.push_back(std::move(e));
      }
    }
    if (n["pseudo"].isArray()) {
      for (const auto& p : n["pseudo"].asArray()) {
        PseudoEntry e;
        e.type = p["type"].asString("");
        e.box = optionalRect(p["box"], "pseudo box");
        if (p["text"].isArray()) for (const auto& r : p["text"].asArray()) e.text.push_back(rectOf(r, "pseudo text rect"));
        out.pseudo.push_back(std::move(e));
      }
    }
    doc.nodes.push_back(std::move(out));
  }
  if (root["frames"].isArray()) {
    for (const auto& f : root["frames"].asArray()) {
      LayoutFrame fr;
      int owner = detail::intField(f["ownerIndex"], -1, "frame ownerIndex");
      if (owner < 0 || static_cast<size_t>(owner) >= doc.nodes.size()) throw CompareError("frame ownerIndex out of range");
      fr.ownerPath = doc.nodes[static_cast<size_t>(owner)].path;
      fr.doc = parseDoc(f, depth + 1);
      doc.frames.push_back(std::move(fr));
    }
  }
  return doc;
}

}  // namespace detail

inline LayoutFile parseLayout(std::string_view text) {
  std::string error;
  auto json = JsonValue::parse(text, &error);
  if (!json) throw CompareError("invalid JSON: " + error);
  if (json->get("format").asString("") != "cpp_html-layout") throw CompareError("not a cpp_html-layout file (bad \"format\")");
  if (detail::intField(json->get("version"), 0, "version") != 1) {
    throw CompareError("unsupported layout version " + std::to_string(detail::intField(json->get("version"), 0, "version")) + " (expected 1)");
  }
  LayoutFile f;
  f.generator = json->get("generator").asString("");
  f.url = json->get("url").asString("");
  f.doc = detail::parseDoc(*json, 0);
  return f;
}

// ---------------------------------------------------------------------------------------------------------------
// Comparison

struct Failure {
  std::string path, reason;
};

struct LayoutReport {
  int nodesCompared = 0, nodesPassed = 0;
  int textCompared = 0, textPassed = 0;
  long styleCompared = 0, styleMatched = 0;
  int unmatchedOurs = 0, unmatchedRef = 0;
  bool documentPass = true;
  std::vector<Failure> failures;  // nodes, text and document failures in document order
  std::vector<Failure> styleDiffs;
  double nodePassRate() const { return nodesCompared ? double(nodesPassed) / nodesCompared : 1.0; }
  double textPassRate() const { return textCompared ? double(textPassed) / textCompared : 1.0; }
  double styleMatchRate() const { return styleCompared ? double(styleMatched) / styleCompared : 1.0; }
  bool pass() const { return nodesPassed == nodesCompared && textPassed == textCompared && documentPass; }
};

namespace detail {

inline std::string num(double v) { return ecmaScriptNumberToString(v); }
inline std::string fmt(const Rect& r) { return "[" + num(r[0]) + "," + num(r[1]) + "," + num(r[2]) + "," + num(r[3]) + "]"; }
inline std::string fmt(const std::optional<Rect>& r) { return r ? fmt(*r) : "null"; }

inline bool near(double a, double b, double tol) { return std::fabs(a - b) <= tol + 1e-9; }
inline bool nearRect(const Rect& a, const Rect& b, double tol) {
  for (size_t i = 0; i < 4; ++i) if (!near(a[i], b[i], tol)) return false;
  return true;
}
inline bool nearBox(const std::optional<Rect>& a, const std::optional<Rect>& b, double tol) {
  if (!a || !b) return !a && !b;
  return nearRect(*a, *b, tol);
}

// Rect lists of equal length, each within tolerance. Returns an empty string when equal, else the reason.
inline std::string compareRects(const std::vector<Rect>& ours, const std::vector<Rect>& ref, double tol, const char* what) {
  if (ours.size() != ref.size()) {
    return std::string(what) + " count " + std::to_string(ours.size()) + " vs " + std::to_string(ref.size());
  }
  for (size_t i = 0; i < ours.size(); ++i) {
    if (!nearRect(ours[i], ref[i], tol)) {
      return std::string(what) + "[" + std::to_string(i) + "] ours " + fmt(ours[i]) + " ref " + fmt(ref[i]);
    }
  }
  return "";
}

inline std::string compareText(const TextEntry& a, const TextEntry& b, double tol) {
  if (a.fragments.size() != b.fragments.size()) {
    return "fragment count " + std::to_string(a.fragments.size()) + " vs " + std::to_string(b.fragments.size());
  }
  for (size_t i = 0; i < a.fragments.size(); ++i) {
    const Fragment &x = a.fragments[i], &y = b.fragments[i];
    if (!nearRect(x.rect, y.rect, tol)) return "fragment " + std::to_string(i) + " ours " + fmt(x.rect) + " ref " + fmt(y.rect);
    if (x.start != y.start || x.end != y.end) {
      return "fragment " + std::to_string(i) + " range ours [" + std::to_string(x.start) + "," + std::to_string(x.end) +
             ") ref [" + std::to_string(y.start) + "," + std::to_string(y.end) + ")";
    }
  }
  return "";
}

struct Context {
  double tol;
  LayoutReport& report;
};

inline void compareDoc(const LayoutDoc& ours, const LayoutDoc& ref, const std::string& prefix, Context& cx) {
  LayoutReport& rep = cx.report;
  double tol = cx.tol;
  if (!near(ours.scrollWidth, ref.scrollWidth, tol) || !near(ours.scrollHeight, ref.scrollHeight, tol)) {
    rep.documentPass = false;
    rep.failures.push_back({prefix + "(document)", "scroll size ours " + num(ours.scrollWidth) + "x" + num(ours.scrollHeight) +
                                                        " ref " + num(ref.scrollWidth) + "x" + num(ref.scrollHeight)});
  }
  std::map<std::string, const LayoutNode*> ourByPath;
  for (const auto& n : ours.nodes) ourByPath.emplace(n.path, &n);
  std::map<std::string, bool> seen;
  // Reference order drives the report so failures read top-down.
  for (const LayoutNode& r : ref.nodes) {
    auto it = ourByPath.find(r.path);
    ++rep.nodesCompared;
    if (it == ourByPath.end()) {
      ++rep.unmatchedRef;
      rep.textCompared += static_cast<int>(r.text.size() + r.pseudo.size());
      rep.failures.push_back({prefix + r.path, "missing in ours"});
      continue;
    }
    seen[r.path] = true;
    const LayoutNode& o = *it->second;
    std::string why;
    if (!nearBox(o.box, r.box, tol)) why = "box ours " + fmt(o.box) + " ref " + fmt(r.box);
    if (why.empty()) why = compareRects(o.rects, r.rects, tol, "rects");
    if (why.empty() && (o.scroll || r.scroll)) {
      if (!o.scroll || !r.scroll) {
        why = "scroll container only in " + std::string(o.scroll ? "ours" : "ref");
      } else {
        for (size_t i = 0; i < 6 && why.empty(); ++i) {
          if (!near((*o.scroll)[i], (*r.scroll)[i], tol)) {
            why = "scroll[" + std::to_string(i) + "] ours " + num((*o.scroll)[i]) + " ref " + num((*r.scroll)[i]);
          }
        }
      }
    }
    // Pseudo entries: matched by type.
    std::string pseudoWhy;
    {
      std::map<std::string, const PseudoEntry*> ourPseudo;
      for (const auto& p : o.pseudo) ourPseudo.emplace(p.type, &p);
      std::map<std::string, bool> usedPseudo;
      for (const auto& rp : r.pseudo) {
        auto pit = ourPseudo.find(rp.type);
        ++rep.textCompared;
        if (pit == ourPseudo.end()) {
          if (pseudoWhy.empty()) pseudoWhy = rp.type + " missing in ours";
          continue;
        }
        usedPseudo[rp.type] = true;
        const PseudoEntry& op = *pit->second;
        std::string pw;
        if (!nearBox(op.box, rp.box, tol)) pw = rp.type + " box ours " + fmt(op.box) + " ref " + fmt(rp.box);
        std::string tw = compareRects(op.text, rp.text, tol, "text");
        if (pw.empty() && !tw.empty()) pw = rp.type + " " + tw;
        if (pw.empty()) ++rep.textPassed;
        else if (pseudoWhy.empty()) pseudoWhy = pw;
      }
      for (const auto& op : o.pseudo) {
        if (!usedPseudo.count(op.type)) {
          ++rep.textCompared;
          if (pseudoWhy.empty()) pseudoWhy = op.type + " missing in ref";
        }
      }
    }
    // Text entries: matched by child index.
    std::string textWhy;
    {
      std::map<int, const TextEntry*> ourText;
      for (const auto& t : o.text) ourText.emplace(t.child, &t);
      std::map<int, bool> usedText;
      for (const auto& rt : r.text) {
        auto tit = ourText.find(rt.child);
        ++rep.textCompared;
        if (tit == ourText.end()) {
          if (textWhy.empty()) textWhy = "text child " + std::to_string(rt.child) + " missing in ours";
          continue;
        }
        usedText[rt.child] = true;
        std::string tw = compareText(*tit->second, rt, tol);
        if (tw.empty()) ++rep.textPassed;
        else if (textWhy.empty()) textWhy = "text child " + std::to_string(rt.child) + ": " + tw;
      }
      for (const auto& ot : o.text) {
        if (!usedText.count(ot.child)) {
          ++rep.textCompared;
          if (textWhy.empty()) textWhy = "text child " + std::to_string(ot.child) + " missing in ref";
        }
      }
    }
    if (why.empty()) why = pseudoWhy;
    if (why.empty()) why = textWhy;
    if (why.empty()) ++rep.nodesPassed;
    else rep.failures.push_back({prefix + r.path, why});

    // Style strings by property name (reported separately).
    if (!o.style.empty() && !r.style.empty()) {
      for (size_t i = 0; i < ref.styleProperties.size() && i < r.style.size(); ++i) {
        auto pos = std::find(ours.styleProperties.begin(), ours.styleProperties.end(), ref.styleProperties[i]);
        if (pos == ours.styleProperties.end()) continue;
        size_t j = static_cast<size_t>(pos - ours.styleProperties.begin());
        if (j >= o.style.size()) continue;
        ++rep.styleCompared;
        if (o.style[j] == r.style[i]) ++rep.styleMatched;
        else rep.styleDiffs.push_back({prefix + r.path, ref.styleProperties[i] + ": ours \"" + o.style[j] + "\" ref \"" + r.style[i] + "\""});
      }
    }
  }
  for (const LayoutNode& o : ours.nodes) {
    if (seen.count(o.path)) continue;
    ++rep.nodesCompared;
    ++rep.unmatchedOurs;
    rep.textCompared += static_cast<int>(o.text.size() + o.pseudo.size());
    rep.failures.push_back({prefix + o.path, "extra in ours"});
  }
  // Frames: matched by owner path; unmatched frames count every node as a failure.
  std::map<std::string, const LayoutFrame*> ourFrames;
  for (const auto& f : ours.frames) ourFrames.emplace(f.ownerPath, &f);
  std::map<std::string, bool> usedFrames;
  for (const LayoutFrame& rf : ref.frames) {
    auto it = ourFrames.find(rf.ownerPath);
    if (it == ourFrames.end()) {
      LayoutDoc empty;
      compareDoc(empty, rf.doc, prefix + "frame(" + rf.ownerPath + "):", cx);
      continue;
    }
    usedFrames[rf.ownerPath] = true;
    compareDoc(it->second->doc, rf.doc, prefix + "frame(" + rf.ownerPath + "):", cx);
  }
  for (const LayoutFrame& of : ours.frames) {
    if (usedFrames.count(of.ownerPath)) continue;
    LayoutDoc empty;
    compareDoc(of.doc, empty, prefix + "frame(" + of.ownerPath + "):", cx);
  }
}

}  // namespace detail

inline LayoutReport compareLayout(const LayoutFile& ours, const LayoutFile& ref, double tolerance) {
  LayoutReport rep;
  detail::Context cx{tolerance, rep};
  detail::compareDoc(ours.doc, ref.doc, "", cx);
  return rep;
}

inline JsonValue toJson(const LayoutReport& r, size_t maxReport) {
  JsonValue o = JsonValue::object();
  o.set("pass", r.pass());
  o.set("nodePassRate", r.nodePassRate());
  o.set("textPassRate", r.textPassRate());
  o.set("styleMatchRate", r.styleMatchRate());
  o.set("documentPass", r.documentPass);
  o.set("nodesCompared", r.nodesCompared);
  o.set("nodesPassed", r.nodesPassed);
  o.set("textCompared", r.textCompared);
  o.set("textPassed", r.textPassed);
  o.set("styleCompared", static_cast<int64_t>(r.styleCompared));
  o.set("styleMatched", static_cast<int64_t>(r.styleMatched));
  o.set("unmatchedOurs", r.unmatchedOurs);
  o.set("unmatchedRef", r.unmatchedRef);
  JsonValue fails = JsonValue::array();
  for (size_t i = 0; i < r.failures.size() && i < maxReport; ++i) {
    JsonValue f = JsonValue::object();
    f.set("path", r.failures[i].path);
    f.set("reason", r.failures[i].reason);
    fails.push(std::move(f));
  }
  o.set("failures", std::move(fails));
  return o;
}

inline std::string percent(double rate) {
  char buf[32];
  std::snprintf(buf, sizeof buf, "%.1f%%", rate * 100.0);
  return buf;
}

inline std::string formatReport(const LayoutReport& r, size_t maxReport) {
  std::string s = std::string("layout: ") + (r.pass() ? "PASS" : "FAIL") + "\n";
  s += "  nodes " + std::to_string(r.nodesPassed) + "/" + std::to_string(r.nodesCompared) + " (" + percent(r.nodePassRate()) + ")";
  s += "  text " + std::to_string(r.textPassed) + "/" + std::to_string(r.textCompared) + " (" + percent(r.textPassRate()) + ")";
  s += "  style " + percent(r.styleMatchRate()) + "  document " + (r.documentPass ? "ok" : "MISMATCH") + "\n";
  if (r.unmatchedOurs || r.unmatchedRef) {
    s += "  unmatched: " + std::to_string(r.unmatchedOurs) + " only in ours, " + std::to_string(r.unmatchedRef) + " only in ref\n";
  }
  for (size_t i = 0; i < r.failures.size() && i < maxReport; ++i) s += "  " + r.failures[i].path + ": " + r.failures[i].reason + "\n";
  if (r.failures.size() > maxReport) s += "  ... " + std::to_string(r.failures.size() - maxReport) + " more\n";
  return s;
}

}  // namespace web::compare
