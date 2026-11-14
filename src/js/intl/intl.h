// The en-US ECMA-402 subset (docs/design/js.md §1, ARCHITECTURE.md §19):
// QuickJS-ng has no Intl, so js::Realm installs this one at realm creation.
// Other locales are accepted and behave as en-US (documented deviation).
// Owner: js-intl.
#pragma once

namespace web::js {

class Realm;

// Defines globalThis.Intl (ECMA-402 §8) and replaces the locale-sensitive
// built-ins of ECMA-402 §19 (Number, BigInt, Date, String and Array
// toLocale* methods, String.prototype.localeCompare) in `realm`.
void installIntl(Realm& realm);

}  // namespace web::js
