// Owner: fonts-database. macOS font discovery: directory scan, FaceRecord construction and the AppKit member table
// (ARCHITECTURE.md section 11 "Font discovery").
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <functional>
#include <unordered_map>

#include "base/file.h"
#include "base/string_utils.h"
#include "fonts/font_database.h"
#include "fonts/mac/mac_font_data.h"
#include "fonts/mac/sfnt_scan.h"
#include "unicode/normalize.h"
#include "unicode/properties.h"

namespace web::fonts {

namespace {

// A read-only view of a font file: mmap when possible (discovery touches a few KB of each file), else a heap copy.
class MappedFile {
 public:
  explicit MappedFile(const std::string& path) {
    int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) return;
    struct stat st;
    if (::fstat(fd, &st) == 0 && st.st_size > 0 && S_ISREG(st.st_mode)) {
      void* p = ::mmap(nullptr, static_cast<size_t>(st.st_size), PROT_READ, MAP_PRIVATE, fd, 0);
      if (p != MAP_FAILED) {
        data_ = static_cast<const uint8_t*>(p);
        size_ = static_cast<size_t>(st.st_size);
        mapped_ = true;
      }
    }
    ::close(fd);
    if (!mapped_) {
      if (auto bytes = readFile(path)) {
        heap_ = std::move(*bytes);
        data_ = heap_.data();
        size_ = heap_.size();
      }
    }
  }
  ~MappedFile() {
    if (mapped_) ::munmap(const_cast<uint8_t*>(data_), size_);
  }
  MappedFile(const MappedFile&) = delete;
  MappedFile& operator=(const MappedFile&) = delete;
  ByteSpan span() const { return ByteSpan(data_, size_); }

