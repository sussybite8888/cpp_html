// Marker parsing (ITU T.81 Annex B) and entropy decoding of baseline and
// progressive scans (Annexes F.2 and G).
#include "codec/jpeg/decoder.h"

#include <algorithm>
#include <cstring>
#include <new>

namespace web::codec::jpeg {
namespace {

inline int u16(const uint8_t* p) { return (p[0] << 8) | p[1]; }
inline int ceilDiv(int64_t a, int64_t b) { return static_cast<int>((a + b - 1) / b); }

// F.2.2.1 EXTEND: sign-extends an s-bit magnitude category value (s >= 1).
inline int extend(int v, int s) { return v < (1 << (s - 1)) ? v - (1 << s) + 1 : v; }

}  // namespace

int Decoder::nextMarker() {
  // B.1.1.2: a marker is 0xFF followed by a non-zero, non-0xFF byte; 0xFF fill bytes may precede it.
  while (pos_ < d_.size()) {
    if (d_[pos_] != 0xFF) {
      ++pos_;
      continue;
    }
    while (pos_ < d_.size() && d_[pos_] == 0xFF) ++pos_;
    if (pos_ >= d_.size()) return -1;
    uint8_t m = d_[pos_++];
    if (m != 0) return m;
  }
  return -1;
}

bool Decoder::parse(bool scans) {
  if (d_.size() < 4 || d_[0] != 0xFF || d_[1] != 0xD8) return false;  // SOI
  pos_ = 2;
  for (;;) {
    int m = nextMarker();
    if (m < 0 || m == 0xD9) break;  // EOI
    if (m == 0xD8 || m == 0x01 || (m >= 0xD0 && m <= 0xD7)) continue;  // markers without a length
    if (pos_ + 2 > d_.size()) break;
    size_t len = static_cast<size_t>(u16(d_.data() + pos_));
    if (len < 2 || pos_ + len > d_.size()) break;  // truncated segment
    const uint8_t* s = d_.data() + pos_ + 2;
    size_t n = len - 2;
    pos_ += len;
    switch (m) {
      case 0xE0:  // APP0 JFIF
        if (n >= 5 && std::memcmp(s, "JFIF\0", 5) == 0) jfif_ = true;
        break;
      case 0xE1:  // APP1 Exif
        if (!exifSeen_ && n >= 6 && std::memcmp(s, "Exif\0\0", 6) == 0) parseExif(s + 6, n - 6);
        break;
      case 0xE2:  // APP2 "ICC_PROFILE\0", sequence number, chunk count (ICC.1 Annex B.4)
        if (n > 14 && std::memcmp(s, "ICC_PROFILE\0", 12) == 0 && iccChunks_.size() < 256)
          iccChunks_.push_back({s[12], s[13], ByteSpan(s + 14, n - 14)});
        break;
      case 0xEE:  // APP14 Adobe: "Adobe", version, flags0, flags1, transform
        if (n >= 12 && std::memcmp(s, "Adobe", 5) == 0) {
          adobe_ = true;
          adobeTransform_ = s[11];
        }
        break;
      case 0xDB: {  // DQT, B.2.4.1
        size_t i = 0;
        while (i < n) {
          int pq = s[i] >> 4, tq = s[i] & 15;
          size_t need = 1 + (pq ? 128u : 64u);
          if (pq > 1 || tq > 3 || i + need > n) break;
          const uint8_t* q = s + i + 1;
          for (int k = 0; k < 64; ++k) {
            uint16_t v = pq ? static_cast<uint16_t>(u16(q + 2 * k)) : q[k];
            quant_[tq][kZigzag[k]] = v;
          }
          quantDefined_[tq] = true;
          i += need;
        }
        break;
      }
      case 0xC4: {  // DHT, B.2.4.2
        size_t i = 0;
        while (i + 17 <= n) {
          int tc = s[i] >> 4, th = s[i] & 15;
          if (tc > 1 || th > 3) break;
          int total = 0;
          for (int k = 0; k < 16; ++k) total += s[i + 1 + k];
          if (total > 256 || i + 17 + static_cast<size_t>(total) > n) break;
          (tc ? ac_ : dc_)[th].build(s + i + 1, s + i + 17, total);
          i += 17 + static_cast<size_t>(total);
        }
        break;
      }
      case 0xDD:  // DRI, B.2.4.4
        if (n >= 2) restartInterval_ = u16(s);
        break;
      case 0xC0: case 0xC1: case 0xC2:  // SOF0 baseline, SOF1 extended sequential, SOF2 progressive (Huffman)
        if (!haveFrame_ && !parseFrame(s, n, m)) return false;
        break;
      case 0xC3: case 0xC5: case 0xC6: case 0xC7: case 0xC9: case 0xCA: case 0xCB: case 0xCD: case 0xCE: case 0xCF:
        return false;  // lossless, hierarchical and arithmetic-coded processes are not supported
      case 0xDA:  // SOS
        if (!haveFrame_) return false;
        if (!scans) return true;
        if (scanCount_ >= kMaxScans) {  // ignore the rest of the file
          pos_ = d_.size();
          break;
        }
        parseScan(s, n);
        break;
      default: break;
    }
  }
  if (haveFrame_) {
    chooseColorSpace();
    info_.validRows = validRows_ >= 0 ? validRows_ : info_.height;
  }
  return haveFrame_;
}

// Exif 2.32 section 4.6.2 / TIFF 6.0 section 2: orientation (tag 0x0112) of IFD0.
void Decoder::parseExif(const uint8_t* s, size_t n) {
  exifSeen_ = true;
  if (n < 8) return;
  bool le = s[0] == 'I' && s[1] == 'I';
  if (!le && !(s[0] == 'M' && s[1] == 'M')) return;
  auto rd16 = [&](size_t o) { return le ? s[o] | (s[o + 1] << 8) : (s[o] << 8) | s[o + 1]; };
  auto rd32 = [&](size_t o) {
    return le ? static_cast<uint32_t>(s[o]) | (static_cast<uint32_t>(s[o + 1]) << 8) | (static_cast<uint32_t>(s[o + 2]) << 16) |
                    (static_cast<uint32_t>(s[o + 3]) << 24)
              : (static_cast<uint32_t>(s[o]) << 24) | (static_cast<uint32_t>(s[o + 1]) << 16) | (static_cast<uint32_t>(s[o + 2]) << 8) | s[o + 3];
  };
  if (rd16(2) != 42) return;
  size_t ifd = rd32(4);
  if (ifd > n || ifd + 2 > n) return;
  size_t count = static_cast<size_t>(rd16(ifd));
  for (size_t i = 0; i < count; ++i) {
    size_t e = ifd + 2 + i * 12;
    if (e + 12 > n) return;
    if (rd16(e) == 0x0112 && rd16(e + 2) == 3 && rd32(e + 4) >= 1) {
      int o = rd16(e + 8);
      if (o >= 1 && o <= 8) info_.orientation = o;
      return;
    }
  }
}

// B.2.2 frame header.
bool Decoder::parseFrame(const uint8_t* s, size_t n, int marker) {
  if (n < 6) return false;
  int precision = s[0], height = u16(s + 1), width = u16(s + 3), nc = s[5];
  if (precision != 8 || width < 1 || height < 1) return false;  // 12-bit is out of scope
  if (nc != 1 && nc != 3 && nc != 4) return false;
  if (n != 6 + 3 * static_cast<size_t>(nc)) return false;
  int64_t pixels = int64_t{width} * height;
  if (pixels > kMaxPixels || pixels > kMaxPixelsPerByte * static_cast<int64_t>(d_.size()) + 65536) return false;
  std::vector<Component> comps(static_cast<size_t>(nc));
  int hmax = 1, vmax = 1;
  for (int i = 0; i < nc; ++i) {
    Component& c = comps[static_cast<size_t>(i)];
    c.id = s[6 + 3 * i];
    c.h = s[7 + 3 * i] >> 4;
    c.v = s[7 + 3 * i] & 15;
    c.tq = s[8 + 3 * i];
    if (c.h < 1 || c.h > 4 || c.v < 1 || c.v > 4 || c.tq > 3) return false;
    hmax = std::max(hmax, c.h);
    vmax = std::max(vmax, c.v);
  }
  for (const Component& c : comps)
    if (hmax % c.h != 0 || vmax % c.v != 0) return false;  // JERR_FRACT_SAMPLE_NOTIMPL: libjpeg (so Chrome) rejects these
  mcusX_ = ceilDiv(width, 8 * hmax);
  mcusY_ = ceilDiv(height, 8 * vmax);
  try {
    for (Component& c : comps) {
      c.widthBlocks = mcusX_ * c.h;
      c.heightBlocks = mcusY_ * c.v;
      c.width = ceilDiv(int64_t{width} * c.h, hmax);
      c.height = ceilDiv(int64_t{height} * c.v, vmax);
      c.coefs.assign(static_cast<size_t>(c.widthBlocks) * static_cast<size_t>(c.heightBlocks) * 64, 0);
    }
  } catch (const std::bad_alloc&) {
    return false;
  }
  comps_ = std::move(comps);
  hmax_ = hmax;
  vmax_ = vmax;
  info_.width = width;
  info_.height = height;
  info_.components = nc;
  info_.progressive = marker == 0xC2;
  haveFrame_ = true;
  return true;
}

Bytes Decoder::iccProfile() const {
  if (iccChunks_.empty()) return {};
  const int count = iccChunks_[0].count;
  std::array<const IccChunk*, 256> bySeq{};
  for (const IccChunk& c : iccChunks_) {
    if (c.count != count || c.seq < 1 || c.seq > count || bySeq[static_cast<size_t>(c.seq)]) return {};  // iccjpeg.c rejects these
    bySeq[static_cast<size_t>(c.seq)] = &c;
  }
  Bytes out;
  for (int i = 1; i <= count; ++i) {
    if (!bySeq[static_cast<size_t>(i)]) return {};  // missing chunk
    out.insert(out.end(), bySeq[static_cast<size_t>(i)]->data.begin(), bySeq[static_cast<size_t>(i)]->data.end());
  }
  return out;
}

// Chooses the output color space the way libjpeg's default_decompress_parms does (jdapimin.c).
void Decoder::chooseColorSpace() {
  switch (info_.components) {
    case 1: info_.colorSpace = ColorSpace::Gray; break;
    case 3:
      if (jfif_) info_.colorSpace = ColorSpace::YCbCr;
      else if (adobe_) info_.colorSpace = adobeTransform_ == 0 ? ColorSpace::RGB : ColorSpace::YCbCr;
      else if (comps_[0].id == 'R' && comps_[1].id == 'G' && comps_[2].id == 'B') info_.colorSpace = ColorSpace::RGB;
      else info_.colorSpace = ColorSpace::YCbCr;
      break;
    default:
      info_.colorSpace = adobe_ && adobeTransform_ == 0 ? ColorSpace::CMYK : adobe_ ? ColorSpace::YCCK : ColorSpace::CMYK;
      break;
  }
}

// B.2.3 scan header; entropy-coded data follows at pos_.
bool Decoder::parseScan(const uint8_t* s, size_t n) {
  if (n < 1) return false;
  int ns = s[0];
  if (ns < 1 || ns > 4 || n != 1 + 2 * static_cast<size_t>(ns) + 3) return false;
  Component* sc[4] = {};
  for (int i = 0; i < ns; ++i) {
    Component* found = nullptr;
    for (Component& c : comps_)
      if (c.id == s[1 + 2 * i]) { found = &c; break; }
    for (int j = 0; j < i; ++j)
      if (sc[j] == found) found = nullptr;  // a component may appear once per scan
    if (!found) return false;
    found->dcTable = s[2 + 2 * i] >> 4;
    found->acTable = s[2 + 2 * i] & 15;
    if (found->dcTable > 3 || found->acTable > 3) return false;
    sc[i] = found;
  }
  int ss = s[1 + 2 * ns], se = s[2 + 2 * ns], ah = s[3 + 2 * ns] >> 4, al = s[3 + 2 * ns] & 15;
  if (!info_.progressive) {
    ss = 0, se = 63, ah = 0, al = 0;
  } else if (ss > se || se > 63 || al > 13 || (ss == 0 && se != 0) || (ss > 0 && ns != 1)) {
    return false;  // G.1.1.1.1 / libjpeg validate_script: bad progression
  }
  if (ns > 1) {
    int blocks = 0;
    for (int i = 0; i < ns; ++i) blocks += sc[i]->h * sc[i]->v;
    if (blocks > 10) return false;  // B.2.3: at most 10 data units per MCU
  }
  bool needDc = !info_.progressive || (ss == 0 && ah == 0), needAc = !info_.progressive || ss > 0;
  for (int i = 0; i < ns; ++i) {
    Component& c = *sc[i];
    if (!c.quantLatched) {
      if (!quantDefined_[c.tq]) return false;
      c.quant = quant_[c.tq];
      c.quantLatched = true;
    }
    for (int pass = 0; pass < 2; ++pass) {
      bool ac = pass == 1;
      if (ac ? !needAc : !needDc) continue;
      HuffTable& t = (ac ? ac_ : dc_)[ac ? c.acTable : c.dcTable];
      if (t.defined) continue;
      int idx = ac ? c.acTable : c.dcTable;
      if (idx > 1) return false;
      const HuffSpec& spec = stdHuffSpec(ac, idx == 1);  // motion-JPEG streams without DHT
      t.build(spec.counts, spec.symbols, spec.count);
    }
  }
  ++scanCount_;
  decodeScan(sc, ns, ss, se, ah, al);
  return true;
}

// jpeg_resync_to_restart (jdmarker.c): called when the marker found at a restart boundary is not the expected RSTn.
// Returns false when the data ended while searching.
bool Decoder::resync(BitReader& br, int desired) {
  int m = br.marker();
  for (;;) {
    int action;
    if (m < 0xC0) {
      action = 2;  // not a valid marker
    } else if (m < 0xD0 || m > 0xD7) {
      action = 3;  // a valid non-restart marker (an early end of the scan): leave it for the parser
    } else if (m == 0xD0 + ((desired + 1) & 7) || m == 0xD0 + ((desired + 2) & 7)) {
      action = 3;  // one of the next two restarts: this interval is lost, the entropy decoder sees an empty segment
    } else if (m == 0xD0 + ((desired - 1) & 7) || m == 0xD0 + ((desired - 2) & 7)) {
      action = 2;  // a stale earlier restart: advance
    } else {
      action = 1;  // the expected one (its number was damaged) or too far away: accept it
    }
    if (action == 1) {
      br.clearMarker();
      return true;
    }
    if (action == 3) return true;
    br.clearMarker();
    if (!br.nextMarker()) return false;
    m = br.marker();
  }
}

// Restart handling, B.2.5 / libjpeg process_restart + read_restart_marker. Returns false when the data ended
// (the decoder is suspended).
bool Decoder::restart(BitReader& br, int& nextRst) {
  br.discardBits();
  if (!br.markerPending() && !br.nextMarker()) return false;
  if (br.marker() == 0xD0 + nextRst) br.clearMarker();
  else if (!resync(br, nextRst)) return false;
  nextRst = (nextRst + 1) & 7;
  if (!br.markerPending()) br.insufficient = false;  // a pending marker keeps the interval empty
  return true;
}

// Whether the upsampler needs the rows of the next iMCU row (the vertical triangle filters of jdsample.c); Chrome then
// withholds the last row group of every iMCU row until the next one has been decoded.
bool Decoder::needsContextRows() const {
  for (const Component& c : comps_) {
    if (hmax_ == 2 * c.h && vmax_ == 2 * c.v && c.width > 2) return true;  // h2v2_fancy_upsample
    if (c.h == hmax_ && vmax_ == 2 * c.v) return true;                      // h1v2_fancy_upsample
  }
  return false;
}

void Decoder::decodeScan(Component* comps[4], int ns, int ss, int se, int ah, int al) {
  BitReader br(d_.data() + pos_, d_.data() + d_.size());
  for (int i = 0; i < ns; ++i) comps[i]->pred = 0;
  int eobrun = 0, nextRst = 0;
  int64_t total, perRow;
  if (ns == 1) {  // non-interleaved: one block per MCU, raster order over the component's own blocks (A.2.2)
    perRow = ceilDiv(comps[0]->width, 8);
    total = perRow * ceilDiv(comps[0]->height, 8);
  } else {
    perRow = mcusX_;
    total = int64_t{mcusX_} * mcusY_;
  }
  int64_t mcu = 0;
  for (; mcu < total; ++mcu) {
    if (restartInterval_ > 0 && mcu > 0 && mcu % restartInterval_ == 0) {
      if (!restart(br, nextRst)) break;
      for (int i = 0; i < ns; ++i) comps[i]->pred = 0;
      eobrun = 0;
    }
    if (br.insufficient) {  // the rest of this restart interval stays zero (mid-gray when sequential)
      if (restartInterval_ == 0) {
        mcu = total;
        break;
      }
      continue;
    }
    int x = static_cast<int>(mcu % perRow), y = static_cast<int>(mcu / perRow);
    if (ns == 1) {
      Component& c = *comps[0];
      decodeBlock(br, c, &c.coefs[(static_cast<size_t>(y) * static_cast<size_t>(c.widthBlocks) + static_cast<size_t>(x)) * 64], ss, se, ah, al, eobrun);
    } else {
      for (int i = 0; i < ns && !br.suspended; ++i) {
        Component& c = *comps[i];
        for (int v = 0; v < c.v && !br.suspended; ++v)
          for (int h = 0; h < c.h && !br.suspended; ++h) {
            size_t b = static_cast<size_t>(y * c.v + v) * static_cast<size_t>(c.widthBlocks) + static_cast<size_t>(x * c.h + h);
            decodeBlock(br, c, &c.coefs[b * 64], ss, se, ah, al, eobrun);
          }
      }
    }
    if (br.suspended) break;  // the MCU in progress is dropped, like libjpeg's suspension
  }
  if (br.suspended && scanCount_ == 1) {
    if (!info_.progressive && ns == info_.components) {
      // A single-scan sequential file cut short: only complete iMCU rows reach the screen.
      int64_t rowsDone = (ns == 1 ? mcu / perRow / vmax_ : mcu / perRow);
      int64_t rows = rowsDone >= mcusY_ ? info_.height : rowsDone * 8 * vmax_ - (rowsDone > 0 && needsContextRows() ? vmax_ : 0);
      validRows_ = static_cast<int>(std::clamp<int64_t>(rows, 0, info_.height));
    } else {
      validRows_ = 0;  // Chrome shows a multi-scan file only once its first scan is complete
    }
  }
  pos_ = static_cast<size_t>(br.resumePosition() - d_.data());
}

// One block. Sequential: F.2.2 (DC difference + AC run/size). Progressive: G.1.2 (the four scan kinds;
// the refinement pass follows libjpeg's decode_mcu_AC_refine).
void Decoder::decodeBlock(BitReader& br, Component& c, int16_t* blk, int ss, int se, int ah, int al, int& eobrun) {
  auto dcDiff = [&]() {
    int t = br.decode(dc_[c.dcTable]);
    if (t > 15) t = 15;
    return t ? extend(static_cast<int>(br.get(t)), t) : 0;
  };
  // DC prediction stays within 16 bits (libjpeg stores JCOEF); only corrupt streams get near it.
  auto predict = [&]() {
    c.pred = std::clamp(c.pred + dcDiff(), -32768, 32767);
    return c.pred;
  };
  if (!info_.progressive) {
    blk[0] = static_cast<int16_t>(predict());
    const HuffTable& ac = ac_[c.acTable];
    for (int k = 1; k < 64 && !br.suspended;) {
      int rs = br.decode(ac), r = rs >> 4, s = rs & 15;
      if (br.suspended) return;
      if (s) {
        k += r;
        blk[kZigzag[k]] = static_cast<int16_t>(extend(static_cast<int>(br.get(s)), s));
        ++k;
      } else if (r == 15) {
        k += 16;  // ZRL
      } else {
        break;  // EOB
      }
    }
    return;
  }
  if (ss == 0) {
    if (ah == 0) {  // DC first scan
      int dc = predict();
      if (!br.suspended) blk[0] = static_cast<int16_t>(dc * (1 << al));
    } else if (br.bit() && !br.suspended) {  // DC refinement: one bit per block
      blk[0] = static_cast<int16_t>(blk[0] | (1 << al));
    }
    return;
  }
  const HuffTable& ac = ac_[c.acTable];
  if (ah == 0) {  // AC first scan, G.1.2.2: run/size symbols and EOBn runs
    if (eobrun > 0) {
      --eobrun;
      return;
    }
    for (int k = ss; k <= se; ++k) {
      int rs = br.decode(ac), r = rs >> 4, s = rs & 15;
      if (br.suspended) return;
      if (s) {
        k += r;
        int v = extend(static_cast<int>(br.get(s)), s) * (1 << al);
        if (br.suspended) return;
        blk[kZigzag[k]] = static_cast<int16_t>(v);
      } else if (r == 15) {
        k += 15;
      } else {
        eobrun = 1 << r;
        if (r) eobrun += static_cast<int>(br.get(r));
        if (br.suspended) return;
        --eobrun;
        break;
      }
    }
    return;
  }
  // AC refinement, G.1.2.3: correction bits for already-nonzero coefficients interleaved with new +-1 values.
  const int p1 = 1 << al, m1 = -(1 << al);
  auto correct = [&](int16_t& v) {
    uint32_t b = br.bit();
    if (!br.suspended && b && (v & p1) == 0) v = static_cast<int16_t>(v >= 0 ? v + p1 : v + m1);
  };
  int k = ss;
  if (eobrun == 0) {
    for (; k <= se; ++k) {
      int rs = br.decode(ac), r = rs >> 4, s = rs & 15, newVal = 0;
      if (br.suspended) return;
      if (s) {
        newVal = br.bit() ? p1 : m1;
        if (br.suspended) return;
      } else if (r != 15) {
        eobrun = 1 << r;
        if (r) eobrun += static_cast<int>(br.get(r));
        if (br.suspended) return;
        break;  // end of band: the EOB run below handles this block's remaining coefficients
      }
      do {  // skip r zero-history coefficients, correcting the nonzero ones passed over
        int16_t& v = blk[kZigzag[k]];
        if (v != 0) {
          correct(v);
        } else if (--r < 0) {
          break;
        }
        ++k;
      } while (k <= se);
      if (newVal) blk[kZigzag[k]] = static_cast<int16_t>(newVal);
    }
  }
  if (eobrun > 0) {
    for (; k <= se; ++k) {
      int16_t& v = blk[kZigzag[k]];
      if (v != 0) correct(v);
    }
    --eobrun;
  }
}

}  // namespace web::codec::jpeg
