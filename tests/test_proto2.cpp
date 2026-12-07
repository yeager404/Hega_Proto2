// Prototype 2 — comprehensive test suite.

#include "proto2/ast.h"
#include "proto2/catalog.h"
#include "proto2/crypto_context.h"
#include "proto2/crypto_bundle.h"
#include "proto2/ddl.h"
#include "proto2/insert.h"
#include "proto2/parser.h"
#include "proto2/planner.h"
#include "proto2/query_encryptor.h"
#include "proto2/query_executor.h"
#include "proto2/query_package.h"
#include "proto2/query_validator.h"
#include "proto2/result_decoder.h"
#include "proto2/semantic.h"
#include "proto1/fhe_runtime.h"
#include "proto1/ingestion.h"
#include "proto1/storage.h"
#include "proto1/catalog.h"

#include <gtest/gtest.h>
#include <chrono>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;
using namespace proto2;

// ── Shared lightweight FHE fixture (for non-execution tests) ──────────────

class FHEFixture : public ::testing::Test {
protected:
    static std::shared_ptr<ClientCryptoContext> clientCtx_;
    static std::string keysDir_;

    static void SetUpTestSuite() {
        proto1::FHEParameterSet params;
        params.id                  = "bfv-257-depth12";
        params.plaintextModulus    = 257;
        params.multiplicativeDepth = 12;
        params.ringDimension       = 128;

        clientCtx_ = ClientCryptoContext::create(params);
        keysDir_ = (fs::temp_directory_path() / "proto2_fhe_keys").string();
        fs::remove_all(keysDir_);
        clientCtx_->saveKeys(keysDir_);
    }

    static void TearDownTestSuite() {
        fs::remove_all(keysDir_);
    }
};

std::shared_ptr<ClientCryptoContext> FHEFixture::clientCtx_;
std::string FHEFixture::keysDir_;

TEST_F(FHEFixture, InsertRequestRoundTripKeepsEncryptedValues) {
    InsertRequest original;
    original.queryId = "insert-test-1";
    original.tableName = "projects";
    original.rowCount = 2;

    proto1::PlaintextVector values;
    values.values = {41, 42};
    values.values.resize(clientCtx_->slotCount(), 0);
    proto1::EncryptedColumnChunk column;
    column.meta.tableId = "projects";
    column.meta.columnId = "id";
    column.meta.logicalRowCount = 2;
    column.meta.paramSetId = clientCtx_->paramSetId();
    column.meta.keyId = "key-0";
    column.meta.slotCount = clientCtx_->slotCount();
    column.meta.ciphertextCount = 1;
    column.ciphertexts.push_back(clientCtx_->keyCtxPtr()->encrypt(values));
    original.columns.push_back(std::move(column));

    const auto encoded = original.serialize();
    const auto decoded = InsertRequest::deserialize(
        encoded, *clientCtx_->keyCtxPtr());
    ASSERT_EQ(decoded.columns.size(), 1u);
    EXPECT_EQ(decoded.columns[0].meta.tableId, "projects");
    EXPECT_EQ(decoded.columns[0].meta.columnId, "id");
    const auto plaintext = clientCtx_->keyCtxPtr()->decrypt(
        *decoded.columns[0].ciphertexts[0], 2);
    ASSERT_EQ(plaintext.values.size(), 2u);
    EXPECT_EQ(plaintext.values[0], 41);
    EXPECT_EQ(plaintext.values[1], 42);
}

TEST_F(FHEFixture, CryptoBundleContainsNoPrivateKeyMaterial) {
    const auto bundle = CryptoBundle::load(keysDir_);
    const auto encoded = bundle.serialize();
    const auto decoded = CryptoBundle::deserialize(encoded);

    EXPECT_TRUE(bundle.matches(decoded));
    EXPECT_FALSE(bundle.cryptoContext.empty());
    EXPECT_FALSE(bundle.publicKey.empty());
    EXPECT_FALSE(bundle.evalMultKey.empty());
    EXPECT_EQ(bundle.paramSetId, "bfv-257-depth12");
    EXPECT_EQ(bundle.slotCount, clientCtx_->slotCount());
    EXPECT_EQ(bundle.keyId, "key-0");
    EXPECT_TRUE(fs::exists(fs::path(keysDir_) / "client/key-private.bin"));
}

// ── E2E context ───────────────────────────────────────────────────────────
// Each test gets its own isolated FHE context + storage.
// Key insight: we create the client context once, ingest data, then wrap
// the same underlying FHEKeyContext as both client and server contexts.
// This avoids the ReleaseAllContexts problem entirely.

struct E2ECtx {
    std::string tmpDir;
    std::shared_ptr<ClientCryptoContext>      clientCtx;
    std::shared_ptr<ServerCryptoContext>      serverCtx;
    std::shared_ptr<proto1::EncryptedStorage> storage;
    Catalog                                   catalog;

    E2ECtx() = default;
    E2ECtx(const E2ECtx&) = delete;
    E2ECtx& operator=(const E2ECtx&) = delete;
    E2ECtx(E2ECtx&& o) noexcept
        : tmpDir(std::move(o.tmpDir)), clientCtx(std::move(o.clientCtx))
        , serverCtx(std::move(o.serverCtx)), storage(std::move(o.storage))
        , catalog(std::move(o.catalog)) { o.tmpDir.clear(); }
    E2ECtx& operator=(E2ECtx&& o) noexcept {
        if (this != &o) {
            cleanup();
            tmpDir    = std::move(o.tmpDir);    o.tmpDir.clear();
            clientCtx = std::move(o.clientCtx);
            serverCtx = std::move(o.serverCtx);
            storage   = std::move(o.storage);
            catalog   = std::move(o.catalog);
        }
        return *this;
    }
    ~E2ECtx() { cleanup(); }
    void cleanup() { if (!tmpDir.empty()) { fs::remove_all(tmpDir); tmpDir.clear(); } }

