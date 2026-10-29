#include "base/string_utils.h"
#include "css/parser/tokenizer.h"
#include "dom/document.h"
#include "html/elements/embedded/embedded_support.h"
#include "html/elements/metadata/style_sheet_owner.h"

namespace web::html {

String decodeStyleSheetText(const loader::Resource& resource, const dom::Document& document) {
  std::string environment = document.characterSet().toUtf8();
  return css::decodeStylesheet(resource.dataSpan(), resource.response().charset, environment);
}

// One outstanding fetch. `kind` decides what the result is attached to.
class SheetLoader::Fetch final : public RefCounted<SheetLoader::Fetch>, public loader::ResourceClient {
 public:
  Fetch(SheetLoader& owner, std::function<void(loader::Resource&, bool ok)> done) : owner_(&owner), done_(std::move(done)) {}
  ~Fetch() override {
    if (resource_) resource_->removeClient(this);
  }
  void start(const loader::ResourceRequest& request, loader::ResourceFetcher& fetcher) { resource_ = fetcher.fetch(request, this); }
  void cancel() {
    done_ = nullptr;
    if (resource_) {
      resource_->removeClient(this);
      if (resource_->clientCount() == 0) resource_->cancel();
      resource_ = nullptr;
    }
  }
  void loadFinished(loader::Resource& r) override { finish(r, true); }
  void loadFailed(loader::Resource& r, loader::LoadError) override { finish(r, false); }

 private:
  void finish(loader::Resource& r, bool ok) {
    RefPtr<Fetch> keep(this);
    RefPtr<loader::Resource> hold(&r);
    auto done = std::move(done_);
    done_ = nullptr;
    r.removeClient(this);
    resource_ = nullptr;
    if (done) done(r, ok);
  }
  SheetLoader* owner_;
  std::function<void(loader::Resource&, bool)> done_;
  RefPtr<loader::Resource> resource_;
};

SheetLoader::SheetLoader(dom::Document& document) : document_(&document) {}
SheetLoader::~SheetLoader() { cancel(); }

void SheetLoader::cancel() {
  cancelled_ = true;
  for (auto& f : fetches_) f->cancel();
  fetches_.clear();
  pending_ = 0;
  importsDone_ = nullptr;
}

void SheetLoader::fetchMain(loader::ResourceRequest request, std::function<void(loader::Resource&)> done) {
  cancelled_ = false;
  auto fetch = makeRef<Fetch>(*this, [done = std::move(done)](loader::Resource& r, bool) { done(r); });
  fetches_.push_back(fetch);
  fetch->start(request, document_->fetcher());
}

void SheetLoader::loadImports(css::CSSStyleSheet& sheet, bool originClean, SheetFetchOptions options, std::function<void()> done) {
  cancelled_ = false;
  options_ = std::move(options);
  importsDone_ = std::move(done);
  started_ = 0;
  ++pending_;  // the root pass itself, so `done` cannot fire while imports are still being scheduled
  std::vector<String> ancestors;
  if (!sheet.href().isNull()) ancestors.push_back(sheet.href());
  startImports(sheet, originClean, 0, ancestors);
  finishOne();
}

void SheetLoader::startImports(css::CSSStyleSheet& sheet, bool originClean, int depth, std::vector<String>& ancestors) {
  if (depth >= kMaxImportDepth) return;
  for (css::CSSImportRule* rule : sheet.pendingImports()) {
    if (cancelled_ || started_ >= kMaxImports) return;
    // The import's URL is resolved against the importing sheet's base URL (CSS Cascade 5 §2.? @import).
    url::URL url = url::URL::parse(rule->href().stripWhitespace().view(), sheet.baseURL().isValid() ? &sheet.baseURL() : nullptr);
    if (!url.isValid()) continue;
    String href = url.toString();
    bool cycle = false;
    for (const String& a : ancestors) cycle |= (a == href);
    if (cycle) continue;
    ++started_;
    ++pending_;
    loader::ResourceRequest request;
    request.url = url;
    request.type = loader::ResourceType::Stylesheet;
    request.mode = options_.mode;
    request.credentials = options_.credentials;
    request.referrerPolicy = options_.referrerPolicy;
    request.referrer = sheet.baseURL().isValid() ? sheet.baseURL() : document_->url();
    request.origin = document_->origin();
    request.priority = options_.priority;
    RefPtr<css::CSSImportRule> ruleRef(rule);
    RefPtr<css::CSSStyleSheet> parent(&sheet);
    std::vector<String> chain = ancestors;
    auto fetch = makeRef<Fetch>(*this, [this, ruleRef, parent, url, originClean, depth, chain](loader::Resource& r, bool ok) mutable {
      if (cancelled_) return;
      if (ok) {
        bool clean = originClean && ((document_->origin() != "null" && r.response().url.origin() == document_->origin()) || r.response().corsAllowed);
        RefPtr<css::CSSStyleSheet> imported =
            css::CSSStyleSheet::createImported(*ruleRef, r.response().url.isValid() ? r.response().url : url, decodeStyleSheetText(r, *document_), clean);
        ruleRef->setStyleSheet(imported);
        chain.push_back(imported->href());
        startImports(*imported, clean, depth + 1, chain);
      }
      finishOne();
    });
    fetches_.push_back(fetch);
    fetch->start(request, document_->fetcher());
  }
}

void SheetLoader::finishOne() {
  if (cancelled_ || --pending_ > 0) return;
  fetches_.clear();
  auto done = std::move(importsDone_);
  importsDone_ = nullptr;
  if (done) done();
}

}  // namespace web::html
