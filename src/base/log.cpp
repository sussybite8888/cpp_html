#include "base/log.h"

#include <cstdio>
#include <cstdlib>
#include <iostream>

#include "base/assert.h"

namespace web {

namespace {
LogLevel g_threshold = LogLevel::Warning;
const char* levelName(LogLevel level) {
  switch (level) {
    case LogLevel::Debug: return "debug";
    case LogLevel::Info: return "info";
    case LogLevel::Warning: return "warning";
    case LogLevel::Error: return "error";
    case LogLevel::None: return "none";
  }
  return "?";
}
}  // namespace

LogLevel logThreshold() { return g_threshold; }
void setLogThreshold(LogLevel level) { g_threshold = level; }

LogMessage::LogMessage(LogLevel level, const char* file, int line) : level_(level) {
  const char* base = file;
  for (const char* p = file; *p; ++p)
    if (*p == '/') base = p + 1;
  stream_ << "[" << levelName(level) << " " << base << ":" << line << "] ";
}

LogMessage::~LogMessage() {
  stream_ << "\n";
  std::cerr << stream_.str();
  std::cerr.flush();
}

void fatalError(const char* file, int line, const char* message) {
  std::fprintf(stderr, "[fatal %s:%d] %s\n", file, line, message);
  std::fflush(stderr);
  std::abort();
}

}  // namespace web
