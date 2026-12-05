#include "include_base_utils.h"
#include "daemon_rpc_transport.h"
#include "daemon_refresh.h"
#include "rpc/zmq_wallet_rpc.h"
#include "storages/portable_storage_template_helper.h"

#include <condition_variable>
#include <atomic>
#include <future>
#include <algorithm>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <thread>

#ifdef ENABLE_ZMQ
#include <cerrno>
#include <zmq.h>

namespace
{
  using namespace currency::zmq_wallet_rpc;

  struct context_deleter
  {
    void operator()(void* ptr) const { zmq_ctx_term(ptr); }
  };
  struct socket_deleter
  {
    void operator()(void* ptr) const { zmq_close(ptr); }
  };

  void check(int result, const char* operation)
  {
    if (result < 0)
      throw std::runtime_error(std::string(operation) + ": " + zmq_strerror(zmq_errno()));
  }

  class zmq_rpc_transport final : public tools::i_daemon_rpc_transport
  {
    struct job
    {
      std::string frame;
      unsigned timeout;
      std::promise<response> result;
      std::atomic<bool> cancelled{false};
    };

  public:
    explicit zmq_rpc_transport(const std::string& endpoint) : m_endpoint(endpoint)
    {
      tools::daemon_refresh::endpoint_for_daemon("", endpoint);
      m_thread = std::thread(&zmq_rpc_transport::run, this);
    }

    ~zmq_rpc_transport() override
    {
      {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stopping = true;
      }
      m_wakeup.notify_one();
      m_thread.join();
    }

    bool invoke(const std::string& uri, const std::string& body,
      int& code, std::string& result, unsigned timeout) override
    {
      std::lock_guard<std::mutex> caller_lock(m_call_mutex);
      code = 0;
      result.clear();
      auto work = std::make_shared<job>();
      request req{uri, body};
      std::string payload;
      if (!epee::serialization::store_t_to_binary(req, payload) ||
          payload.size() > max_request_size - prefix_size)
      {
        LOG_ERROR("Cannot encode ZMQ wallet RPC request, or request exceeds 16 MiB: " << uri);
        return false;
      }
      work->frame = std::string(prefix, prefix_size) + payload;
      work->timeout = timeout;
      auto pending = work->result.get_future();
      {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_stopping)
        {
          LOG_ERROR("ZMQ wallet RPC transport is stopping");
          return false;
        }
        m_job = work;
      }
      m_wakeup.notify_one();
      try
      {
        auto reply = pending.get();
        code = static_cast<int>(reply.code);
        result = std::move(reply.body);
        return true;
      }
      catch (const std::exception& e)
      {
        LOG_ERROR("ZMQ wallet RPC failed for " << uri << " at " << m_endpoint << ": " << e.what());
        return false;
      }
    }

    bool check_connection(unsigned timeout) override
    {
      int code = 0;
      std::string body;
      return invoke("/getheight", "{}", code, body, timeout) && code == 200;
    }

    void cancel_pending_requests() override
    {
      std::lock_guard<std::mutex> lock(m_mutex);
      if (m_job)
        m_job->cancelled.store(true);
      if (m_active)
        m_active->cancelled.store(true);
    }

    uint64_t get_download_speed() const override
    {
      return m_download_speed.load();
    }

