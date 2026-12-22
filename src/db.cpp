#include "db.hpp"
#include <stdexcept>

Statement::Statement(sqlite3* db, const char* sql) {
    if (sqlite3_prepare_v2(db, sql, -1, &statement, nullptr) != SQLITE_OK) {
        throw std::runtime_error(sqlite3_errmsg(db));
    }
}

Statement::~Statement() {
    sqlite3_finalize(statement);
}

void Statement::bind(std::initializer_list<SqlValue> values) {
    int index = 1;
    for (const auto& value : values) {
        int result;
        if (std::holds_alternative<int64_t>(value)) {
            result = sqlite3_bind_int64(statement, index, std::get<int64_t>(value));
        } else {
            const auto& text = std::get<std::string>(value);
            result = sqlite3_bind_text64(statement, index, text.data(), text.size(),
                                         SQLITE_TRANSIENT, SQLITE_UTF8);
        }

        if (result != SQLITE_OK) {
            throw std::runtime_error(sqlite3_errstr(result));
        }
        ++index;
    }
}

bool Statement::next() {
    int result = sqlite3_step(statement);
    if (result == SQLITE_ROW) {
        return true;
    }
    if (result == SQLITE_DONE) {
        return false;
    }
    throw std::runtime_error(sqlite3_errmsg(sqlite3_db_handle(statement)));
}

int64_t Statement::number(int column) const {
    return sqlite3_column_int64(statement, column);
}

std::string Statement::text(int column) const {
    const auto* data = sqlite3_column_text(statement, column);
    if (!data) {
        return "";
    }
    int length = sqlite3_column_bytes(statement, column);
    return std::string(data, data + length);
}

Database::Database(const std::string& path) {
    if (sqlite3_open(path.c_str(), &connection) != SQLITE_OK) {
        sqlite3_close(connection);
        throw std::runtime_error("Cannot open " + path);
    }
    sqlite3_busy_timeout(connection, 5000);
}

Database::~Database() {
    sqlite3_close(connection);
}

Statement Database::query(const char* sql) {
    return Statement(connection, sql);
}

int Database::execute(const char* sql, std::initializer_list<SqlValue> values) {
    auto statement = query(sql);
    statement.bind(values);
    statement.next();
    return sqlite3_changes(connection);
}

int64_t Database::lastId() const {
    return sqlite3_last_insert_rowid(connection);
}

void Database::rollback() {
    sqlite3_exec(connection, "ROLLBACK", nullptr, nullptr, nullptr);
}

Transaction::Transaction(Database& db) : db(db) {
    db.execute("BEGIN IMMEDIATE");
}

Transaction::~Transaction() {
    if (!committed) {
        db.rollback();
    }
}

void Transaction::commit() {
    db.execute("COMMIT");
    committed = true;
}
