#pragma once
// SQL Abstract Syntax Tree — pure data, no FHE types.
// Literals remain plaintext here; encryption happens in QueryEncryptor.

#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include "proto2/catalog.h"

namespace proto2 {

// ── Expression nodes ──────────────────────────────────────────────────────

enum class ASTExprKind {
    ColumnRef,
    IntLiteral,
    StringLiteral,
    Equal,
    NotEqual,
    GreaterThan,
    LessThan,
    GreaterEqual,
    LessEqual,
    And,
    Or,
    Not,
};

struct ASTExpr {
    ASTExprKind kind;

    // ColumnRef
    std::string columnName;

    // IntLiteral
    int64_t intValue{0};

    // StringLiteral (ASCII, validated against the column schema later)
    std::string stringValue;

    // Binary / unary children
    std::shared_ptr<ASTExpr> left;
    std::shared_ptr<ASTExpr> right; // null for Not

    static std::shared_ptr<ASTExpr> columnRef(std::string name) {
        auto e = std::make_shared<ASTExpr>();
        e->kind = ASTExprKind::ColumnRef;
        e->columnName = std::move(name);
        return e;
    }

    static std::shared_ptr<ASTExpr> intLiteral(int64_t v) {
        auto e = std::make_shared<ASTExpr>();
        e->kind = ASTExprKind::IntLiteral;
        e->intValue = v;
        return e;
    }

    static std::shared_ptr<ASTExpr> stringLiteral(std::string v) {
        auto e = std::make_shared<ASTExpr>();
        e->kind = ASTExprKind::StringLiteral;
        e->stringValue = std::move(v);
        return e;
    }

    static std::shared_ptr<ASTExpr> binary(ASTExprKind k,
                                            std::shared_ptr<ASTExpr> l,
                                            std::shared_ptr<ASTExpr> r) {
        auto e = std::make_shared<ASTExpr>();
        e->kind = k;
        e->left = std::move(l);
        e->right = std::move(r);
        return e;
    }

    static std::shared_ptr<ASTExpr> notExpr(std::shared_ptr<ASTExpr> child) {
        auto e = std::make_shared<ASTExpr>();
        e->kind = ASTExprKind::Not;
        e->left = std::move(child);
        return e;
    }

    std::string toSQL() const;
};

// ── Statement nodes ───────────────────────────────────────────────────────

// Sort direction for ORDER BY
enum class SortDirection {
    Ascending,
    Descending
};

// ORDER BY column specification
struct OrderByColumn {
    std::string columnName;
    SortDirection direction{SortDirection::Ascending};
};

struct TableRef {
    std::string tableName;
    std::string alias;
};

struct JoinClause {
    TableRef rightTable;
    std::shared_ptr<ASTExpr> condition;
};

// SELECT ... FROM table [JOIN table ON expr] [WHERE expr] ...
struct SelectStatement {
    std::vector<std::string>  projections; // column names; empty = *
    std::string               tableName;
    std::string               tableAlias;
    std::vector<JoinClause>   joins;
    std::shared_ptr<ASTExpr>  whereClause; // nullptr if no WHERE
    std::vector<OrderByColumn> orderByColumns; // empty if no ORDER BY
    int64_t                   limitCount{-1}; // -1 if no LIMIT

    std::string toSQL() const;
};

struct CreateTableStatement {
    TableSchema schema;
};

struct InsertValue {
    bool isString{false};
    int64_t intValue{0};
    std::string stringValue;
};

struct InsertStatement {
    std::string tableName;
    std::vector<std::string> columns;
    std::vector<std::vector<InsertValue>> rows;
};

} // namespace proto2
