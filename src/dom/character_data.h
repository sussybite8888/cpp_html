// CharacterData, Text, CDATASection, Comment, ProcessingInstruction (DOM §4.10-§4.14).
#pragma once

#include "dom/node.h"

namespace web::dom {

class CharacterData : public Node {
  DEFINE_WRAPPERTYPEINFO();

 public:
  const String& data() const { return data_; }
  void setData(const String& data);  // DOM "replace data" with offset 0, count length
  unsigned length() const { return static_cast<unsigned>(data_.length()); }
  String substringData(unsigned offset, unsigned count, ExceptionState& es) const;
  void appendData(const String& data);
  void insertData(unsigned offset, const String& data, ExceptionState& es);
  void deleteData(unsigned offset, unsigned count, ExceptionState& es);
  void replaceData(unsigned offset, unsigned count, const String& data, ExceptionState& es);
  // Parser fast path: appends without mutation records.
  void parserAppendData(StringView data);
  String nodeValue() const override { return data_; }
  void setNodeValue(const String& v, ExceptionState&) override { setData(v); }
  String textContent() const override { return data_; }
  void setTextContent(const String& v, ExceptionState&) override { setData(v); }
  // ChildNode mixin helpers: before/after/replaceWith are on Node in dom (see node.cpp).

 protected:
  CharacterData(Document& document, NodeType type, const String& data) : Node(document, type), data_(data) {}
  // DOM "replace data" core; notifies ranges, observers and layout.
  void replaceDataInternal(unsigned offset, unsigned count, const String& data);
  String data_;
};

class Text : public CharacterData {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<Text> create(Document& document, const String& data);
  String nodeName() const override { return "#text"; }
  RefPtr<Text> splitText(unsigned offset, ExceptionState& es);
  String wholeText() const;
  RefPtr<Node> cloneNodeSelf(Document& document) const override;
  // Text nodes whose layout representation is inline text; marker for layout.
  bool containsOnlyWhitespace() const;

 protected:
  Text(Document& document, const String& data, NodeType type = NodeType::Text) : CharacterData(document, type, data) {}
};

class CDATASection final : public Text {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<CDATASection> create(Document& document, const String& data);
  String nodeName() const override { return "#cdata-section"; }
  RefPtr<Node> cloneNodeSelf(Document& document) const override;

 private:
  CDATASection(Document& document, const String& data) : Text(document, data, NodeType::CDATASection) {}
};

class Comment final : public CharacterData {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<Comment> create(Document& document, const String& data);
  String nodeName() const override { return "#comment"; }
  RefPtr<Node> cloneNodeSelf(Document& document) const override;

 private:
  Comment(Document& document, const String& data) : CharacterData(document, NodeType::Comment, data) {}
};

class ProcessingInstruction final : public CharacterData {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<ProcessingInstruction> create(Document& document, const String& target, const String& data);
  const String& target() const { return target_; }
  String nodeName() const override { return target_; }
  RefPtr<Node> cloneNodeSelf(Document& document) const override;

 private:
  ProcessingInstruction(Document& document, const String& target, const String& data)
      : CharacterData(document, NodeType::ProcessingInstruction, data), target_(target) {}
  String target_;
};

}  // namespace web::dom
