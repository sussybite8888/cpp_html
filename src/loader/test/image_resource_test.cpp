// Tests for loader::ImageResource, the SVG factory hook and ResourceFetcher::inFlightCount.
#include "base/base64.h"
#include "base/event_loop.h"
#include "codec/png.h"
#include "framework/test.h"
#include "gfx/canvas_ext.h"
#include "loader/image_resource.h"

using namespace web;
using namespace web::loader;

namespace {
Bytes makePng(int w, int h, gfx::Color color) {
  gfx::Bitmap bmp(w, h);
  bmp.fill(color);
  return codec::encodePng(bmp);
}

std::string pngDataUrl(const Bytes& png) { return "data:image/png;base64," + base64Encode(png); }

struct Recorder : ImageResourceObserver {
  int changed = 0, finished = 0, failed = 0;
  void imageChanged(ImageResource&) override { ++changed; }
  void imageNotifyFinished(ImageResource&) override { ++finished; }
  void imageLoadFailed(ImageResource&) override { ++failed; }
};

class FakeSVGImage : public gfx::Image {
 public:
  gfx::IntrinsicSize intrinsicSize() const override {
    gfx::IntrinsicSize s;
    s.width = 30;
    s.height = 20;
    s.aspectRatio = 1.5f;
    return s;
  }
  void draw(gfx::ExtCanvas&, const gfx::Rect&, const gfx::Rect&, bool, double) const override {}
};
}  // namespace

TEST(ImageResource, CreateFromDataDecodesSynchronously) {
  Bytes png = makePng(6, 4, gfx::Color(0, 1, 0, 1));
  auto image = ImageResource::createFromData(png, "image/png", url::URL::parse(std::string_view("https://example.com/a.png")), 2);
  EXPECT_TRUE(image->isLoaded());
  ASSERT_OR_RETURN(image->image());
  auto size = image->intrinsicSize();
  ASSERT_OR_RETURN(size.width && size.height);
  EXPECT_NEAR(*size.width, 3, 1e-4);  // 6 px at density 2 -> 3 CSS px
  EXPECT_NEAR(*size.height, 2, 1e-4);
  auto* bitmap = static_cast<gfx::BitmapImage*>(image->image().get());
  EXPECT_NEAR(bitmap->density, 2, 1e-6);
}

TEST(ImageResource, GarbageFailsWithDecodingError) {
  Bytes junk = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
  auto image = ImageResource::createFromData(junk, "image/png", url::URL(), 1);
  EXPECT_TRUE(image->hasFailed());
  EXPECT_EQ(static_cast<int>(image->error()), static_cast<int>(LoadError::DecodingError));
  EXPECT_FALSE(image->image());
}

TEST(ImageResource, FetchDeliversObserverEventsAndHeaderSize) {
  EventLoop loop;
  ResourceFetcher fetcher(loop);
  ResourceRequest req;
  req.url = url::URL::parse(pngDataUrl(makePng(9, 7, gfx::Color(1, 0, 0, 1))));
  EXPECT_EQ(fetcher.inFlightCount(), 0u);
  auto image = ImageResource::fetch(fetcher, req);
  Recorder rec;
  image->addObserver(&rec);
  image->addObserver(&rec);  // duplicate registration is ignored
  EXPECT_EQ(image->observerCount(), 1u);
  EXPECT_TRUE(image->isLoading());
  EXPECT_EQ(fetcher.inFlightCount(), 1u);
  EXPECT_FALSE(fetcher.isIdle());
  loop.runUntilIdle(1);
  EXPECT_EQ(fetcher.inFlightCount(), 0u);
  EXPECT_TRUE(fetcher.isIdle());
  EXPECT_TRUE(image->isLoaded());
  EXPECT_GE(rec.changed, 1);  // header parsed before the decode finished
  EXPECT_EQ(rec.finished, 1);
  EXPECT_EQ(rec.failed, 0);
  ASSERT_OR_RETURN(image->hasIntrinsicSize());
  EXPECT_NEAR(*image->intrinsicSize().width, 9, 1e-4);
  EXPECT_NEAR(*image->intrinsicSize().height, 7, 1e-4);
  EXPECT_EQ(static_cast<int>(image->resource()->request().type), static_cast<int>(ResourceType::Image));
  image->removeObserver(&rec);
  EXPECT_EQ(image->observerCount(), 0u);
}

TEST(ImageResource, MissingFileReportsFailureToObservers) {
  EventLoop loop;
  ResourceFetcher fetcher(loop);
  ResourceRequest req;
  req.url = url::URL::parse(std::string_view("file:///nonexistent/zzz.png"));
  auto image = ImageResource::fetch(fetcher, req);
  Recorder rec;
  image->addObserver(&rec);
  loop.runUntilIdle(1);
  EXPECT_TRUE(image->hasFailed());
  EXPECT_EQ(static_cast<int>(image->error()), static_cast<int>(LoadError::NotFound));
  EXPECT_EQ(rec.failed, 1);
  EXPECT_EQ(rec.finished, 0);
}

