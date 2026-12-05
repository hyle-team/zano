#pragma once

#include <atomic>
#include <chrono>
#include <functional>
#include <cstdint>
#include <string>
#include <thread>

namespace tools
{
  class daemon_refresh
  {
  public:
    using clock = std::chrono::steady_clock;
    using log_handler = std::function<void(const std::string&)>;

    daemon_refresh(const std::string& endpoint, log_handler log);
    ~daemon_refresh();
    daemon_refresh(const daemon_refresh&) = delete;
    daemon_refresh& operator=(const daemon_refresh&) = delete;

    static std::string endpoint_for_daemon(const std::string& daemon_address,
      const std::string& explicit_endpoint = "", uint16_t default_port = 19113);
    bool refresh_needed(clock::time_point now = clock::now());
    void refresh_failed(clock::time_point now = clock::now());
    bool notifications_connected() const { return m_connected.load(); }

  private:
    void listen(const std::string& endpoint);

    log_handler m_log;
    std::atomic<bool> m_stop{false};
    std::atomic<bool> m_connected{false};
    std::atomic<bool> m_changed{true};
    std::thread m_thread;
    clock::time_point m_next_allowed{};
    clock::time_point m_next_reconcile{};
  };
}
