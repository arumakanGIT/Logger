#pragma once

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#if defined(__unix__) || defined(__APPLE__)
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
#endif

namespace logging {

enum class LogLevel { DEBUG = 0, INFO = 1, WARN = 2, ERROR = 3, NONE = 4 };

inline std::string_view levelToString(LogLevel level) {
  switch (level) {
  case LogLevel::DEBUG:
    return "DEBUG";
  case LogLevel::INFO:
    return "INFO";
  case LogLevel::WARN:
    return "WARN";
  case LogLevel::ERROR:
    return "ERROR";
  default:
    return "NONE";
  }
}

struct LogRecord {
  LogLevel level;
  std::string_view message;
  std::string_view file;
  int line;
  std::string_view func;
  std::chrono::system_clock::time_point timestamp;
};

// -----------------------------------------------------------------------------
// 1. Format System (Pre-parsed Tokens)
// Supported placeholders: %date%, %time%, %level%, %file%, %line%, %func%,
// %msg%
// -----------------------------------------------------------------------------

class LogFormat {
public:
  enum class TokenType { Literal, Date, Time, Level, File, Line, Func, Msg };

  struct Token {
    TokenType type;
    std::string literal;
  };

  // LogFormat() : LogFormat("[%date% - %time%]--[%file%::%line%]--%msg%") {}
  LogFormat() : LogFormat("[%file%::%line%]--%msg%") {}

  explicit LogFormat(std::string_view pattern) { parse(pattern); }

  std::string format(const LogRecord &rec) const {
    std::string out;
    out.reserve(128);

    std::tm tm_buf{};
    bool time_computed = false;
    long long millis = 0;

    auto ensureTime = [&]() {
      if (time_computed)
        return;
      auto tt = std::chrono::system_clock::to_time_t(rec.timestamp);
#ifdef _WIN32
      localtime_s(&tm_buf, &tt);
#else
      localtime_r(&tt, &tm_buf);
#endif
      auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                    rec.timestamp.time_since_epoch()) %
                1000;
      millis = ms.count();
      time_computed = true;
    };

    for (const auto &tok : tokens_) {
      switch (tok.type) {
      case TokenType::Literal:
        out.append(tok.literal);
        break;
      case TokenType::Date: {
        ensureTime();
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d", tm_buf.tm_year + 1900,
                      tm_buf.tm_mon + 1, tm_buf.tm_mday);
        out.append(buf);
        break;
      }
      case TokenType::Time: {
        ensureTime();
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%02d:%02d:%02d.%03lld", tm_buf.tm_hour,
                      tm_buf.tm_min, tm_buf.tm_sec, millis);
        out.append(buf);
        break;
      }
      case TokenType::Level:
        out.append(levelToString(rec.level));
        break;
      case TokenType::File:
        out.append(extractFileName(rec.file));
        break;
      case TokenType::Line:
        out.append(std::to_string(rec.line));
        break;
      case TokenType::Func:
        out.append(rec.func);
        break;
      case TokenType::Msg:
        out.append(rec.message);
        break;
      }
    }
    return out;
  }

private:
  std::vector<Token> tokens_;

  static std::string_view extractFileName(std::string_view path) {
    auto pos = path.find_last_of("/\\");
    return (pos == std::string_view::npos) ? path : path.substr(pos + 1);
  }

  void parse(std::string_view pattern) {
    std::size_t i = 0;
    std::string current_literal;

    auto flushLiteral = [&]() {
      if (!current_literal.empty()) {
        tokens_.push_back({TokenType::Literal, std::move(current_literal)});
        current_literal.clear();
      }
    };

    while (i < pattern.size()) {
      if (pattern[i] == '%') {
        auto end = pattern.find('%', i + 1);
        if (end != std::string_view::npos) {
          std::string_view key = pattern.substr(i + 1, end - i - 1);
          TokenType type;
          bool matched = true;

          if (key == "date")
            type = TokenType::Date;
          else if (key == "time")
            type = TokenType::Time;
          else if (key == "level")
            type = TokenType::Level;
          else if (key == "file")
            type = TokenType::File;
          else if (key == "line")
            type = TokenType::Line;
          else if (key == "func")
            type = TokenType::Func;
          else if (key == "msg")
            type = TokenType::Msg;
          else
            matched = false;

          if (matched) {
            flushLiteral();
            tokens_.push_back({type, ""});
            i = end + 1;
            continue;
          }
        }
      }
      current_literal.push_back(pattern[i]);
      ++i;
    }
    flushLiteral();
  }
};

