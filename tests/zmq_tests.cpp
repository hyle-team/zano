#include "gtest/gtest.h"
#include "zmq/zmq_server.h"

#include <chrono>
#include <memory>
#include <stdexcept>
#include <zmq.h>

namespace
{
  struct context_deleter
  {
    void operator()(void* ptr) const { zmq_ctx_term(ptr); }
  };
  struct socket_deleter
  {
    void operator()(void* ptr) const { zmq_close(ptr); }
  };
  using socket_ptr = std::unique_ptr<void, socket_deleter>;

  socket_ptr connect_socket(void* context, int type, const std::string& endpoint)
  {
    socket_ptr socket(zmq_socket(context, type));
    if (!socket)
      throw std::runtime_error(zmq_strerror(zmq_errno()));
    const int timeout = 1000, linger = 0;
    if (zmq_setsockopt(socket.get(), ZMQ_RCVTIMEO, &timeout, sizeof(timeout)) ||
        zmq_setsockopt(socket.get(), ZMQ_SNDTIMEO, &timeout, sizeof(timeout)) ||
        zmq_setsockopt(socket.get(), ZMQ_LINGER, &linger, sizeof(linger)) ||
        zmq_connect(socket.get(), endpoint.c_str()))
      throw std::runtime_error(zmq_strerror(zmq_errno()));
    return socket;
  }

  std::string receive(void* socket)
  {
    zmq_msg_t frame;
    if (zmq_msg_init(&frame) != 0)
      throw std::runtime_error(zmq_strerror(zmq_errno()));
    const int result = zmq_msg_recv(&frame, socket, 0);
    std::string out;
    if (result >= 0)
      out.assign(static_cast<const char*>(zmq_msg_data(&frame)), zmq_msg_size(&frame));
    zmq_msg_close(&frame);
    if (result < 0)
      throw std::runtime_error(zmq_strerror(zmq_errno()));
    return out;
  }
}

TEST(zmq_server, request_reply_and_multipart_recovery)
{
  std::atomic<unsigned> errors{0};
  currency::zmq_server server([](const std::string& request) { return "reply:" + request; },
    [&](const std::string&) { ++errors; });
  server.start("tcp://127.0.0.1:*", {});
  std::unique_ptr<void, context_deleter> context(zmq_ctx_new());
  auto client = connect_socket(context.get(), ZMQ_REQ, server.rpc_endpoint());
  ASSERT_EQ(5, zmq_send(client.get(), "first", 5, 0));
  EXPECT_EQ("reply:first", receive(client.get()));
  ASSERT_EQ(3, zmq_send(client.get(), "one", 3, ZMQ_SNDMORE));
  ASSERT_EQ(3, zmq_send(client.get(), "two", 3, 0));
  EXPECT_NE(std::string::npos, receive(client.get()).find("\"code\":-32600"));
  ASSERT_EQ(4, zmq_send(client.get(), "next", 4, 0));
  EXPECT_EQ("reply:next", receive(client.get()));
  server.stop();
  EXPECT_EQ(0u, errors);
}

TEST(zmq_server, pub_single_frame_topic_filter_and_order)
{
  std::atomic<unsigned> errors{0};
  currency::zmq_server server({}, [&](const std::string&) { ++errors; });
  server.start("", {"tcp://127.0.0.1:*", "tcp://127.0.0.1:*"});
  std::unique_ptr<void, context_deleter> context(zmq_ctx_new());
  auto subscriber = connect_socket(context.get(), ZMQ_SUB, server.pub_endpoints().back());
  const std::string prefix = "json-minimal-chain_main:";
  ASSERT_EQ(0, zmq_setsockopt(subscriber.get(), ZMQ_SUBSCRIBE, prefix.data(), prefix.size()));
  bool connected = false;
  for (unsigned attempt = 0; attempt < 30 && !connected; ++attempt)
  {
    ASSERT_TRUE(server.publish(prefix + "{}"));
    zmq_pollitem_t item{subscriber.get(), 0, ZMQ_POLLIN, 0};
    ASSERT_GE(zmq_poll(&item, 1, 50), 0);
    if (item.revents)
    {
      EXPECT_EQ(prefix + "{}", receive(subscriber.get()));
      connected = true;
    }
  }
  ASSERT_TRUE(connected);
  // Drain handshake probes before testing ordered application events.
  while (true)
  {
    zmq_pollitem_t item{subscriber.get(), 0, ZMQ_POLLIN, 0};
    ASSERT_GE(zmq_poll(&item, 1, 50), 0);
    if (!item.revents)
      break;
    receive(subscriber.get());
  }
  ASSERT_TRUE(server.publish("json-minimal-txpool_add:[]"));
  ASSERT_TRUE(server.publish(prefix + "{\"first_height\":1}"));
  ASSERT_TRUE(server.publish(prefix + "{\"first_height\":2}"));
  EXPECT_EQ(prefix + "{\"first_height\":1}", receive(subscriber.get()));
  EXPECT_EQ(prefix + "{\"first_height\":2}", receive(subscriber.get()));
  int more = 1;
  size_t size = sizeof(more);
  ASSERT_EQ(0, zmq_getsockopt(subscriber.get(), ZMQ_RCVMORE, &more, &size));
  EXPECT_EQ(0, more);
  server.stop();
  EXPECT_EQ(0u, errors);
}

