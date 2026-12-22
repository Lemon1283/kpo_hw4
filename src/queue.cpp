#include "queue.hpp"
#include "redis.hpp"
#include <chrono>
#include <iostream>
#include <optional>
#include <thread>

using namespace std::chrono_literals;

void createOutbox(Database& db) {
    db.execute(R"(
        CREATE TABLE IF NOT EXISTS outbox (
            order_id INTEGER PRIMARY KEY,
            payload TEXT NOT NULL
        )
    )");
}

void addToOutbox(Database& db, int64_t orderId, const Json& message) {
    db.execute("INSERT INTO outbox(order_id, payload) VALUES (?, ?)", {orderId, message.dump()});
}

void startWorker(const std::string& path, std::function<void(Database&)> work) {
    std::thread worker([path, work] {
        while (true) {
            try {
                Database db(path);
                work(db);
            } catch (const std::exception& error) {
                std::cerr << path << ": " << error.what() << '\n';
                std::this_thread::sleep_for(1s);
            }
        }
    });
    worker.detach();
}

struct OutboxEntry {
    int64_t orderId;
    std::string payload;
};

std::optional<OutboxEntry> nextMessage(Database& db) {
    auto row = db.query("SELECT order_id, payload FROM outbox ORDER BY order_id LIMIT 1");
    if (!row.next()) {
        return std::nullopt;
    }
    return OutboxEntry{row.number(0), row.text(1)};
}

void startPublisher(const std::string& path, const std::string& stream) {
    startWorker(path, [stream](Database& db) {
        Redis redis(stream);
        while (true) {
            auto message = nextMessage(db);
            if (!message) {
                std::this_thread::sleep_for(40ms);
                continue;
            }

            redis.publish(message->payload);
            db.execute("DELETE FROM outbox WHERE order_id = ?", {message->orderId});
        }
    });
}

void startConsumer(const std::string& path, const std::string& stream, MessageHandler receive) {
    startWorker(path, [stream, receive](Database& db) {
        Redis redis(stream);
        redis.createGroup();
        bool pending = true;

        while (true) {
            auto message = redis.read(pending);
            if (!message) {
                pending = false;
                continue;
            }

            receive(db, Json::parse(message->data));
            redis.acknowledge(message->id);
        }
    });
}

void startInboxWorker(const std::string& path, std::function<bool(Database&)> process) {
    startWorker(path, [process](Database& db) {
        while (true) {
            if (!process(db)) {
                std::this_thread::sleep_for(40ms);
            }
        }
    });
}
