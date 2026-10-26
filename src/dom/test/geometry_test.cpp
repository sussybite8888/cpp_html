// Geometry Interfaces 1 tests (DOMPoint, DOMRect, DOMQuad, DOMMatrix).
//
// Hand-port of web-platform-tests css/geometry. The WPT tree is not vendored in this repository and the
// build machine has no network, so the assertions below were re-typed from the upstream files (names kept as
// comments) rather than diffed against a checkout; no upstream commit hash can be recorded:
//   css/geometry/DOMPoint-001.html, DOMPoint-002.html, DOMPoint-003.html (fromPoint, matrixTransform)
//   css/geometry/DOMRect-001.html, DOMRect-002.html (edges, negative sizes), DOMRectList.html
//   css/geometry/DOMQuad-001.html, DOMQuad-002.html (fromRect/fromQuad/getBounds)
//   css/geometry/DOMMatrix-001.html, -002.html (2D/3D flags), -003-2d-list.html, DOMMatrix-a-f-alias.html,
//     DOMMatrix-attributes.html, DOMMatrix-stringifier.html, DOMMatrix-css-string.html,
//     DOMMatrix-newobject.html (immutable methods return new objects), DOMMatrix-invert.html,
//     DOMMatrix-multiply.html, DOMMatrix-rotate*.html, DOMMatrix-skew/scale/translate/flip.html,
//     DOMMatrix-fromFloat32/64Array (sizes).
// Not ported (need a JS realm; covered by tests/bindings/geometry once bindings land): structured clone of
// geometry objects (structured-serialization-*.html), Window-/Worker exposure tests, toJSON via the
// generator ([Default] toJSON, bindings-generator).
#include <cmath>

#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/geometry/caret_position.h"
#include "dom/geometry/dom_matrix.h"
#include "dom/geometry/dom_point.h"
#include "dom/geometry/dom_quad.h"
#include "dom/geometry/dom_rect.h"
#include "framework/test.h"

using namespace web;
using namespace web::dom;

namespace {
void expectMatrix(const DOMMatrixReadOnly& m, const double (&v)[16], bool is2D, double eps = 1e-9) {
  for (int i = 0; i < 16; ++i) EXPECT_NEAR(m.data().m[i], v[i], eps);
  EXPECT_EQ(m.is2D(), is2D);
}
void expectAffine(const DOMMatrixReadOnly& m, double a, double b, double c, double d, double e, double f) {
  const double v[16] = {a, b, 0, 0, c, d, 0, 0, 0, 0, 1, 0, e, f, 0, 1};
  expectMatrix(m, v, true);
}
String str(const DOMMatrixReadOnly& m) {
  ExceptionState es;
  String s = m.toString(es);
  EXPECT_FALSE(es.hadException());
  return s;
}
// A stand-in for css::parseTransformList: understands "none", "translate(Xpx, Ypx)" and "scale(S)".
bool testParser(const String& text, MatrixData& out) {
  out = MatrixData{};
  std::string s = text.toUtf8();
  double x = 0, y = 0;
  if (s.empty() || s == "none") return true;
  if (std::sscanf(s.c_str(), "translate(%lfpx, %lfpx)", &x, &y) == 2) {
    out.m[12] = x, out.m[13] = y;
    return true;
  }
  if (std::sscanf(s.c_str(), "scale(%lf)", &x) == 1) {
    out.m[0] = out.m[5] = x;
    return true;
  }
  return false;
}
}  // namespace

