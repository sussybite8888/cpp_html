// BarProp (HTML §7.2.4): locationbar, menubar, personalbar, scrollbars, statusbar, toolbar. Chrome headless reports
// every bar as visible. Owner after wave 0: browser-core.
#pragma once

#include "base/ref_counted.h"
#include "base/script_wrappable.h"

namespace web::browser {

class BarProp final : public RefCounted<BarProp>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<BarProp> create() { return makeRef<BarProp>(); }
  bool visible() const { return true; }
};

}  // namespace web::browser
