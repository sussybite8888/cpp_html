// Owner: fonts-outlines. CFF 1.0 parsing and the Type 2 charstring interpreter (see cff.h).
#include "fonts/opentype/cff.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>

namespace web::fonts::opentype {

// --- INDEX / DICT / FDSelect -----------------------------------------------------------------------

bool CffIndex::parse(ByteSpan table, size_t at, bool cff2, CffIndex& out) {
  ByteReader r(table);
  out = CffIndex();
  out.table = table;
  size_t header = cff2 ? 4 : 2;
  if (at > table.size() || table.size() - at < header) return false;
  out.count = cff2 ? r.u32beAt(at) : r.u16beAt(at);
  if (out.count == 0) {
    out.endAt = at + header;
    return true;
  }
  if (table.size() - at < header + 1) return false;
  out.offSize = r.u8At(at + header);
  if (out.offSize < 1 || out.offSize > 4) return false;
  out.offsetsAt = at + header + 1;
  size_t offsetsBytes = (static_cast<size_t>(out.count) + 1) * out.offSize;
  if (offsetsBytes > table.size() - out.offsetsAt) return false;
  out.dataBase = out.offsetsAt + offsetsBytes - 1;
  uint32_t last = 0;
  for (uint8_t i = 0; i < out.offSize; ++i) last = (last << 8) | r.u8At(out.offsetsAt + static_cast<size_t>(out.count) * out.offSize + i);
  if (last == 0 || last > table.size() - out.dataBase) return false;
  out.endAt = out.dataBase + last;
  return true;
}

ByteSpan CffIndex::item(uint32_t i) const {
  if (i >= count) return {};
  ByteReader r(table);
  auto off = [&](uint32_t k) {
    uint32_t v = 0;
    for (uint8_t j = 0; j < offSize; ++j) v = (v << 8) | r.u8At(offsetsAt + static_cast<size_t>(k) * offSize + j);
    return v;
  };
  uint32_t a = off(i), b = off(i + 1);
  if (a == 0 || b < a || dataBase + b > table.size()) return {};
  return table.subspan(dataBase + a, b - a);
}

bool parseDict(ByteSpan dict, std::vector<DictEntry>& out) {
  // #5176 §4 "DICT Data": operands (integers 28/29/32..254, reals 30) then an operator (0..21, 12 escapes).
  ByteReader r(dict);
  std::vector<double> operands;
  while (!r.atEnd()) {
    uint8_t b0 = r.u8();
    if (b0 <= 27) {
      DictEntry e;
      e.op = b0;
      if (b0 == 12) e.op = 0x0C00 | r.u8();
      e.operands = std::move(operands);
      operands.clear();
      if (r.failed()) return false;
      out.push_back(std::move(e));
      if (out.size() > 1024) return false;
      continue;
    }
    double v = 0;
    if (b0 == 28) v = r.i16be();
    else if (b0 == 29) v = r.i32be();
    else if (b0 == 30) {  // real: packed BCD nibbles ended by 0xF
      std::string s;
      for (bool done = false; !done && !r.failed();) {
        uint8_t byte = r.u8();
        for (int k = 0; k < 2 && !done; ++k) {
          int nib = k == 0 ? byte >> 4 : byte & 15;
          if (nib <= 9) s += static_cast<char>('0' + nib);
          else if (nib == 10) s += '.';
          else if (nib == 11) s += 'E';
          else if (nib == 12) s += "E-";
          else if (nib == 14) s += '-';
          else if (nib == 15) done = true;
        }
      }
      v = std::strtod(s.c_str(), nullptr);
    } else if (b0 >= 32 && b0 <= 246) v = b0 - 139;
    else if (b0 >= 247 && b0 <= 250) v = (b0 - 247) * 256 + r.u8() + 108;
    else if (b0 >= 251 && b0 <= 254) v = -(b0 - 251) * 256 - r.u8() - 108;
    else continue;  // 31 and 255 are reserved
    if (r.failed()) return false;
    if (operands.size() < 513) operands.push_back(v);
  }
  return true;
}

const DictEntry* findDict(const std::vector<DictEntry>& d, int op) {
  for (const DictEntry& e : d)
    if (e.op == op) return &e;
  return nullptr;
}

bool dictNumber(double v, size_t limit, size_t& out) {
  if (!(v >= 0) || !(v < static_cast<double>(limit))) return false;  // also rejects NaN and infinities
  out = static_cast<size_t>(v);
  return true;
}

bool dictOffset(const DictEntry* e, size_t limit, size_t& out) { return e && !e->operands.empty() && dictNumber(e->operands[0], limit, out); }

bool FdSelect::init(ByteSpan table, size_t at, uint32_t numGlyphs) {
  // #5176 §19 (format 0: one byte per glyph; 3: ranges with u16 first glyph; 4 (CFF2): u32 first, u16 fd).
  table_ = table;
  at_ = at;
  numGlyphs_ = numGlyphs;
  ByteReader r(table);
  if (at >= table.size()) return false;
  format_ = r.u8At(at);
  bool ok = false;
  if (format_ == 0) {
    ok = at + 1 + numGlyphs <= table.size();
  } else if (format_ == 3) {
    nRanges_ = r.u16beAt(at + 1);
    ok = at + 3 + static_cast<size_t>(nRanges_) * 3 + 2 <= table.size();
  } else if (format_ == 4) {
    nRanges_ = r.u32beAt(at + 1);
    ok = nRanges_ < (1u << 24) && at + 5 + static_cast<size_t>(nRanges_) * 6 + 4 <= table.size();
  }
  if (!ok) format_ = -1;  // fdFor() answers 0 for a malformed FDSelect
  return ok;
}

int FdSelect::fdFor(GlyphId g) const {
  ByteReader r(table_);
  if (format_ == 0) return g < numGlyphs_ ? r.u8At(at_ + 1 + g) : 0;
  if (format_ != 3 && format_ != 4) return 0;
  const size_t rec = format_ == 3 ? 3 : 6, base = at_ + (format_ == 3 ? 3 : 5);
  uint32_t lo = 0, hi = nRanges_;  // last range whose first <= g
  while (lo < hi) {
    uint32_t mid = (lo + hi) / 2;
    uint32_t first = format_ == 3 ? r.u16beAt(base + mid * rec) : r.u32beAt(base + mid * rec);
    if (first <= g) lo = mid + 1;
    else hi = mid;
  }
  if (lo == 0) return 0;
  size_t at = base + (lo - 1) * rec;
  return format_ == 3 ? r.u8At(at + 2) : r.u16beAt(at + 4);
}

bool CffMatrix::isIdentity() const {
  auto near = [](double v, double t) { return std::fabs(v - t) < 1e-4; };
  return near(a, 1) && near(b, 0) && near(c, 0) && near(d, 1) && near(e, 0) && near(f, 0);
}

CffMatrix CffMatrix::operator*(const CffMatrix& o) const {
  return {a * o.a + b * o.c, a * o.b + b * o.d, c * o.a + d * o.c, c * o.b + d * o.d, e * o.a + f * o.c + o.e, e * o.b + f * o.d + o.f};
}

CffMatrix normalizedFontMatrix(const DictEntry* top, const DictEntry* fd) {
  auto fromDict = [](const DictEntry* e, CffMatrix& m) {
    if (!e || e->operands.size() < 6) return false;
    m = {e->operands[0], e->operands[1], e->operands[2], e->operands[3], e->operands[4], e->operands[5]};
    return true;
  };
  CffMatrix t, f, m;
  bool haveTop = fromDict(top, t), haveFd = fromDict(fd, f);
  if (!haveTop && !haveFd) return {};
  m = haveTop && haveFd ? f * t : haveTop ? t : f;
  if (!std::isfinite(m.d) || !std::isfinite(m.a) || std::fabs(m.d) < 1e-12 || std::fabs(m.a * m.d - m.b * m.c) < 1e-18) return {};
  // Like FreeType, divide out the em the matrix implies (1/yy): a uniform FontMatrix such as 0.001 or 1/2048 is the
  // nominal scale and leaves coordinates alone (they are in head.unitsPerEm units); only the shape (non-uniform
  // scale, skew, translation) transforms the outline.
  double u = 1.0 / m.d;
  return {m.a * u, m.b * u, m.c * u, 1.0, m.e * u, m.f * u};
}

// --- Type 2 charstring interpreter -------------------------------------------------------------------

namespace {

constexpr int kMaxStackCff1 = 48, kMaxStackCff2 = 513, kMaxCallDepth = 10;
constexpr long kMaxOps = 300000;

// Stack values are floats that hostile arithmetic can push to +-1e36, inf or NaN; clamp before any int conversion.
int stackInt(float v) {
  if (!(v == v)) return -(1 << 20) - 1;  // NaN: an index no operator accepts
  return static_cast<int>(std::max(-1048576.0f, std::min(1048576.0f, v)));
}

int subrBias(uint32_t count) { return count < 1240 ? 107 : count < 33900 ? 1131 : 32768; }

class Type2Runner {
 public:
  Type2Runner(const Type2Env& env, gfx::Path& path) : env_(env), path_(path), maxStack_(env.cff2 ? kMaxStackCff2 : kMaxStackCff1), vsindex_(env.vsindex) {}

