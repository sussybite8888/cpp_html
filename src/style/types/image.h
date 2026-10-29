// StyleImage subclasses (CSS Images 3 §2-§5, Images 4 §2.4): fetched images, gradients with computed stops, image-set()
// selection and cross-fade(). Created by w0-style; owned by props-backgrounds-borders.
//
// Pipeline: the builder turns the specified <image> value into its computed value (computeImageValue: urls absolute, lengths
// in px, angles in degrees, colors computed, position keywords as percentages), then the StyleImageFactory installed by
// ensureStyleImageFactory() builds the subclass from it. Fetching goes through the document host's ResourceFetcher.
#pragma once

#include "css/values/image_value.h"
#include "loader/image_resource.h"
#include "style/style_types.h"

namespace web::dom {
class Document;
}

namespace web::style {

class StyleResolverState;

// Two images are equal when they are of one kind and compute to the same text (the default StyleImage::equals is identity).
inline bool sameImage(const StyleImage& a, const StyleImage& b) {
  if (a.kind() != b.kind()) return false;
  RefPtr<const css::CSSValue> x = a.computedValue(), y = b.computedValue();
  return x && y && x->cssText() == y->cssText();
}

// A url() that cannot be loaded (empty or invalid URL, or no document host): paints nothing, counts as an error.
class StyleInvalidImage final : public StyleImage {
 public:
  explicit StyleInvalidImage(RefPtr<const css::CSSValue> computed) : computed_(std::move(computed)) {}
  Kind kind() const override { return Kind::Invalid; }
  gfx::IntrinsicSize intrinsicSize(float) const override { return {}; }
  RefPtr<const gfx::Image> imageForSize(gfx::Size, const ComputedStyle&) const override { return nullptr; }
  bool isLoaded() const override { return false; }
  bool errorOccurred() const override { return true; }
  RefPtr<const css::CSSValue> computedValue() const override { return computed_; }
  bool equals(const StyleImage& other) const override { return sameImage(*this, other); }

 private:
  RefPtr<const css::CSSValue> computed_;
};

// url(...) (CSS Images 3 §2.1): an ImageResource whose state changes are forwarded to the StyleImageObservers.
class StyleFetchedImage final : public StyleImage, private loader::ImageResourceObserver {
 public:
  // `density` is the image-set() resolution the resource is decoded for (CSS Images 4 §2.4.1).
  StyleFetchedImage(dom::Document&, RefPtr<const css::CSSValue> computed, float density = 1);
  ~StyleFetchedImage() override;
  Kind kind() const override { return Kind::Fetched; }
  // Intrinsic size in CSS px: the decoded size divided by the density (and times `zoom`).
  gfx::IntrinsicSize intrinsicSize(float zoom) const override;
  RefPtr<const gfx::Image> imageForSize(gfx::Size, const ComputedStyle&) const override;
  bool isLoaded() const override { return resource_ && resource_->isLoaded(); }
  bool errorOccurred() const override { return !resource_ || resource_->hasFailed(); }
  RefPtr<const css::CSSValue> computedValue() const override { return computed_; }
  bool equals(const StyleImage&) const override;
  const RefPtr<loader::ImageResource>& resource() const { return resource_; }

 private:
  void imageChanged(loader::ImageResource&) override { notifyChanged(); }
  void imageNotifyFinished(loader::ImageResource&) override { notifyFinished(); }
  void imageLoadFailed(loader::ImageResource&) override { notifyFinished(); }
  RefPtr<const css::CSSValue> computed_;
  RefPtr<loader::ImageResource> resource_;
  float density_;
};

// linear-/radial-/conic-gradient() and the -webkit- forms (CSS Images 3 §3, Images 4 §3.5): no intrinsic size; the
// geometry (gradient line, ending shape, color stop fix-up with hints and length positions) is resolved for the concrete size.
class StyleGradientImage final : public StyleImage {
 public:
  explicit StyleGradientImage(RefPtr<const css::CSSGradientValue> computed) : computed_(std::move(computed)) {}
  Kind kind() const override { return Kind::Gradient; }
  gfx::IntrinsicSize intrinsicSize(float) const override { return {}; }
  RefPtr<const gfx::Image> imageForSize(gfx::Size, const ComputedStyle&) const override;
  bool isLoaded() const override { return true; }
  bool errorOccurred() const override { return false; }
  RefPtr<const css::CSSValue> computedValue() const override { return computed_; }
  bool equals(const StyleImage&) const override;
  // The device-space description for a box of `size` (currentcolor resolved with `currentColor`); exposed for tests.
  gfx::Gradient build(gfx::Size size, gfx::Color currentColor) const;

