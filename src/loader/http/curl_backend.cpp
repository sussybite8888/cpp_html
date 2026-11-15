// Owner: loader-http. Synchronous adapter from Resource to HttpLoad.
#include "loader/http/curl_backend.h"

#include <condition_variable>
#include <deque>
#include <mutex>

#include "loader/http/http_loader.h"

#ifdef __EMSCRIPTEN__
#include <emscripten/threading.h>
#endif

namespace web::loader {

void LoaderBackend::loadHttp(Resource& res) {
#ifdef __EMSCRIPTEN__
  // html_web: the socket proxy's replies reach the transfer threads through the browser's main thread, so that thread
  // must never wait for the network. Synchronous http(s) loads (sync XHR, importScripts) fail there.
  if (emscripten_is_main_browser_thread()) {
    res.response_.url = res.request_.url;
    res.status_ = Resource::Status::Failed;
    res.error_ = LoadError::NetworkError;
    return;
  }
#endif
  struct Queue {
    std::mutex mutex;
    std::condition_variable cv;
    std::deque<std::function<void()>> tasks;
  };
  auto queue = std::make_shared<Queue>();
  bool finished = false;
  res.response_.url = res.request_.url;
  const double startTime = res.response_.startTime;  // the fetcher's loop-clock stamp survives (HttpLoad uses the monotonic clock)
  HttpLoadEvents events;
  events.onResponse = [&](const ResourceResponse& r) { res.response_ = r, res.response_.startTime = startTime; };
  events.onData = [&](ByteSpan chunk) { res.buffer_.insert(res.buffer_.end(), chunk.begin(), chunk.end()); };
  events.onFinish = [&](const ResourceResponse& r) {
    res.response_ = r;
    res.response_.startTime = startTime;
    res.status_ = Resource::Status::Finished;
    finished = true;
  };
  events.onFail = [&](LoadError e) {
    res.status_ = Resource::Status::Failed;
    res.error_ = e;
    finished = true;
  };
  auto load = HttpLoad::start(res.request_, HttpContext::current(), [queue](std::function<void()> task) {
    {
      std::lock_guard<std::mutex> lock(queue->mutex);
      queue->tasks.push_back(std::move(task));
    }
    queue->cv.notify_one();
  }, std::move(events));
  while (!finished) {
    std::function<void()> task;
    {
      std::unique_lock<std::mutex> lock(queue->mutex);
      queue->cv.wait(lock, [&] { return !queue->tasks.empty(); });
      task = std::move(queue->tasks.front());
      queue->tasks.pop_front();
    }
    task();
  }
  load->cancel();
}

}  // namespace web::loader
