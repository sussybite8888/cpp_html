// The C++ side of the Web Animations bindings (src/style/manifests/web_animations.json): the classes the manifest
// names and the free functions of its partials. Owned by style-animations.
#pragma once

#include "dom/events/ui_events.h"
#include "style/animation/animation.h"
#include "style/animation/animation_engine.h"

namespace web::dom {
class Document;
}

namespace web::style::bindings {

// Document.timeline (Web Animations 1 §6.? the document's default timeline).
DocumentTimeline* documentTimeline(dom::Document&);
// CSS Animations 2 §4.1 AnimationEvent.animation / CSS Transitions 2 §4.1 TransitionEvent.animation.
CSSAnimation* animationEventAnimation(dom::AnimationEvent&);
CSSTransition* transitionEventAnimation(dom::TransitionEvent&);

}  // namespace web::style::bindings
