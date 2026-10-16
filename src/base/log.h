// Minimal logging. LOG(level) << ... writes a line to stderr when `level` is
// at or above the current threshold (default Warning; html_render -v lowers it
// to Info, -vv to Debug). Streams accept std::string, const char*, numbers,
// and web::String (via base/string.h's operator<<).
#pragma once

#include <sstream>
#include <string>

namespace web {

enum class LogLevel { Debug = 0, Info = 1, Warning = 2, Error = 3, None = 4 };

LogLevel logThreshold();
void setLogThreshold(LogLevel level);

class LogMessage {
 public:
  LogMessage(LogLevel level, const char* file, int line);
  ~LogMessage();
  std::ostream& stream() { return stream_; }
  LogLevel level() const { return level_; }

 private:
  LogLevel level_;
  std::ostringstream stream_;
};

}  // namespace web

#define LOG_IS_ON(level) (::web::LogLevel::level >= ::web::logThreshold())
#define LOG(level) \
  if (LOG_IS_ON(level)) ::web::LogMessage(::web::LogLevel::level, __FILE__, __LINE__).stream()
