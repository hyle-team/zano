#pragma once

#include <memory>
#include <cstdint>
#include <string>

namespace tools
{
  struct i_daemon_rpc_transport
  {
    virtual ~i_daemon_rpc_transport() = default;
    virtual bool invoke(const std::string& uri, const std::string& request,
      int& code, std::string& response, unsigned timeout_ms) = 0;
    virtual bool check_connection(unsigned timeout_ms) = 0;
    virtual void cancel_pending_requests() = 0;
    virtual uint64_t get_download_speed() const = 0;
  };

  bool zmq_rpc_available();
  std::shared_ptr<i_daemon_rpc_transport> make_zmq_rpc_transport(const std::string& endpoint);
}
