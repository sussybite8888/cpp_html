// Session history (HTML §7.4.1): the entries of every navigable of one traversable, the document states they share, and the
// traversable's current step. Each navigable has its own list of entries, each entry records the step that created it, and
// "the entry at step N" is the entry with the greatest step not above N (§7.4.1.2). So history is joint across frames, and a
// child frame's list hangs off the document state of its parent's entry ("nested histories"), which is how traversing back to a
// page brings its frames' navigated URLs back.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "base/bytes.h"
#include "base/ref_counted.h"
#include "base/string.h"
#include "gfx/geometry.h"
#include "js/structured_clone.h"
#include "loader/resource_loader.h"
#include "url/url.h"

namespace web::browser {

enum class ScrollRestoration : uint8_t { Auto, Manual };

struct DocumentState;

// HTML §7.4.1.1 session history entry.
struct SessionHistoryEntry final : public RefCounted<SessionHistoryEntry> {
  int step = 0;
  url::URL url;
  RefPtr<DocumentState> documentState;
  RefPtr<js::SerializedScriptValue> classicState;  // null: the state is null
  ScrollRestoration scrollRestoration = ScrollRestoration::Auto;
  std::optional<gfx::Point> scrollPosition;  // what the viewport showed when this entry was left
};

// A navigable's entries in step order: the top-level list, or one nested history.
struct HistoryList final : public RefCounted<HistoryList> {
  std::string key;  // which child frame of the document state this is
  std::vector<RefPtr<SessionHistoryEntry>> entries;
  SessionHistoryEntry* entryAtStep(int step) const;  // §7.4.1.2 "get the target history entry"
  void replaceEntry(const SessionHistoryEntry* old, RefPtr<SessionHistoryEntry> replacement);
};

// HTML §7.4.1.2 document state: what entries for the same document share.
struct DocumentState final : public RefCounted<DocumentState> {
  std::string method = "GET";  // the resource to fetch again on a traversal
  RefPtr<SharedBuffer> body;
  std::string contentType;
  url::URL referrer;
  loader::ReferrerPolicy referrerPolicy{};
  std::string initiatorOrigin;  // about:blank and about:srcdoc inherit it
  bool isSrcdoc = false;
  String srcdoc;
  std::vector<RefPtr<HistoryList>> nestedHistories;
  HistoryList& nestedHistory(const std::string& key);  // created on first use
};

// The traversable's side of §7.4.1: its current step and the steps its entries use.
class SessionHistory {
 public:
  SessionHistory();
  HistoryList& rootList() { return *root_; }
  int currentStep() const { return currentStep_; }
  void setCurrentStep(int step) { currentStep_ = step; }
  unsigned length() const;  // §7.4.1.4 "get the history object length": how many steps are in use
  unsigned index() const;   // the current step's position among them
  std::optional<int> stepForDelta(int delta) const;
  // §7.4.2.3.3 for a push: drops every entry after the current step and returns the new current step.
  int pushStep();
  // A nested history added to a document state keeps the step bound (Chrome's session history limit).
  void enforceLimit();

 private:
  std::vector<int> usedSteps() const;
  RefPtr<HistoryList> root_;
  int currentStep_ = 0;
};

}  // namespace web::browser
