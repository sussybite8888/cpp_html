// HTML §7.4.1 session history. Owner: browser-navigation.
#include "browser/navigation/session_history.h"

#include <algorithm>

namespace web::browser {

namespace {
// Chrome's NavigationController::kMaxEntryCountForTestingNotSet: history.length never reads above 50, the oldest steps go.
constexpr size_t kMaxSteps = 50;

template <typename Visit>
void forEachList(HistoryList& list, const Visit& visit) {
  visit(list);
  for (const auto& entry : list.entries)
    if (entry->documentState)
      for (const auto& nested : entry->documentState->nestedHistories) forEachList(*nested, visit);
}
}  // namespace

SessionHistoryEntry* HistoryList::entryAtStep(int step) const {
  SessionHistoryEntry* found = nullptr;
  for (const auto& entry : entries)
    if (entry->step <= step && (!found || entry->step >= found->step)) found = entry.get();
  return found;
}

void HistoryList::replaceEntry(const SessionHistoryEntry* old, RefPtr<SessionHistoryEntry> replacement) {
  for (auto& entry : entries) {
    if (entry.get() == old) {
      replacement->step = entry->step;
      entry = std::move(replacement);
      return;
    }
  }
  entries.push_back(std::move(replacement));
}

HistoryList& DocumentState::nestedHistory(const std::string& key) {
  for (const auto& nested : nestedHistories)
    if (nested->key == key) return *nested;
  nestedHistories.push_back(makeRef<HistoryList>());
  nestedHistories.back()->key = key;
  return *nestedHistories.back();
}

SessionHistory::SessionHistory() : root_(makeRef<HistoryList>()) {}

std::vector<int> SessionHistory::usedSteps() const {
  std::vector<int> steps;
  forEachList(*root_, [&](HistoryList& list) {
    for (const auto& entry : list.entries) steps.push_back(entry->step);
  });
  steps.push_back(currentStep_);
  std::sort(steps.begin(), steps.end());
  steps.erase(std::unique(steps.begin(), steps.end()), steps.end());
  return steps;
}

unsigned SessionHistory::length() const { return static_cast<unsigned>(usedSteps().size()); }

unsigned SessionHistory::index() const {
  std::vector<int> steps = usedSteps();
  return static_cast<unsigned>(std::lower_bound(steps.begin(), steps.end(), currentStep_) - steps.begin());
}

std::optional<int> SessionHistory::stepForDelta(int delta) const {
  std::vector<int> steps = usedSteps();
  long long at = std::lower_bound(steps.begin(), steps.end(), currentStep_) - steps.begin();
  long long target = at + delta;
  if (target < 0 || target >= static_cast<long long>(steps.size())) return std::nullopt;
  return steps[static_cast<size_t>(target)];
}

// §7.4.2.3.3 "clear the forward session history".
int SessionHistory::pushStep() {
  forEachList(*root_, [&](HistoryList& list) {
    list.entries.erase(std::remove_if(list.entries.begin(), list.entries.end(), [&](const auto& e) { return e->step > currentStep_; }),
                       list.entries.end());
  });
  return ++currentStep_;
}

// Merges the oldest steps: in each list the newest entry at or below the new floor stays and moves up to it.
void SessionHistory::enforceLimit() {
  std::vector<int> steps = usedSteps();
  if (steps.size() <= kMaxSteps) return;
  int floor = steps[steps.size() - kMaxSteps];
  forEachList(*root_, [&](HistoryList& list) {
    SessionHistoryEntry* keep = list.entryAtStep(floor);
    list.entries.erase(std::remove_if(list.entries.begin(), list.entries.end(),
                                      [&](const auto& e) { return e->step < floor && e.get() != keep; }),
                       list.entries.end());
    if (keep) keep->step = floor;
  });
}

}  // namespace web::browser
