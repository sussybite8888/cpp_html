// ExceptionState: how C++ implementations of web APIs report exceptions
// without C++ exceptions.
//
// Every IDL operation and setter implementation receives an ExceptionState&
// as its last parameter (see ARCHITECTURE.md, "Bindings"). To fail, call
// throwDOMException(code, message) or throwTypeError(message) and return a
// default value; the generated binding converts the recorded exception into
// a JavaScript throw. Callers inside the engine check hadException().
//
// DOMException names follow https://webidl.spec.whatwg.org/#idl-DOMException-error-names.
//
// Kinds (frozen after wave 0): DOMException, the simple JS errors of WebIDL
// §2.8.1 (TypeError, RangeError, SyntaxError, ReferenceError, EvalError,
// URIError), SecurityError (a DOMException the bindings may turn into a
// cross-origin TypeError) and JSException: a JS exception that is already
// pending in the QuickJS context (a callback threw); the bindings leave it
// pending instead of creating a new error, and C++ callers stop and
// propagate (rethrowJSException).
#pragma once

#include <cstdint>
#include <string>

#include "base/string.h"

namespace web {

enum class DOMExceptionCode : uint8_t {
  None = 0,
  IndexSizeError = 1,
  HierarchyRequestError = 3,
  WrongDocumentError = 4,
  InvalidCharacterError = 5,
  NoModificationAllowedError = 7,
  NotFoundError = 8,
  NotSupportedError = 9,
  InUseAttributeError = 10,
  InvalidStateError = 11,
  SyntaxError = 12,
  InvalidModificationError = 13,
  NamespaceError = 14,
  InvalidAccessError = 15,
  TypeMismatchError = 17,
  SecurityError = 18,
  NetworkError = 19,
  AbortError = 20,
  URLMismatchError = 21,
  QuotaExceededError = 22,
  TimeoutError = 23,
  InvalidNodeTypeError = 24,
  DataCloneError = 25,
  // Names without legacy codes (code 0):
  EncodingError = 100,
  NotReadableError,
  UnknownError,
  ConstraintError,
  DataError,
  TransactionInactiveError,
  ReadOnlyError,
  VersionError,
  OperationError,
  NotAllowedError,
  OptOutError,
};

const char* domExceptionName(DOMExceptionCode code);
uint16_t domExceptionLegacyCode(DOMExceptionCode code);
const char* domExceptionDefaultMessage(DOMExceptionCode code);

class ExceptionState {
 public:
  enum class Kind : uint8_t {
    None,
    DOMException,
    TypeError,
    RangeError,
    SecurityError,
    JSException,     // pending exception stays in the QuickJS context
    SyntaxError,     // JS SyntaxError (not the DOMException of that name)
    ReferenceError,
    EvalError,
    URIError,
  };

  ExceptionState() = default;
  ExceptionState(const ExceptionState&) = delete;
  ExceptionState& operator=(const ExceptionState&) = delete;

  bool hadException() const { return kind_ != Kind::None; }
  Kind kind() const { return kind_; }
  DOMExceptionCode code() const { return code_; }
  const String& message() const { return message_; }

  void throwDOMException(DOMExceptionCode code, String message = String());
  void throwTypeError(String message);
  void throwRangeError(String message);
  void throwSecurityError(String message);
  // Simple JS errors (WebIDL §2.8.1).
  void throwSyntaxError(String message);
  void throwReferenceError(String message);
  void throwEvalError(String message);
  void throwURIError(String message);
  // Records that a JS exception is pending in the script context (a JS
  // callback threw); the binding layer rethrows it unchanged.
  void rethrowJSException();
  bool isJSException() const { return kind_ == Kind::JSException; }
  void clear() {
    kind_ = Kind::None;
    code_ = DOMExceptionCode::None;
    message_ = String();
  }
  // Moves the exception out, leaving this state clear.
  void takeFrom(ExceptionState& other);

 private:
  Kind kind_ = Kind::None;
  DOMExceptionCode code_ = DOMExceptionCode::None;
  String message_;
};

// For call sites that cannot propagate (internal callers): logs and drops.
class IgnoredExceptionState : public ExceptionState {};

}  // namespace web
