// prototype2_client — FHE SQL terminal client.
//
// Usage:
//   ./prototype2_client [--host HOST] [--port PORT]
//                       [--keys-dir DIR] [--data-dir DIR]
//                       [--setup]
//
// --setup: generate FHE keys, encrypt the employees dataset, save to disk.
//          Must be run before starting the server.
//
// The secret key NEVER leaves the client.

#include "proto2/ast.h"
#include "proto2/catalog.h"
#include "proto2/crypto_context.h"
#include "proto2/metrics.h"
#include "proto2/parser.h"
#include "proto2/planner.h"
#include "proto2/query_encryptor.h"
#include "proto2/query_package.h"
#include "proto2/result_decoder.h"
#include "proto2/semantic.h"
#include "proto2/transport.h"
#include "proto2/ddl.h"
#include "proto2/insert.h"
#include "proto2/crypto_limits.h"
#include "proto2/crypto_bundle.h"
#include "proto1/fhe_runtime.h"
#include "proto1/ingestion.h"
#include "proto1/storage.h"
#include "proto1/catalog.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace proto2;
using Clock = std::chrono::high_resolution_clock;

// ── Setup ─────────────────────────────────────────────────────────────────
static void runSetup(const std::string& keysDir, const std::string& dataDir) {
    std::cout << "╔══════════════════════════════════════════════════════╗\n"
              << "║  Prototype 2 — Setup                                ║\n"
              << "╚══════════════════════════════════════════════════════╝\n\n";

    proto1::FHEParameterSet params;
    params.id                  = "bfv-257-depth12";
    params.plaintextModulus    = 257;
    params.multiplicativeDepth = 12;
    params.ringDimension       = 128;

    auto t0 = Clock::now();
    const bool keysExist = fs::exists(fs::path(keysDir) / "cryptocontext.bin") &&
                           fs::exists(fs::path(keysDir) / "key-public.bin") &&
                           fs::exists(fs::path(keysDir) / "key-eval-mult.bin") &&
                           fs::exists(fs::path(keysDir) / "client/key-private.bin");
    const bool dataExists = fs::exists(dataDir) &&
        fs::directory_iterator(dataDir) != fs::directory_iterator{};
    const bool anyKeyMaterial = fs::exists(keysDir) &&
        (fs::exists(fs::path(keysDir) / "cryptocontext.bin") ||
         fs::exists(fs::path(keysDir) / "key-public.bin") ||
         fs::exists(fs::path(keysDir) / "key-eval-mult.bin") ||
         fs::exists(fs::path(keysDir) / "client/key-private.bin"));
    if (anyKeyMaterial && !keysExist)
        throw std::runtime_error(
            "An incomplete keyset exists; refusing to replace key material");
    if (!keysExist && dataExists)
        throw std::runtime_error(
            "Encrypted data exists but the complete keyset is missing; "
            "refusing to generate a new keyset");
    std::shared_ptr<ClientCryptoContext> clientCtx;
    if (keysExist) {
        std::cout << "[Setup] Existing FHE keys found; reusing them.\n";
        clientCtx = ClientCryptoContext::load(keysDir);
    } else {
        std::cout << "[Setup] Generating FHE keys (BFV p=257 depth=12 N=128)...\n";
        clientCtx = ClientCryptoContext::create(params);
        fs::create_directories(keysDir);
        clientCtx->saveKeys(keysDir);
    }
    auto t1 = Clock::now();
    std::cout << "[Setup] Key generation: "
              << std::chrono::duration_cast<std::chrono::milliseconds>(t1-t0).count()
              << " ms\n";
    std::cout << "[Setup] Slot count: " << clientCtx->slotCount() << "\n";

    std::cout << "[Setup] Server keys saved to: " << keysDir << "\n";

    const fs::path bundledCsv = fs::path(PROTO2_SOURCE_DIR) / "data.csv";
    if (!fs::exists(bundledCsv)) {
        throw std::runtime_error("Dataset not found: " + bundledCsv.string());
    }

    auto tmpCsv = fs::temp_directory_path() / "proto2_employees.csv";
    fs::copy_file(bundledCsv, tmpCsv, fs::copy_options::overwrite_existing);

    proto1::TableSchema schema{"employees",
        {{"id",            proto1::DataType::INT64},
         {"age",           proto1::DataType::INT64},
         {"salary",        proto1::DataType::INT64},
        {"department_id", proto1::DataType::INT64},
        {"name",          proto1::DataType::STRING, 16}}};

    fs::create_directories(dataDir);
    auto storage = proto1::makeFilesystemStorage(dataDir, clientCtx->keyCtxPtr());

    auto t2 = Clock::now();
    const bool employeesStored = fs::exists(fs::path(dataDir) / "employees" / "id");
    const bool departmentsStored = fs::exists(fs::path(dataDir) / "departments" / "id");
    Catalog catalog = fs::exists(fs::path(dataDir) / "catalog.txt")
        ? Catalog::load((fs::path(dataDir) / "catalog.txt").string())
        : makeEmployeesCatalog();
    if (!employeesStored) {
        std::cout << "[Setup] Encrypting employees dataset...\n";
        proto1::ingestCSV(tmpCsv.string(), schema, 1, clientCtx->keyCtx(), *storage);
    }
    const auto departmentsCsv = fs::path(PROTO2_SOURCE_DIR) / "departments.csv";
    if (!fs::exists(departmentsCsv))
        throw std::runtime_error("Dataset not found: " + departmentsCsv.string());
    proto1::TableSchema departmentSchema{"departments",
        {{"id", proto1::DataType::INT64},
         {"department_name", proto1::DataType::STRING, 16}}};
    auto departmentsTmp = fs::temp_directory_path() / "proto2_departments.csv";
    fs::copy_file(departmentsCsv, departmentsTmp,
                  fs::copy_options::overwrite_existing);
    if (!departmentsStored)
        proto1::ingestCSV(departmentsTmp.string(), departmentSchema, 1,
                          clientCtx->keyCtx(), *storage);
    catalog = makeEmployeesCatalog();
    if (fs::exists(fs::path(dataDir) / "catalog.txt")) {
        auto persisted = Catalog::load((fs::path(dataDir) / "catalog.txt").string());
        for (const auto& name : persisted.tableNames())
            if (!catalog.hasTable(name))
                catalog.registerTable(persisted.getTable(name));
    }
    catalog.save((fs::path(dataDir) / "catalog.txt").string());
    fs::remove(departmentsTmp);
    auto t3 = Clock::now();
    std::cout << "[Setup] Encryption + storage: "
              << std::chrono::duration_cast<std::chrono::milliseconds>(t3-t2).count()
              << " ms\n";

    fs::remove(tmpCsv);

    std::cout << "\n[Setup] Complete.\n"
              << "  Keys: " << keysDir << "\n"
              << "  Data: " << dataDir << "\n\n"
              << "  Start server:  ./prototype2_server --keys-dir " << keysDir
              << " --data-dir " << dataDir << "\n"
              << "  Start client:  ./prototype2_client --keys-dir " << keysDir << "\n\n";
}

