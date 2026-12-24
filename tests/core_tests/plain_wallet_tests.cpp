// Copyright (c) 2014-2026 Zano Project
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "chaingen.h"
#include "plain_wallet_tests.h"
#include "test_core_proxy.h"
#include "wallet/plain_wallet_api.h"
#include "wallet/plain_wallet_api_internal.h"
#include "net/http_client.h"
#include "rpc/core_rpc_server.h"
#include "common/callstack_helper.h"
#include "string_coding.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <exception>
#include <initializer_list>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <boost/filesystem.hpp>
#include <boost/thread/shared_mutex.hpp>

#ifndef PICOJSON_USE_INT64
#  define PICOJSON_USE_INT64
#endif
#include "picojson/picojson.h"

using namespace currency;

#define PW_CHECK(cond, msg) CHECK_AND_ASSERT_MES(cond, false, "[plain_wallet test] " << msg)

namespace
{
  // Names of the nodes of the test "network". Nothing is resolved and nothing is connected:
  // the HTTP client given to the library only compares these strings.
  const char* const PW_NODE_A = "node-a.zano.test";
  const char* const PW_NODE_B = "node-b.zano.test";
  const char* const PW_NODE_PORT = "443";

  const char* const PW_NATIVE_ASSET_ID = "d6329b5b1f7c0805b5c345f4957554002a2f557845f64d7645dae0e051a6498a";
  const char* const PW_PASS = "Qw3rty-9!xZ";
  const uint64_t PW_ANY_AMOUNT = UINT64_MAX;

  // the constants of the application's status loop
  const int64_t PW_APP_CONFIRMATION_BLOCKS_COUNT = 10;
  const int64_t PW_APP_MAX_HEIGHT_DIFFERENCE = 1440;

  // waiting is never a part of an expectation, the timeouts only stop a test that hangs
  const uint64_t PW_WAIT_TIMEOUT_MS = 90000;
  const uint64_t PW_POLL_INTERVAL_MS = 20;
  // the library is made to look at the daemon and at its wallets more often than it does in the application, to keep the tests short
  const uint64_t PW_DAEMON_POLL_INTERVAL_MS = 20;
  const uint64_t PW_WALLET_WORKER_IDLE_TIME_MS = 10;

  // the chain every test starts from, see plain_wallet_test_base::generate()
  const size_t PW_FUNDING_OUTPUTS_COUNT = 30;
  const uint64_t PW_FUNDING_OUTPUT_AMOUNT = MK_TEST_COINS(10000);
  const size_t PW_BLOCKS_AFTER_FUNDING = 2 * CURRENCY_MINED_MONEY_UNLOCK_WINDOW;
  // genesis, the block after it, the blocks that unlock the first coins, the block with the funding transaction, the blocks after it
  const uint64_t PW_INITIAL_CHAIN_SIZE = 2 + (CURRENCY_MINED_MONEY_UNLOCK_WINDOW + 1) + 1 + PW_BLOCKS_AFTER_FUNDING;
  // The wallets of the library live by the clock of the machine, and the chain of a test gets 2 minutes older with every block.
  // The chain starts in the past, so its time never gets ahead of the wallets' time, as it never does in real life.
  const uint64_t PW_CHAIN_START_TIME_SHIFT = 12 * 60 * 60;
  // A wallet restored from a seed phrase starts from the height the daemon estimates for the week the seed phrase was made in.
  // When that week begins inside the time span of the test chain (a few hours once a week), the estimate may leave out
  // the blocks that are an hour (30 blocks) and more below the top. What a test restores must be newer than that.
  const uint64_t PW_RESTORE_FROM_SEED_SAFE_DEPTH = 25;
  // plain_wallet_unsupported_hardfork: the height the next hardfork is active after
  const uint64_t PW_NEXT_HARDFORK_HEIGHT = PW_INITIAL_CHAIN_SIZE + CURRENCY_PRE_HARDFORK_TX_FREEZE_PERIOD + 10;

  std::string cut(const std::string& s, size_t limit = 1500)
  {
    if (s.size() <= limit)
      return s;
    return s.substr(0, limit) + "...(" + std::to_string(s.size()) + " bytes)";
  }

  void sleep_ms(uint64_t ms)
  {
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
  }

  //------------------------------------------------------------------------------
  // A response as the application sees it: a text that is parsed as JSON and read by key names
  //------------------------------------------------------------------------------
  struct jdoc
  {
    std::string text;
    bool parsed = false;
    picojson::value root;

    jdoc()
    {}

    explicit jdoc(const std::string& s)
      : text(s)
    {
      std::string err;
      std::string::const_iterator it = picojson::parse(root, text.begin(), text.end(), &err);
      parsed = err.empty();
      // JSON.parse() does not accept anything after the value
      for (; parsed && it != text.end(); ++it)
      {
        if (*it != ' ' && *it != '\t' && *it != '\r' && *it != '\n')
          parsed = false;
      }
    }

    // path: keys separated by dots, a number selects an array element ("result.balances.0.total")
    const picojson::value* at(const std::string& path) const
    {
      if (!parsed)
        return nullptr;
      const picojson::value* p = &root;
      if (path.empty())
        return p;
      size_t pos = 0;
      while (true)
      {
        const size_t dot = path.find('.', pos);
        const std::string key = path.substr(pos, dot == std::string::npos ? std::string::npos : dot - pos);
        if (p->is<picojson::object>())
        {
          const picojson::object& o = p->get<picojson::object>();
          auto it = o.find(key);
          if (it == o.end())
            return nullptr;
          p = &it->second;
        }
        else if (p->is<picojson::array>())
        {
          if (key.empty() || key.find_first_not_of("0123456789") != std::string::npos)
            return nullptr;
          const picojson::array& a = p->get<picojson::array>();
          const size_t idx = static_cast<size_t>(std::stoull(key));
          if (idx >= a.size())
            return nullptr;
          p = &a[idx];
        }
        else
        {
          return nullptr;
        }
        if (dot == std::string::npos)
          break;
        pos = dot + 1;
      }
      return p;
    }

    bool has(const std::string& path) const
    {
      return at(path) != nullptr;
    }

    bool is_str(const std::string& path) const
    {
      const picojson::value* p = at(path);
      return p && p->is<std::string>();
    }

    bool is_num(const std::string& path) const
    {
      const picojson::value* p = at(path);
      return p && (p->is<int64_t>() || p->is<double>());
    }

    bool is_bool(const std::string& path) const
    {
      const picojson::value* p = at(path);
      return p && p->is<bool>();
    }

    bool is_obj(const std::string& path) const
    {
      const picojson::value* p = at(path);
      return p && p->is<picojson::object>();
    }

    bool is_arr(const std::string& path) const
    {
      const picojson::value* p = at(path);
      return p && p->is<picojson::array>();
    }

    std::string str(const std::string& path) const
    {
      const picojson::value* p = at(path);
      return (p && p->is<std::string>()) ? p->get<std::string>() : std::string();
    }

    int64_t num(const std::string& path) const
    {
      const picojson::value* p = at(path);
      if (!p)
        return 0;
      if (p->is<int64_t>())
        return p->get<int64_t>();
      if (p->is<double>())
      {
        // a number that does not fit into 63 bits, e.g. a "not set" value of all ones
        const double v = p->get<double>();
        if (v >= 9.2e18)
          return INT64_MAX;
        if (v <= -9.2e18)
          return INT64_MIN;
        return static_cast<int64_t>(v);
      }
      return 0;
    }

    bool flag(const std::string& path) const
    {
      const picojson::value* p = at(path);
      return p && p->is<bool>() && p->get<bool>();
    }

    // an empty array is not written by the library at all, and the application reads a missing array as an empty one
    size_t count(const std::string& path) const
    {
      const picojson::value* p = at(path);
      return (p && p->is<picojson::array>()) ? p->get<picojson::array>().size() : 0;
    }

    std::string item_path(const std::string& array_path, size_t i, const std::string& key = "") const
    {
      return array_path + "." + std::to_string(i) + (key.empty() ? "" : "." + key);
    }
  };

  // Checks the keys the application reads from a response. An item is "<path>:<type>" with the types
  // s (string), n (number), b (boolean), o (object), a (array), a? (array that may be missing, see jdoc::count)
  bool has_keys(const jdoc& d, const std::string& what, std::initializer_list<const char*> items)
  {
    PW_CHECK(d.parsed, what << ": the response is not a JSON: " << cut(d.text));
    for (const char* item : items)
    {
      const std::string s(item);
      const size_t colon = s.rfind(':');
      PW_CHECK(colon != std::string::npos, "bad item " << s);
      const std::string path = s.substr(0, colon);
      const std::string type = s.substr(colon + 1);
      bool ok = false;
      if (type == "s")
        ok = d.is_str(path);
      else if (type == "n")
        ok = d.is_num(path);
      else if (type == "b")
        ok = d.is_bool(path);
      else if (type == "o")
        ok = d.is_obj(path);
      else if (type == "a")
        ok = d.is_arr(path);
      else if (type == "a?")
        ok = !d.has(path) || d.is_arr(path);
      PW_CHECK(ok, what << ": key \"" << path << "\" of type '" << type << "' is missing or has another type in: " << cut(d.text));
    }
    return true;
  }

  // {"result":{"return_code":"<code>"}} with no "error" key: the application checks "if (json.error)"
  bool is_return_code(const std::string& text, const std::string& code)
  {
    jdoc d(text);
    return d.parsed && d.is_str("result.return_code") && d.str("result.return_code") == code && !d.has("error");
  }

  // {"error":{"code":"<code>","message":".."}} with no "result" key
  bool is_error_code(const std::string& text, const std::string& code)
  {
    jdoc d(text);
    return d.parsed && d.is_str("error.code") && d.str("error.code") == code && !d.has("result");
  }

  //------------------------------------------------------------------------------
  // The test "network": the nodes exist as names only, and a request to a node that is reachable
  // is handed over to the RPC server of the test core as a function call.
  //------------------------------------------------------------------------------
  class test_node_network
  {
  public:
    explicit test_node_network(currency::core_rpc_server& rpc)
      : m_prpc(&rpc)
    {}

    void set_node(const std::string& host, const std::string& port, bool reachable)
    {
      CRITICAL_REGION_LOCAL(m_lock);
      m_nodes[host + ":" + port] = reachable;
    }

    bool is_reachable(const std::string& host, const std::string& port)
    {
      CRITICAL_REGION_LOCAL(m_lock);
      auto it = m_nodes.find(host + ":" + port);
      return it != m_nodes.end() && it->second;
    }

    // A node that is slow to answer: the requests to the given URI wait until release_held_requests().
    // It lets a test look at a wallet in the middle of an operation for as long as it needs, whatever the speed of the machine.
    // A request that is held goes on by itself after PW_WAIT_TIMEOUT_MS, so a test that fails in between does not hang.
    void hold_requests(const std::string& uri)
    {
      std::lock_guard<std::mutex> lock(m_hold_lock);
      m_held_uri = uri;
    }

    void release_held_requests()
    {
      {
        std::lock_guard<std::mutex> lock(m_hold_lock);
        m_held_uri.clear();
      }
      m_hold_cv.notify_all();
    }

    bool serve(const std::string& uri, const std::string& method, const std::string& body, epee::net_utils::http::http_response_info& response)
    {
      {
        std::unique_lock<std::mutex> hold_lock(m_hold_lock);
        if (!m_held_uri.empty() && m_held_uri == uri)
        {
          ++requests_on_hold;
          m_hold_cv.wait_for(hold_lock, std::chrono::milliseconds(PW_WAIT_TIMEOUT_MS), [&]() { return m_held_uri != uri; });
          --requests_on_hold;
        }
      }

      boost::shared_lock<boost::shared_mutex> lock(m_rpc_lock);
      if (!m_prpc)
        return false;

      epee::net_utils::http::http_request_info query_info = AUTO_VAL_INIT(query_info);
      query_info.m_URI = uri;
      query_info.m_http_method_str = method;
      query_info.m_body = body;
      currency::core_rpc_server::connection_context context = AUTO_VAL_INIT(context);
      bool r = m_prpc->handle_http_request(query_info, response, context);

      CRITICAL_REGION_LOCAL(m_lock);
      ++m_requests[uri];
      if (response.m_response_code != 200)
        ++m_not_ok_responses;
      return r;
    }

    // no request reaches the core after this call
    void detach()
    {
      boost::unique_lock<boost::shared_mutex> lock(m_rpc_lock);
      m_prpc = nullptr;
    }

    uint64_t requests(const std::string& uri)
    {
      CRITICAL_REGION_LOCAL(m_lock);
      auto it = m_requests.find(uri);
      return it == m_requests.end() ? 0 : it->second;
    }

    uint64_t requests_total()
    {
      CRITICAL_REGION_LOCAL(m_lock);
      uint64_t r = 0;
      for (auto& e : m_requests)
        r += e.second;
      return r;
    }

    std::string requests_summary()
    {
      CRITICAL_REGION_LOCAL(m_lock);
      std::stringstream ss;
      for (auto& e : m_requests)
        ss << e.first << ": " << e.second << "; ";
      ss << "responses with a code other than 200: " << m_not_ok_responses;
      return ss.str();
    }

    std::atomic<uint64_t> clients_created{0};
    std::atomic<uint64_t> connects_refused{0};
    std::atomic<uint64_t> requests_on_hold{0};

  private:
    std::mutex m_hold_lock;
    std::condition_variable m_hold_cv;
    std::string m_held_uri;
    boost::shared_mutex m_rpc_lock;
    currency::core_rpc_server* m_prpc;
    epee::critical_section m_lock;
    std::map<std::string, bool> m_nodes;
    std::map<std::string, uint64_t> m_requests;
    uint64_t m_not_ok_responses = 0;
  };

  // The HTTP client the library gets in the tests in place of the one that works over sockets
  class in_process_http_client : public epee::net_utils::http::i_http_client
  {
  public:
    explicit in_process_http_client(std::shared_ptr<test_node_network> net)
      : m_net(net)
    {
      ++m_net->clients_created;
    }

    void set_host_name(const std::string& name) override
    {
      m_host = name;
    }

    boost::asio::ip::tcp::socket& get_socket() override
    {
      throw std::logic_error("in_process_http_client has no socket");
    }

    bool connect(const std::string& host, int port, unsigned int timeout) override
    {
      return connect(host, std::to_string(port));
    }

    bool set_timeouts(unsigned int connection_timeout, unsigned int recv_timeout) override
    {
      return true;
    }

    bool connect(const std::string& host, std::string port) override
    {
      m_host = host;
      m_port = port;
      m_connected = m_net->is_reachable(m_host, m_port);
      if (!m_connected)
        ++m_net->connects_refused;
      return m_connected;
    }

    bool connect(const std::string& host, const std::string& port, unsigned int timeout) override
    {
      return connect(host, port);
    }

    bool disconnect() override
    {
      m_connected = false;
      return true;
    }

    bool is_connected() override
    {
      return m_connected;
    }

    bool invoke_get(const std::string& uri, const std::string& body = std::string(), const epee::net_utils::http::http_response_info** ppresponse_info = NULL, const epee::net_utils::http::fields_list& additional_params = epee::net_utils::http::fields_list()) override
    {
      return invoke(uri, "GET", body, ppresponse_info, additional_params);
    }

    bool invoke(const std::string& uri, const std::string& method, const std::string& body, const epee::net_utils::http::http_response_info** ppresponse_info = NULL, const epee::net_utils::http::fields_list& additional_params = epee::net_utils::http::fields_list()) override
    {
      // as the regular client does: reconnect to the last host if the connection is lost
      if (!m_connected && !connect(m_host, m_port))
        return false;
      if (!m_net->is_reachable(m_host, m_port))
      {
        m_connected = false;
        return false;
      }
      m_response.clear();
      if (!m_net->serve(uri, method, body, m_response))
      {
        m_connected = false;
        return false;
      }
      if (ppresponse_info)
        *ppresponse_info = &m_response;
      return true;
    }

    bool invoke_post(const std::string& uri, const std::string& body, const epee::net_utils::http::http_response_info** ppresponse_info = NULL, const epee::net_utils::http::fields_list& additional_params = epee::net_utils::http::fields_list()) override
    {
      return invoke(uri, "POST", body, ppresponse_info, additional_params);
    }

    uint64_t get_download_speed() const override
    {
      return 0;
    }

  private:
    std::shared_ptr<test_node_network> m_net;
    std::string m_host;
    std::string m_port;
    bool m_connected = false;
    epee::net_utils::http::http_response_info m_response;
  };

  //------------------------------------------------------------------------------
  // The state the application keeps for a wallet (the status loop needs the previous status)
  //------------------------------------------------------------------------------
  struct app_wallet
  {
    uint64_t id = 0;
    std::string address;
    std::string status = "connecting"; // connecting, syncing, saving, ready
    // the last answer of get_wallet_status
    bool is_daemon_connected = false;
    bool is_in_long_refresh = false;
    int64_t wallet_state = 0;
    int64_t progress = 0;
    int64_t daemon_height = 0;
    int64_t wallet_height = 0;
    std::string status_text;
    // what the loop has seen and done
    std::set<std::string> seen_statuses;
    size_t stores_count = 0;
  };

  //------------------------------------------------------------------------------
  // One run of the application: a node, a working directory and the library in between.
  // The destructor stops the library, whatever way the test function is left.
  //------------------------------------------------------------------------------
  class pw_session
  {
  public:
    pw_session(currency::core& c, const currency::account_public_address& blocks_receiver)
      : m_core(c)
      , m_blocks_receiver(blocks_receiver)
      , m_cph(c)
      , m_p2p(m_cph)
      , m_bos(nullptr)
      , m_rpc(c, m_p2p, m_bos)
      , m_net(new test_node_network(m_rpc))
    {
      // leftovers of a test that was interrupted
      plain_wallet::deinit();

      m_bos.set_disabled(true);
      // the node of the tests has no peers, let it answer as a synchronized one
      m_rpc.set_ignore_connectivity_status(true);
      m_net->set_node(PW_NODE_A, PW_NODE_PORT, true);

      boost::filesystem::path dir = boost::filesystem::current_path() / boost::filesystem::unique_path("plain_wallet_test_%%%%%%%%%%%%");
      boost::filesystem::create_directories(dir);
      m_working_dir = dir.string();

      std::shared_ptr<test_node_network> net = m_net;
      plain_wallet::host_options opt;
      opt.daemon_http_transport_factory = [net]() { return std::shared_ptr<epee::net_utils::http::i_http_client>(new in_process_http_client(net)); };
      opt.daemon_idle_update_time_ms = PW_DAEMON_POLL_INTERVAL_MS;
      opt.wallet_worker_idle_time_ms = PW_WALLET_WORKER_IDLE_TIME_MS;
      // the public whitelist of assets is a download from a web server, and a test never goes to the network
      opt.assets_whitelist_download = false;
      opt.init_logs = false;
      opt.data_dir = m_working_dir;
      plain_wallet::set_host_options(opt);
    }

    ~pw_session()
    {
      try
      {
        m_net->release_held_requests();
        plain_wallet::deinit();
        plain_wallet::set_host_options(plain_wallet::host_options());
        m_net->detach();
        LOG_PRINT_L0("[plain_wallet test] requests served by the node: " << m_net->requests_summary()
          << "; clients created: " << m_net->clients_created << ", connections refused: " << m_net->connects_refused);
        boost::system::error_code ec;
        boost::filesystem::remove_all(m_working_dir, ec);
      }
      catch (...)
      {
      }
    }

    static std::string node_url(const char* host)
    {
      return std::string("https://") + host;
    }

    // The start of the application: init("https://<host>", "<port>", working_dir, log_level)
    std::string init(const std::string& host_url = node_url(PW_NODE_A), const std::string& port = PW_NODE_PORT)
    {
      // the initialization of the wallets manager changes the state of the whole process,
      // and the tests that run after this one in the same process must not notice it
      const std::string log_folder = epee::log_space::log_singletone::get_default_log_folder();
      const std::terminate_handler terminate_handler = std::get_terminate();
      const uint64_t clients_before = m_net->clients_created;

      std::string r = plain_wallet::init(host_url, port, m_working_dir, epee::log_space::get_set_log_detalisation_level());

      epee::log_space::log_singletone::set_default_log_folder(log_folder);
      std::set_terminate(terminate_handler);
      epee::misc_utils::get_callstack(tools::get_empty_callstack);

      if (is_return_code(r, API_RETURN_CODE_OK) && m_net->clients_created < clients_before + 2)
      {
        // the library is going to talk to the node with its own HTTP client: never let it happen
        plain_wallet::deinit();
        LOG_ERROR("[plain_wallet test] the library did not take the in-process HTTP client");
        return "TEST_HTTP_CLIENT_NOT_USED";
      }
      return r;
    }

