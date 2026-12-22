#include "queue.hpp"
#include "server.hpp"
#include <optional>

struct Payment {
    int64_t orderId;
    std::string userId;
    int64_t amount;
};

void createTables(Database& db) {
    db.execute("PRAGMA journal_mode=WAL");
    db.execute(R"(
        CREATE TABLE IF NOT EXISTS accounts (
            user_id TEXT PRIMARY KEY,
            balance INTEGER NOT NULL DEFAULT 0 CHECK(balance >= 0)
        )
    )");
    db.execute(R"(
        CREATE TABLE IF NOT EXISTS inbox (
            order_id INTEGER PRIMARY KEY,
            user_id TEXT NOT NULL,
            amount INTEGER NOT NULL CHECK(amount > 0),
            outcome TEXT
        )
    )");
    db.execute("CREATE INDEX IF NOT EXISTS pending ON inbox(order_id) WHERE outcome IS NULL");
    createOutbox(db);
}

Json createAccount(Database& db, const Request& request) {
    int created = db.execute("INSERT INTO accounts(user_id) VALUES (?) ON CONFLICT DO NOTHING",
                             {request.userId});
    if (created == 0) {
        throw ApiError(409, "Account already exists");
    }
    return {{"user_id", request.userId}, {"balance", 0}};
}

int64_t readBalance(Database& db, const std::string& userId) {
    auto row = db.query("SELECT balance FROM accounts WHERE user_id = ?");
    row.bind({userId});
    if (!row.next()) {
        throw ApiError(404, "Account not found");
    }
    return row.number(0);
}

Json getBalance(Database& db, const Request& request) {
    int64_t balance = readBalance(db, request.userId);
    return {{"user_id", request.userId}, {"balance", balance}};
}

Json topUp(Database& db, const Request& request) {
    int64_t amount = readAmount(request.body);

    Transaction transaction(db);
    int64_t balance = readBalance(db, request.userId);
    if (balance > maxBalance - amount) {
        throw ApiError(409, "Balance limit exceeded");
    }

    db.execute("UPDATE accounts SET balance = balance + ? WHERE user_id = ?",
               {amount, request.userId});
    transaction.commit();

    return {{"user_id", request.userId}, {"balance", balance + amount}};
}

void savePayment(Database& db, const Json& message) {
    int64_t orderId = message.at("order_id").get<int64_t>();
    std::string userId = message.at("user_id").get<std::string>();
    int64_t amount = readAmount(message);

    db.execute(R"(
        INSERT INTO inbox(order_id, user_id, amount) VALUES (?, ?, ?)
        ON CONFLICT(order_id) DO NOTHING
    )", {orderId, userId, amount});
}

std::optional<Payment> nextPayment(Database& db) {
    auto row = db.query(R"(
        SELECT order_id, user_id, amount FROM inbox
        WHERE outcome IS NULL ORDER BY order_id LIMIT 1
    )");
    if (!row.next()) {
        return std::nullopt;
    }
    return Payment{row.number(0), row.text(1), row.number(2)};
}

std::string chargeAccount(Database& db, const Payment& payment) {
    int updated = db.execute(R"(
        UPDATE accounts SET balance = balance - ?
        WHERE user_id = ? AND balance >= ?
    )", {payment.amount, payment.userId, payment.amount});

    if (updated == 1) {
        return "PAID";
    }

    auto account = db.query("SELECT 1 FROM accounts WHERE user_id = ?");
    account.bind({payment.userId});
    return account.next() ? "INSUFFICIENT_FUNDS" : "NO_ACCOUNT";
}

bool processPayment(Database& db) {
    Transaction transaction(db);
    auto payment = nextPayment(db);
    if (!payment) {
        return false;
    }

    std::string outcome = chargeAccount(db, *payment);
    db.execute("UPDATE inbox SET outcome = ? WHERE order_id = ?", {outcome, payment->orderId});
    addToOutbox(db, payment->orderId, {
        {"order_id", payment->orderId},
        {"success", outcome == "PAID"},
        {"outcome", outcome}
    });
    transaction.commit();
    return true;
}

int main() {
    std::string path = env("DB_PATH", "payments.db");
    Database db(path);
    createTables(db);

    Server server(path);
    server.post("/accounts", createAccount, 201);
    server.post("/accounts/top-up", topUp);
    server.get("/accounts/balance", getBalance);

    startConsumer(path, "payment.requests", savePayment);
    startInboxWorker(path, processPayment);
    startPublisher(path, "payment.results");
    return server.run();
}
