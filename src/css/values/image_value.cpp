// <image> value serialization (CSS Images 3 §3-§4, CSSOM §6.7.2), wave-0
// stub owned by css-values: no image is parsed yet, values built in C++
// serialize in their canonical form.
#include "css/values/image_value.h"

#include "css/om/serialize.h"

namespace web::css {

namespace {
void appendValue(const RefPtr<const CSSValue>& v, StringBuilder& b, bool& first) {
  if (!v) return;
  if (!first) b.append(u' ');
  b.append(v->cssText());
  first = false;
}
}  // namespace

String CSSGradientValue::cssText() const {
  StringBuilder b;
  if (data_.legacy != Legacy::None) b.append("-webkit-");
  if (data_.repeating) b.append("repeating-");
  b.append(data_.type == Type::Linear ? "linear-gradient(" : data_.type == Type::Radial ? "radial-gradient(" : "conic-gradient(");
  bool first = true;
  appendValue(data_.angle, b, first);
  if (data_.sideOrCorner) {
    if (!first) b.append(u' ');
    b.append("to ");
    b.append(data_.sideOrCorner->cssText());
    first = false;
  }
  appendValue(data_.shape, b, first);
  appendValue(data_.size, b, first);
  if (data_.positionX) {
    if (!first) b.append(u' ');
    b.append("at ");
    first = true;
    appendValue(data_.positionX, b, first);
    appendValue(data_.positionY, b, first);
    first = false;
  }
  bool needComma = !first;
  for (const GradientStop& s : data_.stops) {
    if (needComma) b.append(", ");
    needComma = true;
    bool f = true;
    appendValue(s.color, b, f);
    appendValue(s.position1, b, f);
    appendValue(s.position2, b, f);
  }
  b.append(u')');
  return b.releaseString();
}

String CSSImageSetValue::cssText() const {
  StringBuilder b;
  b.append(webkit_ ? "-webkit-image-set(" : "image-set(");
  for (size_t i = 0; i < options_.size(); ++i) {
    if (i) b.append(", ");
    if (options_[i].image) b.append(options_[i].image->cssText());
    b.append(u' ');
    b.append(serializeNumber(options_[i].resolutionDppx));
    b.append(u'x');
    if (!options_[i].type.isNull()) {
      b.append(" type(");
      serializeString(options_[i].type.view(), b);
      b.append(u')');
    }
  }
  b.append(u')');
  return b.releaseString();
}

String CSSCrossFadeValue::cssText() const {
  StringBuilder b;
  b.append("cross-fade(");
  for (size_t i = 0; i < inputs_.size(); ++i) {
    if (i) b.append(", ");
    if (inputs_[i].image) b.append(inputs_[i].image->cssText());
    if (inputs_[i].percentage) {
      b.append(u' ');
      b.append(serializeNumber(*inputs_[i].percentage));
      b.append(u'%');
    }
  }
  b.append(u')');
  return b.releaseString();
}

}  // namespace web::css
