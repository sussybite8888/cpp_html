#include "codec/color/icc.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace web::codec::color {
namespace {

constexpr uint32_t fourcc(const char (&s)[5]) {
  return (static_cast<uint32_t>(static_cast<uint8_t>(s[0])) << 24) | (static_cast<uint8_t>(s[1]) << 16) |
         (static_cast<uint8_t>(s[2]) << 8) | static_cast<uint8_t>(s[3]);
}

// Bounds-checked big-endian reads over a profile or tag. Out-of-range reads return 0 and set `bad`.
struct Reader {
  ByteSpan d;
  mutable bool bad = false;
  bool has(size_t off, size_t n) const { return off <= d.size() && n <= d.size() - off; }
  uint32_t u8(size_t o) const { return has(o, 1) ? d[o] : (bad = true, 0u); }
  uint32_t u16(size_t o) const { return has(o, 2) ? (d[o] << 8) | d[o + 1] : (bad = true, 0u); }
  uint32_t u32(size_t o) const {
    return has(o, 4) ? (static_cast<uint32_t>(d[o]) << 24) | (d[o + 1] << 16) | (d[o + 2] << 8) | d[o + 3] : (bad = true, 0u);
  }
  double s15f16(size_t o) const { return static_cast<int32_t>(u32(o)) / 65536.0; }
  Reader sub(size_t off, size_t n) const {
    if (!has(off, n)) {
      bad = true;
      return {ByteSpan()};
    }
    return {d.subspan(off, n)};
  }
};

bool finite(double v) { return std::isfinite(v); }

// ICC.1 10.6 curveType and 10.18 parametricCurveType. `consumed` is the tag's size without padding.
std::optional<Curve> readCurve(const Reader& t, size_t& consumed) {
  if (t.d.size() < 12) return std::nullopt;
  uint32_t type = t.u32(0);
  if (type == fourcc("curv")) {
    uint32_t n = t.u32(8);
    if (n > kMaxCurveEntries || !t.has(12, size_t{n} * 2)) return std::nullopt;
    consumed = 12 + size_t{n} * 2;
    if (n == 0) return Curve{};
    if (n == 1) {
      float g = static_cast<float>(t.u16(12)) / 256.0f;  // u8Fixed8Number
      return Curve::gamma(g);
    }
    Curve c;
    c.kind = Curve::Kind::Table;
    c.table.resize(n);
    for (uint32_t i = 0; i < n; ++i) c.table[i] = static_cast<float>(t.u16(12 + size_t{i} * 2)) / 65535.0f;
    return c;
  }
  if (type == fourcc("para")) {
    uint32_t fn = t.u16(8);
    static const int counts[5] = {1, 3, 4, 5, 7};
    if (fn > 4 || !t.has(12, size_t{4} * counts[fn])) return std::nullopt;
    consumed = 12 + size_t{4} * counts[fn];
    double p[7] = {1, 1, 0, 0, 0, 0, 0};  // g a b c d e f
    for (int i = 0; i < counts[fn]; ++i) p[i] = t.s15f16(12 + size_t{4} * i);
    TransferFunction tf;
    tf.g = static_cast<float>(p[0]);
    switch (fn) {
      case 0: break;  // Y = X^g
      case 1:         // Y = (aX+b)^g for X >= -b/a, else 0
        if (p[1] == 0) return std::nullopt;
        tf.a = static_cast<float>(p[1]); tf.b = static_cast<float>(p[2]); tf.d = static_cast<float>(-p[2] / p[1]);
        break;
      case 2:  // Y = (aX+b)^g + c for X >= -b/a, else c
        if (p[1] == 0) return std::nullopt;
        tf.a = static_cast<float>(p[1]); tf.b = static_cast<float>(p[2]); tf.d = static_cast<float>(-p[2] / p[1]);
        tf.e = tf.f = static_cast<float>(p[3]);
        break;
      case 3:  // Y = (aX+b)^g for X >= d, else cX
        tf.a = static_cast<float>(p[1]); tf.b = static_cast<float>(p[2]); tf.c = static_cast<float>(p[3]); tf.d = static_cast<float>(p[4]);
        break;
      default:  // 4: Y = (aX+b)^g + e for X >= d, else cX + f
        tf.a = static_cast<float>(p[1]); tf.b = static_cast<float>(p[2]); tf.c = static_cast<float>(p[3]); tf.d = static_cast<float>(p[4]);
        tf.e = static_cast<float>(p[5]); tf.f = static_cast<float>(p[6]);
        break;
    }
    for (float v : {tf.g, tf.a, tf.b, tf.c, tf.d, tf.e, tf.f})
      if (!finite(v)) return std::nullopt;
    if (tf.a < 0 || tf.c < 0 || tf.g < 0 || tf.g > 64) return std::nullopt;  // must be a non-decreasing function
    return Curve::parametric(tf);
  }
  return std::nullopt;
}

// A run of curves, each padded to a 4-byte boundary (lutAToBType). `pos` advances past them.
bool readCurveSet(const Reader& t, size_t pos, int count, std::vector<Curve>& out) {
  for (int i = 0; i < count; ++i) {
    if (!t.has(pos, 12)) return false;
    Reader rest{t.d.subspan(pos)};
    size_t used = 0;
    auto c = readCurve(rest, used);
    if (!c) return false;
    out.push_back(std::move(*c));
    pos += (used + 3) & ~size_t{3};
  }
  return true;
}

bool gridSize(const std::array<int, 4>& grid, int in, size_t& values) {
  size_t n = 3;
  for (int i = 0; i < in; ++i) {
    if (grid[i] < 2) return false;
    n *= static_cast<size_t>(grid[i]);
    if (n > kMaxClutValues) return false;
  }
  values = n;
  return true;
}

// lut8Type ('mft1') and lut16Type ('mft2'), ICC.1 10.8 / 10.10. The matrix field only applies to XYZ input, never to A2B.
std::optional<A2B> readLut(const Reader& t, bool is16, A2B::Pcs pcsXyzOrLab, int expectedIn) {
  A2B r;
  r.inChannels = static_cast<int>(t.u8(8));
  int out = static_cast<int>(t.u8(9));
  int g = static_cast<int>(t.u8(10));
  if (t.bad || r.inChannels != expectedIn || out != 3) return std::nullopt;
  r.grid = {g, g, g, g};
  size_t values;
  if (!gridSize(r.grid, r.inChannels, values)) return std::nullopt;
  r.pcs = pcsXyzOrLab == A2B::Pcs::Xyz ? A2B::Pcs::Xyz : (is16 ? A2B::Pcs::LabLegacy16 : A2B::Pcs::LabV4);
  size_t nIn = 256, nOut = 256, pos = 48;
  if (is16) {
    nIn = t.u16(48);
    nOut = t.u16(50);
    pos = 52;
    if (nIn < 2 || nIn > 4096 || nOut < 2 || nOut > 4096) return std::nullopt;
  }
  const size_t bytes = is16 ? 2 : 1;
  const double scale = is16 ? 65535.0 : 255.0;
  auto sample = [&](size_t& p) {
    double v = is16 ? t.u16(p) : t.u8(p);
    p += bytes;
    return static_cast<float>(v / scale);
  };
  size_t need = static_cast<size_t>(r.inChannels) * nIn + values + 3 * nOut;
  if (!t.has(pos, need * bytes)) return std::nullopt;
  for (int c = 0; c < r.inChannels; ++c) {
    Curve cv;
    cv.kind = Curve::Kind::Table;
    for (size_t i = 0; i < nIn; ++i) cv.table.push_back(sample(pos));
    r.a.push_back(std::move(cv));
  }
  r.clut.resize(values);
  for (size_t i = 0; i < values; ++i) r.clut[i] = sample(pos);
  for (int c = 0; c < 3; ++c) {
    Curve cv;
    cv.kind = Curve::Kind::Table;
    for (size_t i = 0; i < nOut; ++i) cv.table.push_back(sample(pos));
    r.b.push_back(std::move(cv));
  }
  return r;
}

// lutAToBType ('mAB '), ICC.1 10.12.
std::optional<A2B> readMab(const Reader& t, A2B::Pcs pcsXyzOrLab, int expectedIn) {
  A2B r;
  r.inChannels = static_cast<int>(t.u8(8));
  int out = static_cast<int>(t.u8(9));
  if (t.bad || r.inChannels != expectedIn || out != 3) return std::nullopt;
  r.pcs = pcsXyzOrLab == A2B::Pcs::Xyz ? A2B::Pcs::Xyz : A2B::Pcs::LabV4;
  size_t offB = t.u32(12), offMat = t.u32(16), offM = t.u32(20), offClut = t.u32(24), offA = t.u32(28);
  if (t.bad) return std::nullopt;
  if (offB && !readCurveSet(t, offB, 3, r.b)) return std::nullopt;
  if (offMat) {
    if (!t.has(offMat, 48)) return std::nullopt;
    for (int i = 0; i < 12; ++i) r.matrix[static_cast<size_t>(i)] = t.s15f16(offMat + size_t{4} * i);
    r.hasMatrix = true;
    for (double v : r.matrix)
      if (!finite(v)) return std::nullopt;
  }
  if (offM && !readCurveSet(t, offM, 3, r.m)) return std::nullopt;
  if (offClut) {
    if (!t.has(offClut, 20)) return std::nullopt;
    for (int i = 0; i < r.inChannels; ++i) r.grid[static_cast<size_t>(i)] = static_cast<int>(t.u8(offClut + size_t{static_cast<size_t>(i)}));
    int precision = static_cast<int>(t.u8(offClut + 16));
    size_t values;
    if ((precision != 1 && precision != 2) || !gridSize(r.grid, r.inChannels, values)) return std::nullopt;
    if (!t.has(offClut + 20, values * static_cast<size_t>(precision))) return std::nullopt;
    r.clut.resize(values);
    size_t p = offClut + 20;
    for (size_t i = 0; i < values; ++i) {
      r.clut[i] = precision == 2 ? static_cast<float>(t.u16(p)) / 65535.0f : static_cast<float>(t.u8(p)) / 255.0f;
      p += static_cast<size_t>(precision);
    }
    if (offA && !readCurveSet(t, offA, r.inChannels, r.a)) return std::nullopt;
  } else if (r.inChannels != 3) {
    return std::nullopt;  // without a CLUT the stages are 3 -> 3
  }
  return r;
}

std::optional<A2B> readA2B(const Reader& t, A2B::Pcs pcs, int expectedIn) {
  if (t.d.size() < 32) return std::nullopt;
  uint32_t type = t.u32(0);
  if (type == fourcc("mft1")) return readLut(t, false, pcs, expectedIn);
  if (type == fourcc("mft2")) return readLut(t, true, pcs, expectedIn);
  if (type == fourcc("mAB ")) return readMab(t, pcs, expectedIn);
  return std::nullopt;
}

}  // namespace