// DOMPoint-001/002/003.
TEST(Geometry, Point) {
  RefPtr<DOMPoint> p = DOMPoint::create();
  EXPECT_EQ(p->x(), 0.0);
  EXPECT_EQ(p->w(), 1.0);
  p->setZ(5);
  EXPECT_EQ(p->z(), 5.0);
  RefPtr<DOMPointReadOnly> r = DOMPointReadOnly::fromPoint({1, 2, 3, 4});
  EXPECT_EQ(r->y(), 2.0);
  EXPECT_EQ(r->w(), 4.0);
  EXPECT_TRUE(r->toJSON().isObject());
  EXPECT_EQ(r->toJSON().asObject().size(), 4u);

  // matrixTransform with a DOMMatrixInit: translate(10, 20).
  DOMMatrixInit init;
  init.e = 10;
  init.f = 20;
  ExceptionState es;
  RefPtr<DOMPoint> t = DOMPoint::create(1, 2)->matrixTransform(init, es);
  ASSERT_TRUE(t);
  EXPECT_EQ(t->x(), 11.0);
  EXPECT_EQ(t->y(), 22.0);
  EXPECT_EQ(t->w(), 1.0);
  // Mismatched alias -> TypeError.
  DOMMatrixInit bad;
  bad.a = 1;
  bad.m11 = 2;
  ExceptionState es2;
  EXPECT_FALSE(DOMPoint::create()->matrixTransform(bad, es2));
  EXPECT_TRUE(es2.kind() == ExceptionState::Kind::TypeError);
}

// DOMRect-001/002.
TEST(Geometry, Rect) {
  RefPtr<DOMRect> r = DOMRect::create(10, 20, -5, -8);
  EXPECT_EQ(r->left(), 5.0);
  EXPECT_EQ(r->right(), 10.0);
  EXPECT_EQ(r->top(), 12.0);
  EXPECT_EQ(r->bottom(), 20.0);
  r->setWidth(30);
  EXPECT_EQ(r->right(), 40.0);
  RefPtr<DOMRectReadOnly> n = DOMRectReadOnly::create(NAN, 0, 1, 1);
  EXPECT_TRUE(std::isnan(n->left()));
  EXPECT_TRUE(std::isnan(n->right()));
  EXPECT_EQ(DOMRect::fromRect({1, 2, 3, 4})->height(), 4.0);
  EXPECT_EQ(r->toJSON().asObject().size(), 8u);
  RefPtr<DOMRectList> list = DOMRectList::create({r, DOMRect::create()});
  EXPECT_EQ(list->length(), 2u);
  EXPECT_EQ(list->item(0), r.get());
  EXPECT_TRUE(list->item(2) == nullptr);
}

// DOMQuad-001/002.
TEST(Geometry, Quad) {
  RefPtr<DOMQuad> q = DOMQuad::fromRect({10, 20, 30, 40});
  EXPECT_EQ(q->p1().x(), 10.0);
  EXPECT_EQ(q->p2().x(), 40.0);
  EXPECT_EQ(q->p3().y(), 60.0);
  EXPECT_EQ(q->p4().y(), 60.0);
  EXPECT_EQ(q->p3().w(), 1.0);
  RefPtr<DOMRect> b = q->getBounds();
  EXPECT_EQ(b->x(), 10.0);
  EXPECT_EQ(b->width(), 30.0);
  EXPECT_EQ(b->height(), 40.0);
  RefPtr<DOMQuad> skew = DOMQuad::create({0, 5}, {10, 0}, {20, 15}, {-5, 30});
  RefPtr<DOMRect> sb = skew->getBounds();
  EXPECT_EQ(sb->left(), -5.0);
  EXPECT_EQ(sb->top(), 0.0);
  EXPECT_EQ(sb->right(), 20.0);
  EXPECT_EQ(sb->bottom(), 30.0);
  EXPECT_EQ(DOMQuad::fromQuad({{1, 2}, {3, 4}, {5, 6}, {7, 8}})->p4().x(), 7.0);
  EXPECT_EQ(&q->p1(), &q->p1());  // [SameObject]
  EXPECT_EQ(skew->toJSON().asObject().size(), 4u);
}