TEST(ImageResource, SvgGoesThroughTheInstalledFactory) {
  // Without a factory SVG data cannot be decoded.
  setSVGImageFactory(nullptr);
  EXPECT_FALSE(hasSVGImageFactory());
  std::string svg = "<svg xmlns='http://www.w3.org/2000/svg' width='30' height='20'/>";
  ByteSpan data(reinterpret_cast<const uint8_t*>(svg.data()), svg.size());
  auto none = ImageResource::createFromData(data, "image/svg+xml", url::URL(), 1);
  EXPECT_TRUE(none->hasFailed());

  int calls = 0;
  setSVGImageFactory([&](ByteSpan bytes, const url::URL&) -> RefPtr<gfx::Image> {
    ++calls;
    return bytes.empty() ? nullptr : RefPtr<gfx::Image>(new FakeSVGImage());
  });
  EXPECT_TRUE(hasSVGImageFactory());
  auto image = ImageResource::createFromData(data, "image/svg+xml", url::URL(), 1);
  EXPECT_TRUE(image->isLoaded());
  EXPECT_EQ(calls, 1);
  ASSERT_OR_RETURN(image->intrinsicSize().aspectRatio);
  EXPECT_NEAR(*image->intrinsicSize().aspectRatio, 1.5f, 1e-5);

  // Through the fetcher: a data: SVG.
  EventLoop loop;
  ResourceFetcher fetcher(loop);
  ResourceRequest req;
  req.url = url::URL::parse(std::string_view("data:image/svg+xml,%3Csvg%20width%3D%2230%22%2F%3E"));
  auto fetched = ImageResource::fetch(fetcher, req);
  loop.runUntilIdle(1);
  EXPECT_TRUE(fetched->isLoaded());
  EXPECT_EQ(calls, 2);
  setSVGImageFactory(nullptr);
}

TEST(ImageResource, CancelStopsDelivery) {
  EventLoop loop;
  ResourceFetcher fetcher(loop);
  ResourceRequest req;
  req.url = url::URL::parse(pngDataUrl(makePng(2, 2, gfx::Color(0, 0, 1, 1))));
  auto image = ImageResource::fetch(fetcher, req);
  Recorder rec;
  image->addObserver(&rec);
  image->cancel();
  EXPECT_EQ(fetcher.inFlightCount(), 0u);  // a cancelled load never holds virtual time (browser::Page's pauser)
  loop.runUntilIdle(1);
  EXPECT_EQ(fetcher.inFlightCount(), 0u);
  EXPECT_TRUE(image->hasFailed());
  EXPECT_EQ(static_cast<int>(image->error()), static_cast<int>(LoadError::Cancelled));
  EXPECT_EQ(rec.finished, 0);
  EXPECT_EQ(rec.failed, 0);
}

TEST(ImageResource, CancelOfOneSharerKeepsTheTransferForTheOther) {
  EventLoop loop;
  ResourceFetcher fetcher(loop);
  ResourceRequest req;
  req.url = url::URL::parse(pngDataUrl(makePng(3, 3, gfx::Color(1, 1, 0, 1))));
  auto a = ImageResource::fetch(fetcher, req);
  auto b = ImageResource::fetch(fetcher, req);
  EXPECT_TRUE(a->resource().get() == b->resource().get());
  Recorder rec;
  b->addObserver(&rec);
  a->cancel();
  EXPECT_EQ(fetcher.inFlightCount(), 1u);
  loop.runUntilIdle(1);
  EXPECT_TRUE(b->isLoaded());
  EXPECT_EQ(rec.finished, 1);
  EXPECT_TRUE(a->hasFailed());
  EXPECT_FALSE(b->isAnimated());
  EXPECT_EQ(b->frameCount(), 1u);
  EXPECT_TRUE(b->frameAt(0));
}

TEST(ImageResource, NonImageBytesFailWithDecodingError) {
  EventLoop loop;
  ResourceFetcher fetcher(loop);
  ResourceRequest req;
  req.url = url::URL::parse(std::string_view("data:text/html,%3Cp%3Ehi"));
  auto image = ImageResource::fetch(fetcher, req);
  Recorder rec;
  image->addObserver(&rec);
  loop.runUntilIdle(1);
  EXPECT_TRUE(image->hasFailed());
  EXPECT_EQ(static_cast<int>(image->error()), static_cast<int>(LoadError::DecodingError));
  EXPECT_EQ(rec.failed, 1);
  EXPECT_EQ(image->frameCount(), 0u);
}
