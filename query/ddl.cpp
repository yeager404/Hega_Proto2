#include "proto2/ddl.h"
#include <cereal/archives/binary.hpp>
#include <cereal/types/string.hpp>
#include <cereal/types/vector.hpp>
#include <sstream>

namespace cereal {
template <class Archive>
void serialize(Archive& ar, proto2::CreateTableRequest& r) {
    ar(r.queryId, r.schema.tableId);
    uint64_t count = r.schema.columns.size();
    ar(count);
    if constexpr (Archive::is_loading::value)
        r.schema.columns.resize(static_cast<size_t>(count));
    for (auto& column : r.schema.columns)
        ar(column.name, column.type, column.maxLength);
}
}

namespace proto2 {
std::vector<uint8_t> CreateTableRequest::serialize() const {
    std::ostringstream out(std::ios::binary);
    cereal::BinaryOutputArchive ar(out);
    ar(*this);
    const auto s = out.str();
    return {s.begin(), s.end()};
}

CreateTableRequest CreateTableRequest::deserialize(const std::vector<uint8_t>& bytes) {
    std::string s(bytes.begin(), bytes.end());
    std::istringstream in(s, std::ios::binary);
    cereal::BinaryInputArchive ar(in);
    CreateTableRequest request;
    ar(request);
    return request;
}
}
