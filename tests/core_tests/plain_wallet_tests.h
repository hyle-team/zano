// Copyright (c) 2014-2026 Zano Project
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#pragma once
#include "chaingen.h"
#include "wallet_tests_basic.h"

// Tests of the plain_wallet interface, the one the mobile wallets are built on.
//
// Every test talks to the library the way the application does:
//   - requests are JSON texts, written as the application writes them;
//   - responses are parsed with a generic JSON parser and checked by key names and JSON types the application reads;
//   - the state of a wallet is followed by polling get_wallet_status, as the application's status loop does.
//
// No network is involved. The library is given an HTTP client that hands each request over to the RPC server
// of the test core as a function call, so both sides still serialize and parse the real requests and responses.

struct plain_wallet_test_base : public wallet_test
{
  plain_wallet_test_base();
  bool generate(std::vector<test_event_entry>& events) const;
  virtual bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events) = 0;
  bool c1_entry(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events);
};

#define DECLARE_PLAIN_WALLET_TEST(test_name)                                                           \
  struct test_name : public plain_wallet_test_base                                                     \
  {                                                                                                    \
    bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events) override; \
  }

// library life cycle, application config, calls that need no wallet
DECLARE_PLAIN_WALLET_TEST(plain_wallet_lifecycle);
// wallet files: generate, open, close, delete, password, export, seed and address helpers
DECLARE_PLAIN_WALLET_TEST(plain_wallet_files);
// restoring a wallet from a seed phrase and the first synchronization
DECLARE_PLAIN_WALLET_TEST(plain_wallet_restore_and_sync);
// an incoming payment followed through the status loop: pool, confirmations, unlock, reorganization, restart
DECLARE_PLAIN_WALLET_TEST(plain_wallet_status_loop);
// history paging
DECLARE_PLAIN_WALLET_TEST(plain_wallet_history_paging);
// sending coins
DECLARE_PLAIN_WALLET_TEST(plain_wallet_transfer);
// assets: deploy, emit, update, burn, whitelist
DECLARE_PLAIN_WALLET_TEST(plain_wallet_assets);
// aliases: register, look up, update
DECLARE_PLAIN_WALLET_TEST(plain_wallet_aliases);
// ionic swaps between two wallets
DECLARE_PLAIN_WALLET_TEST(plain_wallet_ionic_swap);
// requests to the daemon, an unreachable node, switching to another node
DECLARE_PLAIN_WALLET_TEST(plain_wallet_node_connection);
// a daemon that runs a hardfork the wallet does not support
DECLARE_PLAIN_WALLET_TEST(plain_wallet_unsupported_hardfork);
// the application's loops running in parallel with wallet operations
DECLARE_PLAIN_WALLET_TEST(plain_wallet_concurrency);
