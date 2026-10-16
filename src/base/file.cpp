#include "base/file.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <system_error>

#include "base/string_utils.h"

namespace fs = std::filesystem;

namespace web {

std::optional<Bytes> readFile(const std::string& path) {
  FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return std::nullopt;
  Bytes out;
  uint8_t buf[65536];
  size_t n;
  while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) out.insert(out.end(), buf, buf + n);
  bool ok = !std::ferror(f);
  std::fclose(f);
  if (!ok) return std::nullopt;
  return out;
}

std::optional<std::string> readTextFile(const std::string& path) {
  auto b = readFile(path);
  if (!b) return std::nullopt;
  return std::string(b->begin(), b->end());
}

bool writeFile(const std::string& path, ByteSpan data) {
  FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) return false;
  bool ok = data.empty() || std::fwrite(data.data(), 1, data.size(), f) == data.size();
  ok = std::fclose(f) == 0 && ok;
  return ok;
}

bool writeTextFile(const std::string& path, std::string_view text) { return writeFile(path, asBytes(text)); }

bool fileExists(const std::string& path) {
  std::error_code ec;
  return fs::exists(path, ec);
}

bool isDirectory(const std::string& path) {
  std::error_code ec;
  return fs::is_directory(path, ec);
}

std::vector<std::string> listDirectory(const std::string& path) {
  std::vector<std::string> out;
  std::error_code ec;
  for (const auto& entry : fs::directory_iterator(path, ec)) {
    std::error_code ec2;
    if (entry.is_regular_file(ec2)) out.push_back(entry.path().string());
  }
  std::sort(out.begin(), out.end());
  return out;
}

std::string pathDirectory(std::string_view path) {
  size_t slash = path.rfind('/');
  if (slash == std::string_view::npos) return ".";
  if (slash == 0) return "/";
  return std::string(path.substr(0, slash));
}

std::string pathBasename(std::string_view path) {
  size_t slash = path.rfind('/');
  return std::string(slash == std::string_view::npos ? path : path.substr(slash + 1));
}

std::string pathExtension(std::string_view path) {
  std::string base = pathBasename(path);
  size_t dot = base.rfind('.');
  if (dot == std::string::npos || dot == 0) return "";
  return toASCIILowerString(base.substr(dot + 1));
}

std::string joinPath(std::string_view a, std::string_view b) {
  if (a.empty()) return std::string(b);
  if (!b.empty() && b[0] == '/') return std::string(b);
  std::string out(a);
  if (out.back() != '/') out.push_back('/');
  out.append(b);
  return out;
}

std::string absolutePath(const std::string& path) {
  std::error_code ec;
  fs::path p = fs::absolute(path, ec);
  if (ec) return path;
  return p.lexically_normal().string();
}

std::string currentDirectory() {
  std::error_code ec;
  return fs::current_path(ec).string();
}

std::string homeDirectory() {
  const char* home = std::getenv("HOME");
  return home ? home : "";
}

std::string pathToFileURL(const std::string& absPath) {
  std::string out = "file://";
  for (unsigned char c : absPath) {
    if (isASCIIAlphanumeric(c) || c == '/' || c == '-' || c == '_' || c == '.' || c == '~' || c == '!' || c == '$' ||
        c == '&' || c == '\'' || c == '(' || c == ')' || c == '*' || c == '+' || c == ',' || c == ';' || c == '=' ||
        c == ':' || c == '@') {
      out.push_back(static_cast<char>(c));
    } else {
      out.push_back('%');
      out += toHex(c, 2);
    }
  }
  return out;
}

std::optional<std::string> fileURLToPath(std::string_view url) {
  if (url.substr(0, 5) != "file:") return std::nullopt;
  std::string_view rest = url.substr(5);
  if (rest.substr(0, 2) == "//") {
    rest = rest.substr(2);
    size_t slash = rest.find('/');
    if (slash == std::string_view::npos) return "/";
    std::string_view host = rest.substr(0, slash);
    if (!host.empty() && host != "localhost") return std::nullopt;
    rest = rest.substr(slash);
  }
  size_t cut = rest.find_first_of("?#");
  if (cut != std::string_view::npos) rest = rest.substr(0, cut);
  std::string out;
  for (size_t i = 0; i < rest.size(); ++i) {
    if (rest[i] == '%' && i + 2 < rest.size() && isASCIIHexDigit(static_cast<unsigned char>(rest[i + 1])) &&
        isASCIIHexDigit(static_cast<unsigned char>(rest[i + 2]))) {
      out.push_back(static_cast<char>(hexDigitValue(static_cast<unsigned char>(rest[i + 1])) * 16 +
                                      hexDigitValue(static_cast<unsigned char>(rest[i + 2]))));
      i += 2;
    } else {
      out.push_back(rest[i]);
    }
  }
  return out;
}

}  // namespace web