    // the application is killed: nothing is stored
    void kill()
    {
      m_net->release_held_requests();
      plain_wallet::deinit();
    }

    test_node_network& net()
    {
      return *m_net;
    }

    const std::string& working_dir() const
    {
      return m_working_dir;
    }

    std::string wallets_dir() const
    {
      return m_working_dir + "/wallets/";
    }

    // The application's WalletRpc bridge
    std::string wallet_rpc_text(uint64_t wallet_id, const std::string& method, const std::string& params)
    {
      std::stringstream json;
      json << "{ \"jsonrpc\": \"2.0\", \"id\": " << m_next_rpc_id++ << ", \"method\": \"" << method << "\", \"params\": " << params << " }";
      std::string r = plain_wallet::invoke(wallet_id, json.str());
      LOG_PRINT_L1("[plain_wallet test] wallet " << wallet_id << " " << method << " " << cut(params, 400) << " -> " << cut(r));
      return r;
    }

    jdoc wallet_rpc(uint64_t wallet_id, const std::string& method, const std::string& params)
    {
      return jdoc(wallet_rpc_text(wallet_id, method, params));
    }

    // The application's CoreRpc bridge, the text that sync_call returns
    std::string daemon_rpc_text(const std::string& method, const std::string& params)
    {
      std::stringstream request, json;
      request << "{ \"jsonrpc\": \"2.0\", \"id\": " << m_next_rpc_id++ << ", \"method\": \"" << method << "\", \"params\": " << params << " }";
      json << "{ \"uri\": \"/json_rpc\", \"base64_body\": \"" << epee::string_encoding::base64_encode(request.str()) << "\" }";
      return plain_wallet::sync_call("proxy_to_daemon", 0, json.str());
    }

    // ... and the answer of the daemon taken out of it, as the application does
    bool daemon_rpc(const std::string& method, const std::string& params, jdoc& answer)
    {
      const std::string outer_text = daemon_rpc_text(method, params);
      jdoc outer(outer_text);
      PW_CHECK(has_keys(outer, "proxy_to_daemon(" + method + ")", {"base64_body:s", "response_code:n"}), "");
      PW_CHECK(outer.num("response_code") == 200, "proxy_to_daemon(" << method << "): response_code " << outer.num("response_code"));
      answer = jdoc(epee::string_encoding::base64_decode(outer.str("base64_body")));
      LOG_PRINT_L1("[plain_wallet test] daemon " << method << " " << cut(params, 400) << " -> " << cut(answer.text));
      PW_CHECK(answer.parsed, "proxy_to_daemon(" << method << "): the body is not a JSON: " << cut(answer.text));
      return true;
    }

    // One pass of the application's status loop for a wallet
    bool update_status(app_wallet& w)
    {
      w.status_text = plain_wallet::get_wallet_status(w.id);
      jdoc s(w.status_text);
      PW_CHECK(has_keys(s, "get_wallet_status", {"is_daemon_connected:b", "wallet_state:n", "is_in_long_refresh:b", "progress:n", "current_daemon_height:n", "current_wallet_height:n"}), "");
      w.is_daemon_connected = s.flag("is_daemon_connected");
      w.is_in_long_refresh = s.flag("is_in_long_refresh");
      w.wallet_state = s.num("wallet_state");
      w.progress = s.num("progress");
      w.daemon_height = s.num("current_daemon_height");
      w.wallet_height = s.num("current_wallet_height");

      if (!w.is_daemon_connected)
      {
        w.status = "connecting";
        w.seen_statuses.insert(w.status);
        return true;
      }

      const bool is_in_long_refresh = w.is_in_long_refresh || w.daemon_height - w.wallet_height > PW_APP_CONFIRMATION_BLOCKS_COUNT;
      if (is_in_long_refresh)
      {
        w.status = "syncing";
        w.seen_statuses.insert(w.status);
        return true;
      }

      const bool need_to_save = w.status == "syncing" || w.wallet_height < w.daemon_height - PW_APP_MAX_HEIGHT_DIFFERENCE;
      if (need_to_save)
      {
        w.status = "saving";
        w.seen_statuses.insert(w.status);
        jdoc r = wallet_rpc(w.id, "store", "{}");
        // a new long refresh may have started in between, then the wallet is busy and the application tries later
        if (r.parsed && r.num("error.code") == -1)
        {
          w.status = "syncing";
          return true;
        }
        PW_CHECK(has_keys(r, "store", {"result.wallet_file_size:n"}), "");
        PW_CHECK(r.num("result.wallet_file_size") > 0, "store: wallet_file_size is 0");
        ++w.stores_count;
      }
      w.status = "ready";
      w.seen_statuses.insert(w.status);
      return true;
    }

    // Runs the status loop until the application shows the wallet as ready and the wallet has the whole chain of the test core
    bool wait_ready(app_wallet& w, uint64_t timeout_ms = PW_WAIT_TIMEOUT_MS)
    {
      const uint64_t started = epee::misc_utils::get_tick_count();
      while (true)
      {
        if (!update_status(w))
          return false;
        const int64_t chain_size = static_cast<int64_t>(m_core.get_current_blockchain_size());
        if (w.status == "ready" && w.wallet_state == 2 && w.daemon_height == chain_size && w.wallet_height + 1 == chain_size)
          return true;
        if (epee::misc_utils::get_tick_count() - started > timeout_ms)
        {
          LOG_ERROR("[plain_wallet test] wallet " << w.id << " is not ready after " << timeout_ms << " ms, chain size: " << chain_size
            << ", application status: " << w.status << ", get_wallet_status: " << w.status_text << ", node: " << m_net->requests_summary());
          return false;
        }
        sleep_ms(PW_POLL_INTERVAL_MS);
      }
    }

    // Runs the status loop until the given condition on the answer of get_wallet_status holds
    template<typename cond_t>
    bool wait_status(app_wallet& w, cond_t cond, const char* what, uint64_t timeout_ms = PW_WAIT_TIMEOUT_MS)
    {
      const uint64_t started = epee::misc_utils::get_tick_count();
      while (true)
      {
        if (!update_status(w))
          return false;
        if (cond(w))
          return true;
        if (epee::misc_utils::get_tick_count() - started > timeout_ms)
        {
          LOG_ERROR("[plain_wallet test] wallet " << w.id << ": no \"" << what << "\" after " << timeout_ms << " ms, application status: " << w.status << ", get_wallet_status: " << w.status_text);
          return false;
        }
        sleep_ms(PW_POLL_INTERVAL_MS);
      }
    }

    // Takes the wallet out of a response of open / generate / restore
    bool take_wallet(const std::string& response_text, const std::string& what, app_wallet& w)
    {
      LOG_PRINT_L1("[plain_wallet test] " << what << " -> " << cut(response_text));
      jdoc d(response_text);
      PW_CHECK(d.parsed, what << ": the response is not a JSON: " << cut(response_text));
      PW_CHECK(!d.has("error"), what << " failed: " << cut(response_text));
      PW_CHECK(has_keys(d, what, {"result.wallet_id:n", "result.wi:o", "result.wi.address:s", "result.wi.view_sec_key:s", "result.wi.path:s",
        "result.wi.is_auditable:b", "result.wi.is_watch_only:b", "result.wi.balances:a?", "result.recent_history:o", "result.recent_history.history:a?",
        "result.recent_history.total_history_items:n", "result.seed:s", "result.recovered:b", "result.wallet_local_bc_size:n", "result.wallet_file_size:n"}), "");
      w = app_wallet();
      w.id = static_cast<uint64_t>(d.num("result.wallet_id"));
      w.address = d.str("result.wi.address");
      return true;
    }

    bool restore(const std::string& seed, const std::string& name, const std::string& pass, const std::string& seed_pass, app_wallet& w)
    {
      return take_wallet(plain_wallet::restore(seed, name, pass, seed_pass), "restore(" + name + ")", w);
    }

    bool generate(const std::string& name, const std::string& pass, app_wallet& w)
    {
      return take_wallet(plain_wallet::generate(name, pass), "generate(" + name + ")", w);
    }

    bool open(const std::string& name, const std::string& pass, app_wallet& w)
    {
      return take_wallet(plain_wallet::open(name, pass), "open(" + name + ")", w);
    }

    // getbalance, as the status loop calls it; gives the entry of one asset
    bool get_balance(const app_wallet& w, const std::string& asset_id, bool& found, int64_t& total, int64_t& unlocked, int64_t& awaiting_in, int64_t& awaiting_out)
    {
      found = false;
      total = unlocked = awaiting_in = awaiting_out = 0;
      jdoc r = wallet_rpc(w.id, "getbalance", "{}");
      PW_CHECK(has_keys(r, "getbalance", {"result:o", "result.balance:n", "result.unlocked_balance:n", "result.balances:a?"}), "");
      for (size_t i = 0; i != r.count("result.balances"); ++i)
      {
        const std::string e = r.item_path("result.balances", i);
        PW_CHECK(has_keys(r, "getbalance", {(e + ".total:n").c_str(), (e + ".unlocked:n").c_str(), (e + ".awaiting_in:n").c_str(), (e + ".awaiting_out:n").c_str(),
          (e + ".asset_info:o").c_str(), (e + ".asset_info.asset_id:s").c_str(), (e + ".asset_info.ticker:s").c_str(), (e + ".asset_info.full_name:s").c_str(),
          (e + ".asset_info.decimal_point:n").c_str()}), "");
        if (r.str(e + ".asset_info.asset_id") == asset_id)
        {
          found = true;
          total = r.num(e + ".total");
          unlocked = r.num(e + ".unlocked");
          awaiting_in = r.num(e + ".awaiting_in");
          awaiting_out = r.num(e + ".awaiting_out");
        }
      }
      return true;
    }

    bool get_native_balance(const app_wallet& w, int64_t& total, int64_t& unlocked)
    {
      bool found = false;
      int64_t awaiting_in = 0, awaiting_out = 0;
      if (!get_balance(w, PW_NATIVE_ASSET_ID, found, total, unlocked, awaiting_in, awaiting_out))
        return false;
      return true;
    }

    // get_recent_txs_and_info2 with the request of the application
    jdoc get_history(const app_wallet& w, uint64_t offset, uint64_t count, bool exclude_mining_txs = false)
    {
      std::stringstream params;
      params << "{\"order\":\"FROM_END_TO_BEGIN\",\"update_provision_info\":false,\"exclude_mining_txs\":" << (exclude_mining_txs ? "true" : "false")
        << ",\"exclude_unconfirmed\":false,\"offset\":" << offset << ",\"count\":" << count << "}";
      return wallet_rpc(w.id, "get_recent_txs_and_info2", params.str());
    }

    // Looks for a transaction in the first page of the history; gives the path of the item
    bool find_in_history(const app_wallet& w, const std::string& tx_hash, jdoc& history, std::string& item)
    {
      item.clear();
      history = get_history(w, 0, 100);
      PW_CHECK(has_keys(history, "get_recent_txs_and_info2", {"result:o", "result.transfers:a?", "result.total_transfers:n"}), "");
      for (size_t i = 0; i != history.count("result.transfers"); ++i)
      {
        if (history.str(history.item_path("result.transfers", i, "tx_hash")) == tx_hash)
        {
          item = history.item_path("result.transfers", i);
          break;
        }
      }
      return true;
    }

    // Waits until the wallet shows the transaction in its history (unconfirmed transactions come from the pool scan)
    bool wait_tx_in_history(app_wallet& w, const std::string& tx_hash, jdoc& history, std::string& item, uint64_t timeout_ms = PW_WAIT_TIMEOUT_MS)
    {
      const uint64_t started = epee::misc_utils::get_tick_count();
      while (true)
      {
        if (!update_status(w))
          return false;
        if (!find_in_history(w, tx_hash, history, item))
          return false;
        if (!item.empty())
          return true;
        PW_CHECK(epee::misc_utils::get_tick_count() - started <= timeout_ms, "wallet " << w.id << ": tx " << tx_hash << " is not in the history after " << timeout_ms << " ms: " << cut(history.text));
        sleep_ms(PW_POLL_INTERVAL_MS);
      }
    }

    // The request of the application's Send screen
    std::string transfer_params(const std::string& address, uint64_t amount, const std::string& asset_id = PW_NATIVE_ASSET_ID, const std::string& comment = "", uint64_t mixin = 16)
    {
      std::stringstream params;
      params << "{\"destinations\":[{\"address\":\"" << address << "\",\"amount\":" << amount << ",\"asset_id\":\"" << asset_id << "\"}],\"comment\":\"" << comment
        << "\",\"fee\":" << plain_wallet::get_current_tx_fee(0) << ",\"mixin\":" << mixin << ",\"push_payer\":false,\"hide_receiver\":true}";
      return params.str();
    }

    bool transfer(const app_wallet& from, const std::string& address, uint64_t amount, std::string& tx_hash, const std::string& asset_id = PW_NATIVE_ASSET_ID, const std::string& comment = "")
    {
      jdoc r = wallet_rpc(from.id, "transfer", transfer_params(address, amount, asset_id, comment));
      PW_CHECK(has_keys(r, "transfer", {"result.tx_hash:s"}), "");
      tx_hash = r.str("result.tx_hash");
      PW_CHECK(tx_hash.size() == 64, "transfer: wrong tx_hash: " << cut(r.text));
      return true;
    }

    bool mine_blocks(size_t count)
    {
      return mine_next_pow_blocks_in_playtime(m_blocks_receiver, m_core, count);
    }

    bool mine_blocks_and_wait(size_t count, std::initializer_list<app_wallet*> wallets)
    {
      PW_CHECK(mine_blocks(count), "mining failed");
      for (app_wallet* w : wallets)
        PW_CHECK(wait_ready(*w), "wallet " << w->id << " did not follow the chain");
      return true;
    }

    // Mines blocks with no transactions on top of the given block, which is not the last one: a competing chain
    bool mine_alt_blocks(const crypto::hash& prev_id, size_t count)
    {
      return mine_next_pow_blocks_in_playtime_with_given_txs(m_blocks_receiver, std::vector<currency::transaction>(), m_core, count, prev_id);
    }

    // The user picks another node in the settings of the application
    std::string reset_connection_url(const char* host)
    {
      return plain_wallet::sync_call("reset_connection_url", 0, node_url(host) + ":" + PW_NODE_PORT);
    }

    // Balance of one asset: total and unlocked (PW_ANY_AMOUNT: the unlocked part is not checked)
    bool check_balance(const app_wallet& w, const std::string& asset_id, uint64_t expected_total, uint64_t expected_unlocked, const char* what)
    {
      bool found = false;
      int64_t total = 0, unlocked = 0, awaiting_in = 0, awaiting_out = 0;
      if (!get_balance(w, asset_id, found, total, unlocked, awaiting_in, awaiting_out))
        return false;
      PW_CHECK(static_cast<uint64_t>(total) == expected_total && (expected_unlocked == PW_ANY_AMOUNT || static_cast<uint64_t>(unlocked) == expected_unlocked),
        what << ": wallet " << w.id << " has " << total << " / " << unlocked << " (found: " << found << "), expected " << expected_total << " / " << expected_unlocked);
      return true;
    }

    currency::core& core()
    {
      return m_core;
    }

  private:
    currency::core& m_core;
    currency::account_public_address m_blocks_receiver;
    test_protocol_handler m_cph;
    test_node_server m_p2p;
    bc_services::bc_offers_service m_bos;
    currency::core_rpc_server m_rpc;
    std::shared_ptr<test_node_network> m_net;
    std::string m_working_dir;
    uint64_t m_next_rpc_id = 1;
  };

  size_t words_count(const std::string& s)
  {
    std::stringstream ss(s);
    std::string word;
    size_t r = 0;
    while (ss >> word)
      ++r;
    return r;
  }

  bool file_exists(const std::string& path)
  {
    boost::system::error_code ec;
    return boost::filesystem::exists(path, ec);
  }

  // Polls until the condition holds; the condition returns false to go on waiting
  template<typename cond_t>
  bool wait_for(cond_t cond, const char* what, uint64_t timeout_ms = PW_WAIT_TIMEOUT_MS)
  {
    const uint64_t started = epee::misc_utils::get_tick_count();
    while (!cond())
    {
      PW_CHECK(epee::misc_utils::get_tick_count() - started <= timeout_ms, "no \"" << what << "\" after " << timeout_ms << " ms");
      sleep_ms(PW_POLL_INTERVAL_MS);
    }
    return true;
  }

  // What the application may get from any call: a JSON, or one of the texts the library answers with no JSON around
  bool is_known_answer(const std::string& text)
  {
    if (text == "WALLET_WRONG_ID" || text == "OK" || text == "FAILED" || text == "CORE_BUSY")
      return true;
    return jdoc(text).parsed;
  }

} // namespace

//------------------------------------------------------------------------------
plain_wallet_test_base::plain_wallet_test_base()
{
  REGISTER_CALLBACK_METHOD(plain_wallet_test_base, c1_entry);
}
//------------------------------------------------------------------------------
bool plain_wallet_test_base::generate(std::vector<test_event_entry>& events) const
{
  // The chain all the tests start from. The miner gets PW_FUNDING_OUTPUTS_COUNT outputs of PW_FUNDING_OUTPUT_AMOUNT in one transaction
  // and the reward of every block that follows. The wallets of the tests are made through the interface under test:
  // the miner's one is restored from the seed phrase, the others take their coins from it.
  const uint64_t ts = test_core_time::get_time() - PW_CHAIN_START_TIME_SHIFT;
  m_accounts.resize(TOTAL_ACCS_COUNT);
  for (auto& acc : m_accounts)
  {
    acc.generate();
    acc.set_createtime(ts);
  }
  account_base& miner_acc = m_accounts[MINER_ACC_IDX];

  // The first two blocks are made before the hardforks get active, and their coins are of the old kind:
  // a wallet of the library needs coins of the same amount to mix them with, and this chain has none.
  // So these blocks go to an account no wallet is made from.
  account_base preminer_acc;
  preminer_acc.generate();
  preminer_acc.set_createtime(ts);

  MAKE_GENESIS_BLOCK(events, blk_0, preminer_acc, ts);
  DO_CALLBACK(events, "configure_core");
  MAKE_NEXT_BLOCK(events, blk_1, blk_0, preminer_acc);
  REWIND_BLOCKS_N_WITH_TIME(events, blk_1r, blk_1, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW + 1);

  std::vector<tx_destination_entry> destinations;
  for (size_t i = 0; i != PW_FUNDING_OUTPUTS_COUNT; ++i)
    destinations.push_back(tx_destination_entry(PW_FUNDING_OUTPUT_AMOUNT, miner_acc.get_public_address()));
  transaction tx_funding = AUTO_VAL_INIT(tx_funding);
  bool r = construct_tx_to_key(m_hardforks, events, tx_funding, blk_1r, preminer_acc, destinations);
  CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key failed");
  events.push_back(tx_funding);
  MAKE_NEXT_BLOCK_TX1(events, blk_2, blk_1r, miner_acc, tx_funding);
  REWIND_BLOCKS_N_WITH_TIME(events, blk_2r, blk_2, miner_acc, PW_BLOCKS_AFTER_FUNDING);

  DO_CALLBACK(events, "c1_entry");
  return true;
}
//------------------------------------------------------------------------------
bool plain_wallet_test_base::c1_entry(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events)
{
  const uint64_t started = epee::misc_utils::get_tick_count();
  bool r = false;
  try
  {
    r = c1(c, ev_index, events);
  }
  catch (const std::exception& e)
  {
    LOG_ERROR("[plain_wallet test] exception: " << e.what());
  }
  // make sure the library is stopped before the core goes away, whatever has happened
  plain_wallet::deinit();
  plain_wallet::set_host_options(plain_wallet::host_options());
  LOG_PRINT_L0("[plain_wallet test] scenario time: " << epee::misc_utils::get_tick_count() - started << " ms");
  return r;
}

