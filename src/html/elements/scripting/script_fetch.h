// ScriptFetch: one classic script fetch in flight (HTML §8.1.5.2 "fetch a classic script"), the loader client that
// turns the response into the script element's result. Owned by the HTMLScriptElement; removes itself from the
// resource when destroyed.
#pragma once

#include <memory>

#include "base/ref_counted.h"
#include "base/string.h"
#include "loader/resource_loader.h"

namespace web::html {

class HTMLScriptElement;
class ScriptRunner;

class ScriptFetch final : public loader::ResourceClient {
 public:
  ScriptFetch(HTMLScriptElement& element, ScriptRunner& runner, std::shared_ptr<bool> runnerAlive, String fallbackCharset,
              bool corsMode, std::string integrity);
  ~ScriptFetch() override;
  void start(const loader::ResourceRequest& request);

  void loadFinished(loader::Resource& resource) override;
  void loadFailed(loader::Resource& resource, loader::LoadError error) override;

 private:
  void finish(loader::Resource* resource);
  HTMLScriptElement* element_;  // the owner
  ScriptRunner* runner_;        // valid while *runnerAlive_
  std::weak_ptr<bool> runnerAlive_;
  String fallbackCharset_;
  bool cors_;
  std::string integrity_;
  RefPtr<loader::Resource> resource_;
};

}  // namespace web::html
