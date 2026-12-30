// Copyright (c) 2014-2025 Zano Project
// Copyright (c) 2014-2018 The Louisdor Project
// Copyright (c) 2012-2013 The Cryptonote developers
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#pragma once

#include "version.h"
#include "string_tools.h"
#include "common/command_line.h"
#include "common/util.h"
#include "net/net_helper.h"
#include "math_helper.h"
#include "p2p_protocol_defs.h"
#include "net_peerlist_boost_serialization.h"
#include "net/local_ip.h"
#include "crypto/crypto.h"
#include "storages/levin_abstract_invoke2.h"


namespace nodetool
{
  //zero network before launch
  const static boost::uuids::uuid P2P_NETWORK_ID = { { 0x11, 0x10, 0x01, 0x11, 0x01, 0x01, 0x11, 0x01, 0x10, 0x11, P2P_NETWORK_ID_TESTNET_FLAG, 0x11, 0x01, 0x11, 0x21, P2P_NETWORK_ID_VER} };

  namespace
  {
    const command_line::arg_descriptor<std::string>               arg_p2p_bind_ip                    ("p2p-bind-ip", "Interface for p2p network protocol", "0.0.0.0");
    const command_line::arg_descriptor<std::string>               arg_p2p_bind_port                  ("p2p-bind-port", "Port for p2p network protocol", boost::to_string(P2P_DEFAULT_PORT));
    const command_line::arg_descriptor<uint32_t>                  arg_p2p_external_port              ("p2p-external-port", "External port for p2p network protocol (if port forwarding used with NAT)", 0);
    const command_line::arg_descriptor<bool>                      arg_p2p_allow_local_ip             ("allow-local-ip", "Allow local ip add to peer list, mostly in debug purposes");
    const command_line::arg_descriptor<std::vector<std::string> > arg_p2p_add_peer                   ("add-peer", "Manually add peer to local peerlist");
    const command_line::arg_descriptor<std::vector<std::string> > arg_p2p_add_priority_node          ("add-priority-node", "Specify list of peers to connect to and attempt to keep the connection open");
    const command_line::arg_descriptor<bool>                      arg_p2p_use_only_priority_nodes    ("use-only-priority-nodes", "Connect only to priority nodes");
    const command_line::arg_descriptor<std::vector<std::string> > arg_p2p_seed_node                  ("seed-node", "Connect to a node to retrieve peer addresses, and disconnect");
    const command_line::arg_descriptor<bool>                      arg_p2p_hide_my_port               ("hide-my-port", "Do not announce yourself as peerlist candidate"); 
    const command_line::arg_descriptor<bool>                      arg_p2p_offline_mode               ( "offline-mode", "Don't connect to any node and reject any connections");
    const command_line::arg_descriptor<bool>                      arg_p2p_disable_debug_reqs         ( "disable-debug-p2p-requests", "Disable p2p debug requests");
    const command_line::arg_descriptor<uint32_t>                  arg_p2p_ip_auto_blocking           ( "p2p-ip-auto-blocking", "Enable (1) or disable (0) peers auto-blocking by IP <0|1>. Default: 1", 1);
    const command_line::arg_descriptor<uint32_t>                  arg_p2p_server_threads             ( "p2p-server-threads", "Specify number of p2p server threads. Default: 10", P2P_SERVER_DEFAULT_THREADS_NUM);
  }

  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  void node_server<t_payload_net_handler>::init_options(boost::program_options::options_description& desc)
  {
    command_line::add_arg(desc, arg_p2p_bind_ip);
    command_line::add_arg(desc, arg_p2p_bind_port);
    command_line::add_arg(desc, arg_p2p_external_port);
    command_line::add_arg(desc, arg_p2p_allow_local_ip);
    command_line::add_arg(desc, arg_p2p_add_peer);
    command_line::add_arg(desc, arg_p2p_add_priority_node);
    command_line::add_arg(desc, arg_p2p_seed_node);    
    command_line::add_arg(desc, arg_p2p_hide_my_port);   
    command_line::add_arg(desc, arg_p2p_offline_mode);
    command_line::add_arg(desc, arg_p2p_disable_debug_reqs);
    command_line::add_arg(desc, arg_p2p_use_only_priority_nodes);
    command_line::add_arg(desc, arg_p2p_ip_auto_blocking);
    command_line::add_arg(desc, arg_p2p_server_threads);
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::init_config()
  {
    //
    TRY_ENTRY();
    bool r = string_tools::hex_to_pod(P2P_MAINTAINERS_PUB_KEY, m_maintainers_pub_key);
    CHECK_AND_ASSERT_MES(r, false, "Failed to parse P2P_MAINTAINERS_PUB_KEY = " << P2P_MAINTAINERS_PUB_KEY);

    std::string state_file_path = m_config_folder + "/" + P2P_NET_DATA_FILENAME;
    boost::system::error_code ec = AUTO_VAL_INIT(ec);
    std::time_t last_update_time  = boost::filesystem::last_write_time(state_file_path, ec);
    //let's assume that if p2p peer list file stored more then 2 weeks ago, 
    //then it outdated and we need to fetch peerlist from seed nodes 
    if (!ec &&  time(nullptr) - last_update_time < 86400 * 14)
    {      
      tools::unserialize_obj_from_file(*this, state_file_path);
    }

    //always use new id, to be able differ cloned computers
    m_config.m_peer_id  = crypto::rand<uint64_t>();

    handle_alert_conditions();
    
    //at this moment we have hardcoded config
    m_config.m_net_config.handshake_interval = P2P_DEFAULT_HANDSHAKE_INTERVAL;
    m_config.m_net_config.connections_count = P2P_DEFAULT_CONNECTIONS_COUNT;
    m_config.m_net_config.config_id = 0; // initial config
    m_config.m_net_config.connection_timeout = P2P_DEFAULT_CONNECTION_TIMEOUT;
    m_config.m_net_config.ping_connection_timeout = P2P_DEFAULT_PING_CONNECTION_TIMEOUT;
    m_config.m_net_config.send_peerlist_sz = P2P_DEFAULT_PEERS_IN_HANDSHAKE;
    m_config.m_net_config.default_max_inc_count = P2P_DEFAULT_MAX_INCOMING_CONNECTIONS_COUNT;

    m_first_connection_maker_call = true;
    CATCH_ENTRY_L0("node_server::init_config", false);
    return true;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  void node_server<t_payload_net_handler>::for_each_connection(std::function<bool(typename t_payload_net_handler::connection_context&, peerid_type)> f)
  {
    m_net_server.get_config_object().foreach_connection([&](p2p_connection_context& cntx){
      return f(cntx, cntx.peer_id);
    });
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::is_remote_ip_allowed(uint32_t addr, bool is_incoming)
  {
    if (m_offline_mode)
      return false;

    if (is_incoming)
    {

      // total limit and per-IP limit
      size_t per_ip_count = 0;
      size_t inbound_count = 0;
      m_net_server.get_config_object().foreach_connection([&](const p2p_connection_context& cntxt)
        {
          if (cntxt.m_is_income && cntxt.m_remote_ip == addr)
            ++per_ip_count;
          if (cntxt.m_is_income)
            ++inbound_count;
          return true;
        });

      if (per_ip_count >= P2P_DEFAULT_MAX_CONNECTIONS_PER_IP)
        return false;

      if (m_p2p_manual_config.incoming_connections_limit) 
      {
        if (inbound_count >= *m_p2p_manual_config.incoming_connections_limit) return false;
      }
      else 
      {
        if (inbound_count >= m_config.m_net_config.default_max_inc_count) return false;
      }

      if (m_use_only_priority_peers)
        return false;

    }

    bool ignore_auto_blocked_list = !m_ip_auto_blocking_enabled;
    return !is_ip_in_blacklist(addr, ignore_auto_blocked_list);
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::is_ip_good_for_adding_to_peerlist(uint32_t addr)
  {
    if (m_offline_mode)
      return false;

    // even if IP auto blocking is disabled, bad peers should not be added to peerlists and be shared with other nodes

    return !is_ip_in_blacklist(addr);
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::is_ip_in_blacklist(uint32_t addr, bool ignore_auto_blocked_list /* = false */)
  {
    CRITICAL_REGION_LOCAL(m_blocked_ips_lock);
    
    //first check permanently blocked ip
    if (m_permanently_blocked_ips.find(addr) != m_permanently_blocked_ips.end())
      return true;

    if (ignore_auto_blocked_list)
      return false;

    //check temporary blocked 
    auto it = m_blocked_ips.find(addr);
    if (it == m_blocked_ips.end())
      return false;

    if (time(nullptr) - it->second > P2P_IP_BLOCKTIME)
    {
      m_blocked_ips.erase(it);
      LOG_PRINT_CYAN("IP " << string_tools::get_ip_string_from_int32(addr) << " is unblocked due to blocking expiration.", LOG_LEVEL_0);
      return false;
    }

    return true;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::reload_p2p_manual_config(bool silent)
  {
    std::set<uint32_t> new_block_list;
    std::list<net_address> new_priority_peers;
    {
      CRITICAL_REGION_LOCAL(m_p2p_manual_config_lock);
      p2p_config_data config = AUTO_VAL_INIT(config);
      std::string p2p_config_file_path = m_config_folder + "/" + P2P_MANUAL_CONFIG_FILENAME;
      bool r = epee::serialization::load_t_from_json_file(config, p2p_config_file_path);
      if (!r)
      {
        if (!silent)
        {
          LOG_PRINT_L0("P2P network config file is missing or not loaded");
        }
        return true;
      }
      //loaded json, let's try to load blacklist
      for (const std::string& ip_str_entry : config.ip_black_list)
      {
        uint32_t ip = 0;
        if (!string_tools::get_ip_int32_from_string(ip, ip_str_entry))
        {
          LOG_ERROR("P2P network config file loading error: failed to convert '" << ip_str_entry << "' to ip address");
          return false;
        }
        new_block_list.insert(ip);
      }  

      if (config.priority_peers_list.size())
      {
        bool r = parse_peerlist(config.priority_peers_list, new_priority_peers);
        CHECK_AND_ASSERT_MES(r, false, "Failed to parse priority peers");
      }

      m_p2p_manual_config = config;


      //override some of the settings 
      if (m_p2p_manual_config.use_only_priority_peers)
      {
        m_use_only_priority_peers = *m_p2p_manual_config.use_only_priority_peers;
      }

      m_priority_peers = new_priority_peers;


      if (m_p2p_manual_config.incoming_connections_limit && *m_p2p_manual_config.incoming_connections_limit == 0)
      {
        m_hide_my_port = true;
      }

      if (m_p2p_manual_config.outgoing_connections_limit && *m_p2p_manual_config.outgoing_connections_limit == 0)
      {
        //TODO: consider if need to do this
        //m_offline_mode = true; 
      }

    }


    //TODO: this command when passed to running daemon via command line option might be multi-thread-unsafe, subject for refactoring
    //CRITICAL_REGION_LOCAL(m_permanently_blocked_ips_lock);
    m_permanently_blocked_ips.clear();
    m_permanently_blocked_ips = new_block_list;

    LOG_PRINT_L0("P2P network manual config file loaded (some of the P2P command-line options might be overridden by '" << P2P_MANUAL_CONFIG_FILENAME << "').");
    return true;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::block_ip(uint32_t addr)
  {
    CRITICAL_REGION_LOCAL(m_blocked_ips_lock);
    m_blocked_ips[addr] = time(nullptr);
    m_peerlist.remove_peers_by_ip_from_all(addr);
    LOG_PRINT_CYAN("IP " << string_tools::get_ip_string_from_int32(addr) << " blocked and removed from peerlist", LOG_LEVEL_0);
    return true;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::add_ip_fail(uint32_t address)
  {
    CRITICAL_REGION_LOCAL(m_ip_fails_score_lock);
    uint64_t fails = ++m_ip_fails_score[address];
    if(fails > P2P_IP_FAILS_BEFOR_BLOCK)
    {
      auto it = m_ip_fails_score.find(address);
      CHECK_AND_ASSERT_MES(it != m_ip_fails_score.end(), false, "internal error");
      it->second = P2P_IP_FAILS_BEFOR_BLOCK/2;
      block_ip(address);
    }
    else
    {
      LOG_PRINT_CYAN("IP " << string_tools::get_ip_string_from_int32(address) << ": fail recorded, total fails count: " << fails, LOG_LEVEL_2);
    }
    return true;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::is_stop_signal_sent()
  {
    return m_net_server.is_stop_signal_sent();
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::parse_peer_from_string(nodetool::net_address& pe, const std::string& node_addr)
  {
    return string_tools::parse_peer_from_string(pe.ip, pe.port, node_addr);
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::parse_peerlist(const std::vector<std::string>& perrs_str, std::list<net_address>& peers)
  {
    for (const std::string& pr_str : perrs_str)
    {
      nodetool::net_address na = AUTO_VAL_INIT(na);
      bool r = parse_peer_from_string(na, pr_str);
      CHECK_AND_ASSERT_MES(r, false, "Failed to parse address from string: " << pr_str);
      peers.push_back(na);
    }
    return true;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::handle_command_line(const boost::program_options::variables_map& vm)
  {
    m_bind_ip = command_line::get_arg(vm, arg_p2p_bind_ip);
    m_port = command_line::get_arg(vm, arg_p2p_bind_port);
    m_external_port = command_line::get_arg(vm, arg_p2p_external_port);
    m_allow_local_ip = command_line::get_arg(vm, arg_p2p_allow_local_ip);
    m_offline_mode = command_line::get_arg(vm, arg_p2p_offline_mode);
    m_debug_requests_enabled = !command_line::get_arg(vm, arg_p2p_disable_debug_reqs);
    m_ip_auto_blocking_enabled = (command_line::get_arg(vm, arg_p2p_ip_auto_blocking) != 0);
    
    if (command_line::has_arg(vm, arg_p2p_server_threads))
    {
      m_threads_count = command_line::get_arg(vm, arg_p2p_server_threads);
      if (m_threads_count < 2)
      {
        LOG_ERROR("P2P server threads number number is too low: " << m_threads_count << "(why would you do that?!)");
        return false;
      }
      LOG_PRINT_L0("P2P server threads number is overridden with " << m_threads_count);
      if (m_threads_count < P2P_SERVER_DEFAULT_THREADS_NUM)
      {
        LOG_PRINT_RED_L0("Warning: P2P server threads number is overridden with low number: " << m_threads_count << "(why would you do that?!)");
      }
    }

    LOG_PRINT_L0("p2p peers auto-blocking is " << (m_ip_auto_blocking_enabled ? "enabled" : "disabled"));

    if (m_offline_mode)
    {
      LOG_PRINT_CYAN("Daemon running in offline mode", LOG_LEVEL_0);
    }

    if (command_line::has_arg(vm, arg_p2p_add_peer))
    {       
      std::vector<std::string> perrs = command_line::get_arg(vm, arg_p2p_add_peer);
      for(const std::string& pr_str: perrs)
      {
        nodetool::peerlist_entry pe = AUTO_VAL_INIT(pe);
        pe.id = crypto::rand<uint64_t>();
        bool r = parse_peer_from_string(pe.adr, pr_str);
        CHECK_AND_ASSERT_MES(r, false, "Failed to parse address from string: " << pr_str);
        m_command_line_peers.push_back(pe);
      }
    }

    if (command_line::has_arg(vm, arg_p2p_add_priority_node))
    {       
      std::vector<std::string> perrs = command_line::get_arg(vm, arg_p2p_add_priority_node);
      bool r = parse_peerlist(perrs, m_priority_peers);
      CHECK_AND_ASSERT_MES(r, false, "Failed to parse priority peers");
    }
    if(command_line::has_arg(vm, arg_p2p_use_only_priority_nodes))
      m_use_only_priority_peers = true;


    if (command_line::has_arg(vm, arg_p2p_seed_node))
    {
      std::vector<std::string> seed_perrs = command_line::get_arg(vm, arg_p2p_seed_node);
      for(const std::string& pr_str: seed_perrs)
      {
        nodetool::net_address na = AUTO_VAL_INIT(na);
        bool r = parse_peer_from_string(na, pr_str);
        CHECK_AND_ASSERT_MES(r, false, "Failed to parse seed address from string: " << pr_str);
        m_seed_nodes.push_back(na);
      }
    }
    if(command_line::has_arg(vm, arg_p2p_hide_my_port))
      m_hide_my_port = true;  
    
    return true;
  }
  //-----------------------------------------------------------------------------------
  namespace
  {



    template<typename T>
    bool append_net_address(T& nodes, const std::string& addr)
    {
      using namespace boost::asio;

      size_t pos = addr.find_last_of(':');
      CHECK_AND_ASSERT_MES(std::string::npos != pos && addr.length() - 1 != pos && 0 != pos, false, "Failed to parse seed address from string: '" << addr << '\'');
      std::string host = addr.substr(0, pos);
      std::string port = addr.substr(pos + 1);
      int iport = 0;
      bool r = epee::string_tools::get_xtype_from_string(iport, port);
      CHECK_AND_ASSERT_MES(r, false, "wrong port string format");
      return append_net_address(nodes, host, iport);

    }
    template<typename T>
    bool append_net_address(T& nodes, const std::string& host, int port)
    {
      using namespace boost::asio;

      std::string portstr = std::to_string(port);

      io_service io_srv;
      ip::tcp::resolver resolver(io_srv);
      ip::tcp::resolver::query query(host, portstr);
      boost::system::error_code ec;
      ip::tcp::resolver::iterator i = resolver.resolve(query, ec);
      CHECK_AND_NO_ASSERT_MES(!ec, false, "Failed to resolve host name '" << host << "': " << ec.message() << ':' << ec.value());

      ip::tcp::resolver::iterator iend;
      for (; i != iend; ++i)
      {
        ip::tcp::endpoint endpoint = *i;
        if (endpoint.address().is_v4())
        {
          nodetool::net_address na;
          na.ip = boost::asio::detail::socket_ops::host_to_network_long(endpoint.address().to_v4().to_ulong());
          na.port = endpoint.port();
          nodes.push_back(na);
          LOG_PRINT_L4("Added seed node: " << endpoint.address().to_v4().to_string(ec) << ':' << na.port);
        }
        else
        {
          LOG_PRINT_L2("IPv6 doesn't supported, skip '" << host << "' -> " << endpoint.address().to_v6().to_string(ec));
        }
      }

      return true;
    }
  }

  #define ADD_HARDCODED_SEED_NODE(host, port) append_net_address(m_seed_nodes, host, port);
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::init(const boost::program_options::variables_map& vm)
  {
#ifndef TESTNET
    //TODO:
    //ADD_HARDCODED_SEED_NODE(std::string("0.0.0.0:") + std::to_string(P2P_DEFAULT_PORT));
    ADD_HARDCODED_SEED_NODE("95.217.43.225", P2P_DEFAULT_PORT);
    ADD_HARDCODED_SEED_NODE("94.130.137.230", P2P_DEFAULT_PORT);
    ADD_HARDCODED_SEED_NODE("95.217.42.247", P2P_DEFAULT_PORT);
    ADD_HARDCODED_SEED_NODE("94.130.160.115", P2P_DEFAULT_PORT);
    ADD_HARDCODED_SEED_NODE("195.201.107.230", P2P_DEFAULT_PORT);
    ADD_HARDCODED_SEED_NODE("95.217.46.49", P2P_DEFAULT_PORT);
    ADD_HARDCODED_SEED_NODE("159.69.76.144", P2P_DEFAULT_PORT);
    ADD_HARDCODED_SEED_NODE("144.76.183.143", P2P_DEFAULT_PORT);
#else
    // TESTNET
    ADD_HARDCODED_SEED_NODE("95.217.43.225", P2P_DEFAULT_PORT);
    ADD_HARDCODED_SEED_NODE("94.130.137.230", P2P_DEFAULT_PORT);
    ADD_HARDCODED_SEED_NODE("95.217.42.247", P2P_DEFAULT_PORT);
    ADD_HARDCODED_SEED_NODE("94.130.160.115", P2P_DEFAULT_PORT);
    ADD_HARDCODED_SEED_NODE("195.201.107.230", P2P_DEFAULT_PORT);
    ADD_HARDCODED_SEED_NODE("95.217.46.49", P2P_DEFAULT_PORT);
    ADD_HARDCODED_SEED_NODE("159.69.76.144", P2P_DEFAULT_PORT);
    ADD_HARDCODED_SEED_NODE("144.76.183.143", P2P_DEFAULT_PORT);
#endif

    bool res = handle_command_line(vm);
    CHECK_AND_ASSERT_MES(res, false, "Failed to handle command line");
    m_config_folder = command_line::get_arg(vm, command_line::arg_data_dir);

    res = init_config();
    CHECK_AND_ASSERT_MES(res, false, "Failed to init config.");

    res = m_peerlist.init(m_allow_local_ip);
    CHECK_AND_ASSERT_MES(res, false, "Failed to init peerlist.");


    for(auto& p: m_command_line_peers)
      m_peerlist.append_with_peer_white(p);
    
    //only in case if we really sure that we have external visible ip
    m_have_address = true;
    m_ip_address = 0;
    m_last_stat_request_time = 0;

    //configure self
    m_net_server.set_threads_prefix("P2P");
    m_net_server.get_config_object().m_pcommands_handler = this;
    m_net_server.get_config_object().m_invoke_timeout = P2P_DEFAULT_INVOKE_TIMEOUT;
    m_net_server.set_connection_filter(this);

    //try to bind
    LOG_PRINT_L1("P2P binding on " << m_bind_ip << ":" << m_port << " ...");
    res = m_net_server.init_server(m_port, m_bind_ip);
    CHECK_AND_ASSERT_MES(res, false, "Failed to bind server P2P service to " << m_bind_ip << ":" << m_port);

    m_listenning_port = m_net_server.get_bound_port();
    LOG_PRINT_GREEN("P2P service bound to " << m_bind_ip << ":" << m_listenning_port, LOG_LEVEL_0);
    if(m_external_port)
      LOG_PRINT_L0("External port defined as " << m_external_port);


    reload_p2p_manual_config(true);

    return res;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  typename node_server<t_payload_net_handler>::payload_net_handler& node_server<t_payload_net_handler>::get_payload_object()
  {
    return m_payload_handler;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::run(bool sync_call)
  {

    m_net_server.add_idle_handler(boost::bind(&node_server<t_payload_net_handler>::idle_worker, this), 1000);
    m_net_server.add_idle_handler(boost::bind(&t_payload_net_handler::on_idle, &m_payload_handler), 1000);

    //go to loop
    LOG_PRINT("Run net_service loop( " << m_threads_count << " threads)...", LOG_LEVEL_0);
    if(!m_net_server.run_server(m_threads_count, sync_call))
    {
      LOG_ERROR("Failed to run net tcp server!");
    }

    if(sync_call)
      LOG_PRINT("net_service loop stopped.", LOG_LEVEL_0);
    return true;
  }

  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  uint64_t node_server<t_payload_net_handler>::get_connections_count()
  {
    return m_net_server.get_config_object().get_connections_count();
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::deinit()
  {
    m_peerlist.deinit();
    m_net_server.deinit_server();
    return store_config();
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::store_config()
  {

    TRY_ENTRY();
    if (!tools::create_directories_if_necessary(m_config_folder))
    {
      LOG_PRINT_L0("Failed to create data directory: " << m_config_folder);
      return false;
    }

    std::string state_file_path = m_config_folder + "/" + P2P_NET_DATA_FILENAME;
    tools::serialize_obj_to_file(*this, state_file_path);    
    CATCH_ENTRY_L0("node_server<t_payload_net_handler>::save", false);
    return true;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  void node_server<t_payload_net_handler>::send_stop_signal()
  {
    m_net_server.send_stop_signal();
    LOG_PRINT_L0("[node] Stop signal sent");
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::get_maintainers_info(maintainers_info_external& me)
  {
    me.ver_major = m_maintainers_info_local.ver_major;
    me.ver_minor = m_maintainers_info_local.ver_minor;
    me.ver_revision = m_maintainers_info_local.ver_revision;
    me.build_no = m_maintainers_info_local.build_no;
    me.mode = m_alert_mode;
    return true;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  void node_server<t_payload_net_handler>::get_ip_block_list(std::map<uint32_t, time_t>& blocklist)
  {
    CRITICAL_REGION_LOCAL(m_blocked_ips_lock);
    blocklist = m_blocked_ips;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::on_maintainers_entry_update()
  {
    LOG_PRINT_CHANNEL_COLOR2(NULL, NULL, "Fresh maintainers info recieved(timestamp: " << m_maintainers_info_local.timestamp << ")", LOG_LEVEL_0, epee::log_space::console_color_magenta);
    if(PROJECT_VERSION_BUILD_NO < m_maintainers_info_local.build_no)
    {
      LOG_PRINT_CHANNEL_COLOR2(NULL, NULL, "Newer version avaliable: " << static_cast<uint32_t>(m_maintainers_info_local.ver_major) <<
                                                "." << static_cast<uint32_t>(m_maintainers_info_local.ver_minor) <<
                                                "." << static_cast<uint32_t>(m_maintainers_info_local.ver_revision) <<
                                                "." << static_cast<uint32_t>(m_maintainers_info_local.build_no) <<
                                                ", current version: " <<  PROJECT_VERSION_LONG, LOG_LEVEL_0, epee::log_space::console_color_magenta);
    }
    handle_alert_conditions();

    return true;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
   bool node_server<t_payload_net_handler>::handle_maintainers_entry(const maintainers_entry& me)
   {
     if(me.sign == AUTO_VAL_INIT(me.sign))//todo: make null_sig (and other null_xxx) available out of currency namespace
       return true;

     bool r = crypto::check_signature(crypto::cn_fast_hash(me.maintainers_info_buff.data(), me.maintainers_info_buff.size()), m_maintainers_pub_key, me.sign);
     CHECK_AND_ASSERT_MES(r, false, "Failed to check signature in maintainers_entry");
     //signature ok, load from blob
     maintainers_info mi = AUTO_VAL_INIT(mi);
     r = epee::serialization::load_t_from_binary(mi, me.maintainers_info_buff);
     CHECK_AND_ASSERT_MES(r, false, "Failed to load maintainers_info from maintainers_entry buff");
     if(mi.timestamp > m_maintainers_info_local.timestamp)
     {
       //lets update new
       CRITICAL_REGION_LOCAL(m_maintainers_local_lock);
       m_maintainers_entry_local = me;
       m_maintainers_info_local = mi;
       on_maintainers_entry_update();
     }
     return true;
   }
  //-----------------------------------------------------------------------------------
   template<class t_payload_net_handler>
   bool node_server<t_payload_net_handler>::fill_maintainers_entry(maintainers_entry& me)
   {
     me = m_maintainers_entry_local;
     return true;
   }
   //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::do_handshake_with_peer(peerid_type& pi, p2p_connection_context& context_, bool just_take_peerlist)
  {
    typename COMMAND_HANDSHAKE::request arg = AUTO_VAL_INIT(arg);
    typename COMMAND_HANDSHAKE::response rsp = AUTO_VAL_INIT(rsp);
    get_local_node_data(arg.node_data);
    m_payload_handler.get_payload_sync_data(arg.payload_data);
    fill_maintainers_entry(arg.maintrs_entry);
    
    simple_event ev;
    std::atomic<bool> hsh_result(false);
    
    bool r = net_utils::async_invoke_remote_command2<typename COMMAND_HANDSHAKE::response>(context_.m_connection_id, COMMAND_HANDSHAKE::ID, arg, m_net_server.get_config_object(), 
      [this, &pi, &ev, &hsh_result, &just_take_peerlist](int code, const typename COMMAND_HANDSHAKE::response& rsp, p2p_connection_context& context)
    {
      misc_utils::auto_scope_leave_caller scope_exit_handler = misc_utils::create_scope_leave_handler([&](){ev.raise();});

      if(code < 0)
      {
        LOG_PRINT_CC_RED(context, "COMMAND_HANDSHAKE invoke failed. (" << code <<  ", " << levin::get_err_descr(code) << ")", LOG_LEVEL_0);
        return;
      }

      if(rsp.node_data.network_id != P2P_NETWORK_ID)
      {
        LOG_ERROR_CCONTEXT("COMMAND_HANDSHAKE Failed, wrong network!, closing connection.");
        return;
      }

      if (!m_payload_handler.is_remote_client_version_allowed(rsp.payload_data.client_version))
      {
        LOG_PRINT_CC_YELLOW(context, "COMMAND_HANDSHAKE Failed, wrong client version: " << rsp.payload_data.client_version << ", closing connection.", LOG_LEVEL_1);
        return;
      }

      if(!handle_maintainers_entry(rsp.maintrs_entry))
      {
        LOG_ERROR_CCONTEXT("COMMAND_HANDSHAKE Failed, wrong maintainers entry!, closing connection.");
        return;
      }

      if(!handle_remote_peerlist(rsp.local_peerlist, rsp.node_data.local_time, context))
      {
        LOG_ERROR_CCONTEXT("COMMAND_HANDSHAKE: failed to handle_remote_peerlist(...), closing connection.");
        add_ip_fail(context.m_remote_ip);
        return;
      }
      hsh_result = true;
      if(!just_take_peerlist)
      {
        if(!m_payload_handler.process_payload_sync_data(rsp.payload_data, context, true))
        {
          LOG_PRINT_L1("COMMAND_HANDSHAKE invoked, but process_payload_sync_data returned false, dropping connection.");
          hsh_result = false;
          return;
        }

        if (is_peer_id_used(rsp.node_data.peer_id))
        {
          LOG_PRINT_L1("It seems that peer " << std::hex << rsp.node_data.peer_id << " has already been connected, dropping connection");
          hsh_result = false;
          return;
        }

        pi = context.peer_id = rsp.node_data.peer_id;
        m_peerlist.set_peer_just_seen(rsp.node_data.peer_id, context.m_remote_ip, context.m_remote_port);

        if(rsp.node_data.peer_id == m_config.m_peer_id)
        {
          LOG_PRINT_L1("Connection to self detected, dropping connection");
          hsh_result = false;
          return;
        }
        LOG_PRINT_L1(" COMMAND_HANDSHAKE INVOKED OK");
      }else
      {
        LOG_PRINT_L0(" COMMAND_HANDSHAKE(AND CLOSE) INVOKED OK");
        //m_net_server.get_config_object().close(context_.m_connection_id);
      }
    }, P2P_DEFAULT_HANDSHAKE_INVOKE_TIMEOUT);

    if(r)
    {
      ev.wait();
    }

    if(!hsh_result)
    {
      LOG_PRINT_CC_L1(context_, "COMMAND_HANDSHAKE Failed, closing connection");
      m_net_server.get_config_object().close(context_.m_connection_id);
    }

    return hsh_result;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::do_peer_timed_sync(const net_utils::connection_context_base& context_, peerid_type peer_id)
  {
    typename COMMAND_TIMED_SYNC::request arg = AUTO_VAL_INIT(arg);
    m_payload_handler.get_payload_sync_data(arg.payload_data);
    fill_maintainers_entry(arg.maintrs_entry);

    bool r = net_utils::async_invoke_remote_command2<typename COMMAND_TIMED_SYNC::response>(context_.m_connection_id, COMMAND_TIMED_SYNC::ID, arg, m_net_server.get_config_object(), 
      [this](int code, const typename COMMAND_TIMED_SYNC::response& rsp, p2p_connection_context& context)
    {
      if(code < 0)
      {
        LOG_PRINT_CC_RED(context, "COMMAND_TIMED_SYNC invoke failed. (" << code <<  ", " << levin::get_err_descr(code) << ")", LOG_LEVEL_1);
        return;
      }

      if(!handle_maintainers_entry(rsp.maintrs_entry))
      {
        LOG_ERROR_CCONTEXT("COMMAND_HANDSHAKE Failed, wrong maintainers entry!, closing connection.");
        drop_connection(context);
        return;
      }

      if(!handle_remote_peerlist(rsp.local_peerlist, rsp.local_time, context))
      {
        LOG_ERROR_CCONTEXT("COMMAND_TIMED_SYNC: failed to handle_remote_peerlist(...), closing connection.");
        m_net_server.get_config_object().close(context.m_connection_id );
        add_ip_fail(context.m_remote_ip);
        return;
      }
      if(!context.m_is_income)
        m_peerlist.set_peer_just_seen(context.peer_id, context.m_remote_ip, context.m_remote_port);
      m_payload_handler.process_payload_sync_data(rsp.payload_data, context, false);
    });

    if(!r)
    {
      LOG_PRINT_CC_L2(context_, "COMMAND_TIMED_SYNC Failed");
      return false;
    }
    return true;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  size_t node_server<t_payload_net_handler>::get_random_index_with_fixed_probability(size_t max_index)
  {
    //divide by zero workaround
    if(!max_index)
      return 0;

    size_t x = crypto::rand<size_t>()%(max_index+1);
    size_t res = (x*x*x)/(max_index*max_index); //parabola \/
    LOG_PRINT_L3("Random connection index=" << res << "(x="<< x << ", max_index=" << max_index << ")");
    return res;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::is_peer_id_used(const peerid_type id)
  {
    if (id == m_config.m_peer_id)
      return true; // ourself

    bool used = false;
    m_net_server.get_config_object().foreach_connection([&](const p2p_connection_context& cntxt)
    {
      if (id == cntxt.peer_id)
      {
        used = true;
        return false; // stop enumerating
      }
      return true;
    });

    return used;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::is_peer_used(const peerlist_entry& peer)
  {

    if(m_config.m_peer_id == peer.id)
      return true;//dont make connections to ourself

    bool used = false;
    m_net_server.get_config_object().foreach_connection([&](const p2p_connection_context& cntxt)
    {
      if(cntxt.peer_id == peer.id || (!cntxt.m_is_income && peer.adr.ip == cntxt.m_remote_ip && peer.adr.port == cntxt.m_remote_port))
      {
        used = true;
        return false;//stop enumerating
      }
      return true;
    });

    return used;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::is_addr_connected(const net_address& peer)
  {
    bool connected = false;
    m_net_server.get_config_object().foreach_connection([&](const p2p_connection_context& cntxt)
    {
      if(!cntxt.m_is_income && peer.ip == cntxt.m_remote_ip && peer.port == cntxt.m_remote_port)
      {
        connected = true;
        return false;//stop enumerating
      }
      return true;
    });

    return connected;
  }

  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::try_to_connect_and_handshake_with_new_peer(const net_address& na, bool just_take_peerlist, uint64_t last_seen_stamp, bool white)
  {
    LOG_PRINT_L1("Connecting to " << string_tools::get_ip_string_from_int32(na.ip)  << ":" << string_tools::num_to_string_fast(na.port) << "(white=" << white << ", last_seen: " << (last_seen_stamp?misc_utils::get_time_interval_string(time(NULL) - last_seen_stamp):"never" ) << ")...");

    typename net_server::t_connection_context con = AUTO_VAL_INIT(con);
    bool res = m_net_server.connect(string_tools::get_ip_string_from_int32(na.ip),
      string_tools::num_to_string_fast(na.port),
      m_config.m_net_config.connection_timeout,
      con);
    if(!res)
    {
      LOG_PRINT_L1("Connect failed to "
        << string_tools::get_ip_string_from_int32(na.ip)
        << ":" << string_tools::num_to_string_fast(na.port)
        /*<< ", try " << try_count*/);
      return false;
    }
    peerid_type pi = AUTO_VAL_INIT(pi);
    res = do_handshake_with_peer(pi, con, just_take_peerlist);
    if(!res)
    {
      LOG_PRINT_CC_L0(con, "Failed to HANDSHAKE with peer "
        << string_tools::get_ip_string_from_int32(na.ip)
        << ":" << string_tools::num_to_string_fast(na.port)
        << ", closing connection");
      m_net_server.get_config_object().close(con.m_connection_id);
      return false;
    }

    if(just_take_peerlist)
    {
      m_net_server.get_config_object().close(con.m_connection_id);
      LOG_PRINT_CC_GREEN(con, "CONNECTION HANDSHAKED OK AND CLOSED with peer " << string_tools::get_ip_string_from_int32(na.ip) << ":" << string_tools::num_to_string_fast(na.port), LOG_LEVEL_2);
      return true;
    }

    if (is_ip_good_for_adding_to_peerlist(na.ip)) // additional check to avoid IP shown up in peers in the case of non-blocking incoming connections
    {
      //update last seen and push it to peerlist manager
      peerlist_entry pe_local = AUTO_VAL_INIT(pe_local);
      pe_local.adr = na;
      pe_local.id = pi;
      time(&pe_local.last_seen);
      m_peerlist.append_with_peer_white(pe_local);
    }

    LOG_PRINT_CC_GREEN(con, "CONNECTION HANDSHAKED OK with peer " << string_tools::get_ip_string_from_int32(na.ip) << ":" << string_tools::num_to_string_fast(na.port), LOG_LEVEL_2);
    return true;
  }
  //-----------------------------------------------------------------------------------  
  template<class t_payload_net_handler>
  void node_server<t_payload_net_handler>::cache_connect_fail_info(const net_address& addr)
  {
    CRITICAL_REGION_LOCAL(m_conn_fails_cache_lock);
    if (m_conn_fails_cache.size() >= P2P_FAILED_ADDR_CACHE_MAX_SIZE && m_conn_fails_cache.find(addr) == m_conn_fails_cache.end())
    {
      auto oldest = std::min_element(m_conn_fails_cache.begin(), m_conn_fails_cache.end(),
        [](const std::pair<const net_address, time_t>& a, const std::pair<const net_address, time_t>& b) { return a.second < b.second; });
      m_conn_fails_cache.erase(oldest);
    }
    m_conn_fails_cache[addr] = time(NULL);
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::is_addr_recently_failed(const net_address& addr)
  {
    CRITICAL_REGION_LOCAL(m_conn_fails_cache_lock);
    auto it = m_conn_fails_cache.find(addr);
    if(it == m_conn_fails_cache.end())
      return false;

    if(time(NULL) - it->second > P2P_FAILED_ADDR_FORGET_SECONDS)
      return false;
    else
      return true;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::make_new_connection_from_peerlist(bool use_white_list)
  {
    size_t local_peers_count = use_white_list ? m_peerlist.get_white_peers_count():m_peerlist.get_gray_peers_count();
    if(!local_peers_count)
      return false;//no peers

    size_t max_random_index = std::min<uint64_t>(local_peers_count -1, 50);

    std::set<size_t> tried_peers;

    size_t try_count = 0;
    size_t rand_count = 0;
    size_t peer_index = 0;
    size_t peers_count = use_white_list ? m_peerlist.get_white_peers_count() : m_peerlist.get_gray_peers_count();
    while (rand_count < (max_random_index + 1) * 3 && try_count < 10 && !m_net_server.is_stop_signal_sent() && peer_index < peers_count)
    {

      ++rand_count;
      if (peers_count > 15)
        peer_index = get_random_index_with_fixed_probability(max_random_index);

      CHECK_AND_ASSERT_MES(peer_index < local_peers_count, false, "random_starter_index < peers_local.size() failed!!");

      if (tried_peers.count(peer_index))
      {
        ++peer_index;
        continue;
      }

      tried_peers.insert(peer_index);
      peerlist_entry pe = AUTO_VAL_INIT(pe);
      bool r = use_white_list ? m_peerlist.get_white_peer_by_index(pe, peer_index):m_peerlist.get_gray_peer_by_index(pe, peer_index);
      if (!r) return true;
      //CHECK_AND_ASSERT_MES(r, false, "Failed to get random peer from peerlist(white:" << use_white_list << ")");

      ++try_count;

      if (is_peer_used(pe))
      {
        ++peer_index;
        continue;
      }

      if (!is_remote_ip_allowed(pe.adr.ip, false))
      {
        ++peer_index;
        continue;
      }

      if (is_addr_recently_failed(pe.adr))
      {
        ++peer_index;
        continue;
      }

      LOG_PRINT_L1("Selected peer: " << pe.id << " " << string_tools::get_ip_string_from_int32(pe.adr.ip) << ":" << boost::lexical_cast<std::string>(pe.adr.port) << "[white=" << use_white_list << "] last_seen: " << (pe.last_seen ? misc_utils::get_time_interval_string(time(NULL) - pe.last_seen) : "never"));
      
      if(!try_to_connect_and_handshake_with_new_peer(pe.adr, false, pe.last_seen, use_white_list))
      {
        cache_connect_fail_info(pe.adr);
        ++peer_index;
        continue;
      }

      return true;
    }
    return false;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::connections_maker()
  {
    if (m_offline_mode)
      return true;

    if(!m_peerlist.get_white_peers_count() && m_seed_nodes.size() && !m_priority_peers.size() && !m_use_only_priority_peers)
    {
      size_t try_count = 0;
      size_t current_index = crypto::rand<size_t>()%m_seed_nodes.size();
      while(true)
      {        
        if(m_net_server.is_stop_signal_sent())
          return false;

        if(try_to_connect_and_handshake_with_new_peer(m_seed_nodes[current_index], true))
          break;
        if(++try_count > m_seed_nodes.size())
        {
          LOG_PRINT_RED_L0("Failed to connect to any of seed peers, continuing without seeds");
          break;
        }
        if(++current_index >= m_seed_nodes.size())
          current_index = 0;
      }
    }

    for(const net_address& na: m_priority_peers)
    {
      if(m_net_server.is_stop_signal_sent())
        return false;

      if(is_addr_connected(na))
        continue;
      if (!try_to_connect_and_handshake_with_new_peer(na))
      {
        LOG_PRINT_L0("connection to priority node " << string_tools::get_ip_string_from_int32(na.ip) << ":" << string_tools::num_to_string_fast(na.port) << " failed");
      }
    }
    if(m_use_only_priority_peers)
      return true;

    size_t expected_white_connections = (m_config.m_net_config.connections_count*P2P_DEFAULT_WHITELIST_CONNECTIONS_PERCENT)/100;

    size_t out_conn_count = count_outgoing_connections(true);
    bool need_more_connections = false;
    if (m_p2p_manual_config.outgoing_connections_limit)
    {
      // m_p2p_manual_config always override default settings from m_config.m_net_config
      need_more_connections = out_conn_count < *m_p2p_manual_config.outgoing_connections_limit;
    }
    else
    {
      // use default policy
      need_more_connections = out_conn_count < m_config.m_net_config.connections_count;
    }

    if(need_more_connections)
    {
      if(out_conn_count < expected_white_connections)
      {
        //start from white list
        if(!make_expected_connections_count(true, expected_white_connections))
          return false;
        //and then do grey list
        if(!make_expected_connections_count(false, m_config.m_net_config.connections_count))
          return false;
      }else
      {
        //start from grey list
        if(!make_expected_connections_count(false, m_config.m_net_config.connections_count))
          return false;
        //and then do white list
        if(!make_expected_connections_count(true, m_config.m_net_config.connections_count))
          return false;
      }
    }

    return true;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::make_expected_connections_count(bool white_list, size_t expected_connections)
  {
    size_t conn_count = count_outgoing_connections(true);
    //add new connections from white peers
    while(conn_count < expected_connections)
    {
      if(m_net_server.is_stop_signal_sent())
        return false;

      if(!make_new_connection_from_peerlist(white_list))
        break;
      conn_count = count_outgoing_connections(true);
    }
    return true;
  }

  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  size_t node_server<t_payload_net_handler>::get_outgoing_connections_count()
  {
    return count_outgoing_connections(false);
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  size_t node_server<t_payload_net_handler>::count_outgoing_connections(bool handshaked_only)
  {
    size_t count = 0;
    m_net_server.get_config_object().foreach_connection([&](const p2p_connection_context& cntxt)
    {
      if (!cntxt.m_is_income && (!handshaked_only || cntxt.peer_id != 0))
        ++count;
      return true;
    });

    return count;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  size_t node_server<t_payload_net_handler>::get_incoming_connections_count()
  {
    size_t count = 0;
    m_net_server.get_config_object().foreach_connection([&](const p2p_connection_context& cntxt)
      {
        if (cntxt.m_is_income)
          ++count;
        return true;
      });

    return count;
  }
 //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::remove_dead_connections()
  {
    uint64_t curr_time = time(nullptr);
    m_net_server.get_config_object().foreach_connection([&](p2p_connection_context& cntx){
      if(curr_time - cntx.m_last_recv > P2P_IDLE_CONNECTION_KILL_INTERVAL && curr_time - cntx.m_last_send > P2P_IDLE_CONNECTION_KILL_INTERVAL)
      {
        LOG_PRINT_CC_L1(cntx, "Connection dropped due to idle");
        m_net_server.get_config_object().close(cntx.m_connection_id);        
        return true;
      }
      return true;
    });
    return true;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::idle_worker()
  {
    m_peer_handshake_idle_maker_interval.do_call(boost::bind(&node_server<t_payload_net_handler>::peer_sync_idle_maker, this));
    m_connections_maker_interval.do_call(boost::bind(&node_server<t_payload_net_handler>::connections_maker, this));
    m_peerlist_store_interval.do_call(boost::bind(&node_server<t_payload_net_handler>::store_config, this));
    m_remove_dead_conn_interval.do_call([this](){return remove_dead_connections();});

    m_calm_alert_interval.do_call([&](){return calm_alert_worker();});
    m_urgent_alert_interval.do_call([&](){return urgent_alert_worker();});
    m_critical_alert_interval.do_call([&](){return critical_alert_worker();});
    return true;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::calm_alert_worker()
  {
    if(m_alert_mode != ALERT_TYPE_CALM)
      return true;

    LOG_PRINT_CHANNEL2(NULL, NULL, "This software is outdated, please update.", LOG_LEVEL_0);
    return true;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::urgent_alert_worker()
  {
    if(m_alert_mode  != ALERT_TYPE_URGENT)
      return true;

    LOG_PRINT_CHANNEL_COLOR2(NULL, NULL, "[URGENT]:This software is dramatically outdated, please update to latest version.", LOG_LEVEL_0, epee::log_space::console_color_cyan);
    return true;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::critical_alert_worker()
  {
    if(m_alert_mode  != ALERT_TYPE_CRITICAL)
      return true;

    LOG_PRINT_CHANNEL_COLOR2(NULL, NULL, "[CRITICAL]:This software is critically outdated, please update to latest version.", LOG_LEVEL_0, epee::log_space::console_color_red);
    return true;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::handle_alert_conditions()
  {
    CRITICAL_REGION_LOCAL(m_maintainers_local_lock);
    m_alert_mode = 0;
    for(auto c: m_maintainers_info_local.conditions)
    {
      if(PROJECT_VERSION_BUILD_NO < c.if_build_less_then && c.alert_mode > m_alert_mode)
        m_alert_mode = c.alert_mode;
    }
    return true;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::peer_sync_idle_maker()
  {
    LOG_PRINT_L2("STARTED PEERLIST IDLE HANDSHAKE");
    typedef std::list<std::pair<net_utils::connection_context_base, peerid_type> > local_connects_type;
    local_connects_type cncts;
    m_net_server.get_config_object().foreach_connection([&](const p2p_connection_context& cntxt)
    {
      if(cntxt.peer_id)
        cncts.push_back(local_connects_type::value_type(cntxt, cntxt.peer_id));//do idle sync only with handshaked connections
      return true;
    });

    std::for_each(cncts.begin(), cncts.end(), [&](const typename local_connects_type::value_type& vl){do_peer_timed_sync(vl.first, vl.second);});

    LOG_PRINT_L2("FINISHED PEERLIST IDLE HANDSHAKE");
    return true;
  }
  //-----------------------------------------------------------------------------------
  /* template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::fix_time_delta(std::vector<peerlist_entry>& local_peerlist, time_t local_time, int64_t& delta)
  {
    //fix time delta
    time_t now = 0;
    time(&now);
    delta = now - local_time;

    BOOST_FOREACH(peerlist_entry& be, local_peerlist)
    {
      if(be.last_seen > local_time)
      {
        LOG_PRINT_RED_L0("FOUND FUTURE peerlist for entry " << string_tools::get_ip_string_from_int32(be.adr.ip) << ":" << be.adr.port << " last_seen: " << be.last_seen << ", local_time(on remote node):" << local_time);
        return false;
      }
      be.last_seen += delta;
    }
    return true;
  }*/
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::handle_remote_peerlist(const std::vector<peerlist_entry>& peerlist, time_t local_time, const net_utils::connection_context_base& context)
  {
    const size_t max_allowed_peerlist_size = m_payload_handler.is_hardfork_active(ZANO_HARDFORK_06) ? P2P_DEFAULT_PEERS_IN_HANDSHAKE : P2P_DEFAULT_PEERS_IN_HANDSHAKE + 2;
    if (peerlist.size() > max_allowed_peerlist_size)
    {
      LOG_PRINT_L0("Too many peers in peerlist received from remote node " << string_tools::get_ip_string_from_int32(context.m_remote_ip) << ":" << context.m_remote_port << ", peerlist size: " << peerlist.size() << ", dropping connection");
      return false;
    }

    int64_t delta = 0;
    time_t now = time(nullptr);
    std::vector<peerlist_entry> peerlist_ = peerlist;
    for(auto& pe : peerlist_)
    {
      pe.last_seen = now;
    }
    
    LOG_PRINT_L2("REMOTE PEERLIST: TIME_DELTA: " << delta << ", remote peerlist size=" << peerlist_.size());
    LOG_PRINT_L3("REMOTE PEERLIST: " <<  print_peerlist_to_string(peerlist_));
    return m_peerlist.merge_peerlist(peerlist_);
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::get_local_node_data(basic_node_data& node_data)
  {
    node_data.local_time = time(NULL);
    node_data.peer_id = m_config.m_peer_id;
    if(!m_hide_my_port)
      node_data.my_port = m_external_port ? m_external_port : m_listenning_port;
    else 
      node_data.my_port = 0;
    node_data.network_id = P2P_NETWORK_ID;
    return true;
  }
  //-----------------------------------------------------------------------------------
#ifdef ALLOW_DEBUG_COMMANDS
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::check_trust(const proof_of_trust& tr)
  {
    int64_t local_time = time(NULL);
    int64_t time_delata = local_time > tr.time ? local_time - tr.time: tr.time - local_time;
    if(time_delata > 24*60*60 )
    {
      LOG_PRINT_L0("check_trust failed to check time conditions, local_time=" <<  local_time << ", proof_time=" << tr.time);
      return false;
    }
    if(m_last_stat_request_time >= tr.time )
    {
      LOG_PRINT_L0("check_trust failed to check time conditions, last_stat_request_time=" <<  m_last_stat_request_time << ", proof_time=" << tr.time);
      return false;
    }
    if(m_config.m_peer_id != tr.peer_id)
    {
      LOG_PRINT_L0("check_trust failed: peer_id mismatch (passed " << tr.peer_id << ", expected " << m_config.m_peer_id<< ")");
      return false;
    }
    crypto::public_key pk = AUTO_VAL_INIT(pk);
    string_tools::hex_to_pod(P2P_MAINTAINERS_PUB_KEY, pk);
    crypto::hash h = tools::get_proof_of_trust_hash(tr);
    if(!crypto::check_signature(h, pk, tr.sign))
    {
      LOG_ERROR("check_trust failed: sign check failed");
      return false;
    }
    //update last request time
    m_last_stat_request_time = tr.time;
    return true;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  int node_server<t_payload_net_handler>::handle_get_stat_info(int command, typename COMMAND_REQUEST_STAT_INFO::request& arg, typename COMMAND_REQUEST_STAT_INFO::response& rsp, p2p_connection_context& context)
  {
    if(!check_trust(arg.tr))
    {
      drop_connection(context);
      return 1;
    }
    rsp.connections_count = m_net_server.get_config_object().get_connections_count();
    rsp.incoming_connections_count = rsp.connections_count - get_outgoing_connections_count();
    rsp.version = PROJECT_VERSION_LONG;
    rsp.current_log_size = tools::get_log_file_size();
    m_payload_handler.get_stat_info(arg.pr, rsp.payload_info);
    return 1;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  int node_server<t_payload_net_handler>::handle_get_network_state(int command, COMMAND_REQUEST_NETWORK_STATE::request& arg, COMMAND_REQUEST_NETWORK_STATE::response& rsp, p2p_connection_context& context)
  {
    if(!check_trust(arg.tr))
    {
      drop_connection(context);
      return 1;
    }
    m_net_server.get_config_object().foreach_connection([&](const p2p_connection_context& cntxt)
    {
      connection_entry ce;
      ce.adr.ip  = cntxt.m_remote_ip;
      ce.adr.port  = cntxt.m_remote_port;
      ce.id = cntxt.peer_id;
      ce.is_income = cntxt.m_is_income;
      ce.time_started = cntxt.m_started;
      ce.last_recv = cntxt.m_last_recv;
      ce.last_send = cntxt.m_last_send;
      size_t len = std::min(sizeof(ce.version) - 1, cntxt.m_remote_version.size());
      std::strncpy(ce.version, cntxt.m_remote_version.c_str(), len);
      ce.version[len] = 0; //null terminating just to be sure
      rsp.connections_list.push_back(ce);
      return true;
    });

    m_peerlist.get_peerlist_full(rsp.local_peerlist_gray, rsp.local_peerlist_white);
    rsp.my_id = m_config.m_peer_id;
    rsp.local_time = time(NULL);
    rsp.up_time = rsp.local_time - m_startup_time;
    return 1;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  int node_server<t_payload_net_handler>::handle_get_peer_id(int command, COMMAND_REQUEST_PEER_ID::request& arg, COMMAND_REQUEST_PEER_ID::response& rsp, p2p_connection_context& context)
  {
    rsp.my_id = m_config.m_peer_id;
    return 1;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  int node_server<t_payload_net_handler>::handle_request_anonymized_peers(int command, COMMAND_REQUEST_ANONYMIZED_PEERS::request& req, COMMAND_REQUEST_ANONYMIZED_PEERS::response& rsp, p2p_connection_context& context)
  {
    m_net_server.get_config_object().foreach_connection([&](const p2p_connection_context& cn_context)
      {
        auto& el = rsp.peers.emplace_back();
        el.inbound = cn_context.m_is_income;
        el.time_started = cn_context.m_started;
        return true;
      });

    std::shuffle(rsp.peers.begin(), rsp.peers.end(), crypto::uniform_random_bit_generator());

    return 1;
  }
#endif // #ifdef ALLOW_DEBUG_COMMANDS
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  void node_server<t_payload_net_handler>::request_callback(const epee::net_utils::connection_context_base& context)
  {
    m_net_server.get_config_object().request_callback(context.m_connection_id);
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::relay_notify_to_all(int command, const std::string& data_buff, const epee::net_utils::connection_context_base& context, std::list<epee::net_utils::connection_context_base>& relayed_peers)
  {
    relayed_peers.clear();
    m_net_server.get_config_object().foreach_connection([&](const p2p_connection_context& cntxt)
    {
      if(cntxt.peer_id && context.m_connection_id != cntxt.m_connection_id)
        relayed_peers.push_back(cntxt);
      return true;
    });

    BOOST_FOREACH(const auto& cntx, relayed_peers)
    {
      m_net_server.get_config_object().notify(command, data_buff, cntx.m_connection_id);
    }
    return true;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  void node_server<t_payload_net_handler>::get_connections(std::list<typename t_payload_net_handler::connection_context>& connections)
  {
    m_net_server.get_config_object().foreach_connection([&](const p2p_connection_context& cntxt)
    {
      connections.push_back(cntxt);
      return true;
    });
  }
  template<class t_payload_net_handler>
  void node_server<t_payload_net_handler>::callback(p2p_connection_context& context)
  {
    m_payload_handler.on_callback(context);
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::invoke_notify_to_peer(int command, const std::string& req_buff, const epee::net_utils::connection_context_base& context)
  {
    int res = m_net_server.get_config_object().notify(command, req_buff, context.m_connection_id);
    return res > 0;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::invoke_command_to_peer(int command, const std::string& req_buff, std::string& resp_buff, const epee::net_utils::connection_context_base& context)
  {
    int res = m_net_server.get_config_object().invoke(command, req_buff, resp_buff, context.m_connection_id);
    return res > 0;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::drop_connection(const epee::net_utils::connection_context_base& context)
  {
    m_net_server.get_config_object().close(context.m_connection_id);
    return true;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  misc_utils::auto_scope_leave_caller node_server<t_payload_net_handler>::try_reserve_back_ping(uint32_t ip)
  {
    CRITICAL_REGION_LOCAL(m_pending_back_pings_lock);
    if (m_pending_back_ping_ips.size() >= P2P_MAX_PENDING_BACK_PINGS || m_pending_back_ping_ips.count(ip))
      return {};

    auto reservation = misc_utils::create_scope_leave_handler([this, ip]()
    {
      CRITICAL_REGION_LOCAL(m_pending_back_pings_lock);
      m_pending_back_ping_ips.erase(ip);
    });
    m_pending_back_ping_ips.insert(ip);
    return reservation;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler> template<class t_callback>
  bool node_server<t_payload_net_handler>::try_ping(basic_node_data& node_data, p2p_connection_context& context, const t_callback& cb)
  {
    if(!node_data.my_port)
      return false;

    uint32_t actual_ip =  context.m_remote_ip;
    if(!m_peerlist.is_ip_allowed(actual_ip))
      return false;

    auto reservation = try_reserve_back_ping(actual_ip);
    if (!reservation)
      return false;

    std::string ip = string_tools::get_ip_string_from_int32(actual_ip);
    std::string port = string_tools::num_to_string_fast(node_data.my_port);
    peerid_type pr = node_data.peer_id;
    bool r = m_net_server.connect_async(ip, port, m_config.m_net_config.ping_connection_timeout, [this, cb, ip, port, pr, reservation](
      const typename net_server::t_connection_context& ping_context,
      const boost::system::error_code& ec)->bool
    {
      if(ec)
      {
        LOG_PRINT_CC_L2(ping_context, "back ping connect failed to " << ip << ":" << port);
        return false;
      }
      COMMAND_PING::request req;
      COMMAND_PING::response rsp;
      //vc2010 workaround
      /*std::string ip_ = ip;
      std::string port_=port;
      peerid_type pr_ = pr;
      auto cb_ = cb;*/
      bool inv_call_res = net_utils::async_invoke_remote_command2<COMMAND_PING::response>(ping_context.m_connection_id, COMMAND_PING::ID, req, m_net_server.get_config_object(),
        [=, reservation = reservation](int code, const COMMAND_PING::response& rsp, p2p_connection_context& context)
      {
        if(code <= 0)
        {
          LOG_PRINT_CC_L2(ping_context, "Failed to invoke COMMAND_PING to " << ip << ":" << port << "(" << code <<  ", " << levin::get_err_descr(code) << ")");
          m_net_server.get_config_object().close(ping_context.m_connection_id);
          return;
        }

        if(rsp.status != PING_OK_RESPONSE_STATUS_TEXT || pr != rsp.peer_id)
        {
          LOG_PRINT_CC_L2(ping_context, "back ping invoke wrong response \"" << rsp.status << "\" from " << ip << ":" << port << ", hsh_peer_id=" << pr << ", rsp.peer_id=" << rsp.peer_id);
          m_net_server.get_config_object().close(ping_context.m_connection_id);
          return;
        }
        m_net_server.get_config_object().close(ping_context.m_connection_id);
        cb();
      }, m_config.m_net_config.ping_connection_timeout);

      if(!inv_call_res)
      {
        LOG_PRINT_CC_L2(ping_context, "back ping invoke failed to " << ip << ":" << port);
        m_net_server.get_config_object().close(ping_context.m_connection_id);
        return false;
      }
      return true;
    });
    if(!r)
    {
      LOG_ERROR("Failed to call connect_async, network error.");
    }
    return r;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  int node_server<t_payload_net_handler>::handle_timed_sync(int command, typename COMMAND_TIMED_SYNC::request& arg, typename COMMAND_TIMED_SYNC::response& rsp, p2p_connection_context& context)
  {
    if(!handle_maintainers_entry(arg.maintrs_entry))
    {
      LOG_ERROR_CCONTEXT("COMMAND_HANDSHAKE Failed, wrong maintainers entry!, closing connection.");
      drop_connection(context);
      return 1;
    }

    if(!m_payload_handler.process_payload_sync_data(arg.payload_data, context, false))
    {
      LOG_ERROR_CCONTEXT("Failed to process_payload_sync_data(), dropping connection");
      drop_connection(context);
      return 1;
    }

    //fill response
    rsp.local_time = time(NULL);
    m_peerlist.get_peerlist_head(rsp.local_peerlist, true);
    m_payload_handler.get_payload_sync_data(rsp.payload_data);
    fill_maintainers_entry(rsp.maintrs_entry);
    LOG_PRINT_L3("COMMAND_TIMED_SYNC");
    return 1;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  int node_server<t_payload_net_handler>::handle_handshake(int command, typename COMMAND_HANDSHAKE::request& arg, typename COMMAND_HANDSHAKE::response& rsp, p2p_connection_context& context)
  {
    if(arg.node_data.network_id != P2P_NETWORK_ID)
    {

      LOG_PRINT_L0("WRONG NETWORK AGENT CONNECTED! id=" << string_tools::get_str_from_guid_a(arg.node_data.network_id));
      drop_connection(context);
      add_ip_fail(context.m_remote_ip);
      return 1;
    }

    if(!context.m_is_income)
    {
      LOG_ERROR_CCONTEXT("COMMAND_HANDSHAKE came not from incoming connection");
      drop_connection(context);
      add_ip_fail(context.m_remote_ip);
      return 1;
    }

    if(context.peer_id)
    {
      LOG_ERROR_CCONTEXT("COMMAND_HANDSHAKE came, but seems that connection already have associated peer_id (double COMMAND_HANDSHAKE?)");
      drop_connection(context);
      return 1;
    }

    if (is_peer_id_used(arg.node_data.peer_id))
    {
      LOG_PRINT_CCONTEXT_L1("COMMAND_HANDSHAKE came, but seems that peer " << std::hex << arg.node_data.peer_id << " has already been connected to this node, dropping connection");
      drop_connection(context);
      return 1;
    }

    if (!m_payload_handler.is_remote_client_version_allowed(arg.payload_data.client_version))
    {
      LOG_PRINT_CCONTEXT_L2("COMMAND_HANDSHAKE: wrong client version: " << arg.payload_data.client_version << ", closing connection.");
      drop_connection(context);
      add_ip_fail(context.m_remote_ip);
      return 1;
    }

    if(!handle_maintainers_entry(arg.maintrs_entry))
    {
      LOG_ERROR_CCONTEXT("COMMAND_HANDSHAKE Failed, wrong maintainers entry!, closing connection.");
      drop_connection(context);
      return 1;
    }

    if(!m_payload_handler.process_payload_sync_data(arg.payload_data, context, true))
    {
      LOG_ERROR_CCONTEXT("COMMAND_HANDSHAKE came, but process_payload_sync_data returned false, dropping connection.");
      drop_connection(context);
      return 1;
    }
    //associate peer_id with this connection
    context.peer_id = arg.node_data.peer_id;

    if(arg.node_data.peer_id != m_config.m_peer_id && arg.node_data.my_port
      && is_ip_good_for_adding_to_peerlist(context.m_remote_ip))
    {
      peerid_type peer_id_l = arg.node_data.peer_id;
      uint32_t port_l = arg.node_data.my_port;
      //try ping to be sure that we can add this peer to peer_list
      try_ping(arg.node_data, context, [peer_id_l, port_l, context, this]()
      {
        //called only(!) if success pinged, update local peerlist
        peerlist_entry pe;
        pe.adr.ip = context.m_remote_ip;
        pe.adr.port = port_l;
        time(&pe.last_seen);
        pe.id = peer_id_l;
        this->m_peerlist.append_with_peer_white(pe);
        LOG_PRINT_L2("PING SUCCESS " << string_tools::get_ip_string_from_int32(context.m_remote_ip) << ":" << port_l);
      });
    }

    //fill response
    m_peerlist.get_peerlist_head(rsp.local_peerlist, true);
    get_local_node_data(rsp.node_data);
    m_payload_handler.get_payload_sync_data(rsp.payload_data);
    fill_maintainers_entry(rsp.maintrs_entry);
    LOG_PRINT_GREEN("COMMAND_HANDSHAKE: v" << arg.payload_data.client_version << " top: " << epee::string_tools::pod_to_hex(arg.payload_data.top_id).substr(0, 6) << " @ " << arg.payload_data.current_height - 1, LOG_LEVEL_1);
    return 1;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  int node_server<t_payload_net_handler>::handle_ping(int command, COMMAND_PING::request& arg, COMMAND_PING::response& rsp, p2p_connection_context& context)
  {
    LOG_PRINT_L2("COMMAND_PING");
    rsp.status = PING_OK_RESPONSE_STATUS_TEXT;
    rsp.peer_id = m_config.m_peer_id;
    return 1;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::log_peerlist()
  {
    std::vector<peerlist_entry> pl_wite;
    std::vector<peerlist_entry> pl_gray;
    m_peerlist.get_peerlist_full(pl_gray, pl_wite);
    LOG_PRINT_L0(ENDL << "Peerlist white:" << ENDL << print_peerlist_to_string(pl_wite) << ENDL << "Peerlist gray:" << ENDL << print_peerlist_to_string(pl_gray) );
    return true;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  bool node_server<t_payload_net_handler>::log_connections()
  {
    LOG_PRINT_L0("Connections: \r\n" << print_connections_container() );
    return true;
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  std::string node_server<t_payload_net_handler>::print_connections_container()
  {

    std::stringstream ss;
    m_net_server.get_config_object().foreach_connection([&](const p2p_connection_context& cntxt)
    {
      ss << string_tools::get_ip_string_from_int32(cntxt.m_remote_ip) << ":" << cntxt.m_remote_port
        << " \t\tpeer_id " << cntxt.peer_id
        << " \t\tconn_id " << string_tools::get_str_from_guid_a(cntxt.m_connection_id) << (cntxt.m_is_income ? " INC":" OUT")
        << std::endl;
      return true;
    });
    std::string s = ss.str();
    return s;
  }

  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  void node_server<t_payload_net_handler>::on_connection_new(p2p_connection_context& context)
  {
    LOG_PRINT_L2("["<< net_utils::print_connection_context(context) << "] NEW CONNECTION");
  }
  //-----------------------------------------------------------------------------------
  template<class t_payload_net_handler>
  void node_server<t_payload_net_handler>::on_connection_close(p2p_connection_context& context)
  {
    LOG_PRINT_L2("["<< net_utils::print_connection_context(context) << "] CLOSE CONNECTION");
  }
  //-----------------------------------------------------------------------------------
}
