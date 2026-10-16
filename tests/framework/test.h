// cpp_html unit-test framework (dependency-free).
//
//   #include "framework/test.h"
//   TEST(StringTest, Substring) {
//     EXPECT_EQ(String("hello").substring(1, 3), String("ell"));
//     ASSERT_TRUE(cond) << "optional message";
//   }
//
// One binary per module (test_<module>) is produced by cpp_html_add_module;
// each binary links tests/framework/test_main.cpp, which supports
//   --list                 print test names (Suite.Name, one per line) and exit 0
//   --filter=<glob>        run matching Suite.Name (supports * and ?)
//   --repeat=N             run N times (flushes out order dependence)
//   --run-skipped          run TEST_SKIP_UNTIL tests instead of skipping them
//   --no-color
// and exits non-zero on any failure. CTest runs every binary.
//
// A test whose fix belongs to a later work package starts with
//   TEST(FontData, LoadsTimesAndMeasures) {
//     TEST_SKIP_UNTIL("fonts-database");
//     ...
//   }
// The runner reports it as SKIP with the owning package, counts it as a pass,
// and prints the list of skipped tests (with owners) at the end. The owner
// deletes the line when the fix lands; `--run-skipped` shows which skips
// already pass. Tests are never deleted to make a build green.
//
// EXPECT_* records a failure and continues; ASSERT_* returns from the test.
// Values are printed with operator<< when available (web::String prints as
// UTF-8), otherwise as "<unprintable>".
#pragma once

#include <cmath>
#include <cstdio>
#include <functional>
#include <ostream>
#include <sstream>
#include <string>
#include <type_traits>
#include <vector>

namespace web::testing {

struct TestCase {
  const char* suite;
  const char* name;
  std::function<void()> body;
  const char* file;
  int line;
};

void registerTest(TestCase test);
void reportFailure(const char* file, int line, const std::string& message, bool fatal);
// Returns true if the current test has recorded a failure.
bool currentTestFailed();
// Marks the current test as skipped until the named work package lands. Returns
// true when the test body must return now (always, unless --run-skipped).
bool skipUntil(const char* ownerPackage, const char* file, int line);
int runAllTests(int argc, char** argv);

// Printing helpers ---------------------------------------------------------
template <typename T, typename = void>
struct Printable : std::false_type {};
template <typename T>
struct Printable<T, std::void_t<decltype(std::declval<std::ostream&>() << std::declval<const T&>())>> : std::true_type {};

template <typename T>
std::string toPrintable(const T& v) {
  if constexpr (std::is_same_v<T, bool>) {
    return v ? "true" : "false";
  } else if constexpr (std::is_same_v<T, std::u16string> || std::is_same_v<T, std::u16string_view>) {
    std::string out;
    for (char16_t c : v) {
      if (c < 0x80)
        out.push_back(static_cast<char>(c));
      else {
        char buf[8];
        std::snprintf(buf, sizeof buf, "\\u%04x", static_cast<unsigned>(c));
        out += buf;
      }
    }
    return "u\"" + out + "\"";
  } else if constexpr (std::is_same_v<T, std::nullptr_t>) {
    return "nullptr";
  } else if constexpr (std::is_pointer_v<T> && !std::is_same_v<std::remove_cv_t<std::remove_pointer_t<T>>, char>) {
    std::ostringstream os;
    os << static_cast<const void*>(v);
    return os.str();
  } else if constexpr (Printable<T>::value) {
    std::ostringstream os;
    os << v;
    return os.str();
  } else {
    return "<unprintable>";
  }
}

class FailureStream {
 public:
  FailureStream(const char* file, int line, std::string message, bool fatal)
      : file_(file), line_(line), message_(std::move(message)), fatal_(fatal) {}
  ~FailureStream() {
    std::string extra = extra_.str();
    reportFailure(file_, line_, extra.empty() ? message_ : message_ + "\n    " + extra, fatal_);
  }
  template <typename T>
  FailureStream& operator<<(const T& v) {
    extra_ << toPrintable(v);
    return *this;
  }

 private:
  const char* file_;
  int line_;
  std::string message_;
  bool fatal_;
  std::ostringstream extra_;
};

struct NullStream {
  template <typename T>
  NullStream& operator<<(const T&) {
    return *this;
  }
};

template <typename A, typename B>
bool nearlyEqualForTest(A a, B b, double eps) {
  return std::fabs(static_cast<double>(a) - static_cast<double>(b)) <= eps;
}

struct BinaryResult {
  bool ok;
  std::string lhs, rhs;  // filled only on failure
};

template <typename A, typename B, typename Op>
BinaryResult binaryResult(const A& a, const B& b, Op op) {
  if (op(a, b)) return {true, {}, {}};
  return {false, toPrintable(a), toPrintable(b)};
}

}  // namespace web::testing

#define WEB_TEST_CONCAT_(a, b) a##b
#define WEB_TEST_CONCAT(a, b) WEB_TEST_CONCAT_(a, b)

