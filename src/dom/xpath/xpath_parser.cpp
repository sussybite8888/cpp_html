// XPath 1.0 lexer and recursive-descent parser (XPath 1.0 §3 and the lexical
// disambiguation rules of §3.7). Owner: dom-xpath.
#include <algorithm>

#include "dom/xpath/xpath_ast.h"

namespace web::dom::xpath {
namespace {

using EK = Expr::Kind;

enum class Tok : uint8_t {
  End, LParen, RParen, LBracket, RBracket, Dot, DotDot, At, Comma, DoubleColon, Slash, DoubleSlash, Pipe,
  Plus, Minus, Eq, Ne, Lt, Le, Gt, Ge, Star, Multiply, Number, Literal, Name, AxisName, NodeType, FunctionName,
  And, Or, Mod, Div, Variable,
};

struct Token {
  Tok type = Tok::End;
  String text;     // Literal value, name text, prefix for Name when prefixed
  String prefix;   // QName prefix
  bool hasPrefix = false;
  bool wildcard = false;  // prefix:*
  double number = 0;
};

constexpr uint32_t kMaxDepth = 512;   // AST depth: bounds evaluator and destructor recursion
constexpr uint32_t kMaxNesting = 256;  // parser recursion
constexpr size_t kMaxTokens = 1u << 20;

[[noreturn]] void syntaxError(const char* msg) { throw Error{Error::Kind::Syntax, String(msg)}; }

bool isSpace(char16_t c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
bool isDigit(char16_t c) { return c >= '0' && c <= '9'; }
// XML 1.0 NameStartChar / NameChar without ':' (NCName). Non-ASCII is accepted
// except the ranges XML excludes outright.
bool isNameStart(char16_t c) {
  if (c < 0x80) return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
  return c >= 0xC0 && c != 0xD7 && c != 0xF7 && c != 0xFFFE && c != 0xFFFF && !(c >= 0x2190 && c <= 0x2BFF);
}
bool isNameChar(char16_t c) {
  if (isNameStart(c) || isDigit(c) || c == '-' || c == '.') return true;
  return c == 0xB7 || (c >= 0x300 && c <= 0x36F) || c == 0x203F || c == 0x2040 || (c >= 0xD800 && c <= 0xDFFF);
}

struct Lexer {
  StringView s;
  size_t i = 0;
  std::vector<Token> out;

  char16_t at(size_t k) const { return k < s.size() ? s[k] : 0; }
  void skipSpace() { while (i < s.size() && isSpace(s[i])) ++i; }

  // §3.7: if there is a preceding token and it is not one of @, ::, (, [, , or
  // an Operator, then a following '*' is MultiplyOperator and an NCName is an
  // OperatorName.
  bool precedingForcesOperator() const {
    if (out.empty()) return false;
    switch (out.back().type) {
      case Tok::At: case Tok::DoubleColon: case Tok::LParen: case Tok::LBracket: case Tok::Comma:
      case Tok::And: case Tok::Or: case Tok::Mod: case Tok::Div: case Tok::Multiply: case Tok::Slash:
      case Tok::DoubleSlash: case Tok::Pipe: case Tok::Plus: case Tok::Minus: case Tok::Eq: case Tok::Ne:
      case Tok::Lt: case Tok::Le: case Tok::Gt: case Tok::Ge:
        return false;
      default: return true;
    }
  }

  String ncname() {
    size_t b = i;
    if (!isNameStart(at(i))) syntaxError("Invalid name in XPath expression");
    ++i;
    while (i < s.size() && isNameChar(s[i])) ++i;
    return String(s.substr(b, i - b));
  }

  void push(Tok t) { Token k; k.type = t; out.push_back(std::move(k)); }

  void run() {
    for (;;) {
      skipSpace();
      if (i >= s.size()) break;
      if (out.size() > kMaxTokens) syntaxError("XPath expression is too long");
      char16_t c = s[i];
      switch (c) {
        case '(': ++i; push(Tok::LParen); continue;
        case ')': ++i; push(Tok::RParen); continue;
        case '[': ++i; push(Tok::LBracket); continue;
        case ']': ++i; push(Tok::RBracket); continue;
        case '@': ++i; push(Tok::At); continue;
        case ',': ++i; push(Tok::Comma); continue;
        case '|': ++i; push(Tok::Pipe); continue;
        case '+': ++i; push(Tok::Plus); continue;
        case '-': ++i; push(Tok::Minus); continue;
        case '=': ++i; push(Tok::Eq); continue;
        case '!':
          if (at(i + 1) != '=') syntaxError("Unexpected '!' in XPath expression");
          i += 2; push(Tok::Ne); continue;
        case '<': if (at(i + 1) == '=') { i += 2; push(Tok::Le); } else { ++i; push(Tok::Lt); } continue;
        case '>': if (at(i + 1) == '=') { i += 2; push(Tok::Ge); } else { ++i; push(Tok::Gt); } continue;
        case '/': if (at(i + 1) == '/') { i += 2; push(Tok::DoubleSlash); } else { ++i; push(Tok::Slash); } continue;
        case ':':
          if (at(i + 1) != ':') syntaxError("Unexpected ':' in XPath expression");
          i += 2; push(Tok::DoubleColon); continue;
        case '*': {
          ++i;
          push(precedingForcesOperator() ? Tok::Multiply : Tok::Star);
          continue;
        }
        case '"': case '\'': {
          size_t e = s.find(c, i + 1);
          if (e == StringView::npos) syntaxError("Unterminated string literal in XPath expression");
          Token k; k.type = Tok::Literal; k.text = String(s.substr(i + 1, e - i - 1));
          out.push_back(std::move(k));
          i = e + 1;
          continue;
        }
        case '$': {
          ++i;
          Token k; k.type = Tok::Variable;
          k.text = ncname();
          if (at(i) == ':' && at(i + 1) != ':') { ++i; ncname(); }
          out.push_back(std::move(k));
          continue;
        }
        default: break;
      }
      if (c == '.' && !isDigit(at(i + 1))) {
        if (at(i + 1) == '.') { i += 2; push(Tok::DotDot); } else { ++i; push(Tok::Dot); }
        continue;
      }
      if (isDigit(c) || c == '.') {
        size_t b = i;
        while (isDigit(at(i))) ++i;
        if (at(i) == '.') { ++i; while (isDigit(at(i))) ++i; }
        std::string ascii;
        for (size_t k = b; k < i; ++k) ascii.push_back(static_cast<char>(s[k]));
        Token k; k.type = Tok::Number; k.number = std::strtod(ascii.c_str(), nullptr);
        out.push_back(std::move(k));
        continue;
      }
      if (isNameStart(c)) { lexName(); continue; }
      syntaxError("Unexpected character in XPath expression");
    }
    push(Tok::End);
  }

  void lexName() {
    Token k;
    k.text = ncname();
    if (precedingForcesOperator()) {
      if (k.text == "and") k.type = Tok::And;
      else if (k.text == "or") k.type = Tok::Or;
      else if (k.text == "mod") k.type = Tok::Mod;
      else if (k.text == "div") k.type = Tok::Div;
      else syntaxError("Expected an operator in XPath expression");
      out.push_back(std::move(k));
      return;
    }
    // QName: NCName ':' NCName, or NCName ':' '*' (but not 'axis::').
    if (at(i) == ':' && at(i + 1) != ':') {
      k.hasPrefix = true;
      k.prefix = k.text;
      ++i;
      if (at(i) == '*') { ++i; k.wildcard = true; k.text = String(); }
      else k.text = ncname();
      k.type = Tok::Name;
      size_t after = i;
      skipSpace();
      if (!k.wildcard && at(i) == '(') k.type = Tok::FunctionName;  // a prefixed function name is never defined
      i = after;
      out.push_back(std::move(k));
      return;
    }
    size_t save = i;
    skipSpace();
    if (at(i) == '(') {
      bool nodeType = k.text == "comment" || k.text == "text" || k.text == "processing-instruction" || k.text == "node";
      k.type = nodeType ? Tok::NodeType : Tok::FunctionName;
    } else if (at(i) == ':' && at(i + 1) == ':') {
      k.type = Tok::AxisName;
    } else {
      k.type = Tok::Name;
    }
    i = save;
    out.push_back(std::move(k));
  }
};

struct FuncInfo { const char16_t* name; Func func; int min; int max; };
constexpr FuncInfo kFuncs[] = {
    {u"last", Func::Last, 0, 0}, {u"position", Func::Position, 0, 0}, {u"count", Func::Count, 1, 1},
    {u"id", Func::Id, 1, 1}, {u"local-name", Func::LocalName, 0, 1}, {u"namespace-uri", Func::NamespaceURI, 0, 1},
    {u"name", Func::Name, 0, 1}, {u"string", Func::String, 0, 1}, {u"concat", Func::Concat, 2, -1},
    {u"starts-with", Func::StartsWith, 2, 2}, {u"contains", Func::Contains, 2, 2},
    {u"substring-before", Func::SubstringBefore, 2, 2}, {u"substring-after", Func::SubstringAfter, 2, 2},
    {u"substring", Func::Substring, 2, 3}, {u"string-length", Func::StringLength, 0, 1},
    {u"normalize-space", Func::NormalizeSpace, 0, 1}, {u"translate", Func::Translate, 3, 3},
    {u"boolean", Func::Boolean, 1, 1}, {u"not", Func::Not, 1, 1}, {u"true", Func::True, 0, 0},
    {u"false", Func::False, 0, 0}, {u"lang", Func::Lang, 1, 1}, {u"number", Func::Number, 0, 1},
    {u"sum", Func::Sum, 1, 1}, {u"floor", Func::Floor, 1, 1}, {u"ceiling", Func::Ceiling, 1, 1},
    {u"round", Func::Round, 1, 1},
};

struct AxisInfo { const char16_t* name; Axis axis; };
constexpr AxisInfo kAxes[] = {
    {u"ancestor", Axis::Ancestor}, {u"ancestor-or-self", Axis::AncestorOrSelf}, {u"attribute", Axis::Attribute},
    {u"child", Axis::Child}, {u"descendant", Axis::Descendant}, {u"descendant-or-self", Axis::DescendantOrSelf},
    {u"following", Axis::Following}, {u"following-sibling", Axis::FollowingSibling}, {u"namespace", Axis::Namespace},
    {u"parent", Axis::Parent}, {u"preceding", Axis::Preceding}, {u"preceding-sibling", Axis::PrecedingSibling},
    {u"self", Axis::Self},
};

class Parser {
 public:
  Parser(std::vector<Token> toks, const PrefixResolver& r) : t_(std::move(toks)), resolver_(r) {}

  ExprPtr parseAll() {
    ExprPtr e = parseOr();
    if (cur().type != Tok::End) syntaxError("Unexpected token in XPath expression");
    return e;
  }

 private:
  std::vector<Token> t_;
  size_t p_ = 0;
  const PrefixResolver& resolver_;
  uint32_t nesting_ = 0;

  const Token& cur() const { return t_[p_]; }
  bool is(Tok k) const { return cur().type == k; }
  bool accept(Tok k) { if (is(k)) { ++p_; return true; } return false; }
  void expect(Tok k) { if (!accept(k)) syntaxError("Unexpected token in XPath expression"); }

  ExprPtr make(EK k) { auto e = std::make_unique<Expr>(); e->kind = k; return e; }
  ExprPtr binary(EK k, ExprPtr a, ExprPtr b) {
    auto e = make(k);
    e->depth = std::max(a->depth, b->depth) + 1;
    if (e->depth > kMaxDepth) syntaxError("XPath expression is nested too deeply");
    e->args.push_back(std::move(a));
    e->args.push_back(std::move(b));
    return e;
  }
  struct Nest {
    Parser& p;
    explicit Nest(Parser& pp) : p(pp) { if (++p.nesting_ > kMaxNesting) syntaxError("XPath expression is nested too deeply"); }
    ~Nest() { --p.nesting_; }
  };

  ExprPtr parseOr() {
    Nest n(*this);
    ExprPtr l = parseAnd();
    while (accept(Tok::Or)) l = binary(EK::Or, std::move(l), parseAnd());
    return l;
  }
  ExprPtr parseAnd() {
    ExprPtr l = parseEquality();
    while (accept(Tok::And)) l = binary(EK::And, std::move(l), parseEquality());
    return l;
  }
  ExprPtr parseEquality() {
    ExprPtr l = parseRelational();
    for (;;) {
      if (accept(Tok::Eq)) l = binary(EK::Eq, std::move(l), parseRelational());
      else if (accept(Tok::Ne)) l = binary(EK::Ne, std::move(l), parseRelational());
      else return l;
    }
  }
  ExprPtr parseRelational() {
    ExprPtr l = parseAdditive();
    for (;;) {
      EK k;
      if (is(Tok::Lt)) k = EK::Lt; else if (is(Tok::Le)) k = EK::Le;
      else if (is(Tok::Gt)) k = EK::Gt; else if (is(Tok::Ge)) k = EK::Ge;
      else return l;
      ++p_;
      l = binary(k, std::move(l), parseAdditive());
    }
  }
  ExprPtr parseAdditive() {
    ExprPtr l = parseMultiplicative();
    for (;;) {
      if (accept(Tok::Plus)) l = binary(EK::Add, std::move(l), parseMultiplicative());
      else if (accept(Tok::Minus)) l = binary(EK::Sub, std::move(l), parseMultiplicative());
      else return l;
    }
  }
  ExprPtr parseMultiplicative() {
    ExprPtr l = parseUnary();
    for (;;) {
      if (accept(Tok::Multiply)) l = binary(EK::Mul, std::move(l), parseUnary());
      else if (accept(Tok::Div)) l = binary(EK::Div, std::move(l), parseUnary());
      else if (accept(Tok::Mod)) l = binary(EK::Mod, std::move(l), parseUnary());
      else return l;
    }
  }
  ExprPtr parseUnary() {
    size_t negs = 0;
    while (accept(Tok::Minus)) ++negs;
    ExprPtr e = parseUnion();
    // A run of unary minuses folds into one Neg (odd) or two (even, still
    // converting to number), so a hostile "- - - ..." run builds no deep chain.
    for (size_t i = 0, count = negs == 0 ? 0 : (negs % 2 ? 1 : 2); i < count; ++i) {
      auto n = make(EK::Neg);
      n->depth = e->depth + 1;
      n->args.push_back(std::move(e));
      e = std::move(n);
    }
    return e;
  }
  ExprPtr parseUnion() {
    ExprPtr l = parsePathExpr();
    while (accept(Tok::Pipe)) l = binary(EK::Union, std::move(l), parsePathExpr());
    return l;
  }

  bool startsStep() const {
    switch (cur().type) {
      case Tok::Dot: case Tok::DotDot: case Tok::At: case Tok::Star: case Tok::Name: case Tok::AxisName:
      case Tok::NodeType: return true;
      default: return false;
    }
  }

  // PathExpr ::= LocationPath | FilterExpr | FilterExpr '/' RelativeLocationPath | FilterExpr '//' RelativeLocationPath
  ExprPtr parsePathExpr() {
    Nest n(*this);
    auto path = make(EK::Path);
    if (is(Tok::Slash) || is(Tok::DoubleSlash)) {
      path->absolute = true;
      if (accept(Tok::Slash)) {
        if (!startsStep()) return path;  // '/' alone selects the root
      } else {
        ++p_;
        path->steps.push_back(descendantOrSelfStep());
      }
      parseRelative(*path);
      return path;
    }
    if (startsStep()) {
      parseRelative(*path);
      return path;
    }
    ExprPtr f = parseFilter();
    if (!is(Tok::Slash) && !is(Tok::DoubleSlash)) return f;
    path->depth = f->depth + 1;
    path->start = std::move(f);
    if (accept(Tok::DoubleSlash)) path->steps.push_back(descendantOrSelfStep());
    else expect(Tok::Slash);
    parseRelative(*path);
    return path;
  }

  static Step descendantOrSelfStep() {
    Step s;
    s.axis = Axis::DescendantOrSelf;
    s.test.kind = NodeTest::Kind::AnyNode;
    return s;
  }

  void parseRelative(Expr& path) {
    for (;;) {
      path.steps.push_back(parseStep());
      if (path.steps.size() > (1u << 16)) syntaxError("XPath location path is too long");
      if (accept(Tok::Slash)) continue;
      if (accept(Tok::DoubleSlash)) { path.steps.push_back(descendantOrSelfStep()); continue; }
      break;
    }
    uint32_t d = 1;
    for (const Step& s : path.steps)
      for (const ExprPtr& pr : s.predicates) d = std::max(d, pr->depth + 1);
    path.depth = std::max(path.depth, d + 1);
    if (path.depth > kMaxDepth) syntaxError("XPath expression is nested too deeply");
  }

  Step parseStep() {
    Step s;
    if (accept(Tok::Dot)) { s.axis = Axis::Self; s.test.kind = NodeTest::Kind::AnyNode; return s; }
    if (accept(Tok::DotDot)) { s.axis = Axis::Parent; s.test.kind = NodeTest::Kind::AnyNode; return s; }
    if (accept(Tok::At)) s.axis = Axis::Attribute;
    else if (is(Tok::AxisName)) {
      bool found = false;
      for (const AxisInfo& a : kAxes)
        if (cur().text == a.name) { s.axis = a.axis; found = true; break; }
      if (!found) syntaxError("Unknown axis in XPath expression");
      ++p_;
      expect(Tok::DoubleColon);
    }
    parseNodeTest(s.test);
    while (is(Tok::LBracket)) {
      ++p_;
      s.predicates.push_back(parseOr());
      expect(Tok::RBracket);
    }
    return s;
  }

  String resolve(const String& prefix) {
    String ns = resolver_ ? resolver_(prefix) : String();
    if (ns.isNull()) throw Error{Error::Kind::Namespace, String("The prefix '") + prefix + String("' could not be resolved.")};
    return ns;
  }

  void parseNodeTest(NodeTest& nt) {
    if (accept(Tok::Star)) { nt.kind = NodeTest::Kind::AnyName; return; }
    if (is(Tok::NodeType)) {
      const String name = cur().text;
      ++p_;
      expect(Tok::LParen);
      if (name == "node") nt.kind = NodeTest::Kind::AnyNode;
      else if (name == "text") nt.kind = NodeTest::Kind::Text;
      else if (name == "comment") nt.kind = NodeTest::Kind::Comment;
      else {
        nt.kind = NodeTest::Kind::PI;
        if (is(Tok::Literal)) { nt.hasTarget = true; nt.target = cur().text; ++p_; }
      }
      expect(Tok::RParen);
      return;
    }
    if (!is(Tok::Name)) syntaxError("Expected a node test in XPath expression");
    const Token& k = cur();
    if (k.hasPrefix) {
      nt.prefixed = true;
      nt.ns = resolve(k.prefix);
      nt.kind = k.wildcard ? NodeTest::Kind::NamespaceWildcard : NodeTest::Kind::Name;
    } else {
      nt.kind = NodeTest::Kind::Name;
    }
    nt.local = k.text;
    ++p_;
  }

  ExprPtr parseFilter() {
    ExprPtr prim = parsePrimary();
    if (!is(Tok::LBracket)) return prim;
    auto f = make(EK::Filter);
    f->depth = prim->depth + 1;
    f->args.push_back(std::move(prim));
    while (accept(Tok::LBracket)) {
      f->args.push_back(parseOr());
      f->depth = std::max(f->depth, f->args.back()->depth + 1);
      expect(Tok::RBracket);
    }
    return f;
  }

  ExprPtr parsePrimary() {
    switch (cur().type) {
      case Tok::Variable:
        // The DOM evaluator has no variable bindings (XPath 1.0 §3.1: an
        // undefined variable is an error).
        syntaxError("XPath variable references are not supported");
      case Tok::LParen: {
        ++p_;
        ExprPtr e = parseOr();
        expect(Tok::RParen);
        return e;
      }
      case Tok::Literal: {
        auto e = make(EK::Literal);
        e->string = cur().text;
        ++p_;
        return e;
      }
      case Tok::Number: {
        auto e = make(EK::Number);
        e->number = cur().number;
        ++p_;
        return e;
      }
      case Tok::FunctionName: return parseCall();
      default: syntaxError("Unexpected token in XPath expression");
    }
  }

  ExprPtr parseCall() {
    const Token& tk = cur();
    if (tk.hasPrefix) syntaxError("Unknown function in XPath expression");
    const FuncInfo* info = nullptr;
    for (const FuncInfo& f : kFuncs)
      if (tk.text == f.name) { info = &f; break; }
    if (!info) syntaxError("Unknown function in XPath expression");
    ++p_;
    expect(Tok::LParen);
    auto e = make(EK::Call);
    e->func = info->func;
    if (!is(Tok::RParen)) {
      do {
        e->args.push_back(parseOr());
        e->depth = std::max(e->depth, e->args.back()->depth + 1);
      } while (accept(Tok::Comma));
    }
    expect(Tok::RParen);
    int n = static_cast<int>(e->args.size());
    if (n < info->min || (info->max >= 0 && n > info->max)) syntaxError("Wrong number of arguments to XPath function");
    return e;
  }
};

}  // namespace

ExprPtr parse(StringView source, const PrefixResolver& resolver) {
  Lexer lx;
  lx.s = source;
  lx.run();
  Parser p(std::move(lx.out), resolver);
  return p.parseAll();
}

}  // namespace web::dom::xpath
