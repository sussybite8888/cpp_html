// A compact backtracking matcher for the `pattern` attribute (HTML §4.10.5.3.6: the value must match
// ^(?:pattern)$ as a JavaScript RegExp). It covers the syntax authors use in patterns: alternation, groups (capturing,
// non-capturing, lookahead), character classes, \d \w \s \b, quantifiers (greedy and lazy, {n,m}) and back references.
// A pattern outside that syntax reports `valid = false` (the attribute is then ignored, as for an uncompilable
// pattern). The js layer should install QuickJS libregexp (lre_compile/lre_exec with the v flag) through
// setPatternMatcher for exact semantics. Matching is bounded by a recursion-depth and a step budget; repeats of a
// single character ([a-z]*, \d+, .*) are iterated and stay exact at any length, but a hostile pattern or a very long
// value for a nested repeat such as (a|b)* exhausts the budget and then counts as a match (fails open) rather than
// running away or overflowing the stack.
#include <memory>

#include "base/string_utils.h"
#include "html/forms/form_support.h"

namespace web::html::forms {
namespace {

struct Node;
using NodeP = std::unique_ptr<Node>;
struct Range {
  uint32_t lo, hi;
};
struct Node {
  enum Kind { Char, Any, Class, Seq, Alt, Group, Repeat, Bol, Eol, WordB, NotWordB, Look, Backref } kind = Seq;
  uint32_t ch = 0;                 // Char
  bool negate = false;             // Class (negated), Look (negative lookahead)
  std::vector<Range> ranges;       // Class
  std::vector<NodeP> kids;         // Seq, Alt (children); Group, Repeat, Look (one child)
  int capture = -1;                // Group: capture index, Backref: index
  int min = 0, max = -1;           // Repeat (max -1 = unbounded)
  bool lazy = false;
};

class Parser {
 public:
  explicit Parser(StringView s) : s_(s) {}
  NodeP parse() {
    NodeP n = alt();
    if (failed_ || i_ != s_.size()) return nullptr;
    return n;
  }
  int captures = 0;

