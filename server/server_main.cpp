// prototype2_server — FHE SQL query server.
//
// Usage: ./prototype2_server [--port PORT] [--data-dir DIR] [--keys-dir DIR]
//
// The server:
//   1. Loads server-side FHE keys (public + eval keys, NO secret key).
//   2. Loads encrypted database from storage.
//   3. Listens for query packages.
//   4. Validates each package.
//   5. Executes encrypted queries using OpenFHE.
//   6. Streams encrypted result batches back to the client.
//
// The server NEVER decrypts data. The secret key is NOT present.

#include "proto2/catalog.h"
#include "proto2/crypto_context.h"
#include "proto2/query_executor.h"
#include "proto2/query_validator.h"
#include "proto2/transport.h"
#include "proto2/ddl.h"
#include "proto2/crypto_bundle.h"
#include "proto1/storage.h"
#include "proto1/fhe_runtime.h"
#include "proto1/ingestion.h"

#include <chrono>
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <unordered_set>

namespace fs = std::filesystem;
using namespace proto2;

static void printUsage(const char* prog) {
    std::cerr << "Usage: " << prog
              << " [--port PORT] [--data-dir DIR] [--keys-dir DIR]\n"
              << "  --port     TCP port to listen on (default: 7777)\n"
              << "  --data-dir Encrypted database directory (default: ./data/database)\n"
              << "  --keys-dir Server FHE keys directory (default: ./data/keys)\n";
}

