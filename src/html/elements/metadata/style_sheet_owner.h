// The style sheet an element owns (CSSOM §6.2.1 LinkStyle, HTML §4.2.4 link, §4.2.6 style) and the loader the owners
// use for linked sheets and @import rules.
#pragma once

#include <functional>
#include <vector>

#include "base/ref_counted.h"
#include "css/om/css_style_sheet.h"
#include "dom/element.h"
#include "loader/resource_loader.h"

namespace web::html {

// What style's sheet collection reads for a `<link>` or `<style>` element: the sheet (null while loading, after a
// failure, or when the element does not contribute one) and the flags HTML §4.6.7.? "alternate style sheets" needs.
struct SheetOwnerState {
  css::CSSStyleSheet* sheet = nullptr;
  bool alternate = false;         // rel contains alternate (and stylesheet): applies only when selected by its title
  bool enabledViaScript = false;  // "explicitly enabled" flag: script cleared `disabled` on an alternate sheet
};
SheetOwnerState sheetOwnerState(const dom::Element& element);

struct SheetFetchOptions {
  loader::RequestMode mode = loader::RequestMode::NoCors;
  loader::CredentialsMode credentials = loader::CredentialsMode::SameOrigin;
  loader::ReferrerPolicy referrerPolicy = loader::ReferrerPolicy::Default;
  std::string integrity;
  loader::Priority priority = loader::Priority::VeryHigh;
};

// Fetches a document's style sheets: the main resource of a link, then every @import of the resulting sheet, recursively
// (CSS Cascade 5 §2.? "@import": the imported sheet is fetched with the importing sheet's origin-clean flag and cycles
// and runaway nesting are cut). One loader per owner element; cancel() drops everything in flight.
class SheetLoader final : public RefCounted<SheetLoader> {
 public:
  static constexpr int kMaxImportDepth = 16;
  static constexpr int kMaxImports = 128;  // per root sheet: a hostile @import list cannot fan out without bound
  explicit SheetLoader(dom::Document& document);
  ~SheetLoader() override;
  // Fetches `request`; `done` runs once from the loop with the finished or failed resource.
  void fetchMain(loader::ResourceRequest request, std::function<void(loader::Resource&)> done);
  // Loads the pending @imports of `sheet` and of the sheets they bring in; `done` runs once when none is outstanding
  // (immediately when `sheet` has none). `originClean` is the sheet's flag.
  void loadImports(css::CSSStyleSheet& sheet, bool originClean, SheetFetchOptions options, std::function<void()> done);
  void cancel();
  bool active() const { return pending_ > 0; }

 private:
  class Fetch;
  void startImports(css::CSSStyleSheet& sheet, bool originClean, int depth, std::vector<String>& ancestors);
  void finishOne();
  RefPtr<dom::Document> document_;
  std::vector<RefPtr<Fetch>> fetches_;
  SheetFetchOptions options_;
  std::function<void()> importsDone_;
  int pending_ = 0, started_ = 0;
  bool cancelled_ = false;
};

// CSS Syntax 3 §3.2 + HTML: the text of a fetched style sheet, decoded with the response charset, a BOM, @charset and
// the document's encoding as the environment encoding.
String decodeStyleSheetText(const loader::Resource& resource, const dom::Document& document);

}  // namespace web::html
