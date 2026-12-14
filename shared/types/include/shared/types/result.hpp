#pragma once
#include <variant>

#include <tl/expected.hpp>

namespace brindco {

// Result<T, E> — a value or an error, no exceptions on the expected control-flow paths.
template <class T, class E>
using Result = tl::expected<T, E>;

// Status<E> — success carries no value (the "void" result).
template <class E>
using Status = tl::expected<std::monostate, E>;

// Build an error result:  return err(RiskReject{...});
template <class E>
[[nodiscard]] constexpr tl::unexpected<E> err(E e) {
  return tl::unexpected<E>(std::move(e));
}

// Success value for a Status<E>:  return ok();
[[nodiscard]] constexpr std::monostate ok() { return {}; }

}  // namespace brindco
