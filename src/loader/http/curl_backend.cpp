// Owner: loader-http. libcurl backend; wave-0 stub that fails every http(s) load.
#include "loader/http/curl_backend.h"

namespace web::loader {

void LoaderBackend::loadHttp(Resource& resource) {
  resource.status_ = Resource::Status::Failed;
  resource.error_ = LoadError::NetworkError;
}

}  // namespace web::loader
