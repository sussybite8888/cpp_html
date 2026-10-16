// Owner: fonts-database. macOS font directory scanning (FontDatabase::ensureScanned/addDirectory/addFile).
// Split out of fonts_stub.cpp by w0-lower-modules (moved verbatim).
#include "base/file.h"
#include "base/string_utils.h"
#include "fonts/font_database.h"

namespace web::fonts {

void FontDatabase::ensureScanned() {
  if (scanned_) return;
  scanned_ = true;
  for (const char* dir : {"/System/Library/Fonts", "/System/Library/Fonts/Supplemental", "/Library/Fonts"}) addDirectory(dir);
  std::string home = homeDirectory();
  if (!home.empty()) addDirectory(home + "/Library/Fonts");
}

void FontDatabase::addDirectory(const std::string& path) {
  for (const std::string& file : listDirectory(path)) {
    std::string ext = pathExtension(file);
    if (ext == "ttf" || ext == "otf" || ext == "ttc" || ext == "dfont") addFile(file);
  }
}

void FontDatabase::addFile(const std::string& path) {
  auto bytes = readFile(path);
  if (!bytes) return;
  auto buffer = SharedBuffer::create(std::move(*bytes));
  int faces = FontData::faceCount(buffer->span());
  for (int i = 0; i < faces; ++i) {
    RefPtr<FontData> data = FontData::loadFromMemory(buffer, i);
    if (!data) continue;  // CFF faces etc. until the fonts-cff package lands
    FaceRecord rec;
    rec.path = path;
    rec.faceIndex = i;
    rec.family = data->styleInfo().family;
    rec.fullName = data->styleInfo().fullName;
    rec.postScriptName = data->styleInfo().postScriptName;
    rec.weight = data->styleInfo().weight ? data->styleInfo().weight : 400;
    rec.width = data->styleInfo().width ? data->styleInfo().width : 5;
    rec.style = data->styleInfo().italic ? FontStyle::Italic : data->styleInfo().oblique ? FontStyle::Oblique : FontStyle::Normal;
    rec.isVariable = data->styleInfo().isVariable;
    rec.isColor = data->styleInfo().isColor;
    if (rec.family.isEmpty()) continue;
    byFamily_.emplace(rec.family.toLowerASCII(), faces_.size());
    faces_.push_back(std::move(rec));
  }
}

}  // namespace web::fonts
