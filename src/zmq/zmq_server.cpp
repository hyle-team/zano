#include "include_base_utils.h"
#include "zmq_server.h"

#include <cerrno>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <utility>
#include <zmq.h>

namespace
{
  void check(int result, const char* operation)
  {
    if (result < 0)
      throw std::runtime_error(std::string(operation) + ": " + zmq_strerror(zmq_errno()));
  }

  struct context_deleter
  {
    void operator()(void* context) const { zmq_ctx_term(context); }
  };

  struct socket_deleter
  {
    void operator()(void* socket) const { zmq_close(socket); }
  };

  using socket_ptr = std::unique_ptr<void, socket_deleter>;

  socket_ptr make_socket(void* context, int type)
  {
    socket_ptr socket(zmq_socket(context, type));
    if (!socket)
      throw std::runtime_error(std::string("zmq_socket: ") + zmq_strerror(zmq_errno()));
    const int zero = 0, timeout = 100, hwm = 1000, ipv6 = 1;
    const int64_t max_size = currency::zmq_server::max_message_size;
    check(zmq_setsockopt(socket.get(), ZMQ_LINGER, &zero, sizeof(zero)), "ZMQ_LINGER");
    check(zmq_setsockopt(socket.get(), ZMQ_SNDTIMEO, &timeout, sizeof(timeout)), "ZMQ_SNDTIMEO");
    check(zmq_setsockopt(socket.get(), ZMQ_RCVTIMEO, &timeout, sizeof(timeout)), "ZMQ_RCVTIMEO");
    check(zmq_setsockopt(socket.get(), ZMQ_SNDHWM, &hwm, sizeof(hwm)), "ZMQ_SNDHWM");
    check(zmq_setsockopt(socket.get(), ZMQ_RCVHWM, &hwm, sizeof(hwm)), "ZMQ_RCVHWM");
    check(zmq_setsockopt(socket.get(), ZMQ_MAXMSGSIZE, &max_size, sizeof(max_size)), "ZMQ_MAXMSGSIZE");
    check(zmq_setsockopt(socket.get(), ZMQ_IPV6, &ipv6, sizeof(ipv6)), "ZMQ_IPV6");
    return socket;
  }

  std::string bind_endpoint(void* socket, const std::string& endpoint)
  {
    check(zmq_bind(socket, endpoint.c_str()), ("zmq_bind " + endpoint).c_str());
    char actual[1024];
    size_t size = sizeof(actual);
    check(zmq_getsockopt(socket, ZMQ_LAST_ENDPOINT, actual, &size), "ZMQ_LAST_ENDPOINT");
    return std::string(actual);
  }

  struct message
  {
    zmq_msg_t value;
    message() { check(zmq_msg_init(&value), "zmq_msg_init"); }
    ~message() { zmq_msg_close(&value); }
  };
}

namespace currency
{
  zmq_server::zmq_server(rpc_handler rpc, error_handler error, std::function<void()> fatal_error)
    : m_rpc(std::move(rpc)), m_error(std::move(error)), m_fatal_error(std::move(fatal_error))
  {
    if (!m_error)
      throw std::invalid_argument("ZMQ requires an error handler");
  }

  zmq_server::~zmq_server()
  {
    stop();
  }

  void zmq_server::start(const std::string& rpc_endpoint, const std::vector<std::string>& pub_endpoints)
  {
    if (m_thread.joinable())
      throw std::logic_error("ZMQ server already started");
    if (rpc_endpoint.empty() && pub_endpoints.empty())
      throw std::invalid_argument("ZMQ requires an RPC or PUB endpoint");
    if (!rpc_endpoint.empty() && !m_rpc)
      throw std::invalid_argument("ZMQ RPC requires a request handler");
    m_stopping = false;
    m_publishing = !pub_endpoints.empty();
    std::promise<void> ready;
    auto result = ready.get_future();
    m_thread = std::thread(&zmq_server::serve, this, rpc_endpoint, pub_endpoints, std::move(ready));
    try
    {
      result.get();
    }
    catch (...)
    {
      stop();
      throw;
    }
  }