// ── Query ID ──────────────────────────────────────────────────────────────
static std::string makeQueryId() {
    static std::mt19937 rng(std::random_device{}());
    static std::uniform_int_distribution<uint32_t> dist(0, 0xFFFFFFFF);
    std::ostringstream oss;
    oss << std::hex << std::setfill('0')
        << std::setw(8) << dist(rng) << std::setw(8) << dist(rng);
    return oss.str();
}

// ── Result printer ────────────────────────────────────────────────────────
static void printResult(const std::vector<std::string>& cols,
                         const std::vector<ResultRow>& rows) {
    if (rows.empty()) { std::cout << "(0 rows)\n"; return; }

    std::vector<size_t> widths;
    for (auto& c : cols) widths.push_back(c.size());
    for (auto& row : rows)
        for (size_t i = 0; i < cols.size(); ++i) {
            auto it = row.values.find(cols[i]);
            auto sit = row.stringValues.find(cols[i]);
            if (it != row.values.end())
                widths[i] = std::max(widths[i], std::to_string(it->second).size());
            if (sit != row.stringValues.end())
                widths[i] = std::max(widths[i], sit->second.size());
        }

    for (size_t i = 0; i < cols.size(); ++i) {
        if (i) std::cout << " | ";
        std::cout << std::setw((int)widths[i]) << std::left << cols[i];
    }
    std::cout << "\n";
    for (size_t i = 0; i < cols.size(); ++i) {
        if (i) std::cout << "-+-";
        std::cout << std::string(widths[i], '-');
    }
    std::cout << "\n";
    for (auto& row : rows) {
        for (size_t i = 0; i < cols.size(); ++i) {
            if (i) std::cout << " | ";
            auto it = row.values.find(cols[i]);
            auto sit = row.stringValues.find(cols[i]);
            std::string val = it != row.values.end()
                ? std::to_string(it->second)
                : (sit != row.stringValues.end() ? sit->second : "NULL");
            std::cout << std::setw((int)widths[i]) << std::left << val;
        }
        std::cout << "\n";
    }
    std::cout << "(" << rows.size() << " row" << (rows.size()==1?"":"s") << ")\n";
}

