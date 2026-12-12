#include "Logger.hpp"
#include <thread>

int main() {
  using namespace logging;

  auto &logger = Logger::instance();
  logger.init(LogLevel::DEBUG);

  logger.addSink(std::make_unique<ConsoleSink>());
  logger.addSink(std::make_unique<FileSink>("app.log"));
  logger.addSink(std::make_unique<SocketSink>(9000, "127.0.0.1"));

  LogFormat detailed_fmt("[%date% - %time%]--[%file%::%line%]--%msg%");
  LogFormat compact_fmt("(%func%) -> %msg%");

  logger.setDefaultFormat(compact_fmt);
  logger.addFormat("detailed", detailed_fmt);

  LOG_PRINT("System initialized");
  LOG_PRINT("Using format object", detailed_fmt);
  LOG_PRINT("Using format object", compact_fmt);
  LOG_PRINT("Using named format", "detailed");
  LOG_PRINT(LogLevel::ERROR, "I2C read timeout");
  LOG_PRINT(LogLevel::WARN, "Buffer 80% full", "detailed");
  LOG_PRINT(LogLevel::DEBUG, "Raw frame", compact_fmt);
  LOG_PRINT(LogLevel::DEBUG, "Raw frame", detailed_fmt);

  for (int i = 0; i < 10; ++i) {
    LOG_PRINT(LogLevel::INFO, "Heartbeat #" + std::to_string(i));
    std::this_thread::sleep_for(std::chrono::seconds(1));
  }

  LOG_PRINT("System shutting down");
  return 0;
}