#pragma once
#include <cassert>
#include <cstddef>
#include <cstring>
#include <span>
#include <type_traits>

// Trivial codec for the message structs. This is a same-architecture, in-memory copy —
// correct for the in-process driver and loopback on one machine, NOT a portable wire
// format (no endian/padding guarantees). A framed, endian-defined encoding replaces this
// at the networked-adapter stage (Phase 4); keeping the seam here is why that swap is local.
namespace brindco::codec {

template <class T>
std::size_t encode(const T& msg, std::span<std::byte> out) {
  static_assert(std::is_trivially_copyable_v<T>, "trivial codec requires a trivially-copyable type");
  assert(out.size() >= sizeof(T));
  std::memcpy(out.data(), &msg, sizeof(T));
  return sizeof(T);
}

template <class T>
T decode(std::span<const std::byte> in) {
  static_assert(std::is_trivially_copyable_v<T>, "trivial codec requires a trivially-copyable type");
  assert(in.size() >= sizeof(T));
  T msg{};
  std::memcpy(&msg, in.data(), sizeof(T));
  return msg;
}

}  // namespace brindco::codec
