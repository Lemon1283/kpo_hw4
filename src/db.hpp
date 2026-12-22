#pragma once

#include <sqlite3.h>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <variant>

using SqlValue = std::variant<int64_t, std::string>;

class Statement {
    sqlite3_stmt* statement = nullptr;

public:
    Statement(sqlite3* db, const char* sql);
    ~Statement();
    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;

    void bind(std::initializer_list<SqlValue> values);
    bool next();
    int64_t number(int column) const;
    std::string text(int column) const;
};

class Database {
    sqlite3* connection = nullptr;

public:
    explicit Database(const std::string& path);
    ~Database();
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    Statement query(const char* sql);
    int execute(const char* sql, std::initializer_list<SqlValue> values = {});
    int64_t lastId() const;
    void rollback();
};

class Transaction {
    Database& db;
    bool committed = false;

public:
    explicit Transaction(Database& db);
    ~Transaction();
    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;

    void commit();
};
