#include "proto2/crypto_bundle.h"
#include <cereal/archives/binary.hpp>
#include <cereal/types/string.hpp>
#include <cereal/types/vector.hpp>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace proto2 {
namespace {
std::vector<uint8_t> readFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("Cannot read crypto material: " + path.string());
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

std::string readText(const std::filesystem::path& path) {
    auto bytes = readFile(path);
    return {bytes.begin(), bytes.end()};
}
}

CryptoBundle CryptoBundle::load(const std::string& keysDir) {
    const std::filesystem::path root(keysDir);
    CryptoBundle bundle;
    bundle.paramSetId = readText(root / "param-set-id.txt");
    while (!bundle.paramSetId.empty() &&
           (bundle.paramSetId.back() == '\n' || bundle.paramSetId.back() == '\r'))
        bundle.paramSetId.pop_back();
    bundle.cryptoContext = readFile(root / "cryptocontext.bin");
    bundle.publicKey = readFile(root / "key-public.bin");
    bundle.evalMultKey = readFile(root / "key-eval-mult.bin");
    bundle.plaintextModulus = 257;
    bundle.multiplicativeDepth = 12;
    bundle.ringDimension = 128;
    bundle.slotCount = 64;
    bundle.keyId = "key-0";
    return bundle;
}

std::vector<uint8_t> CryptoBundle::serialize() const {
    std::ostringstream out(std::ios::binary);
    cereal::BinaryOutputArchive ar(out);
    ar(paramSetId, plaintextModulus, multiplicativeDepth, ringDimension,
       slotCount, keyId, cryptoContext, publicKey, evalMultKey);
    const auto value = out.str();
    return {value.begin(), value.end()};
}

CryptoBundle CryptoBundle::deserialize(const std::vector<uint8_t>& bytes) {
    std::string input(bytes.begin(), bytes.end());
    std::istringstream in(input, std::ios::binary);
    cereal::BinaryInputArchive ar(in);
    CryptoBundle bundle;
    ar(bundle.paramSetId, bundle.plaintextModulus, bundle.multiplicativeDepth,
       bundle.ringDimension, bundle.slotCount, bundle.keyId,
       bundle.cryptoContext, bundle.publicKey, bundle.evalMultKey);
    return bundle;
}

bool CryptoBundle::matches(const CryptoBundle& other) const {
    return paramSetId == other.paramSetId &&
           plaintextModulus == other.plaintextModulus &&
           multiplicativeDepth == other.multiplicativeDepth &&
           ringDimension == other.ringDimension &&
           slotCount == other.slotCount &&
           keyId == other.keyId &&
           cryptoContext == other.cryptoContext &&
           publicKey == other.publicKey &&
           evalMultKey == other.evalMultKey;
}

} // namespace proto2
