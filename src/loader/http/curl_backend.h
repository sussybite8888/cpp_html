// Owner: loader-http. HTTP(S) transport for ResourceFetcher (libcurl on a network
// thread with our own redirect handling, ARCHITECTURE.md §12). Created by
// w0-lower-modules as the dispatch point called by local_schemes.cpp.
#pragma once

#include "loader/resource_loader.h"

namespace web::loader {

// Friend of Resource: runs the HTTP(S) load for `resource` and leaves it Finished
// or Failed. Wave-0 stub: fails with LoadError::NetworkError.
class LoaderBackend {
 public:
  static void loadHttp(Resource& resource);
};

}  // namespace web::loader
