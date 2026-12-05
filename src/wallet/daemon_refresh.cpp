#include "include_base_utils.h"
#include "daemon_refresh.h"

#include <cstring>
#include <memory>
#include <regex>
#include <stdexcept>
#include <utility>

#ifdef ENABLE_ZMQ
#include <cerrno>
#include <cstdint>
#include <zmq.h>
#endif

namespace
{
  void validate_endpoint(const std::string& endpoint)
  {
    static const std::regex pattern(R"(^tcp://(\[[^\]\s/]+\]|[^:/\s*]+):([0-9]{1,5})$)");
    std::smatch match;
    if (!std::regex_match(endpoint, match, pattern) ||
        std::stoul(match[2]) == 0 || std::stoul(match[2]) > 65535)
      throw std::invalid_argument("Invalid --daemon-zmq-pub: expected tcp://host:port (1-65535)");
  }

#ifdef ENABLE_ZMQ
  void check(int result, const char* operation)
  {
    if (result < 0)
      throw std::runtime_error(std::string(operation) + ": " + zmq_strerror(zmq_errno()));
  }

  struct context_deleter
  {
    void operator()(void* ptr) const { zmq_ctx_term(ptr); }
  };
  struct socket_deleter
  {
    void operator()(void* ptr) const { zmq_close(ptr); }
  };
  using socket_ptr = std::unique_ptr<void, socket_deleter>;

  socket_ptr make_socket(void* context, int type)
  {
    socket_ptr socket(zmq_socket(context, type));
    if (!socket)
      throw std::runtime_error(zmq_strerror(zmq_errno()));
    const int zero = 0;
    check(zmq_setsockopt(socket.get(), ZMQ_LINGER, &zero, sizeof(zero)), "ZMQ_LINGER");
    return socket;
  }

  struct message
  {
    zmq_msg_t value;
    message() { check(zmq_msg_init(&value), "zmq_msg_init"); }
    ~message() { zmq_msg_close(&value); }
    bool receive(void* socket)
    {
      if (zmq_msg_recv(&value, socket, ZMQ_DONTWAIT) >= 0)
        return true;
      if (zmq_errno() == EAGAIN)
        return false;
      check(-1, "zmq_msg_recv");
      return false;
    }
  };
#endif
}

namespace tools
{
  std::string daemon_refresh::endpoint_for_daemon(const std::string& daemon_address,
    const std::string& explicit_endpoint, uint16_t default_port)
  {
    if (!explicit_endpoint.empty())
    {
      validate_endpoint(explicit_endpoint);
      return explicit_endpoint;
    }
    static const std::regex address_pattern(
      R"(^(?:(?:https?|tcp)://)?(\[[^\]\s/]+\]|[^:/?#@\s]+)(?::[0-9]+)?(?:[/?#].*)?$)");
    std::smatch match;
    if (!std::regex_match(daemon_address, match, address_pattern))
      throw std::invalid_argument("Cannot determine daemon ZMQ host; specify --daemon-zmq-pub");
    const std::string endpoint = "tcp://" + match[1].str() + ":" + std::to_string(default_port);
    validate_endpoint(endpoint);
    return endpoint;
  }

  daemon_refresh::daemon_refresh(const std::string& endpoint, log_handler log)
    : m_log(std::move(log))
  {
    if (!m_log)
      throw std::invalid_argument("Wallet refresh requires a log handler");
    if (endpoint.empty())
    {
      m_log("Daemon ZMQ disabled; using two-second refresh polling");
      return;
    }
    validate_endpoint(endpoint);
#ifdef ENABLE_ZMQ
    m_log("Connecting to daemon ZMQ at " + endpoint + "; using polling until connected");
    m_thread = std::thread(&daemon_refresh::listen, this, endpoint);
#else
    m_log("ZMQ support was not compiled in; using two-second refresh polling");
#endif
  }

  daemon_refresh::~daemon_refresh()
  {
    m_stop.store(true);
    if (m_thread.joinable())
      m_thread.join();
  }

  bool daemon_refresh::refresh_needed(clock::time_point now)
  {
    if (now < m_next_allowed)
      return false;
    const bool changed = m_changed.exchange(false);
    if (!changed && now < m_next_reconcile)
      return false;
    m_next_allowed = now + std::chrono::seconds(2);
    m_next_reconcile = now + std::chrono::seconds(m_connected.load() ? 60 : 2);
    return true;
  }

  void daemon_refresh::refresh_failed(clock::time_point now)
  {
    m_next_allowed = m_next_reconcile = now + std::chrono::seconds(2);
  }