//------------------------------------------------------------------------------
// plain_wallet_lifecycle
//
//  1. Before init every call that needs the library answers UNINITIALIZED, without an "error" key.
//  2. init answers OK and makes the folders of the application; a second init answers ALREADY_EXISTS.
//  3. Calls that need no wallet: version, fee, random key, connectivity.
//  4. Nothing is opened and no file exists yet.
//  5. Application config: round trip, wrong key, missing file, the values the application stores.
//  6. sync_call: unknown method, malformed parameters, configure.
//  7. async_call and try_pull_result.
//  8. reset, then the application stops and starts again on the same folder: the config is still there.
//------------------------------------------------------------------------------
bool plain_wallet_lifecycle::c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events)
{
  pw_session s(c, m_accounts[DAN_ACC_IDX].get_public_address());
  const std::string seed = m_accounts[MINER_ACC_IDX].get_seed_phrase("");

  auto all_uninitialized = [&](const char* stage) -> bool
  {
    const std::pair<const char*, std::string> calls[] = {
      {"open", plain_wallet::open("w", PW_PASS)},
      {"generate", plain_wallet::generate("w", PW_PASS)},
      {"restore", plain_wallet::restore(seed, "w", PW_PASS, "")},
      {"get_opened_wallets", plain_wallet::get_opened_wallets()},
      {"get_wallet_status", plain_wallet::get_wallet_status(0)},
      {"invoke", plain_wallet::invoke(0, "{ \"jsonrpc\": \"2.0\", \"id\": 1, \"method\": \"getbalance\", \"params\": {} }")},
      {"close_wallet", plain_wallet::close_wallet(0)},
      {"get_wallet_info", plain_wallet::get_wallet_info(0)},
      {"reset_wallet_password", plain_wallet::reset_wallet_password(0, PW_PASS)},
      {"reset", plain_wallet::reset()},
      {"get_connectivity_status", plain_wallet::get_connectivity_status()},
      {"sync_call(get_wallet_status)", plain_wallet::sync_call("get_wallet_status", 0, "")},
      {"sync_call(reset_connection_url)", plain_wallet::sync_call("reset_connection_url", 0, pw_session::node_url(PW_NODE_A) + ":" + PW_NODE_PORT)},
      {"sync_call(proxy_to_daemon)", plain_wallet::sync_call("proxy_to_daemon", 0, "{ \"uri\": \"/json_rpc\", \"base64_body\": \"e30=\" }")},
      {"async_call", plain_wallet::async_call("get_wallet_status", 0, "")}
    };
    for (auto& call : calls)
      PW_CHECK(is_return_code(call.second, "UNINITIALIZED"), stage << ": " << call.first << " answered " << cut(call.second));
    PW_CHECK(jdoc(plain_wallet::try_pull_result(1)).str("status") == "canceled", stage << ": try_pull_result");
    return true;
  };

  // 1
  PW_CHECK(all_uninitialized("before init"), "");
  PW_CHECK(s.net().requests_total() == 0, "the node got requests before init");

  // 2
  std::string r = s.init();
  PW_CHECK(is_return_code(r, "OK"), "init answered " << r);
  PW_CHECK(file_exists(s.working_dir() + "/wallets") && file_exists(s.working_dir() + "/app_config"), "init did not make the folders");
  r = s.init();
  PW_CHECK(is_return_code(r, "ALREADY_EXISTS"), "second init answered " << r);

  // 3
  {
    const std::string version = plain_wallet::get_version();
    size_t dots = 0;
    for (char ch : version)
      dots += ch == '.' ? 1 : 0;
    PW_CHECK(!version.empty() && version[0] >= '0' && version[0] <= '9' && dots >= 3, "get_version: " << version);

    for (uint64_t priority = 0; priority != 5; ++priority)
      PW_CHECK(plain_wallet::get_current_tx_fee(priority) == TX_DEFAULT_FEE, "get_current_tx_fee(" << priority << ")");

    PW_CHECK(plain_wallet::set_log_level(epee::log_space::get_set_log_detalisation_level()) == "{}", "set_log_level");

    const std::string key_1 = plain_wallet::generate_random_key(20), key_2 = plain_wallet::generate_random_key(20);
    PW_CHECK(key_1.size() >= 20 && key_2.size() >= 20 && key_1 != key_2, "generate_random_key: " << key_1 << ", " << key_2);

    // the answer has no envelope
    jdoc cs;
    const uint64_t started = epee::misc_utils::get_tick_count();
    while (true)
    {
      cs = jdoc(plain_wallet::get_connectivity_status());
      PW_CHECK(has_keys(cs, "get_connectivity_status", {"is_online:b", "last_daemon_is_disconnected:b", "is_server_busy:b", "is_remote_node_mode:b", "incompatible_server:b", "last_proxy_communicate_timestamp:n"}), "");
      // the fields of one answer are read one after another while the library goes on, so the whole state is waited for
      if (cs.num("last_proxy_communicate_timestamp") != 0 && cs.flag("is_online") && !cs.flag("last_daemon_is_disconnected"))
        break;
      PW_CHECK(epee::misc_utils::get_tick_count() - started < PW_WAIT_TIMEOUT_MS, "the library has not talked to the node: " << cs.text);
      sleep_ms(PW_POLL_INTERVAL_MS);
    }
    PW_CHECK(cs.flag("is_remote_node_mode") && cs.flag("is_online") && !cs.flag("last_daemon_is_disconnected") && !cs.flag("incompatible_server") && !cs.flag("is_server_busy"), "get_connectivity_status: " << cs.text);
    PW_CHECK(s.net().requests("/getinfo") > 0, "the node got no getinfo request: " << s.net().requests_summary());
  }

  // 4
  {
    jdoc files(plain_wallet::get_wallet_files());
    PW_CHECK(has_keys(files, "get_wallet_files", {"items:a?"}), "");
    PW_CHECK(files.count("items") == 0, "get_wallet_files: " << files.text);

    jdoc opened(plain_wallet::get_opened_wallets());
    PW_CHECK(has_keys(opened, "get_opened_wallets", {"result:a?"}), "");
    PW_CHECK(opened.count("result") == 0 && !opened.has("error"), "get_opened_wallets: " << opened.text);

    // an id nobody has: plain text, not a JSON
    PW_CHECK(plain_wallet::get_wallet_status(0) == "WALLET_WRONG_ID", "get_wallet_status(0): " << plain_wallet::get_wallet_status(0));
    PW_CHECK(plain_wallet::invoke(0, "{}") == "WALLET_WRONG_ID", "invoke(0): " << plain_wallet::invoke(0, "{}"));
    PW_CHECK(plain_wallet::reset_wallet_password(0, PW_PASS) == "WALLET_WRONG_ID", "reset_wallet_password(0)");
    jdoc closed(plain_wallet::close_wallet(0));
    PW_CHECK(closed.parsed && closed.str("response") == "WALLET_WRONG_ID", "close_wallet(0): " << closed.text);
  }

  // 5
  const std::string config_key = plain_wallet::generate_random_key(20);
  const std::string config_value = "[{\"name\":\"w1\",\"pass\":\"p\"},{\"name\":\"\xD0\xBA\xD0\xBE\xD1\x88\xD0\xB5\xD0\xBB\xD1\x91\xD0\xBA\",\"pass\":\"\\\"q\\\"\"}]";
  {
    r = plain_wallet::get_appconfig(config_key);
    PW_CHECK(is_error_code(r, "NOT_FOUND"), "get_appconfig with no file: " << r);

    r = plain_wallet::set_appconfig(config_value, config_key);
    PW_CHECK(is_return_code(r, "OK"), "set_appconfig: " << r);
    // the value comes back as it was given, with no envelope
    r = plain_wallet::get_appconfig(config_key);
    PW_CHECK(r == config_value, "get_appconfig: " << r);

    r = plain_wallet::get_appconfig(config_key + "x");
    PW_CHECK(is_error_code(r, "WRONG_PASSWORD"), "get_appconfig with a wrong key: " << r);

    r = plain_wallet::set_appconfig("null", config_key);
    PW_CHECK(is_return_code(r, "OK"), "set_appconfig(null): " << r);
    PW_CHECK(plain_wallet::get_appconfig(config_key) == "null", "get_appconfig(null)");

    std::string big_value = "[";
    while (big_value.size() < 100 * 1024)
      big_value += "{\"name\":\"wallet\",\"pass\":\"password\"},";
    big_value += "{}]";
    r = plain_wallet::set_appconfig(big_value, config_key);
    PW_CHECK(is_return_code(r, "OK"), "set_appconfig(100 KB): " << cut(r));
    PW_CHECK(plain_wallet::get_appconfig(config_key) == big_value, "get_appconfig(100 KB)");

    r = plain_wallet::set_appconfig(config_value, config_key);
    PW_CHECK(is_return_code(r, "OK"), "set_appconfig: " << r);
  }

  // 6
  {
    jdoc d(plain_wallet::sync_call("no_such_method", 0, "{}"));
    PW_CHECK(d.parsed && d.str("error_code") == "UNKNOWN METHOD", "sync_call(no_such_method): " << d.text);

    d = jdoc(plain_wallet::sync_call("get_seed_phrase_info", 0, "not a json"));
    PW_CHECK(d.parsed && d.str("error_code") == "Wrong parameter", "sync_call(get_seed_phrase_info, garbage): " << d.text);

    d = jdoc(plain_wallet::sync_call("open", 0, "not a json"));
    PW_CHECK(d.parsed && d.str("error_code") == "Wrong parameter", "sync_call(open, garbage): " << d.text);

    d = jdoc(plain_wallet::sync_call("proxy_to_daemon", 0, "not a json"));
    PW_CHECK(d.parsed && d.str("error_code") == "BAD_ARG_INVALID_JSON", "sync_call(proxy_to_daemon, garbage): " << d.text);

    d = jdoc(plain_wallet::sync_call("configure", 0, "{\"postponed_run_wallet\":false}"));
    PW_CHECK(d.parsed && d.str("status") == "OK", "sync_call(configure): " << d.text);

    d = jdoc(plain_wallet::sync_call("configure", 0, "not a json"));
    PW_CHECK(d.parsed && d.str("status") == "BAD_ARG", "sync_call(configure, garbage): " << d.text);

    d = jdoc(plain_wallet::sync_call("open", 0, "{\"path\":\"no_such_wallet\",\"pass\":\"p\"}"));
    PW_CHECK(d.parsed && d.str("error.code") == "FILE_NOT_FOUND", "sync_call(open): " << d.text);
  }

  // 7
  {
    jdoc job(plain_wallet::async_call("no_such_method", 0, "{}"));
    PW_CHECK(has_keys(job, "async_call", {"job_id:n"}), "");
    const uint64_t job_id = static_cast<uint64_t>(job.num("job_id"));
    jdoc res;
    const uint64_t started = epee::misc_utils::get_tick_count();
    while (true)
    {
      res = jdoc(plain_wallet::try_pull_result(job_id));
      PW_CHECK(has_keys(res, "try_pull_result", {"status:s"}), "");
      if (res.str("status") != "idle")
        break;
      PW_CHECK(epee::misc_utils::get_tick_count() - started < PW_WAIT_TIMEOUT_MS, "the job is not finished");
      sleep_ms(PW_POLL_INTERVAL_MS);
    }
    PW_CHECK(res.str("status") == "delivered" && res.str("result.error_code") == "UNKNOWN METHOD", "try_pull_result: " << res.text);
    // a result is given out once
    res = jdoc(plain_wallet::try_pull_result(job_id));
    PW_CHECK(res.parsed && res.str("status") == "idle", "try_pull_result, second time: " << res.text);
  }

  // 8
  r = plain_wallet::reset();
  PW_CHECK(is_return_code(r, "OK"), "reset: " << r);
  s.kill();
  PW_CHECK(all_uninitialized("after the stop"), "");
  r = s.init();
  PW_CHECK(is_return_code(r, "OK"), "init after the stop answered " << r);
  PW_CHECK(plain_wallet::get_appconfig(config_key) == config_value, "the application config did not survive the restart");

  return true;
}

//------------------------------------------------------------------------------
// plain_wallet_files
//
//  1. generate: the keys the application reads, a 26 word seed, the file in the list; the same name again fails.
//  2. close_wallet, twice.
//  3. open: wrong password, missing file, damaged file, right password, a wallet that is already open.
//  4. Wallet ids are never given twice, a failed attempt takes one too.
//  5. get_opened_wallets and get_wallet_info.
//  6. reset_wallet_password.
//  7. get_seed_phrase_info and get_restore_info.
//  8. get_address_info and split_integrated_address.
//  9. get_export_private_info.
// 10. delete_wallet.
//------------------------------------------------------------------------------
bool plain_wallet_files::c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events)
{
  pw_session s(c, m_accounts[DAN_ACC_IDX].get_public_address());
  std::string r = s.init();
  PW_CHECK(is_return_code(r, "OK"), "init answered " << r);

  // 1
  app_wallet w1;
  r = plain_wallet::generate("w1", PW_PASS);
  PW_CHECK(s.take_wallet(r, "generate(w1)", w1), "");
  jdoc gen(r);
  const std::string w1_seed = gen.str("result.seed");
  PW_CHECK(words_count(w1_seed) == 26, "generate: the seed has " << words_count(w1_seed) << " words");
  PW_CHECK(!gen.flag("result.wi.is_auditable") && !gen.flag("result.wi.is_watch_only") && !gen.flag("result.recovered"), "generate: wrong flags: " << cut(r));
  PW_CHECK(gen.str("result.wi.view_sec_key").size() == 64 && gen.str("result.private_spend_key").size() == 64 && gen.str("result.public_spend_key").size() == 64
    && gen.str("result.private_view_key").size() == 64 && gen.str("result.public_view_key").size() == 64, "generate: wrong keys: " << cut(r));
  PW_CHECK(w1.id == 0, "the first wallet of the session has id " << w1.id);
  {
    jdoc files(plain_wallet::get_wallet_files());
    PW_CHECK(files.count("items") == 1 && files.str("items.0") == "w1", "get_wallet_files: " << files.text);
    PW_CHECK(plain_wallet::is_wallet_exist(s.wallets_dir() + "w1") && !plain_wallet::is_wallet_exist(s.wallets_dir() + "w2"), "is_wallet_exist");
  }
  r = plain_wallet::generate("w1", PW_PASS);
  PW_CHECK(is_error_code(r, "ALREADY_EXISTS"), "generate over an existing file: " << r); // takes id 1

  // 2
  PW_CHECK(s.wait_ready(w1), "");
  r = plain_wallet::close_wallet(w1.id);
  PW_CHECK(jdoc(r).parsed && jdoc(r).str("response") == "OK", "close_wallet: " << r);
  r = plain_wallet::close_wallet(w1.id);
  PW_CHECK(jdoc(r).parsed && jdoc(r).str("response") == "WALLET_WRONG_ID", "close_wallet, second time: " << r);
  PW_CHECK(plain_wallet::get_wallet_status(w1.id) == "WALLET_WRONG_ID", "get_wallet_status of a closed wallet");

  // 3
  r = plain_wallet::open("w1", "wrong password"); // takes id 2
  PW_CHECK(is_error_code(r, "WRONG_PASSWORD"), "open with a wrong password: " << r);
  r = plain_wallet::open("no_such_wallet", PW_PASS); // takes id 3
  PW_CHECK(is_error_code(r, "FILE_NOT_FOUND"), "open of a missing file: " << r);
  PW_CHECK(epee::file_io_utils::save_string_to_file(s.wallets_dir() + "damaged", std::string(4096, 'z')), "");
  r = plain_wallet::open("damaged", PW_PASS); // takes id 4
  PW_CHECK(jdoc(r).parsed && jdoc(r).is_str("error.code") && !jdoc(r).has("result"), "open of a damaged file: " << r);

  app_wallet w1_again;
  r = plain_wallet::open("w1", PW_PASS); // takes id 5
  PW_CHECK(s.take_wallet(r, "open(w1)", w1_again), "");
  PW_CHECK(w1_again.address == w1.address && jdoc(r).str("result.seed") == w1_seed, "open: another wallet is opened: " << cut(r));
  r = plain_wallet::open("w1", PW_PASS); // does not take an id
  PW_CHECK(is_error_code(r, "ALREADY_EXISTS"), "open of an opened wallet: " << r);

  // 4
  PW_CHECK(w1_again.id == 5, "the id of the wallet is " << w1_again.id << ", 5 is expected: ids are given to failed attempts too");
  app_wallet w2;
  PW_CHECK(s.generate("w2", PW_PASS, w2), "");
  PW_CHECK(w2.id == 6, "the id of the second wallet is " << w2.id);
  PW_CHECK(s.wait_ready(w1_again) && s.wait_ready(w2), "");

  // 5
  {
    jdoc opened(plain_wallet::get_opened_wallets());
    PW_CHECK(opened.parsed && !opened.has("error") && opened.count("result") == 2, "get_opened_wallets: " << cut(opened.text));
    std::set<std::string> names;
    for (size_t i = 0; i != 2; ++i)
    {
      const std::string e = opened.item_path("result", i);
      PW_CHECK(has_keys(opened, "get_opened_wallets", {(e + ".wallet_id:n").c_str(), (e + ".name:s").c_str(), (e + ".pass:s").c_str(), (e + ".wi:o").c_str(), (e + ".wi.address:s").c_str(),
        (e + ".recent_history:o").c_str(), (e + ".recent_history.history:a?").c_str(), (e + ".wallet_local_bc_size:n").c_str(), (e + ".wallet_file_size:n").c_str()}), "");
      PW_CHECK(opened.str(e + ".pass") == PW_PASS, "get_opened_wallets: wrong pass");
      const uint64_t id = static_cast<uint64_t>(opened.num(e + ".wallet_id"));
      PW_CHECK((id == w1_again.id && opened.str(e + ".name") == "w1" && opened.str(e + ".wi.address") == w1_again.address)
        || (id == w2.id && opened.str(e + ".name") == "w2" && opened.str(e + ".wi.address") == w2.address), "get_opened_wallets: wrong entry: " << cut(opened.text));
      names.insert(opened.str(e + ".name"));
    }
    PW_CHECK(names.size() == 2, "get_opened_wallets: " << cut(opened.text));

    // the answer has no envelope
    jdoc info(plain_wallet::get_wallet_info(w1_again.id));
    PW_CHECK(has_keys(info, "get_wallet_info", {"wi:o", "wi.address:s", "wi.is_auditable:b", "wi.is_watch_only:b", "wi_extended:o", "wi_extended.seed:s",
      "wi_extended.view_private_key:s", "wi_extended.view_public_key:s", "wi_extended.spend_private_key:s", "wi_extended.spend_public_key:s"}), "");
    PW_CHECK(!info.has("error") && !info.has("result") && info.str("wi.address") == w1.address && info.str("wi_extended.seed") == w1_seed
      && info.str("wi_extended.view_private_key") == gen.str("result.private_view_key") && info.str("wi_extended.spend_private_key") == gen.str("result.private_spend_key")
      && info.str("wi_extended.view_public_key") == gen.str("result.public_view_key") && info.str("wi_extended.spend_public_key") == gen.str("result.public_spend_key"),
      "get_wallet_info: " << cut(info.text));

    // the wallet RPC method with the same name
    jdoc rpc_info = s.wallet_rpc(w1_again.id, "get_wallet_info", "{}");
    PW_CHECK(has_keys(rpc_info, "RPC get_wallet_info", {"result.address:s", "result.path:s", "result.transfers_count:n", "result.transfer_entries_count:n", "result.is_whatch_only:b", "result.current_height:n"}), "");
    PW_CHECK(rpc_info.str("result.address") == w1.address, "RPC get_wallet_info: " << cut(rpc_info.text));
  }

  // 6
  const std::string new_pass = std::string(PW_PASS) + "-new";
  PW_CHECK(plain_wallet::reset_wallet_password(w1_again.id, new_pass) == "OK", "reset_wallet_password");
  PW_CHECK(plain_wallet::reset_wallet_password(1000, new_pass) == "WALLET_WRONG_ID", "reset_wallet_password of an unknown wallet");
  r = plain_wallet::close_wallet(w1_again.id);
  PW_CHECK(jdoc(r).str("response") == "OK", "close_wallet: " << r);
  r = plain_wallet::open("w1", PW_PASS); // takes id 7
  PW_CHECK(is_error_code(r, "WRONG_PASSWORD"), "open with the old password: " << r);
  app_wallet w1_third;
  PW_CHECK(s.open("w1", new_pass, w1_third), ""); // takes id 8
  PW_CHECK(w1_third.id == 8 && w1_third.address == w1.address, "open with the new password: id " << w1_third.id);
  PW_CHECK(s.wait_ready(w1_third), "");

  // 7
  {
    auto seed_info = [&](const std::string& seed_phrase, const std::string& seed_password) -> jdoc
    {
      return jdoc(plain_wallet::sync_call("get_seed_phrase_info", 0, "{\"seed_phrase\":\"" + seed_phrase + "\",\"seed_password\":\"" + seed_password + "\"}"));
    };
    auto check_seed_info = [&](const jdoc& d, const char* what, bool syntax_correct, bool require_password, bool hash_sum_matched, bool tracking, const std::string& address) -> bool
    {
      PW_CHECK(has_keys(d, what, {"error_code:s", "response_data:o", "response_data.syntax_correct:b", "response_data.require_password:b", "response_data.hash_sum_matched:b", "response_data.tracking:b", "response_data.address:s"}), "");
      PW_CHECK(d.flag("response_data.syntax_correct") == syntax_correct && d.flag("response_data.require_password") == require_password
        && d.flag("response_data.hash_sum_matched") == hash_sum_matched && d.flag("response_data.tracking") == tracking
        && (address.empty() || d.str("response_data.address") == address), what << ": " << d.text);
      return true;
    };

    // hash_sum_matched is about the seed password, and is false for a seed that has none
    PW_CHECK(check_seed_info(seed_info(w1_seed, ""), "seed info of a plain seed", true, false, false, false, w1.address), "");

    // the seed the application shows when the user sets a seed password
    jdoc restore_info = s.wallet_rpc(w1_third.id, "get_restore_info", "{\"seed_password\":\"\"}");
    PW_CHECK(has_keys(restore_info, "get_restore_info", {"result.seed_phrase:s"}), "");
    PW_CHECK(restore_info.str("result.seed_phrase") == w1_seed, "get_restore_info: " << cut(restore_info.text));
    restore_info = s.wallet_rpc(w1_third.id, "get_restore_info", "{\"seed_password\":\"seed-pass\"}");
    PW_CHECK(has_keys(restore_info, "get_restore_info", {"result.seed_phrase:s"}), "");
    const std::string protected_seed = restore_info.str("result.seed_phrase");
    PW_CHECK(words_count(protected_seed) == 26 && protected_seed != w1_seed, "get_restore_info with a password: " << cut(restore_info.text));

    PW_CHECK(check_seed_info(seed_info(protected_seed, "seed-pass"), "seed info of a protected seed, right password", true, true, true, false, w1.address), "");
    PW_CHECK(check_seed_info(seed_info(protected_seed, "wrong"), "seed info of a protected seed, wrong password", true, true, false, false, ""), "");
    PW_CHECK(check_seed_info(seed_info(protected_seed, ""), "seed info of a protected seed, no password", true, true, false, false, ""), "");

    currency::account_base auditable_acc;
    auditable_acc.generate(true);
    PW_CHECK(check_seed_info(seed_info(auditable_acc.get_tracking_seed(), ""), "seed info of a tracking seed", true, false, false, true, auditable_acc.get_public_address_str()), "");

    PW_CHECK(check_seed_info(seed_info("one two three four five", ""), "seed info of garbage", false, false, false, false, ""), "");
  }

  // 8
  {
    auto check_address_info = [&](const std::string& address, bool valid, bool auditable, bool payment_id, bool wrap) -> bool
    {
      jdoc d(plain_wallet::get_address_info(address));
      PW_CHECK(has_keys(d, "get_address_info(" + address + ")", {"valid:b", "auditable:b", "payment_id:b", "wrap:b"}), "");
      PW_CHECK(d.flag("valid") == valid && d.flag("auditable") == auditable && d.flag("payment_id") == payment_id && d.flag("wrap") == wrap, "get_address_info(" << address << "): " << d.text);
      return true;
    };
    currency::account_base acc, auditable_acc;
    acc.generate();
    auditable_acc.generate(true);
    const std::string payment_id("\x01\x02\x03\x04\x05\x06\x07\x08", 8);
    const std::string integrated_address = currency::get_account_address_as_str(acc.get_public_address(), payment_id);

    PW_CHECK(check_address_info(acc.get_public_address_str(), true, false, false, false), "");
    PW_CHECK(check_address_info(integrated_address, true, false, true, false), "");
    PW_CHECK(check_address_info(auditable_acc.get_public_address_str(), true, true, false, false), "");
    PW_CHECK(check_address_info("0x" + std::string(40, 'a'), true, false, false, true), "");
    PW_CHECK(check_address_info("Zx_not_an_address", false, false, false, false), "");
    PW_CHECK(check_address_info("", false, false, false, false), "");

    jdoc d = s.wallet_rpc(w1_third.id, "split_integrated_address", "{\"integrated_address\":\"" + integrated_address + "\"}");
    PW_CHECK(has_keys(d, "split_integrated_address", {"result.standard_address:s", "result.payment_id:s"}), "");
    PW_CHECK(d.str("result.standard_address") == acc.get_public_address_str() && d.str("result.payment_id") == "0102030405060708", "split_integrated_address: " << d.text);

    d = s.wallet_rpc(w1_third.id, "split_integrated_address", "{\"integrated_address\":\"Zx_not_an_address\"}");
    PW_CHECK(has_keys(d, "split_integrated_address of garbage", {"error.code:n", "error.message:s"}), "");
    PW_CHECK(d.num("error.code") == -2, "split_integrated_address of garbage: " << d.text);

    // an unknown method of the wallet RPC
    d = s.wallet_rpc(w1_third.id, "no_such_method", "{}");
    PW_CHECK(has_keys(d, "unknown wallet RPC method", {"error.code:n", "error.message:s"}), "");
    PW_CHECK(d.num("error.code") == -32601, "unknown wallet RPC method: " << d.text);
  }

  // 9
  {
    // the whole working folder is copied, so the target is next to it, not inside
    const std::string export_dir = s.working_dir() + "_exported";
    boost::filesystem::remove_all(export_dir);
    boost::filesystem::create_directories(export_dir);
    r = plain_wallet::get_export_private_info(export_dir);
    PW_CHECK(is_return_code(r, "OK"), "get_export_private_info: " << r);
    size_t copies = 0;
    for (boost::filesystem::directory_iterator it(export_dir), end; it != end; ++it)
    {
      PW_CHECK(it->path().filename().string().find("Zano_export") == 0, "get_export_private_info made " << it->path().string());
      PW_CHECK(file_exists((it->path() / "wallets" / "w1").string()) && file_exists((it->path() / "wallets" / "w2").string()) && file_exists((it->path() / "app_config").string()), "get_export_private_info: the copy is not complete");
      ++copies;
    }
    PW_CHECK(copies == 1, "get_export_private_info made " << copies << " copies");
    r = plain_wallet::get_export_private_info(s.working_dir() + "/no/such/folder");
    PW_CHECK(is_return_code(r, "FAILED"), "get_export_private_info to a missing folder: " << r);
    boost::filesystem::remove_all(export_dir);
  }

  // 10
  r = plain_wallet::close_wallet(w2.id);
  PW_CHECK(jdoc(r).str("response") == "OK", "close_wallet: " << r);
  r = plain_wallet::delete_wallet("w2");
  PW_CHECK(is_return_code(r, "OK"), "delete_wallet: " << r);
  PW_CHECK(!file_exists(s.wallets_dir() + "w2"), "delete_wallet left the file");
  r = plain_wallet::delete_wallet("w2");
  PW_CHECK(is_return_code(r, "OK"), "delete_wallet of a missing file: " << r);
  r = plain_wallet::delete_wallet("damaged");
  PW_CHECK(is_return_code(r, "OK"), "delete_wallet: " << r);
  {
    jdoc files(plain_wallet::get_wallet_files());
    PW_CHECK(files.count("items") == 1 && files.str("items.0") == "w1", "get_wallet_files: " << files.text);
    jdoc opened(plain_wallet::get_opened_wallets());
    PW_CHECK(opened.count("result") == 1 && static_cast<uint64_t>(opened.num("result.0.wallet_id")) == w1_third.id, "get_opened_wallets: " << cut(opened.text));
  }

  return true;
}