TEST(zmq_server, bind_failure_and_idle_shutdown)
{
  currency::zmq_server server({}, [](const std::string&) {});
  EXPECT_THROW(server.start("", {"invalid://endpoint"}), std::runtime_error);
  server.start("", {"tcp://127.0.0.1:*"});
  currency::zmq_server conflict({}, [](const std::string&) {});
  EXPECT_THROW(conflict.start("", server.pub_endpoints()), std::runtime_error);
  const auto start = std::chrono::steady_clock::now();
  server.stop();
  EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(1));
  EXPECT_FALSE(server.publish("json-minimal-chain_main:{}"));
}

TEST(zmq_server, oversized_notification_is_reported)
{
  std::atomic<unsigned> errors{0};
  currency::zmq_server server({}, [&](const std::string&) { ++errors; });
  server.start("", {"tcp://127.0.0.1:*"});
  EXPECT_TRUE(server.publish(std::string(currency::zmq_server::max_message_size, 'x')));
  EXPECT_FALSE(server.publish(std::string(currency::zmq_server::max_message_size + 1, 'x')));
  EXPECT_EQ(1u, errors);
}

TEST(zmq_server, queue_byte_limit_drops_only_overflow)
{
  std::promise<void> entered, release;
  auto entered_future = entered.get_future();
  auto release_future = release.get_future();
  std::atomic<unsigned> errors{0};
  currency::zmq_server server([&](const std::string&)
  {
    entered.set_value();
    release_future.wait();
    return "{}";
  }, [&](const std::string&) { ++errors; });
  server.start("tcp://127.0.0.1:*", {"tcp://127.0.0.1:*"});
  std::unique_ptr<void, context_deleter> context(zmq_ctx_new());
  auto client = connect_socket(context.get(), ZMQ_REQ, server.rpc_endpoint());
  const int sent = zmq_send(client.get(), "{}", 2, 0);
  const auto status = entered_future.wait_for(std::chrono::seconds(2));
  if (sent != 2 || status != std::future_status::ready)
  {
    release.set_value();
    FAIL() << "RPC worker did not reach queue-limit test barrier";
  }
  const size_t size = currency::zmq_server::max_message_size;
  EXPECT_TRUE(server.publish(std::string(size, 'a')));
  EXPECT_TRUE(server.publish(std::string(size, 'b')));
  EXPECT_FALSE(server.publish("c"));
  EXPECT_EQ(1u, errors);
  release.set_value();
  EXPECT_EQ("{}", receive(client.get()));
  server.stop();
}

TEST(zmq_server, unexpected_worker_failure_is_reported_and_stoppable)
{
  std::atomic<unsigned> errors{0};
  std::promise<void> failed;
  auto failure = failed.get_future();
  currency::zmq_server server([](const std::string&) -> std::string
  {
    throw std::runtime_error("test handler failure");
  }, [&](const std::string&) { ++errors; }, [&] { failed.set_value(); });
  server.start("tcp://127.0.0.1:*", {});
  std::unique_ptr<void, context_deleter> context(zmq_ctx_new());
  auto client = connect_socket(context.get(), ZMQ_REQ, server.rpc_endpoint());
  ASSERT_EQ(2, zmq_send(client.get(), "{}", 2, 0));
  EXPECT_EQ(std::future_status::ready, failure.wait_for(std::chrono::seconds(2)));
  server.stop();
  EXPECT_EQ(1u, errors);
}