 private:
  bool more() const { return i_ < s_.size(); }
  NodeP alt() {
    if (++depth_ > 200) failed_ = true;  // nesting this deep is hostile: the pattern is treated as uncompilable
    struct Leave {
      int& d;
      ~Leave() { --d; }
    } leave{depth_};
    NodeP a = std::make_unique<Node>();
    if (failed_) return a;
    a->kind = Node::Alt;
    a->kids.push_back(seq());
    while (more() && s_[i_] == '|') {
      ++i_;
      a->kids.push_back(seq());
    }
    return a;
  }
  NodeP seq() {
    NodeP q = std::make_unique<Node>();
    while (more() && s_[i_] != '|' && s_[i_] != ')' && !failed_) {
      NodeP t = term();
      if (!t) break;
      q->kids.push_back(std::move(t));
    }
    return q;
  }
  NodeP make(Node::Kind k) {
    NodeP n = std::make_unique<Node>();
    n->kind = k;
    return n;
  }
  bool number(int& out) {
    if (!more() || !isASCIIDigit(s_[i_])) return false;
    long v = 0;
    while (more() && isASCIIDigit(s_[i_])) v = std::min(v * 10 + (s_[i_++] - '0'), 100000L);
    out = static_cast<int>(v);
    return true;
  }
  NodeP term() {
    NodeP a = atom();
    if (!a || failed_) return a;
    if (!more()) return a;
    int mn = -1, mx = -1;
    char16_t c = s_[i_];
    if (c == '*') mn = 0, mx = -1, ++i_;
    else if (c == '+') mn = 1, mx = -1, ++i_;
    else if (c == '?') mn = 0, mx = 1, ++i_;
    else if (c == '{') {
      size_t save = i_++;
      int lo = 0, hi = -1;
      if (number(lo)) {
        hi = lo;
        if (more() && s_[i_] == ',') {
          ++i_;
          if (!number(hi)) hi = -1;
        }
        if (more() && s_[i_] == '}') {
          ++i_;
          mn = lo, mx = hi;
          if (hi != -1 && hi < lo) failed_ = true;
        } else i_ = save;
      } else i_ = save;
      if (mn < 0) {  // a lone '{' is a literal (Annex B)
        i_ = save + 1;
        NodeP lit = make(Node::Char);
        lit->ch = '{';
        NodeP seqn = make(Node::Seq);
        seqn->kids.push_back(std::move(a));
        seqn->kids.push_back(std::move(lit));
        return seqn;
      }
    } else return a;
    NodeP r = make(Node::Repeat);
    r->min = mn, r->max = mx;
    if (more() && s_[i_] == '?') r->lazy = true, ++i_;
    r->kids.push_back(std::move(a));
    return r;
  }
  uint32_t escapeChar(char16_t e) {
    switch (e) {
      case 't': return '\t';
      case 'n': return '\n';
      case 'r': return '\r';
      case 'f': return '\f';
      case 'v': return '\v';
      case '0': return 0;
      default: return e;
    }
  }
  bool classEscape(char16_t e, std::vector<Range>& out, bool& negateSet) {
    negateSet = false;
    switch (e) {
      case 'd': out.push_back({'0', '9'}); return true;
      case 'D': out.push_back({'0', '9'}); negateSet = true; return true;
      case 'w': out.insert(out.end(), {{'a', 'z'}, {'A', 'Z'}, {'0', '9'}, {'_', '_'}}); return true;
      case 'W': out.insert(out.end(), {{'a', 'z'}, {'A', 'Z'}, {'0', '9'}, {'_', '_'}}); negateSet = true; return true;
      case 's': out.insert(out.end(), {{9, 13}, {32, 32}, {0xA0, 0xA0}, {0x2028, 0x2029}, {0xFEFF, 0xFEFF}, {0x2000, 0x200A}}); return true;
      case 'S': out.insert(out.end(), {{9, 13}, {32, 32}, {0xA0, 0xA0}, {0x2028, 0x2029}, {0xFEFF, 0xFEFF}, {0x2000, 0x200A}}); negateSet = true; return true;
      default: return false;
    }
  }
  uint32_t hexEscape(size_t digits) {
    uint32_t v = 0;
    for (size_t k = 0; k < digits; ++k) {
      if (!more() || !isASCIIHexDigit(s_[i_])) { failed_ = true; return 0; }
      v = v * 16 + hexDigitValue(s_[i_++]);
    }
    return v;
  }
  NodeP atom() {
    char16_t c = s_[i_++];
    switch (c) {
      case '(': {
        NodeP g = make(Node::Group);
        if (more() && s_[i_] == '?') {
          if (i_ + 1 < s_.size() && s_[i_ + 1] == ':') i_ += 2;
          else if (i_ + 1 < s_.size() && (s_[i_ + 1] == '=' || s_[i_ + 1] == '!')) {
            g->kind = Node::Look;
            g->negate = s_[i_ + 1] == '!';
            i_ += 2;
          } else { failed_ = true; return nullptr; }
        } else g->capture = ++captures;
        g->kids.push_back(alt());
        if (!more() || s_[i_] != ')') { failed_ = true; return nullptr; }
        ++i_;
        return g;
      }
      case '[': {
        NodeP k = make(Node::Class);
        if (more() && s_[i_] == '^') k->negate = true, ++i_;
        while (more() && s_[i_] != ']') {
          uint32_t lo;
          bool neg = false;
          if (s_[i_] == '\\' && i_ + 1 < s_.size()) {
            char16_t e = s_[i_ + 1];
            i_ += 2;
            if (classEscape(e, k->ranges, neg)) {
              if (neg) { failed_ = true; return nullptr; }  // negated shorthand inside a class: outside the subset
              continue;
            }
            lo = e == 'x' ? hexEscape(2) : e == 'u' ? hexEscape(4) : e == 'b' ? 8 : escapeChar(e);
          } else lo = s_[i_++];
          uint32_t hi = lo;
          if (i_ + 1 < s_.size() && s_[i_] == '-' && s_[i_ + 1] != ']') {
            ++i_;
            if (s_[i_] == '\\' && i_ + 1 < s_.size()) {
              char16_t e = s_[i_ + 1];
              i_ += 2;
              hi = e == 'x' ? hexEscape(2) : e == 'u' ? hexEscape(4) : escapeChar(e);
            } else hi = s_[i_++];
            if (hi < lo) { failed_ = true; return nullptr; }
          }
          k->ranges.push_back({lo, hi});
        }
        if (!more()) { failed_ = true; return nullptr; }
        ++i_;
        return k;
      }
      case '.': return make(Node::Any);
      case '^': return make(Node::Bol);
      case '$': return make(Node::Eol);
      case '*': case '+': case '?': failed_ = true; return nullptr;
      case '\\': {
        if (!more()) { failed_ = true; return nullptr; }
        char16_t e = s_[i_++];
        NodeP k = make(Node::Class);
        bool neg;
        if (classEscape(e, k->ranges, neg)) {
          k->negate = neg;
          return k;
        }
        if (e == 'b') return make(Node::WordB);
        if (e == 'B') return make(Node::NotWordB);
        if (e >= '1' && e <= '9') {
          NodeP b = make(Node::Backref);
          b->capture = e - '0';
          return b;
        }
        NodeP ch = make(Node::Char);
        ch->ch = e == 'x' ? hexEscape(2) : e == 'u' ? hexEscape(4) : escapeChar(e);
        return ch;
      }
      default: {
        NodeP ch = make(Node::Char);
        ch->ch = c;
        return ch;
      }
    }
  }
  StringView s_;
  size_t i_ = 0;
  bool failed_ = false;
  int depth_ = 0;
};

class Matcher {
 public:
  Matcher(StringView text, int captures) : t_(text), caps_(static_cast<size_t>(captures) + 1, {-1, -1}) {}
  bool matchAll(const Node& root) { return m(root, 0, [&](size_t p) { return p == t_.size(); }); }

