// BarProp (HTML §7.2.4.1): locationbar, menubar, personalbar, scrollbars, statusbar, toolbar. Chrome headless reports
// every bar as visible (tests/probes/browser-core/window_values.chrome.json). External (HTML §16.1.2 obsolete
// features): the two no-op search provider methods behind window.external. Owner after wave 0: browser-core.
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

class External final : public RefCounted<External>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<External> create() { return makeRef<External>(); }
  void AddSearchProvider() {}
  void IsSearchProviderInstalled() {}
};

}  // namespace web::browser
