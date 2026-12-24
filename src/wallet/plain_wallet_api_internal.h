// Copyright (c) 2014-2026 Zano Project
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace epee
{
  namespace net_utils
  {
    namespace http
    {
      struct i_http_client;
    }
  }
}

// Not a part of the application interface (that one is plain_wallet_api.h).
// Entry points for the code that hosts plain_wallet in a process of a different kind, e.g. in tests.
namespace plain_wallet
{
  // Stops and releases the library instance created by init(), wallets are not stored.
  // init() may be called again afterwards.
  void deinit();

  struct host_options
  {
    // Makes the HTTP client for every connection to the daemon. Empty: the regular HTTP(S) client.
    std::function<std::shared_ptr<epee::net_utils::http::i_http_client>()> daemon_http_transport_factory;
    // How often the daemon state is polled, milliseconds. 0: the default one.
    uint64_t daemon_idle_update_time_ms = 0;
    // How long the worker thread of a wallet sleeps between its iterations, milliseconds. 0: the default one.
    uint64_t wallet_worker_idle_time_ms = 0;
    // false: the wallets do not download the public whitelist of assets (WALLET_ASSETS_WHITELIST_URL)
    bool assets_whitelist_download = true;
    // false: init() adds no loggers and leaves the log level and the log channels as they are
    bool init_logs = true;
    // Data directory of the wallets manager (config file, votes config, default log folder). Empty: the default data directory.
    std::string data_dir;
  };

  // Applies to the library instances created by init() after this call.
  void set_host_options(const host_options& options);
}