// DOMMatrix-001/002/003-2d-list, a-f-alias, attributes.
TEST(Geometry, MatrixConstruct) {
  RefPtr<Document> doc = Document::createHTML();
  ExceptionState es;
  RefPtr<DOMMatrix> id = DOMMatrix::create(*doc, std::nullopt, es);
  ASSERT_TRUE(id);
  EXPECT_TRUE(id->isIdentity());
  EXPECT_TRUE(id->is2D());
  RefPtr<DOMMatrix> m6 = DOMMatrix::create(*doc, DOMMatrix::InitValue(std::vector<double>{1, 2, 3, 4, 5, 6}), es);
  ASSERT_TRUE(m6);
  EXPECT_EQ(m6->a(), 1.0);
  EXPECT_EQ(m6->m12(), 2.0);
  EXPECT_EQ(m6->m21(), 3.0);
  EXPECT_EQ(m6->d(), 4.0);
  EXPECT_EQ(m6->m41(), 5.0);
  EXPECT_EQ(m6->f(), 6.0);
  EXPECT_TRUE(m6->is2D());
  std::vector<double> v16;
  for (int i = 1; i <= 16; ++i) v16.push_back(i);
  RefPtr<DOMMatrix> m16 = DOMMatrix::create(*doc, DOMMatrix::InitValue(v16), es);
  ASSERT_TRUE(m16);
  EXPECT_FALSE(m16->is2D());
  EXPECT_EQ(m16->m44(), 16.0);
  EXPECT_EQ(m16->m14(), 4.0);
  // Wrong lengths: TypeError.
  for (size_t n : {0u, 1u, 5u, 7u, 15u, 17u}) {
    ExceptionState e;
    EXPECT_FALSE(DOMMatrix::create(*doc, DOMMatrix::InitValue(std::vector<double>(n, 1)), e));
    EXPECT_TRUE(e.kind() == ExceptionState::Kind::TypeError);
  }
  // Float arrays.
  ExceptionState e32;
  RefPtr<DOMMatrix> f32 = DOMMatrix::fromFloat32Array(std::vector<float>{1, 0, 0, 1, 7, 8}, e32);
  ASSERT_TRUE(f32);
  EXPECT_EQ(f32->e(), 7.0);
  EXPECT_TRUE(f32->is2D());
  ExceptionState e64;
  EXPECT_FALSE(DOMMatrix::fromFloat64Array(std::vector<double>(10, 0), e64));
  EXPECT_TRUE(e64.hadException());
  // Setters: a 3D component toggles is2D; setting the identity value does not.
  RefPtr<DOMMatrix> s = DOMMatrix::fromData(MatrixData{});
  s->setM33(1);
  s->setA(3);
  EXPECT_TRUE(s->is2D());
  EXPECT_EQ(s->m11(), 3.0);
  s->setM13(1);
  EXPECT_FALSE(s->is2D());
}

// DOMMatrix fromMatrix (validate and fixup, §6.2).
TEST(Geometry, MatrixFromInit) {
  ExceptionState es;
  DOMMatrixInit i;
  i.a = 2;
  i.m11 = 2;
  i.f = 9;
  RefPtr<DOMMatrix> m = DOMMatrix::fromMatrix(i, es);
  ASSERT_TRUE(m);
  EXPECT_EQ(m->a(), 2.0);
  EXPECT_EQ(m->m42(), 9.0);
  EXPECT_TRUE(m->is2D());
  DOMMatrixInit i3;
  i3.m13 = 1;
  ExceptionState e3;
  RefPtr<DOMMatrix> m3 = DOMMatrix::fromMatrix(i3, e3);
  ASSERT_TRUE(m3);
  EXPECT_FALSE(m3->is2D());
  DOMMatrixInit bad = i3;
  bad.is2D = true;
  ExceptionState eb;
  EXPECT_FALSE(DOMMatrix::fromMatrix(bad, eb));
  EXPECT_TRUE(eb.kind() == ExceptionState::Kind::TypeError);
  DOMMatrixInit forced3;
  forced3.is2D = false;
  ExceptionState ef;
  EXPECT_FALSE(DOMMatrix::fromMatrix(forced3, ef)->is2D());
  DOMMatrixInit mismatch;
  mismatch.e = 1;
  mismatch.m41 = 2;
  ExceptionState em;
  EXPECT_FALSE(DOMMatrix::fromMatrix(mismatch, em));
  EXPECT_TRUE(em.hadException());
}