  bool runTop(ByteSpan cs) {
    bool ok = run(cs, 0);
    closeSubpath();
    return ok;
  }

 private:
  const Type2Env& env_;
  gfx::Path& path_;
  float st_[kMaxStackCff2] = {};
  float transient_[32] = {};
  int sp_ = 0;
  const int maxStack_;
  int nStems_ = 0;
  bool haveWidth_ = false, open_ = false, done_ = false;
  float x_ = 0, y_ = 0;
  long ops_ = 0;
  int vsindex_;
  std::vector<float> scalars_;
  bool scalarsValid_ = false;

  bool push(float v) {
    if (sp_ >= maxStack_) return false;
    st_[sp_++] = v;
    return true;
  }
  void closeSubpath() {
    if (open_) path_.close();
    open_ = false;
  }
  void ensureStarted() {
    if (!open_) {
      path_.moveTo(gfx::Point(x_, y_));
      open_ = true;
    }
  }
  void moveBy(float dx, float dy) {
    closeSubpath();
    x_ += dx;
    y_ += dy;
    path_.moveTo(gfx::Point(x_, y_));
    open_ = true;
  }
  void lineBy(float dx, float dy) {
    ensureStarted();
    x_ += dx;
    y_ += dy;
    path_.lineTo(gfx::Point(x_, y_));
  }
  void curveBy(float dx1, float dy1, float dx2, float dy2, float dx3, float dy3) {
    ensureStarted();
    float x1 = x_ + dx1, y1 = y_ + dy1, x2 = x1 + dx2, y2 = y1 + dy2;
    x_ = x2 + dx3;
    y_ = y2 + dy3;
    path_.cubicTo(gfx::Point(x1, y1), gfx::Point(x2, y2), gfx::Point(x_, y_));
  }
  // The first stack-clearing operator may carry the glyph width as an extra leading argument (CFF1 only).
  void takeWidth(bool hasExtra) {
    if (haveWidth_) return;
    haveWidth_ = true;
    if (env_.cff2 || !hasExtra || sp_ == 0) return;
    for (int i = 1; i < sp_; ++i) st_[i - 1] = st_[i];
    --sp_;
  }
  bool loadScalars() {
    if (scalarsValid_) return true;
    scalars_.clear();
    static const NormalizedCoords kNone;
    if (env_.vstore && env_.vstore->valid()) env_.vstore->regionScalars(static_cast<uint16_t>(vsindex_), env_.coords ? *env_.coords : kNone, scalars_);
    scalarsValid_ = true;
    return true;
  }

