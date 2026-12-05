#include "include_base_utils.h"
#include "zmq_daemon.h"
#include "zmq_server.h"
#include "common/command_line.h"
#include "currency_core/currency_core.h"
#include "rpc/core_rpc_server.h"

#include <boost/asio/ip/address.hpp>
#include <stdexcept>

namespace currency
{
  namespace
  {
    const command_line::arg_descriptor<bool> arg_no_zmq("no-zmq", "Disable both ZMQ interfaces");
    const command_line::arg_descriptor<std::string> arg_bind_ip("zmq-rpc-bind-ip", "ZMQ RPC IP literal", "127.0.0.1");
    const command_line::arg_descriptor<uint16_t> arg_bind_port("zmq-rpc-bind-port", "Enable ZMQ RPC on this port (0 disables RPC)", 0);
    const command_line::arg_descriptor<std::vector<std::string>> arg_pub("zmq-pub", "Publish events at this ZMQ endpoint (repeatable)");
    const command_line::arg_descriptor<bool> arg_external("confirm-zmq-rpc-external-bind", "Confirm unauthenticated external ZMQ RPC access");
    const command_line::arg_descriptor<bool> arg_restricted("restricted-zmq-rpc", "Only allow read-only ZMQ RPC methods");

    std::string hash_hex(const crypto::hash& hash)
    {
      return epee::string_tools::pod_to_hex(hash);
    }

    template<typename T>
    std::string full_record(const T& object, const crypto::hash& id)
    {
      std::string blob;
      if (!t_serializable_object_to_blob(object, blob))
        throw std::runtime_error("Zano object serialization failed");
      return "{\"id\":\"" + hash_hex(id) + "\",\"blob\":\"" +
        epee::string_tools::buff_to_hex_nodelimer(blob) + "\"}";
    }

    void notify_chain(zmq_server& server, blockchain_storage& chain, const std::vector<block>& blocks)
    {
      std::string ids, full;
      for (const auto& block : blocks)
      {
        if (!ids.empty())
        {
          ids += ',';
          full += ',';
        }
        const auto id = get_block_hash(block);
        ids += '"' + hash_hex(id) + '"';
        full += full_record(block, id);
      }
      const auto& first = blocks.front();
      server.publish("json-minimal-chain_main:{\"first_height\":" + std::to_string(get_block_height(first)) +
        ",\"first_prev_id\":\"" + hash_hex(first.prev_id) + "\",\"ids\":[" + ids + "]}");
      server.publish("json-full-chain_main:[" + full + "]");

      const auto& tip = blocks.back();
      server.publish("json-full-miner_data:{\"height\":" + std::to_string(get_block_height(tip) + 1) +
        ",\"prev_id\":\"" + hash_hex(get_block_hash(tip)) +
        "\",\"pow_difficulty\":\"" + chain.get_cached_next_difficulty(false).convert_to<std::string>() +
        "\",\"pos_difficulty\":\"" + chain.get_cached_next_difficulty(true).convert_to<std::string>() + "\"}");
    }
  }

  void init_zmq_options(boost::program_options::options_description& desc)
  {
    command_line::add_arg(desc, arg_no_zmq);
    command_line::add_arg(desc, arg_bind_ip);
    command_line::add_arg(desc, arg_bind_port);
    command_line::add_arg(desc, arg_pub);
    command_line::add_arg(desc, arg_external);
    command_line::add_arg(desc, arg_restricted);
  }

  std::shared_ptr<zmq_server> start_zmq(const boost::program_options::variables_map& vm,
    core& cr, core_rpc_server& rpc, std::function<void()> fatal_error)
  {
    const auto port = command_line::get_arg(vm, arg_bind_port);
    const auto endpoints = command_line::get_arg(vm, arg_pub);
    if (command_line::get_arg(vm, arg_no_zmq))
    {
      if (port || !endpoints.empty())
        LOG_PRINT_L0("--no-zmq overrides --zmq-rpc-bind-port and --zmq-pub");
      return nullptr;
    }
    if (!port && endpoints.empty())
      return nullptr;

    std::string endpoint;
    if (port)
    {
      std::string ip = command_line::get_arg(vm, arg_bind_ip);
      if (ip.size() >= 2 && ip.front() == '[' && ip.back() == ']')
        ip = ip.substr(1, ip.size() - 2);
      boost::system::error_code error;
      auto address = boost::asio::ip::make_address(ip, error);
      if (error)
        throw std::invalid_argument("Invalid --zmq-rpc-bind-ip; expected an IP literal");
      if (!address.is_loopback() && !command_line::get_arg(vm, arg_external))
        throw std::invalid_argument("External ZMQ RPC requires --confirm-zmq-rpc-external-bind; use a trusted network or SSH tunnel");
      if (!address.is_loopback())
        LOG_PRINT_L0("WARNING: ZMQ RPC has no encryption or authentication; do not expose it to untrusted clients");
      endpoint = "tcp://" + (address.is_v6() ? "[" + ip + "]" : ip) + ":" + std::to_string(port);
    }
    for (const auto& pub : endpoints)
    {
      if (pub.empty() || pub.find('\0') != std::string::npos)
        throw std::invalid_argument("Invalid --zmq-pub endpoint");
      LOG_PRINT_L0("WARNING: ZMQ PUB exposes public chain/mempool events without encryption or authentication: " << pub);
    }

    const bool restricted = command_line::get_arg(vm, arg_restricted);
    auto report_error = [](const std::string& error) { LOG_ERROR(error); };
    auto server = std::make_shared<zmq_server>(
      [&rpc, restricted](const std::string& request) { return rpc.handle_zmq_request(request, restricted); },
      report_error, fatal_error);
    server->start(endpoint, endpoints);
    if (!server->rpc_endpoint().empty())
      LOG_PRINT_L0("ZMQ RPC listening at " << server->rpc_endpoint());
    for (const auto& pub : server->pub_endpoints())
      LOG_PRINT_L0("ZMQ PUB listening at " << pub);

    if (server->publishing())
    {
      std::weak_ptr<zmq_server> weak = server;
      auto& chain = cr.get_blockchain_storage();
      chain.set_block_notify([weak, &chain, report_error](const std::vector<block>& blocks)
      {
        if (auto server = weak.lock())
        {
          try
          {
            notify_chain(*server, chain, blocks);
          }
          catch (const std::exception& error)
          {
            report_error(std::string("ZMQ block notification failed: ") + error.what());
          }
        }
      });
      cr.get_tx_pool().set_txpool_notify([weak, report_error](const transaction& tx, const crypto::hash& id, uint64_t size, uint64_t fee)
      {
        if (auto server = weak.lock())
        {
          try
          {
            server->publish("json-minimal-txpool_add:[{\"id\":\"" + hash_hex(id) +
              "\",\"blob_size\":" + std::to_string(size) + ",\"fee\":" + std::to_string(fee) + "}]");
            server->publish("json-full-txpool_add:[" + full_record(tx, id) + "]");
          }
          catch (const std::exception& error)
          {
            report_error(std::string("ZMQ transaction notification failed: ") + error.what());
          }
        }
      });
    }
    return server;
  }
}
