#pragma once

#include <cstdint>

namespace proto2 {

// The comparison implementation evaluates values in the positive half of
// the BFV plaintext space for the configured p=257 demonstration parameters.
constexpr int64_t kMinSupportedValue = 0;
constexpr int64_t kMaxSupportedValue = 128;
constexpr unsigned char kMaxSupportedAscii = 127;

} // namespace proto2
