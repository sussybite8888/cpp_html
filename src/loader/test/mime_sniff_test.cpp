// MIME Sniffing tests: every pattern row of §6-§8 plus the parsing algorithms (§4) and the computed-type rules (§7).
#include "framework/test.h"
#include "loader/resource_loader.h"

using namespace web;
using namespace web::loader;
using namespace std::literals;

namespace {
ByteSpan B(std::string_view s) { return asBytes(s); }
url::URL U(std::string_view s) { return url::URL::parse(s); }
std::string sniff(std::string_view data, const std::string& ct = "", bool nosniff = false, std::string_view url = "https://e.com/x") {
  return sniffMimeType(B(data), ct, U(url), nosniff);
}
}  // namespace

TEST(MimeParse, Basics) {
  auto m = parseMimeType(" Text/HTML ; Charset=\"UTF-8\" ; a=b ;; c=\"x\\\"y\" ");
  ASSERT_OR_RETURN(m);
  EXPECT_EQ(m->essence(), std::string("text/html"));
  EXPECT_EQ(*m->parameter("charset"), std::string("UTF-8"));
  EXPECT_EQ(*m->parameter("a"), std::string("b"));
  EXPECT_EQ(*m->parameter("c"), std::string("x\"y"));
  EXPECT_FALSE(parseMimeType("text"));
  EXPECT_FALSE(parseMimeType("/html"));
  EXPECT_FALSE(parseMimeType("text/"));
  EXPECT_FALSE(parseMimeType("te xt/html"));
  EXPECT_FALSE(parseMimeType(""));
  // First duplicate parameter wins; invalid values are dropped.
  auto d = parseMimeType("a/b;x=1;x=2;y=\x01");
  ASSERT_OR_RETURN(d);
  EXPECT_EQ(*d->parameter("x"), std::string("1"));
  EXPECT_FALSE(d->parameter("y"));
}

TEST(MimeParse, ExtractAndContentType) {
  std::string essence, charset;
  parseContentType("text/html;charset=gbk, text/plain", essence, charset);
  EXPECT_EQ(essence, std::string("text/plain"));  // the essence changed: the charset is dropped
  EXPECT_EQ(charset, std::string(""));
  parseContentType("text/html;charset=gbk, text/html", essence, charset);
  EXPECT_EQ(charset, std::string("gbk"));
  parseContentType("text/html, */*", essence, charset);
  EXPECT_EQ(essence, std::string("text/html"));
  parseContentType("garbage", essence, charset);
  EXPECT_EQ(essence, std::string(""));
  parseContentType("text/html; charset=\"a,b\"", essence, charset);
  EXPECT_EQ(charset, std::string("a,b"));
}

TEST(MimeSniff, ImageRows) {
  EXPECT_EQ(sniffImageMimeType(B("\x00\x00\x01\x00"sv)), std::string("image/x-icon"));
  EXPECT_EQ(sniffImageMimeType(B("\x00\x00\x02\x00"sv)), std::string("image/x-icon"));
  EXPECT_EQ(sniffImageMimeType(B("BMxxxx")), std::string("image/bmp"));
  EXPECT_EQ(sniffImageMimeType(B("GIF87a")), std::string("image/gif"));
  EXPECT_EQ(sniffImageMimeType(B("GIF89a")), std::string("image/gif"));
  EXPECT_EQ(sniffImageMimeType(B("RIFF\x01\x02\x03\x04WEBPVP8 "sv)), std::string("image/webp"));
  EXPECT_EQ(sniffImageMimeType(B("\x89PNG\r\n\x1A\n"sv)), std::string("image/png"));
  EXPECT_EQ(sniffImageMimeType(B("\xFF\xD8\xFF\xE0"sv)), std::string("image/jpeg"));
  EXPECT_EQ(sniffImageMimeType(B("GIF88a")), std::string(""));
  EXPECT_EQ(sniffImageMimeType(B("RIFF\0\0\0\0WEBPVX"sv)), std::string(""));
  EXPECT_EQ(sniffImageMimeType(B("\x89PNG")), std::string(""));
  EXPECT_EQ(sniffImageMimeType({}), std::string(""));
}

