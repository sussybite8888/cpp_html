// File-system helpers (UTF-8 paths). Thin wrappers around <filesystem> and
// stdio with error reporting by return value.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/bytes.h"

namespace web {

std::optional<Bytes> readFile(const std::string& path);
std::optional<std::string> readTextFile(const std::string& path);
bool writeFile(const std::string& path, ByteSpan data);
bool writeTextFile(const std::string& path, std::string_view text);
bool fileExists(const std::string& path);
bool isDirectory(const std::string& path);
// Lists regular files (not recursive), sorted by name, full paths.
std::vector<std::string> listDirectory(const std::string& path);
std::string pathDirectory(std::string_view path);
std::string pathBasename(std::string_view path);
std::string pathExtension(std::string_view path);  // lowercase, without the dot
std::string joinPath(std::string_view a, std::string_view b);
std::string absolutePath(const std::string& path);
std::string currentDirectory();
std::string homeDirectory();

// file:// URL <-> path (percent-decoding/encoding the path component).
std::string pathToFileURL(const std::string& absolutePath);
std::optional<std::string> fileURLToPath(std::string_view url);

}  // namespace web
