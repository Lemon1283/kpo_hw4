#include "server.hpp"
#include <iostream>
#include <regex>

int64_t readAmount(const Json& body) {
    if (!body.contains("amount") || !body["amount"].is_number_integer()) {
        throw ApiError(400, "Expected an integer amount");
    }

    const auto& amount = body["amount"];
    if (amount <= 0 || amount > maxBalance) {
        throw ApiError(400, "Amount must be between 1 and 9007199254740991");
    }
    return amount.get<int64_t>();
}

Request readRequest(const httplib::Request& httpRequest) {
    Request request;
    request.userId = httpRequest.get_header_value("X-User-Id");
    static const std::regex validUserId("[A-Za-z0-9_-]{1,64}");
    if (!std::regex_match(request.userId, validUserId)) {
        throw ApiError(400, "Invalid X-User-Id");
    }

    if (!httpRequest.body.empty()) {
        request.body = Json::parse(httpRequest.body, nullptr, false);
        if (!request.body.is_object()) {
            throw ApiError(400, "Expected JSON object");
        }
    }

    if (httpRequest.matches.size() > 1) {
        request.orderId = httpRequest.matches[1].str();
    }
    return request;
}

void respond(httplib::Response& response, int status, const Json& data) {
    response.status = status;
    response.set_content(data.dump(), "application/json; charset=utf-8");
}

Server::Server(const std::string& path) : dbPath(path) {
    http.set_payload_max_length(16384);
    http.Get("/health", [](const httplib::Request&, httplib::Response& response) {
        respond(response, 200, {{"ok", true}});
    });
}

httplib::Server::Handler Server::handle(Handler action, int status) {
    return [this, action, status](const httplib::Request& input, httplib::Response& response) {
        try {
            Request request = readRequest(input);
            Database db(dbPath);
            Json result = action(db, request);
            respond(response, status, result);
        } catch (const ApiError& error) {
            respond(response, error.status, {{"error", error.what()}});
        } catch (const std::exception& error) {
            std::cerr << error.what() << '\n';
            respond(response, 500, {{"error", "Internal error"}});
        }
    };
}

void Server::get(const std::string& path, Handler action) {
    http.Get(path, handle(action, 200));
}

void Server::post(const std::string& path, Handler action, int status) {
    http.Post(path, handle(action, status));
}

int Server::run() {
    std::string host = env("BIND_HOST", "0.0.0.0");
    int port = std::stoi(env("PORT", "8080"));
    if (!http.listen(host, port)) {
        std::cerr << "Cannot listen on " << host << ":" << port << '\n';
        return 1;
    }
    return 0;
}