// ── Plaintext reference ───────────────────────────────────────────────────
#if 0
// Disabled until plaintext verification is loaded from the same CSV sources
// and supports every query shape, including JOINs.
struct PlainRow { int64_t id, age, salary, department_id; const char* name; };
static const PlainRow PLAIN_DATA[11] = {
    {1,2,5,1,"Alice"},{2,3,6,1,"Bob"},{3,4,7,2,"Carol"},
    {4,5,8,2,"David"},{5,6,9,3,"Eve"},{6,7,10,3,"Frank"},
    {7,8,11,4,"Grace"},{8,9,12,4,"Heidi"},{9,10,13,5,"Ivan"},
    {10,11,14,5,"Judy"},{11,21,13,2,"Karl"}
};

static int64_t getField(const PlainRow& r, const std::string& col) {
    if (col=="id")            return r.id;
    if (col=="age")           return r.age;
    if (col=="salary")        return r.salary;
    if (col=="department_id") return r.department_id;
    throw std::runtime_error("Unknown column: "+col);
}

static std::string getStringField(const PlainRow& r, const std::string& col) {
    if (col == "name") return r.name;
    throw std::runtime_error("Unknown string column: " + col);
}

static bool evalPlain(const ASTExpr& e, const PlainRow& r) {
    switch (e.kind) {
        case ASTExprKind::Equal:
        case ASTExprKind::NotEqual: {
            const ASTExpr& column = e.left->kind == ASTExprKind::ColumnRef
                ? *e.left : *e.right;
            const ASTExpr& literal = e.left->kind == ASTExprKind::StringLiteral
                ? *e.left : *e.right;
            if (column.kind == ASTExprKind::ColumnRef &&
                literal.kind == ASTExprKind::StringLiteral) {
                const bool equal =
                    getStringField(r, column.columnName) == literal.stringValue;
                return e.kind == ASTExprKind::Equal ? equal : !equal;
            }
            if (e.kind == ASTExprKind::Equal)
                return getField(r,e.left->columnName)==e.right->intValue;
            return getField(r,e.left->columnName)!=e.right->intValue;
        }
        case ASTExprKind::GreaterThan:  return getField(r,e.left->columnName)> e.right->intValue;
        case ASTExprKind::LessThan:     return getField(r,e.left->columnName)< e.right->intValue;
        case ASTExprKind::GreaterEqual: return getField(r,e.left->columnName)>=e.right->intValue;
        case ASTExprKind::LessEqual:    return getField(r,e.left->columnName)<=e.right->intValue;
        case ASTExprKind::And:  return evalPlain(*e.left,r) && evalPlain(*e.right,r);
        case ASTExprKind::Or:   return evalPlain(*e.left,r) || evalPlain(*e.right,r);
        case ASTExprKind::Not:  return !evalPlain(*e.left,r);
        default: throw std::runtime_error("evalPlain: unsupported kind");
    }
}

static std::vector<ResultRow> executePlaintext(const SelectStatement& stmt) {
    std::vector<ResultRow> result;
    for (auto& row : PLAIN_DATA) {
        if (stmt.whereClause && !evalPlain(*stmt.whereClause, row)) continue;
        ResultRow r;
        if (stmt.projections.empty()) {
            r.values["id"]=row.id; r.values["age"]=row.age;
            r.values["salary"]=row.salary; r.values["department_id"]=row.department_id;
            r.stringValues["name"] = row.name;
        } else {
            for (auto& c : stmt.projections) {
                if (c == "name") r.stringValues[c] = row.name;
                else r.values[c] = getField(row,c);
            }
        }
        result.push_back(std::move(r));
    }
    
    // Apply ORDER BY and LIMIT
    ResultDecoder::applySortAndLimit(result, stmt.orderByColumns, stmt.limitCount);
    
    return result;
}
#endif

