// HTML §8.1.5.6.1-§8.1.5.6.3 "parse an import map string": JSON.parse
// semantics (QuickJS's JS_ParseJSON), then "sort and normalize a module
// specifier map", "sort and normalize scopes" and "normalize a module
// integrity map". Invalid entries are dropped (the spec's console warnings are
// not printed); a non-object where an object is required is a TypeError.
#if CPP_HTML_ENABLE_JS

#include <functional>

#include "js/script/script_internal.h"
#include "url/url.h"

namespace web::js {

namespace {

bool isOrderedMap(JSContext* ctx, JSValueConst v) { return JS_IsObject(v) && !JS_IsArray(v); }

// Calls fn(key, value) for every own enumerable string key of `object` in
// property order; false with an exception pending.
bool forEachEntry(JSContext* ctx, JSValueConst object,
                  const std::function<bool(const std::string&, JSValueConst)>& fn) {
  JSPropertyEnum* props = nullptr;
  uint32_t count = 0;
  if (JS_GetOwnPropertyNames(ctx, &props, &count, object, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0) return false;
  bool ok = true;
  for (uint32_t i = 0; i < count && ok; ++i) {
    JSValue key = JS_AtomToValue(ctx, props[i].atom);
    JSValue value = JS_GetProperty(ctx, object, props[i].atom);
    ok = !JS_IsException(value) && fn(toUtf8ForDisplay(ctx, key), value);
    JS_FreeValue(ctx, value);
    JS_FreeValue(ctx, key);
  }
  JS_FreePropertyEnum(ctx, props, count);
  return ok;
}

// "Resolve a URL-like module specifier".
url::URL resolveURLLike(const std::string& s, const url::URL& base) {
  if (s.rfind("/", 0) == 0 || s.rfind("./", 0) == 0 || s.rfind("../", 0) == 0)
    return url::URL::parse(std::string_view(s), &base);
  return url::URL::parse(std::string_view(s));
}

// §8.1.5.6.2 "sort and normalize a module specifier map".
bool normalizeSpecifierMap(JSContext* ctx, JSValueConst map, const url::URL& base,
                           std::vector<ImportMap::Entry>& out) {
  bool ok = forEachEntry(ctx, map, [&](const std::string& key, JSValueConst value) {
    // "Normalize a specifier key": empty keys are dropped; URL-like keys
    // become their serialized URL.
    if (key.empty()) return true;
    url::URL keyURL = resolveURLLike(key, base);
    std::string normalized = keyURL.isValid() ? keyURL.serialize() : key;
    std::string address;  // null unless the value is a usable address
    if (JS_IsString(value)) {
      url::URL addressURL = resolveURLLike(toUtf8ForDisplay(ctx, value), base);
      if (addressURL.isValid()) {
        address = addressURL.serialize();
        if (key.back() == '/' && address.back() != '/') address.clear();  // a prefix key needs a prefix address
      }
    }
    std::erase_if(out, [&](const ImportMap::Entry& e) { return e.specifier == normalized; });
    out.push_back(ImportMap::Entry{normalized, address});
    return true;
  });
  sortImportMapEntries(out);
  return ok;
}

}  // namespace

bool parseImportMapString(JSContext* ctx, const String& input, const url::URL& baseURL, ImportMap& out) {
  std::string text = input.toUtf8();
  JSValue parsed = JS_ParseJSON(ctx, text.c_str(), text.size(), "<importmap>");
  if (JS_IsException(parsed)) return false;
  if (!isOrderedMap(ctx, parsed)) {
    JS_FreeValue(ctx, parsed);
    JS_ThrowTypeError(ctx, "Failed to parse import map: the top-level value needs to be a JSON object.");
    return false;
  }
  bool ok = forEachEntry(ctx, parsed, [&](const std::string& key, JSValueConst value) {
    if (key != "imports" && key != "scopes" && key != "integrity") return true;  // unknown keys: a warning
    if (!isOrderedMap(ctx, value)) {
      JS_ThrowTypeError(ctx, "Failed to parse import map: the value of \"%s\" needs to be a JSON object.", key.c_str());
      return false;
    }
    if (key == "imports") return normalizeSpecifierMap(ctx, value, baseURL, out.imports);
    if (key == "integrity") {
      // §8.1.5.6.3 "normalize a module integrity map".
      return forEachEntry(ctx, value, [&](const std::string& k, JSValueConst v) {
        url::URL resolved = resolveURLLike(k, baseURL);
        if (resolved.isValid() && JS_IsString(v)) {
          std::string u = resolved.serialize();
          std::erase_if(out.integrity, [&](const ImportMap::Entry& e) { return e.specifier == u; });
          out.integrity.push_back(ImportMap::Entry{u, toUtf8ForDisplay(ctx, v)});
        }
        return true;
      });
    }
    // §8.1.5.6.2 "sort and normalize scopes".
    bool scopesOk = forEachEntry(ctx, value, [&](const std::string& prefix, JSValueConst map) {
      if (!isOrderedMap(ctx, map)) {
        JS_ThrowTypeError(ctx, "Failed to parse import map: the value of the scope with prefix \"%s\" needs to be a JSON object.",
                          prefix.c_str());
        return false;
      }
      url::URL prefixURL = url::URL::parse(std::string_view(prefix), &baseURL);
      if (!prefixURL.isValid()) return true;
      std::string normalized = prefixURL.serialize();
      std::erase_if(out.scopes, [&](const ImportMap::Scope& s) { return s.prefix == normalized; });
      ImportMap::Scope scope{normalized, {}};
      if (!normalizeSpecifierMap(ctx, map, baseURL, scope.imports)) return false;
      out.scopes.push_back(std::move(scope));
      return true;
    });
    std::stable_sort(out.scopes.begin(), out.scopes.end(), [](const ImportMap::Scope& a, const ImportMap::Scope& b) {
      return String::fromUtf8(b.prefix) < String::fromUtf8(a.prefix);
    });
    return scopesOk;
  });
  JS_FreeValue(ctx, parsed);
  return ok;
}

}  // namespace web::js

#endif  // CPP_HTML_ENABLE_JS
