// XMLSerializer (DOM Parsing and Serialization §2). Owner: html-serializer
// (manifest src/html/manifests/markup.json). The algorithm itself is
// html::serializeXML (html/serializer.h).
#pragma once

#include "base/exception_state.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "base/string.h"

namespace web::dom {
class ExecutionContext;
class Node;
}  // namespace web::dom

namespace web::html {

class XMLSerializer final : public RefCounted<XMLSerializer>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<XMLSerializer> create(dom::ExecutionContext& context, ExceptionState& es);
  // serializeToString(root): the XML serialization of root with the require well-formed flag unset.
  String serializeToString(dom::Node& root, ExceptionState& es);

 private:
  XMLSerializer() = default;
};

}  // namespace web::html
