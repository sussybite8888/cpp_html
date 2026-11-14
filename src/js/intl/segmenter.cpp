// Intl.Segmenter (ECMA-402 §18): grapheme, word and sentence segmentation
// through unicode/segmentation.h (UAX #29), %SegmentsPrototype%.containing
// (§18.5.2.1), the %SegmentIteratorPrototype% iterator (§18.6) and
// CreateSegmentDataObject (§18.7.1). Owner: js-intl.
#if CPP_HTML_ENABLE_JS

#include <algorithm>
#include <cmath>
#include <memory>

#include "js/intl/intl_internal.h"
#include "unicode/segmentation.h"

namespace web::js::intl {

namespace {

enum class Granularity : uint8_t { Grapheme, Word, Sentence };

struct SegmenterData final : Object {
  std::string locale;
  Granularity granularity = Granularity::Grapheme;
};

// The segmented string and its boundaries (computed once per string).
struct SegmentsState {
  String input;
  Granularity granularity;
  std::vector<size_t> boundaries;
};

struct SegmentsData final : Object {
  std::shared_ptr<SegmentsState> state;
};

struct SegmentIteratorData final : Object {
  std::shared_ptr<SegmentsState> state;
  size_t boundary = 0;  // index into state->boundaries of the next segment's start
};

const char* granularityName(Granularity g) {
  return g == Granularity::Grapheme ? "grapheme" : g == Granularity::Word ? "word" : "sentence";
}

JSValue segmenterConstructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  std::vector<std::string> requested;
  if (!canonicalizeLocaleList(ctx, argc > 0 ? argv[0] : JS_UNDEFINED, requested)) return JS_EXCEPTION;
  JSValue options = getOptionsObject(ctx, argc > 1 ? argv[1] : JS_UNDEFINED);
  if (JS_IsException(options)) return options;
  std::string matcher, granularity;
  bool ok = getStringOption(ctx, options, "localeMatcher", {"lookup", "best fit"}, "best fit", matcher) &&
            getStringOption(ctx, options, "granularity", {"grapheme", "word", "sentence"}, "grapheme", granularity);
  JS_FreeValue(ctx, options);
  if (!ok) return JS_EXCEPTION;
  auto* data = new SegmenterData();
  data->locale = resolveLocale(requested, {}).locale;
  data->granularity = granularity == "word" ? Granularity::Word : granularity == "sentence" ? Granularity::Sentence
                                                                                            : Granularity::Grapheme;
  return newInstance(ctx, newTarget, Kind::Segmenter, data);
}

// Intl.Segmenter.prototype.segment(string) (§18.3.3): CreateSegmentsObject.
JSValue segmenterSegment(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  auto* segmenter = unwrap<SegmenterData>(ctx, thisVal, Kind::Segmenter, "segment");
  if (!segmenter) return JS_EXCEPTION;
  std::optional<String> input = toStringValue(ctx, argc > 0 ? argv[0] : JS_UNDEFINED);
  if (!input) return JS_EXCEPTION;
  auto state = std::make_shared<SegmentsState>();
  state->input = *input;
  state->granularity = segmenter->granularity;
  StringView text = state->input.view();
  switch (state->granularity) {
    case Granularity::Grapheme: state->boundaries = unicode::graphemeBoundaries(text); break;
    case Granularity::Word: state->boundaries = unicode::wordBoundaries(text); break;
    case Granularity::Sentence: state->boundaries = unicode::sentenceBoundaries(text); break;
  }
  if (state->boundaries.empty() || state->boundaries.front() != 0) state->boundaries.insert(state->boundaries.begin(), 0);
  if (state->boundaries.back() != text.size()) state->boundaries.push_back(text.size());
  auto* data = new SegmentsData();
  data->state = std::move(state);
  return newInstance(ctx, JS_UNDEFINED, Kind::Segments, data);
}

// CreateSegmentDataObject (§18.7.1) for the segment [start, end).
JSValue segmentData(JSContext* ctx, const SegmentsState& s, size_t start, size_t end) {
  StringView text = s.input.view();
  JSValue o = JS_NewObject(ctx);
  JS_DefinePropertyValueStr(ctx, o, "segment", newString(ctx, String(text.substr(start, end - start))), JS_PROP_C_W_E);
  JS_DefinePropertyValueStr(ctx, o, "index", JS_NewInt64(ctx, static_cast<int64_t>(start)), JS_PROP_C_W_E);
  JS_DefinePropertyValueStr(ctx, o, "input", newString(ctx, s.input), JS_PROP_C_W_E);
  if (s.granularity == Granularity::Word)
    JS_DefinePropertyValueStr(ctx, o, "isWordLike", JS_NewBool(ctx, unicode::isWordLike(text, start, end)),
                              JS_PROP_C_W_E);
  return o;
}

// %SegmentsPrototype%.containing(index) (§18.5.2.1).
JSValue segmentsContaining(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  auto* segments = unwrap<SegmentsData>(ctx, thisVal, Kind::Segments, "containing");
  if (!segments) return JS_EXCEPTION;
  double n;
  if (JS_ToFloat64(ctx, &n, argc > 0 ? argv[0] : JS_UNDEFINED) < 0) return JS_EXCEPTION;
  n = std::isnan(n) ? 0 : std::trunc(n);  // ToIntegerOrInfinity
  const SegmentsState& s = *segments->state;
  if (n < 0 || n >= static_cast<double>(s.input.length())) return JS_UNDEFINED;
  size_t index = static_cast<size_t>(n);
  auto it = std::upper_bound(s.boundaries.begin(), s.boundaries.end(), index);
  size_t end = *it;
  size_t start = *(it - 1);
  return segmentData(ctx, s, start, end);
}

// %SegmentsPrototype%[@@iterator] (§18.5.2.2): CreateSegmentIterator.
JSValue segmentsIterator(JSContext* ctx, JSValueConst thisVal, int, JSValueConst*) {
  auto* segments = unwrap<SegmentsData>(ctx, thisVal, Kind::Segments, "[Symbol.iterator]");
  if (!segments) return JS_EXCEPTION;
  auto* data = new SegmentIteratorData();
  data->state = segments->state;
  return newInstance(ctx, JS_UNDEFINED, Kind::SegmentIterator, data);
}

// %SegmentIteratorPrototype%.next() (§18.6.2.1).
JSValue segmentIteratorNext(JSContext* ctx, JSValueConst thisVal, int, JSValueConst*) {
  auto* it = unwrap<SegmentIteratorData>(ctx, thisVal, Kind::SegmentIterator, "next");
  if (!it) return JS_EXCEPTION;
  const SegmentsState& s = *it->state;
  if (it->boundary + 1 >= s.boundaries.size()) {
    return makeObject(ctx, {{"value", JS_UNDEFINED}, {"done", JS_TRUE}});
  }
  size_t start = s.boundaries[it->boundary], end = s.boundaries[it->boundary + 1];
  ++it->boundary;
  return makeObject(ctx, {{"value", segmentData(ctx, s, start, end)}, {"done", JS_FALSE}});
}

JSValue segmenterResolvedOptions(JSContext* ctx, JSValueConst thisVal, int, JSValueConst*) {
  auto* segmenter = unwrap<SegmenterData>(ctx, thisVal, Kind::Segmenter, "resolvedOptions");
  if (!segmenter) return JS_EXCEPTION;
  return makeObject(ctx, {{"locale", JS_NewString(ctx, segmenter->locale.c_str())},
                          {"granularity", JS_NewString(ctx, granularityName(segmenter->granularity))}});
}

const JSCFunctionListEntry kSegmenterProto[] = {
    JS_CFUNC_DEF("segment", 1, segmenterSegment),
    JS_CFUNC_DEF("resolvedOptions", 0, segmenterResolvedOptions),
};
const JSCFunctionListEntry kSegmentsProto[] = {
    JS_CFUNC_DEF("containing", 1, segmentsContaining),
    JS_CFUNC_DEF("[Symbol.iterator]", 0, segmentsIterator),
};
const JSCFunctionListEntry kSegmentIteratorProto[] = {
    JS_CFUNC_DEF("next", 0, segmentIteratorNext),
};

// %IteratorPrototype% (ECMA-262 §27.1.2), reached through an array iterator.
JSValue iteratorPrototype(JSContext* ctx) {
  JSValue array = JS_NewArray(ctx);
  JSAtom iteratorAtom = wellKnownSymbol(ctx, "iterator");
  JSValue method = JS_GetProperty(ctx, array, iteratorAtom);
  JS_FreeAtom(ctx, iteratorAtom);
  JSValue iter = JS_Call(ctx, method, array, 0, nullptr);
  JSValue arrayIteratorProto = JS_GetPrototype(ctx, iter);
  JSValue proto = JS_GetPrototype(ctx, arrayIteratorProto);
  JS_FreeValue(ctx, arrayIteratorProto);
  JS_FreeValue(ctx, iter);
  JS_FreeValue(ctx, method);
  JS_FreeValue(ctx, array);
  return proto;
}

}  // namespace

void installSegmenter(JSContext* ctx, JSValueConst intl) {
  installConstructor(ctx, intl,
                     {Kind::Segmenter, "Segmenter", segmenterConstructor, 0, kSegmenterProto,
                      static_cast<int>(sizeof(kSegmenterProto) / sizeof(kSegmenterProto[0])), false});
  JSValue plain = JS_NewObject(ctx);
  JSValue objectProto = JS_GetPrototype(ctx, plain);
  JS_FreeValue(ctx, plain);
  installInternalPrototype(ctx, Kind::Segments, objectProto, kSegmentsProto,
                           static_cast<int>(sizeof(kSegmentsProto) / sizeof(kSegmentsProto[0])), nullptr);
  JS_FreeValue(ctx, objectProto);
  JSValue iterProto = iteratorPrototype(ctx);
  installInternalPrototype(ctx, Kind::SegmentIterator, iterProto, kSegmentIteratorProto,
                           static_cast<int>(sizeof(kSegmentIteratorProto) / sizeof(kSegmentIteratorProto[0])),
                           "Segmenter String Iterator");
  JS_FreeValue(ctx, iterProto);
}

}  // namespace web::js::intl

#endif  // CPP_HTML_ENABLE_JS