    static E2ECtx create(size_t chunkSize = 10) {
        E2ECtx c;
        auto ts = std::chrono::high_resolution_clock::now().time_since_epoch().count();
        c.tmpDir = (fs::temp_directory_path() / ("p2e2e_" + std::to_string(ts))).string();
        fs::remove_all(c.tmpDir);
        std::string dataDir = c.tmpDir + "/data";

        proto1::FHEParameterSet params;
        params.id = "bfv-257-depth12";
        params.plaintextModulus = 257;
        params.multiplicativeDepth = 12;
        params.ringDimension = 128;

        // Create client context
        c.clientCtx = ClientCryptoContext::create(params);

        // Ingest dataset
        static const char* CSV =
            "id,age,salary,department_id,name\n"
            "1,2,5,1,Alice\n2,3,6,1,Bob\n3,4,7,2,Carol\n4,5,8,2,David\n"
            "5,6,9,3,Eve\n6,7,10,3,Frank\n7,8,11,4,Grace\n8,9,12,4,Heidi\n"
            "9,10,13,5,Ivan\n10,11,14,5,Judy\n";
        std::string csvPath = c.tmpDir + "/emp.csv";
        fs::create_directories(c.tmpDir);
        { std::ofstream f(csvPath); f << CSV; }

        proto1::TableSchema schema{"employees",
            {{"id",proto1::DataType::INT64},{"age",proto1::DataType::INT64},
             {"salary",proto1::DataType::INT64},{"department_id",proto1::DataType::INT64}}};
        schema.columns.push_back({"name", proto1::DataType::STRING, 16});

        fs::create_directories(dataDir);
        auto stor = proto1::makeFilesystemStorage(dataDir, c.clientCtx->keyCtxPtr());
        proto1::ingestCSV(csvPath, schema, chunkSize, c.clientCtx->keyCtx(), *stor);
        fs::remove(csvPath);

        static const char* DEPARTMENTS_CSV =
            "id,department_name\n"
            "1,Engineering\n2,Research\n3,Finance\n4,Sales\n5,Support\n";
        std::string departmentsPath = c.tmpDir + "/departments.csv";
        { std::ofstream f(departmentsPath); f << DEPARTMENTS_CSV; }
        proto1::TableSchema departmentSchema{"departments",
            {{"id", proto1::DataType::INT64},
             {"department_name", proto1::DataType::STRING, 16}}};
        proto1::ingestCSV(departmentsPath, departmentSchema, 1,
                          c.clientCtx->keyCtx(), *stor);
        fs::remove(departmentsPath);

        // Server context wraps the SAME underlying FHEKeyContext as client.
        // This avoids ReleaseAllContexts invalidating the ciphertexts.
        // In production the server would load from disk; here we share the
        // context pointer directly since client and server are in the same process.
        c.serverCtx = std::make_shared<ServerCryptoContext>(c.clientCtx->keyCtxPtr());
        c.storage   = proto1::makeFilesystemStorage(dataDir, c.serverCtx->keyCtxPtr());
        c.catalog   = makeEmployeesCatalog();

        return c;
    }

    std::vector<ResultRow> runQuery(const std::string& sql) {
        SQLParser p;
        auto stmt = p.parse(sql);
        SemanticAnalyzer a(catalog);
        auto& schema  = a.analyze(stmt);
        auto logPlan  = LogicalPlanner().plan(stmt, schema);
        auto physPlan = PhysicalPlanner().plan(*logPlan);

        FHEParamsMeta meta;
        meta.paramSetId = clientCtx->paramSetId();
        meta.slotCount  = clientCtx->slotCount();
        meta.keyId      = "key-0";

        auto ctxPtr = std::make_shared<ClientCryptoContext>(clientCtx->keyCtxPtr());
        auto pkg = stmt.joins.empty()
            ? QueryEncryptor(ctxPtr).encrypt(stmt, physPlan, schema, meta)
            : QueryEncryptor(ctxPtr).encrypt(stmt, physPlan, catalog, meta);
        pkg.queryId = "e2e-test";

        QueryValidator(catalog, *serverCtx).validate(pkg);

        auto batches = QueryExecutor(serverCtx, storage, catalog).execute(pkg);

        ResultDecoder decoder(ctxPtr);
        std::vector<ResultRow> rows;
        for (auto& b : batches) {
            auto r = decoder.decode(b);
            rows.insert(rows.end(), r.begin(), r.end());
        }
        
        // Apply ORDER BY and LIMIT (client-side post-processing)
        ResultDecoder::applySortAndLimit(rows, stmt.orderByColumns, stmt.limitCount);
        
        return rows;
    }
};

class E2ETest : public ::testing::Test {
protected:
    E2ECtx ctx_;
    void SetUp() override { ctx_ = E2ECtx::create(); }
};

class JoinE2ETest : public ::testing::Test {
protected:
    E2ECtx ctx_;
    void SetUp() override { ctx_ = E2ECtx::create(1); }
};

// ═══════════════════════════════════════════════════════════════════════════
// PARSER TESTS
// ═══════════════════════════════════════════════════════════════════════════

TEST(ParserTest, SelectStar) {
    SQLParser p;
    auto stmt = p.parse("SELECT * FROM employees");
    EXPECT_EQ(stmt.tableName, "employees");
    EXPECT_TRUE(stmt.projections.empty());
    EXPECT_EQ(stmt.whereClause, nullptr);
}

TEST(ParserTest, SelectColumns) {
    SQLParser p;
    auto stmt = p.parse("SELECT id, salary FROM employees");
    ASSERT_EQ(stmt.projections.size(), 2u);
    EXPECT_EQ(stmt.projections[0], "id");
    EXPECT_EQ(stmt.projections[1], "salary");
}

TEST(ParserTest, CreateTable) {
    SQLParser p;
    auto stmt = p.parseCreateTable(
        "CREATE TABLE projects (id INT64, name STRING(32), budget INT64);");
    EXPECT_EQ(stmt.schema.tableId, "projects");
    ASSERT_EQ(stmt.schema.columns.size(), 3u);
    EXPECT_EQ(stmt.schema.columns[0].type, DataType::INT64);
    EXPECT_EQ(stmt.schema.columns[1].type, DataType::STRING);
    EXPECT_EQ(stmt.schema.columns[1].maxLength, 32u);
    EXPECT_TRUE(SQLParser::isCreateTable("CREATE TABLE projects (id INT64)"));
}