//------------------------------------------------------------------------------
// plain_wallet_restore_and_sync
//
//  1. restore of the miner's seed: the application sees "syncing", then stores the wallet and shows "ready";
//     the balance is the one a wallet connected to the core directly has.
//  2. At rest the heights in get_wallet_status differ by one and the wallet is not in a long refresh.
//  3. Errors of restore: bad seed, existing file, protected seed with a wrong password.
//  4. A wallet made by generate right after the start gets a payment mined later.
//  5. A wallet restored from a password protected seed and a tracking wallet show the same coins.
//  6. Close and open again: the wallet starts from where it was stored.
//------------------------------------------------------------------------------
bool plain_wallet_restore_and_sync::c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events)
{
  // the reference: a wallet that works with the core directly
  std::shared_ptr<tools::wallet2> miner_wlt = init_playtime_test_wallet(events, c, MINER_ACC_IDX);
  miner_wlt->refresh();
  uint64_t ref_unlocked = 0;
  const uint64_t ref_total = miner_wlt->balance(ref_unlocked);
  PW_CHECK(ref_total > 0 && ref_unlocked > 0 && ref_unlocked < ref_total, "wrong reference balance: " << ref_total << ", " << ref_unlocked);

  pw_session s(c, m_accounts[DAN_ACC_IDX].get_public_address());
  std::string r = s.init();
  PW_CHECK(is_return_code(r, "OK"), "init answered " << r);

  // 4, the first part: the wallet is made right after init, maybe before the library has got the first answer from the node
  app_wallet fresh;
  PW_CHECK(s.generate("fresh", PW_PASS, fresh), "");

  // 1
  // The node is slow to give the blocks out, so the wallet stays in the middle of its first synchronization
  // for as long as the test looks at it.
  s.net().hold_requests("/getblocks.bin");
  const std::string miner_seed = m_accounts[MINER_ACC_IDX].get_seed_phrase("");
  app_wallet miner;
  r = plain_wallet::restore(miner_seed, "miner", PW_PASS, "");
  PW_CHECK(s.take_wallet(r, "restore(miner)", miner), "");
  PW_CHECK(miner.address == m_accounts[MINER_ACC_IDX].get_public_address_str() && jdoc(r).str("result.seed") == miner_seed, "restore gave another wallet: " << cut(r));
  PW_CHECK(file_exists(s.wallets_dir() + "miner"), "restore did not make the file");
  // a wallet that has the whole chain to go through is busy from the moment restore returns, and the application shows it as synchronizing
  {
    jdoc busy = s.wallet_rpc(miner.id, "getbalance", "{}");
    PW_CHECK(busy.num("error.code") == -1 && busy.str("error.message") == "BUSY" && !busy.has("result"), "getbalance right after restore: " << cut(busy.text));
    // the worker of the wallet has begun the synchronization, and it cannot finish it until the node gives the blocks out
    PW_CHECK(s.wait_status(miner, [](const app_wallet& w) { return w.status == "syncing" && w.wallet_state == 1; }, "the wallet synchronizes"), "");
    PW_CHECK(wait_for([&]() { return s.net().requests_on_hold != 0; }, "a request for the blocks waits at the node"), "");
    PW_CHECK(s.update_status(miner), "");
    PW_CHECK(miner.status == "syncing" && miner.is_in_long_refresh && miner.wallet_state == 1, "status during the first synchronization: " << miner.status_text);
    busy = s.wallet_rpc(miner.id, "getbalance", "{}");
    PW_CHECK(busy.num("error.code") == -1 && busy.str("error.message") == "BUSY" && !busy.has("result"), "getbalance during the first synchronization: " << cut(busy.text));
  }
  s.net().release_held_requests();
  PW_CHECK(s.wait_ready(miner), "");
  PW_CHECK(miner.seen_statuses.count("syncing") == 1 && miner.stores_count == 1, "the first synchronization was not shown as one: stores " << miner.stores_count);
  PW_CHECK(s.net().requests("/getblocks.bin") > 0 && s.net().requests("/getinfo") > 0, "the wallet did not get the blocks from the node of the test: " << s.net().requests_summary());

  int64_t total = 0, unlocked = 0;
  PW_CHECK(s.get_native_balance(miner, total, unlocked), "");
  PW_CHECK(static_cast<uint64_t>(total) == ref_total && static_cast<uint64_t>(unlocked) == ref_unlocked,
    "balance " << total << " / " << unlocked << ", expected " << ref_total << " / " << ref_unlocked);

  // 2
  PW_CHECK(s.update_status(miner), "");
  PW_CHECK(miner.is_daemon_connected && !miner.is_in_long_refresh && miner.wallet_state == 2 && miner.daemon_height - miner.wallet_height == 1
    && miner.daemon_height == static_cast<int64_t>(c.get_current_blockchain_size()), "status at rest: " << miner.status_text);

  // 3
  r = plain_wallet::restore("one two three four five", "bad", PW_PASS, "");
  PW_CHECK(is_error_code(r, "WRONG_SEED"), "restore of a bad seed: " << r);
  r = plain_wallet::restore(miner_seed, "miner", PW_PASS, "");
  PW_CHECK(is_error_code(r, "ALREADY_EXISTS"), "restore over an existing file: " << r);
  const std::string protected_seed = m_accounts[ALICE_ACC_IDX].get_seed_phrase("seed-pass");
  r = plain_wallet::restore(protected_seed, "alice_bad", PW_PASS, "wrong");
  PW_CHECK(is_error_code(r, "WRONG_SEED"), "restore of a protected seed with a wrong password: " << r);
  PW_CHECK(!file_exists(s.wallets_dir() + "bad") && !file_exists(s.wallets_dir() + "alice_bad"), "a failed restore left a file");

  // 4, the second part, and 5: Alice (protected seed) and the fresh wallet get coins from the miner's wallet
  app_wallet alice;
  PW_CHECK(s.restore(protected_seed, "alice", PW_PASS, "seed-pass", alice), "");
  PW_CHECK(alice.address == m_accounts[ALICE_ACC_IDX].get_public_address_str(), "restore of a protected seed gave another wallet");
  PW_CHECK(s.wait_ready(alice) && s.wait_ready(fresh), "");

  std::string tx_to_alice, tx_to_fresh;
  PW_CHECK(s.transfer(miner, alice.address, MK_TEST_COINS(300), tx_to_alice), "");
  PW_CHECK(s.transfer(miner, fresh.address, MK_TEST_COINS(200), tx_to_fresh), "");
  PW_CHECK(c.get_pool_transactions_count() == 2, "the pool has " << c.get_pool_transactions_count() << " transactions");
  PW_CHECK(s.mine_blocks_and_wait(1, {&miner, &alice, &fresh}), "");
  PW_CHECK(c.get_pool_transactions_count() == 0, "the pool has " << c.get_pool_transactions_count() << " transactions");

  PW_CHECK(s.get_native_balance(alice, total, unlocked), "");
  PW_CHECK(static_cast<uint64_t>(total) == MK_TEST_COINS(300) && unlocked == 0, "Alice's balance: " << total << " / " << unlocked);
  PW_CHECK(s.get_native_balance(fresh, total, unlocked), "");
  PW_CHECK(static_cast<uint64_t>(total) == MK_TEST_COINS(200) && unlocked == 0, "balance of the fresh wallet: " << total << " / " << unlocked);
  PW_CHECK(s.get_native_balance(miner, total, unlocked), "");
  PW_CHECK(static_cast<uint64_t>(total) == ref_total - MK_TEST_COINS(500) - 2 * TESTS_DEFAULT_FEE, "the miner's balance: " << total);

  // 6
  PW_CHECK(s.mine_blocks_and_wait(CURRENCY_MINED_MONEY_UNLOCK_WINDOW, {&miner, &alice, &fresh}), "");
  PW_CHECK(s.get_native_balance(alice, total, unlocked), "");
  PW_CHECK(static_cast<uint64_t>(total) == MK_TEST_COINS(300) && static_cast<uint64_t>(unlocked) == MK_TEST_COINS(300), "Alice's balance after the unlock: " << total << " / " << unlocked);
  // the application stores a wallet when it has been synchronized, here it is the user who leaves the wallet
  jdoc stored = s.wallet_rpc(alice.id, "store", "{}");
  PW_CHECK(has_keys(stored, "store", {"result.wallet_file_size:n"}), "");
  r = plain_wallet::close_wallet(alice.id);
  PW_CHECK(jdoc(r).str("response") == "OK", "close_wallet: " << r);

  const uint64_t blocks_requests_before = s.net().requests("/getblocks.bin");
  r = plain_wallet::open("alice", PW_PASS);
  PW_CHECK(s.take_wallet(r, "open(alice)", alice), "");
  jdoc opened(r);
  PW_CHECK(static_cast<uint64_t>(opened.num("result.wallet_local_bc_size")) == c.get_current_blockchain_size(), "open: wallet_local_bc_size is " << opened.num("result.wallet_local_bc_size") << ", the chain has " << c.get_current_blockchain_size());
  PW_CHECK(opened.num("result.recent_history.total_history_items") == 1 && opened.count("result.recent_history.history") == 1
    && opened.str("result.recent_history.history.0.tx_hash") == tx_to_alice, "open: wrong history: " << cut(r));
  PW_CHECK(opened.count("result.wi.balances") == 1 && static_cast<uint64_t>(opened.num("result.wi.balances.0.total")) == MK_TEST_COINS(300), "open: wrong balance: " << cut(r));
  PW_CHECK(s.wait_ready(alice), "");
  PW_CHECK(s.get_native_balance(alice, total, unlocked), "");
  PW_CHECK(static_cast<uint64_t>(total) == MK_TEST_COINS(300) && static_cast<uint64_t>(unlocked) == MK_TEST_COINS(300), "Alice's balance after the reopening: " << total << " / " << unlocked);
  LOG_PRINT_L0("[plain_wallet test] getblocks requests for the reopened wallet: " << s.net().requests("/getblocks.bin") - blocks_requests_before);

  return true;
}

