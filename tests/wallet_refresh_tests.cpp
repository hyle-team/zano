#include "include_base_utils.h"
#include "gtest/gtest.h"
#include "wallet/daemon_refresh.h"

#include <chrono>
#include <stdexcept>
#include <thread>
#include <vector>

#ifdef ENABLE_ZMQ
#include "zmq/zmq_server.h"
#include <zmq.h>
#include <mutex>
#endif

namespace
{
  using refresh = tools::daemon_refresh;
  using namespace std::chrono;
}

TEST(wallet_refresh, selects_daemon_host_and_validates_overrides)
{
  EXPECT_EQ("tcp://localhost:19113", refresh::endpoint_for_daemon("http://localhost:11211"));
  EXPECT_EQ("tcp://192.0.2.10:19113", refresh::endpoint_for_daemon("192.0.2.10:11211"));
  EXPECT_EQ("tcp://node.example:19113", refresh::endpoint_for_daemon("https://node.example/rpc"));
  EXPECT_EQ("tcp://[::1]:19113", refresh::endpoint_for_daemon("http://[::1]:11211"));
  EXPECT_EQ("tcp://node.example:19113", refresh::endpoint_for_daemon("tcp://node.example:19112"));
  EXPECT_EQ("tcp://node.example:19112", refresh::endpoint_for_daemon("http://node.example", "", 19112));
  EXPECT_EQ("tcp://other.example:12345",
    refresh::endpoint_for_daemon("http://localhost", "tcp://other.example:12345"));
  EXPECT_THROW(refresh::endpoint_for_daemon("http://"), std::invalid_argument);
  for (const auto& endpoint : {"tcp://localhost:0", "tcp://localhost:65536",
      "tcp://*:19113", "tcp://localhost", "http://localhost:19113"})
    EXPECT_THROW(refresh::endpoint_for_daemon("http://localhost", endpoint), std::invalid_argument);
}

TEST(wallet_refresh, polls_every_two_seconds_without_notifications)
{
  refresh client("", [](const std::string&) {});
  const refresh::clock::time_point start{};
  EXPECT_TRUE(client.refresh_needed(start));
  EXPECT_FALSE(client.refresh_needed(start + milliseconds(1999)));
  EXPECT_TRUE(client.refresh_needed(start + seconds(2)));
  EXPECT_FALSE(client.refresh_needed(start + seconds(3)));
  EXPECT_TRUE(client.refresh_needed(start + seconds(4)));
  client.refresh_failed(start + seconds(10));
  EXPECT_FALSE(client.refresh_needed(start + seconds(10)));
  EXPECT_FALSE(client.refresh_needed(start + seconds(12) - milliseconds(1)));
  EXPECT_TRUE(client.refresh_needed(start + seconds(12)));
}

#ifndef ENABLE_ZMQ
TEST(wallet_refresh, compiled_without_zmq_explicitly_reports_polling_fallback)
{
  std::vector<std::string> messages;
  refresh client("tcp://127.0.0.1:19113", [&](const std::string& message) { messages.push_back(message); });
  ASSERT_FALSE(messages.empty());
  EXPECT_NE(std::string::npos, messages.back().find("not compiled"));
  EXPECT_FALSE(client.notifications_connected());
  const refresh::clock::time_point start{};
  EXPECT_TRUE(client.refresh_needed(start));
  EXPECT_TRUE(client.refresh_needed(start + seconds(2)));
}
#else
namespace
{
  class captured_log final : public epee::log_space::ibase_log_stream
  {
  public:
    bool out_buffer(const char* buffer, int size, int, int, const char*) override
    {
      std::lock_guard<std::mutex> lock(m_mutex);
      m_text.append(buffer, size);
      return true;
    }

    int get_type() override { return LOGGER_DUMP; }

    std::string text()
    {
      std::lock_guard<std::mutex> lock(m_mutex);
      return m_text;
    }

  private:
    std::mutex m_mutex;
    std::string m_text;
  };

  class log_capture
  {
  public:
    log_capture() : m_previous_level(epee::log_space::get_set_log_detalisation_level()),
      m_stream(new captured_log)
    {
      epee::log_space::log_singletone::add_logger(m_stream);
    }

    ~log_capture()
    {
      epee::log_space::log_singletone::remove_logger(LOGGER_DUMP);
      epee::log_space::get_set_log_detalisation_level(true, m_previous_level);
    }

    std::string text() { return m_stream->text(); }

  private:
    int m_previous_level;
    captured_log* m_stream;
  };