  private:
    void run()
    {
      std::unique_ptr<void, context_deleter> context;
      std::unique_ptr<void, socket_deleter> socket;
      while (true)
      {
        std::shared_ptr<job> work;
        {
          std::unique_lock<std::mutex> lock(m_mutex);
          m_wakeup.wait(lock, [this] { return m_stopping || m_job; });
          if (m_stopping)
            return;
          work = std::move(m_job);
          m_active = work;
        }
        try
        {
          if (!context)
          {
            context.reset(zmq_ctx_new());
            if (!context)
              throw std::runtime_error(zmq_strerror(zmq_errno()));
          }
          if (!socket)
          {
            socket.reset(zmq_socket(context.get(), ZMQ_REQ));
            if (!socket)
              throw std::runtime_error(zmq_strerror(zmq_errno()));
            const int zero = 0, one = 1;
            const int64_t max_size = max_response_size;
            check(zmq_setsockopt(socket.get(), ZMQ_LINGER, &zero, sizeof(zero)), "ZMQ_LINGER");
            check(zmq_setsockopt(socket.get(), ZMQ_IMMEDIATE, &one, sizeof(one)), "ZMQ_IMMEDIATE");
            check(zmq_setsockopt(socket.get(), ZMQ_IPV6, &one, sizeof(one)), "ZMQ_IPV6");
            check(zmq_setsockopt(socket.get(), ZMQ_MAXMSGSIZE, &max_size, sizeof(max_size)), "ZMQ_MAXMSGSIZE");
            check(zmq_connect(socket.get(), m_endpoint.c_str()), "zmq_connect");
          }
          const auto deadline = std::chrono::steady_clock::now() +
            std::chrono::milliseconds(work->timeout);
          auto wait = [&](short events)
          {
            while (std::chrono::steady_clock::now() < deadline)
            {
              {
                std::lock_guard<std::mutex> lock(m_mutex);
                if (m_stopping || work->cancelled.load())
                  throw std::runtime_error("ZMQ wallet RPC stopped");
              }
              zmq_pollitem_t item{socket.get(), 0, events, 0};
              const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now()).count();
              const auto slice = std::clamp<int64_t>(remaining, 0, 100);
              const int ready = zmq_poll(&item, 1, static_cast<long>(slice));
              if (ready < 0 && zmq_errno() == EINTR)
                continue;
              check(ready, "zmq_poll");
              if (item.revents & events)
                return;
            }
            throw std::runtime_error("ZMQ wallet RPC timed out");
          };
          wait(ZMQ_POLLOUT);
          const auto sent_at = std::chrono::steady_clock::now();
          check(zmq_send(socket.get(), work->frame.data(), work->frame.size(), ZMQ_DONTWAIT), "zmq_send");
          wait(ZMQ_POLLIN);
          zmq_msg_t frame;
          check(zmq_msg_init(&frame), "zmq_msg_init");
          auto close_frame = epee::misc_utils::create_scope_leave_handler([&] { zmq_msg_close(&frame); });
          check(zmq_msg_recv(&frame, socket.get(), ZMQ_DONTWAIT), "zmq_msg_recv");
          if (zmq_msg_more(&frame) || zmq_msg_size(&frame) > max_response_size ||
              zmq_msg_size(&frame) < prefix_size ||
              std::memcmp(zmq_msg_data(&frame), prefix, prefix_size) != 0)
            throw std::runtime_error("Invalid ZMQ wallet RPC response framing");
          const char* data = static_cast<const char*>(zmq_msg_data(&frame));
          response reply;
          if (!epee::serialization::load_t_from_binary(reply,
              std::string(data + prefix_size, zmq_msg_size(&frame) - prefix_size)) ||
              reply.code < 100 || reply.code > 599)
            throw std::runtime_error("Invalid ZMQ wallet RPC response");
          const auto elapsed = std::max<int64_t>(1, std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - sent_at).count());
          m_download_speed.store(zmq_msg_size(&frame) * uint64_t(1000000) / elapsed);
          work->result.set_value(std::move(reply));
        }
        catch (const std::exception&)
        {
          // A timed-out REQ socket cannot safely receive the next request's reply.
          socket.reset();
          work->result.set_exception(std::current_exception());
        }
        {
          std::lock_guard<std::mutex> lock(m_mutex);
          m_active.reset();
        }
      }
    }

    std::string m_endpoint;
    std::mutex m_call_mutex;
    std::mutex m_mutex;
    std::condition_variable m_wakeup;
    bool m_stopping = false;
    std::shared_ptr<job> m_job;
    std::shared_ptr<job> m_active;
    std::thread m_thread;
    std::atomic<uint64_t> m_download_speed{0};
  };
}
#endif

namespace tools
{
  bool zmq_rpc_available()
  {
#ifdef ENABLE_ZMQ
    return true;
#else
    return false;
#endif
  }

  std::shared_ptr<i_daemon_rpc_transport> make_zmq_rpc_transport(const std::string& endpoint)
  {
#ifdef ENABLE_ZMQ
    return std::make_shared<zmq_rpc_transport>(endpoint);
#else
    (void)endpoint;
    throw std::runtime_error("ZMQ RPC is not compiled in; enable ENABLE_ZMQ or select --daemon-transport http");
#endif
  }
}