// ── Main query pipeline ───────────────────────────────────────────────────
static void executeQuery(const std::string& sql,
                          ClientCryptoContext& clientCtx,
                          QueryTransport& transport,
                          const Catalog& catalog) {
    ClientMetrics metrics;
    auto tTotal = Clock::now();

    // Parse
    auto t0 = Clock::now();
    SelectStatement stmt;
    try { SQLParser p; stmt = p.parse(sql); }
    catch (ParseError& e) { std::cout << "Error: " << e.what() << "\n"; return; }
    metrics.parseMs = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-t0).count();

    // Semantic analysis
    t0 = Clock::now();
    const TableSchema* schema = nullptr;
    try { SemanticAnalyzer a(catalog); schema = &a.analyze(stmt); }
    catch (SemanticError& e) { std::cout << "Error: " << e.what() << "\n"; return; }
    metrics.semanticMs = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-t0).count();

    // Plan
    t0 = Clock::now();
    auto logPlan  = LogicalPlanner().plan(stmt, *schema);
    auto physPlan = PhysicalPlanner().plan(*logPlan);
    metrics.planMs = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-t0).count();

    // Encrypt literals
    t0 = Clock::now();
    FHEParamsMeta fheMeta;
    fheMeta.paramSetId = clientCtx.paramSetId();
    fheMeta.slotCount  = clientCtx.slotCount();
    fheMeta.keyId      = "key-0";

    auto ctxPtr = std::make_shared<ClientCryptoContext>(clientCtx.keyCtxPtr());
    QueryEncryptor enc(ctxPtr);
    auto pkg = enc.encrypt(stmt, physPlan, catalog, fheMeta);
    pkg.queryId = makeQueryId();
    metrics.encryptMs = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-t0).count();

    // Serialize
    t0 = Clock::now();
    auto pkgBytes = pkg.serialize();
    metrics.serializeMs     = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-t0).count();
    metrics.queryPackageBytes = pkgBytes.size();

    std::cout << "\n[Query ID] " << pkg.queryId << "\n"
              << "[Plan]     table=" << physPlan.tableName
              << " scan=" << physPlan.scanColumns.size()
              << " project=" << physPlan.projectColumns.size()
              << " filter=" << (physPlan.hasFilter?"yes":"no") << "\n"
              << "[Literals] " << pkg.encryptedLiterals.size() << " encrypted\n"
              << "[Package]  " << pkgBytes.size() << " bytes\n";

    // Send to server
    std::vector<EncryptedResultBatch> batches;
    t0 = Clock::now();
    QueryResponse resp;
    try { resp = transport.sendQuery(pkg, batches); }
    catch (std::exception& e) { std::cout << "Error: Network: " << e.what() << "\n"; return; }
    auto netMs = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-t0).count();
    metrics.networkUpMs = metrics.networkDownMs = netMs / 2;

    if (!resp.success) { std::cout << "Error: Server: " << resp.errorMessage << "\n"; return; }

    metrics.batchCount = resp.batchCount;
    for (auto& b : batches) {
        for (auto& c : b.columns) metrics.resultBytesReceived += c.ciphertextBytes.size();
        metrics.resultBytesReceived += b.selectionMaskBytes.size();
    }

    // Decrypt
    t0 = Clock::now();
    ResultDecoder decoder(ctxPtr);
    std::vector<ResultRow> allRows;
    for (auto& batch : batches) {
        auto rows = decoder.decode(batch);
        allRows.insert(allRows.end(), rows.begin(), rows.end());
    }
    metrics.decryptMs = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-t0).count();

    // Apply ORDER BY and LIMIT (client-side post-processing)
    ResultDecoder::applySortAndLimit(allRows, stmt.orderByColumns, stmt.limitCount);

    metrics.totalMs = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-tTotal).count();

    std::cout << "\n";
    // Display only originally requested columns (not ORDER BY columns added for sorting)
    std::vector<std::string> displayCols = stmt.projections.empty() 
        ? physPlan.projectColumns  // SELECT * case - show all
        : stmt.projections;        // Show only originally requested columns
    printResult(displayCols, allRows);

    // Plaintext verification is disabled. All query results shown above come
    // from decrypting the server's encrypted result batches.

    metrics.print();
}