  bool callSubr(const CffIndex* idx, int depth) {
    if (sp_ < 1 || !idx) return false;
    int n = stackInt(st_[--sp_]) + subrBias(idx->count);
    if (n < 0 || static_cast<uint32_t>(n) >= idx->count) return false;
    return run(idx->item(static_cast<uint32_t>(n)), depth + 1);
  }

  bool run(ByteSpan cs, int depth) {
    if (depth > kMaxCallDepth) return false;
    size_t i = 0;
    auto need = [&](int n) { return sp_ >= n; };
    while (i < cs.size() && !done_) {
      if (++ops_ > kMaxOps) return false;
      const uint8_t b0 = cs[i++];
      // Operands (#5177 §3.2).
      if (b0 >= 32 || b0 == 28) {
        float v;
        if (b0 == 28) {
          if (i + 2 > cs.size()) return false;
          v = static_cast<float>(static_cast<int16_t>((cs[i] << 8) | cs[i + 1]));
          i += 2;
        } else if (b0 <= 246) {
          v = static_cast<float>(b0 - 139);
        } else if (b0 <= 250) {
          if (i >= cs.size()) return false;
          v = static_cast<float>((b0 - 247) * 256 + cs[i++] + 108);
        } else if (b0 <= 254) {
          if (i >= cs.size()) return false;
          v = static_cast<float>(-(b0 - 251) * 256 - cs[i++] - 108);
        } else {  // 255: 16.16 fixed
          if (i + 4 > cs.size()) return false;
          int32_t f = static_cast<int32_t>((static_cast<uint32_t>(cs[i]) << 24) | (cs[i + 1] << 16) | (cs[i + 2] << 8) | cs[i + 3]);
          i += 4;
          v = static_cast<float>(f / 65536.0);
        }
        if (!push(v)) return false;
        continue;
      }
      switch (b0) {
        case 1: case 3: case 18: case 23:  // hstem vstem hstemhm vstemhm
          takeWidth(sp_ & 1);
          nStems_ += sp_ / 2;
          sp_ = 0;
          break;
        case 19: case 20: {  // hintmask cntrmask: implicit vstem operands, then the mask bytes
          takeWidth(sp_ & 1);
          nStems_ += sp_ / 2;
          sp_ = 0;
          i += static_cast<size_t>(nStems_ + 7) / 8;
          break;
        }
        case 21:  // rmoveto
          takeWidth(sp_ > 2);
          if (!need(2)) return false;
          moveBy(st_[sp_ - 2], st_[sp_ - 1]);
          sp_ = 0;
          break;
        case 22:  // hmoveto
          takeWidth(sp_ > 1);
          if (!need(1)) return false;
          moveBy(st_[sp_ - 1], 0);
          sp_ = 0;
          break;
        case 4:  // vmoveto
          takeWidth(sp_ > 1);
          if (!need(1)) return false;
          moveBy(0, st_[sp_ - 1]);
          sp_ = 0;
          break;
        case 5:  // rlineto
          for (int k = 0; k + 1 < sp_; k += 2) lineBy(st_[k], st_[k + 1]);
          sp_ = 0;
          break;
        case 6: case 7: {  // hlineto vlineto: alternate directions
          bool horizontal = b0 == 6;
          for (int k = 0; k < sp_; ++k, horizontal = !horizontal) horizontal ? lineBy(st_[k], 0) : lineBy(0, st_[k]);
          sp_ = 0;
          break;
        }
        case 8:  // rrcurveto
          for (int k = 0; k + 5 < sp_; k += 6) curveBy(st_[k], st_[k + 1], st_[k + 2], st_[k + 3], st_[k + 4], st_[k + 5]);
          sp_ = 0;
          break;
        case 24: {  // rcurveline
          int k = 0;
          for (; k + 7 < sp_; k += 6) curveBy(st_[k], st_[k + 1], st_[k + 2], st_[k + 3], st_[k + 4], st_[k + 5]);
          if (k + 1 < sp_) lineBy(st_[k], st_[k + 1]);
          sp_ = 0;
          break;
        }
        case 25: {  // rlinecurve
          int k = 0;
          for (; k + 7 < sp_; k += 2) lineBy(st_[k], st_[k + 1]);
          if (k + 5 < sp_) curveBy(st_[k], st_[k + 1], st_[k + 2], st_[k + 3], st_[k + 4], st_[k + 5]);
          sp_ = 0;
          break;
        }
        case 26: {  // vvcurveto: dx1? {dya dxb dyb dyc}+
          int k = 0;
          float dx1 = 0;
          if (sp_ & 1) dx1 = st_[k++];
          for (; k + 3 < sp_; k += 4, dx1 = 0) curveBy(dx1, st_[k], st_[k + 1], st_[k + 2], 0, st_[k + 3]);
          sp_ = 0;
          break;
        }
        case 27: {  // hhcurveto: dy1? {dxa dxb dyb dxc}+
          int k = 0;
          float dy1 = 0;
          if (sp_ & 1) dy1 = st_[k++];
          for (; k + 3 < sp_; k += 4, dy1 = 0) curveBy(st_[k], dy1, st_[k + 1], st_[k + 2], st_[k + 3], 0);
          sp_ = 0;
          break;
        }
        case 30: case 31: {  // vhcurveto hvcurveto: alternating tangents, optional trailing argument
          bool horizontal = b0 == 31;
          for (int k = 0; k + 3 < sp_; horizontal = !horizontal) {
            bool last = sp_ - k == 5;
            float extra = last ? st_[k + 4] : 0;
            if (horizontal) curveBy(st_[k], 0, st_[k + 1], st_[k + 2], extra, st_[k + 3]);
            else curveBy(0, st_[k], st_[k + 1], st_[k + 2], st_[k + 3], extra);
            k += last ? 5 : 4;
          }
          sp_ = 0;
          break;
        }
        case 10:  // callsubr
          if (!callSubr(env_.lsubrs, depth)) return false;
          break;
        case 29:  // callgsubr
          if (!callSubr(env_.gsubrs, depth)) return false;
          break;
        case 11:  // return
          return true;
        case 14: {  // endchar (CFF1; seac when four arguments remain after the optional width)
          takeWidth(sp_ == 1 || sp_ == 5);
          if (sp_ >= 4 && env_.seac) {
            closeSubpath();
            float adx = st_[sp_ - 4], ady = st_[sp_ - 3];
            int bchar = stackInt(st_[sp_ - 2]), achar = stackInt(st_[sp_ - 1]);
            sp_ = 0;
            env_.seac(bchar, achar, adx, ady, path_);
          }
          closeSubpath();
          done_ = true;
          return true;
        }
        case 15:  // vsindex (CFF2)
          if (!env_.cff2 || !need(1)) return false;
          vsindex_ = stackInt(st_[--sp_]);
          if (env_.vstore && env_.vstore->valid() && (vsindex_ < 0 || static_cast<uint32_t>(vsindex_) >= env_.vstore->dataCount())) return false;
          scalarsValid_ = false;
          sp_ = 0;
          break;
        case 16: {  // blend (CFF2): n defaults followed by n*k deltas, k = regions of the current vsindex
          if (!env_.cff2 || !need(1)) return false;
          loadScalars();
          int n = stackInt(st_[--sp_]);
          int k = static_cast<int>(scalars_.size());
          if (n < 0 || static_cast<long>(n) * (k + 1) > sp_) return false;
          int base = sp_ - n * (k + 1);
          for (int a = 0; a < n; ++a) {
            float v = st_[base + a];
            for (int j = 0; j < k; ++j) v += scalars_[j] * st_[base + n + a * k + j];
            st_[base + a] = v;
          }
          sp_ = base + n;
          break;
        }
        case 12: {
          if (i >= cs.size()) return false;
          if (!escape(cs[i++])) return false;
          break;
        }
        default:
          return false;  // reserved operators
      }
    }
    return true;
  }