// DOMMatrix-newobject, translate/scale/skew/flip.
TEST(Geometry, MatrixImmutableOps) {
  RefPtr<DOMMatrixReadOnly> id = DOMMatrixReadOnly::fromData(MatrixData{});
  RefPtr<DOMMatrix> t = id->translate(5, 6);
  expectAffine(*t, 1, 0, 0, 1, 5, 6);
  EXPECT_TRUE(id->isIdentity());  // receiver unchanged
  EXPECT_TRUE(t->is2D());
  RefPtr<DOMMatrix> t3 = id->translate(1, 2, 3);
  EXPECT_FALSE(t3->is2D());
  EXPECT_EQ(t3->m43(), 3.0);
  expectAffine(*id->scale(2), 2, 0, 0, 2, 0, 0);
  expectAffine(*id->scale(2, 3), 2, 0, 0, 3, 0, 0);
  expectAffine(*id->scaleNonUniform(4, 5), 4, 0, 0, 5, 0, 0);
  // Origin: scale(2, 2, 1, 10, 10, 0) keeps (10,10) fixed: e = f = -10.
  expectAffine(*id->scale(2, 2, 1, 10, 10, 0), 2, 0, 0, 2, -10, -10);
  EXPECT_FALSE(id->scale(1, 1, 2)->is2D());
  EXPECT_FALSE(id->scale3d(2)->is2D());
  EXPECT_TRUE(id->scale3d(1)->is2D());
  expectAffine(*id->skewX(45), 1, 0, 1, 1, 0, 0);
  expectAffine(*id->skewY(45), 1, 1, 0, 1, 0, 0);
  expectAffine(*id->flipX(), -1, 0, 0, 1, 0, 0);
  expectAffine(*id->flipY(), 1, 0, 0, -1, 0, 0);
  // Order: translate then scale composes as T x S.
  expectAffine(*id->translate(10, 0)->scale(2), 2, 0, 0, 2, 10, 0);
  expectAffine(*id->scale(2)->translate(10, 0), 2, 0, 0, 2, 20, 0);
}

// DOMMatrix-rotate*.
TEST(Geometry, MatrixRotate) {
  RefPtr<DOMMatrixReadOnly> id = DOMMatrixReadOnly::fromData(MatrixData{});
  expectAffine(*id->rotate(90), 0, 1, -1, 0, 0, 0);
  EXPECT_TRUE(id->rotate(90)->is2D());
  expectAffine(*id->rotate(0, 0, 90), 0, 1, -1, 0, 0, 0);
  EXPECT_FALSE(id->rotate(30, 0, 0)->is2D());
  EXPECT_TRUE(id->rotate(0)->isIdentity());
  expectAffine(*id->rotateFromVector(0, 1), 0, 1, -1, 0, 0, 0);
  expectAffine(*id->rotateFromVector(-1, 0), -1, 0, 0, -1, 0, 0);
  EXPECT_TRUE(id->rotateFromVector(0, 0)->isIdentity());
  expectAffine(*id->rotateAxisAngle(0, 0, 1, 90), 0, 1, -1, 0, 0, 0);
  RefPtr<DOMMatrix> rx = id->rotateAxisAngle(1, 0, 0, 90);
  EXPECT_FALSE(rx->is2D());
  EXPECT_NEAR(rx->m23(), 1.0, 1e-12);
  EXPECT_NEAR(rx->m32(), -1.0, 1e-12);
  // Diagonal axis: rotating 120 degrees about (1,1,1) permutes the axes x->y->z->x.
  RefPtr<DOMMatrix> d = id->rotateAxisAngle(1, 1, 1, 120);
  RefPtr<DOMPoint> px = d->transformPoint({1, 0, 0, 1});
  EXPECT_NEAR(px->x(), 0.0, 1e-12);
  EXPECT_NEAR(px->y(), 1.0, 1e-12);
  EXPECT_NEAR(px->z(), 0.0, 1e-12);
  EXPECT_TRUE(id->rotateAxisAngle(0, 0, 0, 45)->isIdentity());
  // rotate(x, y, z) applies z, then y, then x (post-multiplied in that order).
  RefPtr<DOMMatrix> r3 = id->rotate(90, 90, 90);
  RefPtr<DOMMatrix> manual = id->rotate(0, 0, 90)->rotate(0, 90, 0)->rotate(90, 0, 0);
  for (int i = 0; i < 16; ++i) EXPECT_NEAR(r3->data().m[i], manual->data().m[i], 1e-12);
  // Chrome parity: rotate(90) leaves 6.12323e-17.
  EXPECT_EQ(str(*id->rotate(90)), String("matrix(6.12323e-17, 1, -1, 6.12323e-17, 0, 0)"));
}

