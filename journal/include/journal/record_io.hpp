#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace brindco {

// The on-disk frame header shared by every journal writer. Layout (little-endian, as written
// on this platform): [u64 seq][i64 timestamp_ns][u16 type][u32 payload_len], immediately
// followed by payload_len bytes. Kept here so the group-commit journal, the L2 output
// pipeline's journal thread, and the replay/reader all serialize exactly the same bytes.
inline constexpr std::size_t kJournalHeaderSize = 8 + 8 + 2 + 4;  // 22 bytes

inline std::array<std::byte, kJournalHeaderSize> encode_journal_header(std::uint64_t seq,
                                                                       std::int64_t timestamp_ns,
                                                                       std::uint16_t type,
                                                                       std::uint32_t payload_len) {
  std::array<std::byte, kJournalHeaderSize> hdr{};
  std::memcpy(hdr.data() + 0, &seq, 8);
  std::memcpy(hdr.data() + 8, &timestamp_ns, 8);
  std::memcpy(hdr.data() + 16, &type, 2);
  std::memcpy(hdr.data() + 18, &payload_len, 4);
  return hdr;
}

// L3 (mmap) framing. The mmap journal lives in a PREALLOCATED, zero-filled file, so replay
// cannot stop at a plain EOF — it must recognise the first byte of unwritten tail. Every L3
// frame therefore begins with a nonzero magic that the zero-filled tail can never match:
//
//   [u32 magic][u64 seq][i64 timestamp_ns][u16 type][u32 payload_len][payload...]
//
// Replay walks frames while the magic matches and the frame lies wholly within the file; the
// first mismatch (a zero magic in the tail, or a short/torn final frame after a crash) ends the
// log. This is deliberately lean: a production WAL would add a per-record checksum to detect a
// torn record whose magic survived — noted, not implemented, because L3's events are fixed-size
// (sizeof(EngineEvent)) which already makes a torn frame easy to spot by its length.
inline constexpr std::uint32_t kMmapRecordMagic = 0xB19D0C01u;  // nonzero; absent in the zero tail
inline constexpr std::size_t kMmapFrameHeaderSize = 4 + kJournalHeaderSize;  // magic + header = 26

}  // namespace brindco