// -------------
// 2

class ILogSink {
public:
  virtual ~ILogSink() = default;
  virtual void write(const std::string &formatted_msg) = 0;
  virtual void flush() = 0;
};

// Mode 1: Terminal Output
class ConsoleSink final : public ILogSink {
public:
  explicit ConsoleSink(std::ostream &stream = std::cout) : stream_(stream) {}

  void write(const std::string &formatted_msg) override {
    stream_ << formatted_msg << '\n';
  }

  void flush() override { stream_.flush(); }

private:
  std::ostream &stream_;
};

// Mode 2: File Output
class FileSink final : public ILogSink {
public:
  explicit FileSink(const std::string &filepath, bool append = true) {
    auto mode = std::ios::out | (append ? std::ios::app : std::ios::trunc);
    file_.open(filepath, mode);
  }

  ~FileSink() override {
    if (file_.is_open()) {
      file_.flush();
      file_.close();
    }
  }

  bool isOpen() const { return file_.is_open(); }

  void write(const std::string &formatted_msg) override {
    if (file_.is_open()) {
      file_ << formatted_msg << '\n';
    }
  }

  void flush() override {
    if (file_.is_open()) {
      file_.flush();
    }
  }

private:
  std::ofstream file_;
};

// Mode 3: Remote Socket Output (Non-blocking TCP Server for POSIX/Linux)
#if defined(__unix__) || defined(__APPLE__)
class SocketSink final : public ILogSink {
public:
  explicit SocketSink(uint16_t port, const std::string &bind_ip = "0.0.0.0",
                      int backlog = 8) {
    server_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd_ < 0)
      return;

    int opt = 1;
    ::setsockopt(server_fd_, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    if (!setNonBlocking(server_fd_)) {
      closeServer();
      return;
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (::inet_pton(AF_INET, bind_ip.c_str(), &addr.sin_addr) <= 0) {
      closeServer();
      return;
    }

    if (::bind(server_fd_, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) <
            0 ||
        ::listen(server_fd_, backlog) < 0) {
      closeServer();
      return;
    }
  }

  ~SocketSink() override {
    for (int fd : clients_) {
      ::close(fd);
    }
    clients_.clear();
    closeServer();
  }

  bool isOpen() const { return server_fd_ >= 0; }

  void write(const std::string &formatted_msg) override {
    if (server_fd_ < 0)
      return;

    acceptPendingClients();
    if (clients_.empty())
      return;

    std::string payload;
    payload.reserve(formatted_msg.size() + 1);
    payload.append(formatted_msg);
    payload.push_back('\n');

    auto it = clients_.begin();
    while (it != clients_.end()) {
      int fd = *it;

      // Detect clean client disconnect before sending
      char peek_byte = 0;
      ssize_t peek_res = ::recv(fd, &peek_byte, 1, MSG_PEEK | MSG_DONTWAIT);
      if (peek_res == 0) {
        ::close(fd);
        it = clients_.erase(it);
        continue;
      }

      if (!sendAllNonBlocking(fd, payload.data(), payload.size())) {
        ::close(fd);
        it = clients_.erase(it);
      } else {
        ++it;
      }
    }
  }

  void flush() override {}

private:
  int server_fd_ = -1;
  std::vector<int> clients_;

  static bool setNonBlocking(int fd) {
    int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags < 0)
      return false;
    return ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
  }

  void closeServer() {
    if (server_fd_ >= 0) {
      ::close(server_fd_);
      server_fd_ = -1;
    }
  }

  void acceptPendingClients() {
    while (true) {
      int client_fd = ::accept(server_fd_, nullptr, nullptr);
      if (client_fd < 0) {
        break;
      }
      if (setNonBlocking(client_fd)) {
        clients_.push_back(client_fd);
      } else {
        ::close(client_fd);
      }
    }
  }

  static bool sendAllNonBlocking(int fd, const char *data, std::size_t len) {
    std::size_t total_sent = 0;
    while (total_sent < len) {
      ssize_t n = ::send(fd, data + total_sent, len - total_sent, MSG_NOSIGNAL);
      if (n > 0) {
        total_sent += static_cast<std::size_t>(n);
      } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
        // Slow reader: drop remaining bytes instead of blocking the app
        return true;
      } else {
        return false;
      }
    }
    return true;
  }
};
#endif

