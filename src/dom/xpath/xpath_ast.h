// Internal XPath 1.0 program representation shared by the parser and the
// evaluator (XPath 1.0 W3C Recommendation, 16 November 1999). Owner: dom-xpath.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "base/string.h"
#include "dom/node.h"

namespace web::dom::xpath {

// Thrown by the parser and evaluator, mapped to an ExceptionState by the API.
struct Error {
  enum class Kind : uint8_t { Syntax, Namespace, Type, Resource, Propagated };
  Kind kind;
  String message;
};

// XPath 1.0 §2.2 axes.
enum class Axis : uint8_t {
  Ancestor, AncestorOrSelf, Attribute, Child, Descendant, DescendantOrSelf, Following,
  FollowingSibling, Namespace, Parent, Preceding, PrecedingSibling, Self,
};

// XPath 1.0 §2.3 node tests.
struct NodeTest {
  enum class Kind : uint8_t { AnyName, NamespaceWildcard, Name, AnyNode, Text, Comment, PI };
  Kind kind = Kind::AnyNode;
  bool prefixed = false;
  String ns;     // resolved namespace URI of the prefix (empty when unprefixed)
  String local;  // local part for Name
  bool hasTarget = false;
  String target;  // processing-instruction('target')
};

struct Expr;
using ExprPtr = std::unique_ptr<Expr>;

struct Step {
  Axis axis = Axis::Child;
  NodeTest test;
  std::vector<ExprPtr> predicates;
};

// XPath 1.0 §4 core function library.
enum class Func : uint8_t {
  Last, Position, Count, Id, LocalName, NamespaceURI, Name, String, Concat, StartsWith, Contains,
  SubstringBefore, SubstringAfter, Substring, StringLength, NormalizeSpace, Translate, Boolean,
  Not, True, False, Lang, Number, Sum, Floor, Ceiling, Round,
};

struct Expr {
  enum class Kind : uint8_t {
    Number, Literal, Or, And, Eq, Ne, Lt, Le, Gt, Ge, Add, Sub, Mul, Div, Mod, Neg, Union, Call, Filter, Path,
  };
  Kind kind = Kind::Number;
  double number = 0;
  String string;
  Func func = Func::True;
  // Operands, call arguments, or for Filter: args[0] is the primary expression
  // and the rest are predicates.
  std::vector<ExprPtr> args;
  // Path: optional starting expression (FilterExpr '/' ...), absolute flag and steps.
  ExprPtr start;
  bool absolute = false;
  std::vector<Step> steps;
  uint32_t depth = 1;
};

// Resolves a namespace prefix; returns a null String when unresolved. May
// throw Error{Propagated} when the resolver callback threw.
using PrefixResolver = std::function<String(const String& prefix)>;

// Compiles `source` (XPath 1.0 §3 grammar, tokens per §3.7). Throws Error.
ExprPtr parse(StringView source, const PrefixResolver& resolver);

// Evaluates a compiled expression with `context` as the context node
// (position 1, size 1). Throws Error.
struct Value {
  enum class Type : uint8_t { NodeSet, Boolean, Number, String };
  Type type = Type::Boolean;
  std::vector<Node*> nodes;  // document order, no duplicates
  bool boolean = false;
  double number = 0;
  web::String string;
};
Value evaluate(const Expr& expr, Node& context);

// Conversions of XPath 1.0 §4.2-§4.3 (boolean(), number(), string()).
bool valueToBoolean(const Value& v);
double valueToNumber(const Value& v);
web::String valueToString(const Value& v);
web::String numberToString(double d);  // XPath 1.0 §4.2 string(number)

}  // namespace web::dom::xpath
