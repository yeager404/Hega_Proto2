#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace proto2 {

struct CryptoBundle {
    std::string paramSetId;
    uint64_t plaintextModulus{0};
    uint32_t multiplicativeDepth{0};
    uint32_t ringDimension{0};
    size_t slotCount{0};
    std::string keyId;
    std::vector<uint8_t> cryptoContext;
    std::vector<uint8_t> publicKey;
    std::vector<uint8_t> evalMultKey;

    static CryptoBundle load(const std::string& keysDir);
    std::vector<uint8_t> serialize() const;
    static CryptoBundle deserialize(const std::vector<uint8_t>& bytes);
    bool matches(const CryptoBundle& other) const;
};

} // namespace proto2
