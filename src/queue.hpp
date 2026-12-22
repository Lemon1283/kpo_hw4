#pragma once

#include "service.hpp"
#include <functional>

using MessageHandler = std::function<void(Database&, const Json&)>;

void createOutbox(Database& db);
void addToOutbox(Database& db, int64_t orderId, const Json& message);
void startPublisher(const std::string& path, const std::string& stream);
void startConsumer(const std::string& path, const std::string& stream, MessageHandler receive);
void startInboxWorker(const std::string& path, std::function<bool(Database&)> process);
