#pragma once
#include <cstdint>

namespace brindco {

enum class Side : std::uint8_t { Buy, Sell };

constexpr Side opposite(Side s) { return s == Side::Buy ? Side::Sell : Side::Buy; }

constexpr const char* to_string(Side s) { return s == Side::Buy ? "Buy" : "Sell"; }

}  // namespace brindco
