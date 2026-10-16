#include "base/exception_state.h"

namespace web {

const char* domExceptionName(DOMExceptionCode code) {
  switch (code) {
    case DOMExceptionCode::None: return "Error";
    case DOMExceptionCode::IndexSizeError: return "IndexSizeError";
    case DOMExceptionCode::HierarchyRequestError: return "HierarchyRequestError";
    case DOMExceptionCode::WrongDocumentError: return "WrongDocumentError";
    case DOMExceptionCode::InvalidCharacterError: return "InvalidCharacterError";
    case DOMExceptionCode::NoModificationAllowedError: return "NoModificationAllowedError";
    case DOMExceptionCode::NotFoundError: return "NotFoundError";
    case DOMExceptionCode::NotSupportedError: return "NotSupportedError";
    case DOMExceptionCode::InUseAttributeError: return "InUseAttributeError";
    case DOMExceptionCode::InvalidStateError: return "InvalidStateError";
    case DOMExceptionCode::SyntaxError: return "SyntaxError";
    case DOMExceptionCode::InvalidModificationError: return "InvalidModificationError";
    case DOMExceptionCode::NamespaceError: return "NamespaceError";
    case DOMExceptionCode::InvalidAccessError: return "InvalidAccessError";
    case DOMExceptionCode::TypeMismatchError: return "TypeMismatchError";
    case DOMExceptionCode::SecurityError: return "SecurityError";
    case DOMExceptionCode::NetworkError: return "NetworkError";
    case DOMExceptionCode::AbortError: return "AbortError";
    case DOMExceptionCode::URLMismatchError: return "URLMismatchError";
    case DOMExceptionCode::QuotaExceededError: return "QuotaExceededError";
    case DOMExceptionCode::TimeoutError: return "TimeoutError";
    case DOMExceptionCode::InvalidNodeTypeError: return "InvalidNodeTypeError";
    case DOMExceptionCode::DataCloneError: return "DataCloneError";
    case DOMExceptionCode::EncodingError: return "EncodingError";
    case DOMExceptionCode::NotReadableError: return "NotReadableError";
    case DOMExceptionCode::UnknownError: return "UnknownError";
    case DOMExceptionCode::ConstraintError: return "ConstraintError";
    case DOMExceptionCode::DataError: return "DataError";
    case DOMExceptionCode::TransactionInactiveError: return "TransactionInactiveError";
    case DOMExceptionCode::ReadOnlyError: return "ReadOnlyError";
    case DOMExceptionCode::VersionError: return "VersionError";
    case DOMExceptionCode::OperationError: return "OperationError";
    case DOMExceptionCode::NotAllowedError: return "NotAllowedError";
    case DOMExceptionCode::OptOutError: return "OptOutError";
  }
  return "Error";
}

uint16_t domExceptionLegacyCode(DOMExceptionCode code) {
  uint16_t v = static_cast<uint16_t>(code);
  return v < 100 ? v : 0;
}

const char* domExceptionDefaultMessage(DOMExceptionCode code) {
  switch (code) {
    case DOMExceptionCode::HierarchyRequestError: return "The operation would yield an incorrect node tree.";
    case DOMExceptionCode::NotFoundError: return "The object can not be found here.";
    case DOMExceptionCode::InvalidCharacterError: return "The string contains invalid characters.";
    case DOMExceptionCode::SyntaxError: return "The string did not match the expected pattern.";
    case DOMExceptionCode::InvalidStateError: return "The object is in an invalid state.";
    case DOMExceptionCode::NotSupportedError: return "The operation is not supported.";
    case DOMExceptionCode::IndexSizeError: return "The index is not in the allowed range.";
    case DOMExceptionCode::SecurityError: return "The operation is insecure.";
    default: return "";
  }
}

void ExceptionState::throwDOMException(DOMExceptionCode code, String message) {
  kind_ = Kind::DOMException;
  code_ = code;
  message_ = message.isNull() ? String(domExceptionDefaultMessage(code)) : std::move(message);
}

void ExceptionState::throwTypeError(String message) {
  kind_ = Kind::TypeError;
  code_ = DOMExceptionCode::None;
  message_ = std::move(message);
}

void ExceptionState::throwRangeError(String message) {
  kind_ = Kind::RangeError;
  code_ = DOMExceptionCode::None;
  message_ = std::move(message);
}

void ExceptionState::throwSecurityError(String message) {
  kind_ = Kind::SecurityError;
  code_ = DOMExceptionCode::SecurityError;
  message_ = std::move(message);
}

void ExceptionState::throwSyntaxError(String message) {
  kind_ = Kind::SyntaxError;
  code_ = DOMExceptionCode::None;
  message_ = std::move(message);
}

void ExceptionState::throwReferenceError(String message) {
  kind_ = Kind::ReferenceError;
  code_ = DOMExceptionCode::None;
  message_ = std::move(message);
}

void ExceptionState::throwEvalError(String message) {
  kind_ = Kind::EvalError;
  code_ = DOMExceptionCode::None;
  message_ = std::move(message);
}

void ExceptionState::throwURIError(String message) {
  kind_ = Kind::URIError;
  code_ = DOMExceptionCode::None;
  message_ = std::move(message);
}

void ExceptionState::rethrowJSException() {
  kind_ = Kind::JSException;
  code_ = DOMExceptionCode::None;
  message_ = String();
}

void ExceptionState::takeFrom(ExceptionState& other) {
  kind_ = other.kind_;
  code_ = other.code_;
  message_ = other.message_;
  other.clear();
}

}  // namespace web