TEST(MimeSniff, AudioVideoRows) {
  EXPECT_EQ(sniffAudioVideoMimeType(B("FORM\1\2\3\4AIFF"sv)), std::string("audio/aiff"));
  EXPECT_EQ(sniffAudioVideoMimeType(B("ID3\3\0"sv)), std::string("audio/mpeg"));
  EXPECT_EQ(sniffAudioVideoMimeType(B("OggS\0"sv)), std::string("application/ogg"));
  EXPECT_EQ(sniffAudioVideoMimeType(B("MThd\0\0\0\6"sv)), std::string("audio/midi"));
  EXPECT_EQ(sniffAudioVideoMimeType(B("RIFF\1\2\3\4AVI "sv)), std::string("video/avi"));
  EXPECT_EQ(sniffAudioVideoMimeType(B("RIFF\1\2\3\4WAVE"sv)), std::string("audio/wave"));
  // MP4: major brand, then compatible brands.
  EXPECT_EQ(sniffAudioVideoMimeType(B("\0\0\0\x14" "ftypmp42\0\0\0\0isom"sv)), std::string("video/mp4"));
  EXPECT_EQ(sniffAudioVideoMimeType(B("\0\0\0\x14" "ftypisom\0\0\0\0mp41"sv)), std::string("video/mp4"));
  EXPECT_EQ(sniffAudioVideoMimeType(B("\0\0\0\x14" "ftypisom\0\0\0\0avc1"sv)), std::string(""));
  EXPECT_EQ(sniffAudioVideoMimeType(B("\0\0\0\x15" "ftypmp42\0\0\0\0isom\0"sv)), std::string(""));  // size % 4
  // WebM: EBML header with DocType "webm".
  EXPECT_EQ(sniffAudioVideoMimeType(B("\x1A\x45\xDF\xA3\x9F\x42\x82\x84webm"sv)), std::string("video/webm"));
  EXPECT_EQ(sniffAudioVideoMimeType(B("\x1A\x45\xDF\xA3\x9F\x42\x82\x88matroska"sv)), std::string(""));
  // MP3 without ID3: two consecutive MPEG-1 layer 3 128 kbps 44.1 kHz frames (417 bytes each).
  std::string mp3(900, '\0');
  for (size_t at : {size_t{0}, size_t{417}}) {
    mp3[at] = '\xFF';
    mp3[at + 1] = '\xFB';
    mp3[at + 2] = '\x90';
  }
  EXPECT_EQ(sniffAudioVideoMimeType(B(mp3)), std::string("audio/mpeg"));
  mp3[417] = 0;
  EXPECT_EQ(sniffAudioVideoMimeType(B(mp3)), std::string(""));
}

TEST(MimeSniff, ArchiveAndFontRows) {
  EXPECT_EQ(sniffArchiveMimeType(B("\x1F\x8B\x08"sv)), std::string("application/x-gzip"));
  EXPECT_EQ(sniffArchiveMimeType(B("PK\x03\x04"sv)), std::string("application/zip"));
  EXPECT_EQ(sniffArchiveMimeType(B("Rar!\x1A\x07\x00"sv)), std::string("application/x-rar-compressed"));
  EXPECT_EQ(sniffArchiveMimeType(B("PK\x05\x06"sv)), std::string(""));
  EXPECT_EQ(sniffFontMimeType(B("\x00\x01\x00\x00"sv)), std::string("font/ttf"));
  EXPECT_EQ(sniffFontMimeType(B("OTTO")), std::string("font/otf"));
  EXPECT_EQ(sniffFontMimeType(B("ttcf")), std::string("font/collection"));
  EXPECT_EQ(sniffFontMimeType(B("wOFF")), std::string("font/woff"));
  EXPECT_EQ(sniffFontMimeType(B("wOF2")), std::string("font/woff2"));
  std::string eot(40, 'x');
  eot[34] = 'L';
  eot[35] = 'P';
  EXPECT_EQ(sniffFontMimeType(B(eot)), std::string("application/vnd.ms-fontobject"));
}