 private:
  const uint8_t* data_ = nullptr;
  size_t size_ = 0;
  bool mapped_ = false;
  Bytes heap_;
};

// The entry to use as "the" English name: Windows en-US, any Windows English, Mac Roman English, Unicode platform,
// otherwise the first record.
String primaryName(const std::vector<mac::NameEntry>& entries) {
  const mac::NameEntry* best = nullptr;
  int bestRank = -1;
  for (const mac::NameEntry& e : entries) {
    int rank = 0;
    if (e.platform == 3 && e.language == 0x409) rank = 5;
    else if (e.platform == 3 && (e.language & 0xFF) == 0x09) rank = 4;
    else if (e.platform == 1 && e.language == 0) rank = 3;
    else if (e.platform == 0) rank = 2;
    else if (e.platform == 3) rank = 1;
    if (rank > bestRank) {
      bestRank = rank;
      best = &e;
    }
  }
  return best ? best->text : String();
}

const mac::NameEntry* findNameById(const mac::ScannedFace& f, uint16_t id) {
  const mac::NameEntry* best = nullptr;
  int bestRank = -1;
  for (const auto& [nid, e] : f.idNames) {
    if (nid != id) continue;
    int rank = (e.platform == 3 && e.language == 0x409) ? 3 : (e.platform == 1 ? 2 : 1);
    if (rank > bestRank) {
      bestRank = rank;
      best = &e;
    }
  }
  return best;
}

std::string lowerAscii(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

// NSFontManager weight for a face that AppKit's table does not list (third-party fonts): the style name wins
// (CoreText derives the weight trait from the style as much as from OS/2: BanglaMN-Bold has usWeightClass 400),
// then usWeightClass on the same 100..900 -> 2,3,4,5,6,8,9,10,12 scale Blink uses for CSS weights.
int deriveAppKitWeight(const std::string& styleLower, int weightClass) {
  struct Keyword {
    const char* word;
    int weight;
  };
  static const Keyword kWords[] = {{"ultralight", 2}, {"extralight", 2}, {"ultra light", 2}, {"extra light", 2}, {"hairline", 2},
                                   {"thin", 3},       {"light", 3},      {"semibold", 8},     {"demibold", 8},     {"semi bold", 8},
                                   {"demi bold", 8},  {"demi", 8},       {"extrabold", 10},   {"extra bold", 10},  {"ultrabold", 11},
                                   {"ultra bold", 11}, {"heavy", 10},    {"black", 11},       {"bold", 9},         {"medium", 6},
                                   {"regular", 5},    {"normal", 5},     {"book", 5},         {"roman", 5}};
  for (const Keyword& k : kWords)
    if (styleLower.find(k.word) != std::string::npos) return k.weight;
  static const int kScale[9] = {2, 3, 4, 5, 6, 8, 9, 10, 12};
  if (weightClass <= 0) return 5;
  if (weightClass < 10) weightClass *= 100;
  int idx = std::clamp((weightClass + 50) / 100 - 1, 0, 8);
  return kScale[idx];
}

// All AppKit members of one NSFontManager family, in table order.
struct AppKitMember {
  String family;
  int weight;
  unsigned traits;
  uint32_t order;
};

const std::unordered_map<std::string, AppKitMember>& appKitTable() {
  static const std::unordered_map<std::string, AppKitMember>* table = [] {
    auto* t = new std::unordered_map<std::string, AppKitMember>();
    std::string_view data(mac::kAppKitMembersTsv);
    uint32_t order = 0;
    size_t pos = 0;
    while (pos < data.size()) {
      size_t eol = data.find('\n', pos);
      if (eol == std::string_view::npos) eol = data.size();
      std::string_view line = data.substr(pos, eol - pos);
      pos = eol + 1;
      std::string_view cols[5];
      size_t n = 0, start = 0;
      for (size_t i = 0; i <= line.size() && n < 5; ++i) {
        if (i == line.size() || line[i] == '\t') {
          cols[n++] = line.substr(start, i - start);
          start = i + 1;
        }
      }
      if (n < 5) continue;
      AppKitMember m;
      m.family = String::fromUtf8(cols[0]);
      m.weight = std::atoi(std::string(cols[3]).c_str());
      m.traits = static_cast<unsigned>(std::strtoul(std::string(cols[4]).c_str(), nullptr, 10));
      m.order = order++;
      t->emplace(std::string(cols[1]), std::move(m));
    }
    return t;
  }();
  return *table;
}

}  // namespace

// Memory maps of the files recent coverage queries touched (a handful at a time; the OS pages them in on demand).
struct FontDatabase::MappedFiles {
  std::vector<std::pair<std::string, std::shared_ptr<MappedFile>>> recent;
  std::shared_ptr<MappedFile> get(const std::string& path) {
    for (size_t i = 0; i < recent.size(); ++i)
      if (recent[i].first == path) {
        std::rotate(recent.begin(), recent.begin() + static_cast<long>(i), recent.begin() + static_cast<long>(i) + 1);
        return recent.front().second;
      }
    recent.insert(recent.begin(), {path, std::make_shared<MappedFile>(path)});
    if (recent.size() > 6) recent.pop_back();
    return recent.front().second;
  }
};

bool FontDatabase::covers(const FaceRecord& rec, uint32_t cp) const {
  if (!mayCover(rec, cp)) return false;
  if (rec.cmaps[0].format == 0 && rec.cmaps[1].format == 0 && rec.cmaps[2].format == 0) return true;  // no readable cmap: trust the summary
  auto& self = const_cast<FontDatabase&>(*this);
  if (!self.maps_) self.maps_ = std::make_shared<MappedFiles>();
  std::shared_ptr<MappedFile> file = self.maps_->get(rec.path);
  for (const FaceRecord::CmapSlot& slot : rec.cmaps) {
    if (slot.format == 0) continue;
    mac::CmapRef ref;
    ref.offset = slot.offset;
    ref.format = slot.format;
    ref.kind = static_cast<mac::CmapRef::Kind>(slot.kind);
    if (mac::cmapLookup(file->span(), ref, cp) != 0) return true;
  }
  return false;
}

String FontDatabase::foldName(const String& name) {
  bool ascii = true;
  for (char16_t c : name.view())
    if (c >= 0x80) {
      ascii = false;
      break;
    }
  if (ascii) return name.toLowerASCII();
  String nfc = unicode::normalize(name, unicode::NormalizationForm::NFC);
  std::u16string out;
  StringView v = nfc.view();
  for (size_t i = 0; i < v.size();) {
    CodePoint cp = decodeUtf16(v, i);
    appendUtf16(out, unicode::caseFold(cp));
  }
  return String(StringView(out));
}

void FontDatabase::ensureScanned() {
  if (scanned_) {
    if (dirty_) finishScan();
    return;
  }
  scanned_ = true;
  auto start = std::chrono::steady_clock::now();
  // Chrome's macOS font set: the system directories plus FontServices' reserved container, which holds PingFang
  // (CoreText lists it as family "PingFang SC"/"TC"/"HK"/"MO" though the file is in a private framework).
  for (const char* dir : {"/System/Library/Fonts", "/System/Library/Fonts/Supplemental", "/Library/Fonts",
                          "/System/Library/PrivateFrameworks/FontServices.framework/Resources/Reserved"})
    addDirectoryImpl(dir);
  std::string home = homeDirectory();
  if (!home.empty()) addDirectoryImpl(home + "/Library/Fonts");
#ifdef __EMSCRIPTEN__
  // html_web: the font files preloaded into the virtual file system keep their macOS paths (scanned above); a directory
  // given with CPP_HTML_WEB_FONTS_DIR is preloaded under /fonts.
  addDirectoryImpl("/fonts");
#endif
  finishScan();
  scanMs_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

void FontDatabase::addDirectory(const std::string& path) {
  scanned_ = true;  // an explicit set replaces the system scan
  addDirectoryImpl(path);
}

void FontDatabase::addFile(const std::string& path) {
  scanned_ = true;
  addFileImpl(path);
}

void FontDatabase::addDirectoryImpl(const std::string& path) {
  for (const std::string& file : listDirectory(path)) {
    std::string ext = pathExtension(file);
    if (ext == "ttf" || ext == "otf" || ext == "ttc" || ext == "otc") addFileImpl(file);
  }
}

void FontDatabase::addFileImpl(const std::string& path) {
  MappedFile file(path);
  ByteSpan bytes = file.span();
  int faces = mac::faceCount(bytes);
  for (int i = 0; i < faces; ++i) {
    mac::ScannedFace sf;
    if (!mac::scanFace(bytes, i, &sf) || (!sf.hasOutlines && !sf.hasHvgl)) continue;
    FaceRecord base;
    base.path = path;
    base.faceIndex = i;
    String typographic = primaryName(sf.typographicFamily);
    String legacy = primaryName(sf.family);
    base.family = unicode::normalize(typographic.isEmpty() ? legacy : typographic, unicode::NormalizationForm::NFC);
    if (base.family.isEmpty()) continue;
    if (!typographic.isEmpty() && foldName(legacy) != foldName(typographic)) base.legacyFamily = legacy;
    String typoSub = primaryName(sf.typographicSubfamily);
    base.subfamily = typoSub.isEmpty() ? primaryName(sf.subfamily) : typoSub;
    base.fullName = primaryName(sf.fullName);
    base.postScriptName = primaryName(sf.postScriptName);
    if (base.postScriptName.isEmpty()) base.postScriptName = base.fullName.isEmpty() ? base.family : base.fullName;
    int wc = sf.weightClass;
    if (wc > 0 && wc < 10) wc *= 100;
    base.weight = wc > 0 ? std::clamp(wc, 1, 1000) : ((sf.macStyle & 1) ? 700 : 400);
    base.width = sf.widthClass >= 1 && sf.widthClass <= 9 ? sf.widthClass : 5;
    bool italicBit = sf.hasOs2 ? (sf.fsSelection & 1) != 0 : (sf.macStyle & 2) != 0;
    bool obliqueBit = (sf.fsSelection & 0x200) != 0 || std::fabs(sf.italicAngle) > 0.01f;
    base.style = italicBit ? FontStyle::Italic : obliqueBit ? FontStyle::Oblique : FontStyle::Normal;
    base.italicAngle = sf.italicAngle;
    base.familyClass = sf.familyClass;
    // IBM font classes 1-5 and 7 are serif styles; panose serif styles 2-10 are cove/square/thin/oval/... serifs.
    base.isSerif = (sf.familyClass >= 1 && sf.familyClass <= 5) || sf.familyClass == 7 ||
                   (sf.panoseFamilyType == 2 && sf.panoseSerifStyle >= 2 && sf.panoseSerifStyle <= 10);
    {
      // Apple's own serif families carry no classification at all.
      static const char* const kSerifFamilies[] = {"Times", "Palatino", "Hoefler Text", "Charter", "New York", "Baskerville", "Big Caslon", "Bodoni 72",
                                                   "Cochin", "Didot", "Georgia", "Songti SC", "Songti TC", "STSong", "Hiragino Mincho ProN", "AppleMyungjo",
                                                   "STIX Two Text", "STIX Two Math", "PT Serif"};
      std::string fam = base.family.toUtf8();
      for (const char* k : kSerifFamilies)
        if (fam == k) base.isSerif = true;
    }
    base.isFixedPitch = sf.isFixedPitch || (sf.panoseFamilyType == 2 && sf.panoseProportion == 9);  // post flag or panose "monospaced"
    {
      // Fonts without OS/2 or a post flag (Apple's Courier) are monospaced by name.
      std::string fam = lowerAscii(base.family.toUtf8());
      if (fam.find("mono") != std::string::npos || fam.rfind("courier", 0) == 0 || fam == "menlo" || fam == "monaco") base.isFixedPitch = true;
    }
    base.isColor = sf.hasColorTables;
    base.renderable = sf.hasOutlines;
    base.isVariable = sf.hasFvar;
    base.coverageBlocks = sf.coverage;
    for (int k = 0; k < 3; ++k) base.cmaps[k] = {sf.cmaps[k].offset, sf.cmaps[k].format, static_cast<uint8_t>(sf.cmaps[k].kind)};
    base.isHidden = base.family.view()[0] == u'.' || base.postScriptName.view()[0] == u'.';
    for (const mac::ScannedAxis& ax : sf.axes) {
      const mac::NameEntry* nm = findNameById(sf, ax.nameId);
      base.axes.push_back(VariationAxis{ax.tag, ax.minValue, ax.defaultValue, ax.maxValue, nm ? nm->text : String()});
    }
    // Names a CSS family can match: the typographic family (ID 16) and the legacy family (ID 1, e.g. "Avenir Next
    // Medium" or "Hiragino Sans W3") in every language the file carries; not the full name ("Avenir Next Medium Italic",
    // "Helvetica Neue Light" do not match in Chrome, measured by match-names.ref.json).
    auto addNames = [&](const std::vector<mac::NameEntry>& entries) {
      for (const mac::NameEntry& e : entries) {
        String key = foldName(e.text);
        if (std::find(base.familyNames.begin(), base.familyNames.end(), key) == base.familyNames.end()) base.familyNames.push_back(key);
      }
    };
    addNames(sf.typographicFamily);
    addNames(sf.family);

    auto styleLower = [&](const FaceRecord& r) {
      std::string s = lowerAscii(r.subfamily.toUtf8());
      std::string ps = lowerAscii(r.postScriptName.toUtf8());
      size_t dash = ps.find('-');
      if (dash != std::string::npos) s += " " + ps.substr(dash + 1);
      return s;
    };
    base.appKitFamily = base.family;
    base.appKitWeight = deriveAppKitWeight(styleLower(base), sf.weightClass);
    addFace(FaceRecord(base));

    // fvar named instances become faces of their own (NSFontManager lists them as family members; system-ui picks
    // SFNS instances by weight). Files with hundreds of instances (SFNS has width/grade variants) contribute only
    // the instances whose non-weight axes sit at their defaults.
    if (!sf.hasFvar || sf.instances.empty()) continue;
    bool many = sf.instances.size() > 64;
    for (const mac::ScannedInstance& inst : sf.instances) {
      FaceRecord rec = base;
      rec.isNamedInstance = true;
      bool defaultsOnly = true;
      for (size_t k = 0; k < sf.axes.size() && k < inst.coordinates.size(); ++k) {
        rec.instanceCoordinates.emplace_back(sf.axes[k].tag, inst.coordinates[k]);
        if (sf.axes[k].tag != makeTag('w', 'g', 'h', 't') && sf.axes[k].tag != makeTag('i', 't', 'a', 'l') && sf.axes[k].tag != makeTag('s', 'l', 'n', 't') &&
            std::fabs(inst.coordinates[k] - sf.axes[k].defaultValue) > 1e-3f)
          defaultsOnly = false;
      }
      if (many && !defaultsOnly) continue;
      const mac::NameEntry* sub = findNameById(sf, inst.subfamilyNameId);
      if (!sub) {
        // Standard subfamily names live below 256.
        for (const auto& e : sf.subfamily)
          if (e.platform == 3) sub = &e;
      }
      String subName = sub ? sub->text : String("Regular");
      rec.subfamily = subName;
      bool namedPs = false;
      if (inst.postScriptNameId != 0xFFFF && inst.postScriptNameId != 0) {
        if (const mac::NameEntry* ps = findNameById(sf, inst.postScriptNameId)) {
          rec.postScriptName = ps->text;
          namedPs = true;
        }
      }
      if (!namedPs) {
        std::string derived = base.postScriptName.toUtf8() + "_" + subName.toUtf8();
        for (char& c : derived)
          if (c == ' ') c = '-';
        rec.postScriptName = String::fromUtf8(derived);
      }
      rec.fullName = String::fromUtf8(base.family.toUtf8() + " " + subName.toUtf8());
      for (auto& [tag, value] : rec.instanceCoordinates) {
        if (tag == makeTag('w', 'g', 'h', 't')) {
          for (const VariationAxis& ax : base.axes)
            if (ax.tag == tag && ax.maxValue >= 100) rec.weight = std::clamp(static_cast<int>(std::lround(value)), 1, 1000);
        } else if (tag == makeTag('i', 't', 'a', 'l') && value >= 0.5f) {
          rec.style = FontStyle::Italic;
        } else if (tag == makeTag('s', 'l', 'n', 't') && value < -0.5f) {
          rec.style = FontStyle::Oblique;
        }
      }
      rec.appKitWeight = deriveAppKitWeight(lowerAscii(subName.toUtf8()), rec.weight);
      addFace(std::move(rec));
    }
  }
}

void FontDatabase::addFace(FaceRecord&& rec) {
  // A named instance equal to the default face (same PostScript name) is not a second face.
  for (size_t i = faces_.size(); i-- > 0 && i + 8 > faces_.size();)
    if (faces_[i].path == rec.path && faces_[i].faceIndex == rec.faceIndex && faces_[i].postScriptName == rec.postScriptName) {
      if (rec.isNamedInstance && !faces_[i].isNamedInstance) {
        faces_[i].isNamedInstance = true;  // keep the default face's data, remember its coordinates
        faces_[i].instanceCoordinates = rec.instanceCoordinates;
      }
      return;
    }
  rec.id = std::hash<std::string>()(rec.path + "#" + std::to_string(rec.faceIndex) + "#" + rec.postScriptName.toUtf8());
  faces_.push_back(std::move(rec));
  dirty_ = true;
}

void FontDatabase::finishScan() {
  dirty_ = false;
  fallbackCache_.clear();
  byFamily_.clear();
  byPostScript_.clear();
  byFullName_.clear();
  const auto& table = appKitTable();
  uint32_t nextOrder = static_cast<uint32_t>(table.size());
  for (size_t i = 0; i < faces_.size(); ++i) {
    FaceRecord& rec = faces_[i];
    auto it = table.find(rec.postScriptName.toUtf8());
    if (it != table.end()) {
      rec.inAppKitTable = true;
      rec.appKitFamily = it->second.family;
      rec.appKitWeight = it->second.weight;
      rec.appKitTraits = it->second.traits;
      rec.order = it->second.order;
    } else {
      // Third-party font (or a system font AppKit does not list): derive the AppKit view from the font tables.
      unsigned traits = 0;
      if (rec.style != FontStyle::Normal) traits |= 1;
      if (rec.appKitWeight >= 8) traits |= 2;
      if (rec.width <= 4) traits |= 0x40;
      else if (rec.width >= 6) traits |= 0x20;
      if (rec.isFixedPitch) traits |= 0x400;
      rec.appKitTraits = traits;
      rec.order = nextOrder++;
    }
    String famKey = foldName(rec.appKitFamily);
    if (std::find(rec.familyNames.begin(), rec.familyNames.end(), famKey) == rec.familyNames.end()) rec.familyNames.push_back(famKey);
    if (!rec.isHidden) {
      for (const String& key : rec.familyNames) byFamily_.emplace(key, i);
      byPostScript_.emplace(foldName(rec.postScriptName), i);
    } else {
      byPostScript_.emplace(foldName(rec.postScriptName), i);  // system-ui / fallback data resolve hidden faces by name
    }
    if (!rec.fullName.isEmpty()) byFullName_.emplace(foldName(rec.fullName), i);
  }
}

}  // namespace web::fonts