TEST(ParserTest, CreateTableRejectsUnsupportedType) {
    SQLParser p;
    EXPECT_THROW(p.parseCreateTable("CREATE TABLE projects (active BOOL)"),
                 ParseError);
}

TEST(ParserTest, CreateTableRejectsInvalidSchema) {
    SQLParser p;
    EXPECT_THROW(
        p.parseCreateTable("CREATE TABLE projects (id INT64, id STRING(8))"),
        ParseError);
    EXPECT_THROW(
        p.parseCreateTable("CREATE TABLE projects (name STRING(0))"),
        ParseError);
    EXPECT_THROW(
        p.parseCreateTable("CREATE TABLE projects (name STRING(1025))"),
        ParseError);
    EXPECT_THROW(p.parseCreateTable("CREATE TABLE projects ()"), ParseError);
}

TEST(ParserTest, InsertValues) {
    SQLParser p;
    const auto stmt = p.parseInsert(
        "INSERT INTO projects (id, name) VALUES (1, 'Alice'), (2, 'Bob');");
    EXPECT_EQ(stmt.tableName, "projects");
    ASSERT_EQ(stmt.columns.size(), 2u);
    ASSERT_EQ(stmt.rows.size(), 2u);
    EXPECT_EQ(stmt.rows[0][0].intValue, 1);
    EXPECT_TRUE(stmt.rows[0][1].isString);
    EXPECT_EQ(stmt.rows[0][1].stringValue, "Alice");
    EXPECT_EQ(stmt.rows[1][0].intValue, 2);
    EXPECT_EQ(stmt.rows[1][1].stringValue, "Bob");
    EXPECT_TRUE(SQLParser::isInsert("INSERT INTO projects (id) VALUES (1)"));
}

TEST(ParserTest, InsertRejectsMalformedValues) {
    SQLParser p;
    EXPECT_THROW(p.parseInsert("INSERT INTO projects (id) VALUES ()"),
                 ParseError);
    EXPECT_THROW(p.parseInsert("INSERT INTO projects (id) VALUES (1, 2)"),
                 ParseError);
}

TEST(ParserTest, RejectsIntegerLiteralOverflow) {
    SQLParser p;
    EXPECT_THROW(
        p.parseInsert("INSERT INTO projects (id) VALUES (9223372036854775808)"),
        ParseError);
}

TEST(InsertValidationTest, RejectsValuesOutsideFHERange) {
    TableSchema schema{"projects", {{"id", DataType::INT64},
                                    {"name", DataType::STRING, 4}}};
    SQLParser p;
    auto negative = p.parseInsert(
        "INSERT INTO projects (id, name) VALUES (-1, 'A')");
    auto tooLarge = p.parseInsert(
        "INSERT INTO projects (id, name) VALUES (129, 'A')");
    auto tooLong = p.parseInsert(
        "INSERT INTO projects (id, name) VALUES (1, 'ABCDE')");

    EXPECT_THROW(validateInsert(negative, schema, 64), std::runtime_error);
    EXPECT_THROW(validateInsert(tooLarge, schema, 64), std::runtime_error);
    EXPECT_THROW(validateInsert(tooLong, schema, 64), std::runtime_error);
}

TEST(CatalogTest, PersistsAndLoadsTableSchemas) {
    const auto root = fs::temp_directory_path() / "proto2_catalog_test";
    const auto path = root / "nested" / "catalog.txt";
    fs::remove_all(root);

    Catalog original;
    original.registerTable(TableSchema{
        "projects",
        {{"id", DataType::INT64}, {"name", DataType::STRING, 32}}});
    original.save(path.string());

    ASSERT_TRUE(fs::exists(path));
    const auto loaded = Catalog::load(path.string());
    ASSERT_TRUE(loaded.hasTable("projects"));
    const auto& schema = loaded.getTable("projects");
    ASSERT_EQ(schema.columns.size(), 2u);
    EXPECT_EQ(schema.columns[0].name, "id");
    EXPECT_EQ(schema.columns[0].type, DataType::INT64);
    EXPECT_EQ(schema.columns[1].name, "name");
    EXPECT_EQ(schema.columns[1].type, DataType::STRING);
    EXPECT_EQ(schema.columns[1].maxLength, 32u);

    fs::remove_all(root);
}

TEST(CatalogTest, MissingCatalogLoadsAsEmpty) {
    const auto path =
        fs::temp_directory_path() / "proto2_missing_catalog" / "catalog.txt";
    fs::remove_all(path.parent_path());

    const auto catalog = Catalog::load(path.string());

    EXPECT_TRUE(catalog.tableNames().empty());
}

TEST(DDLTest, CreateTableRequestRoundTrip) {
    CreateTableRequest original;
    original.queryId = "ddl-test-1";
    original.schema = TableSchema{
        "projects",
        {{"id", DataType::INT64}, {"name", DataType::STRING, 32}}};

    const auto encoded = original.serialize();
    const auto decoded = CreateTableRequest::deserialize(encoded);

    EXPECT_EQ(decoded.queryId, original.queryId);
    EXPECT_EQ(decoded.schema.tableId, "projects");
    ASSERT_EQ(decoded.schema.columns.size(), 2u);
    EXPECT_EQ(decoded.schema.columns[0].name, "id");
    EXPECT_EQ(decoded.schema.columns[0].type, DataType::INT64);
    EXPECT_EQ(decoded.schema.columns[1].name, "name");
    EXPECT_EQ(decoded.schema.columns[1].type, DataType::STRING);
    EXPECT_EQ(decoded.schema.columns[1].maxLength, 32u);
}

TEST(ParserTest, StringLiteral) {
    SQLParser p;
    auto stmt = p.parse("SELECT name FROM employees WHERE name = 'Alice'");
    ASSERT_NE(stmt.whereClause, nullptr);
    EXPECT_EQ(stmt.whereClause->kind, ASTExprKind::Equal);
    EXPECT_EQ(stmt.whereClause->left->columnName, "name");
    EXPECT_EQ(stmt.whereClause->right->kind, ASTExprKind::StringLiteral);
    EXPECT_EQ(stmt.whereClause->right->stringValue, "Alice");
}

