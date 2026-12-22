#pragma once

#include "service.hpp"
#include <httplib.h>
#include <functional>

struct Request {
    std::string userId;
    Json body;
    std::string orderId;
};

using Handler = std::function<Json(Database&, const Request&)>;

class Server {
    httplib::Server http;
    std::string dbPath;

    httplib::Server::Handler handle(Handler action, int status);

public:
    explicit Server(const std::string& path);
    void get(const std::string& path, Handler action);
    void post(const std::string& path, Handler action, int status = 200);
    int run();
};