 private:
  using Cont = std::function<bool(size_t)>;
  static bool isWord(char16_t c) { return isASCIIAlphanumeric(c) || c == '_'; }
  bool inClass(const Node& k, uint32_t c) const {
    bool in = false;
    for (const Range& r : k.ranges)
      if (c >= r.lo && c <= r.hi) { in = true; break; }
    return in != k.negate;
  }
  bool seq(const Node& n, size_t idx, size_t p, const Cont& k) {
    if (idx == n.kids.size()) return k(p);
    return m(*n.kids[idx], p, [&, idx](size_t q) { return seq(n, idx + 1, q, k); });
  }
  // The single-character node a repeat body reduces to (through non-capturing groups and one-alternative sequences).
  static const Node* leaf(const Node& n) {
    switch (n.kind) {
      case Node::Char: case Node::Any: case Node::Class: return &n;
      case Node::Alt: case Node::Seq: return n.kids.size() == 1 ? leaf(*n.kids[0]) : nullptr;
      case Node::Group: return n.capture < 0 ? leaf(*n.kids[0]) : nullptr;
      default: return nullptr;
    }
  }
  // Width of the character `one` matches at p, 0 for no match.
  size_t step(const Node& one, size_t p) const {
    if (p >= t_.size()) return 0;
    if (one.kind == Node::Char) return t_[p] == one.ch ? 1 : 0;
    if (one.kind == Node::Class) return inClass(one, t_[p]) ? 1 : 0;
    if (t_[p] == '\n' || t_[p] == '\r') return 0;
    return (t_[p] >= 0xD800 && t_[p] < 0xDC00 && p + 1 < t_.size()) ? 2 : 1;
  }
  // A repeat of a single-character body: iterate instead of recursing per character, so a simple pattern such as
  // [a-z]* stays exact however long the value is (only the continuation is tried per candidate end).
  bool repLeaf(const Node& n, const Node& one, size_t p, const Cont& k) {
    std::vector<size_t> ends{p};  // ends[i] = position after i repetitions
    size_t q = p;
    while (n.max < 0 || static_cast<int>(ends.size()) - 1 < n.max) {
      if (n.lazy && static_cast<int>(ends.size()) - 1 >= n.min) break;  // lazy: extended on demand below
      size_t w = step(one, q);
      if (w == 0) break;
      q += w;
      ends.push_back(q);
    }
    if (!n.lazy) {
      for (size_t i = ends.size(); i-- > static_cast<size_t>(n.min);) {
        if (++steps_ > kMaxSteps) return true;
        if (k(ends[i])) return true;
      }
      return false;
    }
    // Lazy: grow one repetition at a time from the minimum.
    if (static_cast<int>(ends.size()) - 1 < n.min) return false;
    size_t pos = ends.back();
    int count = static_cast<int>(ends.size()) - 1;
    for (;;) {
      if (++steps_ > kMaxSteps) return true;
      if (k(pos)) return true;
      if (n.max >= 0 && count >= n.max) return false;
      size_t w = step(one, pos);
      if (w == 0) return false;
      pos += w;
      ++count;
    }
  }
  bool rep(const Node& n, int count, size_t p, const Cont& k) {
    if (++steps_ > kMaxSteps) return true;
    const Node& body = *n.kids[0];
    if (count == 0)
      if (const Node* one = leaf(body)) return repLeaf(n, *one, p, k);
    auto more = [&] { return (n.max < 0 || count < n.max) && m(body, p, [&](size_t q) { return q != p && rep(n, count + 1, q, k); }); };
    if (count < n.min) return more();
    if (n.lazy) return k(p) || more();
    return more() || k(p);
  }
  bool m(const Node& n, size_t p, const Cont& k) {
    if (++steps_ > kMaxSteps) return true;  // budget spent: give up as "matches"
    // The continuations recurse once per consumed character; bound the depth so a hostile value cannot exhaust the stack.
    if (depth_ >= kMaxDepth) return steps_ = kMaxSteps + 1, true;
    struct Depth {
      size_t& d;
      explicit Depth(size_t& x) : d(x) { ++d; }
      ~Depth() { --d; }
    } depthGuard(depth_);
    switch (n.kind) {
      case Node::Char: return p < t_.size() && t_[p] == n.ch && k(p + 1);
      case Node::Any: {
        if (p >= t_.size() || t_[p] == '\n' || t_[p] == '\r') return false;
        size_t w = (t_[p] >= 0xD800 && t_[p] < 0xDC00 && p + 1 < t_.size()) ? 2 : 1;
        return k(p + w);
      }
      case Node::Class: return p < t_.size() && inClass(n, t_[p]) && k(p + 1);
      case Node::Seq: return seq(n, 0, p, k);
      case Node::Alt:
        for (const NodeP& a : n.kids)
          if (m(*a, p, k)) return true;
        return false;
      case Node::Group: {
        if (n.capture < 0) return m(*n.kids[0], p, k);
        auto saved = caps_[n.capture];
        bool ok = m(*n.kids[0], p, [&](size_t q) {
          auto inner = caps_[n.capture];
          caps_[n.capture] = {static_cast<long>(p), static_cast<long>(q)};
          if (k(q)) return true;
          caps_[n.capture] = inner;
          return false;
        });
        if (!ok) caps_[n.capture] = saved;
        return ok;
      }
      case Node::Repeat: return rep(n, 0, p, k);
      case Node::Bol: return p == 0 && k(p);
      case Node::Eol: return p == t_.size() && k(p);
      case Node::WordB:
      case Node::NotWordB: {
        bool a = p > 0 && isWord(t_[p - 1]), b = p < t_.size() && isWord(t_[p]);
        return ((a != b) == (n.kind == Node::WordB)) && k(p);
      }
      case Node::Look: {
        bool found = m(*n.kids[0], p, [](size_t) { return true; });
        return found != n.negate && k(p);
      }
      case Node::Backref: {
        if (n.capture >= static_cast<int>(caps_.size()) || caps_[n.capture].first < 0) return k(p);
        StringView cap = t_.substr(caps_[n.capture].first, caps_[n.capture].second - caps_[n.capture].first);
        return t_.substr(p, cap.size()) == cap && k(p + cap.size());
      }
    }
    return false;
  }
  StringView t_;
  std::vector<std::pair<long, long>> caps_;
  size_t steps_ = 0;
  size_t depth_ = 0;
  static constexpr size_t kMaxDepth = 12000, kMaxSteps = 400000;
};

PatternMatcher& hook() {
  static PatternMatcher matcher = nullptr;
  return matcher;
}

}  // namespace

void setPatternMatcher(PatternMatcher matcher) { hook() = matcher; }

bool patternMatches(const String& pattern, const String& value, bool& valid) {
  if (hook()) return hook()(pattern, value, valid);
  Parser parser(pattern.view());
  NodeP root = parser.parse();
  valid = root != nullptr;
  if (!valid) return true;
  Matcher matcher(value.view(), parser.captures);
  return matcher.matchAll(*root);
}

}  // namespace web::html::forms
