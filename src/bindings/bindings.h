// web::bindings: the generated WebIDL bindings plus hand-written custom
// bindings (docs/design/js.md §1, §6; ARCHITECTURE.md §2.2). Only built with
// CPP_HTML_ENABLE_JS; nothing depends on it except executables and JS tests.
#pragma once

namespace web::bindings {

// Installs the generated registry into js, once per process: fills every
// bound class's WrapperTypeKey::info (so js::toJS finds its
// js::WrapperTypeInfo) and makes installAll the js::InterfaceInstaller that
// every new js::Realm runs. Call it before creating the first Realm.
// Idempotent; main thread only.
void initialize();
bool isInitialized();

}  // namespace web::bindings
