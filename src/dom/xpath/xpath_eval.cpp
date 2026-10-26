// XPath 1.0 evaluator: data model (XPath 1.0 §5, with DOM node types), axes
// (§2.2), node tests (§2.3), predicates (§2.4), expressions and conversions
// (§3, §4), the core function library (§4.1-§4.4) and the HTML-document name
// matching rule Chrome applies. Owner: dom-xpath.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include "dom/attr.h"
#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/node_traversal.h"
#include "dom/xpath/xpath_ast.h"

namespace web::dom::xpath {
namespace {

using EK = Expr::Kind;
using VT = Value::Type;

constexpr uint64_t kWorkBudget = 100'000'000;  // node visits / characters per evaluation
constexpr const char16_t* kXMLNSNamespace = u"http://www.w3.org/2000/xmlns/";
constexpr const char16_t* kXMLNamespace = u"http://www.w3.org/XML/1998/namespace";
constexpr const char16_t* kXHTMLNamespace = u"http://www.w3.org/1999/xhtml";

struct Ctx {
  Node* node;
  size_t pos;
  size_t size;
};

bool isXMLSpace(char16_t c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

Value vBool(bool b) { Value v; v.type = VT::Boolean; v.boolean = b; return v; }
Value vNum(double d) { Value v; v.type = VT::Number; v.number = d; return v; }
Value vStr(String s) { Value v; v.type = VT::String; v.string = s.isNull() ? String::emptyString() : std::move(s); return v; }
Value vNodes(std::vector<Node*> n) { Value v; v.type = VT::NodeSet; v.nodes = std::move(n); return v; }

[[noreturn]] void typeError(const char* m) { throw Error{Error::Kind::Type, String(m)}; }

Node* parentOf(const Node* n) {
  if (n->isAttributeNode()) return static_cast<const Attr*>(n)->ownerElement();
  return n->parentNode();
}
Node* rootOf(Node* n) {
  while (Node* p = parentOf(n)) n = p;
  return n;
}

// XPath 1.0 §4.2 number(string): optional blanks, '-'? Digits ('.' Digits?)? | '.' Digits, blanks.
double stringToNumber(const String& str) {
  StringView s = str.view();
  size_t b = 0, e = s.size();
  while (b < e && isXMLSpace(s[b])) ++b;
  while (e > b && isXMLSpace(s[e - 1])) --e;
  size_t i = b;
  std::string ascii;
  if (i < e && s[i] == '-') { ascii.push_back('-'); ++i; }
  size_t digits = 0;
  while (i < e && s[i] >= '0' && s[i] <= '9') { ascii.push_back(static_cast<char>(s[i++])); ++digits; }
  if (i < e && s[i] == '.') {
    ascii.push_back('.');
    ++i;
    while (i < e && s[i] >= '0' && s[i] <= '9') { ascii.push_back(static_cast<char>(s[i++])); ++digits; }
  }
  if (i != e || digits == 0) return std::nan("");
  return std::strtod(ascii.c_str(), nullptr);
}

// XPath 1.0 §4.4 round(): nearest integer, ties toward positive infinity.
double xpathRound(double x) {
  if (std::isnan(x) || std::isinf(x) || x == 0 || std::fabs(x) >= 4503599627370496.0) return x;
  if (x < 0 && x >= -0.5) return -0.0;
  const double f = std::floor(x);
  return (x - f >= 0.5) ? f + 1 : f;
}

bool sameNamespace(const String& test, const AtomicString& node) {
  if (test.isEmpty()) return node.isEmpty();
  return !node.isNull() && test.view() == node.view();
}

class Evaluator {
 public:
  Value eval(const Expr& e, const Ctx& c);

 public:
  uint64_t work_ = 0;

  void tick(uint64_t n = 1) {
    work_ += n;
    if (work_ > kWorkBudget) throw Error{Error::Kind::Resource, String("The XPath expression exceeded the evaluation limit.")};
  }

  // --- conversions (§4.2, §4.3) ------------------------------------------------------
  String stringValue(Node* n) {
    switch (n->nodeType()) {
      case NodeType::Element:
      case NodeType::Document:
      case NodeType::DocumentFragment: {
        StringBuilder sb;
        for (Node* d = NodeTraversal::next(*n, n); d; d = NodeTraversal::next(*d, n)) {
          tick();
          if (d->isTextNode()) {
            const String& data = static_cast<CharacterData*>(d)->data();
            tick(data.length() / 16);
            sb.append(data);
          }
        }
        return sb.releaseString();
      }
      case NodeType::Attribute: return static_cast<Attr*>(n)->value().string();
      case NodeType::Text:
      case NodeType::CDATASection:
      case NodeType::Comment:
      case NodeType::ProcessingInstruction: return static_cast<CharacterData*>(n)->data();
      default: return String::emptyString();
    }
  }
  bool toBool(const Value& v) {
    switch (v.type) {
      case VT::NodeSet: return !v.nodes.empty();
      case VT::Boolean: return v.boolean;
      case VT::Number: return v.number != 0 && !std::isnan(v.number);
      case VT::String: return !v.string.isEmpty();
    }
    return false;
  }
  String toStr(const Value& v) {
    switch (v.type) {
      case VT::NodeSet: return v.nodes.empty() ? String::emptyString() : stringValue(v.nodes.front());
      case VT::Boolean: return String(v.boolean ? "true" : "false");
      case VT::Number: return numberToString(v.number);
      case VT::String: return v.string;
    }
    return String::emptyString();
  }
  double toNum(const Value& v) {
    switch (v.type) {
      case VT::NodeSet:
      case VT::String: return stringToNumber(toStr(v));
      case VT::Boolean: return v.boolean ? 1 : 0;
      case VT::Number: return v.number;
    }
    return 0;
  }

  // --- document order -------------------------------------------------------------------
  void sortUnique(std::vector<Node*>& v) {
    if (v.size() < 2) return;
    auto baseOf = [](Node* n) -> Node* {
      if (n->isAttributeNode()) {
        if (Element* o = static_cast<Attr*>(n)->ownerElement()) return o;
      }
      return n;
    };
    std::unordered_set<const Node*> wanted;
    std::vector<Node*> roots;
    std::unordered_set<const Node*> seenRoots;
    wanted.reserve(v.size() * 2);
    for (Node* n : v) {
      Node* b = baseOf(n);
      if (!wanted.insert(b).second) continue;
      Node* r = rootOf(b);
      if (seenRoots.insert(r).second) roots.push_back(r);
    }
    std::unordered_map<const Node*, uint64_t> order;
    order.reserve(wanted.size() * 2);
    uint64_t counter = 0;
    for (Node* r : roots) {
      for (Node* n = r; n; n = NodeTraversal::next(*n, r)) {
        ++counter;
        if (wanted.count(n)) {
          order[n] = counter;
          if (order.size() == wanted.size()) break;
        }
      }
      if (order.size() == wanted.size()) break;
    }
    tick(counter);
    std::vector<std::pair<uint64_t, Node*>> keyed;
    keyed.reserve(v.size());
    for (Node* n : v) {
      Node* b = baseOf(n);
      uint64_t k = order[b] << 20;
      if (b != n) {
        const Attr* a = static_cast<Attr*>(n);
        const Element* el = static_cast<Element*>(b);
        size_t idx = 0;
        for (const Attribute& at : el->attributes()) {
          if (at.name.localName() == a->localName() && at.name.namespaceURI() == a->namespaceURI()) break;
          ++idx;
        }
        k |= std::min<size_t>(idx + 1, (1u << 20) - 1);
      }
      keyed.emplace_back(k, n);
    }
    std::sort(keyed.begin(), keyed.end(), [](const auto& a, const auto& b) { return a.first != b.first ? a.first < b.first : a.second < b.second; });
    v.clear();
    for (const auto& kv : keyed)
      if (v.empty() || v.back() != kv.second) v.push_back(kv.second);
  }

  // --- axes (§2.2) -----------------------------------------------------------------------
  static bool isReverse(Axis a) {
    return a == Axis::Ancestor || a == Axis::AncestorOrSelf || a == Axis::Preceding || a == Axis::PrecedingSibling;
  }

  // Nodes of `axis` from `n`, in axis order (reverse document order for reverse axes).
  void collectAxis(Axis axis, Node* n, std::vector<Node*>& out) {
    const bool attr = n->isAttributeNode();
    switch (axis) {
      case Axis::Self: out.push_back(n); break;
      case Axis::Child:
        for (Node* c = n->firstChild(); c; c = c->nextSibling()) out.push_back(c);
        break;
      case Axis::DescendantOrSelf: out.push_back(n); [[fallthrough]];
      case Axis::Descendant:
        for (Node* d = NodeTraversal::next(*n, n); d; d = NodeTraversal::next(*d, n)) out.push_back(d);
        break;
      case Axis::Parent:
        if (Node* p = parentOf(n)) out.push_back(p);
        break;
      case Axis::AncestorOrSelf: out.push_back(n); [[fallthrough]];
      case Axis::Ancestor:
        for (Node* p = parentOf(n); p; p = parentOf(p)) out.push_back(p);
        break;
      case Axis::FollowingSibling:
        if (!attr) for (Node* s = n->nextSibling(); s; s = s->nextSibling()) out.push_back(s);
        break;
      case Axis::PrecedingSibling:
        if (!attr) for (Node* s = n->previousSibling(); s; s = s->previousSibling()) out.push_back(s);
        break;
      case Axis::Following: {
        // After the node in document order, excluding descendants (attributes are never in the result);
        // an attribute's own element's descendants do follow it.
        Node* cur = attr ? (static_cast<Attr*>(n)->ownerElement() ? NodeTraversal::next(*static_cast<Attr*>(n)->ownerElement())
                                                                  : nullptr)
                         : NodeTraversal::nextSkippingChildren(*n);
        for (; cur; cur = NodeTraversal::next(*cur)) out.push_back(cur);
        break;
      }
      case Axis::Preceding: {
        Node* start = attr ? static_cast<Attr*>(n)->ownerElement() : n;
        if (!start) break;
        Node* ancestor = start->parentNode();
        for (Node* cur = NodeTraversal::previous(*start); cur; cur = NodeTraversal::previous(*cur)) {
          if (cur == ancestor) { ancestor = ancestor->parentNode(); continue; }  // ancestors are excluded
          out.push_back(cur);
        }
        break;
      }
      case Axis::Attribute:
        if (n->isElementNode()) {
          Element* el = static_cast<Element*>(n);
          for (size_t i = 0; i < el->attributeCount(); ++i) {
            const QualifiedName& q = el->attributeAt(i).name;
            if (!q.namespaceURI().isNull() && q.namespaceURI().view() == kXMLNSNamespace) continue;  // declarations are not attributes
            if (Attr* a = el->getAttributeNodeNS(q.namespaceURI(), q.localName())) out.push_back(a);
          }
        }
        break;
      case Axis::Namespace: break;  // namespace nodes are not exposed (Chrome parity)
    }
    tick(out.size() + 1);
  }

  // --- node tests (§2.3) ------------------------------------------------------------------
  bool matches(const NodeTest& t, Node* n, Axis axis) {
    switch (t.kind) {
      case NodeTest::Kind::AnyNode: return true;
      case NodeTest::Kind::Text: return n->isTextNode();
      case NodeTest::Kind::Comment: return n->nodeType() == NodeType::Comment;
      case NodeTest::Kind::PI:
        if (n->nodeType() != NodeType::ProcessingInstruction) return false;
        return !t.hasTarget || static_cast<ProcessingInstruction*>(n)->target() == t.target;
      case NodeTest::Kind::AnyName: return axis == Axis::Attribute ? n->isAttributeNode() : n->isElementNode();
      case NodeTest::Kind::NamespaceWildcard:
        if (axis == Axis::Attribute) return n->isAttributeNode() && sameNamespace(t.ns, static_cast<Attr*>(n)->namespaceURI());
        return n->isElementNode() && sameNamespace(t.ns, static_cast<Element*>(n)->namespaceURI());
      case NodeTest::Kind::Name:
        if (axis == Axis::Attribute) {
          if (!n->isAttributeNode()) return false;
          const Attr* a = static_cast<Attr*>(n);
          return a->localName().view() == t.local.view() && sameNamespace(t.ns, a->namespaceURI());
        } else {
          if (!n->isElementNode()) return false;
          const Element* e = static_cast<Element*>(n);
          // Chrome: in an HTML document, HTML elements match a name test
          // case-insensitively, and an unprefixed test addresses them.
          if (e->isHTMLElement() && n->document().isHTMLDocument() && (!t.prefixed || t.ns.view() == kXHTMLNamespace))
            return e->localName().string().equalsIgnoringASCIICase(t.local.view());
          return e->localName().view() == t.local.view() && sameNamespace(t.ns, e->namespaceURI());
        }
    }
    return false;
  }

  void applyPredicate(const Expr& pred, std::vector<Node*>& nodes) {
    std::vector<Node*> keep;
    const size_t size = nodes.size();
    for (size_t i = 0; i < size; ++i) {
      tick();
      Value v = eval(pred, Ctx{nodes[i], i + 1, size});
      bool ok = v.type == VT::Number ? v.number == static_cast<double>(i + 1) : toBool(v);
      if (ok) keep.push_back(nodes[i]);
    }
    nodes = std::move(keep);
  }

  void evalStep(const Step& st, const std::vector<Node*>& in, std::vector<Node*>& out) {
    std::vector<Node*> axisNodes, filtered;
    std::unordered_set<const Node*> seen;  // per-step dedup bounds `out` by the node count
    for (Node* n : in) {
      axisNodes.clear();
      filtered.clear();
      collectAxis(st.axis, n, axisNodes);
      for (Node* m : axisNodes)
        if (matches(st.test, m, st.axis)) filtered.push_back(m);
      for (const ExprPtr& p : st.predicates) {
        if (filtered.empty()) break;
        applyPredicate(*p, filtered);
      }
      if (isReverse(st.axis)) std::reverse(filtered.begin(), filtered.end());
      if (in.size() == 1) {
        out.insert(out.end(), filtered.begin(), filtered.end());
      } else {
        for (Node* m : filtered)
          if (seen.insert(m).second) out.push_back(m);
        tick(filtered.size());
      }
    }
    if (in.size() > 1) sortUnique(out);
  }

  Value evalPath(const Expr& e, const Ctx& c) {
    std::vector<Node*> cur;
    if (e.start) {
      Value v = eval(*e.start, c);
      if (v.type != VT::NodeSet) typeError("The expression is not a node-set and cannot be used as a path.");
      cur = std::move(v.nodes);
    } else if (e.absolute) {
      cur.push_back(rootOf(c.node));
    } else {
      cur.push_back(c.node);
    }
    for (const Step& st : e.steps) {
      if (cur.empty()) break;
      std::vector<Node*> next;
      evalStep(st, cur, next);
      cur = std::move(next);
    }
    return vNodes(std::move(cur));
  }

  // --- comparisons (§3.4) -------------------------------------------------------------------
  bool cmpAtomic(EK op, const Value& a, const Value& b) {
    if (op == EK::Eq || op == EK::Ne) {
      bool eq;
      if (a.type == VT::Boolean || b.type == VT::Boolean) eq = toBool(a) == toBool(b);
      else if (a.type == VT::Number || b.type == VT::Number) eq = toNum(a) == toNum(b);
      else eq = toStr(a).view() == toStr(b).view();
      return op == EK::Eq ? eq : !eq;
    }
    double x = toNum(a), y = toNum(b);
    switch (op) {
      case EK::Lt: return x < y;
      case EK::Le: return x <= y;
      case EK::Gt: return x > y;
      default: return x >= y;
    }
  }

  bool compare(EK op, const Value& a, const Value& b) {
    if (a.type == VT::NodeSet && b.type == VT::NodeSet) {
      std::vector<Value> rhs;
      rhs.reserve(b.nodes.size());
      for (Node* m : b.nodes) rhs.push_back(vStr(stringValue(m)));
      for (Node* n : a.nodes) {
        Value l = vStr(stringValue(n));
        for (const Value& r : rhs) {
          tick();
          if (cmpAtomic(op, l, r)) return true;
        }
      }
      return false;
    }
    if (a.type == VT::NodeSet || b.type == VT::NodeSet) {
      const bool left = a.type == VT::NodeSet;
      const Value& ns = left ? a : b;
      const Value& other = left ? b : a;
      if (other.type == VT::Boolean) {
        Value nb = vBool(!ns.nodes.empty());
        return left ? cmpAtomic(op, nb, other) : cmpAtomic(op, other, nb);
      }
      for (Node* n : ns.nodes) {
        tick();
        Value sv = vStr(stringValue(n));
        if (left ? cmpAtomic(op, sv, other) : cmpAtomic(op, other, sv)) return true;
      }
      return false;
    }
    return cmpAtomic(op, a, b);
  }

  // --- function library (§4) --------------------------------------------------------------------
  Value callFunction(const Expr& e, const Ctx& c);
  const std::vector<Node*>& nodeSetArg(Value& storage, const Expr& e, size_t i, const Ctx& c) {
    storage = eval(*e.args[i], c);
    if (storage.type != VT::NodeSet) typeError("The function argument is not a node-set.");
    return storage.nodes;
  }
  Node* nameTarget(const Expr& e, const Ctx& c) {
    if (e.args.empty()) return c.node;
    Value v = eval(*e.args[0], c);
    if (v.type != VT::NodeSet) typeError("The function argument is not a node-set.");
    return v.nodes.empty() ? nullptr : v.nodes.front();
  }
};

Value Evaluator::eval(const Expr& e, const Ctx& c) {
  tick();
  switch (e.kind) {
    case EK::Number: return vNum(e.number);
    case EK::Literal: return vStr(e.string);
    case EK::Or: return vBool(toBool(eval(*e.args[0], c)) || toBool(eval(*e.args[1], c)));
    case EK::And: return vBool(toBool(eval(*e.args[0], c)) && toBool(eval(*e.args[1], c)));
    case EK::Eq: case EK::Ne: case EK::Lt: case EK::Le: case EK::Gt: case EK::Ge: {
      Value a = eval(*e.args[0], c);
      Value b = eval(*e.args[1], c);
      return vBool(compare(e.kind, a, b));
    }
    case EK::Add: case EK::Sub: case EK::Mul: case EK::Div: case EK::Mod: {
      double a = toNum(eval(*e.args[0], c));
      double b = toNum(eval(*e.args[1], c));
      switch (e.kind) {
        case EK::Add: return vNum(a + b);
        case EK::Sub: return vNum(a - b);
        case EK::Mul: return vNum(a * b);
        case EK::Div: return vNum(a / b);
        default: return vNum(std::fmod(a, b));  // truncating remainder, as XPath 1.0 §3.5 mod
      }
    }
    case EK::Neg: return vNum(-toNum(eval(*e.args[0], c)));
    case EK::Union: {
      Value a = eval(*e.args[0], c);
      Value b = eval(*e.args[1], c);
      if (a.type != VT::NodeSet || b.type != VT::NodeSet) typeError("The operands of '|' must be node-sets.");
      a.nodes.insert(a.nodes.end(), b.nodes.begin(), b.nodes.end());
      sortUnique(a.nodes);
      return a;
    }
    case EK::Filter: {
      Value v = eval(*e.args[0], c);
      if (v.type != VT::NodeSet) typeError("A predicate was applied to a value that is not a node-set.");
      for (size_t i = 1; i < e.args.size(); ++i) applyPredicate(*e.args[i], v.nodes);
      return v;
    }
    case EK::Path: return evalPath(e, c);
    case EK::Call: return callFunction(e, c);
  }
  return vBool(false);
}

Value Evaluator::callFunction(const Expr& e, const Ctx& c) {
  auto str = [&](size_t i) { return toStr(eval(*e.args[i], c)); };
  auto strOrContext = [&]() { return e.args.empty() ? stringValue(c.node) : str(0); };
  switch (e.func) {
    case Func::Last: return vNum(static_cast<double>(c.size));
    case Func::Position: return vNum(static_cast<double>(c.pos));
    case Func::Count: {
      Value s;
      return vNum(static_cast<double>(nodeSetArg(s, e, 0, c).size()));
    }
    case Func::Id: {
      // §4.1 id(): the elements whose ID is among the whitespace-separated tokens of the argument.
      Value a = eval(*e.args[0], c);
      std::unordered_set<String> ids;
      auto addTokens = [&](const String& s) {
        for (const String& t : s.splitOnWhitespace()) ids.insert(t);
      };
      if (a.type == VT::NodeSet) for (Node* n : a.nodes) addTokens(stringValue(n));
      else addTokens(toStr(a));
      std::vector<Node*> out;
      if (!ids.empty()) {
        Node* root = rootOf(c.node);
        for (Node* n = root; n; n = NodeTraversal::next(*n, root)) {
          tick();
          if (!n->isElementNode()) continue;
          const AtomicString& id = static_cast<Element*>(n)->getAttribute(AtomicString("id"));
          if (!id.isNull() && ids.count(id.string())) out.push_back(n);
        }
      }
      return vNodes(std::move(out));
    }
    case Func::LocalName: {
      Node* n = nameTarget(e, c);
      if (!n) return vStr(String());
      if (n->isElementNode()) return vStr(static_cast<Element*>(n)->localName().string());
      if (n->isAttributeNode()) return vStr(static_cast<Attr*>(n)->localName().string());
      if (n->nodeType() == NodeType::ProcessingInstruction) return vStr(static_cast<ProcessingInstruction*>(n)->target());
      return vStr(String());
    }
    case Func::NamespaceURI: {
      Node* n = nameTarget(e, c);
      if (n && n->isElementNode()) return vStr(static_cast<Element*>(n)->namespaceURI().string());
      if (n && n->isAttributeNode()) return vStr(static_cast<Attr*>(n)->namespaceURI().string());
      return vStr(String());
    }
    case Func::Name: {
      Node* n = nameTarget(e, c);
      if (!n) return vStr(String());
      if (n->isElementNode()) return vStr(static_cast<Element*>(n)->tagQName().toString());
      if (n->isAttributeNode()) return vStr(static_cast<Attr*>(n)->name());
      if (n->nodeType() == NodeType::ProcessingInstruction) return vStr(static_cast<ProcessingInstruction*>(n)->target());
      return vStr(String());
    }
    case Func::String: return vStr(strOrContext());
    case Func::Concat: {
      StringBuilder sb;
      for (size_t i = 0; i < e.args.size(); ++i) {
        String s = str(i);
        tick(s.length() / 16);
        sb.append(s);
      }
      return vStr(sb.releaseString());
    }
    case Func::StartsWith: { String a = str(0), b = str(1); return vBool(a.startsWith(b.view())); }
    case Func::Contains: { String a = str(0), b = str(1); return vBool(a.contains(b.view())); }
    case Func::SubstringBefore: {
      String a = str(0), b = str(1);
      size_t i = a.find(b.view());
      return vStr(i == StringView::npos ? String() : a.substring(0, i));
    }
    case Func::SubstringAfter: {
      String a = str(0), b = str(1);
      size_t i = a.find(b.view());
      return vStr(i == StringView::npos ? String() : a.substring(i + b.length()));
    }
    case Func::Substring: {
      // §4.2: characters whose position p satisfies round(start) <= p < round(start) + round(length).
      String s = str(0);
      double start = xpathRound(toNum(eval(*e.args[1], c)));
      double end = std::numeric_limits<double>::infinity();
      if (e.args.size() > 2) end = start + xpathRound(toNum(eval(*e.args[2], c)));
      if (std::isnan(start) || std::isnan(end)) return vStr(String());
      double lo = std::max(start, 1.0);
      double hi = std::min(end, static_cast<double>(s.length()) + 1);
      if (lo >= hi) return vStr(String());
      return vStr(s.substring(static_cast<size_t>(lo) - 1, static_cast<size_t>(hi - lo)));
    }
    case Func::StringLength: return vNum(static_cast<double>(strOrContext().length()));
    case Func::NormalizeSpace: {
      String s = strOrContext();
      StringBuilder sb;
      bool pending = false;
      for (size_t i = 0; i < s.length(); ++i) {
        if (isXMLSpace(s[i])) { pending = !sb.isEmpty(); continue; }
        if (pending) sb.append(u' ');
        pending = false;
        sb.append(s[i]);
      }
      return vStr(sb.releaseString());
    }
    case Func::Translate: {
      String s = str(0), from = str(1), to = str(2);
      StringBuilder sb;
      for (size_t i = 0; i < s.length(); ++i) {
        size_t k = from.find(s[i]);
        if (k == StringView::npos) sb.append(s[i]);
        else if (k < to.length()) sb.append(to[k]);
      }
      return vStr(sb.releaseString());
    }
    case Func::Boolean: return vBool(toBool(eval(*e.args[0], c)));
    case Func::Not: return vBool(!toBool(eval(*e.args[0], c)));
    case Func::True: return vBool(true);
    case Func::False: return vBool(false);
    case Func::Lang: {
      // §4.3: the nearest xml:lang (Chrome also honours HTML lang) on the ancestor-or-self axis.
      String want = str(0).toLowerASCII();
      for (Node* n = c.node; n; n = parentOf(n)) {
        if (!n->isElementNode()) continue;
        Element* el = static_cast<Element*>(n);
        AtomicString v = el->getAttributeNS(AtomicString(kXMLNamespace), AtomicString("lang"));
        if (v.isNull()) v = el->getAttribute(AtomicString("lang"));
        if (v.isNull()) continue;
        String have = v.string().toLowerASCII();
        return vBool(have == want || (have.length() > want.length() && have.startsWith(want.view()) && have[want.length()] == '-'));
      }
      return vBool(false);
    }
    case Func::Number: return vNum(e.args.empty() ? stringToNumber(stringValue(c.node)) : toNum(eval(*e.args[0], c)));
    case Func::Sum: {
      Value s;
      double total = 0;
      for (Node* n : nodeSetArg(s, e, 0, c)) total += stringToNumber(stringValue(n));
      return vNum(total);
    }
    case Func::Floor: return vNum(std::floor(toNum(eval(*e.args[0], c))));
    case Func::Ceiling: return vNum(std::ceil(toNum(eval(*e.args[0], c))));
    case Func::Round: return vNum(xpathRound(toNum(eval(*e.args[0], c))));
  }
  return vBool(false);
}

}  // namespace

// XPath 1.0 §4.2 string(number): NaN, Infinity, -Infinity, no exponent, no
// trailing ".0", shortest decimal that round-trips.
String numberToString(double d) {
  if (std::isnan(d)) return String("NaN");
  if (std::isinf(d)) return String(d > 0 ? "Infinity" : "-Infinity");
  if (d == 0) return String("0");
  char buf[48];
  int prec = 1;
  for (; prec <= 17; ++prec) {
    std::snprintf(buf, sizeof buf, "%.*e", prec - 1, d);
    if (std::strtod(buf, nullptr) == d) break;
  }
  std::string digits;
  const char* p = buf;
  bool neg = false;
  if (*p == '-') { neg = true; ++p; }
  for (; *p && *p != 'e'; ++p)
    if (*p >= '0' && *p <= '9') digits.push_back(*p);
  int exp10 = *p == 'e' ? std::atoi(p + 1) : 0;
  while (digits.size() > 1 && digits.back() == '0') digits.pop_back();
  int point = exp10 + 1;  // digits before the decimal point
  std::string out = neg ? "-" : "";
  if (point <= 0) out += "0." + std::string(static_cast<size_t>(-point), '0') + digits;
  else if (static_cast<size_t>(point) >= digits.size()) out += digits + std::string(static_cast<size_t>(point) - digits.size(), '0');
  else out += digits.substr(0, static_cast<size_t>(point)) + "." + digits.substr(static_cast<size_t>(point));
  return String(out.c_str());
}

Value evaluate(const Expr& expr, Node& context) {
  Evaluator ev;
  return ev.eval(expr, Ctx{&context, 1, 1});
}

bool valueToBoolean(const Value& v) { return Evaluator().toBool(v); }
double valueToNumber(const Value& v) { return Evaluator().toNum(v); }
String valueToString(const Value& v) { return Evaluator().toStr(v); }

}  // namespace web::dom::xpath