int main(int argc, char* argv[]) {
    uint16_t    port     = 7777;
    std::string dataDir  = "./data/database";
    std::string keysDir  = "./data/keys";

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--port"     && i+1 < argc) { port    = (uint16_t)std::stoi(argv[++i]); }
        else if (arg == "--data-dir" && i+1 < argc) { dataDir = argv[++i]; }
        else if (arg == "--keys-dir" && i+1 < argc) { keysDir = argv[++i]; }
        else if (arg == "--help") { printUsage(argv[0]); return 0; }
        else { std::cerr << "Unknown argument: " << arg << "\n"; printUsage(argv[0]); return 1; }
    }

    std::cout << "╔══════════════════════════════════════════════════════╗\n"
              << "║  Prototype 2 — FHE SQL Server                       ║\n"
              << "╚══════════════════════════════════════════════════════╝\n\n";

    // ── Load server FHE context (NO secret key) ───────────────────────────
    std::cout << "[Server] Loading FHE keys from: " << keysDir << "\n";
    if (!fs::exists(keysDir)) {
        std::cerr << "[Server] ERROR: Keys directory not found: " << keysDir << "\n"
                  << "         Run the client with --setup first to generate keys.\n";
        return 1;
    }

    std::shared_ptr<ServerCryptoContext> serverCtx;
    try {
        serverCtx = ServerCryptoContext::load(keysDir);
        std::cout << "[Server] FHE context loaded: paramSetId=" << serverCtx->paramSetId()
                  << " slotCount=" << serverCtx->slotCount() << "\n";
    } catch (std::exception& e) {
        std::cerr << "[Server] ERROR loading FHE context: " << e.what() << "\n";
        return 1;
    }

    // ── Load encrypted storage ────────────────────────────────────────────
    std::cout << "[Server] Loading encrypted storage from: " << dataDir << "\n";
    if (!fs::exists(dataDir)) {
        std::cerr << "[Server] ERROR: Data directory not found: " << dataDir << "\n"
                  << "         Run the client with --setup first to ingest data.\n";
        return 1;
    }

    auto storage = proto1::makeFilesystemStorage(dataDir, serverCtx->keyCtxPtr());
    std::cout << "[Server] Storage loaded\n";

    // ── Build catalog ─────────────────────────────────────────────────────
    const auto catalogPath = (fs::path(dataDir) / "catalog.txt").string();
    Catalog catalog = fs::exists(catalogPath)
        ? Catalog::load(catalogPath) : makeEmployeesCatalog();
    if (!catalog.hasTable("employees") || !catalog.hasTable("departments")) {
        auto defaults = makeEmployeesCatalog();
        for (const auto& name : defaults.tableNames())
            if (!catalog.hasTable(name)) catalog.registerTable(defaults.getTable(name));
        catalog.save(catalogPath);
    }
    std::cout << "[Server] Catalog ready\n\n";

    // ── Build query handler ───────────────────────────────────────────────
    QueryValidator validator(catalog, *serverCtx);
    QueryExecutor  executor(serverCtx, storage, catalog);

    auto handler = [&](const QueryPackage& pkg) -> std::vector<EncryptedResultBatch> {
        auto t0 = std::chrono::high_resolution_clock::now();

        // Validate
        std::cout << "[Server] Validating query: " << pkg.queryId << "\n" << std::flush;
        validator.validate(pkg);
        std::cout << "[Server] Validation OK\n" << std::flush;

        // Execute (all FHE, no decryption)
        std::cout << "[Server] Executing encrypted query...\n" << std::flush;
        auto batches = executor.execute(pkg);

        auto t1 = std::chrono::high_resolution_clock::now();
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();

        size_t totalBytes = 0;
        for (auto& b : batches) {
            for (auto& c : b.columns) totalBytes += c.ciphertextBytes.size();
            totalBytes += b.selectionMaskBytes.size();
        }

        std::cout << "[Server] Execution complete: " << batches.size()
                  << " batch(es), " << totalBytes << " ciphertext bytes, "
                  << ms << " ms\n" << std::flush;

        return batches;
    };
    auto createHandler = [&](const CreateTableRequest& request) -> QueryResponse {
        QueryResponse response;
        response.queryId = request.queryId;
        if (catalog.hasTable(request.schema.tableId)) {
            response.errorMessage = "Table already exists: " + request.schema.tableId;
            return response;
        }
        if (request.schema.tableId.empty() || request.schema.columns.empty()) {
            response.errorMessage = "CREATE TABLE requires a name and columns";
            return response;
        }
        std::unordered_set<std::string> columnNames;
        for (const auto& column : request.schema.columns) {
            if (column.name.empty() ||
                !columnNames.insert(column.name).second) {
                response.errorMessage = "CREATE TABLE contains duplicate or empty columns";
                return response;
            }
            if (column.type == DataType::STRING &&
                (column.maxLength == 0 || column.maxLength > 1024)) {
                response.errorMessage = "STRING length must be between 1 and 1024";
                return response;
            }
            if (column.type != DataType::INT64 && column.type != DataType::STRING) {
                response.errorMessage = "Unsupported column type";
                return response;
            }
        }
        catalog.registerTable(request.schema);
        catalog.save(catalogPath);
        response.success = true;
        return response;
    };
    auto insertHandler = [&](const InsertRequest& request) -> QueryResponse {
        QueryResponse response;
        response.queryId = request.queryId;
        if (!catalog.hasTable(request.tableName)) {
            response.errorMessage = "Table not found: " + request.tableName;
            return response;
        }
        const auto& schema = catalog.getTable(request.tableName);
        if (request.rowCount <= 0 ||
            static_cast<uint64_t>(request.rowCount) > serverCtx->slotCount() ||
            request.columns.empty()) {
            response.errorMessage = request.rowCount <= 0
                ? "INSERT requires at least one row"
                : "INSERT row count exceeds one encrypted chunk capacity";
            return response;
        }
        const auto expectedChunkId = [&]() {
            uint32_t next = 0;
            for (const auto& column : request.columns)
                for (const auto& meta : storage->listChunks(request.tableName,
                                                              column.meta.columnId))
                    next = std::max(next, meta.chunkId + 1);
            return next;
        }();
        const auto expectedRowStart = [&]() -> int64_t {
            int64_t next = 0;
            for (const auto& column : request.columns) {
                const auto chunks = storage->listChunks(request.tableName,
                                                         column.meta.columnId);
                for (const auto& meta : chunks)
                    next = std::max(next, meta.logicalRowStart + meta.logicalRowCount);
            }
            return next;
        }();
        std::unordered_set<std::string> seen;
        std::unordered_set<std::string> expected;
        for (const auto& schemaColumn : schema.columns) {
            const size_t width = schemaColumn.type == DataType::STRING
                ? schemaColumn.maxLength : 1;
            for (size_t position = 0; position < width; ++position)
                expected.insert(schemaColumn.type == DataType::STRING
                    ? proto1::stringPhysicalColumn(schemaColumn.name, position)
                    : schemaColumn.name);
        }
        for (auto& column : request.columns) {
            if (!expected.count(column.meta.columnId)) {
                response.errorMessage = "Unknown INSERT column: " + column.meta.columnId;
                return response;
            }
            if (!seen.insert(column.meta.columnId).second ||
                column.meta.tableId != request.tableName ||
                column.meta.logicalRowCount != request.rowCount ||
                column.meta.slotCount != serverCtx->slotCount() ||
                column.meta.paramSetId != serverCtx->paramSetId() ||
                column.ciphertexts.size() != 1) {
                response.errorMessage = "Invalid encrypted INSERT column metadata";
                return response;
            }
        }
        if (seen.size() != expected.size()) {
            response.errorMessage = "INSERT must include every table column";
            return response;
        }
        for (const auto& column : request.columns) {
            auto storedColumn = column;
            storedColumn.meta.chunkId = expectedChunkId;
            storedColumn.meta.logicalRowStart = expectedRowStart;
            storage->putChunk(storedColumn);
        }
        response.success = true;
        return response;
    };

    // ── Start server ──────────────────────────────────────────────────────
    TcpServerTransport server(port, handler, createHandler, insertHandler,
                              serverCtx->keyCtxPtr(), CryptoBundle::load(keysDir));
    std::cout << "[Server] Started\n";
    server.serve(); // blocks

    return 0;
}