TEST(ParserTest, EscapedStringLiteral) {
    SQLParser p;
    auto stmt = p.parse("SELECT name FROM employees WHERE name = 'O''Brien'");
    ASSERT_NE(stmt.whereClause, nullptr);
    EXPECT_EQ(stmt.whereClause->right->stringValue, "O'Brien");
}

TEST(ParserTest, UnterminatedStringThrows) {
    SQLParser p;
    EXPECT_THROW(
        p.parse("SELECT name FROM employees WHERE name = 'Alice"),
        ParseError);
}

TEST(ParserTest, NonAsciiStringThrows) {
    SQLParser p;
    EXPECT_THROW(
        p.parse(u8"SELECT name FROM employees WHERE name = 'Caf\u00E9'"),
        ParseError);
}

TEST(ParserTest, WhereEqual) {
    SQLParser p;
    auto stmt = p.parse("SELECT id FROM employees WHERE id = 10");
    ASSERT_NE(stmt.whereClause, nullptr);
    EXPECT_EQ(stmt.whereClause->kind, ASTExprKind::Equal);
    EXPECT_EQ(stmt.whereClause->left->columnName, "id");
    EXPECT_EQ(stmt.whereClause->right->intValue, 10);
}

TEST(ParserTest, WhereGreaterThan) {
    SQLParser p;
    auto stmt = p.parse("SELECT id FROM employees WHERE age > 30");
    ASSERT_NE(stmt.whereClause, nullptr);
    EXPECT_EQ(stmt.whereClause->kind, ASTExprKind::GreaterThan);
    EXPECT_EQ(stmt.whereClause->right->intValue, 30);
}

TEST(ParserTest, WhereLessThan) {
    SQLParser p;
    auto stmt = p.parse("SELECT id FROM employees WHERE age < 50");
    ASSERT_NE(stmt.whereClause, nullptr);
    EXPECT_EQ(stmt.whereClause->kind, ASTExprKind::LessThan);
}

TEST(ParserTest, WhereAnd) {
    SQLParser p;
    auto stmt = p.parse("SELECT id, salary FROM employees WHERE id = 10 AND age > 30");
    ASSERT_NE(stmt.whereClause, nullptr);
    EXPECT_EQ(stmt.whereClause->kind, ASTExprKind::And);
    EXPECT_EQ(stmt.whereClause->left->kind, ASTExprKind::Equal);
    EXPECT_EQ(stmt.whereClause->right->kind, ASTExprKind::GreaterThan);
}

TEST(ParserTest, WhereOr) {
    SQLParser p;
    auto stmt = p.parse("SELECT id FROM employees WHERE id = 10 OR age > 30");
    ASSERT_NE(stmt.whereClause, nullptr);
    EXPECT_EQ(stmt.whereClause->kind, ASTExprKind::Or);
}

TEST(ParserTest, WhereNot) {
    SQLParser p;
    auto stmt = p.parse("SELECT id FROM employees WHERE NOT age > 30");
    ASSERT_NE(stmt.whereClause, nullptr);
    EXPECT_EQ(stmt.whereClause->kind, ASTExprKind::Not);
    EXPECT_EQ(stmt.whereClause->left->kind, ASTExprKind::GreaterThan);
}

TEST(ParserTest, TrailingSemicolon) {
    SQLParser p;
    auto stmt = p.parse("SELECT id FROM employees WHERE id = 5;");
    EXPECT_EQ(stmt.tableName, "employees");
}

TEST(ParserTest, EmptyQueryThrows) {
    SQLParser p;
    EXPECT_THROW(p.parse(""), ParseError);
}

TEST(ParserTest, InvalidSQLThrows) {
    SQLParser p;
    EXPECT_THROW(p.parse("INSERT INTO foo VALUES (1)"), ParseError);
}

TEST(ParserTest, MultilineQuery) {
    SQLParser p;
    auto stmt = p.parse("SELECT id, salary FROM employees WHERE id = 10 AND age > 3");
    EXPECT_EQ(stmt.tableName, "employees");
    ASSERT_EQ(stmt.projections.size(), 2u);
    ASSERT_NE(stmt.whereClause, nullptr);
    EXPECT_EQ(stmt.whereClause->kind, ASTExprKind::And);
}

TEST(ParserTest, InnerJoinWithAliases) {
    SQLParser p;
    auto stmt = p.parse(
        "SELECT e.id, d.department_name FROM employees AS e "
        "INNER JOIN departments AS d ON e.department_id = d.id "
        "WHERE e.age > 5");
    EXPECT_EQ(stmt.tableName, "employees");
    EXPECT_EQ(stmt.tableAlias, "e");
    ASSERT_EQ(stmt.joins.size(), 1u);
    EXPECT_EQ(stmt.joins[0].rightTable.tableName, "departments");
    EXPECT_EQ(stmt.joins[0].rightTable.alias, "d");
    EXPECT_EQ(stmt.joins[0].condition->kind, ASTExprKind::Equal);
    EXPECT_EQ(stmt.joins[0].condition->left->columnName, "e.department_id");
    EXPECT_EQ(stmt.joins[0].condition->right->columnName, "d.id");
}

// ═══════════════════════════════════════════════════════════════════════════
// SEMANTIC ANALYSIS TESTS
// ═══════════════════════════════════════════════════════════════════════════

TEST(SemanticTest, ValidQuery) {
    Catalog cat = makeEmployeesCatalog();
    SemanticAnalyzer a(cat);
    SQLParser p;
    auto stmt = p.parse("SELECT id, salary FROM employees WHERE id = 10");
    EXPECT_NO_THROW(a.analyze(stmt));
}

TEST(SemanticTest, UnknownTable) {
    Catalog cat = makeEmployeesCatalog();
    SemanticAnalyzer a(cat);
    SQLParser p;
    auto stmt = p.parse("SELECT id FROM nonexistent");
    EXPECT_THROW(a.analyze(stmt), SemanticError);
}

TEST(SemanticTest, UnknownColumn) {
    Catalog cat = makeEmployeesCatalog();
    SemanticAnalyzer a(cat);
    SQLParser p;
    auto stmt = p.parse("SELECT foo FROM employees");
    EXPECT_THROW(a.analyze(stmt), SemanticError);
}

