#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace gw::crypto {

using Hash32 = std::array<uint8_t, 32>;

// Keccak-256 with the original 0x01 padding, as used by Ethereum/EIP-712.
// (NIST SHA3-256 uses 0x06 and gives different output.)
Hash32 keccak256(const uint8_t* data, size_t len);

inline Hash32 keccak256(std::string_view s) {
  return keccak256(reinterpret_cast<const uint8_t*>(s.data()), s.size());
}

// Same sponge with a caller-chosen domain byte; exposed so the self-test can
// check the permutation against NIST SHA3-256 vectors (pad = 0x06).
Hash32 keccak256_pad(const uint8_t* data, size_t len, uint8_t pad);

}  // namespace gw::crypto