Curve Curve::gamma(float g) {
  Curve c;
  c.kind = Kind::Parametric;
  c.tf.g = g;
  return c;
}

Curve Curve::parametric(const TransferFunction& tf) {
  Curve c;
  c.kind = Kind::Parametric;
  c.tf = tf;
  return c;
}

float Curve::eval(float x) const {
  if (!(x > 0)) x = 0;
  if (x > 1) x = 1;
  float y;
  switch (kind) {
    case Kind::Identity: return x;
    case Kind::Table: {
      float pos = x * static_cast<float>(table.size() - 1);
      size_t i = static_cast<size_t>(pos);
      if (i >= table.size() - 1) return table.back();
      float t = pos - static_cast<float>(i);
      return table[i] + (table[i + 1] - table[i]) * t;
    }
    default:
      y = x < tf.d ? tf.c * x + tf.f : std::pow(std::max(0.0f, tf.a * x + tf.b), tf.g) + tf.e;
      break;
  }
  return !(y > 0) ? 0.0f : (y > 1 ? 1.0f : y);
}

Mat3 multiply(const Mat3& a, const Mat3& b) {
  Mat3 r{};
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j)
      for (int k = 0; k < 3; ++k) r[static_cast<size_t>(i * 3 + j)] += a[static_cast<size_t>(i * 3 + k)] * b[static_cast<size_t>(k * 3 + j)];
  return r;
}

