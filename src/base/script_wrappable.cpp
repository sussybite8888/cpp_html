// ScriptWrappable, JSValueSlot and WrapperRef plumbing (ARCHITECTURE.md
// §6.2-§6.5). Frozen after wave 0; js-runtime-gc installs the ScriptHooks.
#include "base/script_wrappable.h"

#include <cstring>
#include <mutex>
#include <string>
#include <unordered_set>

namespace web {

namespace internal {

const char* wrapperTypeNameFromSignature(const char* prettyFunction) {
  // clang/gcc: "static const char *web::dom::Text::wrapperTypeCppName_()".
  // The qualified class name sits between the return type ("const char *")
  // and the function name; it may itself contain spaces ("(anonymous
  // namespace)::Foo"), so cut after the return type's '*'.
  std::string s(prettyFunction ? prettyFunction : "");
  const std::string marker = "::wrapperTypeCppName_";
  size_t end = s.find(marker);
  if (end == std::string::npos) end = s.size();
  size_t star = s.find('*');
  size_t begin = star == std::string::npos || star > end ? 0 : star + 1;
  while (begin < end && s[begin] == ' ') ++begin;
  std::string name = s.substr(begin, end - begin);
  if (name.rfind("web::", 0) == 0) name.erase(0, 5);
  // Interned for the life of the process (static initialisation may run on
  // any thread that loads the image, so guard the set).
  static std::mutex mutex;
  static auto* names = new std::unordered_set<std::string>();
  std::lock_guard<std::mutex> lock(mutex);
  return names->insert(std::move(name)).first->c_str();
}

}  // namespace internal

namespace {
ScriptHooks& defaultHooks() {
  static ScriptHooks* hooks = new ScriptHooks();
  return *hooks;
}
ScriptHooks* g_hooks = nullptr;
bool g_anyWrappersExist = false;
}  // namespace

void setScriptHooks(ScriptHooks* hooks) { g_hooks = hooks; }
ScriptHooks& scriptHooks() { return g_hooks ? *g_hooks : defaultHooks(); }
bool anyWrappersExist() { return g_anyWrappersExist; }

void notifyWrapperOwnerChanged(ScriptWrappable& subtreeRoot) {
  if (!g_anyWrappersExist || !g_hooks || g_hooks->inGC()) return;
  g_hooks->wrapperOwnerChanged(subtreeRoot);
}

void notifyPendingActivity(ScriptWrappable& object) {
  if (!g_anyWrappersExist || !g_hooks || g_hooks->inGC()) return;
  g_hooks->pendingActivityChanged(object);
}

void ScriptWrappable::setWrapperObject(void* w) {
  wrapper_ = w;
  if (w) g_anyWrappersExist = true;
}

void ScriptHooks::moveSlot(JSValueSlot& to, JSValueSlot& from) {
  std::memcpy(to.valueStorage(), from.valueStorage(), JSValueSlot::kValueSize);
  to.setRuntime(from.runtime());
  std::memset(from.valueStorage(), 0, JSValueSlot::kValueSize);
  from.setRuntime(nullptr);
}

// --- JSValueSlot -----------------------------------------------------------------------

JSValueSlot::JSValueSlot(const JSValueSlot& other) {
  if (!other.isEmpty()) scriptHooks().copySlot(*this, other);
}

JSValueSlot::JSValueSlot(JSValueSlot&& other) noexcept {
  if (!other.isEmpty()) scriptHooks().moveSlot(*this, other);
}

JSValueSlot& JSValueSlot::operator=(const JSValueSlot& other) {
  if (this == &other) return *this;
  clear();
  if (!other.isEmpty()) scriptHooks().copySlot(*this, other);
  return *this;
}

JSValueSlot& JSValueSlot::operator=(JSValueSlot&& other) noexcept {
  if (this == &other) return *this;
  clear();
  if (!other.isEmpty()) scriptHooks().moveSlot(*this, other);
  return *this;
}

JSValueSlot::~JSValueSlot() { clear(); }

void JSValueSlot::clear() {
  if (isEmpty()) return;
  ScriptHooks& hooks = scriptHooks();
  if (!hooks.inGC()) hooks.freeSlot(*this);
  std::memset(storage_, 0, kValueSize);
  runtime_ = nullptr;
}

// --- WrapperRefBase -----------------------------------------------------------------

WrapperRefBase::~WrapperRefBase() = default;

void WrapperRefBase::retarget(ScriptWrappable* target) {
  ScriptHooks& hooks = scriptHooks();
  if (heldWrapper_) {
    if (!hooks.inGC()) hooks.freeWrapperRef(*this);
    heldWrapper_ = nullptr;
    runtime_ = nullptr;
  }
  target_ = target;
  if (target_ && target_->hasWrapper() && !hooks.inGC()) hooks.dupWrapperRef(*this);
}

}  // namespace web