 private:
  RefPtr<const css::CSSGradientValue> computed_;
};

// image-set() (Images 4 §2.4): the option with the highest resolution not below the device pixel ratio whose type the engine
// decodes, else the largest; a type() the engine cannot decode skips the option. Delegates every query to that image.
class StyleImageSet final : public StyleImage {
 public:
  StyleImageSet(RefPtr<const css::CSSImageSetValue> computed, std::vector<RefPtr<StyleImage>> images, size_t selected)
      : computed_(std::move(computed)), images_(std::move(images)), selected_(selected) {}
  Kind kind() const override { return Kind::ImageSet; }
  gfx::IntrinsicSize intrinsicSize(float zoom) const override;
  RefPtr<const gfx::Image> imageForSize(gfx::Size, const ComputedStyle&) const override;
  bool isLoaded() const override { return selectedImage() && selectedImage()->isLoaded(); }
  bool errorOccurred() const override { return !selectedImage() || selectedImage()->errorOccurred(); }
  RefPtr<const css::CSSValue> computedValue() const override { return computed_; }
  const StyleImage* selectedImage() const { return selected_ < images_.size() ? images_[selected_].get() : nullptr; }
  bool equals(const StyleImage& other) const override { return sameImage(*this, other); }
  // The selection rule on its own: the index of the option for `deviceScale`, or SIZE_MAX when none is usable.
  static size_t select(const std::vector<css::CSSImageSetValue::Option>&, double deviceScale);

 private:
  RefPtr<const css::CSSImageSetValue> computed_;
  std::vector<RefPtr<StyleImage>> images_;
  size_t selected_;
};

// -webkit-cross-fade(a, b, p) (Images 4 §2.5 as Blink ships it): both inputs drawn at their share of the opacity.
class StyleCrossfadeImage final : public StyleImage {
 public:
  StyleCrossfadeImage(RefPtr<const css::CSSCrossFadeValue> computed, std::vector<RefPtr<StyleImage>> images)
      : computed_(std::move(computed)), images_(std::move(images)) {}
  Kind kind() const override { return Kind::CrossFade; }
  gfx::IntrinsicSize intrinsicSize(float zoom) const override;
  RefPtr<const gfx::Image> imageForSize(gfx::Size, const ComputedStyle&) const override;
  bool isLoaded() const override;
  bool errorOccurred() const override;
  RefPtr<const css::CSSValue> computedValue() const override { return computed_; }
  bool equals(const StyleImage& other) const override { return sameImage(*this, other); }

 private:
  RefPtr<const css::CSSCrossFadeValue> computed_;
  std::vector<RefPtr<StyleImage>> images_;
};

// CSS Images 3 §2 / Values 4 §4.5-§10: the computed value of an <image> (absolute urls, px lengths, degrees, computed colors with
// currentcolor kept, resolutions in dppx, position keywords as percentages).
RefPtr<const css::CSSValue> computeImageValue(StyleResolverState&, const css::CSSValue&);
// The StyleImage for a computed <image> value (the StyleImageFactory); null for `none`.
RefPtr<StyleImage> createStyleImage(dom::Document&, const css::CSSValue& computed, const ComputedStyle& forZoom);
// computeImageValue then the document's StyleImageLoader.
RefPtr<StyleImage> styleImageFor(StyleResolverState&, const css::CSSValue& specified);

// The computed (getComputedStyle) form of a computed <image> value with currentcolor resolved against `style`.
RefPtr<const css::CSSValue> resolveImageColors(const css::CSSValue&, const ComputedStyle& style);

}  // namespace web::style
