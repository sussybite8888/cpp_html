// Free functions of the partial interface, the shared mixin fragment and the global mixin claimed by
// manifests/gentest_extra.json (docs/design/js.md section 6: free functions take the object first, or
// dom::ExecutionContext& first for mixins of [Global] interfaces).
#pragma once

#include "test_classes.h"

namespace gentest::extra {

enum class ExtraEnum { One, Two };

String partialAttr(TestThing& thing);
int32_t partialOp(TestThing& thing, int32_t x);
ExtraEnum extraEnum(TestThing& thing, ExtraEnum e);
String sharedB(const TestThing& thing);
int32_t globalMixinOp(web::dom::ExecutionContext& context, int32_t x);
String contextUrl(web::dom::ExecutionContext& context);

}  // namespace gentest::extra