#define TEST(Suite, Name)                                                                    \
  static void WEB_TEST_CONCAT(Suite, WEB_TEST_CONCAT(_, Name))();                           \
  namespace {                                                                                \
  struct WEB_TEST_CONCAT(Registrar_, WEB_TEST_CONCAT(Suite, WEB_TEST_CONCAT(_, Name))) {    \
    WEB_TEST_CONCAT(Registrar_, WEB_TEST_CONCAT(Suite, WEB_TEST_CONCAT(_, Name)))() {       \
      ::web::testing::registerTest({#Suite, #Name, WEB_TEST_CONCAT(Suite, WEB_TEST_CONCAT(_, Name)), __FILE__, __LINE__}); \
    }                                                                                        \
  } WEB_TEST_CONCAT(registrar_, WEB_TEST_CONCAT(Suite, WEB_TEST_CONCAT(_, Name)));           \
  }                                                                                          \
  static void WEB_TEST_CONCAT(Suite, WEB_TEST_CONCAT(_, Name))()

#define WEB_TEST_FAIL_(fatal, msg) \
  ::web::testing::FailureStream(__FILE__, __LINE__, (msg), (fatal))

#define WEB_TEST_BINARY_(fatal, a, b, op, opname)                                                               \
  if (auto wt_r_ = ::web::testing::binaryResult((a), (b), [](const auto& x, const auto& y) { return x op y; }); \
      wt_r_.ok)                                                                                                  \
    ::web::testing::NullStream();                                                                                \
  else                                                                                                           \
    WEB_TEST_FAIL_(fatal, std::string("Expected: " #a " " opname " " #b "\n    Actual:   ") + wt_r_.lhs +         \
                              " vs " + wt_r_.rhs)

#define EXPECT_EQ(a, b) WEB_TEST_BINARY_(false, a, b, ==, "==")
#define EXPECT_NE(a, b) WEB_TEST_BINARY_(false, a, b, !=, "!=")
#define EXPECT_LT(a, b) WEB_TEST_BINARY_(false, a, b, <, "<")
#define EXPECT_LE(a, b) WEB_TEST_BINARY_(false, a, b, <=, "<=")
#define EXPECT_GT(a, b) WEB_TEST_BINARY_(false, a, b, >, ">")
#define EXPECT_GE(a, b) WEB_TEST_BINARY_(false, a, b, >=, ">=")
#define ASSERT_EQ(a, b) WEB_TEST_BINARY_(true, a, b, ==, "==")
#define ASSERT_NE(a, b) WEB_TEST_BINARY_(true, a, b, !=, "!=")
#define ASSERT_LT(a, b) WEB_TEST_BINARY_(true, a, b, <, "<")
#define ASSERT_LE(a, b) WEB_TEST_BINARY_(true, a, b, <=, "<=")
#define ASSERT_GT(a, b) WEB_TEST_BINARY_(true, a, b, >, ">")
#define ASSERT_GE(a, b) WEB_TEST_BINARY_(true, a, b, >=, ">=")

#define WEB_TEST_BOOL_(fatal, cond, expected)                                        \
  if (static_cast<bool>(cond) == (expected))                                        \
    ::web::testing::NullStream();                                                   \
  else                                                                              \
    WEB_TEST_FAIL_(fatal, std::string("Expected " #cond " to be ") + ((expected) ? "true" : "false"))

#define EXPECT_TRUE(cond) WEB_TEST_BOOL_(false, cond, true)
#define EXPECT_FALSE(cond) WEB_TEST_BOOL_(false, cond, false)
#define ASSERT_TRUE(cond) WEB_TEST_BOOL_(true, cond, true)
#define ASSERT_FALSE(cond) WEB_TEST_BOOL_(true, cond, false)

#define WEB_TEST_NEAR_(fatal, a, b, eps)                                                                      \
  if (::web::testing::nearlyEqualForTest((a), (b), (eps)))                                                    \
    ::web::testing::NullStream();                                                                             \
  else                                                                                                        \
    WEB_TEST_FAIL_(fatal, std::string("Expected " #a " ~= " #b " within " #eps "\n    Actual:   ") +           \
                              ::web::testing::toPrintable(a) + " vs " + ::web::testing::toPrintable(b))
#define EXPECT_NEAR(a, b, eps) WEB_TEST_NEAR_(false, a, b, eps)
#define ASSERT_NEAR(a, b, eps) WEB_TEST_NEAR_(true, a, b, eps)

// First statement of a test body: `TEST_SKIP_UNTIL("<package id>");`
#define TEST_SKIP_UNTIL(owner)                                      \
  do {                                                              \
    if (::web::testing::skipUntil((owner), __FILE__, __LINE__)) return; \
  } while (0)

#define EXPECT_STREQ(a, b) EXPECT_EQ(std::string(a), std::string(b))
#define ADD_FAILURE() WEB_TEST_FAIL_(false, "Failure")
#define FAIL() WEB_TEST_FAIL_(true, "Failure")
#define SUCCEED() ::web::testing::NullStream()

// ASSERT_* in this framework records a fatal failure; the test body must
// `return` itself after an ASSERT that fails. ASSERT_OR_RETURN does both.
#define ASSERT_OR_RETURN(cond)              \
  do {                                      \
    if (!(cond)) {                          \
      ASSERT_TRUE(cond);                    \
      return;                               \
    }                                       \
  } while (0)
