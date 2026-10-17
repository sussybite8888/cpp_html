// Owner: loader-http. HTTP(S) transport for ResourceFetcher (libcurl on a network thread with our own redirect
// handling, ARCHITECTURE.md §12). local_schemes.cpp dispatches here for every non-local scheme.
//
// Stores: a load reads cookies / HTTP cache / preflight cache / policy from HttpContext::current() (http_loader.h):
// a fetcher that owns per-page stores installs them with `HttpContext::Scope` around the call, otherwise the
// process-wide defaults are used. The fully asynchronous entry point is HttpLoad::start (http_loader.h).
#pragma once

#include "loader/resource_loader.h"

namespace web::loader {

// Friend of Resource: runs the HTTP(S) load for `resource` and leaves it Finished or Failed. It blocks the calling
// thread until the network thread has delivered the whole response (the fetcher already calls it from a posted task).
class LoaderBackend {
 public:
  static void loadHttp(Resource& resource);
};

}  // namespace web::loader
