#pragma once

#include <hiredis.h>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>

struct Message {
    std::string id;
    std::string data;
};

class Redis {
    using Reply = std::unique_ptr<redisReply, decltype(&freeReplyObject)>;

    std::unique_ptr<redisContext, decltype(&redisFree)> connection{nullptr, redisFree};
    std::string stream;

    Reply command(std::initializer_list<std::string> arguments);

public:
    explicit Redis(const std::string& stream);

    void publish(const std::string& data);
    void createGroup();
    std::optional<Message> read(bool pending);
    void acknowledge(const std::string& id);
};
