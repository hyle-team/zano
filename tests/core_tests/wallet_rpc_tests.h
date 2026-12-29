// Copyright (c) 2014-2018 Zano Project
// Copyright (c) 2014-2018 The Louisdor Project
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#pragma once 
#include "chaingen.h"
#include "wallet_tests_basic.h"


struct wallet_rpc_integrated_address : public wallet_test
{
  wallet_rpc_integrated_address();
  bool generate(std::vector<test_event_entry>& events) const;
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events);
};

struct wallet_rpc_integrated_address_transfer : public wallet_test
{
  wallet_rpc_integrated_address_transfer();
  bool generate(std::vector<test_event_entry>& events) const;
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events);
};

struct wallet_rpc_transfer : public wallet_test
{
  wallet_rpc_transfer();
  bool generate(std::vector<test_event_entry>& events) const;
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events);
};

struct wallet_rpc_alias_tests : public wallet_test
{
  wallet_rpc_alias_tests();
  bool generate(std::vector<test_event_entry>& events) const;
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events);
};


/*
   Tests to make sure api for exchanges didn't change after HF4(Zarcanum)
   testing api: get_recent_txs_and_info, make_integrated_address, 
   getbalance, get_wallet_info, get_transfer_by_txid,
*/
struct wallet_rpc_exchange_suite : public wallet_test
{
  wallet_rpc_exchange_suite();
  bool generate(std::vector<test_event_entry>& events) const;
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events);
protected:
  const std::wstring m_alice_wallet_filename = L"alice-wlt";
  const std::string m_alice_wallet_password = "deterrence";
};

struct wallet_true_rpc_pos_mining : public wallet_test
{
  wallet_true_rpc_pos_mining();
  bool generate(std::vector<test_event_entry>& events) const;
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events);
};


struct wallet_rpc_thirdparty_custody : public wallet_test
{
  wallet_rpc_thirdparty_custody();
  bool generate(std::vector<test_event_entry>& events) const;
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events);
};

struct wallet_rpc_cold_signing : public wallet_test
{
  wallet_rpc_cold_signing();
  bool generate(std::vector<test_event_entry>& events) const;
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events);
  void set_wallet_options(std::shared_ptr<tools::wallet2> w);

  mutable std::wstring m_wallet_filename = L"~coretests.wallet_rpc_cold_signing.file.tmp";
  mutable std::string m_wallet_password = "ballerinacappuccina";
};

struct wallet_rpc_multiple_receivers : public wallet_test
{
  wallet_rpc_multiple_receivers();
  bool generate(std::vector<test_event_entry>& events) const;
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events);
  void set_wallet_options(std::shared_ptr<tools::wallet2> w);
};

struct wallet_rpc_hardfork_verification : public wallet_test
{
  wallet_rpc_hardfork_verification();
  bool generate(std::vector<test_event_entry>& events) const;
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events);
};

struct wallet_rpc_gateway_address : public wallet_test
{
  wallet_rpc_gateway_address();
  bool generate(std::vector<test_event_entry>& events) const;
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events);
};

struct wallet_rpc_gateway_signatures : public wallet_test
{
  wallet_rpc_gateway_signatures();
  bool generate(std::vector<test_event_entry>& events) const;
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events);
};

struct wallet_rpc_gateway_illegal_asset_id : public wallet_test
{
  wallet_rpc_gateway_illegal_asset_id();
  bool generate(std::vector<test_event_entry>& events) const;
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events);
};

struct wallet_rpc_gateway_overspend : public wallet_test
{
  wallet_rpc_gateway_overspend();
  bool generate(std::vector<test_event_entry>& events) const;
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events);
};

struct wallet_rpc_gateway_service_entries : public wallet_test
{
  wallet_rpc_gateway_service_entries();
  bool generate(std::vector<test_event_entry>& events) const;
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events);
};

struct wallet_rpc_gateway_history_after_outgoing : public wallet_test
{
  wallet_rpc_gateway_history_after_outgoing();
  bool generate(std::vector<test_event_entry>& events) const;
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events);
};

struct wallet_rpc_gateway_reorg_spend : public wallet_test
{
  wallet_rpc_gateway_reorg_spend();
  bool generate(std::vector<test_event_entry>& events) const;
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events);
};

struct wallet_rpc_gateway_reorg_receive : public wallet_test
{
  wallet_rpc_gateway_reorg_receive();
  bool generate(std::vector<test_event_entry>& events) const;
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events);
};

struct wallet_rpc_gateway_owner_change_altchain : public wallet_test
{
  wallet_rpc_gateway_owner_change_altchain();
  bool generate(std::vector<test_event_entry>& events) const;
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events);
};

struct wallet_rpc_gateway_limits : public wallet_test
{
  wallet_rpc_gateway_limits();
  bool generate(std::vector<test_event_entry>& events) const;
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events);
};

struct wallet_rpc_gateway_decrypt_op : public wallet_test
{
  wallet_rpc_gateway_decrypt_op();
  bool generate(std::vector<test_event_entry>& events) const;
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events);
};

struct wallet_rpc_gateway_multisig : public wallet_test
{
  wallet_rpc_gateway_multisig();
  bool generate(std::vector<test_event_entry>& events) const;
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events);
};

struct wallet_rpc_and_tx_unlock_time : public wallet_test
{
  wallet_rpc_and_tx_unlock_time();
  bool generate(std::vector<test_event_entry>& events) const;
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events);
};

struct wallet_rpc_sweep_below : public wallet_test
{
  wallet_rpc_sweep_below();
  bool generate(std::vector<test_event_entry>& events) const;
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events);
};

struct wallet_rpc_sweep_below_decoy_limits : public wallet_test
{
  wallet_rpc_sweep_below_decoy_limits();
  bool generate(std::vector<test_event_entry>& events) const;
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events);
};

struct wallet_rpc_zc_transfer_decoy_policy : public wallet_test
{
  wallet_rpc_zc_transfer_decoy_policy();
  bool generate(std::vector<test_event_entry>& events) const;
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events);
};

struct wallet_rpc_sweep_below_wo_native : public wallet_test
{
  wallet_rpc_sweep_below_wo_native();
  bool generate(std::vector<test_event_entry>& events) const;
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events);

  mutable std::wstring m_wallet_filename = L"~coretests.wallet_rpc_sweep_below_wo_native.file.tmp";
  mutable std::string  m_wallet_password = "espresso-doppio";
};

struct wallet_rpc_sweep_below_wo_reservation : public wallet_test
{
  wallet_rpc_sweep_below_wo_reservation();
  bool generate(std::vector<test_event_entry>& events) const;
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events);
};

struct wallet_rpc_sweep_below_double_sweep : public wallet_test
{
  wallet_rpc_sweep_below_double_sweep();
  bool generate(std::vector<test_event_entry>& events) const;
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events);
};

struct wallet_rpc_sweep_below_wo_multi_asset : public wallet_test
{
  wallet_rpc_sweep_below_wo_multi_asset();
  bool generate(std::vector<test_event_entry>& events) const;
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events);
};

struct wallet_rpc_get_outputs_and_utxo_stats : public wallet_test
{
  wallet_rpc_get_outputs_and_utxo_stats();
  bool generate(std::vector<test_event_entry>& events) const;
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events);
};

struct wallet_rpc_sign_message_with_alias : public wallet_test
{
  wallet_rpc_sign_message_with_alias();
  bool generate(std::vector<test_event_entry>& events) const;
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events);
};
