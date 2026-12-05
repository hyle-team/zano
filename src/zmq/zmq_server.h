#pragma once

#include <atomic>
#include <deque>
#include <functional>
#include <future>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace currency
{
  class zmq_server
  {
  public:
    using rpc_handler = std::function<std::string(const std::string&)>;
    using error_handler = std::function<void(const std::string&)>;

    zmq_server(rpc_handler rpc, error_handler error, std::function<void()> fatal_error = {});
    ~zmq_server();
    zmq_server(const zmq_server&) = delete;
    zmq_server& operator=(const zmq_server&) = delete;

    void start(const std::string& rpc_endpoint, const std::vector<std::string>& pub_endpoints);
    void stop();
    bool publish(std::string message);
    bool publishing() const { return m_publishing; }
    const std::string& rpc_endpoint() const { return m_rpc_endpoint; }
    const std::vector<std::string>& pub_endpoints() const { return m_pub_endpoints; }

    static constexpr size_t max_message_size = 16 * 1024 * 1024;
    static constexpr size_t max_queue_bytes = 32 * 1024 * 1024;

  private:
    void serve(std::string rpc_endpoint, std::vector<std::string> pub_endpoints, std::promise<void> ready);

    rpc_handler m_rpc;
    error_handler m_error;
    std::function<void()> m_fatal_error;
    std::atomic<bool> m_stopping{true};
    bool m_publishing = false;
    std::thread m_thread;
    std::mutex m_mutex;
    std::deque<std::string> m_queue;
    size_t m_queue_bytes = 0;
    std::string m_rpc_endpoint;
    std::vector<std::string> m_pub_endpoints;
  };
}
