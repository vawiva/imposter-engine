#pragma once
// SHA-256 (FIPS 180-4) for pack file digests. Pure and thread-safe.

#include <array>
#include <cstdint>
#include <span>
#include <string>

namespace ie::base {

/// Digest of `data`.
std::array<uint8_t, 32> sha256(std::span<const uint8_t> data);
/// Lowercase hex digest of `data` (64 characters), the form pack manifests store.
std::string sha256Hex(std::span<const uint8_t> data);

}  // namespace ie::base