  class publisher
  {
  public:
    publisher()
    {
      m_context = zmq_ctx_new();
      if (!m_context)
        throw std::runtime_error(zmq_strerror(zmq_errno()));
      m_socket = zmq_socket(m_context, ZMQ_XPUB);
      if (!m_socket)
      {
        zmq_ctx_term(m_context);
        throw std::runtime_error(zmq_strerror(zmq_errno()));
      }
      const int linger = 0, timeout = 3000;
      if (zmq_setsockopt(m_socket, ZMQ_LINGER, &linger, sizeof(linger)) ||
          zmq_setsockopt(m_socket, ZMQ_RCVTIMEO, &timeout, sizeof(timeout)))
      {
        close();
        throw std::runtime_error("Cannot configure test publisher");
      }
    }

    ~publisher() { close(); }

    std::string bind(const std::string& endpoint)
    {
      if (zmq_bind(m_socket, endpoint.c_str()))
        throw std::runtime_error(zmq_strerror(zmq_errno()));
      char actual[256];
      size_t size = sizeof(actual);
      if (zmq_getsockopt(m_socket, ZMQ_LAST_ENDPOINT, actual, &size))
        throw std::runtime_error(zmq_strerror(zmq_errno()));
      return actual;
    }

    bool wait_for_subscriptions()
    {
      bool chain = false, pool = false;
      for (unsigned count = 0; count < 10 && !(chain && pool); ++count)
      {
        char buffer[256];
        const int size = zmq_recv(m_socket, buffer, sizeof(buffer), 0);
        if (size <= 1 || size > static_cast<int>(sizeof(buffer)))
          return false;
        if (buffer[0] != 1)
          continue;
        const std::string topic(buffer + 1, size - 1);
        chain |= topic == "json-minimal-chain_main:";
        pool |= topic == "json-minimal-txpool_add:";
      }
      return chain && pool;
    }

    void send(const std::string& frame, int flags = 0)
    {
      if (zmq_send(m_socket, frame.data(), frame.size(), flags) < 0)
        throw std::runtime_error(zmq_strerror(zmq_errno()));
    }

    void close()
    {
      if (m_socket)
        zmq_close(m_socket);
      if (m_context)
        zmq_ctx_term(m_context);
      m_socket = m_context = nullptr;
    }

  private:
    void* m_context = nullptr;
    void* m_socket = nullptr;
  };

  template<class Predicate>
  bool wait_for(Predicate predicate)
  {
    const auto deadline = steady_clock::now() + seconds(5);
    do
    {
      if (predicate())
        return true;
      std::this_thread::sleep_for(milliseconds(10));
    } while (steady_clock::now() < deadline);
    return false;
  }
}

TEST(wallet_refresh, notifications_reconciliation_and_failed_refresh_retry)
{
  publisher server;
  const auto endpoint = server.bind("tcp://127.0.0.1:*");
  const auto localhost_endpoint = "tcp://localhost" + endpoint.substr(endpoint.rfind(':'));
  refresh client(localhost_endpoint, [](const std::string&) {});
  ASSERT_TRUE(server.wait_for_subscriptions());
  ASSERT_TRUE(wait_for([&] { return client.notifications_connected(); }));
  const auto start = refresh::clock::now();
  EXPECT_TRUE(client.refresh_needed(start));
  EXPECT_FALSE(client.refresh_needed(start + seconds(2)));
  EXPECT_FALSE(client.refresh_needed(start + seconds(59)));
  EXPECT_TRUE(client.refresh_needed(start + seconds(60)));
  client.refresh_failed(start + seconds(61));
  EXPECT_FALSE(client.refresh_needed(start + seconds(62)));
  EXPECT_TRUE(client.refresh_needed(start + seconds(63)));

  server.send("json-full-chain_main:[]");
  server.send("json-minimal-chain_main:{}");
  ASSERT_TRUE(wait_for([&] { return client.refresh_needed(start + seconds(65)); }));
  EXPECT_FALSE(client.refresh_needed(start + seconds(65) + milliseconds(500)));
  server.send("json-minimal-txpool_add:[]");
  ASSERT_TRUE(wait_for([&] { return client.refresh_needed(start + seconds(67)); }));
}