// -----------------
// 3. Core Logger

class Logger {
public:
  static Logger &instance() {
    static Logger global_logger;
    return global_logger;
  }

  Logger() = default;
  ~Logger() { shutdown(); }

  Logger(const Logger &) = delete;
  Logger &operator=(const Logger &) = delete;

  void init(LogLevel min_level = LogLevel::DEBUG) {
    std::lock_guard<std::mutex> lock(mutex_);
    min_level_ = min_level;
    initialized_ = true;
  }

  void shutdown() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto &sink : sinks_) {
      sink->flush();
    }
    sinks_.clear();
    formats_.clear();
    initialized_ = false;
  }

  void setMinLevel(LogLevel level) {
    std::lock_guard<std::mutex> lock(mutex_);
    min_level_ = level;
  }

  void addSink(std::unique_ptr<ILogSink> sink) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (sink) {
      sinks_.push_back(std::move(sink));
    }
  }

  void setDefaultFormat(const LogFormat &fmt) {
    std::lock_guard<std::mutex> lock(mutex_);
    default_format_ = fmt;
  }

  void addFormat(const std::string &name, const LogFormat &fmt) {
    std::lock_guard<std::mutex> lock(mutex_);
    formats_[name] = fmt;
  }

  // 1. LOG_PRINT("msg")
  void log(std::string_view file, int line, std::string_view func,
           std::string_view msg) {
    std::lock_guard<std::mutex> lock(mutex_);
    writeLocked(LogLevel::INFO, msg, default_format_, file, line, func);
  }

  // 2. LOG_PRINT("msg", format_obj)
  void log(std::string_view file, int line, std::string_view func,
           std::string_view msg, const LogFormat &fmt) {
    std::lock_guard<std::mutex> lock(mutex_);
    writeLocked(LogLevel::INFO, msg, fmt, file, line, func);
  }

  // 3. LOG_PRINT("msg", "format_name")
  void log(std::string_view file, int line, std::string_view func,
           std::string_view msg, std::string_view format_name) {
    std::lock_guard<std::mutex> lock(mutex_);
    writeLocked(LogLevel::INFO, msg, resolveFormatLocked(format_name), file,
                line, func);
  }

  // 4. LOG_PRINT(LogLevel::ERROR, "msg")
  void log(std::string_view file, int line, std::string_view func,
           LogLevel level, std::string_view msg) {
    std::lock_guard<std::mutex> lock(mutex_);
    writeLocked(level, msg, default_format_, file, line, func);
  }

  // 5. LOG_PRINT(LogLevel::ERROR, "msg", format_obj)
  void log(std::string_view file, int line, std::string_view func,
           LogLevel level, std::string_view msg, const LogFormat &fmt) {
    std::lock_guard<std::mutex> lock(mutex_);
    writeLocked(level, msg, fmt, file, line, func);
  }

  // 6. LOG_PRINT(LogLevel::ERROR, "msg", "format_name")
  void log(std::string_view file, int line, std::string_view func,
           LogLevel level, std::string_view msg, std::string_view format_name) {
    std::lock_guard<std::mutex> lock(mutex_);
    writeLocked(level, msg, resolveFormatLocked(format_name), file, line, func);
  }

  void flush() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto &sink : sinks_) {
      sink->flush();
    }
  }

private:
  std::mutex mutex_;
  bool initialized_ = false;
  LogLevel min_level_ = LogLevel::DEBUG;
  LogFormat default_format_;
  std::map<std::string, LogFormat, std::less<>> formats_;
  std::vector<std::unique_ptr<ILogSink>> sinks_;

  const LogFormat &resolveFormatLocked(std::string_view name) const {
    auto it = formats_.find(name);
    return (it != formats_.end()) ? it->second : default_format_;
  }

  void writeLocked(LogLevel level, std::string_view msg, const LogFormat &fmt,
                   std::string_view file, int line, std::string_view func) {
    if (!initialized_ || level < min_level_ || sinks_.empty()) {
      return;
    }

    LogRecord rec{level, msg,  file,
                  line,  func, std::chrono::system_clock::now()};
    std::string formatted = fmt.format(rec);

    for (auto &sink : sinks_) {
      sink->write(formatted);
    }
  }
};

} // namespace logging

// -----------------------------------------------------------------------------

#define LOG_PRINT(...)                                                         \
  logging::Logger::instance().log(__FILE__, __LINE__, __func__, __VA_ARGS__)