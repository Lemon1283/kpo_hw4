#include "queue.hpp"
#include "server.hpp"

struct Order {
    int64_t id;
    std::string userId;
    int64_t amount;
    std::string description;
    std::string status;

    Json toJson() const {
        return {
            {"id", id},
            {"user_id", userId},
            {"amount", amount},
            {"description", description},
            {"status", status}
        };
    }
};

void createTables(Database& db) {
    db.execute("PRAGMA journal_mode=WAL");
    db.execute(R"(
        CREATE TABLE IF NOT EXISTS orders (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            user_id TEXT NOT NULL,
            amount INTEGER NOT NULL CHECK(amount > 0),
            description TEXT NOT NULL,
            status TEXT NOT NULL DEFAULT 'NEW' CHECK(status IN ('NEW', 'FINISHED', 'CANCELLED'))
        )
    )");
    db.execute("CREATE INDEX IF NOT EXISTS by_user ON orders(user_id, id)");
    createOutbox(db);
}

Json createOrder(Database& db, const Request& request) {
    int64_t amount = readAmount(request.body);
    if (!request.body.contains("description") || !request.body["description"].is_string()) {
        throw ApiError(400, "Expected description");
    }

    std::string description = request.body["description"].get<std::string>();
    if (description.empty() || description.size() > 1024) {
        throw ApiError(400, "Description must be 1..1024 bytes");
    }

    Transaction transaction(db);
    db.execute("INSERT INTO orders(user_id, amount, description) VALUES (?, ?, ?)",
               {request.userId, amount, description});

    Order order{db.lastId(), request.userId, amount, description, "NEW"};
    addToOutbox(db, order.id, {
        {"order_id", order.id},
        {"user_id", order.userId},
        {"amount", order.amount}
    });
    transaction.commit();

    return order.toJson();
}

Order readOrder(const Statement& row) {
    return {row.number(0), row.text(1), row.number(2), row.text(3), row.text(4)};
}

Json listOrders(Database& db, const Request& request) {
    auto rows = db.query(R"(
        SELECT id, user_id, amount, description, status
        FROM orders WHERE user_id = ? ORDER BY id DESC
    )");
    rows.bind({request.userId});

    Json orders = Json::array();
    while (rows.next()) {
        orders.push_back(readOrder(rows).toJson());
    }
    return orders;
}

Json getOrder(Database& db, const Request& request) {
    auto row = db.query(R"(
        SELECT id, user_id, amount, description, status
        FROM orders WHERE user_id = ? AND id = ?
    )");
    row.bind({request.userId, request.orderId});
    if (!row.next()) {
        throw ApiError(404, "Order not found");
    }
    return readOrder(row).toJson();
}

void applyPaymentResult(Database& db, const Json& result) {
    int64_t orderId = result.at("order_id").get<int64_t>();
    bool paid = result.at("success").get<bool>();
    std::string status = paid ? "FINISHED" : "CANCELLED";

    db.execute("UPDATE orders SET status = ? WHERE id = ? AND status = 'NEW'",
               {status, orderId});
}

int main() {
    std::string path = env("DB_PATH", "orders.db");
    Database db(path);
    createTables(db);

    Server server(path);
    server.post("/orders", createOrder, 201);
    server.get("/orders", listOrders);
    server.get(R"(/orders/([1-9][0-9]{0,18}))", getOrder);

    startPublisher(path, "payment.requests");
    startConsumer(path, "payment.results", applyPaymentResult);
    return server.run();
}
