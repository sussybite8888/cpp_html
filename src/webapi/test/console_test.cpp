// Console Standard: counters, timers, groups and the printer (the namespace functions over JS values are covered by
// tests/bindings/console).
#include <string>
#include <vector>

#include "base/event_loop.h"
#include "dom/document.h"
#include "framework/test.h"
#include "webapi/console/console.h"

using namespace web;
using namespace web::webapi;

namespace {

struct Captured {
  std::vector<ConsoleMessage> messages;
  RefPtr<dom::Document> doc = dom::Document::createHTML(url::URL::parse(std::string_view("https://example.com/")));
  Captured() { Console::setCapture(&messages); Console::setSink([](const ConsoleMessage&) {}); }
  ~Captured() { Console::setCapture(nullptr); Console::setSink(nullptr); }
  std::string line(size_t i) const { return messages.at(i).text.toUtf8(); }
};

}  // namespace

TEST(Console, CountingFollowsTheStandard) {
  Captured c;
  Console& console = Console::of(*c.doc);
  console.count(String());
  console.count(String());
  console.count("a");
  console.countReset("a");
  console.count("a");
  console.countReset("missing");
  ASSERT_EQ(c.messages.size(), 5u);
  EXPECT_EQ(c.line(0), std::string("default: 1"));
  EXPECT_EQ(c.line(1), std::string("default: 2"));
  EXPECT_EQ(c.line(2), std::string("a: 1"));
  EXPECT_EQ(c.line(3), std::string("a: 1"));  // reset to 0, then counted again
  EXPECT_EQ(c.line(4), std::string("Count for 'missing' does not exist"));
  EXPECT_TRUE(c.messages[4].level == ConsoleLevel::Warn);
}

TEST(Console, GroupsIndentEveryLine) {
  Captured c;
  Console& console = Console::of(*c.doc);
  console.group("outer");
  console.print(ConsoleLevel::Log, "one\ntwo");
  console.group(String());
  console.print(ConsoleLevel::Log, "deep");
  console.groupEnd();
  console.groupEnd();
  console.groupEnd();  // extra ends do nothing
  console.print(ConsoleLevel::Log, "flat");
  ASSERT_EQ(c.messages.size(), 4u);
  EXPECT_EQ(c.line(0), std::string("outer"));
  EXPECT_EQ(c.line(1), std::string("  one\n  two"));
  EXPECT_EQ(c.line(2), std::string("    deep"));
  EXPECT_EQ(c.line(3), std::string("flat"));
  EXPECT_EQ(console.groupDepth(), 0u);
}

TEST(Console, TimersUseTheLoopClock) {
  Captured c;
  c.doc->eventLoop().setVirtualTime(true);
  Console& console = Console::of(*c.doc);
  console.time("t");
  console.time("t");  // already exists
  c.doc->eventLoop().advanceVirtualTime(0.25);
  console.timeLog("t", "extra");
  c.doc->eventLoop().advanceVirtualTime(1.5);
  console.timeEnd("t");
  console.timeEnd("t");  // gone
  ASSERT_EQ(c.messages.size(), 4u);
  EXPECT_EQ(c.line(0), std::string("Timer 't' already exists"));
  EXPECT_EQ(c.line(1), std::string("t: 250.00 ms extra"));
  EXPECT_EQ(c.line(2), std::string("t: 1.750 s"));
  EXPECT_EQ(c.line(3), std::string("Timer 't' does not exist"));
}

TEST(Console, AssertionAndLevels) {
  Captured c;
  Console& console = Console::of(*c.doc);
  console.assertion(true, "never");
  console.assertion(false, "boom");
  console.assertion(false, String());
  ASSERT_EQ(c.messages.size(), 2u);
  EXPECT_EQ(c.line(0), std::string("Assertion failed: boom"));
  EXPECT_EQ(c.line(1), std::string("Assertion failed"));
  EXPECT_TRUE(c.messages[0].level == ConsoleLevel::Error);
  EXPECT_EQ(&Console::of(*c.doc), &console);  // one state per document
}
