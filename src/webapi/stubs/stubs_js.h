// JS adapters for the native callbacks of the denial stubs (stubs_bindings.cpp). Each holds its function in a
// JSValueSlot (js::CallbackBase), never as a raw JSValue: a queued task may outlive the function's realm, and
// Runtime::shutdown releases slots. Exceptions thrown by the function are reported (HTML §8.1.4.6).
// Owner: webapi-device-stubs.
#pragma once

#if CPP_HTML_ENABLE_JS

#include "js/quickjs_interop.h"
#include "webapi/stubs/stubs.h"

namespace web::webapi {

RefPtr<PositionErrorCallback> makeJSPositionErrorCallback(js::Realm& realm, JSContext* ctx, JSValueConst function);
RefPtr<NotificationPermissionCallback> makeJSNotificationPermissionCallback(js::Realm& realm, JSContext* ctx,
                                                                            JSValueConst function);

}  // namespace web::webapi

#endif  // CPP_HTML_ENABLE_JS
