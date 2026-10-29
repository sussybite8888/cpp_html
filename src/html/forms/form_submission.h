// Entry list encoders for form submission (HTML §4.10.21.7-§4.10.21.9) and the charset choice (§4.10.21.3).
// webapi's FormData has encoders of its own; html cannot depend on webapi, so submission encodes here.
// Owner: html-forms-dom.
#pragma once

#include "encoding/encoding.h"
#include "html/forms/entry_list.h"

namespace web::html::forms {

// The encoding for a submission: the first usable `accept-charset` token, else the document's encoding, else UTF-8.
encoding::EncodingId submissionEncoding(const dom::Element& form);
// application/x-www-form-urlencoded (URL Standard §5.2) with newlines normalized to CRLF; file entries send their name.
std::string encodeUrlEncoded(const std::vector<FormDataEntry>& entries, encoding::EncodingId id);
// multipart/form-data (RFC 7578, HTML §4.10.21.8); `contentType` receives the header with the boundary.
Bytes encodeMultipart(const std::vector<FormDataEntry>& entries, encoding::EncodingId id, std::string& contentType,
                      const std::string& boundary = std::string());
// text/plain (HTML §4.10.21.9): "name=value\r\n" per entry, no escaping.
std::string encodeTextPlain(const std::vector<FormDataEntry>& entries, encoding::EncodingId id);

}  // namespace web::html::forms