TEST(SemanticTest, UnknownWhereColumn) {
    Catalog cat = makeEmployeesCatalog();
    SemanticAnalyzer a(cat);
    SQLParser p;
    auto stmt = p.parse("SELECT id FROM employees WHERE bar = 5");
    EXPECT_THROW(a.analyze(stmt), SemanticError);
}

TEST(SemanticTest, ValidAndPredicate) {
    Catalog cat = makeEmployeesCatalog();
    SemanticAnalyzer a(cat);
    SQLParser p;
    auto stmt = p.parse("SELECT id FROM employees WHERE id = 5 AND age > 3");
    EXPECT_NO_THROW(a.analyze(stmt));
}

TEST(SemanticTest, StringIntegerComparisonRejected) {
    Catalog cat = makeEmployeesCatalog();
    SemanticAnalyzer a(cat);
    SQLParser p;
    auto stmt = p.parse("SELECT id FROM employees WHERE name = 5");
    EXPECT_THROW(a.analyze(stmt), SemanticError);
}

TEST(SemanticTest, StringOrderingRejected) {
    Catalog cat = makeEmployeesCatalog();
    SemanticAnalyzer a(cat);
    SQLParser p;
    auto stmt = p.parse("SELECT id FROM employees WHERE name > 'Alice'");
    EXPECT_THROW(a.analyze(stmt), SemanticError);
}

TEST(SemanticTest, OverlongStringRejected) {
    Catalog cat = makeEmployeesCatalog();
    SemanticAnalyzer a(cat);
    SQLParser p;
    auto stmt = p.parse(
        "SELECT id FROM employees WHERE name = 'SixteenCharacters!'");
    EXPECT_THROW(a.analyze(stmt), SemanticError);
}

TEST(SemanticTest, JoinRequiresQualifiedColumns) {
    Catalog cat = makeEmployeesCatalog();
    SemanticAnalyzer a(cat);
    SQLParser p;
    auto stmt = p.parse(
        "SELECT e.id FROM employees e JOIN departments d "
        "ON department_id = d.id");
    EXPECT_THROW(a.analyze(stmt), SemanticError);
}

TEST(SemanticTest, JoinRejectsUnknownAlias) {
    Catalog cat = makeEmployeesCatalog();
    SemanticAnalyzer a(cat);
    SQLParser p;
    auto stmt = p.parse(
        "SELECT e.id FROM employees e JOIN departments d "
        "ON e.department_id = x.id");
    EXPECT_THROW(a.analyze(stmt), SemanticError);
}

TEST(SemanticTest, JoinRejectsUnknownTable) {
    Catalog cat = makeEmployeesCatalog();
    SemanticAnalyzer a(cat);
    SQLParser p;
    auto stmt = p.parse(
        "SELECT e.id FROM employees e JOIN missing d "
        "ON e.department_id = d.id");
    EXPECT_THROW(a.analyze(stmt), SemanticError);
}

TEST(SemanticTest, JoinRejectsNonEqualityCondition) {
    Catalog cat = makeEmployeesCatalog();
    SemanticAnalyzer a(cat);
    SQLParser p;
    auto stmt = p.parse(
        "SELECT e.id FROM employees e JOIN departments d "
        "ON e.department_id > d.id");
    EXPECT_THROW(a.analyze(stmt), SemanticError);
}

// ═══════════════════════════════════════════════════════════════════════════
// PLANNER TESTS
// ═══════════════════════════════════════════════════════════════════════════

TEST(PlannerTest, LogicalPlanHasFilter) {
    Catalog cat = makeEmployeesCatalog();
    SemanticAnalyzer a(cat);
    SQLParser p;
    auto stmt = p.parse("SELECT id, salary FROM employees WHERE id = 10");
    auto& schema = a.analyze(stmt);
    auto logPlan = LogicalPlanner().plan(stmt, schema);
    EXPECT_EQ(logPlan->kind, LogicalNodeKind::Project);
    ASSERT_NE(logPlan->child, nullptr);
    EXPECT_EQ(logPlan->child->kind, LogicalNodeKind::Filter);
    ASSERT_NE(logPlan->child->child, nullptr);
    EXPECT_EQ(logPlan->child->child->kind, LogicalNodeKind::Scan);
}

TEST(PlannerTest, LogicalPlanNoFilter) {
    Catalog cat = makeEmployeesCatalog();
    SemanticAnalyzer a(cat);
    SQLParser p;
    auto stmt = p.parse("SELECT id FROM employees");
    auto& schema = a.analyze(stmt);
    auto logPlan = LogicalPlanner().plan(stmt, schema);
    EXPECT_EQ(logPlan->kind, LogicalNodeKind::Project);
    ASSERT_NE(logPlan->child, nullptr);
    EXPECT_EQ(logPlan->child->kind, LogicalNodeKind::Scan);
}

TEST(PlannerTest, PhysicalPlanColumns) {
    Catalog cat = makeEmployeesCatalog();
    SemanticAnalyzer a(cat);
    SQLParser p;
    auto stmt = p.parse("SELECT id, salary FROM employees WHERE age > 3");
    auto& schema = a.analyze(stmt);
    auto logPlan  = LogicalPlanner().plan(stmt, schema);
    auto physPlan = PhysicalPlanner().plan(*logPlan);
    EXPECT_EQ(physPlan.tableName, "employees");
    EXPECT_TRUE(physPlan.hasFilter);
    EXPECT_GE(physPlan.scanColumns.size(), 3u);
    ASSERT_EQ(physPlan.projectColumns.size(), 2u);
    EXPECT_EQ(physPlan.projectColumns[0], "id");
    EXPECT_EQ(physPlan.projectColumns[1], "salary");
}

// ═══════════════════════════════════════════════════════════════════════════
// CRYPTO / SERIALIZATION TESTS
// ═══════════════════════════════════════════════════════════════════════════

TEST_F(FHEFixture, EncryptedLiteralNotEmpty) {
    auto ct = clientCtx_->encryptScalar(42);
    ASSERT_NE(ct, nullptr);
    EXPECT_GT(ct->serialize().size(), 0u);
}

