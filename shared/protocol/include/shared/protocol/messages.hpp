#pragma once
#include <cstdint>

#include <shared/types/ids.hpp>
#include <shared/types/price.hpp>
#include <shared/types/quantity.hpp>
#include <shared/types/side.hpp>

// The wire contract between the three apps. These structs are the messages that flow over
// the three connections in the EMSX diagram:
//   UDP multicast  -> MdMessage       (public market data)
//   TCP 1          -> OrderMessage / ReportMessage   (orders + execution reports)
//   TCP 2          -> QueryMessage    (reliable query / snapshot / recovery)
//
// At this stage they are plain, trivially-copyable records. A real framed, endian-defined
// wire encoding is introduced with the networked adapters (Phase 4).
namespace brindco::proto {

// ---- UDP multicast: order-book updates --------------------------------------
enum class MdType : std::uint8_t { Add, Modify, Cancel, Trade };

struct MdMessage {
  ChannelId channel{};
  SeqNum seq{};
  InstrumentId instrument{};
  MdType type{};
  Side side{};
  OrderId book_order{};     // exchange-side resting-order id this update refers to
  Price price{};
  Qty qty{};
  std::int64_t exch_ts_ns{};
};

// ---- TCP 1 outbound: orders -------------------------------------------------
enum class OrdMsgType : std::uint8_t { New, Cancel };

struct OrderMessage {
  ClOrdId clordid{};        // idempotency key
  OrdMsgType type{};
  InstrumentId instrument{};
  Side side{};
  Price price{};
  Qty qty{};
};

// ---- TCP 1 inbound: execution reports ---------------------------------------
enum class ReportType : std::uint8_t { Ack, Reject, PartialFill, Fill, Canceled };

struct ReportMessage {
  ClOrdId clordid{};
  OrderId exch_order{};
  ReportType type{};
  Price fill_price{};
  Qty fill_qty{};
  std::uint64_t exec_id{};   // unique per report (FIX ExecID) — lets the engine de-dup
  std::int64_t exch_ts_ns{};
};

// ---- TCP 2: reliable query / snapshot / recovery ----------------------------
enum class QueryType : std::uint8_t { OrderStatus, Snapshot, Retransmit };

struct QueryMessage {
  QueryType type{};
  ClOrdId clordid{};        // for OrderStatus: "did this order get through?"
  ChannelId channel{};      // for Snapshot/Retransmit: which market-data channel
  SeqNum from_seq{};        // resume point (inclusive)
  SeqNum to_seq{};          // for Retransmit: last sequence to resend (inclusive)
};

}  // namespace brindco::proto
