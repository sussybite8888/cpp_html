// MediaList (CSSOM §4.2): the scriptable wrapper over the MediaQuerySet of a
// style sheet, an @media rule or an @import rule.
#pragma once

#include <functional>

#include "base/exception_state.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "base/string.h"
#include "css/conditional/media_query.h"

namespace web::css {

class MediaList final : public RefCounted<MediaList>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  // `get` reads the owner's current set, `set` stores a new one (and bumps the owner's version).
  MediaList(std::function<RefPtr<const MediaQuerySet>()> get, std::function<void(RefPtr<const MediaQuerySet>)> set,
            const ScriptWrappable* owner)
      : get_(std::move(get)), set_(std::move(set)), owner_(owner) {}
  String mediaText() const { return get_()->serialize(); }
  void setMediaText(const String&);
  unsigned length() const { return static_cast<unsigned>(get_()->queries().size()); }
  String item(unsigned) const;
  void appendMedium(const String&);
  void deleteMedium(const String&, ExceptionState&);
  const ScriptWrappable* wrapperOwner() const override { return owner_; }
  // The owner was destroyed (the list may outlive it in JS): it now reads as empty and ignores writes.
  void detach();

 private:
  std::function<RefPtr<const MediaQuerySet>()> get_;
  std::function<void(RefPtr<const MediaQuerySet>)> set_;
  const ScriptWrappable* owner_;
};

}  // namespace web::css