//------------------------------------------------------------------------------
// plain_wallet_transfer
//
//  1. The request of the Send screen: the transaction gets into the pool of the node, the receiver sees it unconfirmed,
//     and after a block both sides have it in the history with the amount, the fee and the comment.
//  2. A payment to an integrated address carries the payment id to the receiver.
//  3. Errors the application tells apart: not enough money, bad address, a payment with a payment id to oneself.
//  4. Coins the wallet has just received are locked for 10 blocks, then they can be sent on.
//------------------------------------------------------------------------------
bool plain_wallet_transfer::c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events)
{
  pw_session s(c, m_accounts[DAN_ACC_IDX].get_public_address());
  std::string r = s.init();
  PW_CHECK(is_return_code(r, "OK"), "init answered " << r);

  app_wallet miner, bob;
  PW_CHECK(s.restore(m_accounts[MINER_ACC_IDX].get_seed_phrase(""), "miner", PW_PASS, "", miner), "");
  PW_CHECK(s.generate("bob", PW_PASS, bob), "");
  PW_CHECK(s.wait_ready(miner) && s.wait_ready(bob), "");

  int64_t miner_total = 0, miner_unlocked = 0, total = 0, unlocked = 0;
  PW_CHECK(s.get_native_balance(miner, miner_total, miner_unlocked), "");

  // 1
  const uint64_t amount = MK_TEST_COINS(250);
  jdoc sent = s.wallet_rpc(miner.id, "transfer", s.transfer_params(bob.address, amount, PW_NATIVE_ASSET_ID, "hello, Bob"));
  PW_CHECK(has_keys(sent, "transfer", {"result.tx_hash:s", "result.tx_size:n"}), "");
  const std::string tx_hash = sent.str("result.tx_hash");
  PW_CHECK(c.get_pool_transactions_count() == 1, "the pool has " << c.get_pool_transactions_count() << " transactions");
  PW_CHECK(s.net().requests("/sendrawtransaction") == 1 && s.net().requests("/getrandom_outs4.bin") > 0, "the transfer did not go through the node of the test: " << s.net().requests_summary());

  jdoc history;
  std::string item;
  PW_CHECK(s.wait_tx_in_history(bob, tx_hash, history, item), "");
  PW_CHECK(has_keys(history, "unconfirmed item", {(item + ".tx_hash:s").c_str(), (item + ".height:n").c_str(), (item + ".timestamp:n").c_str(), (item + ".fee:n").c_str(), (item + ".comment:s").c_str(),
    (item + ".is_mining:b").c_str(), (item + ".tx_type:n").c_str(), (item + ".subtransfers_by_pid:a").c_str(), (item + ".subtransfers_by_pid.0.payment_id:s").c_str(),
    (item + ".subtransfers_by_pid.0.subtransfers:a").c_str(), (item + ".subtransfers_by_pid.0.subtransfers.0.amount:n").c_str(), (item + ".subtransfers_by_pid.0.subtransfers.0.asset_id:s").c_str(),
    (item + ".subtransfers_by_pid.0.subtransfers.0.is_income:b").c_str()}), "");
  PW_CHECK(history.num(item + ".height") == 0 && static_cast<uint64_t>(history.num(item + ".subtransfers_by_pid.0.subtransfers.0.amount")) == amount
    && history.flag(item + ".subtransfers_by_pid.0.subtransfers.0.is_income") && history.str(item + ".subtransfers_by_pid.0.subtransfers.0.asset_id") == PW_NATIVE_ASSET_ID
    && !history.flag(item + ".is_mining"), "the unconfirmed item of the receiver: " << cut(history.text));
  {
    bool found = false;
    int64_t awaiting_in = 0, awaiting_out = 0;
    PW_CHECK(s.get_balance(bob, PW_NATIVE_ASSET_ID, found, total, unlocked, awaiting_in, awaiting_out), "");
    PW_CHECK(unlocked == 0 && static_cast<uint64_t>(awaiting_in) == amount, "the receiver's balance with the payment in the pool: total " << total << ", unlocked " << unlocked << ", awaiting_in " << awaiting_in);
  }

  PW_CHECK(s.mine_blocks_and_wait(1, {&miner, &bob}), "");
  PW_CHECK(c.get_pool_transactions_count() == 0, "the pool has " << c.get_pool_transactions_count() << " transactions");
  PW_CHECK(s.find_in_history(bob, tx_hash, history, item) && !item.empty(), "the receiver lost the transaction");
  PW_CHECK(history.num(item + ".height") == static_cast<int64_t>(c.get_current_blockchain_size()) - 1 && history.num(item + ".timestamp") > 0
    && history.str(item + ".comment") == "hello, Bob" && history.flag(item + ".subtransfers_by_pid.0.subtransfers.0.is_income"), "the confirmed item of the receiver: " << cut(history.text));
  PW_CHECK(s.find_in_history(miner, tx_hash, history, item) && !item.empty(), "the sender has no item for the transaction");
  PW_CHECK(history.num(item + ".height") == static_cast<int64_t>(c.get_current_blockchain_size()) - 1 && static_cast<uint64_t>(history.num(item + ".fee")) == TESTS_DEFAULT_FEE
    && history.str(item + ".comment") == "hello, Bob" && !history.flag(item + ".subtransfers_by_pid.0.subtransfers.0.is_income")
    && static_cast<uint64_t>(history.num(item + ".subtransfers_by_pid.0.subtransfers.0.amount")) == amount + TESTS_DEFAULT_FEE, "the item of the sender: " << cut(history.text));

  PW_CHECK(s.get_native_balance(bob, total, unlocked), "");
  PW_CHECK(static_cast<uint64_t>(total) == amount && unlocked == 0, "the receiver's balance: " << total << " / " << unlocked);
  PW_CHECK(s.get_native_balance(miner, total, unlocked), "");
  PW_CHECK(total == miner_total - static_cast<int64_t>(amount + TESTS_DEFAULT_FEE), "the sender's balance: " << total << ", it was " << miner_total);

  // 2
  const std::string payment_id("\xA1\xA2\xA3\xA4\xA5\xA6\xA7\xA8", 8);
  account_public_address bob_addr = AUTO_VAL_INIT(bob_addr);
  PW_CHECK(currency::get_account_address_from_str(bob_addr, bob.address), "");
  const std::string bob_integrated_address = currency::get_account_address_as_str(bob_addr, payment_id);
  std::string tx_hash_2;
  PW_CHECK(s.transfer(miner, bob_integrated_address, MK_TEST_COINS(10), tx_hash_2), "");
  PW_CHECK(s.mine_blocks_and_wait(1, {&miner, &bob}), "");
  PW_CHECK(s.find_in_history(bob, tx_hash_2, history, item) && !item.empty(), "the receiver has no item for the payment to an integrated address");
  PW_CHECK(history.str(item + ".subtransfers_by_pid.0.payment_id") == "a1a2a3a4a5a6a7a8" && static_cast<uint64_t>(history.num(item + ".subtransfers_by_pid.0.subtransfers.0.amount")) == MK_TEST_COINS(10),
    "the item of a payment to an integrated address: " << cut(history.text));

  // 3
  {
    // Bob's coins are locked
    jdoc d = s.wallet_rpc(bob.id, "transfer", s.transfer_params(miner.address, MK_TEST_COINS(1)));
    PW_CHECK(has_keys(d, "transfer of locked coins", {"error.code:n", "error.message:s"}), "");
    PW_CHECK(d.num("error.code") == -7 && !d.has("result"), "transfer of locked coins: " << d.text);

    d = s.wallet_rpc(miner.id, "transfer", s.transfer_params(bob.address, static_cast<uint64_t>(miner_total) * 2));
    PW_CHECK(has_keys(d, "transfer of more than the wallet has", {"error.code:n", "error.message:s"}), "");
    PW_CHECK(d.num("error.code") == -7, "transfer of more than the wallet has: " << d.text);

    d = s.wallet_rpc(miner.id, "transfer", s.transfer_params("Zx_not_an_address", MK_TEST_COINS(1)));
    PW_CHECK(has_keys(d, "transfer to a bad address", {"error.code:n", "error.message:s"}), "");
    PW_CHECK(d.num("error.code") == -2, "transfer to a bad address: " << d.text);

    account_public_address miner_addr = m_accounts[MINER_ACC_IDX].get_public_address();
    d = s.wallet_rpc(miner.id, "transfer", s.transfer_params(currency::get_account_address_as_str(miner_addr, payment_id), MK_TEST_COINS(1)));
    PW_CHECK(has_keys(d, "transfer to oneself with a payment id", {"error.code:n", "error.message:s"}), "");
    // the application tells this case apart by the code and by the text
    PW_CHECK(d.num("error.code") == -5 && d.str("error.message").find("transfers with an integrated address to self is not allowed") != std::string::npos, "transfer to oneself with a payment id: " << d.text);

    PW_CHECK(c.get_pool_transactions_count() == 0, "a failed transfer left a transaction in the pool");
  }

  // 4
  PW_CHECK(s.mine_blocks_and_wait(CURRENCY_MINED_MONEY_UNLOCK_WINDOW, {&miner, &bob}), "");
  PW_CHECK(s.get_native_balance(bob, total, unlocked), "");
  PW_CHECK(static_cast<uint64_t>(total) == amount + MK_TEST_COINS(10) && unlocked == total, "the receiver's balance after 10 blocks: " << total << " / " << unlocked);
  std::string tx_hash_3;
  PW_CHECK(s.transfer(bob, miner.address, MK_TEST_COINS(100), tx_hash_3, PW_NATIVE_ASSET_ID, "back"), "");
  PW_CHECK(s.mine_blocks_and_wait(1, {&miner, &bob}), "");
  PW_CHECK(s.get_native_balance(bob, total, unlocked), "");
  PW_CHECK(static_cast<uint64_t>(total) == amount + MK_TEST_COINS(10) - MK_TEST_COINS(100) - TESTS_DEFAULT_FEE, "the balance after sending the coins on: " << total);
  PW_CHECK(s.find_in_history(miner, tx_hash_3, history, item) && !item.empty(), "the miner has no item for the payment from Bob");
  PW_CHECK(history.flag(item + ".subtransfers_by_pid.0.subtransfers.0.is_income") && static_cast<uint64_t>(history.num(item + ".subtransfers_by_pid.0.subtransfers.0.amount")) == MK_TEST_COINS(100)
    && history.str(item + ".comment") == "back", "the item of the payment from Bob: " << cut(history.text));

  return true;
}

//------------------------------------------------------------------------------
// plain_wallet_status_loop
//
// One incoming payment, followed the way the application follows it:
//  1. in the pool: the history item has height 0, the balance shows the amount as awaited;
//  2. in a block: the item gets the height, the coins are in the balance and locked;
//  3. the block is replaced by a competing chain: the payment is in the pool again, then it gets into a block again;
//  4. the coins get unlocked when the chain is 10 blocks long counting from the block of the payment;
//  5. the wallet is stored, closed and opened: it starts from where it was;
//  6. the application is killed and started again: the wallet catches up with what has happened meanwhile.
//------------------------------------------------------------------------------
bool plain_wallet_status_loop::c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events)
{
  pw_session s(c, m_accounts[DAN_ACC_IDX].get_public_address());
  std::string r = s.init();
  PW_CHECK(is_return_code(r, "OK"), "init answered " << r);

  app_wallet miner, bob;
  PW_CHECK(s.restore(m_accounts[MINER_ACC_IDX].get_seed_phrase(""), "miner", PW_PASS, "", miner), "");
  PW_CHECK(s.generate("bob", PW_PASS, bob), "");
  PW_CHECK(s.wait_ready(miner) && s.wait_ready(bob), "");

  const uint64_t amount = MK_TEST_COINS(700);
  jdoc history;
  std::string item, tx_hash;
  bool found = false;
  int64_t total = 0, unlocked = 0, awaiting_in = 0, awaiting_out = 0;

  auto item_height = [&]() -> int64_t
  {
    return history.num(item + ".height");
  };

  // 1
  PW_CHECK(s.transfer(miner, bob.address, amount, tx_hash), "");
  PW_CHECK(s.wait_tx_in_history(bob, tx_hash, history, item), "");
  PW_CHECK(item_height() == 0, "the payment in the pool has height " << item_height());
  PW_CHECK(s.get_balance(bob, PW_NATIVE_ASSET_ID, found, total, unlocked, awaiting_in, awaiting_out), "");
  // the awaited coins are a part of the total already
  PW_CHECK(found && static_cast<uint64_t>(total) == amount && unlocked == 0 && static_cast<uint64_t>(awaiting_in) == amount && awaiting_out == 0, "balance with the payment in the pool: " << total << " / " << unlocked << ", awaited " << awaiting_in);
  // the sender sees the same transaction as an outgoing one
  PW_CHECK(s.get_balance(miner, PW_NATIVE_ASSET_ID, found, total, unlocked, awaiting_in, awaiting_out), "");
  PW_CHECK(found && static_cast<uint64_t>(awaiting_out) == amount && awaiting_in == 0, "the sender's balance with the payment in the pool: awaiting_out " << awaiting_out << ", awaiting_in " << awaiting_in);

  // 2
  const crypto::hash fork_point_id = c.get_tail_id();
  PW_CHECK(s.mine_blocks_and_wait(1, {&miner, &bob}), "");
  const int64_t first_height = static_cast<int64_t>(c.get_current_blockchain_size()) - 1;
  PW_CHECK(s.find_in_history(bob, tx_hash, history, item) && !item.empty(), "the payment is lost");
  PW_CHECK(item_height() == first_height, "the payment in a block has height " << item_height() << ", expected " << first_height);
  PW_CHECK(s.check_balance(bob, PW_NATIVE_ASSET_ID, amount, 0, "the payment is in a block"), "");

  // 3
  PW_CHECK(s.mine_alt_blocks(fork_point_id, 2), "mining of a competing chain failed");
  PW_CHECK(static_cast<int64_t>(c.get_current_blockchain_size()) == first_height + 2 && c.get_pool_transactions_count() == 1,
    "the chain was not replaced: size " << c.get_current_blockchain_size() << ", pool " << c.get_pool_transactions_count());
  PW_CHECK(s.wait_ready(miner) && s.wait_ready(bob), "");
  // the payment is neither lost nor doubled: it is an unconfirmed one again, with no height, for the receiver and for the sender
  jdoc page = s.get_history(bob, 0, 100);
  PW_CHECK(page.count("result.transfers") == 1 && page.str("result.transfers.0.tx_hash") == tx_hash && page.num("result.transfers.0.height") == 0
    && page.num("result.total_transfers") == 0, "history after the chain was replaced: " << cut(page.text));
  PW_CHECK(s.get_balance(bob, PW_NATIVE_ASSET_ID, found, total, unlocked, awaiting_in, awaiting_out), "");
  PW_CHECK(static_cast<uint64_t>(total) == amount && unlocked == 0 && static_cast<uint64_t>(awaiting_in) == amount,
    "balance after the chain was replaced: " << total << " / " << unlocked << ", awaited " << awaiting_in);
  PW_CHECK(s.find_in_history(miner, tx_hash, history, item) && !item.empty(), "the sender has lost the payment");
  PW_CHECK(item_height() == 0, "the sender's item has height " << item_height() << " after the chain was replaced");

  PW_CHECK(s.mine_blocks_and_wait(1, {&miner, &bob}), "");
  const int64_t second_height = static_cast<int64_t>(c.get_current_blockchain_size()) - 1;
  PW_CHECK(s.find_in_history(bob, tx_hash, history, item) && !item.empty(), "the payment is lost");
  PW_CHECK(item_height() == second_height && second_height == first_height + 2, "the payment has height " << item_height() << ", expected " << second_height);
  PW_CHECK(s.check_balance(bob, PW_NATIVE_ASSET_ID, amount, 0, "the payment is in a block again"), "");
  page = s.get_history(bob, 0, 100);
  PW_CHECK(page.count("result.transfers") == 1 && page.num("result.total_transfers") == 1, "the payment is shown more than once: " << cut(page.text));

  // 4
  PW_CHECK(s.mine_blocks_and_wait(8, {&miner, &bob}), "");
  PW_CHECK(static_cast<int64_t>(c.get_current_blockchain_size()) == second_height + 9, "");
  PW_CHECK(s.check_balance(bob, PW_NATIVE_ASSET_ID, amount, 0, "one block before the unlock"), "");
  PW_CHECK(s.mine_blocks_and_wait(1, {&miner, &bob}), "");
  PW_CHECK(s.check_balance(bob, PW_NATIVE_ASSET_ID, amount, amount, "the unlock"), "");

  // 5
  jdoc stored = s.wallet_rpc(bob.id, "store", "{}");
  PW_CHECK(has_keys(stored, "store", {"result.wallet_file_size:n"}), "");
  PW_CHECK(stored.num("result.wallet_file_size") > 0, "store: " << stored.text);
  r = plain_wallet::close_wallet(bob.id);
  PW_CHECK(jdoc(r).str("response") == "OK", "close_wallet: " << r);
  r = plain_wallet::open("bob", PW_PASS);
  PW_CHECK(s.take_wallet(r, "open(bob)", bob), "");
  {
    jdoc opened(r);
    PW_CHECK(static_cast<uint64_t>(opened.num("result.wallet_local_bc_size")) == c.get_current_blockchain_size() && opened.num("result.wallet_file_size") > 0,
      "open: wallet_local_bc_size " << opened.num("result.wallet_local_bc_size") << ", wallet_file_size " << opened.num("result.wallet_file_size"));
    PW_CHECK(opened.count("result.recent_history.history") == 1 && opened.str("result.recent_history.history.0.tx_hash") == tx_hash
      && opened.num("result.recent_history.history.0.height") == second_height, "open: wrong history: " << cut(r));
  }
  PW_CHECK(s.wait_ready(bob), "");
  PW_CHECK(s.check_balance(bob, PW_NATIVE_ASSET_ID, amount, amount, "after the reopening"), "");

  // 6
  std::string tx_hash_2;
  PW_CHECK(s.transfer(miner, bob.address, MK_TEST_COINS(50), tx_hash_2), "");
  PW_CHECK(c.get_pool_transactions_count() == 1, "");
  s.kill();
  PW_CHECK(s.mine_blocks(3), "mining failed");
  r = s.init();
  PW_CHECK(is_return_code(r, "OK"), "init after the kill answered " << r);
  PW_CHECK(s.open("bob", PW_PASS, bob), "");
  PW_CHECK(bob.id == 0, "the first wallet after the restart has id " << bob.id);
  PW_CHECK(s.wait_ready(bob), "");
  PW_CHECK(s.check_balance(bob, PW_NATIVE_ASSET_ID, amount + MK_TEST_COINS(50), amount, "after the restart"), "");
  page = s.get_history(bob, 0, 100);
  PW_CHECK(page.count("result.transfers") == 2 && page.str("result.transfers.0.tx_hash") == tx_hash_2 && page.str("result.transfers.1.tx_hash") == tx_hash,
    "history after the restart: " << cut(page.text));

  return true;
}