static void executeCreateTable(const std::string& sql,
                               TcpClientTransport& transport,
                               Catalog& catalog,
                               const std::string& catalogPath) {
    CreateTableStatement statement = SQLParser().parseCreateTable(sql);
    if (catalog.hasTable(statement.schema.tableId)) {
        std::cout << "Error: Table already exists: "
                  << statement.schema.tableId << "\n";
        return;
    }
    CreateTableRequest request;
    request.queryId = makeQueryId();
    request.schema = statement.schema;
    std::cout << "\n[DDL] Creating table " << request.schema.tableId << "...\n";
    auto response = transport.sendCreateTable(request);
    if (!response.success) {
        std::cout << "Error: Server: " << response.errorMessage << "\n";
        return;
    }
    catalog.registerTable(request.schema);
    catalog.save(catalogPath);
    std::cout << "[DDL] Table created: " << request.schema.tableId << "\n";
}

static void executeInsert(const std::string& sql,
                          ClientCryptoContext& clientCtx,
                          TcpClientTransport& transport,
                          const Catalog& catalog) {
    const auto statement = SQLParser().parseInsert(sql);
    if (!catalog.hasTable(statement.tableName))
        throw ParseError("Table not found: " + statement.tableName);
    const auto& schema = catalog.getTable(statement.tableName);
    try {
        validateInsert(statement, schema, clientCtx.slotCount());
    } catch (const std::runtime_error& error) {
        throw ParseError(error.what());
    }

    std::vector<size_t> columnIndexes;
    for (const auto& name : statement.columns) {
        size_t index = 0;
        while (index < schema.columns.size() && schema.columns[index].name != name)
            ++index;
        columnIndexes.push_back(index);
    }

    int64_t insertedRows = 0;
    for (const auto& row : statement.rows) {
        InsertRequest request;
        request.queryId = makeQueryId();
        request.tableName = statement.tableName;
        request.rowCount = 1;

        for (size_t physicalIndex = 0; physicalIndex < schema.columns.size(); ++physicalIndex) {
            const auto& column = schema.columns[physicalIndex];
            const auto source = std::find(columnIndexes.begin(), columnIndexes.end(),
                                          physicalIndex);
            if (source == columnIndexes.end())
                throw ParseError("INSERT column mapping is incomplete");
            const size_t sourceIndex = static_cast<size_t>(
                std::distance(columnIndexes.begin(), source));
            const size_t width = column.type == DataType::STRING ? column.maxLength : 1;
            for (size_t position = 0; position < width; ++position) {
                proto1::PlaintextVector values;
                const auto& value = row[sourceIndex];
                int64_t encoded = 0;
                if (column.type == DataType::STRING) {
                    if (position < value.stringValue.size())
                        encoded = static_cast<unsigned char>(value.stringValue[position]);
                } else {
                    encoded = value.intValue;
                }
                values.values.push_back(encoded);
                values.values.resize(clientCtx.slotCount(), 0);

                proto1::EncryptedColumnChunk chunk;
                chunk.meta.tableId = statement.tableName;
                chunk.meta.columnId = column.type == DataType::STRING
                    ? proto1::stringPhysicalColumn(column.name, position) : column.name;
                chunk.meta.paramSetId = clientCtx.paramSetId();
                chunk.meta.keyId = "key-0";
                chunk.meta.slotCount = clientCtx.slotCount();
                chunk.meta.ciphertextCount = 1;
                chunk.meta.logicalRowCount = request.rowCount;
                chunk.ciphertexts.push_back(clientCtx.keyCtxPtr()->encrypt(values));
                request.columns.push_back(std::move(chunk));
            }
        }

        const auto response = transport.sendInsert(request);
        if (!response.success)
            throw std::runtime_error("Server: " + response.errorMessage);
        ++insertedRows;
    }
    std::cout << "[DML] Inserted " << insertedRows << " row(s) into "
              << statement.tableName << "\n";
}

