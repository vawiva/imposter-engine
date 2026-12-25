#pragma once
// Result<T> and Error: the error channel across module boundaries (no exceptions leave a library).

#include <optional>
#include <string>
#include <utility>
#include <variant>

namespace ie::base {

/// A failure with a user-readable message that says what happened (and, where it helps, what to do).
struct Error {
  std::string message;
};

/// Either a value of type T or an Error. Not thread-safe to mutate concurrently; plain value type.
template <class T>
class [[nodiscard]] Result {
 public:
  Result(T value) : v_(std::move(value)) {}         // NOLINT(google-explicit-constructor): implicit by design
  Result(Error error) : v_(std::move(error)) {}     // NOLINT(google-explicit-constructor)
  explicit operator bool() const { return v_.index() == 0; }
  /// The value. Precondition: the result is ok.
  T& value() & { return std::get<0>(v_); }
  const T& value() const& { return std::get<0>(v_); }
  T&& value() && { return std::get<0>(std::move(v_)); }
  /// The error. Precondition: the result is not ok.
  const Error& error() const { return std::get<1>(v_); }
  T* operator->() { return &value(); }
  const T* operator->() const { return &value(); }
  T& operator*() & { return value(); }
  const T& operator*() const& { return value(); }

 private:
  std::variant<T, Error> v_;
};

/// Result without a value: success or an Error.
template <>
class [[nodiscard]] Result<void> {
 public:
  Result() = default;
  Result(Error error) : e_(std::move(error)) {}  // NOLINT(google-explicit-constructor)
  explicit operator bool() const { return !e_.has_value(); }
  /// The error. Precondition: the result is not ok.
  const Error& error() const { return *e_; }

 private:
  std::optional<Error> e_;
};

/// Shorthand for building an Error result: `return fail("...")`.
inline Error fail(std::string message) { return Error{std::move(message)}; }

}  // namespace ie::base

/// Returns the error of a failed Result<...> expression from the enclosing function.
#define IE_TRY(expr)                              \
  do {                                            \
    if (auto ieTryResult_ = (expr); !ieTryResult_) \
      return ieTryResult_.error();                \
  } while (0)

#define IE_CONCAT_INNER(a, b) a##b
#define IE_CONCAT(a, b) IE_CONCAT_INNER(a, b)
/// Declares `decl` from the value of a Result expression, or returns its error.
#define IE_TRY_ASSIGN(decl, expr) IE_TRY_ASSIGN_IMPL(IE_CONCAT(ieTryValue_, __LINE__), decl, expr)
#define IE_TRY_ASSIGN_IMPL(tmp, decl, expr) \
  auto tmp = (expr);                        \
  if (!tmp) return tmp.error();             \
  decl = std::move(tmp).value()