// DOMMatrix-multiply, preMultiplySelf, multiplySelf mutation.
TEST(Geometry, MatrixMultiply) {
  RefPtr<DOMMatrix> a = DOMMatrix::fromData(MatrixData{});
  a->translateSelf(10, 20);
  DOMMatrixInit s;
  s.a = 2;
  s.d = 3;
  ExceptionState es;
  RefPtr<DOMMatrix> prod = a->multiply(s, es);
  ASSERT_TRUE(prod);
  expectAffine(*prod, 2, 0, 0, 3, 10, 20);  // this x other
  expectAffine(*a, 1, 0, 0, 1, 10, 20);     // receiver unchanged
  EXPECT_EQ(a->multiplySelf(s, es), a.get());
  expectAffine(*a, 2, 0, 0, 3, 10, 20);
  RefPtr<DOMMatrix> b = DOMMatrix::fromData(MatrixData{});
  b->translateSelf(10, 20);
  b->preMultiplySelf(s, es);  // other x this
  expectAffine(*b, 2, 0, 0, 3, 20, 60);
  // 3D operand makes the result 3D.
  DOMMatrixInit d3;
  d3.m43 = 7;
  RefPtr<DOMMatrix> r = DOMMatrix::fromData(MatrixData{})->multiply(d3, es);
  EXPECT_FALSE(r->is2D());
  EXPECT_EQ(r->m43(), 7.0);
  DOMMatrixInit bad;
  bad.b = 1;
  bad.m12 = 2;
  ExceptionState eb;
  EXPECT_FALSE(a->multiply(bad, eb));
  EXPECT_TRUE(eb.hadException());
  // Infinity in a 2D multiply must not leak NaN into the 3D slots.
  RefPtr<DOMMatrix> inf = DOMMatrix::fromData(MatrixData{});
  inf->scaleSelf(INFINITY);
  EXPECT_EQ(inf->m33(), 1.0);
}

