#pragma once

#include "proto1/encrypted_batch.h"
#include "proto2/ast.h"
#include <cstdint>
#include <vector>
#include <string>

namespace proto2 {

void validateInsert(const InsertStatement& statement,
                    const TableSchema& schema,
                    size_t slotCount);

struct InsertRequest {
    std::string queryId;
    std::string tableName;
    int64_t rowCount{0};
    std::vector<proto1::EncryptedColumnChunk> columns;

    std::vector<uint8_t> serialize() const;
    static InsertRequest deserialize(const std::vector<uint8_t>& bytes,
                                     proto1::FHEKeyContext& ctx);
};

} // namespace proto2