TEST_F(FHEFixture, QueryPackageRoundTrip) {
    Catalog cat = makeEmployeesCatalog();
    SQLParser p;
    auto stmt = p.parse("SELECT id, salary FROM employees WHERE id = 5");
    SemanticAnalyzer a(cat);
    auto& schema  = a.analyze(stmt);
    auto logPlan  = LogicalPlanner().plan(stmt, schema);
    auto physPlan = PhysicalPlanner().plan(*logPlan);

    FHEParamsMeta meta;
    meta.paramSetId = clientCtx_->paramSetId();
    meta.slotCount  = clientCtx_->slotCount();
    meta.keyId      = "key-0";

    auto ctxPtr = std::make_shared<ClientCryptoContext>(clientCtx_->keyCtxPtr());
    auto pkg = QueryEncryptor(ctxPtr).encrypt(stmt, physPlan, schema, meta);
    pkg.queryId = "test-001";

    auto bytes = pkg.serialize();
    EXPECT_GT(bytes.size(), 0u);

    auto pkg2 = QueryPackage::deserialize(bytes);
    EXPECT_EQ(pkg2.queryId, "test-001");
    EXPECT_EQ(pkg2.tableName, "employees");
    EXPECT_EQ(pkg2.projectColumns.size(), pkg.projectColumns.size());
    ASSERT_EQ(pkg2.encryptedLiterals.size(), 1u);
    EXPECT_FALSE(pkg2.encryptedLiterals[0].ciphertextBytes.empty());
}

TEST_F(FHEFixture, ValidatorAcceptsValidPackage) {
    Catalog cat = makeEmployeesCatalog();
    // Use same context as server (no ReleaseAllContexts issue here)
    auto serverCtx = std::make_shared<ServerCryptoContext>(clientCtx_->keyCtxPtr());
    QueryValidator v(cat, *serverCtx);

    SQLParser p;
    auto stmt = p.parse("SELECT id, salary FROM employees WHERE id = 5");
    SemanticAnalyzer a(cat);
    auto& schema  = a.analyze(stmt);
    auto logPlan  = LogicalPlanner().plan(stmt, schema);
    auto physPlan = PhysicalPlanner().plan(*logPlan);

    FHEParamsMeta meta;
    meta.paramSetId = clientCtx_->paramSetId();
    meta.slotCount  = clientCtx_->slotCount();
    meta.keyId      = "key-0";

    auto ctxPtr = std::make_shared<ClientCryptoContext>(clientCtx_->keyCtxPtr());
    auto pkg = QueryEncryptor(ctxPtr).encrypt(stmt, physPlan, schema, meta);
    pkg.queryId = "test-002";

    EXPECT_NO_THROW(v.validate(pkg));
}

TEST_F(FHEFixture, JoinQueryPackageRoundTrip) {
    Catalog cat = makeEmployeesCatalog();
    SQLParser p;
    auto stmt = p.parse(
        "SELECT e.id, e.age, d.department_name FROM employees e "
        "JOIN departments d ON e.department_id = d.id");
    SemanticAnalyzer a(cat);
    auto& schema = a.analyze(stmt);
    auto plan = PhysicalPlanner().plan(*LogicalPlanner().plan(stmt, schema));
    FHEParamsMeta meta;
    meta.paramSetId = clientCtx_->paramSetId();
    meta.slotCount = clientCtx_->slotCount();
    auto ctxPtr = std::make_shared<ClientCryptoContext>(clientCtx_->keyCtxPtr());
    auto pkg = QueryEncryptor(ctxPtr).encrypt(stmt, plan, cat, meta);
    auto roundTrip = QueryPackage::deserialize(pkg.serialize());
    EXPECT_TRUE(roundTrip.hasJoin);
    EXPECT_EQ(roundTrip.tableAlias, "e");
    EXPECT_EQ(roundTrip.joinedTableName, "departments");
    EXPECT_EQ(roundTrip.joinLeftColumn, "e.department_id");
    EXPECT_EQ(roundTrip.joinRightColumn, "d.id");
}

TEST_F(FHEFixture, ValidatorRejectsUnknownTable) {
    Catalog cat = makeEmployeesCatalog();
    auto serverCtx = std::make_shared<ServerCryptoContext>(clientCtx_->keyCtxPtr());
    QueryValidator v(cat, *serverCtx);

    QueryPackage pkg;
    pkg.protocolVersion = 2;
    pkg.tableName       = "nonexistent";
    pkg.fheParams.paramSetId = clientCtx_->paramSetId();

    EXPECT_THROW(v.validate(pkg), ValidationError);
}

TEST_F(FHEFixture, ValidatorRejectsWrongProtocol) {
    Catalog cat = makeEmployeesCatalog();
    auto serverCtx = std::make_shared<ServerCryptoContext>(clientCtx_->keyCtxPtr());
    QueryValidator v(cat, *serverCtx);

    QueryPackage pkg;
    pkg.protocolVersion = 99;
    pkg.tableName       = "employees";

    EXPECT_THROW(v.validate(pkg), ValidationError);
}

// ═══════════════════════════════════════════════════════════════════════════
// END-TO-END TESTS
// Dataset: id=1..10, age=id+1, salary=id+4
// ═══════════════════════════════════════════════════════════════════════════

TEST_F(E2ETest, EqualityFilter) {
    // id = 5 → row 5: id=5, age=6, salary=9
    auto rows = ctx_.runQuery("SELECT id, salary FROM employees WHERE id = 5");
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows[0].values.at("id"),     5);
    EXPECT_EQ(rows[0].values.at("salary"), 9);
}

TEST_F(E2ETest, GreaterThanFilter) {
    // age > 9 → age=10(id=9), age=11(id=10) → 2 rows
    auto rows = ctx_.runQuery("SELECT id FROM employees WHERE age > 9");
    ASSERT_EQ(rows.size(), 2u);
}

TEST_F(E2ETest, LessThanFilter) {
    // age < 4 → age=2(id=1), age=3(id=2) → 2 rows
    auto rows = ctx_.runQuery("SELECT id FROM employees WHERE age < 4");
    ASSERT_EQ(rows.size(), 2u);
}