//------------------------------------------------------------------------------
// plain_wallet_history_paging
//
// A wallet with 12 incoming payments in 3 blocks, read by pages of 5 as the history screen does.
//  1. The pages do not overlap and miss nothing, the newest payment comes first, the total is the same on every page.
//  2. Keys of an item the application reads.
//  3. A payment that is still in the pool comes first.
//  4. A wallet that has mined: exclude_mining_txs hides the rewards.
//------------------------------------------------------------------------------
bool plain_wallet_history_paging::c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events)
{
  pw_session s(c, m_accounts[DAN_ACC_IDX].get_public_address());
  std::string r = s.init();
  PW_CHECK(is_return_code(r, "OK"), "init answered " << r);

  app_wallet miner, bob;
  PW_CHECK(s.restore(m_accounts[MINER_ACC_IDX].get_seed_phrase(""), "miner", PW_PASS, "", miner), "");
  PW_CHECK(s.generate("bob", PW_PASS, bob), "");
  PW_CHECK(s.wait_ready(miner) && s.wait_ready(bob), "");

  const size_t payments_count = 12, page_size = 5;
  std::vector<std::string> sent; // in the order of sending
  for (size_t i = 0; i != payments_count; ++i)
  {
    std::string tx_hash;
    PW_CHECK(s.transfer(miner, bob.address, MK_TEST_COINS(10 + i), tx_hash, PW_NATIVE_ASSET_ID, "payment " + std::to_string(i)), "");
    sent.push_back(tx_hash);
    if (i % 4 == 3)
      PW_CHECK(s.mine_blocks_and_wait(1, {&miner, &bob}), "");
  }
  PW_CHECK(c.get_pool_transactions_count() == 0, "the pool is not empty");

  // 1
  std::vector<std::string> listed; // in the order of the pages
  std::vector<int64_t> heights, indexes;
  for (size_t offset = 0; offset < payments_count; offset += page_size)
  {
    jdoc page = s.get_history(bob, offset, page_size);
    PW_CHECK(has_keys(page, "history page", {"result.transfers:a", "result.total_transfers:n", "result.last_item_index:n", "result.pi:o"}), "");
    PW_CHECK(page.num("result.total_transfers") == static_cast<int64_t>(payments_count), "total_transfers is " << page.num("result.total_transfers") << " at offset " << offset);
    const size_t expected_count = std::min(page_size, payments_count - offset);
    PW_CHECK(page.count("result.transfers") == expected_count, "the page at offset " << offset << " has " << page.count("result.transfers") << " items, expected " << expected_count);
    for (size_t i = 0; i != page.count("result.transfers"); ++i)
    {
      const std::string e = page.item_path("result.transfers", i);
      // 2
      PW_CHECK(has_keys(page, "history item", {(e + ".tx_hash:s").c_str(), (e + ".height:n").c_str(), (e + ".timestamp:n").c_str(), (e + ".fee:n").c_str(), (e + ".comment:s").c_str(),
        (e + ".is_mining:b").c_str(), (e + ".tx_type:n").c_str(), (e + ".unlock_time:n").c_str(), (e + ".tx_blob_size:n").c_str(), (e + ".transfer_internal_index:n").c_str(),
        (e + ".subtransfers_by_pid:a").c_str(), (e + ".subtransfers_by_pid.0.payment_id:s").c_str(), (e + ".subtransfers_by_pid.0.subtransfers:a").c_str(),
        (e + ".subtransfers_by_pid.0.subtransfers.0.amount:n").c_str(), (e + ".subtransfers_by_pid.0.subtransfers.0.asset_id:s").c_str(),
        (e + ".subtransfers_by_pid.0.subtransfers.0.is_income:b").c_str()}), "");
      listed.push_back(page.str(e + ".tx_hash"));
      heights.push_back(page.num(e + ".height"));
      indexes.push_back(page.num(e + ".transfer_internal_index"));
      PW_CHECK(!page.flag(e + ".is_mining") && page.flag(e + ".subtransfers_by_pid.0.subtransfers.0.is_income") && page.num(e + ".timestamp") > 0, "wrong item: " << cut(page.text));
    }
  }
  PW_CHECK(listed.size() == payments_count && std::set<std::string>(listed.begin(), listed.end()) == std::set<std::string>(sent.begin(), sent.end()),
    "the pages do not hold the payments that were sent, items: " << listed.size());
  for (size_t i = 0; i != payments_count; ++i)
  {
    // the application puts an item to its place in the list by this index: it is the position of the item counted from the newest one
    PW_CHECK(indexes[i] == static_cast<int64_t>(i), "item " << i << " has transfer_internal_index " << indexes[i]);
    PW_CHECK(i == 0 || heights[i] <= heights[i - 1], "item " << i << " is newer than the item before it");
  }
  PW_CHECK(heights.front() == static_cast<int64_t>(c.get_current_blockchain_size()) - 1 && heights.back() == heights.front() - 2, "wrong heights: " << heights.front() << " ... " << heights.back());
  {
    // the amounts and the comments belong to the payments they were sent with
    jdoc page = s.get_history(bob, 0, payments_count);
    for (size_t i = 0; i != page.count("result.transfers"); ++i)
    {
      const std::string e = page.item_path("result.transfers", i);
      const size_t n = std::find(sent.begin(), sent.end(), page.str(e + ".tx_hash")) - sent.begin();
      PW_CHECK(n < payments_count && static_cast<uint64_t>(page.num(e + ".subtransfers_by_pid.0.subtransfers.0.amount")) == MK_TEST_COINS(10 + n)
        && page.str(e + ".comment") == "payment " + std::to_string(n), "item " << i << " does not match payment " << n << ": " << cut(page.text));
    }
    // a page after the end
    page = s.get_history(bob, payments_count, page_size);
    PW_CHECK(page.parsed && !page.has("error") && page.is_obj("result") && page.count("result.transfers") == 0, "a page after the end: " << cut(page.text));
  }

  // 3
  {
    std::string tx_hash;
    jdoc history;
    std::string item;
    PW_CHECK(s.transfer(miner, bob.address, MK_TEST_COINS(1), tx_hash), "");
    PW_CHECK(s.wait_tx_in_history(bob, tx_hash, history, item), "");
    jdoc page = s.get_history(bob, 0, page_size);
    // the unconfirmed payment comes first and takes a place on the page; total_transfers and the indexes are about the confirmed ones only
    PW_CHECK(page.count("result.transfers") == page_size && page.num("result.total_transfers") == static_cast<int64_t>(payments_count),
      "a page with an unconfirmed payment has " << page.count("result.transfers") << " items, total_transfers " << page.num("result.total_transfers"));
    PW_CHECK(page.str("result.transfers.0.tx_hash") == tx_hash && page.num("result.transfers.0.height") == 0, "a page with an unconfirmed payment: " << cut(page.text));
    for (size_t i = 1; i != page_size; ++i)
    {
      const std::string e = page.item_path("result.transfers", i);
      PW_CHECK(page.str(e + ".tx_hash") == listed[i - 1] && page.num(e + ".transfer_internal_index") == static_cast<int64_t>(i - 1) && page.num(e + ".height") > 0,
        "item " << i << " of a page with an unconfirmed payment: " << cut(page.text));
    }
    PW_CHECK(s.mine_blocks_and_wait(1, {&miner, &bob}), "");
    page = s.get_history(bob, 0, page_size);
    PW_CHECK(page.count("result.transfers") == page_size && page.num("result.total_transfers") == static_cast<int64_t>(payments_count + 1) && page.str("result.transfers.0.tx_hash") == tx_hash
      && page.num("result.transfers.0.height") > 0, "the page after the confirmation: " << cut(page.text));
  }

  // 4
  {
    const size_t outgoing_count = payments_count + 1;
    jdoc all = s.get_history(miner, 0, 1000, false);
    jdoc no_mining = s.get_history(miner, 0, 1000, true);
    PW_CHECK(has_keys(all, "history with rewards", {"result.transfers:a", "result.total_transfers:n"}) && has_keys(no_mining, "history without rewards", {"result.transfers:a", "result.total_transfers:n"}), "");
    size_t mining_items = 0;
    for (size_t i = 0; i != all.count("result.transfers"); ++i)
      mining_items += all.flag(all.item_path("result.transfers", i, "is_mining")) ? 1 : 0;
    PW_CHECK(mining_items > 0 && all.count("result.transfers") == mining_items + outgoing_count + 1, // + the transaction the miner got its coins with
      "the miner's history has " << all.count("result.transfers") << " items, " << mining_items << " of them are rewards");
    PW_CHECK(all.num("result.total_transfers") == static_cast<int64_t>(all.count("result.transfers")), "total_transfers with rewards: " << all.num("result.total_transfers"));
    PW_CHECK(no_mining.count("result.transfers") == outgoing_count + 1, "the history without rewards has " << no_mining.count("result.transfers") << " items");
    for (size_t i = 0; i != no_mining.count("result.transfers"); ++i)
      PW_CHECK(!no_mining.flag(no_mining.item_path("result.transfers", i, "is_mining")), "a reward in the history without rewards");
    // total_transfers is the size of the whole history, whatever is hidden
    PW_CHECK(no_mining.num("result.total_transfers") == all.num("result.total_transfers"), "total_transfers without rewards: " << no_mining.num("result.total_transfers"));
  }

  return true;
}

//------------------------------------------------------------------------------
// plain_wallet_assets
//
//  1. assets_whitelist_get of a new wallet.
//  2. deploy_asset with the request of the application; the asset is in own_assets and in the balance, the daemon knows it.
//  3. emit_asset, update_asset, burn_asset: the supply and the meta info are read back from the daemon, as the application does.
//  4. Another wallet gets the asset: it is in the balance after assets_whitelist_add and is gone after assets_whitelist_remove.
//  5. The receiver sends a part of the asset back.
//------------------------------------------------------------------------------
bool plain_wallet_assets::c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events)
{
  pw_session s(c, m_accounts[DAN_ACC_IDX].get_public_address());
  std::string r = s.init();
  PW_CHECK(is_return_code(r, "OK"), "init answered " << r);

  app_wallet miner, bob;
  PW_CHECK(s.restore(m_accounts[MINER_ACC_IDX].get_seed_phrase(""), "miner", PW_PASS, "", miner), "");
  PW_CHECK(s.generate("bob", PW_PASS, bob), "");
  PW_CHECK(s.wait_ready(miner) && s.wait_ready(bob), "");

  // 1
  jdoc wl = s.wallet_rpc(bob.id, "assets_whitelist_get", "{}");
  PW_CHECK(has_keys(wl, "assets_whitelist_get", {"result:o", "result.global_whitelist:a?", "result.local_whitelist:a?", "result.own_assets:a?"}), "");
  PW_CHECK(wl.count("result.local_whitelist") == 0 && wl.count("result.own_assets") == 0, "assets_whitelist_get of a new wallet: " << cut(wl.text));
  // the public whitelist comes from a web server, and the wallets of a test are told not to download it
  PW_CHECK(wl.count("result.global_whitelist") == 0, "the wallet has a public whitelist of assets, where from? " << cut(wl.text));

  // 2
  const uint64_t coin = 1000000000000ull;
  jdoc d = s.wallet_rpc(miner.id, "deploy_asset", std::string("{\"asset_descriptor\":{\"full_name\":\"Test asset\",\"ticker\":\"TST\",\"decimal_point\":12,\"current_supply\":") + std::to_string(1000 * coin)
    + ",\"total_max_supply\":" + std::to_string(10000 * coin) + ",\"hidden_supply\":false,\"meta_info\":\"{}\"},\"destinations\":[{\"address\":\"" + miner.address + "\",\"amount\":" + std::to_string(1000 * coin)
    + "}],\"do_not_split_destinations\":false}");
  PW_CHECK(has_keys(d, "deploy_asset", {"result.tx_id:s", "result.new_asset_id:s"}), "");
  const std::string asset_id = d.str("result.new_asset_id");
  PW_CHECK(asset_id.size() == 64 && d.str("result.tx_id").size() == 64 && asset_id != PW_NATIVE_ASSET_ID, "deploy_asset: " << d.text);
  PW_CHECK(s.mine_blocks_and_wait(1, {&miner, &bob}), "");

  auto check_daemon_asset_info = [&](uint64_t expected_supply, const std::string& expected_meta_info, jdoc& info) -> bool
  {
    PW_CHECK(s.daemon_rpc("get_asset_info", "{\"asset_id\":\"" + asset_id + "\"}", info), "");
    PW_CHECK(has_keys(info, "get_asset_info", {"result.status:s", "result.asset_descriptor:o", "result.asset_descriptor.ticker:s", "result.asset_descriptor.full_name:s",
      "result.asset_descriptor.current_supply:n", "result.asset_descriptor.total_max_supply:n", "result.asset_descriptor.decimal_point:n", "result.asset_descriptor.meta_info:s",
      "result.asset_descriptor.owner:s", "result.asset_descriptor.hidden_supply:b"}), "");
    PW_CHECK(info.str("result.status") == "OK" && info.str("result.asset_descriptor.ticker") == "TST" && info.str("result.asset_descriptor.full_name") == "Test asset"
      && static_cast<uint64_t>(info.num("result.asset_descriptor.current_supply")) == expected_supply && static_cast<uint64_t>(info.num("result.asset_descriptor.total_max_supply")) == 10000 * coin
      && info.num("result.asset_descriptor.decimal_point") == 12 && info.str("result.asset_descriptor.meta_info") == expected_meta_info,
      "get_asset_info, expected supply " << expected_supply << ", meta info " << expected_meta_info << ": " << cut(info.text));
    return true;
  };

  jdoc asset_info;
  PW_CHECK(check_daemon_asset_info(1000 * coin, "{}", asset_info), "");
  wl = s.wallet_rpc(miner.id, "assets_whitelist_get", "{}");
  PW_CHECK(has_keys(wl, "assets_whitelist_get of the owner", {"result.own_assets:a", "result.own_assets.0.asset_id:s", "result.own_assets.0.ticker:s", "result.own_assets.0.full_name:s",
    "result.own_assets.0.decimal_point:n", "result.own_assets.0.current_supply:n", "result.own_assets.0.total_max_supply:n"}), "");
  PW_CHECK(wl.count("result.own_assets") == 1 && wl.str("result.own_assets.0.asset_id") == asset_id && wl.str("result.own_assets.0.ticker") == "TST", "own_assets: " << cut(wl.text));
  PW_CHECK(s.check_balance(miner, asset_id, 1000 * coin, 0, "the asset is deployed"), "");
  // an unknown asset on the daemon side
  {
    jdoc unknown;
    PW_CHECK(s.daemon_rpc("get_asset_info", std::string("{\"asset_id\":\"") + std::string(64, '1') + "\"}", unknown), "");
    PW_CHECK(unknown.is_str("result.status") && unknown.str("result.status") != "OK", "get_asset_info of an unknown asset: " << cut(unknown.text));
  }

  // 3
  d = s.wallet_rpc(miner.id, "emit_asset", "{\"asset_id\":\"" + asset_id + "\",\"destinations\":[{\"address\":\"" + miner.address + "\",\"amount\":" + std::to_string(500 * coin)
    + ",\"asset_id\":\"" + asset_id + "\"}],\"do_not_split_destinations\":false}");
  PW_CHECK(has_keys(d, "emit_asset", {"result.tx_id:s"}), "");
  PW_CHECK(s.mine_blocks_and_wait(1, {&miner, &bob}), "");
  PW_CHECK(check_daemon_asset_info(1500 * coin, "{}", asset_info), "");
  PW_CHECK(s.check_balance(miner, asset_id, 1500 * coin, 0, "the asset is emitted"), "");

  {
    // the application sends the descriptor it has got from the daemon with the meta info replaced
    picojson::value descriptor = *asset_info.at("result.asset_descriptor");
    descriptor.get<picojson::object>()["meta_info"] = picojson::value(std::string("{\"url\":\"https://zano.test\"}"));
    d = s.wallet_rpc(miner.id, "update_asset", "{\"asset_id\":\"" + asset_id + "\",\"asset_descriptor\":" + descriptor.serialize() + "}");
    PW_CHECK(has_keys(d, "update_asset", {"result.tx_id:s"}), "");
    PW_CHECK(s.mine_blocks_and_wait(1, {&miner, &bob}), "");
    PW_CHECK(check_daemon_asset_info(1500 * coin, "{\"url\":\"https://zano.test\"}", asset_info), "");
  }

  // the coins of the asset are locked for 10 blocks like any others
  d = s.wallet_rpc(miner.id, "burn_asset", "{\"burn_amount\":" + std::to_string(200 * coin) + ",\"asset_id\":\"" + asset_id + "\"}");
  PW_CHECK(has_keys(d, "burn_asset of locked coins", {"error.code:n", "error.message:s"}), "");
  PW_CHECK(s.mine_blocks_and_wait(CURRENCY_MINED_MONEY_UNLOCK_WINDOW, {&miner, &bob}), "");
  PW_CHECK(s.check_balance(miner, asset_id, 1500 * coin, 1500 * coin, "the asset is unlocked"), "");
  d = s.wallet_rpc(miner.id, "burn_asset", "{\"burn_amount\":" + std::to_string(200 * coin) + ",\"asset_id\":\"" + asset_id + "\"}");
  PW_CHECK(has_keys(d, "burn_asset", {"result.tx_id:s"}), "");
  PW_CHECK(s.mine_blocks_and_wait(1, {&miner, &bob}), "");
  PW_CHECK(check_daemon_asset_info(1300 * coin, "{\"url\":\"https://zano.test\"}", asset_info), "");
  PW_CHECK(s.mine_blocks_and_wait(CURRENCY_MINED_MONEY_UNLOCK_WINDOW, {&miner, &bob}), "");
  PW_CHECK(s.check_balance(miner, asset_id, 1300 * coin, 1300 * coin, "the asset is burned"), "");

  // 4
  std::string tx_hash;
  PW_CHECK(s.transfer(miner, bob.address, 300 * coin, tx_hash, asset_id), "");
  PW_CHECK(s.transfer(miner, bob.address, MK_TEST_COINS(100), tx_hash), ""); // native coins for the fee of the way back
  PW_CHECK(s.mine_blocks_and_wait(CURRENCY_MINED_MONEY_UNLOCK_WINDOW, {&miner, &bob}), "");
  {
    bool found = true;
    int64_t total = 0, unlocked = 0, awaiting_in = 0, awaiting_out = 0;
    PW_CHECK(s.get_balance(bob, asset_id, found, total, unlocked, awaiting_in, awaiting_out), "");
    PW_CHECK(!found, "the receiver sees an asset that is not in its whitelist");

    d = s.wallet_rpc(bob.id, "assets_whitelist_add", std::string("{\"asset_id\":\"") + std::string(64, '1') + "\"}");
    PW_CHECK(has_keys(d, "assets_whitelist_add of an unknown asset", {"result.status:s"}), "");
    PW_CHECK(d.str("result.status") == "NOT_FOUND", "assets_whitelist_add of an unknown asset: " << d.text);

    d = s.wallet_rpc(bob.id, "assets_whitelist_add", "{\"asset_id\":\"" + asset_id + "\"}");
    PW_CHECK(has_keys(d, "assets_whitelist_add", {"result.status:s", "result.asset_descriptor:o", "result.asset_descriptor.ticker:s", "result.asset_descriptor.decimal_point:n"}), "");
    PW_CHECK(d.str("result.status") == "OK" && d.str("result.asset_descriptor.ticker") == "TST", "assets_whitelist_add: " << d.text);
    PW_CHECK(s.check_balance(bob, asset_id, 300 * coin, 300 * coin, "the asset is in the whitelist"), "");
    wl = s.wallet_rpc(bob.id, "assets_whitelist_get", "{}");
    PW_CHECK(wl.count("result.local_whitelist") == 1 && wl.str("result.local_whitelist.0.asset_id") == asset_id && wl.count("result.own_assets") == 0, "assets_whitelist_get of the receiver: " << cut(wl.text));
  }

  // 5
  PW_CHECK(s.transfer(bob, miner.address, 100 * coin, tx_hash, asset_id), "");
  PW_CHECK(s.mine_blocks_and_wait(1, {&miner, &bob}), "");
  PW_CHECK(s.check_balance(bob, asset_id, 200 * coin, 0, "a part of the asset is sent back"), "");
  PW_CHECK(s.check_balance(bob, PW_NATIVE_ASSET_ID, MK_TEST_COINS(100) - TESTS_DEFAULT_FEE, 0, "the fee of the way back"), "");
  PW_CHECK(s.check_balance(miner, asset_id, 1100 * coin, 1000 * coin, "a part of the asset is back"), "");
  {
    jdoc history;
    std::string item;
    PW_CHECK(s.find_in_history(miner, tx_hash, history, item) && !item.empty(), "the owner has no item for the asset that came back");
    PW_CHECK(history.str(item + ".subtransfers_by_pid.0.subtransfers.0.asset_id") == asset_id && static_cast<uint64_t>(history.num(item + ".subtransfers_by_pid.0.subtransfers.0.amount")) == 100 * coin
      && history.flag(item + ".subtransfers_by_pid.0.subtransfers.0.is_income"), "the item of the asset that came back: " << cut(history.text));

    d = s.wallet_rpc(bob.id, "assets_whitelist_remove", "{\"asset_id\":\"" + asset_id + "\"}");
    PW_CHECK(has_keys(d, "assets_whitelist_remove", {"result.status:s"}), "");
    PW_CHECK(d.str("result.status") == "OK", "assets_whitelist_remove: " << d.text);
    bool found = true;
    int64_t total = 0, unlocked = 0, awaiting_in = 0, awaiting_out = 0;
    PW_CHECK(s.get_balance(bob, asset_id, found, total, unlocked, awaiting_in, awaiting_out), "");
    PW_CHECK(!found, "the asset is in the balance after assets_whitelist_remove");
    d = s.wallet_rpc(bob.id, "assets_whitelist_remove", "{\"asset_id\":\"" + asset_id + "\"}");
    PW_CHECK(d.str("result.status") == "OK", "assets_whitelist_remove, second time: " << d.text);
  }

  return true;
}