  bool escape(uint8_t op) {
    auto need = [&](int n) { return sp_ >= n; };
    switch (op) {
      case 3: if (!need(2)) return false; st_[sp_ - 2] = (st_[sp_ - 2] != 0 && st_[sp_ - 1] != 0); --sp_; break;   // and
      case 4: if (!need(2)) return false; st_[sp_ - 2] = (st_[sp_ - 2] != 0 || st_[sp_ - 1] != 0); --sp_; break;   // or
      case 5: if (!need(1)) return false; st_[sp_ - 1] = (st_[sp_ - 1] == 0); break;                               // not
      case 9: if (!need(1)) return false; st_[sp_ - 1] = std::fabs(st_[sp_ - 1]); break;                          // abs
      case 10: if (!need(2)) return false; st_[sp_ - 2] += st_[sp_ - 1]; --sp_; break;                            // add
      case 11: if (!need(2)) return false; st_[sp_ - 2] -= st_[sp_ - 1]; --sp_; break;                            // sub
      case 12: if (!need(2)) return false; st_[sp_ - 2] = st_[sp_ - 1] != 0 ? st_[sp_ - 2] / st_[sp_ - 1] : 0; --sp_; break;  // div
      case 14: if (!need(1)) return false; st_[sp_ - 1] = -st_[sp_ - 1]; break;                                   // neg
      case 15: if (!need(2)) return false; st_[sp_ - 2] = (st_[sp_ - 2] == st_[sp_ - 1]); --sp_; break;           // eq
      case 18: if (!need(1)) return false; --sp_; break;                                                          // drop
      case 20: {  // put
        if (!need(2)) return false;
        int idx = stackInt(st_[sp_ - 1]);
        if (idx >= 0 && idx < 32) transient_[idx] = st_[sp_ - 2];
        sp_ -= 2;
        break;
      }
      case 21: {  // get
        if (!need(1)) return false;
        int idx = stackInt(st_[sp_ - 1]);
        st_[sp_ - 1] = idx >= 0 && idx < 32 ? transient_[idx] : 0;
        break;
      }
      case 22: {  // ifelse: s1 s2 v1 v2 -> s1 if v1 <= v2 else s2
        if (!need(4)) return false;
        float r = st_[sp_ - 2] <= st_[sp_ - 1] ? st_[sp_ - 4] : st_[sp_ - 3];
        sp_ -= 3;
        st_[sp_ - 1] = r;
        break;
      }
      case 23: if (!push(0.5f)) return false; break;                                                              // random (deterministic)
      case 24: if (!need(2)) return false; st_[sp_ - 2] *= st_[sp_ - 1]; --sp_; break;                            // mul
      case 26: if (!need(1)) return false; st_[sp_ - 1] = std::sqrt(std::max(0.0f, st_[sp_ - 1])); break;         // sqrt
      case 27: if (!need(1) || !push(st_[sp_ - 1])) return false; break;                                           // dup
      case 28: if (!need(2)) return false; std::swap(st_[sp_ - 1], st_[sp_ - 2]); break;                          // exch
      case 29: {  // index
        if (!need(1)) return false;
        int idx = std::max(0, stackInt(st_[sp_ - 1]));
        if (idx >= sp_ - 1) return false;
        st_[sp_ - 1] = st_[sp_ - 2 - idx];
        break;
      }
      case 30: {  // roll: N J
        if (!need(2)) return false;
        int j = stackInt(st_[sp_ - 1]), n = stackInt(st_[sp_ - 2]);
        sp_ -= 2;
        if (n <= 0 || n > sp_) return n == 0;
        j = ((j % n) + n) % n;
        std::rotate(st_ + sp_ - n, st_ + sp_ - j, st_ + sp_);
        break;
      }
      case 34:  // hflex: dx1 dx2 dy2 dx3 dx4 dx5 dx6
        if (!need(7)) return false;
        curveBy(st_[0], 0, st_[1], st_[2], st_[3], 0);
        curveBy(st_[4], 0, st_[5], -st_[2], st_[6], 0);
        sp_ = 0;
        break;
      case 35:  // flex: 12 deltas then flex depth
        if (!need(12)) return false;
        curveBy(st_[0], st_[1], st_[2], st_[3], st_[4], st_[5]);
        curveBy(st_[6], st_[7], st_[8], st_[9], st_[10], st_[11]);
        sp_ = 0;
        break;
      case 36:  // hflex1: dx1 dy1 dx2 dy2 dx3 dx4 dx5 dy5 dx6
        if (!need(9)) return false;
        curveBy(st_[0], st_[1], st_[2], st_[3], st_[4], 0);
        curveBy(st_[5], 0, st_[6], st_[7], st_[8], -(st_[1] + st_[3] + st_[7]));
        sp_ = 0;
        break;
      case 37: {  // flex1: dx1 dy1 dx2 dy2 dx3 dy3 dx4 dy4 dx5 dy5 d6
        if (!need(11)) return false;
        float dx = st_[0] + st_[2] + st_[4] + st_[6] + st_[8], dy = st_[1] + st_[3] + st_[5] + st_[7] + st_[9];
        curveBy(st_[0], st_[1], st_[2], st_[3], st_[4], st_[5]);
        if (std::fabs(dx) > std::fabs(dy)) curveBy(st_[6], st_[7], st_[8], st_[9], st_[10], -dy);
        else curveBy(st_[6], st_[7], st_[8], st_[9], -dx, st_[10]);
        sp_ = 0;
        break;
      }
      default:
        return false;
    }
    return true;
  }
};

// StandardEncoding code -> SID (#5176 Appendix B): codes 32..126 are SIDs 1..95, the upper half is a list.
int standardEncodingSid(int code) {
  if (code >= 32 && code <= 126) return code - 31;
  static const uint8_t kUpper[54] = {161, 162, 163, 164, 165, 166, 167, 168, 169, 170, 171, 172, 173, 174, 175, 177, 178, 179, 180,
                                     182, 183, 184, 185, 186, 187, 188, 189, 191, 193, 194, 195, 196, 197, 198, 199, 200, 202, 203,
                                     205, 206, 207, 208, 225, 227, 232, 233, 234, 235, 241, 245, 248, 249, 250, 251};
  for (int i = 0; i < 54; ++i)
    if (kUpper[i] == code) return 96 + i;
  return 0;
}

}  // namespace

bool runType2(ByteSpan cs, const Type2Env& env, gfx::Path& path) {
  Type2Runner runner(env, path);
  return runner.runTop(cs);
}

// --- CFF 1.0 font ----------------------------------------------------------------------------------

std::unique_ptr<CffFont> CffFont::parse(ByteSpan table) {
  // Header (#5176 §6): u8 major (1), minor, hdrSize, offSize. Then Name INDEX, Top DICT INDEX, String INDEX,
  // Global Subr INDEX.
  if (table.size() < 4 || table[0] != 1) return nullptr;
  auto font = std::unique_ptr<CffFont>(new CffFont());
  font->table_ = table;
  CffIndex names, tops, strings;
  if (!CffIndex::parse(table, table[2], false, names) || !CffIndex::parse(table, names.endAt, false, tops) || tops.count < 1 ||
      !CffIndex::parse(table, tops.endAt, false, strings) || !CffIndex::parse(table, strings.endAt, false, font->gsubrs_))
    return nullptr;
  std::vector<DictEntry> top;
  if (!parseDict(tops.item(0), top)) return nullptr;
  size_t csAt = 0;
  if (!dictOffset(findDict(top, 17), table.size(), csAt) || !CffIndex::parse(table, csAt, false, font->charStrings_) || font->charStrings_.count == 0)
    return nullptr;
  font->cid_ = findDict(top, 0x0C1E) != nullptr;  // ROS

  auto readPrivate = [&](const DictEntry* priv, FontDict& fd) {
    if (!priv || priv->operands.size() < 2) return;
    size_t size = 0, off = 0, rel = 0;
    if (!dictNumber(priv->operands[0], table.size() + 1, size) || !dictNumber(priv->operands[1], table.size() + 1, off) || size > table.size() - off) return;
    std::vector<DictEntry> pd;
    if (!parseDict(table.subspan(off, size), pd)) return;
    if (dictOffset(findDict(pd, 19), table.size(), rel) && rel > 0 && rel < table.size() - off)
      fd.haveLsubrs = CffIndex::parse(table, off + rel, false, fd.lsubrs);
  };
  const DictEntry* topMatrix = findDict(top, 0x0C07);
  if (font->cid_) {
    const DictEntry* fdArray = findDict(top, 0x0C24);
    const DictEntry* fdSel = findDict(top, 0x0C25);
    CffIndex fdIndex;
    size_t fdAt = 0;
    if (!dictOffset(fdArray, table.size(), fdAt) || !CffIndex::parse(table, fdAt, false, fdIndex)) return nullptr;
    for (uint32_t i = 0; i < fdIndex.count; ++i) {
      std::vector<DictEntry> fdDict;
      FontDict fd;
      if (parseDict(fdIndex.item(i), fdDict)) {
        readPrivate(findDict(fdDict, 18), fd);
        fd.matrix = normalizedFontMatrix(topMatrix, findDict(fdDict, 0x0C07));
      }
      font->fds_.push_back(std::move(fd));
    }
    if (font->fds_.empty()) return nullptr;
    if (size_t selAt = 0; dictOffset(fdSel, table.size(), selAt)) font->fdSelect_.init(table, selAt, font->charStrings_.count);
  } else {
    FontDict fd;
    readPrivate(findDict(top, 18), fd);
    fd.matrix = normalizedFontMatrix(topMatrix, nullptr);
    font->fds_.push_back(std::move(fd));
    // charset (#5176 §13): offset 0/1/2 are predefined ISOAdobe / Expert / ExpertSubset.
    const DictEntry* charset = findDict(top, 15);
    double off = charset && !charset->operands.empty() ? charset->operands[0] : 0;
    font->charsetKind_ = off == 0 ? 0 : off <= 2 ? 1 : 2;
    if (font->charsetKind_ == 2 && off < table.size()) {
      ByteReader r(table);
      size_t at = static_cast<size_t>(off);
      uint8_t format = r.u8At(at);
      uint32_t n = font->charStrings_.count;
      font->sidOfGlyph_.assign(n, 0);
      at += 1;
      uint32_t g = 1;
      if (format == 0) {
        for (; g < n && at + 2 <= table.size(); ++g, at += 2) font->sidOfGlyph_[g] = r.u16beAt(at);
      } else if (format == 1 || format == 2) {
        size_t rec = format == 1 ? 3 : 4;
        while (g < n && at + rec <= table.size()) {
          uint32_t sid = r.u16beAt(at), left = format == 1 ? r.u8At(at + 2) : r.u16beAt(at + 2);
          for (uint32_t k = 0; k <= left && g < n; ++k) font->sidOfGlyph_[g++] = static_cast<uint16_t>(sid + k);
          at += rec;
        }
      }
    }
  }
  for (const FontDict& fd : font->fds_)
    if (!fd.matrix.isIdentity()) font->hasTransform_ = true;
  return font;
}

bool CffFont::run(GlyphId g, gfx::Path& out, bool allowSeac) const {
  ByteSpan cs = charStrings_.item(g);
  if (cs.empty()) return g < charStrings_.count;  // an empty charstring is a blank glyph
  int fdIndex = cid_ ? fdSelect_.fdFor(g) : 0;
  const FontDict& fd = fds_[static_cast<size_t>(fdIndex) < fds_.size() ? static_cast<size_t>(fdIndex) : 0];
  Type2Env env;
  env.gsubrs = &gsubrs_;
  env.lsubrs = fd.haveLsubrs ? &fd.lsubrs : nullptr;
  if (allowSeac && !cid_) {
    env.seac = [this](int bchar, int achar, float adx, float ady, gfx::Path& path) {
      auto glyphFor = [this](int code) -> int {
        int sid = standardEncodingSid(code);
        if (sid == 0) return -1;
        if (charsetKind_ == 0) return sid <= 228 ? sid : -1;
        for (size_t k = 0; k < sidOfGlyph_.size(); ++k)
          if (sidOfGlyph_[k] == sid) return static_cast<int>(k);
        return -1;
      };
      int base = glyphFor(bchar), accent = glyphFor(achar);
      if (base < 0 || accent < 0) return false;
      run(static_cast<GlyphId>(base), path, false);
      gfx::Path acc;
      run(static_cast<GlyphId>(accent), acc, false);
      path.addPath(acc, gfx::AffineTransform(1, 0, 0, 1, adx, ady));
      return true;
    };
  }
  return runType2(cs, env, out);
}

bool CffFont::outline(GlyphId g, gfx::Path& out) const {
  if (g >= charStrings_.count) return false;
  gfx::Path path;
  bool ok = run(g, path, true);
  if (hasTransform_) {
    int fdIndex = cid_ ? fdSelect_.fdFor(g) : 0;
    const CffMatrix& m = fds_[static_cast<size_t>(fdIndex) < fds_.size() ? static_cast<size_t>(fdIndex) : 0].matrix;
    path.transform(gfx::AffineTransform(m.a, m.b, m.c, m.d, m.e, m.f));
  }
  out = std::move(path);
  return ok;
}

}  // namespace web::fonts::opentype
