#pragma once

#include "db.hpp"
#include <nlohmann/json.hpp>
#include <cstdlib>
#include <stdexcept>

using Json = nlohmann::json;

constexpr int64_t maxBalance = 9007199254740991;

struct ApiError : std::runtime_error {
    int status;

    ApiError(int status, const std::string& message)
        : std::runtime_error(message), status(status) {}
};

inline std::string env(const char* name, const char* fallback) {
    const char* value = std::getenv(name);
    return value ? value : fallback;
}

int64_t readAmount(const Json& body);