//------------------------------------------------------------------------------
// plain_wallet_aliases
//
//  1. An alias nobody has: the daemon answers NOT_FOUND.
//  2. register_alias; the daemon knows the alias by its name, by the address (the request is a bare JSON string) and by the first letters.
//  3. update_alias with a new comment.
//  4. update_alias with the address of another wallet: the alias moves to it.
//  5. A name that is taken, a name with characters that are not allowed.
//------------------------------------------------------------------------------
bool plain_wallet_aliases::c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events)
{
  pw_session s(c, m_accounts[DAN_ACC_IDX].get_public_address());
  std::string r = s.init();
  PW_CHECK(is_return_code(r, "OK"), "init answered " << r);

  app_wallet miner, bob;
  PW_CHECK(s.restore(m_accounts[MINER_ACC_IDX].get_seed_phrase(""), "miner", PW_PASS, "", miner), "");
  PW_CHECK(s.generate("bob", PW_PASS, bob), "");
  PW_CHECK(s.wait_ready(miner) && s.wait_ready(bob), "");

  const std::string alias = "plain-wallet.test";
  jdoc d;

  auto check_alias = [&](const std::string& expected_address, const std::string& expected_comment) -> bool
  {
    jdoc details;
    PW_CHECK(s.daemon_rpc("get_alias_details", "{\"alias\":\"" + alias + "\"}", details), "");
    PW_CHECK(has_keys(details, "get_alias_details", {"result.status:s", "result.alias_details:o", "result.alias_details.address:s", "result.alias_details.comment:s"}), "");
    PW_CHECK(details.str("result.status") == "OK" && details.str("result.alias_details.address") == expected_address && details.str("result.alias_details.comment") == expected_comment,
      "get_alias_details, expected " << expected_address << " / " << expected_comment << ": " << cut(details.text));

    jdoc by_address;
    PW_CHECK(s.daemon_rpc("get_alias_by_address", "\"" + expected_address + "\"", by_address), "");
    PW_CHECK(has_keys(by_address, "get_alias_by_address", {"result.status:s", "result.alias_info_list:a", "result.alias_info_list.0.alias:s", "result.alias_info_list.0.address:s", "result.alias_info_list.0.comment:s"}), "");
    PW_CHECK(by_address.str("result.status") == "OK" && by_address.count("result.alias_info_list") == 1 && by_address.str("result.alias_info_list.0.alias") == alias
      && by_address.str("result.alias_info_list.0.address") == expected_address, "get_alias_by_address: " << cut(by_address.text));
    return true;
  };

  // 1
  PW_CHECK(s.daemon_rpc("get_alias_details", "{\"alias\":\"" + alias + "\"}", d), "");
  PW_CHECK(d.str("result.status") == "NOT_FOUND" && !d.has("error"), "get_alias_details of a free alias: " << cut(d.text));
  PW_CHECK(s.daemon_rpc("get_alias_by_address", "\"" + miner.address + "\"", d), "");
  PW_CHECK(d.str("result.status") == "NOT_FOUND" && d.count("result.alias_info_list") == 0, "get_alias_by_address of an address with no alias: " << cut(d.text));
  PW_CHECK(s.daemon_rpc("get_alias_reward", "{\"alias\":\"" + alias + "\"}", d), "");
  PW_CHECK(has_keys(d, "get_alias_reward", {"result.reward:n", "result.status:s"}), "");
  PW_CHECK(d.str("result.status") == "OK" && d.num("result.reward") > 0, "get_alias_reward: " << cut(d.text));
  const uint64_t alias_reward = static_cast<uint64_t>(d.num("result.reward"));

  // 2
  int64_t total_before = 0, unlocked_before = 0, total = 0, unlocked = 0;
  PW_CHECK(s.get_native_balance(miner, total_before, unlocked_before), "");
  d = s.wallet_rpc(miner.id, "register_alias", "{\"al\":{\"alias\":\"" + alias + "\",\"address\":\"" + miner.address + "\",\"comment\":\"hi\"}}");
  PW_CHECK(has_keys(d, "register_alias", {"result.tx_id:s"}), "");
  PW_CHECK(d.str("result.tx_id").size() == 64 && c.get_pool_transactions_count() == 1, "register_alias: " << d.text);
  PW_CHECK(s.mine_blocks_and_wait(1, {&miner, &bob}), "");
  PW_CHECK(check_alias(miner.address, "hi"), "");
  PW_CHECK(s.get_native_balance(miner, total, unlocked), "");
  PW_CHECK(static_cast<uint64_t>(total_before - total) == alias_reward + TESTS_DEFAULT_FEE, "the alias has cost " << total_before - total << ", the daemon asked for " << alias_reward);

  PW_CHECK(s.daemon_rpc("alias_lookup", "{\"alias_first_leters\":\"plain-w\",\"n_of_items_to_return\":10}", d), "");
  PW_CHECK(has_keys(d, "alias_lookup", {"result.status:s", "result.aliases:a", "result.aliases.0.alias:s", "result.aliases.0.address:s"}), "");
  PW_CHECK(d.str("result.status") == "OK" && d.count("result.aliases") == 1 && d.str("result.aliases.0.alias") == alias && d.str("result.aliases.0.address") == miner.address, "alias_lookup: " << cut(d.text));
  PW_CHECK(s.daemon_rpc("alias_lookup", "{\"alias_first_leters\":\"zzz\",\"n_of_items_to_return\":10}", d), "");
  PW_CHECK(d.parsed && !d.has("error") && d.count("result.aliases") == 0, "alias_lookup with no match: " << cut(d.text));

  // 3
  d = s.wallet_rpc(miner.id, "update_alias", "{\"al\":{\"alias\":\"" + alias + "\",\"address\":\"" + miner.address + "\",\"comment\":\"new comment\"}}");
  PW_CHECK(has_keys(d, "update_alias", {"result.tx_id:s"}), "");
  PW_CHECK(s.mine_blocks_and_wait(1, {&miner, &bob}), "");
  PW_CHECK(check_alias(miner.address, "new comment"), "");

  // 4
  d = s.wallet_rpc(miner.id, "update_alias", "{\"al\":{\"alias\":\"" + alias + "\",\"address\":\"" + bob.address + "\",\"comment\":\"moved\"}}");
  PW_CHECK(has_keys(d, "update_alias to another address", {"result.tx_id:s"}), "");
  PW_CHECK(s.mine_blocks_and_wait(1, {&miner, &bob}), "");
  PW_CHECK(check_alias(bob.address, "moved"), "");
  PW_CHECK(s.daemon_rpc("get_alias_by_address", "\"" + miner.address + "\"", d), "");
  PW_CHECK(d.str("result.status") == "NOT_FOUND", "the old owner still has the alias: " << cut(d.text));
  // the old owner cannot change it any more
  d = s.wallet_rpc(miner.id, "update_alias", "{\"al\":{\"alias\":\"" + alias + "\",\"address\":\"" + miner.address + "\",\"comment\":\"back\"}}");
  PW_CHECK(has_keys(d, "update_alias by the old owner", {"error.code:n", "error.message:s"}), "");
  PW_CHECK(c.get_pool_transactions_count() == 0, "an alias update by the old owner got into the pool");

  // 5
  d = s.wallet_rpc(miner.id, "register_alias", "{\"al\":{\"alias\":\"" + alias + "\",\"address\":\"" + miner.address + "\",\"comment\":\"\"}}");
  PW_CHECK(has_keys(d, "register_alias of a taken name", {"error.code:n", "error.message:s"}), "");
  d = s.wallet_rpc(miner.id, "register_alias", "{\"al\":{\"alias\":\"Wrong_Name!\",\"address\":\"" + miner.address + "\",\"comment\":\"\"}}");
  PW_CHECK(has_keys(d, "register_alias of a wrong name", {"error.code:n", "error.message:s"}), "");
  PW_CHECK(d.num("error.code") == -2, "register_alias of a wrong name: " << d.text);
  d = s.wallet_rpc(miner.id, "register_alias", "{\"al\":{\"alias\":\"another.alias\",\"address\":\"Zx_not_an_address\",\"comment\":\"\"}}");
  PW_CHECK(has_keys(d, "register_alias with a wrong address", {"error.code:n", "error.message:s"}), "");
  PW_CHECK(d.num("error.code") == -2, "register_alias with a wrong address: " << d.text);
  PW_CHECK(c.get_pool_transactions_count() == 0, "a failed alias registration left a transaction in the pool");

  return true;
}

//------------------------------------------------------------------------------
// plain_wallet_ionic_swap
//
// The miner owns an asset and offers a part of it to Bob for native coins.
//  1. ionic_swap_generate_proposal with the request of the application.
//  2. Bob reads the proposal: it says what the request said.
//  3. Proposals that cannot be read: not a hex, not a proposal, a proposal made for somebody else.
//  4. Bob accepts: one transaction, and after a block both balances are changed by the amounts of the swap.
//  5. The same proposal cannot be accepted twice.
//------------------------------------------------------------------------------
bool plain_wallet_ionic_swap::c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events)
{
  pw_session s(c, m_accounts[DAN_ACC_IDX].get_public_address());
  std::string r = s.init();
  PW_CHECK(is_return_code(r, "OK"), "init answered " << r);

  app_wallet miner, bob, carol;
  PW_CHECK(s.restore(m_accounts[MINER_ACC_IDX].get_seed_phrase(""), "miner", PW_PASS, "", miner), "");
  PW_CHECK(s.generate("bob", PW_PASS, bob), "");
  PW_CHECK(s.generate("carol", PW_PASS, carol), "");
  PW_CHECK(s.wait_ready(miner) && s.wait_ready(bob) && s.wait_ready(carol), "");

  const uint64_t coin = 1000000000000ull;
  const uint64_t asset_amount = 40 * coin, native_amount = MK_TEST_COINS(300), bob_native = MK_TEST_COINS(1000);
  jdoc d = s.wallet_rpc(miner.id, "deploy_asset", std::string("{\"asset_descriptor\":{\"full_name\":\"Swap asset\",\"ticker\":\"SWP\",\"decimal_point\":12,\"current_supply\":") + std::to_string(100 * coin)
    + ",\"total_max_supply\":" + std::to_string(100 * coin) + ",\"hidden_supply\":false,\"meta_info\":\"\"},\"destinations\":[{\"address\":\"" + miner.address + "\",\"amount\":" + std::to_string(100 * coin)
    + "}],\"do_not_split_destinations\":false}");
  PW_CHECK(has_keys(d, "deploy_asset", {"result.new_asset_id:s"}), "");
  const std::string asset_id = d.str("result.new_asset_id");
  std::string tx_hash;
  PW_CHECK(s.transfer(miner, bob.address, bob_native, tx_hash), "");
  PW_CHECK(s.transfer(miner, carol.address, bob_native, tx_hash), "");
  PW_CHECK(s.mine_blocks_and_wait(CURRENCY_MINED_MONEY_UNLOCK_WINDOW, {&miner, &bob, &carol}), "");
  PW_CHECK(s.check_balance(miner, asset_id, 100 * coin, 100 * coin, "the asset for the swap"), "");
  PW_CHECK(s.check_balance(bob, PW_NATIVE_ASSET_ID, bob_native, bob_native, "Bob's coins for the swap"), "");
  d = s.wallet_rpc(bob.id, "assets_whitelist_add", "{\"asset_id\":\"" + asset_id + "\"}");
  PW_CHECK(d.str("result.status") == "OK", "assets_whitelist_add: " << d.text);
  int64_t miner_native_before = 0, unlocked = 0;
  PW_CHECK(s.get_native_balance(miner, miner_native_before, unlocked), "");

  // 1
  auto proposal_params = [&](const std::string& destination) -> std::string
  {
    return "{\"destination_address\":\"" + destination + "\",\"proposal\":{\"to_finalizer\":[{\"asset_id\":\"" + asset_id + "\",\"amount\":" + std::to_string(asset_amount)
      + "}],\"to_initiator\":[{\"asset_id\":\"" + PW_NATIVE_ASSET_ID + "\",\"amount\":" + std::to_string(native_amount) + "}],\"fee_paid_by_a\":" + std::to_string(plain_wallet::get_current_tx_fee(0)) + "}}";
  };
  d = s.wallet_rpc(miner.id, "ionic_swap_generate_proposal", proposal_params(bob.address));
  PW_CHECK(has_keys(d, "ionic_swap_generate_proposal", {"result.hex_raw_proposal:s"}), "");
  const std::string proposal = d.str("result.hex_raw_proposal");
  PW_CHECK(!proposal.empty() && proposal.find_first_not_of("0123456789abcdef") == std::string::npos, "hex_raw_proposal is not a hex");
  PW_CHECK(c.get_pool_transactions_count() == 0, "a proposal is not a transaction yet");

  // 2
  d = s.wallet_rpc(bob.id, "ionic_swap_get_proposal_info", "{\"hex_raw_proposal\":\"" + proposal + "\"}");
  PW_CHECK(has_keys(d, "ionic_swap_get_proposal_info", {"result.proposal:o", "result.proposal.to_finalizer:a", "result.proposal.to_finalizer.0.asset_id:s", "result.proposal.to_finalizer.0.amount:n",
    "result.proposal.to_initiator:a", "result.proposal.to_initiator.0.asset_id:s", "result.proposal.to_initiator.0.amount:n", "result.proposal.fee_paid_by_a:n"}), "");
  PW_CHECK(d.count("result.proposal.to_finalizer") == 1 && d.str("result.proposal.to_finalizer.0.asset_id") == asset_id && static_cast<uint64_t>(d.num("result.proposal.to_finalizer.0.amount")) == asset_amount
    && d.count("result.proposal.to_initiator") == 1 && d.str("result.proposal.to_initiator.0.asset_id") == PW_NATIVE_ASSET_ID && static_cast<uint64_t>(d.num("result.proposal.to_initiator.0.amount")) == native_amount
    && static_cast<uint64_t>(d.num("result.proposal.fee_paid_by_a")) == TESTS_DEFAULT_FEE, "ionic_swap_get_proposal_info: " << cut(d.text));

  // 3
  d = s.wallet_rpc(bob.id, "ionic_swap_get_proposal_info", "{\"hex_raw_proposal\":\"not a hex\"}");
  PW_CHECK(has_keys(d, "ionic_swap_get_proposal_info of a text", {"error.code:n", "error.message:s"}), "");
  PW_CHECK(d.num("error.code") == -6, "ionic_swap_get_proposal_info of a text: " << d.text);
  d = s.wallet_rpc(bob.id, "ionic_swap_get_proposal_info", "{\"hex_raw_proposal\":\"00112233445566778899aabbccddeeff\"}");
  PW_CHECK(has_keys(d, "ionic_swap_get_proposal_info of garbage", {"error.code:n", "error.message:s"}), "");
  d = s.wallet_rpc(carol.id, "ionic_swap_get_proposal_info", "{\"hex_raw_proposal\":\"" + proposal + "\"}");
  PW_CHECK(has_keys(d, "ionic_swap_get_proposal_info by a wallet the proposal is not for", {"error.code:n", "error.message:s"}), "");
  d = s.wallet_rpc(carol.id, "ionic_swap_accept_proposal", "{\"hex_raw_proposal\":\"" + proposal + "\"}");
  PW_CHECK(has_keys(d, "ionic_swap_accept_proposal by a wallet the proposal is not for", {"error.code:n", "error.message:s"}), "");
  PW_CHECK(c.get_pool_transactions_count() == 0, "a proposal accepted by a wrong wallet made a transaction");

  // 4
  d = s.wallet_rpc(bob.id, "ionic_swap_accept_proposal", "{\"hex_raw_proposal\":\"" + proposal + "\"}");
  PW_CHECK(has_keys(d, "ionic_swap_accept_proposal", {"result.result_tx_id:s"}), "");
  const std::string swap_tx_hash = d.str("result.result_tx_id");
  PW_CHECK(swap_tx_hash.size() == 64 && c.get_pool_transactions_count() == 1, "ionic_swap_accept_proposal: " << d.text << ", pool: " << c.get_pool_transactions_count());
  PW_CHECK(s.mine_blocks_and_wait(1, {&miner, &bob, &carol}), "");
  PW_CHECK(c.get_pool_transactions_count() == 0, "the swap transaction is not in a block");
  PW_CHECK(s.check_balance(bob, asset_id, asset_amount, 0, "Bob's asset after the swap"), "");
  PW_CHECK(s.check_balance(bob, PW_NATIVE_ASSET_ID, bob_native - native_amount, 0, "Bob's coins after the swap"), "");
  PW_CHECK(s.check_balance(miner, asset_id, 100 * coin - asset_amount, PW_ANY_AMOUNT, "the miner's asset after the swap"), "");
  int64_t miner_native_after = 0;
  PW_CHECK(s.get_native_balance(miner, miner_native_after, unlocked), "");
  PW_CHECK(miner_native_after - miner_native_before == static_cast<int64_t>(native_amount) - static_cast<int64_t>(TESTS_DEFAULT_FEE),
    "the miner's coins have changed by " << miner_native_after - miner_native_before << ", expected " << native_amount << " minus the fee");
  {
    // both sides have the swap in the history as one item with two assets
    jdoc history;
    std::string item;
    PW_CHECK(s.find_in_history(bob, swap_tx_hash, history, item) && !item.empty(), "Bob has no item for the swap");
    size_t subtransfers = 0;
    for (size_t i = 0; i != history.count(item + ".subtransfers_by_pid"); ++i)
      subtransfers += history.count(history.item_path(item + ".subtransfers_by_pid", i, "subtransfers"));
    PW_CHECK(subtransfers == 2, "Bob's item for the swap has " << subtransfers << " subtransfers: " << cut(history.text, 3000));
    PW_CHECK(s.find_in_history(miner, swap_tx_hash, history, item) && !item.empty(), "the miner has no item for the swap");
  }

  // 5
  d = s.wallet_rpc(bob.id, "ionic_swap_accept_proposal", "{\"hex_raw_proposal\":\"" + proposal + "\"}");
  PW_CHECK(has_keys(d, "ionic_swap_accept_proposal, second time", {"error.code:n", "error.message:s"}), "");
  PW_CHECK(c.get_pool_transactions_count() == 0, "a proposal was accepted twice");

  return true;
}

//------------------------------------------------------------------------------
// plain_wallet_node_connection
//
//  1. proxy_to_daemon: the request and the answer of the daemon go through as they are.
//  2. The node gets unreachable: requests to the daemon fail, the wallet keeps the last state and answers,
//     sending fails with no transaction made, a wallet opened now is busy.
//  3. The user picks another node that works: the wallets catch up with the blocks they have missed.
//  4. The first node is back and the user returns to it.
//  5. The node the application was started with is unreachable from the very beginning.
//------------------------------------------------------------------------------
bool plain_wallet_node_connection::c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events)
{
  pw_session s(c, m_accounts[DAN_ACC_IDX].get_public_address());
  std::string r = s.init();
  PW_CHECK(is_return_code(r, "OK"), "init answered " << r);

  app_wallet miner, bob;
  PW_CHECK(s.restore(m_accounts[MINER_ACC_IDX].get_seed_phrase(""), "miner", PW_PASS, "", miner), "");
  PW_CHECK(s.generate("bob", PW_PASS, bob), "");
  PW_CHECK(s.wait_ready(miner) && s.wait_ready(bob), "");
  int64_t miner_total = 0, unlocked = 0;
  PW_CHECK(s.get_native_balance(miner, miner_total, unlocked), "");

  auto wait_connectivity = [&](bool online, const char* what) -> bool
  {
    jdoc cs;
    PW_CHECK(wait_for([&]()
      {
        cs = jdoc(plain_wallet::get_connectivity_status());
        return cs.parsed && cs.flag("last_daemon_is_disconnected") == !online;
      }, what), "get_connectivity_status: " << cs.text);
    PW_CHECK(has_keys(cs, "get_connectivity_status", {"is_online:b", "last_daemon_is_disconnected:b", "is_server_busy:b", "is_remote_node_mode:b", "incompatible_server:b"}), "");
    PW_CHECK(!cs.flag("incompatible_server") && cs.flag("is_remote_node_mode"), "get_connectivity_status: " << cs.text);
    return true;
  };

  // 1
  jdoc d;
  PW_CHECK(s.daemon_rpc("getblockcount", "{}", d), "");
  PW_CHECK(has_keys(d, "getblockcount", {"result.count:n", "result.status:s", "id:n", "jsonrpc:s"}), "");
  PW_CHECK(static_cast<uint64_t>(d.num("result.count")) == c.get_current_blockchain_size() && d.str("result.status") == "OK" && d.str("jsonrpc") == "2.0", "getblockcount: " << d.text);
  {
    // a method the daemon does not have: the answer of the daemon is "not found", with no JSON-RPC error
    jdoc outer(s.daemon_rpc_text("no_such_method", "{}"));
    PW_CHECK(has_keys(outer, "an unknown method of the daemon", {"base64_body:s", "response_code:n"}), "");
    PW_CHECK(outer.num("response_code") == 404, "an unknown method of the daemon: " << outer.text);
  }
  {
    // a request that is not a JSON-RPC one gets the answer of the daemon too
    jdoc outer(plain_wallet::sync_call("proxy_to_daemon", 0, std::string("{ \"uri\": \"/json_rpc\", \"base64_body\": \"") + epee::string_encoding::base64_encode("not a json") + "\" }"));
    PW_CHECK(has_keys(outer, "proxy_to_daemon with a wrong body", {"base64_body:s", "response_code:n"}), "");
    jdoc inner(epee::string_encoding::base64_decode(outer.str("base64_body")));
    PW_CHECK(inner.parsed && inner.num("error.code") == -32700, "proxy_to_daemon with a wrong body: " << outer.text << " / " << inner.text);
    // a path the daemon does not have
    outer = jdoc(plain_wallet::sync_call("proxy_to_daemon", 0, "{ \"uri\": \"/no_such_path\", \"base64_body\": \"e30=\" }"));
    PW_CHECK(outer.parsed && (outer.num("response_code") == 404 || outer.str("error_code") == "FAILED"), "proxy_to_daemon to a wrong path: " << outer.text);
  }

  // 2
  const uint64_t clients_before = s.net().clients_created;
  s.net().set_node(PW_NODE_A, PW_NODE_PORT, false);
  PW_CHECK(wait_connectivity(false, "the library has noticed that the node is unreachable"), "");
  {
    jdoc failed(s.daemon_rpc_text("getblockcount", "{}"));
    PW_CHECK(failed.parsed && failed.str("error_code") == "FAILED" && !failed.has("base64_body"), "proxy_to_daemon with no node: " << failed.text);
  }
  PW_CHECK(s.mine_blocks(3), "mining failed");
  PW_CHECK(s.update_status(miner), "");
  PW_CHECK(miner.wallet_height + 1 == static_cast<int64_t>(c.get_current_blockchain_size()) - 3, "the wallet has moved with no node: " << miner.status_text);
  PW_CHECK(s.check_balance(miner, PW_NATIVE_ASSET_ID, static_cast<uint64_t>(miner_total), static_cast<uint64_t>(unlocked), "no node"), "");
  d = s.wallet_rpc(miner.id, "transfer", s.transfer_params(bob.address, MK_TEST_COINS(100)));
  PW_CHECK(has_keys(d, "transfer with no node", {"error.code:n", "error.message:s"}), "");
  PW_CHECK(!d.has("result") && c.get_pool_transactions_count() == 0, "transfer with no node: " << d.text);
  LOG_PRINT_L0("[plain_wallet test] transfer with no node answers: " << d.text);
  app_wallet carol;
  PW_CHECK(s.generate("carol", PW_PASS, carol), "");
  d = s.wallet_rpc(carol.id, "getbalance", "{}");
  PW_CHECK(d.num("error.code") == -1 && d.str("error.message") == "BUSY", "a wallet opened with no node answers: " << d.text);
  PW_CHECK(s.update_status(carol), "");
  PW_CHECK(carol.status != "ready" && carol.is_in_long_refresh, "a wallet opened with no node: " << carol.status_text);

  // 3
  s.net().set_node(PW_NODE_B, PW_NODE_PORT, true);
  {
    jdoc reset(s.reset_connection_url(PW_NODE_B));
    PW_CHECK(reset.parsed && reset.str("error_code") == "OK", "reset_connection_url: " << reset.text);
  }
  PW_CHECK(wait_connectivity(true, "the library works with the second node"), "");
  PW_CHECK(s.wait_ready(miner) && s.wait_ready(bob) && s.wait_ready(carol), "");
  PW_CHECK(s.daemon_rpc("getblockcount", "{}", d), "");
  PW_CHECK(static_cast<uint64_t>(d.num("result.count")) == c.get_current_blockchain_size(), "getblockcount through the second node: " << d.text);
  std::string tx_hash;
  PW_CHECK(s.transfer(miner, carol.address, MK_TEST_COINS(100), tx_hash), "");
  PW_CHECK(s.mine_blocks_and_wait(1, {&miner, &bob, &carol}), "");
  PW_CHECK(s.check_balance(carol, PW_NATIVE_ASSET_ID, MK_TEST_COINS(100), 0, "the second node"), "");
  // no connection of the library was made anew: the ones it has were pointed at the second node
  LOG_PRINT_L0("[plain_wallet test] HTTP clients made since the first node went down: " << s.net().clients_created - clients_before);

  // 4
  s.net().set_node(PW_NODE_A, PW_NODE_PORT, true);
  s.net().set_node(PW_NODE_B, PW_NODE_PORT, false);
  PW_CHECK(wait_connectivity(false, "the library has noticed that the second node is unreachable"), "");
  {
    jdoc reset(s.reset_connection_url(PW_NODE_A));
    PW_CHECK(reset.parsed && reset.str("error_code") == "OK", "reset_connection_url: " << reset.text);
  }
  PW_CHECK(s.mine_blocks_and_wait(2, {&miner, &bob, &carol}), "");
  PW_CHECK(wait_connectivity(true, "the library works with the first node again"), "");
  PW_CHECK(s.check_balance(carol, PW_NATIVE_ASSET_ID, MK_TEST_COINS(100), 0, "the first node again"), "");

  // 5
  s.kill();
  s.net().set_node(PW_NODE_A, PW_NODE_PORT, false);
  r = s.init();
  PW_CHECK(is_return_code(r, "OK"), "init with an unreachable node answered " << r);
  PW_CHECK(wait_connectivity(false, "the library has noticed that the node is unreachable"), "");
  PW_CHECK(s.open("carol", PW_PASS, carol), "");
  d = s.wallet_rpc(carol.id, "getbalance", "{}");
  PW_CHECK(d.num("error.code") == -1 && d.str("error.message") == "BUSY", "a wallet opened with no node answers: " << d.text);
  PW_CHECK(s.mine_blocks(1), "mining failed");
  s.net().set_node(PW_NODE_A, PW_NODE_PORT, true);
  PW_CHECK(s.wait_ready(carol), "");
  PW_CHECK(wait_connectivity(true, "the library works with the node"), "");
  PW_CHECK(s.check_balance(carol, PW_NATIVE_ASSET_ID, MK_TEST_COINS(100), 0, "the node is back"), "");

  return true;
}