TEST(MimeSniff, TextOrBinary) {
  EXPECT_EQ(sniffTextOrBinaryMimeType(B("hello\n\t\r")), std::string("text/plain"));
  EXPECT_EQ(sniffTextOrBinaryMimeType(B("\xFE\xFF\0a"sv)), std::string("text/plain"));
  EXPECT_EQ(sniffTextOrBinaryMimeType(B("\xFF\xFE\0a"sv)), std::string("text/plain"));
  EXPECT_EQ(sniffTextOrBinaryMimeType(B("\xEF\xBB\xBF\0"sv)), std::string("text/plain"));
  for (int b : {0x00, 0x01, 0x08, 0x0B, 0x0E, 0x1A, 0x1C, 0x1F}) {
    std::string s = "ab";
    s += static_cast<char>(b);
    EXPECT_EQ(sniffTextOrBinaryMimeType(B(s)), std::string("application/octet-stream")) << b;
  }
  for (int b : {0x09, 0x0A, 0x0C, 0x0D, 0x1B, 0x20, 0x7F, 0x80}) {
    std::string s = "ab";
    s += static_cast<char>(b);
    EXPECT_EQ(sniffTextOrBinaryMimeType(B(s)), std::string("text/plain")) << b;
  }
}

TEST(MimeSniff, UnknownHtmlRows) {
  for (const char* tag : {"<!DOCTYPE HTML", "<HTML", "<HEAD", "<SCRIPT", "<IFRAME", "<H1", "<DIV", "<FONT", "<TABLE", "<A", "<STYLE",
                          "<TITLE", "<B", "<BODY", "<BR", "<P", "<!--"}) {
    std::string t = tag, lower = t;
    for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    EXPECT_EQ(sniffUnknownMimeType(B(t + ">"), true), std::string("text/html")) << t;
    EXPECT_EQ(sniffUnknownMimeType(B(" \t\r\n\f" + lower + " x"), true), std::string("text/html")) << lower;
    EXPECT_EQ(sniffUnknownMimeType(B(t + "x"), true), std::string("text/plain")) << t;  // no tag-terminating byte
    EXPECT_EQ(sniffUnknownMimeType(B(t + ">"), false), std::string("text/plain")) << t;  // scripting disabled
  }
  EXPECT_EQ(sniffUnknownMimeType(B("  <?xml version='1.0'?>"), true), std::string("text/xml"));
  EXPECT_EQ(sniffUnknownMimeType(B("<?xml"), false), std::string("text/plain"));
}

TEST(MimeSniff, UnknownOtherRows) {
  EXPECT_EQ(sniffUnknownMimeType(B("%PDF-1.7"), false), std::string("application/pdf"));
  EXPECT_EQ(sniffUnknownMimeType(B("%!PS-Adobe-3.0"), false), std::string("application/postscript"));
  EXPECT_EQ(sniffUnknownMimeType(B("\xFE\xFF\0<"sv), true), std::string("text/plain"));
  EXPECT_EQ(sniffUnknownMimeType(B("\xFF\xFE<\0"sv), true), std::string("text/plain"));
  EXPECT_EQ(sniffUnknownMimeType(B("\xEF\xBB\xBF<html>"), true), std::string("text/plain"));
  EXPECT_EQ(sniffUnknownMimeType(B("GIF89a"), true), std::string("image/gif"));
  EXPECT_EQ(sniffUnknownMimeType(B("ID3\3"), true), std::string("audio/mpeg"));
  EXPECT_EQ(sniffUnknownMimeType(B("PK\x03\x04"sv), true), std::string("application/zip"));
  EXPECT_EQ(sniffUnknownMimeType(B("\x01\x02\x03"sv), true), std::string("application/octet-stream"));
  EXPECT_EQ(sniffUnknownMimeType(B("plain words"), true), std::string("text/plain"));
  EXPECT_EQ(sniffUnknownMimeType({}, true), std::string("text/plain"));
}

