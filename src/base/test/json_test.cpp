#include "base/base64.h"
#include "base/event_loop.h"
#include "base/json.h"
#include "base/ref_counted.h"
#include "framework/test.h"

using namespace web;

TEST(Json, ParseAndSerialize) {
  std::string err;
  auto v = JsonValue::parse(R"({"a": [1, 2.5, "x\u00e9\ud83d\ude00", true, null], "b": {"c": -3e2}})", &err);
  ASSERT_TRUE(v.has_value()) << err;
  EXPECT_TRUE(v->isObject());
  EXPECT_EQ(v->get("a").size(), 5u);
  EXPECT_EQ(v->get("a")[1].asNumber(), 2.5);
  EXPECT_EQ(v->get("a")[2].asString(), std::string("x\xC3\xA9\xF0\x9F\x98\x80"));
  EXPECT_TRUE(v->get("a")[3].asBool());
  EXPECT_TRUE(v->get("a")[4].isNull());
  EXPECT_EQ(v->get("b").get("c").asNumber(), -300.0);
  EXPECT_EQ(v->serialize(), std::string("{\"a\":[1,2.5,\"x\xC3\xA9\xF0\x9F\x98\x80\",true,null],\"b\":{\"c\":-300}}"));
  auto again = JsonValue::parse(v->serialize(2));
  ASSERT_TRUE(again.has_value());
  EXPECT_TRUE(*again == *v);
}

TEST(Json, Errors) {
  std::string err;
  EXPECT_FALSE(JsonValue::parse("{", &err).has_value());
  EXPECT_FALSE(err.empty());
  EXPECT_FALSE(JsonValue::parse("[1,]", &err).has_value());
  EXPECT_FALSE(JsonValue::parse("01", &err).has_value());
  EXPECT_FALSE(JsonValue::parse("\"\\x\"", &err).has_value());
  EXPECT_FALSE(JsonValue::parse("nul", &err).has_value());
  EXPECT_TRUE(JsonValue::parse("\xEF\xBB\xBF[]", &err).has_value());
}

TEST(Json, Builders) {
  JsonValue o = JsonValue::object();
  o.set("x", 1);
  o.set("y", "two");
  o.set("x", 3);
  EXPECT_EQ(o.size(), 2u);
  EXPECT_EQ(o.get("x").asInt(), 3);
  JsonValue a = JsonValue::array();
  a.push(1);
  a.push(JsonValue());
  EXPECT_EQ(a.serialize(), std::string("[1,null]"));
  EXPECT_EQ(jsonQuote("a\"b\n\x01"), std::string("\"a\\\"b\\n\\u0001\""));
}

TEST(Base64, EncodeDecode) {
  Bytes data = {'h', 'e', 'l', 'l', 'o'};
  EXPECT_EQ(base64Encode(data), std::string("aGVsbG8="));
  auto back = base64Decode("aGVsbG8=");
  ASSERT_TRUE(back.has_value());
  EXPECT_TRUE(*back == data);
  auto forgiving = forgivingBase64Decode(" aGVs bG8 ");
  ASSERT_TRUE(forgiving.has_value());
  EXPECT_TRUE(*forgiving == data);
  EXPECT_FALSE(forgivingBase64Decode("a").has_value());
  EXPECT_FALSE(forgivingBase64Decode("a$==").has_value());
}

namespace {
struct Thing : RefCounted<Thing> {
  static int live;
  Thing() { ++live; }
  ~Thing() override { --live; }
  WeakPtrFactory<Thing> weak{this};
};
int Thing::live = 0;
}  // namespace

TEST(RefCounted, Lifetime) {
  WeakPtr<Thing> weak;
  {
    RefPtr<Thing> a = makeRef<Thing>();
    EXPECT_EQ(Thing::live, 1);
    RefPtr<Thing> b = a;
    EXPECT_EQ(a->refCount(), 2u);
    weak = a->weak.getWeakPtr();
    EXPECT_TRUE(weak);
    b = nullptr;
    EXPECT_TRUE(a->hasOneRef());
  }
  EXPECT_EQ(Thing::live, 0);
  EXPECT_FALSE(weak);
}

TEST(EventLoop, TasksTimersAndMicrotasks) {
  EventLoop loop;
  loop.setVirtualTime(true);
  std::vector<int> order;
  loop.postTask(TaskSource::DOMManipulation, [&] {
    order.push_back(1);
    loop.queueMicrotask([&] { order.push_back(2); });
  });
  loop.postDelayedTask(TaskSource::Timer, 0.5, [&] { order.push_back(4); });
  loop.postTask(TaskSource::Timer, [&] { order.push_back(3); });
  EXPECT_TRUE(loop.runUntilIdle(10));
  ASSERT_EQ(order.size(), 4u);
  EXPECT_EQ(order[0], 1);
  EXPECT_EQ(order[1], 2);
  EXPECT_EQ(order[2], 3);
  EXPECT_EQ(order[3], 4);
  EXPECT_FALSE(loop.hasPendingWork());

  int ticks = 0;
  TimerId id = loop.postRepeatingTask(TaskSource::Timer, 0.1, [&] {
    if (++ticks == 3) loop.cancelTimer(id);
  });
  EXPECT_TRUE(loop.runUntilIdle(10));
  EXPECT_EQ(ticks, 3);
}