//------------------------------------------------------------------------------
// plain_wallet_unsupported_hardfork
//
// The chain gets to a hardfork that is newer than the last one the library supports.
//  1. Long before that the wallet works as usual.
//  2. In the last blocks before the hardfork the daemon takes no new transactions: transfer fails with a code of its own.
//  3. After the hardfork the wallet stops following the chain: it is connected, synchronizes and never gets ready.
//     get_connectivity_status tells the application why: incompatible_server is set.
//  4. Requests to such a wallet are answered with BUSY, the calls that do not need a wallet in sync still work.
//------------------------------------------------------------------------------
bool plain_wallet_unsupported_hardfork::c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events)
{
  PW_CHECK(c.get_current_blockchain_size() == PW_INITIAL_CHAIN_SIZE, "the chain has " << c.get_current_blockchain_size() << " blocks, " << PW_INITIAL_CHAIN_SIZE << " expected");
  {
    // The core of the test gets a hardfork ahead that it supports and the library does not.
    // The hardforks the test was started with stay as they are.
    const size_t next_hardfork_id = ZANO_LAST_SUPPORTED_HARDFORK_ID + 1;
    PW_CHECK(next_hardfork_id < ZANO_HARDFORKS_TOTAL, "the build knows no hardfork above the ones it supports");
    currency::core_runtime_config rc = c.get_blockchain_storage().get_core_runtime_config();
    PW_CHECK(!rc.hard_forks.is_hardfork_active_for_height(next_hardfork_id, PW_NEXT_HARDFORK_HEIGHT + 1), "hardfork " << next_hardfork_id << " is active in this test already");
    rc.hard_forks.set_hardfork_height(next_hardfork_id, PW_NEXT_HARDFORK_HEIGHT);
    rc.hard_forks.last_supported_hardfork_id = next_hardfork_id;
    c.get_blockchain_storage().set_core_runtime_config(rc);
  }
  pw_session s(c, m_accounts[DAN_ACC_IDX].get_public_address());
  std::string r = s.init();
  PW_CHECK(is_return_code(r, "OK"), "init answered " << r);

  // 1
  app_wallet miner, bob;
  PW_CHECK(s.restore(m_accounts[MINER_ACC_IDX].get_seed_phrase(""), "miner", PW_PASS, "", miner), "");
  PW_CHECK(s.generate("bob", PW_PASS, bob), "");
  PW_CHECK(s.wait_ready(miner) && s.wait_ready(bob), "");
  std::string tx_hash;
  PW_CHECK(s.transfer(miner, bob.address, MK_TEST_COINS(100), tx_hash), "");
  PW_CHECK(s.mine_blocks_and_wait(1, {&miner, &bob}), "");
  PW_CHECK(s.check_balance(bob, PW_NATIVE_ASSET_ID, MK_TEST_COINS(100), 0, "before the hardfork"), "");
  jdoc cs(plain_wallet::get_connectivity_status());
  PW_CHECK(cs.parsed && !cs.flag("incompatible_server") && cs.flag("is_online"), "get_connectivity_status before the hardfork: " << cs.text);

  // 2
  // the last blocks before a hardfork: the daemon takes no new transactions, and the application gets a code of its own for that
  PW_CHECK(s.mine_blocks_and_wait(20, {&miner, &bob}), "");
  PW_CHECK(c.get_current_blockchain_size() + CURRENCY_PRE_HARDFORK_TX_FREEZE_PERIOD > PW_NEXT_HARDFORK_HEIGHT && c.get_current_blockchain_size() < PW_NEXT_HARDFORK_HEIGHT, "wrong chain size: " << c.get_current_blockchain_size());
  jdoc d = s.wallet_rpc(miner.id, "transfer", s.transfer_params(bob.address, MK_TEST_COINS(100)));
  PW_CHECK(has_keys(d, "transfer before a hardfork", {"error.code:n", "error.message:s"}), "");
  PW_CHECK(d.num("error.code") == -11 && !d.has("result") && c.get_pool_transactions_count() == 0, "transfer before a hardfork: " << d.text);
  // nothing is spent by the transfer that was refused
  int64_t miner_total = 0, miner_unlocked = 0;
  PW_CHECK(s.get_native_balance(miner, miner_total, miner_unlocked), "");
  PW_CHECK(s.mine_blocks_and_wait(1, {&miner, &bob}), "");
  PW_CHECK(s.check_balance(miner, PW_NATIVE_ASSET_ID, static_cast<uint64_t>(miner_total), PW_ANY_AMOUNT, "after a transfer that was refused"), "");
  PW_CHECK(s.check_balance(bob, PW_NATIVE_ASSET_ID, MK_TEST_COINS(100), MK_TEST_COINS(100), "before the hardfork"), "");
  const int64_t last_height_before = bob.wallet_height;

  // 3
  // more than 10 blocks of the new hardfork: the gap the application takes for a synchronization
  PW_CHECK(s.mine_blocks(PW_NEXT_HARDFORK_HEIGHT + 15 - c.get_current_blockchain_size()), "mining failed");
  auto is_stuck = [&](const app_wallet& w)
  {
    return w.is_daemon_connected && w.is_in_long_refresh && w.daemon_height == static_cast<int64_t>(c.get_current_blockchain_size())
      && w.daemon_height - w.wallet_height > static_cast<int64_t>(PW_APP_CONFIRMATION_BLOCKS_COUNT);
  };
  PW_CHECK(s.wait_status(bob, is_stuck, "the wallet does not follow the chain"), "");
  PW_CHECK(s.wait_status(miner, is_stuck, "the wallet does not follow the chain"), "");
  PW_CHECK(bob.status == "syncing" && miner.status == "syncing", "the application shows: " << bob.status << " / " << miner.status);
  PW_CHECK(bob.wallet_height >= last_height_before && bob.wallet_height <= static_cast<int64_t>(PW_NEXT_HARDFORK_HEIGHT), "the wallet height after the hardfork: " << bob.status_text);
  // the application is told the reason
  PW_CHECK(wait_for([&]()
    {
      cs = jdoc(plain_wallet::get_connectivity_status());
      return cs.parsed && cs.flag("incompatible_server");
    }, "incompatible_server in get_connectivity_status"), "get_connectivity_status: " << cs.text);
  PW_CHECK(has_keys(cs, "get_connectivity_status", {"is_online:b", "last_daemon_is_disconnected:b", "incompatible_server:b"}), "");
  PW_CHECK(!cs.flag("is_online") && cs.flag("last_daemon_is_disconnected"), "get_connectivity_status after the hardfork: " << cs.text);

  // 4
  d = s.wallet_rpc(bob.id, "getbalance", "{}");
  PW_CHECK(d.num("error.code") == -1 && d.str("error.message") == "BUSY" && !d.has("result"), "getbalance after the hardfork: " << d.text);
  d = s.wallet_rpc(miner.id, "transfer", s.transfer_params(bob.address, MK_TEST_COINS(100)));
  PW_CHECK(d.num("error.code") == -1 && d.str("error.message") == "BUSY" && c.get_pool_transactions_count() == 0, "transfer after the hardfork: " << d.text);
  jdoc info(plain_wallet::get_wallet_info(bob.id));
  PW_CHECK(info.str("wi.address") == bob.address, "get_wallet_info after the hardfork: " << cut(info.text));
  // it stays so; get_wallet_info has waited for the refresh the wallet may have been in the middle of, so the height is final now
  PW_CHECK(s.update_status(bob), "");
  const int64_t stuck_height = bob.wallet_height;
  PW_CHECK(s.mine_blocks(2), "mining failed");
  PW_CHECK(s.wait_status(bob, is_stuck, "the wallet does not follow the chain"), "");
  PW_CHECK(bob.wallet_height == stuck_height && bob.status == "syncing", "the wallet has moved: " << bob.status_text);
  cs = jdoc(plain_wallet::get_connectivity_status());
  PW_CHECK(cs.flag("incompatible_server"), "get_connectivity_status: " << cs.text);

  return true;
}

//------------------------------------------------------------------------------
// plain_wallet_concurrency
//
// The loops of the application run in threads with no pauses: wallet status, balance, whitelist, history,
// alias requests to the daemon, the list of opened wallets. Meanwhile the main thread sends coins, mines blocks,
// closes a wallet, deletes its file, makes it again, and at the end calls reset with the wallets opened.
// The test passes if nothing hangs, every answer is a JSON or one of the few known texts, and the money is where it has to be.
//------------------------------------------------------------------------------
bool plain_wallet_concurrency::c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events)
{
  pw_session s(c, m_accounts[DAN_ACC_IDX].get_public_address());
  std::string r = s.init();
  PW_CHECK(is_return_code(r, "OK"), "init answered " << r);

  app_wallet miner, bob;
  PW_CHECK(s.restore(m_accounts[MINER_ACC_IDX].get_seed_phrase(""), "miner", PW_PASS, "", miner), "");
  PW_CHECK(s.generate("bob", PW_PASS, bob), "");
  PW_CHECK(s.wait_ready(miner) && s.wait_ready(bob), "");

  struct shared_state
  {
    std::atomic<bool> stop{false};
    std::atomic<uint64_t> calls{0};
    std::atomic<uint64_t> bad_answers{0};
    std::atomic<uint64_t> threads_running{0};
    // ids of the wallets the loops work with; an id may be of a wallet that is closed already
    std::atomic<uint64_t> wallet_ids[2];
    epee::critical_section lock;
    std::string first_bad_answer;
  };
  std::shared_ptr<shared_state> st(new shared_state());
  st->wallet_ids[0] = miner.id;
  st->wallet_ids[1] = bob.id;
  const std::string miner_address = miner.address;

  auto check = [st](const char* what, const std::string& answer)
  {
    ++st->calls;
    if (is_known_answer(answer))
      return;
    ++st->bad_answers;
    CRITICAL_REGION_LOCAL(st->lock);
    if (st->first_bad_answer.empty())
      st->first_bad_answer = std::string(what) + ": " + cut(answer, 500);
  };

  auto loop = [st, check, miner_address](size_t n)
  {
    uint64_t rpc_id = 1000000 * (n + 1);
    auto invoke = [&](uint64_t wallet_id, const char* method, const char* params)
    {
      std::stringstream json;
      json << "{ \"jsonrpc\": \"2.0\", \"id\": " << rpc_id++ << ", \"method\": \"" << method << "\", \"params\": " << params << " }";
      check(method, plain_wallet::invoke(wallet_id, json.str()));
    };
    while (!st->stop)
    {
      const uint64_t wallet_id = st->wallet_ids[n % 2];
      switch (n % 4)
      {
      case 0: // the status loop
        check("get_wallet_status", plain_wallet::get_wallet_status(wallet_id));
        invoke(wallet_id, "getbalance", "{}");
        invoke(wallet_id, "get_recent_txs_and_info2", "{\"order\":\"FROM_END_TO_BEGIN\",\"update_provision_info\":false,\"exclude_mining_txs\":true,\"exclude_unconfirmed\":false,\"offset\":0,\"count\":5}");
        break;
      case 1: // the whitelist loop
        invoke(wallet_id, "assets_whitelist_get", "{}");
        check("get_wallet_info", plain_wallet::get_wallet_info(wallet_id));
        break;
      case 2: // the alias loop and the node status
      {
        std::stringstream request, json;
        request << "{ \"jsonrpc\": \"2.0\", \"id\": " << rpc_id++ << ", \"method\": \"get_alias_by_address\", \"params\": \"" << miner_address << "\" }";
        json << "{ \"uri\": \"/json_rpc\", \"base64_body\": \"" << epee::string_encoding::base64_encode(request.str()) << "\" }";
        check("proxy_to_daemon", plain_wallet::sync_call("proxy_to_daemon", 0, json.str()));
        check("get_connectivity_status", plain_wallet::get_connectivity_status());
        break;
      }
      default: // the list of the wallets
        check("get_opened_wallets", plain_wallet::get_opened_wallets());
        check("get_wallet_files", plain_wallet::get_wallet_files());
        check("get_wallet_status", plain_wallet::get_wallet_status(wallet_id));
        break;
      }
      // the loops are tight, not spinning: the wallets have to get their turn too
      std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    --st->threads_running;
  };

  // every call of the loops would add a line to the log otherwise
  struct log_level_guard
  {
    const int level = epee::log_space::get_set_log_detalisation_level();
    log_level_guard()
    {
      epee::log_space::get_set_log_detalisation_level(true, LOG_LEVEL_0);
    }
    ~log_level_guard()
    {
      epee::log_space::get_set_log_detalisation_level(true, level);
    }
  } log_level_guard_instance;

  const size_t threads_count = 6;
  for (size_t i = 0; i != threads_count; ++i)
  {
    ++st->threads_running;
    std::thread(loop, i).detach();
  }

  // the threads are stopped whatever way this function is left
  struct stopper
  {
    std::shared_ptr<shared_state> st;
    ~stopper()
    {
      st->stop = true;
      const uint64_t started = epee::misc_utils::get_tick_count();
      while (st->threads_running != 0 && epee::misc_utils::get_tick_count() - started < PW_WAIT_TIMEOUT_MS)
        sleep_ms(PW_POLL_INTERVAL_MS);
    }
  } stopper_instance{st};

  bool scenario_ok = false;
  uint64_t bob_expected = 0;
  const uint64_t first_payment_chain_size = c.get_current_blockchain_size();
  do
  {
    bool ok = true;
    for (size_t round = 0; round != 3 && ok; ++round)
    {
      std::string tx_hash;
      ok = ok && s.transfer(miner, bob.address, MK_TEST_COINS(100), tx_hash);
      bob_expected += MK_TEST_COINS(100);
      ok = ok && s.mine_blocks_and_wait(1, {&miner, &bob});

      // bob's wallet is closed while the loops use it, deleted, and made again from its seed
      jdoc info(plain_wallet::get_wallet_info(bob.id));
      const std::string bob_seed = info.str("wi_extended.seed");
      ok = ok && words_count(bob_seed) == 26;
      ok = ok && jdoc(plain_wallet::close_wallet(bob.id)).str("response") == "OK";
      ok = ok && is_return_code(plain_wallet::delete_wallet("bob"), "OK");
      ok = ok && s.mine_blocks(2);
      if (c.get_current_blockchain_size() - first_payment_chain_size >= PW_RESTORE_FROM_SEED_SAFE_DEPTH)
      {
        LOG_ERROR("[plain_wallet test] the first payment is " << c.get_current_blockchain_size() - first_payment_chain_size << " blocks deep, too deep for a wallet that is restored from a seed phrase");
        ok = false;
      }
      ok = ok && s.restore(bob_seed, "bob", PW_PASS, "", bob);
      st->wallet_ids[1] = bob.id;
      ok = ok && s.wait_ready(miner) && s.wait_ready(bob);
      ok = ok && s.check_balance(bob, PW_NATIVE_ASSET_ID, bob_expected, 0, "after the wallet was made again");
    }
    if (!ok)
      break;

    // a long refresh under the load: more than 10 blocks at once
    if (!s.mine_blocks_and_wait(CURRENCY_MINED_MONEY_UNLOCK_WINDOW + 2, {&miner, &bob}))
      break;
    if (!s.check_balance(bob, PW_NATIVE_ASSET_ID, bob_expected, bob_expected, "after the unlock"))
      break;

    // reset closes the wallets under the loops
    if (!is_return_code(plain_wallet::reset(), "OK"))
      break;
    jdoc opened(plain_wallet::get_opened_wallets());
    if (!opened.parsed || opened.count("result") != 0)
      break;
    if (!s.open("bob", PW_PASS, bob))
      break;
    st->wallet_ids[1] = bob.id;
    if (!s.wait_ready(bob) || !s.check_balance(bob, PW_NATIVE_ASSET_ID, bob_expected, bob_expected, "after the reset"))
      break;
    scenario_ok = true;
  } while (false);

  // The loops must have really worked beside the scenario. They get the time they need for it:
  // how many calls fit into the scenario depends on the machine and says nothing about the library.
  const bool loops_worked = !scenario_ok || wait_for([&]() { return st->calls > 100 * threads_count; }, "the loops have made their calls");
  st->stop = true;
  PW_CHECK(wait_for([&]() { return st->threads_running == 0; }, "the loops have stopped"), "a call to the library hangs, threads left: " << st->threads_running);
  LOG_PRINT_L0("[plain_wallet test] calls made by the loops: " << st->calls << ", answers that are not known: " << st->bad_answers);
  PW_CHECK(scenario_ok, "the scenario of the main thread failed");
  PW_CHECK(st->bad_answers == 0, st->bad_answers << " answers are neither a JSON nor a known text, the first one: " << st->first_bad_answer);
  PW_CHECK(loops_worked, "the loops made " << st->calls << " calls only");

  return true;
}
