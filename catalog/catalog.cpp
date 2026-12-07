// Catalog implementation.

#include "proto2/catalog.h"
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <algorithm>

namespace proto2 {

std::vector<std::string> Catalog::tableNames() const {
    std::vector<std::string> names;
    for (const auto& [name, schema] : tables_) names.push_back(name);
    std::sort(names.begin(), names.end());
    return names;
}

void Catalog::save(const std::string& path) const {
    std::filesystem::create_directories(std::filesystem::path(path).parent_path());
    std::ofstream out(path, std::ios::trunc);
    if (!out) throw std::runtime_error("Cannot write catalog: " + path);
    for (const auto& table : tableNames()) {
        const auto& schema = getTable(table);
        out << "TABLE\t" << schema.tableId << "\n";
        for (const auto& column : schema.columns)
            out << "COLUMN\t" << schema.tableId << "\t" << column.name << "\t"
                << static_cast<int>(column.type) << "\t" << column.maxLength << "\n";
    }
}

Catalog Catalog::load(const std::string& path) {
    Catalog catalog;
    std::ifstream in(path);
    if (!in) return catalog;
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream row(line);
        std::string kind, table, name, type, length;
        std::getline(row, kind, '\t');
        if (kind == "TABLE") {
            std::getline(row, table, '\t');
            catalog.registerTable(TableSchema{table, {}});
        } else if (kind == "COLUMN") {
            std::getline(row, table, '\t');
            std::getline(row, name, '\t');
            std::getline(row, type, '\t');
            std::getline(row, length, '\t');
            if (!catalog.hasTable(table))
                throw std::runtime_error("Catalog column references unknown table");
            auto& schema = catalog.getTable(table);
            schema.columns.push_back({name, static_cast<DataType>(std::stoi(type)),
                                      static_cast<size_t>(std::stoul(length))});
        }
    }
    return catalog;
}

Catalog makeEmployeesCatalog() {
    Catalog cat;
    TableSchema employees;
    employees.tableId = "employees";
    employees.columns = {
        {"id",            DataType::INT64},
        {"age",           DataType::INT64},
        {"salary",        DataType::INT64},
        {"department_id", DataType::INT64},
        {"name",          DataType::STRING, 16},
    };
    cat.registerTable(std::move(employees));
    TableSchema departments;
    departments.tableId = "departments";
    departments.columns = {
        {"id", DataType::INT64},
        {"department_name", DataType::STRING, 16},
    };
    cat.registerTable(std::move(departments));
    return cat;
}

} // namespace proto2