// DOMMatrix-invert.
TEST(Geometry, MatrixInverse) {
  RefPtr<DOMMatrix> m = DOMMatrix::fromData(MatrixData{});
  m->translateSelf(10, 20)->scaleSelf(2, 4);
  RefPtr<DOMMatrix> inv = m->inverse();
  EXPECT_TRUE(inv->is2D());
  ExceptionState es;
  DOMMatrixInit i;
  i.a = inv->a(), i.b = inv->b(), i.c = inv->c(), i.d = inv->d(), i.e = inv->e(), i.f = inv->f();
  EXPECT_TRUE(m->multiply(i, es)->isIdentity());
  // 3D.
  RefPtr<DOMMatrix> m3 = DOMMatrix::fromData(MatrixData{});
  m3->rotateAxisAngleSelf(1, 2, 3, 40)->translateSelf(1, 2, 3)->scale3dSelf(2);
  RefPtr<DOMMatrix> p = m3->inverse();
  EXPECT_FALSE(p->is2D());
  RefPtr<DOMMatrix> prod = DOMMatrix::fromData(m3->data());
  prod->preMultiplySelf(DOMMatrixInit{}, es);
  DOMMatrixInit pi;
  pi.a = p->m11(), pi.b = p->m12(), pi.m13 = p->m13(), pi.m14 = p->m14(), pi.c = p->m21(), pi.d = p->m22(), pi.m23 = p->m23();
  pi.m24 = p->m24(), pi.m31 = p->m31(), pi.m32 = p->m32(), pi.m33 = p->m33(), pi.m34 = p->m34(), pi.e = p->m41(), pi.f = p->m42();
  pi.m43 = p->m43(), pi.m44 = p->m44();
  RefPtr<DOMMatrix> check = m3->multiply(pi, es);
  ASSERT_TRUE(check);
  for (int k = 0; k < 16; ++k) EXPECT_NEAR(check->data().m[k], (k % 5 == 0) ? 1.0 : 0.0, 1e-9);
  // Singular: all NaN, 3D.
  RefPtr<DOMMatrix> sing = DOMMatrix::fromData(MatrixData{});
  sing->scaleSelf(0);
  RefPtr<DOMMatrix> n = sing->inverse();
  EXPECT_TRUE(std::isnan(n->a()));
  EXPECT_TRUE(std::isnan(n->m44()));
  EXPECT_FALSE(n->is2D());
  ExceptionState en;
  n->toString(en);
  EXPECT_TRUE(en.hadException());
  // Non-finite input is not invertible.
  RefPtr<DOMMatrix> nf = DOMMatrix::fromData(MatrixData{});
  nf->setE(INFINITY);
  EXPECT_TRUE(std::isnan(nf->invertSelf()->a()));
}

// DOMMatrix-stringifier, toFloat*Array, transformPoint.
TEST(Geometry, MatrixSerialize) {
  RefPtr<DOMMatrix> m = DOMMatrix::fromData(MatrixData{});
  EXPECT_EQ(str(*m), String("matrix(1, 0, 0, 1, 0, 0)"));
  m->setE(-0.5);
  m->setB(1e-7);
  m->setF(123456789);
  EXPECT_EQ(str(*m), String("matrix(1, 1e-07, 0, 1, -0.5, 1.23457e+08)"));
  m->setM13(1);
  EXPECT_EQ(str(*m), String("matrix3d(1, 1e-07, 1, 0, 0, 1, 0, 0, 0, 0, 1, 0, -0.5, 1.23457e+08, 0, 1)"));
  RefPtr<DOMMatrix> z = DOMMatrix::fromData(MatrixData{});
  z->setA(-0.0);
  EXPECT_EQ(str(*z), String("matrix(0, 0, 0, 1, 0, 0)"));
  z->setA(NAN);
  ExceptionState es;
  z->toString(es);
  EXPECT_TRUE(es.code() == DOMExceptionCode::InvalidStateError);
  EXPECT_EQ(m->toFloat32Array().size(), 16u);
  EXPECT_EQ(m->toFloat64Array()[12], -0.5);
  RefPtr<DOMMatrix> f = DOMMatrix::fromData(MatrixData{});
  f->setA(0.1);
  EXPECT_EQ(f->toFloat32Array()[0], 0.1f);
  EXPECT_TRUE(m->toJSON().isObject());
  EXPECT_EQ(m->toJSON().asObject().size(), 6u + 16u + 2u);
  // transformPoint: 2D translate-scale and a perspective matrix.
  RefPtr<DOMMatrix> ts = DOMMatrix::fromData(MatrixData{});
  ts->translateSelf(10, 20)->scaleSelf(2);
  RefPtr<DOMPoint> p = ts->transformPoint({3, 4, 0, 1});
  EXPECT_EQ(p->x(), 16.0);
  EXPECT_EQ(p->y(), 28.0);
  RefPtr<DOMMatrix> persp = DOMMatrix::fromData(MatrixData{});
  persp->setM34(-0.01);
  RefPtr<DOMPoint> q = persp->transformPoint({0, 0, 100, 1});
  EXPECT_NEAR(q->w(), 0.0, 1e-12);
}

