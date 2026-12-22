#include "redis.hpp"
#include "service.hpp"
#include <vector>

Redis::Redis(const std::string& stream) : stream(stream) {
    std::string host = env("REDIS_HOST", "127.0.0.1");
    int port = std::stoi(env("REDIS_PORT", "6379"));
    timeval timeout{3, 0};

    connection.reset(redisConnectWithTimeout(host.c_str(), port, timeout));
    if (!connection || connection->err) {
        throw std::runtime_error("Redis unavailable");
    }
    if (redisSetTimeout(connection.get(), timeout) != REDIS_OK) {
        throw std::runtime_error("Cannot set Redis timeout");
    }
}

Redis::Reply Redis::command(std::initializer_list<std::string> arguments) {
    std::vector<const char*> args;
    for (const auto& argument : arguments) {
        args.push_back(argument.c_str());
    }

    void* result = redisCommandArgv(connection.get(), args.size(), args.data(), nullptr);
    Reply reply(static_cast<redisReply*>(result), freeReplyObject);
    if (!reply) {
        throw std::runtime_error(connection->errstr);
    }
    if (reply->type == REDIS_REPLY_ERROR) {
        throw std::runtime_error(reply->str);
    }
    return reply;
}

void Redis::publish(const std::string& data) {
    command({"XADD", stream, "*", "data", data});
}

void Redis::createGroup() {
    try {
        command({"XGROUP", "CREATE", stream, "market", "0", "MKSTREAM"});
    } catch (const std::runtime_error& error) {
        std::string message = error.what();
        if (message.find("BUSYGROUP") != 0) {
            throw;
        }
    }
}

std::optional<Message> Redis::read(bool pending) {
    std::string position = pending ? "0" : ">";
    auto reply = command({"XREADGROUP", "GROUP", "market", "worker", "COUNT", "1",
                          "BLOCK", "500", "STREAMS", stream, position});

    if (reply->type == REDIS_REPLY_NIL || reply->elements == 0) {
        return std::nullopt;
    }

    auto* streamData = reply->element[0];
    auto* entries = streamData->element[1];
    if (entries->elements == 0) {
        return std::nullopt;
    }

    auto* entry = entries->element[0];
    auto* id = entry->element[0];
    auto* fields = entry->element[1];
    if (fields->elements != 2 || !fields->element[1]->str) {
        throw std::runtime_error("Invalid Redis message");
    }
    return Message{id->str, fields->element[1]->str};
}

void Redis::acknowledge(const std::string& id) {
    const std::string script = R"(
        redis.call('XACK', KEYS[1], 'market', ARGV[1])
        return redis.call('XDEL', KEYS[1], ARGV[1])
    )";
    command({"EVAL", script, "1", stream, id});
}
