#pragma once
// Minimal recursive-descent SQL parser.
// Supports: SELECT col_list FROM table [INNER] JOIN table [AS alias] ON expr
// [WHERE expr] [ORDER BY col_list] [LIMIT n]
// CREATE TABLE name (column INT64|STRING(n), ...).
// Expressions: =, !=, >, <, >=, <=, AND, OR, NOT, integer literals, column refs.

#include "proto2/ast.h"
#include <stdexcept>
#include <string>

namespace proto2 {

struct ParseError : std::runtime_error {
    explicit ParseError(const std::string& msg) : std::runtime_error(msg) {}
};

class SQLParser {
public:
    // Parse a single SELECT statement. Throws ParseError on failure.
    SelectStatement parse(const std::string& sql);
    CreateTableStatement parseCreateTable(const std::string& sql);
    InsertStatement parseInsert(const std::string& sql);
    static bool isCreateTable(const std::string& sql);
    static bool isInsert(const std::string& sql);

private:
    std::string src_;
    size_t      pos_{0};

    // Lexer helpers
    void        skipWS();
    bool        atEnd() const;
    char        peek() const;
    char        consume();
    std::string consumeIdent();
    std::string        consumeQualifiedIdent();
    int64_t     consumeInt();
    std::string consumeString();
    bool        tryKeyword(const std::string& kw);
    void        expectKeyword(const std::string& kw);
    void        expectChar(char c);

    // Parser
    SelectStatement parseSelect();
    CreateTableStatement parseCreate();
    InsertStatement parseInsertStatement();
    TableRef parseTableRef();
    std::vector<std::string> parseProjectionList();
    std::vector<OrderByColumn> parseOrderByList();
    std::shared_ptr<ASTExpr> parseExpr();
    std::shared_ptr<ASTExpr> parseOr();
    std::shared_ptr<ASTExpr> parseAnd();
    std::shared_ptr<ASTExpr> parseNot();
    std::shared_ptr<ASTExpr> parseComparison();
    std::shared_ptr<ASTExpr> parsePrimary();
};

} // namespace proto2
