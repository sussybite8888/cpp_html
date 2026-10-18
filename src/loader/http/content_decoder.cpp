#include "loader/http/content_decoder.h"

#include "base/string_utils.h"
#include "codec/brotli.h"
#include "loader/http/http_util.h"
#include "loader/http/stream_inflate.h"

namespace web::loader {

struct ContentDecoder::Stage {
  bool brotli = false;
  StreamInflater inflater;
  explicit Stage(StreamInflater::Format f) : inflater(f) {}
  Bytes pending;  // brotli input
};

ContentDecoder::ContentDecoder(std::string_view header) {
  std::vector<std::string> codings = splitCommaList(header);
  std::vector<std::unique_ptr<Stage>> stages;
  for (auto it = codings.rbegin(); it != codings.rend(); ++it) {  // last coding applied is decoded first
    std::string c = toASCIILowerString(*it);
    if (c == "identity") continue;
    if (stages.size() >= kMaxCodings) { tooMany_ = true; return; }  // Chrome caps stacked codings: decoding error
    if (c != "gzip" && c != "x-gzip" && c != "deflate" && c != "br") return;  // unknown: leave the body alone
    auto st = std::make_unique<Stage>(c == "deflate" ? StreamInflater::Format::Deflate : StreamInflater::Format::Gzip);
    st->brotli = c == "br";
    stages.push_back(std::move(st));
  }
  stages_ = std::move(stages);
}

ContentDecoder::~ContentDecoder() = default;

bool ContentDecoder::run(size_t i, ByteSpan in, Bytes& out, bool last) {
  if (tooMany_) return false;
  if (i == stages_.size()) {
    produced_ += in.size();
    if (produced_ > kMaxDecodedBytes) return false;
    out.insert(out.end(), in.begin(), in.end());
    return true;
  }
  Stage& st = *stages_[i];
  if (st.brotli) {
    if (st.pending.size() + in.size() > kMaxDecodedBytes) return false;
    st.pending.insert(st.pending.end(), in.begin(), in.end());
    if (!last) return true;
    if (st.pending.empty()) return true;
    auto decoded = codec::brotliDecode(st.pending);
    st.pending = Bytes();
    return decoded && run(i + 1, *decoded, out, true);
  }
  Bytes mid;
  if (!in.empty() && !st.inflater.feed(in, mid)) return false;
  return run(i + 1, mid, out, last);
}

bool ContentDecoder::feed(ByteSpan in, Bytes& out) { return run(0, in, out, false); }
bool ContentDecoder::finish(Bytes& out) { return run(0, ByteSpan(), out, true); }

}  // namespace web::loader