std::optional<Mat3> invert(const Mat3& m) {
  const double a = m[0], b = m[1], c = m[2], d = m[3], e = m[4], f = m[5], g = m[6], h = m[7], i = m[8];
  const double A = e * i - f * h, B = f * g - d * i, C = d * h - e * g;
  const double det = a * A + b * B + c * C;
  if (!finite(det) || std::fabs(det) < 1e-12) return std::nullopt;
  const double k = 1 / det;
  Mat3 r = {A * k, (c * h - b * i) * k, (b * f - c * e) * k,
            B * k, (a * i - c * g) * k, (c * d - a * f) * k,
            C * k, (b * g - a * h) * k, (a * e - b * d) * k};
  for (double v : r)
    if (!finite(v)) return std::nullopt;
  return r;
}

std::optional<Profile> parseIcc(ByteSpan icc) {
  if (icc.size() < 132 || icc.size() > kMaxProfileBytes) return std::nullopt;
  Reader h{icc};
  const size_t size = h.u32(0);
  if (size < 132 || size > icc.size() || h.u32(36) != fourcc("acsp")) return std::nullopt;
  Reader p{icc.first(size)};
  Profile prof;
  switch (p.u32(16)) {
    case fourcc("GRAY"): prof.space = Space::Gray; break;
    case fourcc("RGB "): prof.space = Space::Rgb; break;
    case fourcc("CMYK"): prof.space = Space::Cmyk; break;
    default: return std::nullopt;
  }
  A2B::Pcs pcs;
  switch (p.u32(20)) {
    case fourcc("XYZ "): pcs = A2B::Pcs::Xyz; break;
    case fourcc("Lab "): pcs = A2B::Pcs::LabV4; break;
    default: return std::nullopt;
  }
  const uint32_t tagCount = p.u32(128);
  if (tagCount > (size - 132) / 12) return std::nullopt;
  auto findTag = [&](uint32_t sig) -> std::optional<Reader> {
    for (uint32_t i = 0; i < tagCount; ++i) {
      size_t at = 132 + size_t{i} * 12;
      if (p.u32(at) != sig) continue;
      size_t off = p.u32(at + 4), len = p.u32(at + 8);
      if (!p.has(off, len) || len < 8) return std::nullopt;
      return p.sub(off, len);
    }
    return std::nullopt;
  };
  auto readTrc = [&](uint32_t sig) -> std::optional<Curve> {
    auto t = findTag(sig);
    size_t used;
    return t ? readCurve(*t, used) : std::nullopt;
  };
  auto readXyz = [&](uint32_t sig, double out[3]) {
    auto t = findTag(sig);
    if (!t || t->d.size() < 20 || t->u32(0) != fourcc("XYZ ")) return false;
    for (int i = 0; i < 3; ++i) out[i] = t->s15f16(8 + size_t{4} * i);
    return finite(out[0]) && finite(out[1]) && finite(out[2]);
  };
  if (prof.space == Space::Gray) {
    if (auto k = readTrc(fourcc("kTRC"))) {
      prof.hasTrc = true;
      prof.trc[0] = std::move(*k);
    }
  } else if (prof.space == Space::Rgb) {
    double r[3], g[3], b[3];
    auto tr = readTrc(fourcc("rTRC")), tg = readTrc(fourcc("gTRC")), tb = readTrc(fourcc("bTRC"));
    if (tr && tg && tb && readXyz(fourcc("rXYZ"), r) && readXyz(fourcc("gXYZ"), g) && readXyz(fourcc("bXYZ"), b)) {
      prof.hasTrc = true;
      prof.trc = {*tr, *tg, *tb};
      prof.toXYZ = {r[0], g[0], b[0], r[1], g[1], b[1], r[2], g[2], b[2]};
    }
  }
  const int expectedIn = prof.space == Space::Gray ? 1 : prof.space == Space::Rgb ? 3 : 4;
  for (uint32_t sig : {fourcc("A2B0"), fourcc("A2B1")}) {  // perceptual, then relative colorimetric (skcms' order)
    auto t = findTag(sig);
    if (!t) continue;
    if (auto a = readA2B(*t, pcs, expectedIn)) {
      prof.a2b = std::move(*a);
      break;
    }
  }
  if (!prof.hasTrc && !prof.a2b) return std::nullopt;
  return prof;
}

}  // namespace web::codec::color
