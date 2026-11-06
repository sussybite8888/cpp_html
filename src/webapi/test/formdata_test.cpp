// FormData and the multipart / urlencoded encoders (XHR §4.3, HTML §4.10.21.7-8).
#include "dom/document.h"
#include "framework/test.h"
#include "html/elements/forms/html_form_element.h"
#include "webapi/formdata/form_data.h"

using namespace web;
using namespace web::webapi;

namespace {
std::string str(const Bytes& b) { return std::string(b.begin(), b.end()); }
}  // namespace

TEST(FormData, EntryListOperations) {
  auto fd = FormData::create();
  fd->append("a", "1");
  fd->append("b", "2");
  fd->append("a", "3");
  EXPECT_EQ(std::get<String>(*fd->get("a")), String("1"));
  EXPECT_EQ(fd->getAll("a").size(), 2u);
  EXPECT_FALSE(fd->get("zz").has_value());
  fd->set("a", "X");
  EXPECT_EQ(fd->pairCount(), 2u);
  EXPECT_EQ(fd->pairAt(0).first, String("a"));
  EXPECT_EQ(std::get<String>(fd->pairAt(0).second), String("X"));
  fd->set("new", "N");
  EXPECT_EQ(fd->pairAt(2).first, String("new"));
  fd->remove("b");
  EXPECT_FALSE(fd->has("b"));
}

TEST(FormData, BlobsBecomeFiles) {
  auto fd = FormData::create();
  auto blob = Blob::create({String("hello")}, {String("text/x")});
  fd->append("f", *blob, std::nullopt);
  auto f = std::get<RefPtr<File>>(*fd->get("f"));
  EXPECT_EQ(f->name(), String("blob"));
  EXPECT_EQ(f->type(), String("text/x"));
  fd->append("g", *blob, String("n.txt"));
  EXPECT_EQ(std::get<RefPtr<File>>(*fd->get("g"))->name(), String("n.txt"));
  auto file = File::create(SharedBuffer::create(Bytes{1}), "orig", "a/b", 5);
  fd->append("h", *file, std::nullopt);
  EXPECT_TRUE(std::get<RefPtr<File>>(*fd->get("h")).get() == file.get());
  fd->append("i", *file, String("renamed"));
  auto copy = std::get<RefPtr<File>>(*fd->get("i"));
  EXPECT_TRUE(copy.get() != file.get());
  EXPECT_EQ(copy->lastModified(), 5);
}

TEST(FormData, MultipartEncoding) {
  auto fd = FormData::create();
  fd->append("a\"b\n", "v1\nv2");
  fd->append("f", *File::create(SharedBuffer::create(Bytes{'x', 'y'}), "n\".txt", "text/plain", 0), std::nullopt);
  fd->append("e", *File::create(SharedBuffer::create(Bytes()), "", "", 0), std::nullopt);
  std::string contentType;
  Bytes body = encodeMultipart(fd->entries(), contentType, "BOUND");
  EXPECT_EQ(contentType, std::string("multipart/form-data; boundary=BOUND"));
  EXPECT_EQ(str(body),
            "--BOUND\r\nContent-Disposition: form-data; name=\"a%22b%0D%0A\"\r\n\r\nv1\r\nv2\r\n"
            "--BOUND\r\nContent-Disposition: form-data; name=\"f\"; filename=\"n%22.txt\"\r\nContent-Type: text/plain\r\n\r\nxy\r\n"
            "--BOUND\r\nContent-Disposition: form-data; name=\"e\"; filename=\"\"\r\nContent-Type: application/octet-stream\r\n\r\n\r\n"
            "--BOUND--\r\n");
  std::string generated;
  encodeMultipart({}, generated);
  EXPECT_TRUE(generated.rfind("multipart/form-data; boundary=----WebKitFormBoundary", 0) == 0);
  EXPECT_EQ(generated.size(), std::string("multipart/form-data; boundary=----WebKitFormBoundary").size() + 16);
}

TEST(FormData, UrlEncoding) {
  auto fd = FormData::create();
  fd->append("q", "a b&c=d\n");
  fd->append("f", *File::create(SharedBuffer::create(Bytes{1}), "n.txt", "", 0), std::nullopt);
  fd->append(String(StringView(u"é")), String(StringView(u"\U0001F600")));
  EXPECT_EQ(encodeUrlEncoded(fd->entries()), std::string("q=a+b%26c%3Dd%0D%0A&f=n.txt&%C3%A9=%F0%9F%98%80"));
}

TEST(FormData, FormDataBridgeIsInstalled) {
  const html::FormDataBridge& bridge = html::formDataBridge();
  ASSERT_TRUE(bridge.create != nullptr);
  ASSERT_TRUE(bridge.read != nullptr);
  html::FormDataEntry text, file;
  text.name = "t";
  text.value = "v";
  file.name = "f";
  file.isFile = true;
  file.fileName = "x.bin";
  WrappableRef ref = bridge.create({text, file});
  ASSERT_TRUE(ref.object != nullptr);
  auto* data = dynamic_cast<FormData*>(ref.object);
  ASSERT_TRUE(data != nullptr);
  EXPECT_EQ(std::get<RefPtr<File>>(*data->get("f"))->name(), String("x.bin"));
  data->set("t", "changed");
  std::vector<html::FormDataEntry> back = bridge.read(*ref.object);
  ASSERT_EQ(back.size(), 2u);
  EXPECT_EQ(back[0].value, String("changed"));
  EXPECT_TRUE(back[1].isFile);
  EXPECT_EQ(back[1].fileName, String("x.bin"));
  EXPECT_EQ(back[1].fileType, String("application/octet-stream"));
}
