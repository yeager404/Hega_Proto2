#pragma once

#include "proto2/catalog.h"
#include <cstdint>
#include <string>
#include <vector>

namespace proto2 {

struct CreateTableRequest {
    std::string queryId;
    TableSchema schema;

    std::vector<uint8_t> serialize() const;
    static CreateTableRequest deserialize(const std::vector<uint8_t>& bytes);
};

} // namespace proto2