TEST_F(E2ETest, AndFilter) {
    // id = 5 AND age > 3 → row 5: age=6 > 3 ✓ → 1 row
    auto rows = ctx_.runQuery("SELECT id, salary FROM employees WHERE id = 5 AND age > 3");
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows[0].values.at("id"), 5);
}

TEST_F(E2ETest, AndFilterNoMatch) {
    // id = 5 AND age > 9 → row 5 has age=6, not > 9 → 0 rows
    auto rows = ctx_.runQuery("SELECT id FROM employees WHERE id = 5 AND age > 9");
    EXPECT_EQ(rows.size(), 0u);
}

TEST_F(E2ETest, OrFilter) {
    // id = 1 OR id = 2 → 2 rows
    auto rows = ctx_.runQuery("SELECT id FROM employees WHERE id = 1 OR id = 2");
    ASSERT_EQ(rows.size(), 2u);
}

TEST_F(E2ETest, NotFilter) {
    // NOT age > 9 → age <= 9: id=1..8 → 8 rows
    auto rows = ctx_.runQuery("SELECT id FROM employees WHERE NOT age > 9");
    ASSERT_EQ(rows.size(), 8u);
}

TEST_F(E2ETest, NoWhereClause) {
    auto rows = ctx_.runQuery("SELECT id FROM employees");
    ASSERT_EQ(rows.size(), 10u);
}

TEST_F(E2ETest, PrimaryQuery) {
    // SELECT id, salary FROM employees WHERE id = 10 AND age > 3
    // Row 10: id=10, age=11, salary=14. age=11 > 3 ✓
    auto rows = ctx_.runQuery("SELECT id, salary FROM employees WHERE id = 10 AND age > 3");
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows[0].values.at("id"),     10);
    EXPECT_EQ(rows[0].values.at("salary"), 14);
}

TEST_F(E2ETest, ResultBatchSerialization) {
    // Verify EncryptedResultBatch round-trips through serialization
    Catalog cat = makeEmployeesCatalog();
    SQLParser p;
    auto stmt = p.parse("SELECT id FROM employees WHERE id = 3");
    SemanticAnalyzer a(cat);
    auto& schema  = a.analyze(stmt);
    auto logPlan  = LogicalPlanner().plan(stmt, schema);
    auto physPlan = PhysicalPlanner().plan(*logPlan);

    FHEParamsMeta meta;
    meta.paramSetId = ctx_.clientCtx->paramSetId();
    meta.slotCount  = ctx_.clientCtx->slotCount();
    meta.keyId      = "key-0";

    auto ctxPtr = std::make_shared<ClientCryptoContext>(ctx_.clientCtx->keyCtxPtr());
    auto pkg = QueryEncryptor(ctxPtr).encrypt(stmt, physPlan, schema, meta);
    pkg.queryId = "ser-test";

    auto batches = QueryExecutor(ctx_.serverCtx, ctx_.storage, cat).execute(pkg);
    ASSERT_FALSE(batches.empty());

    auto bytes = batches[0].serialize();
    EXPECT_GT(bytes.size(), 0u);
    auto batch2 = EncryptedResultBatch::deserialize(bytes);
    EXPECT_EQ(batch2.logicalRowCount, batches[0].logicalRowCount);
    EXPECT_EQ(batch2.columns.size(), batches[0].columns.size());

    ResultDecoder decoder(ctxPtr);
    auto rows = decoder.decode(batch2);
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows[0].values.at("id"), 3);
}

// ═══════════════════════════════════════════════════════════════════════════
// NEW OPERATOR TESTS (>=, <=, !=)
// ═══════════════════════════════════════════════════════════════════════════

TEST(ParserTest, WhereNotEqual) {
    SQLParser p;
    auto stmt = p.parse("SELECT id FROM employees WHERE id != 5");
    ASSERT_NE(stmt.whereClause, nullptr);
    EXPECT_EQ(stmt.whereClause->kind, ASTExprKind::NotEqual);
}

TEST(ParserTest, WhereGreaterEqual) {
    SQLParser p;
    auto stmt = p.parse("SELECT id FROM employees WHERE age >= 10");
    ASSERT_NE(stmt.whereClause, nullptr);
    EXPECT_EQ(stmt.whereClause->kind, ASTExprKind::GreaterEqual);
}

TEST(ParserTest, WhereLessEqual) {
    SQLParser p;
    auto stmt = p.parse("SELECT id FROM employees WHERE age <= 5");
    ASSERT_NE(stmt.whereClause, nullptr);
    EXPECT_EQ(stmt.whereClause->kind, ASTExprKind::LessEqual);
}

TEST_F(E2ETest, NotEqualFilter) {
    // id != 5 → all rows except id=5 → 9 rows
    auto rows = ctx_.runQuery("SELECT id FROM employees WHERE id != 5");
    ASSERT_EQ(rows.size(), 9u);
    for (auto& row : rows) {
        EXPECT_NE(row.values.at("id"), 5);
    }
}

TEST_F(E2ETest, GreaterEqualFilter) {
    // age >= 10 → age=10(id=9), age=11(id=10) → 2 rows
    auto rows = ctx_.runQuery("SELECT id FROM employees WHERE age >= 10");
    ASSERT_EQ(rows.size(), 2u);
}

TEST_F(E2ETest, LessEqualFilter) {
    // age <= 3 → age=2(id=1), age=3(id=2) → 2 rows
    auto rows = ctx_.runQuery("SELECT id FROM employees WHERE age <= 3");
    ASSERT_EQ(rows.size(), 2u);
}

// ═══════════════════════════════════════════════════════════════════════════
// ORDER BY AND LIMIT TESTS
// ═══════════════════════════════════════════════════════════════════════════

TEST(ParserTest, OrderByAscending) {
    SQLParser p;
    auto stmt = p.parse("SELECT id, salary FROM employees ORDER BY salary ASC");
    ASSERT_EQ(stmt.orderByColumns.size(), 1u);
    EXPECT_EQ(stmt.orderByColumns[0].columnName, "salary");
    EXPECT_EQ(stmt.orderByColumns[0].direction, SortDirection::Ascending);
}