  void daemon_refresh::listen(const std::string& endpoint)
  {
#ifdef ENABLE_ZMQ
    try
    {
      std::unique_ptr<void, context_deleter> context(zmq_ctx_new());
      if (!context)
        throw std::runtime_error(zmq_strerror(zmq_errno()));
      auto sub = make_socket(context.get(), ZMQ_SUB);
      const int ipv6 = 1, hwm = 1000, heartbeat = 1000, timeout = 3000;
      const int64_t max_size = 16 * 1024 * 1024;
      check(zmq_setsockopt(sub.get(), ZMQ_IPV6, &ipv6, sizeof(ipv6)), "ZMQ_IPV6");
      check(zmq_setsockopt(sub.get(), ZMQ_RCVHWM, &hwm, sizeof(hwm)), "ZMQ_RCVHWM");
      check(zmq_setsockopt(sub.get(), ZMQ_MAXMSGSIZE, &max_size, sizeof(max_size)), "ZMQ_MAXMSGSIZE");
      check(zmq_setsockopt(sub.get(), ZMQ_HEARTBEAT_IVL, &heartbeat, sizeof(heartbeat)), "ZMQ_HEARTBEAT_IVL");
      check(zmq_setsockopt(sub.get(), ZMQ_HEARTBEAT_TIMEOUT, &timeout, sizeof(timeout)), "ZMQ_HEARTBEAT_TIMEOUT");
      check(zmq_setsockopt(sub.get(), ZMQ_HANDSHAKE_IVL, &timeout, sizeof(timeout)), "ZMQ_HANDSHAKE_IVL");
      const std::string chain_topic = "json-minimal-chain_main:";
      const std::string pool_topic = "json-minimal-txpool_add:";
      for (const auto& topic : {chain_topic, pool_topic})
        check(zmq_setsockopt(sub.get(), ZMQ_SUBSCRIBE, topic.data(), topic.size()), "ZMQ_SUBSCRIBE");
      const char* monitor_endpoint = "inproc://wallet-refresh-monitor";
      check(zmq_socket_monitor(sub.get(), monitor_endpoint,
        ZMQ_EVENT_HANDSHAKE_SUCCEEDED | ZMQ_EVENT_DISCONNECTED), "zmq_socket_monitor");
      auto monitor = make_socket(context.get(), ZMQ_PAIR);
      check(zmq_connect(monitor.get(), monitor_endpoint), "connect monitor");
      check(zmq_connect(sub.get(), endpoint.c_str()), "connect subscriber");
      bool discarding_multipart = false;
      while (!m_stop.load())
      {
        zmq_pollitem_t items[] = {{monitor.get(), 0, ZMQ_POLLIN, 0}, {sub.get(), 0, ZMQ_POLLIN, 0}};
        const int result = zmq_poll(items, 2, 100);
        if (result < 0 && zmq_errno() == EINTR)
          continue;
        check(result, "zmq_poll");
        if (items[0].revents & ZMQ_POLLIN)
        {
          message event, address;
          if (!event.receive(monitor.get()) || zmq_msg_size(&event.value) < sizeof(uint16_t) ||
              !zmq_msg_more(&event.value) || !address.receive(monitor.get()))
            throw std::runtime_error("Invalid ZMQ socket monitor event");
          uint16_t kind;
          std::memcpy(&kind, zmq_msg_data(&event.value), sizeof(kind));
          const bool connected = kind == ZMQ_EVENT_HANDSHAKE_SUCCEEDED;
          if (m_connected.exchange(connected) != connected)
          {
            m_changed.store(true);
            m_log(connected ? "Daemon ZMQ connected; notification-driven refresh with 60-second reconciliation"
              : "Daemon ZMQ disconnected; falling back to two-second polling while reconnecting");
          }
        }
        if (items[1].revents & ZMQ_POLLIN)
        {
          for (unsigned count = 0; count < 64 && !m_stop.load(); ++count)
          {
            message frame;
            if (!frame.receive(sub.get()))
              break;
            const bool more = zmq_msg_more(&frame.value) != 0;
            if (more || discarding_multipart)
            {
              if (!discarding_multipart)
                m_log("Ignoring multipart daemon ZMQ notification; expected a single frame");
              discarding_multipart = more;
              continue;
            }
            const char* data = static_cast<const char*>(zmq_msg_data(&frame.value));
            const size_t size = zmq_msg_size(&frame.value);
            for (const auto& topic : {chain_topic, pool_topic})
              if (size > topic.size() && std::memcmp(data, topic.data(), topic.size()) == 0)
              {
                LOG_PRINT_L2("Daemon ZMQ received topic=" << topic.substr(0, topic.size() - 1) <<
                  " bytes=" << size);
                m_changed.store(true);
              }
          }
        }
      }
    }
    catch (const std::exception& e)
    {
      m_connected.store(false);
      m_changed.store(true);
      m_log(std::string("Daemon ZMQ listener failed; using two-second polling: ") + e.what());
    }
#else
    (void)endpoint;
#endif
  }
}
