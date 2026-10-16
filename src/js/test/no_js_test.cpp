// js_unit (JS off, docs/design/js.md §9): the inert public API links and
// behaves as "scripting disabled".
#if !CPP_HTML_ENABLE_JS

#include "base/event_loop.h"
#include "framework/test.h"
#include "js/promise_bridge.h"
#include "js/runtime.h"
#include "js/script/script_host.h"
#include "js/structured_clone.h"
#include "js/value.h"

using namespace web;
using namespace web::js;

TEST(NoJs, ScriptingDisabled) {
  EventLoop loop;
  Runtime runtime(loop);
  ScriptHostImpl host(&runtime);
  EXPECT_FALSE(host.scriptingEnabled());
  EXPECT_EQ(Runtime::current(), &runtime);
  ScriptValue v = ScriptValue::null();
  EXPECT_TRUE(v.isEmpty());
  EXPECT_TRUE(v.isUndefined());
  runtime.shutdown();
  EXPECT_TRUE(runtime.isShutdown());
  EXPECT_EQ(runtime.liveWrapperCount(), 0u);
}

#endif  // !CPP_HTML_ENABLE_JS
