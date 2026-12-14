#pragma once
//
// Minimal vendored `expected` — a small, correct subset that is call-compatible with
// TartanLlama's tl::expected and std::expected (C++23) for the operations this codebase
// uses. It is deliberately simple (backed by std::variant) rather than feature-complete;
// swap this header for the full tl::expected or std::expected without touching call sites.
//
// Supported: construction from a value or tl::unexpected, has_value()/operator bool,
// value()/error(), operator*/->, value_or(), and the monadic and_then/transform/or_else.
//
#include <type_traits>
#include <utility>
#include <variant>

namespace tl {

template <class E>
class unexpected {
 public:
  unexpected() = delete;
  constexpr explicit unexpected(E e) : error_(std::move(e)) {}

  constexpr const E& error() const& noexcept { return error_; }
  constexpr E& error() & noexcept { return error_; }
  constexpr E&& error() && noexcept { return std::move(error_); }

 private:
  E error_;
};

template <class E>
constexpr unexpected<std::decay_t<E>> make_unexpected(E&& e) {
  return unexpected<std::decay_t<E>>(std::forward<E>(e));
}

template <class T, class E>
class expected {
  static_assert(!std::is_void_v<T>,
                "use expected<std::monostate, E> to represent a void value");

 public:
  using value_type = T;
  using error_type = E;

  constexpr expected() : storage_(std::in_place_index<0>, T{}) {}
  constexpr expected(T v) : storage_(std::in_place_index<0>, std::move(v)) {}         // NOLINT
  constexpr expected(unexpected<E> u)                                                 // NOLINT
      : storage_(std::in_place_index<1>, std::move(u.error())) {}

  constexpr bool has_value() const noexcept { return storage_.index() == 0; }
  constexpr explicit operator bool() const noexcept { return has_value(); }

  constexpr T& value() & { return std::get<0>(storage_); }
  constexpr const T& value() const& { return std::get<0>(storage_); }
  constexpr T&& value() && { return std::get<0>(std::move(storage_)); }

  constexpr E& error() & { return std::get<1>(storage_); }
  constexpr const E& error() const& { return std::get<1>(storage_); }
  constexpr E&& error() && { return std::get<1>(std::move(storage_)); }

  constexpr T& operator*() & { return value(); }
  constexpr const T& operator*() const& { return value(); }
  constexpr T* operator->() { return &value(); }
  constexpr const T* operator->() const { return &value(); }

  template <class U>
  constexpr T value_or(U&& fallback) const& {
    return has_value() ? value() : static_cast<T>(std::forward<U>(fallback));
  }

  // f : (const T&) -> expected<U, E>
  template <class F>
  constexpr auto and_then(F&& f) const& {
    using Ret = std::invoke_result_t<F, const T&>;
    return has_value() ? std::forward<F>(f)(value()) : Ret(unexpected<E>(error()));
  }

  // f : (const T&) -> U   =>   expected<U, E>
  template <class F>
  constexpr auto transform(F&& f) const& {
    using U = std::remove_cv_t<std::remove_reference_t<std::invoke_result_t<F, const T&>>>;
    return has_value() ? expected<U, E>(std::forward<F>(f)(value()))
                       : expected<U, E>(unexpected<E>(error()));
  }

  // f : (const E&) -> expected<T, E>
  template <class F>
  constexpr auto or_else(F&& f) const& {
    return has_value() ? *this : std::forward<F>(f)(error());
  }

 private:
  std::variant<T, E> storage_;
};

}  // namespace tl