static bool hasStatementTerminator(const std::string& sql) {
    bool inString = false;
    for (size_t i = 0; i < sql.size(); ++i) {
        if (sql[i] != '\'') continue;
        if (inString && i + 1 < sql.size() && sql[i + 1] == '\'') {
            ++i;
            continue;
        }
        inString = !inString;
    }
    return !inString && sql.find(';') != std::string::npos;
}

// ── main ──────────────────────────────────────────────────────────────────
int main(int argc, char* argv[]) {
    std::string host    = "127.0.0.1";
    uint16_t    port    = 7777;
    std::string keysDir = "./data/keys";
    std::string dataDir = "./data/database";
    bool        setup   = false;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if      (arg=="--host"     && i+1<argc) host    = argv[++i];
        else if (arg=="--port"     && i+1<argc) port    = (uint16_t)std::stoi(argv[++i]);
        else if (arg=="--keys-dir" && i+1<argc) keysDir = argv[++i];
        else if (arg=="--data-dir" && i+1<argc) dataDir = argv[++i];
        else if (arg=="--setup")                setup   = true;
        else if (arg=="--help") {
            std::cout << "Usage: " << argv[0]
                      << " [--host H] [--port P] [--keys-dir D] [--data-dir D] [--setup]\n";
            return 0;
        }
    }

    if (setup) { runSetup(keysDir, dataDir); return 0; }

    std::cout << "╔══════════════════════════════════════════════════════╗\n"
              << "║  Prototype 2 — FHE SQL Client                       ║\n"
              << "╚══════════════════════════════════════════════════════╝\n\n";

    if (!fs::exists(keysDir)) {
        std::cerr << "Error: Keys directory not found: " << keysDir << "\n"
                  << "       Run with --setup first.\n";
        return 1;
    }

    std::shared_ptr<ClientCryptoContext> clientCtx;
    try {
        clientCtx = ClientCryptoContext::load(keysDir);
        std::cout << "[Client] FHE context loaded: paramSetId=" << clientCtx->paramSetId()
                  << " slotCount=" << clientCtx->slotCount() << "\n";
    } catch (std::exception& e) {
        std::cerr << "Error loading FHE context: " << e.what() << "\n";
        return 1;
    }

    const auto catalogPath = (fs::path(dataDir) / "catalog.txt").string();
    Catalog catalog = fs::exists(catalogPath)
        ? Catalog::load(catalogPath) : makeEmployeesCatalog();
    if (!catalog.hasTable("employees") || !catalog.hasTable("departments")) {
        auto defaults = makeEmployeesCatalog();
        for (const auto& name : defaults.tableNames())
            if (!catalog.hasTable(name)) catalog.registerTable(defaults.getTable(name));
    }
    fs::create_directories(dataDir);
    catalog.save(catalogPath);
    CryptoBundle cryptoBundle = CryptoBundle::load(keysDir);
    TcpClientTransport transport(host, port, std::move(cryptoBundle));

    std::cout << "[Client] Server: " << host << ":" << port << "\n"
              << "[Client] Type SQL queries. 'exit' or Ctrl-D to quit.\n\n";

    std::string line, sql;
    while (true) {
        std::cout << (sql.empty() ? "SQL> " : "  -> ") << std::flush;
        if (!std::getline(std::cin, line)) break;

        while (!line.empty() && std::isspace((unsigned char)line.back())) line.pop_back();
        if (line=="exit"||line=="quit") break;
        if (line.empty()) continue;

        sql += (sql.empty() ? "" : " ") + line;
        if (!hasStatementTerminator(sql)) continue;

        try {
            if (SQLParser::isCreateTable(sql))
                executeCreateTable(sql, transport, catalog, catalogPath);
            else if (SQLParser::isInsert(sql))
                executeInsert(sql, *clientCtx, transport, catalog);
            else {
                SQLParser testParser;
                testParser.parse(sql);
                executeQuery(sql, *clientCtx, transport, catalog);
            }
            sql.clear();
        } catch (ParseError& e) {
            std::string msg = e.what();
            std::cout << "Error: " << msg << "\n";
            sql.clear();
        } catch (const std::exception& e) {
            std::cout << "Error: " << e.what() << "\n";
            sql.clear();
        }
    }

    std::cout << "\nGoodbye.\n";
    return 0;
}
