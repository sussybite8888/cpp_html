// TextMetrics (HTML §4.12.5.1.12). Owner after wave 0: canvas2d (canvas_text computes the values).
#pragma once

#include "base/script_wrappable.h"

namespace web::canvas2d {

struct TextMetricsValues {
  double width = 0;
  double actualBoundingBoxLeft = 0, actualBoundingBoxRight = 0;
  double fontBoundingBoxAscent = 0, fontBoundingBoxDescent = 0;
  double actualBoundingBoxAscent = 0, actualBoundingBoxDescent = 0;
  double emHeightAscent = 0, emHeightDescent = 0;
  double hangingBaseline = 0, alphabeticBaseline = 0, ideographicBaseline = 0;
};

class TextMetrics final : public RefCounted<TextMetrics>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<TextMetrics> create(const TextMetricsValues& values) { return adoptRef(new TextMetrics(values)); }
  double width() const { return v_.width; }
  double actualBoundingBoxLeft() const { return v_.actualBoundingBoxLeft; }
  double actualBoundingBoxRight() const { return v_.actualBoundingBoxRight; }
  double fontBoundingBoxAscent() const { return v_.fontBoundingBoxAscent; }
  double fontBoundingBoxDescent() const { return v_.fontBoundingBoxDescent; }
  double actualBoundingBoxAscent() const { return v_.actualBoundingBoxAscent; }
  double actualBoundingBoxDescent() const { return v_.actualBoundingBoxDescent; }
  double emHeightAscent() const { return v_.emHeightAscent; }
  double emHeightDescent() const { return v_.emHeightDescent; }
  double hangingBaseline() const { return v_.hangingBaseline; }
  double alphabeticBaseline() const { return v_.alphabeticBaseline; }
  double ideographicBaseline() const { return v_.ideographicBaseline; }

 private:
  explicit TextMetrics(const TextMetricsValues& v) : v_(v) {}
  TextMetricsValues v_;
};

}  // namespace web::canvas2d