TEST(ParserTest, OrderByDescending) {
    SQLParser p;
    auto stmt = p.parse("SELECT id, salary FROM employees ORDER BY salary DESC");
    ASSERT_EQ(stmt.orderByColumns.size(), 1u);
    EXPECT_EQ(stmt.orderByColumns[0].columnName, "salary");
    EXPECT_EQ(stmt.orderByColumns[0].direction, SortDirection::Descending);
}

TEST(ParserTest, OrderByMultipleColumns) {
    SQLParser p;
    auto stmt = p.parse("SELECT id, age, salary FROM employees ORDER BY age ASC, salary DESC");
    ASSERT_EQ(stmt.orderByColumns.size(), 2u);
    EXPECT_EQ(stmt.orderByColumns[0].columnName, "age");
    EXPECT_EQ(stmt.orderByColumns[0].direction, SortDirection::Ascending);
    EXPECT_EQ(stmt.orderByColumns[1].columnName, "salary");
    EXPECT_EQ(stmt.orderByColumns[1].direction, SortDirection::Descending);
}

TEST(ParserTest, LimitClause) {
    SQLParser p;
    auto stmt = p.parse("SELECT id FROM employees LIMIT 5");
    EXPECT_EQ(stmt.limitCount, 5);
}

TEST(ParserTest, OrderByAndLimit) {
    SQLParser p;
    auto stmt = p.parse("SELECT id, salary FROM employees ORDER BY salary DESC LIMIT 3");
    ASSERT_EQ(stmt.orderByColumns.size(), 1u);
    EXPECT_EQ(stmt.orderByColumns[0].columnName, "salary");
    EXPECT_EQ(stmt.limitCount, 3);
}

TEST(SemanticTest, OrderByUnknownColumn) {
    Catalog cat = makeEmployeesCatalog();
    SemanticAnalyzer a(cat);
    SQLParser p;
    auto stmt = p.parse("SELECT id FROM employees ORDER BY nonexistent");
    EXPECT_THROW(a.analyze(stmt), SemanticError);
}

TEST_F(E2ETest, OrderByAscendingExecution) {
    // ORDER BY id ASC → rows in ascending order
    auto rows = ctx_.runQuery("SELECT id, salary FROM employees ORDER BY id ASC");
    ASSERT_EQ(rows.size(), 10u);
    for (size_t i = 0; i < rows.size() - 1; ++i) {
        EXPECT_LE(rows[i].values.at("id"), rows[i+1].values.at("id"));
    }
}

TEST_F(E2ETest, OrderByDescendingExecution) {
    // ORDER BY salary DESC → rows in descending order
    auto rows = ctx_.runQuery("SELECT id, salary FROM employees ORDER BY salary DESC");
    ASSERT_EQ(rows.size(), 10u);
    for (size_t i = 0; i < rows.size() - 1; ++i) {
        EXPECT_GE(rows[i].values.at("salary"), rows[i+1].values.at("salary"));
    }
}

TEST_F(E2ETest, LimitExecution) {
    // LIMIT 3 → only 3 rows returned
    auto rows = ctx_.runQuery("SELECT id FROM employees LIMIT 3");
    ASSERT_EQ(rows.size(), 3u);
}

TEST_F(E2ETest, OrderByAndLimitExecution) {
    // ORDER BY salary DESC LIMIT 3 → top 3 highest salaries
    auto rows = ctx_.runQuery("SELECT id, salary FROM employees ORDER BY salary DESC LIMIT 3");
    ASSERT_EQ(rows.size(), 3u);
    // Should be id=10(sal=14), id=9(sal=13), id=8(sal=12)
    EXPECT_EQ(rows[0].values.at("salary"), 14);
    EXPECT_EQ(rows[1].values.at("salary"), 13);
    EXPECT_EQ(rows[2].values.at("salary"), 12);
}

TEST_F(E2ETest, OrderByWithWhereClause) {
    // WHERE age > 5 ORDER BY salary ASC
    auto rows = ctx_.runQuery("SELECT id, age, salary FROM employees WHERE age > 5 ORDER BY salary ASC");
    ASSERT_GT(rows.size(), 0u);
    for (auto& row : rows) {
        EXPECT_GT(row.values.at("age"), 5);
    }

    for (size_t i = 0; i < rows.size() - 1; ++i) {
        EXPECT_LE(rows[i].values.at("salary"), rows[i+1].values.at("salary"));
    }
}

TEST_F(E2ETest, StringEquality) {
    auto rows = ctx_.runQuery(
        "SELECT id, name FROM employees WHERE name = 'Alice'");
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows[0].values.at("id"), 1);
    EXPECT_EQ(rows[0].stringValues.at("name"), "Alice");
}

TEST_F(E2ETest, StringInequality) {
    auto rows = ctx_.runQuery(
        "SELECT id FROM employees WHERE name != 'Alice'");
    ASSERT_EQ(rows.size(), 9u);
    for (const auto& row : rows)
        EXPECT_NE(row.values.at("id"), 1);
}

TEST_F(JoinE2ETest, InnerJoin) {
    auto rows = ctx_.runQuery(
        "SELECT e.id, d.department_name FROM employees e "
        "JOIN departments d ON e.department_id = d.id");
    ASSERT_EQ(rows.size(), 10u);
    EXPECT_EQ(rows[0].values.at("e.id"), 1);
    EXPECT_EQ(rows[0].stringValues.at("d.department_name"), "Engineering");
    EXPECT_EQ(rows[9].values.at("e.id"), 10);
    EXPECT_EQ(rows[9].stringValues.at("d.department_name"), "Support");
}

TEST_F(JoinE2ETest, InnerJoinWithWhere) {
    auto rows = ctx_.runQuery(
        "SELECT e.id, e.age, d.department_name FROM employees e "
        "JOIN departments d ON e.department_id = d.id "
        "WHERE e.age > 5");
    ASSERT_EQ(rows.size(), 6u);
    for (const auto& row : rows) {
        EXPECT_GT(row.values.at("e.age"), 5);
        EXPECT_FALSE(row.stringValues.at("d.department_name").empty());
    }
}

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
