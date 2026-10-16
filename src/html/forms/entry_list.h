// Form entry lists and form submissions (HTML §4.10.21). FormData
// (webapi) constructs its entries with constructEntryList; the form
// submission algorithm (HTMLFormElement) produces a FormSubmission that
// browser::FrameLoader navigates with. Owner after wave 0: html-forms-dom
// (stub implementation in html/elements/forms/entry_list.cpp).
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "base/bytes.h"
#include "base/exception_state.h"
#include "base/promise.h"
#include "base/string.h"
#include "loader/resource_loader.h"
#include "url/url.h"

namespace web::dom {
class Element;
}

namespace web::html {

// One entry (HTML §4.10.21.3 "entry"): a name and a scalar value string or
// a File. File objects belong to webapi (webapi::File), so html carries them
// opaquely; a file input without selected files contributes an entry whose
// `file` is empty and that webapi materializes as an empty File named
// `fileName` with type `fileType`.
struct FormDataEntry {
  String name;
  String value;  // when !isFile
  bool isFile = false;
  WrappableRef file;  // the File object, when one exists
  String fileName;
  String fileType = "application/octet-stream";
};

// HTML §4.10.21.4 "constructing the entry list" for `form` (an
// HTMLFormElement) with an optional submitter, firing the `formdata` event.
// Returns nullopt, and throws InvalidStateError into `es`, when the form is
// already constructing its entry list (re-entrant call from a formdata
// listener). `encoding` names the encoding used for the _charset_ entry.
std::optional<std::vector<FormDataEntry>> constructEntryList(dom::Element& form, dom::Element* submitter, ExceptionState& es,
                                                             const String& encoding = "UTF-8");

// The result of the form submission algorithm (HTML §4.10.21.3), consumed
// by browser::FrameLoader::submitForm.
struct FormSubmission {
  enum class Method : uint8_t { Get, Post, Dialog };
  Method method = Method::Get;
  url::URL action;      // for Get: with the urlencoded query already applied
  String target;        // the chosen target name ("" = _self)
  String enctype = "application/x-www-form-urlencoded";
  std::string contentType;  // Content-Type header for Post (multipart includes the boundary)
  RefPtr<SharedBuffer> body;
  loader::ReferrerPolicy referrerPolicy = loader::ReferrerPolicy::Default;
  bool noopener = false;
  bool replace = false;  // historyHandling "replace"
  String dialogResult;   // Method::Dialog: the submitter's value
};

}  // namespace web::html