TEST(MimeSniff, ComputedType) {
  // Unknown supplied types run the unknown algorithm (scripting follows !nosniff).
  for (const char* ct : {"", "unknown/unknown", "application/unknown", "*/*"}) EXPECT_EQ(sniff("<html>", ct), std::string("text/html")) << ct;
  EXPECT_EQ(sniff("<html>", "", true), std::string("text/plain"));
  // nosniff returns the supplied type untouched.
  EXPECT_EQ(sniff("GIF89a", "image/png", true), std::string("image/png"));
  // XML and HTML are never re-sniffed.
  EXPECT_EQ(sniff("GIF89a", "text/xml"), std::string("text/xml"));
  EXPECT_EQ(sniff("GIF89a", "image/svg+xml"), std::string("image/svg+xml"));
  EXPECT_EQ(sniff("GIF89a", "text/html"), std::string("text/html"));
  // Mislabeled images and media.
  EXPECT_EQ(sniff("GIF89a", "image/png"), std::string("image/gif"));
  EXPECT_EQ(sniff("not an image", "image/png"), std::string("image/png"));
  EXPECT_EQ(sniff("OggS\0"sv, "audio/mpeg"), std::string("application/ogg"));
  // The Apache bug: only these four exact headers trigger text-or-binary.
  EXPECT_EQ(sniff("\x01\x02"sv, "text/plain"), std::string("application/octet-stream"));
  EXPECT_EQ(sniff("\x01\x02"sv, "text/plain; charset=ISO-8859-1"), std::string("application/octet-stream"));
  EXPECT_EQ(sniff("\x01\x02"sv, "text/plain; charset=iso-8859-1"), std::string("application/octet-stream"));
  EXPECT_EQ(sniff("\x01\x02"sv, "text/plain; charset=UTF-8"), std::string("application/octet-stream"));
  EXPECT_EQ(sniff("\x01\x02"sv, "text/plain; charset=utf-8"), std::string("text/plain"));
  EXPECT_EQ(sniff("\x01\x02"sv, "application/javascript"), std::string("application/javascript"));
}

TEST(MimeSniff, FileExtensionFallback) {
  EXPECT_EQ(sniff("<p>", "", false, "file:///a/b.html"), std::string("text/html"));
  EXPECT_EQ(sniff("x", "", false, "file:///a/b.CSS"), std::string("text/css"));
  EXPECT_EQ(sniff("x", "", false, "file:///a/b.mjs"), std::string("text/javascript"));
  EXPECT_EQ(sniff("GIF89a", "", false, "file:///a/b.png"), std::string("image/gif"));  // mislabeled by extension
  EXPECT_EQ(sniff("<html>", "", false, "file:///a/noext"), std::string("text/html"));    // Chrome sniffs unknown files
  EXPECT_EQ(sniff("\x01"sv, "", false, "file:///a/b.zzz"), std::string("application/octet-stream"));
  EXPECT_EQ(mimeTypeForFileExtension("WOFF2"), std::string("font/woff2"));
  EXPECT_EQ(mimeTypeForFileExtension("nope"), std::string(""));
  EXPECT_EQ(sniff("x", "", false, "https://e.com/a.css"), std::string("text/plain"));  // http never uses the extension
}

TEST(MimeSniff, TypeGroups) {
  EXPECT_TRUE(isImageMimeType("image/png"));
  EXPECT_TRUE(isAudioOrVideoMimeType("application/ogg"));
  EXPECT_TRUE(isXMLMimeType("image/svg+xml"));
  EXPECT_TRUE(isXMLMimeType("text/xml"));
  EXPECT_FALSE(isXMLMimeType("text/html"));
  EXPECT_TRUE(isJavaScriptMimeType("text/javascript"));
  EXPECT_TRUE(isJavaScriptMimeType("application/x-javascript"));
  EXPECT_FALSE(isJavaScriptMimeType("text/plain"));
  EXPECT_TRUE(isJSONMimeType("application/ld+json"));
  EXPECT_TRUE(isFontMimeType("font/woff2"));
  EXPECT_TRUE(isZipBasedMimeType("application/epub+zip"));
}

TEST(MimeSniff, TruncationSweep) {
  // Untrusted input never crashes: every prefix of several signatures.
  std::string samples[] = {"\0\0\0\x14" "ftypmp42\0\0\0\0isom"s, "\x1A\x45\xDF\xA3\x9F\x42\x82\x84webm"s, "RIFF\1\2\3\4WEBPVP8 "s,
                           "\xFF\xFB\x90\0"s, "<!DOCTYPE HTML>"s, "\x1A\x45\xDF\xA3\x42\x82"s};
  for (const auto& s : samples)
    for (size_t n = 0; n <= s.size(); ++n) {
      sniffUnknownMimeType(B(std::string_view(s).substr(0, n)), true);
      sniffFontMimeType(B(std::string_view(s).substr(0, n)));
    }
  EXPECT_TRUE(true);
}
