#include "proto2/insert.h"
#include "proto2/crypto_limits.h"
#include <cereal/archives/binary.hpp>
#include <cereal/types/string.hpp>
#include <cereal/types/vector.hpp>
#include <sstream>
#include <stdexcept>

namespace proto2 {

void validateInsert(const InsertStatement& statement,
                    const TableSchema& schema,
                    size_t slotCount) {
    if (statement.tableName != schema.tableId)
        throw std::runtime_error("INSERT table does not match the target schema");
    if (statement.columns.size() != schema.columns.size())
        throw std::runtime_error("INSERT must specify every table column");
    if (statement.rows.empty())
        throw std::runtime_error("INSERT requires at least one row");
    if (statement.rows.size() > slotCount)
        throw std::runtime_error("INSERT row count exceeds one encrypted chunk capacity");

    std::vector<bool> seen(schema.columns.size(), false);
    std::vector<size_t> indexes;
    indexes.reserve(statement.columns.size());
    for (const auto& name : statement.columns) {
        size_t index = 0;
        while (index < schema.columns.size() && schema.columns[index].name != name)
            ++index;
        if (index == schema.columns.size() || seen[index])
            throw std::runtime_error("Unknown or duplicate INSERT column: " + name);
        seen[index] = true;
        indexes.push_back(index);
    }

    for (const auto& row : statement.rows) {
        if (row.size() != statement.columns.size())
            throw std::runtime_error("INSERT row has the wrong number of values");
        for (size_t i = 0; i < row.size(); ++i) {
            const auto& column = schema.columns[indexes[i]];
            const auto& value = row[i];
            if (column.type == DataType::STRING) {
                if (!value.isString || value.stringValue.size() > column.maxLength)
                    throw std::runtime_error("String value for column '" +
                                             column.name + "' exceeds its declared length");
                for (unsigned char character : value.stringValue) {
                    if (character > kMaxSupportedAscii)
                        throw std::runtime_error("Only 7-bit ASCII strings are supported");
                }
            } else {
                if (value.isString || value.intValue < kMinSupportedValue ||
                    value.intValue > kMaxSupportedValue)
                    throw std::runtime_error("Integer value for column '" +
                                             column.name + "' must be in [0, 128]");
            }
        }
    }
}

std::vector<uint8_t> InsertRequest::serialize() const {
    std::ostringstream out(std::ios::binary);
    cereal::BinaryOutputArchive ar(out);
    ar(queryId, tableName, rowCount, columns.size());
    for (const auto& column : columns) {
        const auto& m = column.meta;
        ar(m.tableId, m.columnId, m.partitionId, m.chunkId, m.logicalRowStart,
           m.logicalRowCount, m.paramSetId, m.keyId, m.slotCount,
           m.ciphertextCount, column.ciphertexts.size());
        for (const auto& ciphertext : column.ciphertexts) {
            const auto logicalSize = ciphertext->logicalSize();
            const auto bytes = ciphertext->serialize();
            ar(logicalSize, bytes);
        }
    }
    const auto s = out.str();
    return {s.begin(), s.end()};
}

InsertRequest InsertRequest::deserialize(const std::vector<uint8_t>& bytes,
                                         proto1::FHEKeyContext& ctx) {
    std::string input(bytes.begin(), bytes.end());
    std::istringstream in(input, std::ios::binary);
    cereal::BinaryInputArchive ar(in);
    InsertRequest request;
    size_t columnCount = 0;
    ar(request.queryId, request.tableName, request.rowCount, columnCount);
    request.columns.resize(columnCount);
    for (auto& column : request.columns) {
        auto& m = column.meta;
        size_t ciphertextCount = 0;
        ar(m.tableId, m.columnId, m.partitionId, m.chunkId, m.logicalRowStart,
           m.logicalRowCount, m.paramSetId, m.keyId, m.slotCount,
           m.ciphertextCount, ciphertextCount);
        for (size_t i = 0; i < ciphertextCount; ++i) {
            size_t logicalSize = 0;
            std::vector<uint8_t> ciphertextBytes;
            ar(logicalSize, ciphertextBytes);
            column.ciphertexts.push_back(
                ctx.deserializeWithSize(ciphertextBytes, logicalSize));
        }
    }
    return request;
}

} // namespace proto2