// DOMMatrix-css-string: string constructor through the installed parser.
TEST(Geometry, MatrixStringConstructor) {
  RefPtr<Document> doc = Document::createHTML();
  TransformListParser saved = transformListParser();
  setTransformListParser(nullptr);
  ExceptionState e0;
  EXPECT_FALSE(DOMMatrix::create(*doc, DOMMatrix::InitValue(String("scale(2)")), e0));
  EXPECT_TRUE(e0.code() == DOMExceptionCode::SyntaxError);
  setTransformListParser(&testParser);
  ExceptionState es;
  RefPtr<DOMMatrix> m = DOMMatrix::create(*doc, DOMMatrix::InitValue(String("translate(5px, 6px)")), es);
  ASSERT_TRUE(m);
  expectAffine(*m, 1, 0, 0, 1, 5, 6);
  EXPECT_TRUE(DOMMatrix::create(*doc, DOMMatrix::InitValue(String("none")), es)->isIdentity());
  EXPECT_TRUE(DOMMatrix::create(*doc, DOMMatrix::InitValue(String("")), es)->isIdentity());
  ExceptionState eb;
  EXPECT_FALSE(DOMMatrix::create(*doc, DOMMatrix::InitValue(String("bogus(")), eb));
  EXPECT_TRUE(eb.code() == DOMExceptionCode::SyntaxError);
  // setMatrixValue replaces the value; a failure leaves it unchanged.
  ExceptionState e2;
  m->setMatrixValue("scale(3)", e2);
  expectAffine(*m, 3, 0, 0, 3, 0, 0);
  ExceptionState e3;
  EXPECT_FALSE(m->setMatrixValue("nope", e3));
  expectAffine(*m, 3, 0, 0, 3, 0, 0);
  setTransformListParser(saved);
}

// CaretPosition.
TEST(Geometry, CaretPosition) {
  RefPtr<Document> doc = Document::createHTML();
  RefPtr<Text> t = doc->createTextNode("abc");
  RefPtr<CaretPosition> c = CaretPosition::create(*t, 2);
  EXPECT_EQ(&c->offsetNode(), t.get());
  EXPECT_EQ(c->offset(), 2u);
}

// Hostile input never crashes: extreme values through every operation.
TEST(Geometry, ExtremeValues) {
  const double vals[] = {0, -0.0, 1, -1, 1e308, -1e308, 5e-324, INFINITY, -INFINITY, NAN};
  RefPtr<DOMMatrixReadOnly> id = DOMMatrixReadOnly::fromData(MatrixData{});
  ExceptionState es;
  for (double a : vals)
    for (double b : vals) {
      id->translate(a, b, a)->scale(a, b, a, b, a, b)->rotate(a, b, a)->rotateAxisAngle(a, b, a, b)->skewX(a)->skewY(b)->inverse();
      id->rotateFromVector(a, b)->scale3d(a, b, a, b)->flipX()->flipY();
      id->transformPoint({a, b, a, b});
      DOMMatrixInit init;
      init.a = a;
      init.d = b;
      init.m33 = a;
      id->multiply(init, es);
      es.clear();
      ExceptionState ts;
      id->translate(a, b)->toString(ts);
      DOMQuad::create({a, b}, {b, a}, {a, a}, {b, b})->getBounds();
      DOMRect::create(a, b, b, a)->toJSON();
    }
  EXPECT_TRUE(true);
}