  void zmq_server::stop()
  {
    m_stopping = true;
    if (m_thread.joinable())
      m_thread.join();
    std::lock_guard<std::mutex> lock(m_mutex);
    m_queue.clear();
    m_queue_bytes = 0;
  }

  bool zmq_server::publish(std::string message)
  {
    std::unique_lock<std::mutex> lock(m_mutex);
    if (m_stopping || !m_publishing)
      return false;
    if (message.size() > max_message_size || message.size() > max_queue_bytes - m_queue_bytes)
    {
      lock.unlock();
      m_error("ZMQ notification queue/message limit exceeded; subscribers must resynchronize");
      return false;
    }
    m_queue.push_back(std::move(message));
    m_queue_bytes += m_queue.back().size();
    return true;
  }

  void zmq_server::serve(std::string rpc_endpoint, std::vector<std::string> pub_endpoints, std::promise<void> ready)
  {
    bool started = false;
    try
    {
      std::unique_ptr<void, context_deleter> context(zmq_ctx_new());
      if (!context)
        throw std::runtime_error("Unable to create ZMQ context");
      socket_ptr rep, pub;
      m_pub_endpoints.clear();
      m_rpc_endpoint.clear();
      if (!rpc_endpoint.empty())
      {
        rep = make_socket(context.get(), ZMQ_REP);
        m_rpc_endpoint = bind_endpoint(rep.get(), rpc_endpoint);
      }
      if (!pub_endpoints.empty())
      {
        pub = make_socket(context.get(), ZMQ_PUB);
        for (const auto& endpoint : pub_endpoints)
          m_pub_endpoints.push_back(bind_endpoint(pub.get(), endpoint));
      }
      ready.set_value();
      started = true;

      while (!m_stopping)
      {
        if (rep)
        {
          zmq_pollitem_t item{rep.get(), 0, ZMQ_POLLIN, 0};
          int polled = zmq_poll(&item, 1, 20);
          if (polled < 0 && zmq_errno() == EINTR)
            continue;
          check(polled, "zmq_poll");
          if (item.revents & ZMQ_POLLIN)
          {
            std::string request;
            bool multipart = false, more = false;
            do
            {
              message frame;
              int received;
              do
                received = zmq_msg_recv(&frame.value, rep.get(), 0);
              while (received < 0 && zmq_errno() == EINTR && !m_stopping);
              check(received, "zmq_msg_recv");
              more = zmq_msg_more(&frame.value) != 0;
              multipart = multipart || more;
              if (!multipart)
                request.assign(static_cast<const char*>(zmq_msg_data(&frame.value)), zmq_msg_size(&frame.value));
            } while (more && !m_stopping);
            if (m_stopping)
              break;
            const std::string response = multipart
              ? R"({"jsonrpc":"2.0","id":null,"error":{"code":-32600,"message":"Expected one ZMQ frame"}})"
              : m_rpc(request);
            check(zmq_send(rep.get(), response.data(), response.size(), 0), "ZMQ RPC reply");
          }
        }
        else
          std::this_thread::sleep_for(std::chrono::milliseconds(20));

        // Bound each batch so a busy publisher cannot starve RPC or shutdown.
        for (size_t count = 0; pub && count != 100 && !m_stopping; ++count)
        {
          std::string event;
          {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (m_queue.empty())
              break;
            event = std::move(m_queue.front());
            m_queue.pop_front();
            m_queue_bytes -= event.size();
          }
          check(zmq_send(pub.get(), event.data(), event.size(), ZMQ_DONTWAIT), "ZMQ PUB send");
          LOG_PRINT_L2("ZMQ published topic=" <<
            (event.find(':') < 64 ? event.substr(0, event.find(':')) : "<unknown>") <<
            " bytes=" << event.size());
        }
      }
    }
    catch (const std::exception& ex)
    {
      m_stopping = true;
      if (!started)
        ready.set_exception(std::current_exception());
      else
      {
        m_error(std::string("ZMQ server stopped unexpectedly: ") + ex.what());
        if (m_fatal_error)
          m_fatal_error();
      }
    }
  }
}