TEST(wallet_refresh, publication_and_receipt_logging_follow_level_without_payloads)
{
  log_capture logs;
  epee::log_space::get_set_log_detalisation_level(true, LOG_LEVEL_1);
  currency::zmq_server server({}, [](const std::string& message) { ADD_FAILURE() << message; });
  server.start("", {"tcp://127.0.0.1:*"});
  refresh client(server.pub_endpoints().front(), [](const std::string&) {});
  ASSERT_TRUE(wait_for([&] { return client.notifications_connected(); }));
  const auto start = refresh::clock::now();
  ASSERT_TRUE(client.refresh_needed(start));
  const std::string frame = "json-minimal-chain_main:{\"test_payload_marker\":\"not-for-logs\"}";
  ASSERT_TRUE(wait_for([&] {
    if (!server.publish(frame))
      throw std::runtime_error("Cannot publish logging test notification");
    return client.refresh_needed(start + seconds(2));
  }));
  EXPECT_TRUE(logs.text().empty());

  epee::log_space::get_set_log_detalisation_level(true, LOG_LEVEL_2);
  const auto metadata = "topic=json-minimal-chain_main bytes=" + std::to_string(frame.size());
  ASSERT_TRUE(wait_for([&] {
    if (!server.publish(frame))
      throw std::runtime_error("Cannot publish logging test notification");
    const auto text = logs.text();
    return text.find("ZMQ published " + metadata) != std::string::npos &&
      text.find("Daemon ZMQ received " + metadata) != std::string::npos;
  }));
  EXPECT_EQ(std::string::npos, logs.text().find("test_payload_marker"));
  EXPECT_EQ(std::string::npos, logs.text().find("not-for-logs"));
}

TEST(wallet_refresh, disconnected_polling_and_reconnect_resynchronization)
{
  publisher server;
  const auto endpoint = server.bind("tcp://127.0.0.1:*");
  refresh client(endpoint, [](const std::string&) {});
  ASSERT_TRUE(server.wait_for_subscriptions());
  ASSERT_TRUE(wait_for([&] { return client.notifications_connected(); }));
  const auto start = refresh::clock::now();
  ASSERT_TRUE(client.refresh_needed(start));
  server.close();
  ASSERT_TRUE(wait_for([&] { return !client.notifications_connected(); }));
  EXPECT_TRUE(client.refresh_needed(start + seconds(2)));
  EXPECT_FALSE(client.refresh_needed(start + seconds(3)));
  EXPECT_TRUE(client.refresh_needed(start + seconds(4)));

  publisher replacement;
  replacement.bind(endpoint);
  ASSERT_TRUE(replacement.wait_for_subscriptions());
  ASSERT_TRUE(wait_for([&] { return client.notifications_connected(); }));
  EXPECT_TRUE(client.refresh_needed(start + seconds(6)));
  EXPECT_FALSE(client.refresh_needed(start + seconds(8)));
  replacement.send("json-minimal-chain_main:{}");
  EXPECT_TRUE(wait_for([&] { return client.refresh_needed(start + seconds(8)); }));
}

TEST(wallet_refresh, unavailable_publisher_falls_back_and_shutdown_does_not_wait_for_connection)
{
  publisher reservation;
  const auto endpoint = reservation.bind("tcp://127.0.0.1:*");
  reservation.close();
  const auto start = steady_clock::now();
  {
    refresh client(endpoint, [](const std::string&) {});
    EXPECT_TRUE(client.refresh_needed(start));
    EXPECT_TRUE(client.refresh_needed(start + seconds(2)));
    EXPECT_FALSE(client.notifications_connected());
  }
  EXPECT_LT(steady_clock::now() - start, seconds(1));
}

TEST(wallet_refresh, ignores_multipart_hints_and_recovers_for_valid_events)
{
  publisher server;
  const auto endpoint = server.bind("tcp://127.0.0.1:*");
  std::atomic<unsigned> malformed{0};
  refresh client(endpoint, [&](const std::string& message) {
    if (message.find("multipart") != std::string::npos)
      ++malformed;
  });
  ASSERT_TRUE(server.wait_for_subscriptions());
  ASSERT_TRUE(wait_for([&] { return client.notifications_connected(); }));
  const auto start = refresh::clock::now();
  ASSERT_TRUE(client.refresh_needed(start));
  server.send("json-full-chain_main:[]");
  server.send("json-minimal-chain_main:{}", ZMQ_SNDMORE);
  server.send("unexpected second frame");
  ASSERT_TRUE(wait_for([&] { return malformed.load() == 1; }));
  EXPECT_FALSE(client.refresh_needed(start + seconds(2)));
  server.send("json-minimal-txpool_add:[]");
  EXPECT_TRUE(wait_for([&] { return client.refresh_needed(start + seconds(2)); }));
}
#endif
