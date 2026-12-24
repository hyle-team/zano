// Copyright (c) 2025-2026 Zano Project
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "chaingen.h"
#include "hard_fork_6.h"
#include "wallet/wallet_rpc_server.h"
#include "chaingen_helpers.h"
#include "random_helper.h"
#include "currency_core/crypto_config.h"
#include "wallet/wallet_debug_events_definitions.h"

using namespace currency;

hard_fork_6_intrinsic_payment_id_basic_test::hard_fork_6_intrinsic_payment_id_basic_test()
{
  REGISTER_CALLBACK_METHOD(hard_fork_6_intrinsic_payment_id_basic_test, c1);
  REGISTER_CALLBACK_METHOD(hard_fork_6_intrinsic_payment_id_basic_test, c2);

  m_hardforks.clear();
  m_hardforks.set_hardfork_height(ZANO_HARDFORK_04_ZARCANUM, 1);
  m_hardforks.set_hardfork_height(ZANO_HARDFORK_06, 10);
}

bool hard_fork_6_intrinsic_payment_id_basic_test::generate(std::vector<test_event_entry>& events) const
{
  // Test idea: check basics of legacy payment id + intrinsic payment id combination.

  bool r = false;
  uint64_t ts = test_core_time::get_time();
  m_accounts.resize(TOTAL_ACCS_COUNT);
  account_base& miner_acc = m_accounts[MINER_ACC_IDX]; miner_acc.generate(); miner_acc.set_createtime(ts);
  account_base& alice_acc = m_accounts[ALICE_ACC_IDX]; alice_acc.generate(); alice_acc.set_createtime(ts);
  account_base& bob_acc   = m_accounts[BOB_ACC_IDX];   bob_acc.generate();   bob_acc.set_createtime(ts);
  account_base& carol_acc = m_accounts[CAROL_ACC_IDX]; carol_acc.generate(); carol_acc.set_createtime(ts);
  account_base& dan_acc   = m_accounts[DAN_ACC_IDX];   dan_acc.generate();   dan_acc.set_createtime(ts);

  MAKE_GENESIS_BLOCK(events, blk_0, miner_acc, ts);

  DO_CALLBACK(events, "configure_core"); // default configure_core callback will initialize core runtime config with m_hardforks
  REWIND_BLOCKS_N(events, blk_0r, blk_0, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW + 1);

  DO_CALLBACK_PARAMS(events, "check_hardfork_active", static_cast<size_t>(ZANO_HARDFORK_04_ZARCANUM));

  MAKE_TX(events, tx_0a, miner_acc, alice_acc, MK_TEST_COINS(100), blk_0r);
  MAKE_TX(events, tx_0b, miner_acc, alice_acc, MK_TEST_COINS(100), blk_0r);
  MAKE_NEXT_BLOCK_TX_LIST(events, blk_1, blk_0r, miner_acc, std::list<transaction>({tx_0a, tx_0b}));

  REWIND_BLOCKS_N(events, blk_1r, blk_1, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  // register and asset
  transaction tx_1{};
  asset_descriptor_base adb_0{};
  {
    size_t current_hardfork_id = m_hardforks.get_the_most_recent_hardfork_id_for_height(get_block_height(blk_1r));
    adb_0.total_max_supply = 173;
    adb_0.full_name = "In fact, forget the park!";
    adb_0.ticker = "THEMEPARK";
    adb_0.decimal_point = 0;
    asset_descriptor_operation ado{};
    fill_ado_version_based_onhardfork(ado, current_hardfork_id);
    ado.opt_descriptor = adb_0;
    fill_adb_version_based_onhardfork(*ado.opt_descriptor, current_hardfork_id);
    ado.operation_type = ASSET_DESCRIPTOR_OPERATION_REGISTER;
    if (current_hardfork_id >= ZANO_HARDFORK_05)
      ado.opt_asset_id_salt = 1;
    std::vector<tx_destination_entry> destinations;
    destinations.emplace_back(10, m_accounts[ALICE_ACC_IDX].get_public_address(), null_pkey);
    destinations.emplace_back(10, m_accounts[ALICE_ACC_IDX].get_public_address(), null_pkey);
    r = construct_tx_to_key(m_hardforks, events, tx_1, blk_1r, alice_acc, destinations, TESTS_DEFAULT_FEE, 0, 0, std::vector<attachment_v>({ado}));
    CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key failed");
    // get and store asset id
    r = get_type_in_variant_container(tx_1.extra, ado);
    CHECK_AND_ASSERT_MES(r, false, "get_type_in_variant_container failed");
    r = get_or_calculate_asset_id(ado, nullptr, &m_asset_id);
    CHECK_AND_ASSERT_MES(r, false, "get_or_calculate_asset_id failed");
  }
  ADD_CUSTOM_EVENT(events, tx_1);
  MAKE_NEXT_BLOCK_TX1(events, blk_2, blk_1r, miner_acc, tx_1);

  REWIND_BLOCKS_N(events, blk_2r, blk_2, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  DO_CALLBACK_PARAMS(events, "check_hardfork_active", static_cast<size_t>(ZANO_HARDFORK_06));

  
  //
  // tx_2 : Alice -> Bob; only intrinsic payment ids
  //
  std::vector<tx_destination_entry> destinations;
  destinations.push_back(tx_destination_entry(MK_TEST_COINS(11), bob_acc.get_public_address()));
  destinations.back().payment_id = 0; // effectively payment id is not set
  destinations.push_back(tx_destination_entry(MK_TEST_COINS(11), bob_acc.get_public_address()));
  destinations.back().payment_id = 1;
  destinations.push_back(tx_destination_entry(MK_TEST_COINS(11), bob_acc.get_public_address()));
  destinations.back().payment_id = 2;
  destinations.push_back(tx_destination_entry(MK_TEST_COINS(11), bob_acc.get_public_address()));
  destinations.back().payment_id = 2;
  destinations.push_back(tx_destination_entry(5, bob_acc.get_public_address(), m_asset_id)); // an asset
  destinations.back().payment_id = 2;
  destinations.push_back(tx_destination_entry(1, bob_acc.get_public_address(), m_asset_id)); // an asset
  destinations.back().payment_id = 0; // effectively payment id is not set

  transaction tx_2{};
  r = construct_tx_to_key(m_hardforks, events, tx_2, blk_2r, alice_acc, destinations);
  CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key failed");
  ADD_CUSTOM_EVENT(events, tx_2);
  m_tx_2_id = get_transaction_hash(tx_2);


  //
  // tx_3 : Alice -> Carol; both legacy tx-wide payment id + intrinsig payment ids
  //
  destinations.clear();
  destinations.push_back(tx_destination_entry(MK_TEST_COINS(11), carol_acc.get_public_address()));
  destinations.back().payment_id = 0; // effectively payment id is not set
  destinations.push_back(tx_destination_entry(MK_TEST_COINS(11), carol_acc.get_public_address()));
  destinations.back().payment_id = 1;
  destinations.push_back(tx_destination_entry(MK_TEST_COINS(11), carol_acc.get_public_address()));
  destinations.back().payment_id = 2;
  destinations.push_back(tx_destination_entry(MK_TEST_COINS(11), carol_acc.get_public_address()));
  destinations.back().payment_id = 2;
  destinations.push_back(tx_destination_entry(5, carol_acc.get_public_address(), m_asset_id)); // an asset
  destinations.back().payment_id = 2;
  destinations.push_back(tx_destination_entry(1, carol_acc.get_public_address(), m_asset_id)); // an asset
  destinations.back().payment_id = 0; // effectively payment id is not set

  std::vector<payload_items_v> extra;
  payment_id_t tx_wide_payment_id = "abcdefghi";
  r = set_payment_id_to_tx(extra, tx_wide_payment_id, true);
  CHECK_AND_ASSERT_MES(r, false, "set_payment_id_to_tx failed");

  transaction tx_3{};
  r = construct_tx_to_key(m_hardforks, events, tx_3, blk_2r, alice_acc, destinations, TESTS_DEFAULT_FEE, 0, 0, extra);
  CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key failed");
  ADD_CUSTOM_EVENT(events, tx_3);
  m_tx_3_id = get_transaction_hash(tx_3);

  MAKE_NEXT_BLOCK_TX_LIST(events, blk_3, blk_2r, miner_acc, std::list({ tx_2, tx_3 }));

  REWIND_BLOCKS_N(events, blk_3r, blk_3, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);


  DO_CALLBACK(events, "c1");


  //
  // tx_4 : Carol -> Dan; spending an output with intrinsig payment id, and sending an output with intrinsic payment id as well
  //
  destinations.clear();
  destinations.push_back(tx_destination_entry(5, dan_acc.get_public_address(), m_asset_id));
  destinations.back().payment_id = 137035999;
  transaction tx_4{};
  r = construct_tx_to_key(m_hardforks, events, tx_4, blk_3r, carol_acc, destinations);
  CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key failed");
  ADD_CUSTOM_EVENT(events, tx_4);
  m_tx_4_id = get_transaction_hash(tx_4);

  MAKE_NEXT_BLOCK_TX1(events, blk_4, blk_3r, miner_acc, tx_4);

  REWIND_BLOCKS_N(events, blk_4r, blk_4, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  DO_CALLBACK(events, "c2");

  return true;
}

bool hard_fork_6_intrinsic_payment_id_basic_test::c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry> &events)
{
  bool r = false;
  
  std::shared_ptr<tools::wallet2> bob_wlt = init_playtime_test_wallet(events, c, BOB_ACC_IDX);
  std::shared_ptr<tools::wallet2> carol_wlt = init_playtime_test_wallet(events, c, CAROL_ACC_IDX);
  
  bob_wlt->refresh();
  CHECK_AND_ASSERT_MES(check_balance_via_wallet(*bob_wlt.get(), "Bob", MK_TEST_COINS(44), UINT64_MAX, MK_TEST_COINS(44), 0, 0), false, "");
  CHECK_AND_ASSERT_MES(check_balance_via_wallet(*bob_wlt.get(), "Bob", 6, UINT64_MAX, 6, 0, 0, m_asset_id, 0), false, "");

  std::list<tools::payment_details> payments;
  bob_wlt->get_payments(convert_payment_id(1), payments);
  CHECK_AND_ASSERT_EQ(payments.size(), 1);
  CHECK_AND_ASSERT_EQ(payments.back().m_amount,             MK_TEST_COINS(11));
  CHECK_AND_ASSERT_EQ(payments.back().m_block_height,       34);
  CHECK_AND_ASSERT_EQ(payments.back().m_tx_hash,            m_tx_2_id);
  CHECK_AND_ASSERT_EQ(payments.back().m_unlock_time,        0);
  CHECK_AND_ASSERT_EQ(payments.back().subtransfers.size(),  0);

  payments.clear();
  bob_wlt->get_payments(convert_payment_id(2), payments);
  CHECK_AND_ASSERT_EQ(payments.size(), 1);
  CHECK_AND_ASSERT_EQ(payments.back().m_amount,             MK_TEST_COINS(22));
  CHECK_AND_ASSERT_EQ(payments.back().m_block_height,       34);
  CHECK_AND_ASSERT_EQ(payments.back().m_tx_hash,            m_tx_2_id);
  CHECK_AND_ASSERT_EQ(payments.back().m_unlock_time,        0);
  CHECK_AND_ASSERT_EQ(payments.back().subtransfers.size(),  1);
  CHECK_AND_ASSERT_EQ(payments.back().subtransfers.back().amount,  5);
  CHECK_AND_ASSERT_EQ(payments.back().subtransfers.back().asset_id, m_asset_id);

  tools::transfer_container transfers;
  bob_wlt->get_transfers(transfers);
  CHECK_AND_ASSERT_EQ(transfers.size(),                     6);

  std::vector<tools::wallet_public::wallet_transfer_info> wtis;
  uint64_t total = 0, last_item_index = 0;
  bob_wlt->get_recent_transfers_history(wtis, 0, 100, total, last_item_index, false /*exclude_mining_txs*/, false /*start_form_end*/);
  CHECK_AND_ASSERT_EQ(wtis.size(),                          1);
  CHECK_AND_ASSERT_EQ(wtis.back().height,                   34);
  CHECK_AND_ASSERT_EQ(wtis.back().comment,                  "");
  CHECK_AND_ASSERT_EQ(wtis.back().tx_hash,                  m_tx_2_id);
  CHECK_AND_ASSERT_EQ(wtis.back().fee,                      TX_DEFAULT_FEE);
  CHECK_AND_ASSERT_EQ(wtis.back().is_mining,                false);
  CHECK_AND_ASSERT_EQ(wtis.back().is_mixing,                false);
  CHECK_AND_ASSERT_EQ(wtis.back().is_service,               false);
  CHECK_AND_ASSERT_EQ(wtis.back().tx_type,                  GUI_TX_TYPE_NORMAL);
  CHECK_AND_ASSERT_EQ(wtis.back().unlock_time,              0);
  CHECK_AND_ASSERT_EQ(wtis.back().tx_wide_payment_id,       "");
  CHECK_AND_ASSERT_EQ(wtis.back().subtransfers_by_pid.size(), 3);

  std::unordered_map<std::string, std::unordered_map<crypto::public_key, tools::wallet_public::wallet_sub_transfer_info>> substransfers_grouped_by_pid_aid;
  for (auto& stbp : wtis.back().subtransfers_by_pid)
  {
    for (auto& st : stbp.subtransfers)
    {
      CHECK_AND_ASSERT_EQ(substransfers_grouped_by_pid_aid[stbp.payment_id].count(st.asset_id), 0);
      substransfers_grouped_by_pid_aid[stbp.payment_id][st.asset_id] = st;
    }
  }

  CHECK_AND_ASSERT_EQ(substransfers_grouped_by_pid_aid[convert_payment_id(0)][native_coin_asset_id].amount, MK_TEST_COINS(11));
  CHECK_AND_ASSERT_EQ(substransfers_grouped_by_pid_aid[convert_payment_id(0)][m_asset_id].amount,           1);
  CHECK_AND_ASSERT_EQ(substransfers_grouped_by_pid_aid[convert_payment_id(1)][native_coin_asset_id].amount, MK_TEST_COINS(11));
  CHECK_AND_ASSERT_EQ(substransfers_grouped_by_pid_aid[convert_payment_id(2)][native_coin_asset_id].amount, MK_TEST_COINS(22));
  CHECK_AND_ASSERT_EQ(substransfers_grouped_by_pid_aid[convert_payment_id(2)][m_asset_id].amount,           5);


  // Carol should have the same balances as Bob, but they are split differently into payments
  carol_wlt->refresh();
  CHECK_AND_ASSERT_MES(check_balance_via_wallet(*carol_wlt.get(), "Carol", MK_TEST_COINS(44), UINT64_MAX, MK_TEST_COINS(44), 0, 0), false, "");
  CHECK_AND_ASSERT_MES(check_balance_via_wallet(*carol_wlt.get(), "Carol", 6, UINT64_MAX, 6, 0, 0, m_asset_id, 0), false, "");

  payments.clear();
  carol_wlt->get_payments(convert_payment_id(1), payments);
  CHECK_AND_ASSERT_EQ(payments.size(), 0);

  carol_wlt->get_payments(convert_payment_id(2), payments);
  CHECK_AND_ASSERT_EQ(payments.size(), 0);

  carol_wlt->get_payments("abcdefghi", payments);
  CHECK_AND_ASSERT_EQ(payments.size(), 1);
  CHECK_AND_ASSERT_EQ(payments.back().m_amount,             MK_TEST_COINS(44));
  CHECK_AND_ASSERT_EQ(payments.back().m_block_height,       34);
  CHECK_AND_ASSERT_EQ(payments.back().m_tx_hash,            m_tx_3_id);
  CHECK_AND_ASSERT_EQ(payments.back().m_unlock_time,        0);
  CHECK_AND_ASSERT_EQ(payments.back().subtransfers.size(),  1);
  CHECK_AND_ASSERT_EQ(payments.back().subtransfers.back().amount,  6);
  CHECK_AND_ASSERT_EQ(payments.back().subtransfers.back().asset_id, m_asset_id);

  transfers.clear();
  carol_wlt->get_transfers(transfers);
  CHECK_AND_ASSERT_EQ(transfers.size(),                     6);

  wtis.clear();
  total = 0, last_item_index = 0;
  carol_wlt->get_recent_transfers_history(wtis, 0, 100, total, last_item_index, false /*exclude_mining_txs*/, false /*start_form_end*/);
  CHECK_AND_ASSERT_EQ(wtis.size(),                          1);
  CHECK_AND_ASSERT_EQ(wtis.back().height,                   34);
  CHECK_AND_ASSERT_EQ(wtis.back().comment,                  "");
  CHECK_AND_ASSERT_EQ(wtis.back().tx_hash,                  m_tx_3_id);
  CHECK_AND_ASSERT_EQ(wtis.back().fee,                      TX_DEFAULT_FEE);
  CHECK_AND_ASSERT_EQ(wtis.back().is_mining,                false);
  CHECK_AND_ASSERT_EQ(wtis.back().is_mixing,                false);
  CHECK_AND_ASSERT_EQ(wtis.back().is_service,               false);
  CHECK_AND_ASSERT_EQ(wtis.back().tx_type,                  GUI_TX_TYPE_NORMAL);
  CHECK_AND_ASSERT_EQ(wtis.back().unlock_time,              0);
  CHECK_AND_ASSERT_EQ(wtis.back().tx_wide_payment_id,       "abcdefghi");

  CHECK_AND_ASSERT_EQ(wtis.back().subtransfers_by_pid.size(), 1);

  substransfers_grouped_by_pid_aid.clear();
  for (auto& stbp : wtis.back().subtransfers_by_pid)
  {
    for (auto& st : stbp.subtransfers)
    {
      CHECK_AND_ASSERT_EQ(substransfers_grouped_by_pid_aid[stbp.payment_id].count(st.asset_id), 0);
      substransfers_grouped_by_pid_aid[stbp.payment_id][st.asset_id] = st;
    }
  }

  CHECK_AND_ASSERT_EQ(substransfers_grouped_by_pid_aid["abcdefghi"][native_coin_asset_id].amount, MK_TEST_COINS(44));
  CHECK_AND_ASSERT_EQ(substransfers_grouped_by_pid_aid["abcdefghi"][m_asset_id].amount,           6);
  CHECK_AND_ASSERT_EQ(substransfers_grouped_by_pid_aid.count(convert_payment_id(0)),              0);
  CHECK_AND_ASSERT_EQ(substransfers_grouped_by_pid_aid.count(convert_payment_id(1)),              0);
  CHECK_AND_ASSERT_EQ(substransfers_grouped_by_pid_aid.count(convert_payment_id(2)),              0);
 

  return true;
}

bool hard_fork_6_intrinsic_payment_id_basic_test::c2(currency::core& c, size_t ev_index, const std::vector<test_event_entry> &events)
{
  bool r = false;
  
  std::shared_ptr<tools::wallet2> dan_wlt = init_playtime_test_wallet(events, c, DAN_ACC_IDX);
  

  // check Dan's balance, payments and wti's after receiving tx_4 from Carol
  dan_wlt->refresh();
  CHECK_AND_ASSERT_MES(check_balance_via_wallet(*dan_wlt.get(), "Dan", 0, UINT64_MAX, 0, 0, 0), false, "");
  CHECK_AND_ASSERT_MES(check_balance_via_wallet(*dan_wlt.get(), "Dan", 5, UINT64_MAX, 5, 0, 0, m_asset_id, 0), false, "");

  std::list<tools::payment_details> payments;
  dan_wlt->get_payments(convert_payment_id(137035999), payments);
  CHECK_AND_ASSERT_EQ(payments.size(), 1);
  CHECK_AND_ASSERT_EQ(payments.back().m_amount,             0);
  CHECK_AND_ASSERT_EQ(payments.back().m_block_height,       45);
  CHECK_AND_ASSERT_EQ(payments.back().m_tx_hash,            m_tx_4_id);
  CHECK_AND_ASSERT_EQ(payments.back().m_unlock_time,        0);
  CHECK_AND_ASSERT_EQ(payments.back().subtransfers.size(),  1);
  CHECK_AND_ASSERT_EQ(payments.back().subtransfers.back().amount,  5);
  CHECK_AND_ASSERT_EQ(payments.back().subtransfers.back().asset_id, m_asset_id);

  std::vector<tools::wallet_public::wallet_transfer_info> wtis;
  uint64_t total = 0, last_item_index = 0;
  dan_wlt->get_recent_transfers_history(wtis, 0, 100, total, last_item_index, false /*exclude_mining_txs*/, false /*start_form_end*/);
  CHECK_AND_ASSERT_EQ(wtis.size(),                          1);
  CHECK_AND_ASSERT_EQ(wtis.back().height,                   45);
  CHECK_AND_ASSERT_EQ(wtis.back().comment,                  "");
  CHECK_AND_ASSERT_EQ(wtis.back().tx_hash,                  m_tx_4_id);
  CHECK_AND_ASSERT_EQ(wtis.back().fee,                      TX_DEFAULT_FEE);
  CHECK_AND_ASSERT_EQ(wtis.back().is_mining,                false);
  CHECK_AND_ASSERT_EQ(wtis.back().is_mixing,                false);
  CHECK_AND_ASSERT_EQ(wtis.back().is_service,               false);
  CHECK_AND_ASSERT_EQ(wtis.back().tx_type,                  GUI_TX_TYPE_NORMAL);
  CHECK_AND_ASSERT_EQ(wtis.back().unlock_time,              0);
  CHECK_AND_ASSERT_EQ(wtis.back().tx_wide_payment_id,       "");
  CHECK_AND_ASSERT_EQ(wtis.back().subtransfers_by_pid.size(), 1);

  std::unordered_map<std::string, std::unordered_map<crypto::public_key, tools::wallet_public::wallet_sub_transfer_info>> substransfers_grouped_by_pid_aid;
  auto populate_substransfers_grouped_by_pid_aid = [&]() -> bool {
    for (auto& stbp : wtis.back().subtransfers_by_pid)
    {
      for (auto& st : stbp.subtransfers)
      {
        CHECK_AND_ASSERT_EQ(substransfers_grouped_by_pid_aid[stbp.payment_id].count(st.asset_id), 0);
        substransfers_grouped_by_pid_aid[stbp.payment_id][st.asset_id] = st;
      }
    }
    return true;
  };
  CHECK_AND_ASSERT_TRUE(populate_substransfers_grouped_by_pid_aid());
  CHECK_AND_ASSERT_EQ(substransfers_grouped_by_pid_aid.size(),                                                1);
  CHECK_AND_ASSERT_EQ(substransfers_grouped_by_pid_aid[convert_payment_id(137035999)].size(),                 1);
  CHECK_AND_ASSERT_EQ(substransfers_grouped_by_pid_aid[convert_payment_id(137035999)][m_asset_id].amount,     5);
  CHECK_AND_ASSERT_EQ(substransfers_grouped_by_pid_aid[convert_payment_id(137035999)][m_asset_id].is_income,  true);


  // now check Carol's tx4 transfer to Dan as well, to be sure that intrinsic payment id is correctly handled on sender's side too
  std::shared_ptr<tools::wallet2> carol_wlt = init_playtime_test_wallet(events, c, CAROL_ACC_IDX);
  carol_wlt->refresh();
  wtis.clear();
  carol_wlt->get_recent_transfers_history(wtis, 1, 100, total, last_item_index, false /*exclude_mining_txs*/, false /*start_form_end*/); // requesting 1 of 2 transfers total (we only need tx4)
  CHECK_AND_ASSERT_EQ(wtis.size(), 1); // implicitly make sure there are 2 transfers total (note the offset 1 above)
  CHECK_AND_ASSERT_EQ(wtis.back().height,                   45);
  CHECK_AND_ASSERT_EQ(wtis.back().comment,                  "");
  CHECK_AND_ASSERT_EQ(wtis.back().tx_hash,                  m_tx_4_id); // make sure it's tx4
  CHECK_AND_ASSERT_EQ(wtis.back().fee,                      TX_DEFAULT_FEE);
  CHECK_AND_ASSERT_EQ(wtis.back().is_mining,                false);
  CHECK_AND_ASSERT_EQ(wtis.back().is_mixing,                false);
  CHECK_AND_ASSERT_EQ(wtis.back().is_service,               false);
  CHECK_AND_ASSERT_EQ(wtis.back().tx_type,                  GUI_TX_TYPE_NORMAL);
  CHECK_AND_ASSERT_EQ(wtis.back().unlock_time,              0);
  CHECK_AND_ASSERT_EQ(wtis.back().tx_wide_payment_id,       "");
  CHECK_AND_ASSERT_EQ(wtis.back().subtransfers_by_pid.size(), 1);

  substransfers_grouped_by_pid_aid.clear();
  CHECK_AND_ASSERT_TRUE(populate_substransfers_grouped_by_pid_aid());

  // on sender's side all outgoing subtrasfers have empty payment id by design
  CHECK_AND_ASSERT_EQ(substransfers_grouped_by_pid_aid.size(),                                              1);
  CHECK_AND_ASSERT_EQ(substransfers_grouped_by_pid_aid[convert_payment_id(0)][native_coin_asset_id].amount, TESTS_DEFAULT_FEE);
  CHECK_AND_ASSERT_EQ(substransfers_grouped_by_pid_aid[convert_payment_id(0)][m_asset_id].amount,           5);
  CHECK_AND_ASSERT_EQ(substransfers_grouped_by_pid_aid[convert_payment_id(0)][m_asset_id].is_income,        false);

  return true;
}


//------------------------------------------------------------------------------

hard_fork_6_intrinsic_payment_id_rpc_test::hard_fork_6_intrinsic_payment_id_rpc_test()
{
  //random_state_test_restorer::reset_random(0);
  REGISTER_CALLBACK_METHOD(hard_fork_6_intrinsic_payment_id_rpc_test, c1);

  m_hardforks.clear();
  m_hardforks.set_hardfork_height(ZANO_HARDFORK_04_ZARCANUM, 1);
  m_hardforks.set_hardfork_height(ZANO_HARDFORK_06, 44);
}

bool hard_fork_6_intrinsic_payment_id_rpc_test::generate(std::vector<test_event_entry>& events) const
{
  // Test idea: do various check for wallet and daemon RPC:
  // 1) lagecy tx-wide payment id is deprecated now, should return an error if set (regardless of CLI options);
  // 2) integrated address cannot be created anymore if payment id is longer than 8 bytes, unless --allow-legacy-payment-id-size is set (and => legacy payment id is used);
  // 3) if there is at least one element in destinations with integrated address, having payment id longer than 8 bytes, return an error, unless --allow-legacy-payment-id-size is set;
  // 4) different per-destination intrinsic payment ids can only be used since HF6;

  bool r = false;
  uint64_t ts = test_core_time::get_time();
  m_accounts.resize(TOTAL_ACCS_COUNT);
  account_base& miner_acc = m_accounts[MINER_ACC_IDX]; miner_acc.generate(); miner_acc.set_createtime(ts);
  account_base& alice_acc = m_accounts[ALICE_ACC_IDX]; alice_acc.generate(); alice_acc.set_createtime(ts);
  account_base& bob_acc   = m_accounts[BOB_ACC_IDX];   bob_acc.generate();   bob_acc.set_createtime(ts);
  account_base& carol_acc = m_accounts[CAROL_ACC_IDX]; carol_acc.generate(); carol_acc.set_createtime(ts);

  MAKE_GENESIS_BLOCK(events, blk_0, miner_acc, ts);

  DO_CALLBACK(events, "configure_core"); // default configure_core callback will initialize core runtime config with m_hardforks
  REWIND_BLOCKS_N(events, blk_0r, blk_0, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW + 1);

  DO_CALLBACK_PARAMS(events, "check_hardfork_active", static_cast<size_t>(ZANO_HARDFORK_04_ZARCANUM));

  transaction tx_0{};
  CHECK_AND_ASSERT_SUCCESS(construct_tx_with_many_outputs(m_hardforks, events, blk_0r, miner_acc.get_keys(), alice_acc.get_public_address(), MK_TEST_COINS(201), 10, TESTS_DEFAULT_FEE, tx_0));
  ADD_CUSTOM_EVENT(events, tx_0);
  m_tx_0_id = get_transaction_hash(tx_0);

  MAKE_NEXT_BLOCK_TX_LIST(events, blk_1, blk_0r, miner_acc, std::list<transaction>({tx_0}));

  REWIND_BLOCKS_N(events, blk_1r, blk_1, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  // register and asset (tx_1: Alice to herself)
  transaction tx_1{};
  asset_descriptor_base adb_0{};
  {
    size_t current_hardfork_id = m_hardforks.get_the_most_recent_hardfork_id_for_height(get_block_height(blk_1r));
    adb_0.total_max_supply = 1836;
    adb_0.ticker = "DIPROTON";
    adb_0.full_name = "The strong force could be stronger!";
    adb_0.decimal_point = 0;
    asset_descriptor_operation ado{};
    fill_ado_version_based_onhardfork(ado, current_hardfork_id);
    ado.opt_descriptor = adb_0;
    fill_adb_version_based_onhardfork(*ado.opt_descriptor, current_hardfork_id);
    ado.operation_type = ASSET_DESCRIPTOR_OPERATION_REGISTER;
    if (current_hardfork_id >= ZANO_HARDFORK_05)
      ado.opt_asset_id_salt = 1;
    std::vector<tx_destination_entry> destinations;
    for(size_t i = 0; i < 12; ++i)
      destinations.emplace_back(10, m_accounts[ALICE_ACC_IDX].get_public_address(), null_pkey);
    destinations.emplace_back(MK_TEST_COINS(100), m_accounts[ALICE_ACC_IDX].get_public_address());
    r = construct_tx_to_key(m_hardforks, events, tx_1, blk_1r, alice_acc, destinations, TESTS_DEFAULT_FEE, 0, 0, std::vector<attachment_v>({ado}));
    CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key failed");
    // get and store asset id
    r = get_type_in_variant_container(tx_1.extra, ado);
    CHECK_AND_ASSERT_MES(r, false, "get_type_in_variant_container failed");
    r = get_or_calculate_asset_id(ado, nullptr, &m_asset_id);
    CHECK_AND_ASSERT_MES(r, false, "get_or_calculate_asset_id failed");
  }
  ADD_CUSTOM_EVENT(events, tx_1);
  m_tx_1_id = get_transaction_hash(tx_1);
  MAKE_NEXT_BLOCK_TX1(events, blk_2, blk_1r, miner_acc, tx_1);

  REWIND_BLOCKS_N(events, blk_2r, blk_2, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  DO_CALLBACK(events, "c1");

  return true;
}

bool hard_fork_6_intrinsic_payment_id_rpc_test::c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry> &events)
{
  bool r = false;

  payment_id_t long_legacy_payment_id(CURRENCY_HF6_INTRINSIC_PAYMENT_ID_SIZE + 1, '\0');
  crypto::generate_random_bytes(long_legacy_payment_id.size(), long_legacy_payment_id.data());
  std::string long_legacy_payment_id_hex = epee::string_tools::buff_to_hex_nodelimer(long_legacy_payment_id);
  payment_id_t short_payment_id  = convert_payment_id(1836);
  payment_id_t short_payment_id2 = convert_payment_id(1838);

  //
  // #2 check get_integrated_address
  //
  currency::t_currency_protocol_handler<currency::core> cph(c, nullptr);
  nodetool::node_server<currency::t_currency_protocol_handler<currency::core>> p2p(cph);
  bc_services::bc_offers_service os(nullptr); 
  currency::core_rpc_server core_rpc(c, p2p, os);
  core_rpc.set_ignore_connectivity_status(true);
  boost::program_options::options_description core_desc_options, wallet_desc_options;
  currency::core_rpc_server::init_options(core_desc_options);
  tools::wallet_rpc_server::init_options(wallet_desc_options);
  boost::program_options::variables_map vm_empty, vm_allow_legacy_pid_size_core, vm_allow_legacy_pid_size_wallet;
  const char* const argv_c[] = {"", "--allow-legacy-payment-id-size", "--rpc-bind-port=0"};
  boost::program_options::store(boost::program_options::parse_command_line(sizeof argv_c / sizeof argv_c[0], argv_c, core_desc_options), vm_allow_legacy_pid_size_core);
  const char* const argv_w[] = {"", "--allow-legacy-payment-id-size", "--rpc-bind-port=0"};
  boost::program_options::store(boost::program_options::parse_command_line(sizeof argv_w / sizeof argv_w[0], argv_w, wallet_desc_options), vm_allow_legacy_pid_size_wallet);
  const char* const argv_e[] = {"", "--rpc-bind-port=0"};
  boost::program_options::store(boost::program_options::parse_command_line(sizeof argv_e / sizeof argv_e[0], argv_e, wallet_desc_options), vm_empty);
  
  COMMAND_RPC_GET_INTEGRATED_ADDRESS::request  gia_req{};
  COMMAND_RPC_GET_INTEGRATED_ADDRESS::response gia_res{};
  gia_req.regular_address = m_accounts[MINER_ACC_IDX].get_public_address_str();
  // this payment id should be considered as too long unless CLI option is set
  gia_req.payment_id = long_legacy_payment_id_hex;
  r = invoke_text_json_for_rpc(core_rpc, "get_integrated_address", gia_req, gia_res);
  CHECK_AND_ASSERT_EQ(r, false);
  // re-init RPC server with the CLI option
  r = core_rpc.deinit();
  CHECK_AND_ASSERT_EQ(r, true);
  r = core_rpc.init(vm_allow_legacy_pid_size_core);
  CHECK_AND_ASSERT_EQ(r, true);
  // now it should work fine
  r = invoke_text_json_for_rpc(core_rpc, "get_integrated_address", gia_req, gia_res);
  CHECK_AND_ASSERT_EQ(r, true);


  std::shared_ptr<tools::wallet2> miner_wlt = init_playtime_test_wallet(events, c, MINER_ACC_IDX);
  miner_wlt->refresh();
  tools::wallet_rpc_server miner_wlt_rpc(miner_wlt);

  // verify obtained integrated address
  tools::wallet_public::COMMAND_RPC_SPLIT_INTEGRATED_ADDRESS::request sia_req{};
  sia_req.integrated_address = gia_res.integrated_address;
  tools::wallet_public::COMMAND_RPC_SPLIT_INTEGRATED_ADDRESS::response sia_res{};
  r = invoke_text_json_for_rpc(miner_wlt_rpc, "split_integrated_address", sia_req, sia_res);
  CHECK_AND_ASSERT_EQ(r, true);
  CHECK_AND_ASSERT_EQ(sia_res.standard_address, gia_req.regular_address);
  CHECK_AND_ASSERT_EQ(sia_res.payment_id, gia_req.payment_id);


  std::shared_ptr<tools::wallet2> alice_wlt = init_playtime_test_wallet(events, c, ALICE_ACC_IDX);
  alice_wlt->set_concise_mode(false);
  alice_wlt->refresh();
  tools::wallet_rpc_server alice_wlt_rpc(alice_wlt);
  
  CHECK_AND_ASSERT_SUCCESS(check_balance_via_wallet(*alice_wlt.get(), "Alice", MK_TEST_COINS(200), INVALID_BALANCE_VAL, MK_TEST_COINS(200), 0, 0));
  CHECK_AND_ASSERT_SUCCESS(check_balance_via_wallet(*alice_wlt.get(), "Alice", 120, INVALID_BALANCE_VAL, 120, 0, 0, m_asset_id, 0));

  std::vector<crypto::hash> successfull_txs;

  tools::wallet_public::COMMAND_RPC_TRANSFER::request tr_req{};
  tr_req.comment = "stars continue to operate normally";
  tr_req.payment_id = "1836";
  tr_req.fee = TX_DEFAULT_FEE;
  tr_req.destinations.emplace_back(currency::transfer_destination{MK_TEST_COINS(1), m_accounts[BOB_ACC_IDX].get_public_address_str()});
  tools::wallet_public::COMMAND_RPC_TRANSFER::response tr_resp{};
  CHECK_AND_ASSERT_FAILURE(invoke_text_json_for_rpc(alice_wlt_rpc, "transfer", tr_req, tr_resp));
  // without payment_id it should work
  tr_req.payment_id.clear();
  CHECK_AND_ASSERT_SUCCESS(invoke_text_json_for_rpc(alice_wlt_rpc, "transfer", tr_req, tr_resp));
  successfull_txs.push_back(crypto::parse_tpod_from_hex_string<crypto::hash>(tr_resp.tx_hash)); // 0

  // check any destination cannot has an intrinsic payment id
  tr_req.destinations.emplace_back(currency::transfer_destination{MK_TEST_COINS(2), m_accounts[BOB_ACC_IDX].get_public_address_str()});
  tr_req.destinations.front().payment_id = 137;
  CHECK_AND_ASSERT_FAILURE(invoke_text_json_for_rpc(alice_wlt_rpc, "transfer", tr_req, tr_resp));
  tr_req.destinations.emplace_back(currency::transfer_destination{MK_TEST_COINS(2), m_accounts[BOB_ACC_IDX].get_public_address_str()});
  tr_req.destinations.front().payment_id = 0;
  tr_req.destinations.back().payment_id = 1836;
  CHECK_AND_ASSERT_FAILURE(invoke_text_json_for_rpc(alice_wlt_rpc, "transfer", tr_req, tr_resp));
  tr_req.destinations.back().payment_id = 0;
  // eventually it should go well with no intrinsic pid
  CHECK_AND_ASSERT_SUCCESS(invoke_text_json_for_rpc(alice_wlt_rpc, "transfer", tr_req, tr_resp));
  successfull_txs.push_back(crypto::parse_tpod_from_hex_string<crypto::hash>(tr_resp.tx_hash)); // 1
  
  //
  // checks with no any CLI options for wallet RPC server
  //
  std::string bob_addr = m_accounts[BOB_ACC_IDX].get_public_address_str();
  std::string bob_addr_with_too_long_pid = get_account_address_as_str(m_accounts[BOB_ACC_IDX].get_public_address(), long_legacy_payment_id);
  std::string bob_addr_with_short_pid = get_account_address_as_str(m_accounts[BOB_ACC_IDX].get_public_address(), short_payment_id);
  std::string bob_addr_with_short_pid2 = get_account_address_as_str(m_accounts[BOB_ACC_IDX].get_public_address(), short_payment_id2);
  std::string carol_addr = m_accounts[CAROL_ACC_IDX].get_public_address_str();

  tr_req.destinations.clear();
  tr_req.destinations.emplace_back(currency::transfer_destination{3, bob_addr_with_too_long_pid, m_asset_id});
  CHECK_AND_ASSERT_FAILURE(invoke_text_json_for_rpc(alice_wlt_rpc, "transfer", tr_req, tr_resp));

  tr_req.destinations.clear();
  tr_req.destinations.emplace_back(currency::transfer_destination{3, bob_addr_with_short_pid, m_asset_id});
  tr_req.destinations.emplace_back(currency::transfer_destination{3, bob_addr_with_too_long_pid, m_asset_id});
  CHECK_AND_ASSERT_FAILURE(invoke_text_json_for_rpc(alice_wlt_rpc, "transfer", tr_req, tr_resp));
  
  tr_req.destinations.clear();
  tr_req.destinations.emplace_back(currency::transfer_destination{3, bob_addr_with_short_pid, m_asset_id});
  tr_req.destinations.emplace_back(currency::transfer_destination{3, bob_addr_with_short_pid, m_asset_id});
  CHECK_AND_ASSERT_FAILURE(invoke_text_json_for_rpc(alice_wlt_rpc, "transfer", tr_req, tr_resp));
  
  tr_req.destinations.clear();
  tr_req.destinations.emplace_back(currency::transfer_destination{3, bob_addr, m_asset_id});
  tr_req.destinations.emplace_back(currency::transfer_destination{3, bob_addr_with_short_pid, m_asset_id});
  CHECK_AND_ASSERT_FAILURE(invoke_text_json_for_rpc(alice_wlt_rpc, "transfer", tr_req, tr_resp));

  tr_req.destinations.clear();
  tr_req.destinations.emplace_back(currency::transfer_destination{3, bob_addr_with_short_pid, m_asset_id});
  tr_req.destinations.emplace_back(currency::transfer_destination{3, bob_addr, m_asset_id});
  CHECK_AND_ASSERT_SUCCESS(invoke_text_json_for_rpc(alice_wlt_rpc, "transfer", tr_req, tr_resp));
  successfull_txs.push_back(crypto::parse_tpod_from_hex_string<crypto::hash>(tr_resp.tx_hash)); // 2

  //
  // checks with --allow-legacy-payment-id-size specified
  //
  // re-init Alice's wallet RPC server with the corresponding CLI option
  CHECK_AND_ASSERT_SUCCESS(alice_wlt_rpc.deinit());
  CHECK_AND_ASSERT_SUCCESS(alice_wlt_rpc.init(vm_allow_legacy_pid_size_wallet));

  tr_req.destinations.clear();
  tr_req.destinations.emplace_back(currency::transfer_destination{4, bob_addr_with_too_long_pid, m_asset_id});
  tr_req.destinations.emplace_back(currency::transfer_destination{4, bob_addr_with_short_pid, m_asset_id});
  CHECK_AND_ASSERT_FAILURE(invoke_text_json_for_rpc(alice_wlt_rpc, "transfer", tr_req, tr_resp));

  tr_req.destinations.clear();
  tr_req.destinations.emplace_back(currency::transfer_destination{4, bob_addr_with_short_pid, m_asset_id});
  tr_req.destinations.emplace_back(currency::transfer_destination{4, bob_addr_with_too_long_pid, m_asset_id});
  CHECK_AND_ASSERT_FAILURE(invoke_text_json_for_rpc(alice_wlt_rpc, "transfer", tr_req, tr_resp));
  
  tr_req.destinations.clear();
  tr_req.destinations.emplace_back(currency::transfer_destination{4, bob_addr_with_short_pid, m_asset_id});
  tr_req.destinations.emplace_back(currency::transfer_destination{4, bob_addr_with_short_pid, m_asset_id});
  CHECK_AND_ASSERT_FAILURE(invoke_text_json_for_rpc(alice_wlt_rpc, "transfer", tr_req, tr_resp));
  
  tr_req.destinations.clear();
  tr_req.destinations.emplace_back(currency::transfer_destination{4, bob_addr, m_asset_id});
  tr_req.destinations.emplace_back(currency::transfer_destination{4, bob_addr_with_short_pid, m_asset_id});
  CHECK_AND_ASSERT_FAILURE(invoke_text_json_for_rpc(alice_wlt_rpc, "transfer", tr_req, tr_resp));

  tr_req.destinations.clear();
  tr_req.destinations.emplace_back(currency::transfer_destination{4, bob_addr_with_too_long_pid, m_asset_id});
  tr_req.destinations.emplace_back(currency::transfer_destination{4, bob_addr, m_asset_id});
  CHECK_AND_ASSERT_SUCCESS(invoke_text_json_for_rpc(alice_wlt_rpc, "transfer", tr_req, tr_resp));
  successfull_txs.push_back(crypto::parse_tpod_from_hex_string<crypto::hash>(tr_resp.tx_hash)); // 3


  CHECK_AND_ASSERT_EQ(c.get_pool_transactions_count(), 4);
  mine_next_pow_blocks_in_playtime(m_accounts[MINER_ACC_IDX].get_public_address(), c, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);
  CHECK_AND_ASSERT_EQ(c.get_pool_transactions_count(), 0);

  //
  // activate HF6
  //
  CHECK_AND_ASSERT_FALSE(c.get_blockchain_storage().is_hardfork_active(ZANO_HARDFORK_06));
  mine_next_pow_block_in_playtime(m_accounts[MINER_ACC_IDX].get_public_address(), c);
  CHECK_AND_ASSERT_TRUE(c.get_blockchain_storage().is_hardfork_active(ZANO_HARDFORK_06));

  alice_wlt->refresh();

  // re-init Alice's wallet RPC server
  CHECK_AND_ASSERT_SUCCESS(alice_wlt_rpc.deinit());
  CHECK_AND_ASSERT_SUCCESS(alice_wlt_rpc.init(vm_empty));

  // re-check that payment_id is deprecated after HF6 as well
  tr_req = tools::wallet_public::COMMAND_RPC_TRANSFER::request{};
  tr_req.comment = "stars continue to operate normally";
  tr_req.payment_id = "1836";
  tr_req.fee = TX_DEFAULT_FEE;
  tr_req.destinations.emplace_back(currency::transfer_destination{MK_TEST_COINS(5), m_accounts[BOB_ACC_IDX].get_public_address_str()});
  CHECK_AND_ASSERT_FAILURE(invoke_text_json_for_rpc(alice_wlt_rpc, "transfer", tr_req, tr_resp));
  // without payment_id it should work, as before
  tr_req.payment_id.clear();
  CHECK_AND_ASSERT_SUCCESS(invoke_text_json_for_rpc(alice_wlt_rpc, "transfer", tr_req, tr_resp));
  successfull_txs.push_back(crypto::parse_tpod_from_hex_string<crypto::hash>(tr_resp.tx_hash)); // 4


  // checks without any CLI options specified for wallet RPC
  tr_req.destinations.clear();
  tr_req.destinations.emplace_back(currency::transfer_destination{6, bob_addr_with_too_long_pid, m_asset_id}); // long pid needs CLI option
  CHECK_AND_ASSERT_FAILURE(invoke_text_json_for_rpc(alice_wlt_rpc, "transfer", tr_req, tr_resp));

  tr_req.destinations.clear();
  tr_req.destinations.emplace_back(currency::transfer_destination{6, bob_addr_with_short_pid, m_asset_id});
  tr_req.destinations.emplace_back(currency::transfer_destination{6, bob_addr_with_too_long_pid, m_asset_id});
  CHECK_AND_ASSERT_FAILURE(invoke_text_json_for_rpc(alice_wlt_rpc, "transfer", tr_req, tr_resp));
  
  tr_req.destinations.clear();
  tr_req.destinations.emplace_back(currency::transfer_destination{6, bob_addr_with_short_pid, m_asset_id, 137035999}); // short embedded pid + intrinsic pid, incompatible
  CHECK_AND_ASSERT_FAILURE(invoke_text_json_for_rpc(alice_wlt_rpc, "transfer", tr_req, tr_resp));
  
  tr_req.destinations.clear();
  tr_req.destinations.emplace_back(currency::transfer_destination{6, bob_addr, m_asset_id});
  tr_req.destinations.emplace_back(currency::transfer_destination{6, bob_addr_with_short_pid, m_asset_id});   // integrated address in the second destination -- ok
  CHECK_AND_ASSERT_SUCCESS(invoke_text_json_for_rpc(alice_wlt_rpc, "transfer", tr_req, tr_resp));
  successfull_txs.push_back(crypto::parse_tpod_from_hex_string<crypto::hash>(tr_resp.tx_hash)); // 5

  tr_req.destinations.clear();
  tr_req.destinations.emplace_back(currency::transfer_destination{7, bob_addr_with_short_pid, m_asset_id});
  tr_req.destinations.emplace_back(currency::transfer_destination{7, bob_addr, m_asset_id, 18361836});        // with intrinsic pid specified separately
  CHECK_AND_ASSERT_SUCCESS(invoke_text_json_for_rpc(alice_wlt_rpc, "transfer", tr_req, tr_resp));
  successfull_txs.push_back(crypto::parse_tpod_from_hex_string<crypto::hash>(tr_resp.tx_hash)); // 6

  tr_req.destinations.clear();
  tr_req.destinations.emplace_back(currency::transfer_destination{8, bob_addr_with_short_pid, m_asset_id});
  tr_req.destinations.emplace_back(currency::transfer_destination{8, bob_addr_with_short_pid2, m_asset_id});
  CHECK_AND_ASSERT_SUCCESS(invoke_text_json_for_rpc(alice_wlt_rpc, "transfer", tr_req, tr_resp));
  successfull_txs.push_back(crypto::parse_tpod_from_hex_string<crypto::hash>(tr_resp.tx_hash)); // 7
  

  //
  // checks with --allow-legacy-payment-id-size specified
  //
  // re-init Alice's wallet RPC server with the corresponding CLI option
  CHECK_AND_ASSERT_SUCCESS(alice_wlt_rpc.deinit());
  CHECK_AND_ASSERT_SUCCESS(alice_wlt_rpc.init(vm_allow_legacy_pid_size_wallet));

  tr_req.destinations.clear();
  tr_req.destinations.emplace_back(currency::transfer_destination{8, bob_addr_with_too_long_pid, m_asset_id, 111111}); // long pid is incompatible with intrinsic pid
  CHECK_AND_ASSERT_FAILURE(invoke_text_json_for_rpc(alice_wlt_rpc, "transfer", tr_req, tr_resp));

  tr_req.destinations.clear();
  tr_req.destinations.emplace_back(currency::transfer_destination{8, bob_addr_with_too_long_pid, m_asset_id});
  tr_req.destinations.emplace_back(currency::transfer_destination{8, bob_addr, m_asset_id, 18361836});          // long pid is incompatible with intrinsic pid specified separately
  CHECK_AND_ASSERT_FAILURE(invoke_text_json_for_rpc(alice_wlt_rpc, "transfer", tr_req, tr_resp));

  tr_req.destinations.clear();
  tr_req.destinations.emplace_back(currency::transfer_destination{8, bob_addr, m_asset_id});
  tr_req.destinations.emplace_back(currency::transfer_destination{8, bob_addr_with_too_long_pid, m_asset_id, 137035999}); // long embedded pid + intrinsic pid, incompatible
  CHECK_AND_ASSERT_FAILURE(invoke_text_json_for_rpc(alice_wlt_rpc, "transfer", tr_req, tr_resp));

  tr_req.destinations.clear();
  tr_req.destinations.emplace_back(currency::transfer_destination{8, bob_addr_with_too_long_pid, m_asset_id});
  tr_req.destinations.emplace_back(currency::transfer_destination{8, bob_addr_with_short_pid, m_asset_id});     // long pid is incompatible with intrinsic pid from integrated address
  CHECK_AND_ASSERT_FAILURE(invoke_text_json_for_rpc(alice_wlt_rpc, "transfer", tr_req, tr_resp));

  tr_req.destinations.clear();
  tr_req.destinations.emplace_back(currency::transfer_destination{8, bob_addr_with_short_pid, m_asset_id});     // long pid is incompatible with intrinsic pid from integrated address
  tr_req.destinations.emplace_back(currency::transfer_destination{8, bob_addr_with_too_long_pid, m_asset_id});
  CHECK_AND_ASSERT_FAILURE(invoke_text_json_for_rpc(alice_wlt_rpc, "transfer", tr_req, tr_resp));

  tr_req.destinations.clear();
  tr_req.destinations.emplace_back(currency::transfer_destination{8, bob_addr_with_too_long_pid, m_asset_id});
  tr_req.destinations.emplace_back(currency::transfer_destination{8, bob_addr_with_too_long_pid, m_asset_id});  // long pid is incompatible with intrinsic pid from the first destination
  CHECK_AND_ASSERT_FAILURE(invoke_text_json_for_rpc(alice_wlt_rpc, "transfer", tr_req, tr_resp));

  tr_req.destinations.clear();
  tr_req.destinations.emplace_back(currency::transfer_destination{8, bob_addr_with_too_long_pid, m_asset_id});  // this
  tr_req.destinations.emplace_back(currency::transfer_destination{8, bob_addr, m_asset_id});                    // and this will be received by Bob with the long legacy payment id, because it's one per tx
  tr_req.destinations.emplace_back(currency::transfer_destination{8, carol_addr, m_asset_id});                  // carol should got receive the same payment id
  CHECK_AND_ASSERT_SUCCESS(invoke_text_json_for_rpc(alice_wlt_rpc, "transfer", tr_req, tr_resp));
  successfull_txs.push_back(crypto::parse_tpod_from_hex_string<crypto::hash>(tr_resp.tx_hash)); // 8

  tr_req.destinations.clear();
  tr_req.destinations.emplace_back(currency::transfer_destination{9, bob_addr_with_short_pid, m_asset_id});
  tr_req.destinations.emplace_back(currency::transfer_destination{9, bob_addr_with_short_pid2, m_asset_id});
  tr_req.destinations.emplace_back(currency::transfer_destination{9, bob_addr, m_asset_id, 18361836});
  CHECK_AND_ASSERT_SUCCESS(invoke_text_json_for_rpc(alice_wlt_rpc, "transfer", tr_req, tr_resp));
  successfull_txs.push_back(crypto::parse_tpod_from_hex_string<crypto::hash>(tr_resp.tx_hash)); // 9


  // mine blocks to confirm transactions
  CHECK_AND_ASSERT_EQ(c.get_pool_transactions_count(), 6);
  mine_next_pow_blocks_in_playtime(m_accounts[MINER_ACC_IDX].get_public_address(), c, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);
  CHECK_AND_ASSERT_EQ(c.get_pool_transactions_count(), 0);

  //
  // check what Bob has received
  //
  std::shared_ptr<tools::wallet2> bob_wlt = init_playtime_test_wallet(events, c, BOB_ACC_IDX);
  bob_wlt->refresh();
  LOG_PRINT_L0("Bob's transfers:" << ENDL << bob_wlt->dump_transfers());
  
  // balance
  CHECK_AND_ASSERT_SUCCESS(check_balance_via_wallet(*bob_wlt.get(), "Bob", MK_TEST_COINS(11), INVALID_BALANCE_VAL, MK_TEST_COINS(11), 0, 0));
  CHECK_AND_ASSERT_SUCCESS(check_balance_via_wallet(*bob_wlt.get(), "Bob", 99, INVALID_BALANCE_VAL, 99, 0, 0, m_asset_id, 0));

  // then transfers history (WTIs)
  std::vector<tools::wallet_public::wallet_transfer_info> wtis;
  uint64_t total = 0, last_item_index = 0;
  bob_wlt->get_recent_transfers_history(wtis, 0, 100, total, last_item_index, false /*exclude_mining_txs*/, false /*start_form_end*/);
  CHECK_AND_ASSERT_EQ(wtis.size(), 10);
  CHECK_AND_ASSERT_EQ(successfull_txs.size(), 10);

  std::vector<std::unordered_map<std::string, std::unordered_map<crypto::public_key, tools::wallet_public::wallet_sub_transfer_info>>> wtis_substransfers_grouped_by_pid_aid; // you'd better watch your micro-aggression's, bro!
  std::vector<size_t> bm; // back mapping

  auto populate_wtis_map_and_bm = [&]() -> bool {
    wtis_substransfers_grouped_by_pid_aid.clear();
    wtis_substransfers_grouped_by_pid_aid.resize(wtis.size());
    bm.clear();
    bm.resize(successfull_txs.size());

    for(size_t i = 0; i < successfull_txs.size(); ++i)
    {
      size_t idx = std::find_if(wtis.begin(), wtis.end(), [&](auto& wti){ return wti.tx_hash == successfull_txs[i]; }) - wtis.begin();
      CHECK_AND_ASSERT_EQ(bm[i], 0);
      bm[i] = idx;
      auto& wti = wtis[idx];
      LOG_PRINT_L1("");
      LOG_PRINT_L1("Checking successfull_txs["<< i << "], wtis[" << idx << "]...");
      CHECK_AND_ASSERT_EQ(wti.fee,                      TX_DEFAULT_FEE);
      CHECK_AND_ASSERT_EQ(wti.is_mining,                false);
      CHECK_AND_ASSERT_EQ(wti.is_mixing,                false);
      CHECK_AND_ASSERT_EQ(wti.is_service,               false);
      CHECK_AND_ASSERT_EQ(wti.tx_type,                  GUI_TX_TYPE_NORMAL);
      CHECK_AND_ASSERT_EQ(wti.unlock_time,              0);

      LOG_PRINT_L0(
        ENDL << "  height             " << wti.height <<
        ENDL << "  comment            " << wti.comment <<
        ENDL << "  tx_hash            " << wti.tx_hash <<
        ENDL << "  tx_wide_payment_id " << epee::string_tools::buff_to_hex_nodelimer(wti.tx_wide_payment_id) <<
        ENDL << "  subtransfers sz    " << wti.subtransfers_by_pid.size()
      );

      for (auto& stbp : wti.subtransfers_by_pid)
      {
        for (auto& st : stbp.subtransfers)
        {
          CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][stbp.payment_id].count(st.asset_id), 0);
          wtis_substransfers_grouped_by_pid_aid[idx][stbp.payment_id][st.asset_id] = st;
          LOG_PRINT_L0("    pid=" << epee::string_tools::buff_to_hex_nodelimer(stbp.payment_id) << ", aid=" << st.asset_id << ", " << (st.is_income ? " IN" : "OUT") << ", amount=" << st.amount);
        }
      }
    }
    return true;
  };

  CHECK_AND_ASSERT_SUCCESS(populate_wtis_map_and_bm());

  size_t idx = bm[0];
  CHECK_AND_ASSERT_EQ(wtis[idx].height,                     34);
  CHECK_AND_ASSERT_EQ(wtis[idx].comment,                    tr_req.comment);
  CHECK_AND_ASSERT_EQ(wtis[idx].tx_wide_payment_id,         "");
  CHECK_AND_ASSERT_EQ(wtis[idx].subtransfers_by_pid.size(), 1);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][convert_payment_id(0)][native_coin_asset_id].amount,     MK_TEST_COINS(1));
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][convert_payment_id(0)][native_coin_asset_id].is_income,  true);

  idx = bm[1];
  CHECK_AND_ASSERT_EQ(wtis[idx].height,                     34);
  CHECK_AND_ASSERT_EQ(wtis[idx].comment,                    tr_req.comment);
  CHECK_AND_ASSERT_EQ(wtis[idx].tx_wide_payment_id,         "");
  CHECK_AND_ASSERT_EQ(wtis[idx].subtransfers_by_pid.size(), 1);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][convert_payment_id(0)][native_coin_asset_id].amount,     MK_TEST_COINS(5));
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][convert_payment_id(0)][native_coin_asset_id].is_income,  true);

  idx = bm[2];
  CHECK_AND_ASSERT_EQ(wtis[idx].height,                     34);
  CHECK_AND_ASSERT_EQ(wtis[idx].comment,                    "");
  CHECK_AND_ASSERT_EQ(wtis[idx].tx_wide_payment_id,         short_payment_id);
  CHECK_AND_ASSERT_EQ(wtis[idx].subtransfers_by_pid.size(), 1);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][short_payment_id][m_asset_id].amount,                    6);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][short_payment_id][m_asset_id].is_income,                 true);

  idx = bm[3];
  CHECK_AND_ASSERT_EQ(wtis[idx].height,                     34);
  CHECK_AND_ASSERT_EQ(wtis[idx].comment,                    "");
  CHECK_AND_ASSERT_EQ(wtis[idx].tx_wide_payment_id,         long_legacy_payment_id);
  CHECK_AND_ASSERT_EQ(wtis[idx].subtransfers_by_pid.size(), 1);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][long_legacy_payment_id][m_asset_id].amount,              8);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][long_legacy_payment_id][m_asset_id].is_income,           true);

  idx = bm[4];
  CHECK_AND_ASSERT_EQ(wtis[idx].height,                     45);
  CHECK_AND_ASSERT_EQ(wtis[idx].comment,                    tr_req.comment);
  CHECK_AND_ASSERT_EQ(wtis[idx].tx_wide_payment_id,         "");
  CHECK_AND_ASSERT_EQ(wtis[idx].subtransfers_by_pid.size(), 1);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][convert_payment_id(0)][native_coin_asset_id].amount,     MK_TEST_COINS(5));
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][convert_payment_id(0)][native_coin_asset_id].is_income,  true);

  idx = bm[5];
  CHECK_AND_ASSERT_EQ(wtis[idx].height,                     45);
  CHECK_AND_ASSERT_EQ(wtis[idx].comment,                    tr_req.comment);
  CHECK_AND_ASSERT_EQ(wtis[idx].tx_wide_payment_id,         "");
  CHECK_AND_ASSERT_EQ(wtis[idx].subtransfers_by_pid.size(), 2);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][convert_payment_id(0)][m_asset_id].amount,               6);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][convert_payment_id(0)][m_asset_id].is_income,            true);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][short_payment_id][m_asset_id].amount,                    6);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][short_payment_id][m_asset_id].is_income,                 true);

  idx = bm[6];
  CHECK_AND_ASSERT_EQ(wtis[idx].height,                     45);
  CHECK_AND_ASSERT_EQ(wtis[idx].comment,                    tr_req.comment);
  CHECK_AND_ASSERT_EQ(wtis[idx].tx_wide_payment_id,         "");
  CHECK_AND_ASSERT_EQ(wtis[idx].subtransfers_by_pid.size(), 2);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][short_payment_id][m_asset_id].amount,                    7);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][short_payment_id][m_asset_id].is_income,                 true);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][convert_payment_id(18361836)][m_asset_id].amount,        7);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][convert_payment_id(18361836)][m_asset_id].is_income,     true);

  idx = bm[7];
  CHECK_AND_ASSERT_EQ(wtis[idx].height,                     45);
  CHECK_AND_ASSERT_EQ(wtis[idx].comment,                    tr_req.comment);
  CHECK_AND_ASSERT_EQ(wtis[idx].tx_wide_payment_id,         "");
  CHECK_AND_ASSERT_EQ(wtis[idx].subtransfers_by_pid.size(), 2);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][short_payment_id][m_asset_id].amount,                    8);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][short_payment_id][m_asset_id].is_income,                 true);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][short_payment_id2][m_asset_id].amount,                   8);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][short_payment_id2][m_asset_id].is_income,                true);

  idx = bm[8];
  CHECK_AND_ASSERT_EQ(wtis[idx].height,                     45);
  CHECK_AND_ASSERT_EQ(wtis[idx].comment,                    tr_req.comment);
  CHECK_AND_ASSERT_EQ(wtis[idx].tx_wide_payment_id,         long_legacy_payment_id);
  CHECK_AND_ASSERT_EQ(wtis[idx].subtransfers_by_pid.size(), 1);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][long_legacy_payment_id][m_asset_id].amount,              16);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][long_legacy_payment_id][m_asset_id].is_income,           true);

  idx = bm[9];
  CHECK_AND_ASSERT_EQ(wtis[idx].height,                     45);
  CHECK_AND_ASSERT_EQ(wtis[idx].comment,                    tr_req.comment);
  CHECK_AND_ASSERT_EQ(wtis[idx].tx_wide_payment_id,         "");
  CHECK_AND_ASSERT_EQ(wtis[idx].subtransfers_by_pid.size(), 3);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][short_payment_id][m_asset_id].amount,                    9);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][short_payment_id][m_asset_id].is_income,                 true);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][short_payment_id2][m_asset_id].amount,                   9);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][short_payment_id2][m_asset_id].is_income,                true);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][convert_payment_id(18361836)][m_asset_id].amount,        9);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][convert_payment_id(18361836)][m_asset_id].is_income,     true);


  // Carol should receive one output
  std::shared_ptr<tools::wallet2> carol_wlt = init_playtime_test_wallet(events, c, CAROL_ACC_IDX);
  carol_wlt->refresh();
  LOG_PRINT_L0("Carol's transfers:" << ENDL << carol_wlt->dump_transfers());
  
  // balance
  CHECK_AND_ASSERT_SUCCESS(check_balance_via_wallet(*carol_wlt.get(), "Carol", 0, INVALID_BALANCE_VAL, 0, 0, 0));
  CHECK_AND_ASSERT_SUCCESS(check_balance_via_wallet(*carol_wlt.get(), "Carol", 8, INVALID_BALANCE_VAL, 8, 0, 0, m_asset_id, 0));

  wtis.clear();
  total = 0, last_item_index = 0;
  carol_wlt->get_recent_transfers_history(wtis, 0, 100, total, last_item_index, false /*exclude_mining_txs*/, false /*start_form_end*/);
  CHECK_AND_ASSERT_EQ(wtis.size(), 1);
  auto& wti = wtis.back();
  CHECK_AND_ASSERT_EQ(wti.fee,                      TX_DEFAULT_FEE);
  CHECK_AND_ASSERT_EQ(wti.is_mining,                false);
  CHECK_AND_ASSERT_EQ(wti.is_mixing,                false);
  CHECK_AND_ASSERT_EQ(wti.is_service,               false);
  CHECK_AND_ASSERT_EQ(wti.tx_type,                  GUI_TX_TYPE_NORMAL);
  CHECK_AND_ASSERT_EQ(wti.unlock_time,              0);
  
  CHECK_AND_ASSERT_EQ(wti.tx_wide_payment_id.size(), long_legacy_payment_id.size());
  CHECK_AND_ASSERT_NEQ(wti.tx_wide_payment_id,      long_legacy_payment_id); // Carol receives garbish payment id of the same size
  CHECK_AND_ASSERT_EQ(wti.comment.size(),           tr_req.comment.size());
  CHECK_AND_ASSERT_NEQ(wti.comment,                 tr_req.comment); // Carol receives garbish comment of the same size

  CHECK_AND_ASSERT_EQ(wti.employed_entries.receive.size(),                          1);
  CHECK_AND_ASSERT_EQ(wti.employed_entries.spent.size(),                            0);
  CHECK_AND_ASSERT_EQ(wti.employed_entries.receive.back().amount,                   8);
  CHECK_AND_ASSERT_EQ(wti.employed_entries.receive.back().asset_id,                 m_asset_id);
  CHECK_AND_ASSERT_EQ(wti.subtransfers_by_pid.size(),                               1);
  CHECK_AND_ASSERT_EQ(wti.subtransfers_by_pid.back().payment_id.size(),             long_legacy_payment_id.size());
  CHECK_AND_ASSERT_NEQ(wti.subtransfers_by_pid.back().payment_id,                   long_legacy_payment_id); // Carol receives garbish payment id of the same size
  CHECK_AND_ASSERT_EQ(wti.subtransfers_by_pid.back().subtransfers.size(),           1);
  CHECK_AND_ASSERT_EQ(wti.subtransfers_by_pid.back().subtransfers.back().amount,    8);
  CHECK_AND_ASSERT_EQ(wti.subtransfers_by_pid.back().subtransfers.back().asset_id,  m_asset_id);
  CHECK_AND_ASSERT_EQ(wti.subtransfers_by_pid.back().subtransfers.back().is_income, true);

  //
  // Final: check Alice's WTIs on fresh new wallet (she is always a sender)
  //

  std::shared_ptr<tools::wallet2> alice_wlt2 = init_playtime_test_wallet(events, c, ALICE_ACC_IDX);
  alice_wlt2->set_concise_mode(false);
  alice_wlt2->refresh();
  wtis.clear();
  total = 0, last_item_index = 0;
  alice_wlt2->get_recent_transfers_history(wtis, 0, 100, total, last_item_index, false /*exclude_mining_txs*/, false /*start_form_end*/);
  CHECK_AND_ASSERT_EQ(wtis.size(),                          12);

  CHECK_AND_ASSERT_SUCCESS(populate_wtis_map_and_bm());

  idx = bm[0];
  CHECK_AND_ASSERT_EQ(wtis[idx].height,                     34);
  CHECK_AND_ASSERT_EQ(wtis[idx].comment,                    tr_req.comment);
  CHECK_AND_ASSERT_EQ(wtis[idx].tx_wide_payment_id,         "");
  CHECK_AND_ASSERT_EQ(wtis[idx].subtransfers_by_pid.size(), 1);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][convert_payment_id(0)][native_coin_asset_id].amount,     MK_TEST_COINS(2));
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][convert_payment_id(0)][native_coin_asset_id].is_income,  false);

  idx = bm[1];
  CHECK_AND_ASSERT_EQ(wtis[idx].height,                     34);
  CHECK_AND_ASSERT_EQ(wtis[idx].comment,                    tr_req.comment);
  CHECK_AND_ASSERT_EQ(wtis[idx].tx_wide_payment_id,         "");
  CHECK_AND_ASSERT_EQ(wtis[idx].subtransfers_by_pid.size(), 1);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][convert_payment_id(0)][native_coin_asset_id].amount,     MK_TEST_COINS(6));
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][convert_payment_id(0)][native_coin_asset_id].is_income,  false);

  idx = bm[2];
  CHECK_AND_ASSERT_EQ(wtis[idx].height,                     34);
  CHECK_AND_ASSERT_EQ(wtis[idx].comment,                    "");
  CHECK_AND_ASSERT_EQ(wtis[idx].tx_wide_payment_id,         short_payment_id);
  CHECK_AND_ASSERT_EQ(wtis[idx].subtransfers_by_pid.size(), 1);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][short_payment_id][native_coin_asset_id].amount,          MK_TEST_COINS(1));
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][short_payment_id][native_coin_asset_id].is_income,       false);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][short_payment_id][m_asset_id].amount,                    6);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][short_payment_id][m_asset_id].is_income,                 false);

  idx = bm[3];
  CHECK_AND_ASSERT_EQ(wtis[idx].height,                     34);
  CHECK_AND_ASSERT_EQ(wtis[idx].comment,                    "");
  CHECK_AND_ASSERT_EQ(wtis[idx].tx_wide_payment_id,         long_legacy_payment_id);
  CHECK_AND_ASSERT_EQ(wtis[idx].subtransfers_by_pid.size(), 1);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][long_legacy_payment_id][native_coin_asset_id].amount,    MK_TEST_COINS(1));
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][long_legacy_payment_id][native_coin_asset_id].is_income, false);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][long_legacy_payment_id][m_asset_id].amount,              8);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][long_legacy_payment_id][m_asset_id].is_income,           false);

  idx = bm[4];
  CHECK_AND_ASSERT_EQ(wtis[idx].height,                     45);
  CHECK_AND_ASSERT_EQ(wtis[idx].comment,                    tr_req.comment);
  CHECK_AND_ASSERT_EQ(wtis[idx].tx_wide_payment_id,         "");
  CHECK_AND_ASSERT_EQ(wtis[idx].subtransfers_by_pid.size(), 1);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][convert_payment_id(0)][native_coin_asset_id].amount,     MK_TEST_COINS(6));
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][convert_payment_id(0)][native_coin_asset_id].is_income,  false);

  idx = bm[5];
  CHECK_AND_ASSERT_EQ(wtis[idx].height,                     45);
  CHECK_AND_ASSERT_EQ(wtis[idx].comment,                    tr_req.comment);
  CHECK_AND_ASSERT_EQ(wtis[idx].tx_wide_payment_id,         "");
  CHECK_AND_ASSERT_EQ(wtis[idx].subtransfers_by_pid.size(), 1);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][convert_payment_id(0)][native_coin_asset_id].amount,     MK_TEST_COINS(1));
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][convert_payment_id(0)][native_coin_asset_id].is_income,  false);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][convert_payment_id(0)][m_asset_id].amount,               12);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][convert_payment_id(0)][m_asset_id].is_income,            false);

  idx = bm[6];
  CHECK_AND_ASSERT_EQ(wtis[idx].height,                     45);
  CHECK_AND_ASSERT_EQ(wtis[idx].comment,                    tr_req.comment);
  CHECK_AND_ASSERT_EQ(wtis[idx].tx_wide_payment_id,         "");
  CHECK_AND_ASSERT_EQ(wtis[idx].subtransfers_by_pid.size(), 1);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][convert_payment_id(0)][native_coin_asset_id].amount,     MK_TEST_COINS(1));
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][convert_payment_id(0)][native_coin_asset_id].is_income,  false);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][convert_payment_id(0)][m_asset_id].amount,               14);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][convert_payment_id(0)][m_asset_id].is_income,            false);

  idx = bm[7];
  CHECK_AND_ASSERT_EQ(wtis[idx].height,                     45);
  CHECK_AND_ASSERT_EQ(wtis[idx].comment,                    tr_req.comment);
  CHECK_AND_ASSERT_EQ(wtis[idx].tx_wide_payment_id,         "");
  CHECK_AND_ASSERT_EQ(wtis[idx].subtransfers_by_pid.size(), 1);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][convert_payment_id(0)][native_coin_asset_id].amount,     MK_TEST_COINS(1));
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][convert_payment_id(0)][native_coin_asset_id].is_income,  false);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][convert_payment_id(0)][m_asset_id].amount,               16);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][convert_payment_id(0)][m_asset_id].is_income,            false);

  idx = bm[8];
  CHECK_AND_ASSERT_EQ(wtis[idx].height,                     45);
  CHECK_AND_ASSERT_EQ(wtis[idx].comment,                    tr_req.comment);
  CHECK_AND_ASSERT_EQ(wtis[idx].tx_wide_payment_id,         long_legacy_payment_id);
  CHECK_AND_ASSERT_EQ(wtis[idx].subtransfers_by_pid.size(), 1);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][long_legacy_payment_id][native_coin_asset_id].amount,    MK_TEST_COINS(1));
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][long_legacy_payment_id][native_coin_asset_id].is_income, false);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][long_legacy_payment_id][m_asset_id].amount,              24);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][long_legacy_payment_id][m_asset_id].is_income,           false);

  idx = bm[9];
  CHECK_AND_ASSERT_EQ(wtis[idx].height,                     45);
  CHECK_AND_ASSERT_EQ(wtis[idx].comment,                    tr_req.comment);
  CHECK_AND_ASSERT_EQ(wtis[idx].tx_wide_payment_id,         "");
  CHECK_AND_ASSERT_EQ(wtis[idx].subtransfers_by_pid.size(), 1);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][convert_payment_id(0)][native_coin_asset_id].amount,     MK_TEST_COINS(1));
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][convert_payment_id(0)][native_coin_asset_id].is_income,  false);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][convert_payment_id(0)][m_asset_id].amount,               27);
  CHECK_AND_ASSERT_EQ(wtis_substransfers_grouped_by_pid_aid[idx][convert_payment_id(0)][m_asset_id].is_income,            false);

  // tx_0
  idx = std::find_if(wtis.begin(), wtis.end(), [&](auto& wti){ return wti.tx_hash == m_tx_0_id; }) - wtis.begin();
  CHECK_AND_ASSERT_EQ(wtis[idx].height,                     12);
  CHECK_AND_ASSERT_EQ(wtis[idx].comment,                    "");
  CHECK_AND_ASSERT_EQ(wtis[idx].tx_wide_payment_id,         "");
  CHECK_AND_ASSERT_EQ(wtis[idx].subtransfers_by_pid.size(), 1);
  CHECK_AND_ASSERT_EQ(wtis[idx].subtransfers_by_pid.back().payment_id,                                                    "");
  CHECK_AND_ASSERT_EQ(wtis[idx].subtransfers_by_pid.back().subtransfers.size(),                                           1);
  CHECK_AND_ASSERT_EQ(wtis[idx].subtransfers_by_pid.back().subtransfers.back().amount,                                    MK_TEST_COINS(201));
  CHECK_AND_ASSERT_EQ(wtis[idx].subtransfers_by_pid.back().subtransfers.back().asset_id,                                  native_coin_asset_id);
  CHECK_AND_ASSERT_EQ(wtis[idx].subtransfers_by_pid.back().subtransfers.back().is_income,                                 true);

  // tx_1
  idx = std::find_if(wtis.begin(), wtis.end(), [&](auto& wti){ return wti.tx_hash == m_tx_1_id; }) - wtis.begin();
  CHECK_AND_ASSERT_EQ(wtis[idx].height,                     23);
  CHECK_AND_ASSERT_EQ(wtis[idx].comment,                    "");
  CHECK_AND_ASSERT_EQ(wtis[idx].tx_wide_payment_id,         "");
  CHECK_AND_ASSERT_EQ(wtis[idx].subtransfers_by_pid.size(), 1);
  CHECK_AND_ASSERT_EQ(wtis[idx].subtransfers_by_pid.back().payment_id,                                                    "");
  CHECK_AND_ASSERT_EQ(wtis[idx].subtransfers_by_pid.back().subtransfers.size(),                                           2);
  const auto& st_container = wtis[idx].subtransfers_by_pid.back().subtransfers;
  size_t jdx = std::find_if(st_container.begin(), st_container.end(), [&](auto& st){ return st.asset_id == native_coin_asset_id; }) - st_container.begin();
  CHECK_AND_ASSERT_EQ(wtis[idx].subtransfers_by_pid.back().subtransfers[jdx].amount,                                      MK_TEST_COINS(1));
  CHECK_AND_ASSERT_EQ(wtis[idx].subtransfers_by_pid.back().subtransfers[jdx].asset_id,                                    native_coin_asset_id);
  CHECK_AND_ASSERT_EQ(wtis[idx].subtransfers_by_pid.back().subtransfers[jdx].is_income,                                   false);
  CHECK_AND_ASSERT_EQ(wtis[idx].subtransfers_by_pid.back().subtransfers[1-jdx].amount,                                    120);
  CHECK_AND_ASSERT_EQ(wtis[idx].subtransfers_by_pid.back().subtransfers[1-jdx].asset_id,                                  m_asset_id);
  CHECK_AND_ASSERT_EQ(wtis[idx].subtransfers_by_pid.back().subtransfers[1-jdx].is_income,                                 true);

  //
  // Check recipients (remote_addresses) recorded for each of Alice's outgoing txs.
  // This has to be read from the very wallet that sent them (recipient addresses can't be
  // recovered from a fresh re-sync). Expectations: an integrated address is reconstructed as it
  // was given, identical recipients are collapsed into one, a tx-wide (legacy) payment id is
  // applied to every recipient, and intrinsic per-destination payment ids are kept individually.
  //
  alice_wlt->refresh();

  std::vector<tools::wallet_public::wallet_transfer_info> alice_wtis;
  total = 0, last_item_index = 0;
  alice_wlt->get_recent_transfers_history(alice_wtis, 0, 100, total, last_item_index, false /*exclude_mining_txs*/, false /*start_form_end*/);

  std::string bob_addr_with_intrinsic_pid  = get_account_address_as_str(m_accounts[BOB_ACC_IDX].get_public_address(),   convert_payment_id(18361836));
  std::string carol_addr_with_too_long_pid = get_account_address_as_str(m_accounts[CAROL_ACC_IDX].get_public_address(), long_legacy_payment_id);

  auto check_remote_addresses = [&](const crypto::hash& h, std::vector<std::string> expected) -> bool
  {
    auto it = std::find_if(alice_wtis.begin(), alice_wtis.end(), [&](auto& t){ return t.tx_hash == h; });
    CHECK_AND_ASSERT_MES(it != alice_wtis.end(), false, "outgoing tx " << h << " not found in Alice's history");
    std::vector<std::string> got = it->remote_addresses;
    std::sort(got.begin(), got.end());
    std::sort(expected.begin(), expected.end());
    CHECK_AND_ASSERT_MES(got == expected, false, "remote_addresses mismatch for outgoing tx " << h << " (got " << got.size() << ", expected " << expected.size() << ")");
    return true;
  };

  CHECK_AND_ASSERT_TRUE(check_remote_addresses(successfull_txs[0], { bob_addr }));
  CHECK_AND_ASSERT_TRUE(check_remote_addresses(successfull_txs[1], { bob_addr }));                                                    // identical recipients collapsed
  CHECK_AND_ASSERT_TRUE(check_remote_addresses(successfull_txs[2], { bob_addr_with_short_pid }));                                     // pre-HF6: tx-wide pid applied to both, collapsed
  CHECK_AND_ASSERT_TRUE(check_remote_addresses(successfull_txs[3], { bob_addr_with_too_long_pid }));                                  // pre-HF6: legacy tx-wide pid applied to both, collapsed
  CHECK_AND_ASSERT_TRUE(check_remote_addresses(successfull_txs[4], { bob_addr }));
  CHECK_AND_ASSERT_TRUE(check_remote_addresses(successfull_txs[5], { bob_addr, bob_addr_with_short_pid }));
  CHECK_AND_ASSERT_TRUE(check_remote_addresses(successfull_txs[6], { bob_addr_with_short_pid, bob_addr_with_intrinsic_pid }));
  CHECK_AND_ASSERT_TRUE(check_remote_addresses(successfull_txs[7], { bob_addr_with_short_pid, bob_addr_with_short_pid2 }));           // distinct intrinsic pids kept
  CHECK_AND_ASSERT_TRUE(check_remote_addresses(successfull_txs[8], { bob_addr_with_too_long_pid, carol_addr_with_too_long_pid }));    // legacy tx-wide pid applied to every recipient
  CHECK_AND_ASSERT_TRUE(check_remote_addresses(successfull_txs[9], { bob_addr_with_short_pid, bob_addr_with_short_pid2, bob_addr_with_intrinsic_pid }));

  return true;
}

//------------------------------------------------------------------------------

hard_fork_6_full_gw_tx_test::hard_fork_6_full_gw_tx_test()
{
  REGISTER_CALLBACK_METHOD(hard_fork_6_full_gw_tx_test, c1);
  REGISTER_CALLBACK_METHOD(hard_fork_6_full_gw_tx_test, c2);

  m_hardforks.clear();
  m_hardforks.set_hardfork_height(ZANO_HARDFORK_04_ZARCANUM, 12);
  m_hardforks.set_hardfork_height(ZANO_HARDFORK_06, 12);
}

bool hard_fork_6_full_gw_tx_test::generate(std::vector<test_event_entry>& events) const
{
  // Test idea: generate complex (the most complex I can imagine) transaction incorparating all combination of ZC-, GW- and bare- input/outputs and an asset operation
  // to test various cases in HF6-ver of balance- and asp- proof.

  bool r = false;
  uint64_t ts = test_core_time::get_time();
  m_accounts.resize(TOTAL_ACCS_COUNT);
  account_base& miner_acc = m_accounts[MINER_ACC_IDX]; miner_acc.generate(); miner_acc.set_createtime(ts);
  account_base& alice_acc = m_accounts[ALICE_ACC_IDX]; alice_acc.generate(); alice_acc.set_createtime(ts);
  account_base& bob_acc   = m_accounts[BOB_ACC_IDX];   bob_acc.generate();   bob_acc.set_createtime(ts);
  account_base& carol_acc = m_accounts[CAROL_ACC_IDX]; carol_acc.generate(); carol_acc.set_createtime(ts);

  MAKE_GENESIS_BLOCK(events, blk_0, miner_acc, ts);

  DO_CALLBACK(events, "configure_core"); // default configure_core callback will initialize core runtime config with m_hardforks
  REWIND_BLOCKS_N(events, blk_0r, blk_0, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW + 1);

  LOG_PRINT_L0("blk_0r height: " << get_block_height(blk_0r));
  DO_CALLBACK_PARAMS(events, "check_hardfork_inactive", static_cast<size_t>(ZANO_HARDFORK_04_ZARCANUM));

  // tx_0a: small bare native outputs to Carol
  transaction tx_0a{};
  CHECK_AND_ASSERT_SUCCESS(construct_tx_with_many_outputs(m_hardforks, events, blk_0r, miner_acc.get_keys(), carol_acc.get_public_address(), TESTS_DEFAULT_FEE * 21, 4, TESTS_DEFAULT_FEE, tx_0a));
  ADD_CUSTOM_EVENT(events, tx_0a);
  
  MAKE_NEXT_BLOCK_TX1(events, blk_1, blk_0r, miner_acc, tx_0a);
  
  LOG_PRINT_L0("blk_1 height: " << get_block_height(blk_1));
  DO_CALLBACK_PARAMS(events, "check_hardfork_active", static_cast<size_t>(ZANO_HARDFORK_04_ZARCANUM));

  MAKE_NEXT_BLOCK(events, blk_1bis, blk_1, miner_acc);

  // tx_0b: small ZC outputs to Alice (an amount of fee each to cover fees for)
  transaction tx_0b{};
  CHECK_AND_ASSERT_SUCCESS(construct_tx_with_many_outputs(m_hardforks, events, blk_1bis, miner_acc.get_keys(), alice_acc.get_public_address(), MK_TEST_COINS(301), 10, TESTS_DEFAULT_FEE, tx_0b));
  ADD_CUSTOM_EVENT(events, tx_0b);

  MAKE_NEXT_BLOCK_TX1(events, blk_2, blk_1bis, miner_acc, tx_0b);

  REWIND_BLOCKS_N(events, blk_2r, blk_2, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  // register two assets (tx_1: Alice to herself, tx_2: miner to Alice)
  size_t current_hardfork_id = m_hardforks.get_the_most_recent_hardfork_id_for_height(get_block_height(blk_2r));
  std::vector<tx_destination_entry> destinations;
  transaction tx_1{}, tx_2;
  asset_descriptor_base adb{};
  {
    // register asset 1
    adb.total_max_supply = 1000;
    adb.ticker = "GLUT2";
    adb.full_name = "mr transporter";
    asset_descriptor_operation ado{};
    fill_ado_version_based_onhardfork(ado, current_hardfork_id);
    ado.opt_descriptor = adb;
    fill_adb_version_based_onhardfork(*ado.opt_descriptor, current_hardfork_id);
    ado.operation_type = ASSET_DESCRIPTOR_OPERATION_REGISTER;
    for(size_t i = 0; i < 12; ++i)
      destinations.emplace_back(10, m_accounts[ALICE_ACC_IDX].get_public_address(), null_pkey);
    destinations.emplace_back(MK_TEST_COINS(100), m_accounts[ALICE_ACC_IDX].get_public_address());
    r = construct_tx_to_key(m_hardforks, events, tx_1, blk_2r, alice_acc, destinations, TESTS_DEFAULT_FEE, 0, 0, std::vector<attachment_v>({ado}));
    CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key failed");
    CHECK_AND_ASSERT_TRUE(get_type_in_variant_container(tx_1.extra, ado));
    CHECK_AND_ASSERT_TRUE(get_or_calculate_asset_id(ado, nullptr, &m_asset1_id));
    ADD_CUSTOM_EVENT(events, tx_1);

    // register asset 2 (reusing the same structs)
    adb.ticker = "GLUT4";
    ado.opt_descriptor = adb;
    destinations.clear();
    for(size_t i = 0; i < 5; ++i)
      destinations.emplace_back(2, m_accounts[ALICE_ACC_IDX].get_public_address(), null_pkey);
    r = construct_tx_to_key(m_hardforks, events, tx_2, blk_2r, alice_acc, destinations, TESTS_DEFAULT_FEE, 0, 0, std::vector<attachment_v>({ado}));
    CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key failed");
    CHECK_AND_ASSERT_TRUE(get_type_in_variant_container(tx_2.extra, ado));
    CHECK_AND_ASSERT_TRUE(get_or_calculate_asset_id(ado, nullptr, &m_asset2_id));
    ADD_CUSTOM_EVENT(events, tx_2);
  }
  MAKE_NEXT_BLOCK_TX_LIST(events, blk_3, blk_2r, miner_acc, std::list<transaction>({ tx_1, tx_2 }));

  // gw inputs of a tx are sorted by gw address, and before HF8 the nonce of a tx is checked against (and taken from) the gw address of its last gw input only;
  // make the 2nd gw address the greater one, so a tx that spends from both addresses always uses the nonce of the 2nd one
  m_gw_addr1_view  = keypair::generate();
  m_gw_addr2_view  = keypair::generate();
  if (!(m_gw_addr1_view.pub < m_gw_addr2_view.pub))
    std::swap(m_gw_addr1_view, m_gw_addr2_view);

  // register 1st gw address
  m_gw_addr1_spend = keypair::generate();

  gateway_address_descriptor_operation gwdo{};
  gateway_address_descriptor_operation_register gwdo_reg{};
  gwdo_reg.view_pub_key = m_gw_addr1_view.pub;
  gwdo_reg.descriptor.meta_info = "gw_addr1";
  CHECK_AND_ASSERT_TRUE(set_gw_descriptor_single_owner(gwdo_reg.descriptor, m_gw_addr1_spend.pub));
  gwdo.operation = gwdo_reg;
  MAKE_TX_EXTRA_ATTACH_FEE(events, tx_3, miner_acc, miner_acc, 0, CURRENCY_GATEWAY_ADDRESS_REGISTRATION_FEE, blk_3, std::vector<extra_v>({ gwdo }), empty_attachment);
  MAKE_NEXT_BLOCK_TX1(events, blk_4, blk_3, miner_acc, tx_3);

  // register 2nd gw address (its view keys are generated above)
  m_gw_addr2_spend = keypair::generate();

  gwdo_reg.view_pub_key = m_gw_addr2_view.pub;
  gwdo_reg.descriptor.meta_info = "gw_addr2";
  CHECK_AND_ASSERT_TRUE(set_gw_descriptor_single_owner(gwdo_reg.descriptor, m_gw_addr2_spend.pub));
  gwdo.operation = gwdo_reg;
  MAKE_TX_EXTRA_ATTACH_FEE(events, tx_4, miner_acc, miner_acc, 0, CURRENCY_GATEWAY_ADDRESS_REGISTRATION_FEE, blk_4, std::vector<extra_v>({ gwdo }), empty_attachment);
  MAKE_NEXT_BLOCK_TX1(events, blk_5, blk_4, miner_acc, tx_4);

  REWIND_BLOCKS_N(events, blk_5r, blk_5, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ m_gw_addr1_view.pub, 0 }));
  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ m_gw_addr2_view.pub, 0 }));

  // Alice sends native coins to gw addr 1
  destinations.clear();
  destinations.emplace_back(MK_TEST_COINS(13), m_gw_addr1_view.pub);
  transaction tx_5{};
  r = construct_tx_to_key(m_hardforks, events, tx_5, blk_5r, alice_acc, destinations);
  CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key failed");
  ADD_CUSTOM_EVENT(events, tx_5);
  
  // Alice sends asset2 to gw addr 2
  destinations.clear();
  destinations.emplace_back(7, m_gw_addr2_view.pub, m_asset2_id);
  transaction tx_6{};
  r = construct_tx_to_key(m_hardforks, events, tx_6, blk_5r, alice_acc, destinations);
  CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key failed");
  ADD_CUSTOM_EVENT(events, tx_6);

  MAKE_NEXT_BLOCK_TX_LIST(events, blk_6, blk_5r, miner_acc, std::list<transaction>({ tx_5, tx_6 }));

  // check gw addresses' balances
  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ m_gw_addr1_view.pub, MK_TEST_COINS(13) }));
  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ m_gw_addr2_view.pub, 0 }));
  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ m_gw_addr2_view.pub, 7, m_asset2_id }));

  // setup is complete

  //
  // INs             | Extra        | OUTs
  // ----------------+--------------+----------------
  // ZC native   >20   AO emit2 17    ZC  asset2  7
  // GW1 native  13                   GW1 asset1  50
  // ZC asset1   50                   ZC  native  9 + change
  // GW2 asset2  7                    GW2 native  23
  // bare native?                     ZC  asset2  17

  // get ZC sources
  std::unordered_map<crypto::public_key, uint64_t> amounts;
  amounts[native_coin_asset_id] = MK_TEST_COINS(20);
  amounts[m_asset1_id]          = 50;
  std::vector<tx_source_entry> sources;
  r = fill_tx_sources(sources, events, blk_6, alice_acc.get_keys(), amounts, 0, std::vector<tx_source_entry>(), fts_default);
  CHECK_AND_ASSERT_MES(r, false, "fill_tx_sources failed");
  std::unordered_map<crypto::public_key, uint64_t> found_amounts;
  get_sources_total_amount(sources, found_amounts);
  CHECK_AND_ASSERT_EQ(amounts.size(), found_amounts.size());
  CHECK_AND_ASSERT_EQ(amounts[m_asset1_id], found_amounts[m_asset1_id]); // should be exact amount found
  uint64_t change_native = found_amounts[native_coin_asset_id] - amounts[native_coin_asset_id];

  // manually add tx_source_entry for gw inputs
  {
    tx_source_entry& tse = sources.emplace_back();
    tse.gateway_origin = m_gw_addr1_view.pub;
    tse.asset_id = native_coin_asset_id;
    tse.amount = MK_TEST_COINS(13);
    tse.nonce = CURRENCY_GATEWAY_ADDRESS_NONCE_STARTER; // all gw inputs of a tx carry the same nonce, here it is the nonce of the 2nd gw address (its 1st spend)
  }
  {
    tx_source_entry& tse = sources.emplace_back();
    tse.gateway_origin = m_gw_addr2_view.pub;
    tse.asset_id = m_asset2_id;
    tse.amount = 7;
    tse.nonce = CURRENCY_GATEWAY_ADDRESS_NONCE_STARTER;
  }
  
  destinations.clear();
  destinations.emplace_back(7,                                m_accounts[BOB_ACC_IDX].get_public_address(), m_asset2_id);
  destinations.emplace_back(50,                               m_gw_addr1_view.pub,                          m_asset1_id);
  destinations.emplace_back(MK_TEST_COINS(9),                 m_accounts[BOB_ACC_IDX].get_public_address());
  destinations.emplace_back(change_native,                    m_accounts[ALICE_ACC_IDX].get_public_address());
  destinations.emplace_back(MK_TEST_COINS(23),                m_gw_addr2_view.pub);

  // AO
  asset_descriptor_operation ado{};
  fill_ado_version_based_onhardfork(ado, current_hardfork_id);
  //ado.opt_descriptor = adb_0;  // required only for HF4 (since HF5 descriptor must not be provided)
  ado.operation_type = ASSET_DESCRIPTOR_OPERATION_EMIT;
  ado.opt_asset_id = m_asset2_id;
  destinations.emplace_back(17,                               m_accounts[BOB_ACC_IDX].get_public_address(), null_pkey);
  
  // simple balance check
  std::unordered_map<crypto::public_key, int64_t> balance_check;
  for(auto el : sources)
    balance_check[el.asset_id] += el.amount;
  for(auto el : destinations)
    balance_check[el.asset_id] -= el.amount;
  CHECK_AND_ASSERT_EQ(balance_check[m_asset1_id],           0);
  CHECK_AND_ASSERT_EQ(balance_check[m_asset2_id],           0);
  CHECK_AND_ASSERT_EQ(balance_check[null_pkey],             -17); // emission
  CHECK_AND_ASSERT_EQ(balance_check[native_coin_asset_id],  TESTS_DEFAULT_FEE);

  // construct tx_7 (all ZC inputs will be signed, all GW -- not)
  size_t tx_hardfork_id{};
  uint64_t tx_version = get_tx_version_and_hardfork_id(get_block_height(blk_6) + 1, m_hardforks, tx_hardfork_id);
  transaction tx_7{};
  crypto::secret_key tx_key{};
  r = construct_tx(alice_acc.get_keys(), sources, destinations, std::vector<extra_v>({ ado }), empty_attachment, tx_7, tx_version, tx_hardfork_id, tx_key, 0);
  CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key failed");

  r = sign_gw_inputs_in_tx([&](const crypto::public_key& gw_addr, crypto::secret_key& gw_spend_secret) -> bool {
    gw_spend_secret = (gw_addr == m_gw_addr1_view.pub) ? m_gw_addr1_spend.sec : m_gw_addr2_spend.sec;
    return true;
  }, tx_7, tx_key);

  ADD_CUSTOM_EVENT(events, tx_7);
  MAKE_NEXT_BLOCK_TX1(events, blk_7, blk_6, miner_acc, tx_7);


  // check gw addresses' balances
  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ m_gw_addr1_view.pub, 0 }));
  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ m_gw_addr1_view.pub, 50, m_asset1_id }));
  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ m_gw_addr2_view.pub, MK_TEST_COINS(23) }));
  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ m_gw_addr2_view.pub, 0, m_asset2_id }));

  REWIND_BLOCKS_N_WITH_TIME(events, blk_7r, blk_7, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  DO_CALLBACK(events, "c1");



  //
  // INs              | Extra       | OUTs
  // -----------------+-------------+------------
  // GW2 native    13   [AO forbid]   GW2 asset1 7
  // GW1 asset1    7                  GW1 native >=33
  // bare native >=20


  // get bare native sources (using Carol acc)
  amounts.clear();
  amounts[native_coin_asset_id] = MK_TEST_COINS(20);
  sources.clear();
  r = fill_tx_sources(sources, events, blk_7r, carol_acc.get_keys(), amounts, 0, std::vector<tx_source_entry>(), fts_default);
  CHECK_AND_ASSERT_MES(r, false, "fill_tx_sources failed");
  found_amounts.clear();
  get_sources_total_amount(sources, found_amounts);
  CHECK_AND_ASSERT_EQ(amounts.size(), found_amounts.size());
  change_native = found_amounts[native_coin_asset_id] - amounts[native_coin_asset_id];

  // manually add tx_source_entry for gw inputs
  {
    tx_source_entry& tse = sources.emplace_back();
    tse.gateway_origin = m_gw_addr2_view.pub;
    tse.asset_id = native_coin_asset_id;
    tse.amount = MK_TEST_COINS(13);
    tse.nonce = CURRENCY_GATEWAY_ADDRESS_NONCE_STARTER + 1; // the 2nd spend of the 2nd gw address (after tx_7)
  }
  {
    tx_source_entry& tse = sources.emplace_back();
    tse.gateway_origin = m_gw_addr1_view.pub;
    tse.asset_id = m_asset1_id;
    tse.amount = 7;
    tse.nonce = CURRENCY_GATEWAY_ADDRESS_NONCE_STARTER + 1; // the same nonce: the 1st gw address is not the last gw input, so its own nonce is not used
  }

  uint64_t tx8_gw1_native_out_tx_amount = change_native + MK_TEST_COINS(33) - TESTS_DEFAULT_FEE;

  destinations.clear();
  destinations.emplace_back(7,                                m_gw_addr2_view.pub,                          m_asset1_id);
  destinations.emplace_back(tx8_gw1_native_out_tx_amount,     m_gw_addr1_view.pub);

  // simple balance check
  balance_check.clear();
  for(auto el : sources)
    balance_check[el.asset_id] += el.amount;
  for(auto el : destinations)
    balance_check[el.asset_id] -= el.amount;
  CHECK_AND_ASSERT_EQ(balance_check[m_asset1_id],           0);
  CHECK_AND_ASSERT_EQ(balance_check[native_coin_asset_id],  TESTS_DEFAULT_FEE);

  // construct tx_8 (all tx_in_tokey inputs will be signed, all GW -- not)
  tx_hardfork_id = 0;
  tx_version = get_tx_version_and_hardfork_id(get_block_height(blk_7r) + 1, m_hardforks, tx_hardfork_id);

  // negative case: creation a tx_8 with ado shouldn't be possible
  transaction tx_8_bad{};
  r = construct_tx(carol_acc.get_keys(), sources, destinations, std::vector<extra_v>({ ado }), empty_attachment, tx_8_bad, tx_version, tx_hardfork_id, tx_key, 0);
  CHECK_AND_ASSERT_MES(!r, false, "construct_tx_to_key succeeded, but should failed");
  // positive case
  transaction tx_8{};
  r = construct_tx(carol_acc.get_keys(), sources, destinations, empty_extra, empty_attachment, tx_8, tx_version, tx_hardfork_id, tx_key, 0);
  CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key failed");

  r = sign_gw_inputs_in_tx([&](const crypto::public_key& gw_addr, crypto::secret_key& gw_spend_secret) -> bool {
    gw_spend_secret = (gw_addr == m_gw_addr1_view.pub) ? m_gw_addr1_spend.sec : m_gw_addr2_spend.sec;
    return true;
  }, tx_8, tx_key);

  ADD_CUSTOM_EVENT(events, tx_8);
  MAKE_NEXT_BLOCK_TX1(events, blk_8, blk_7r, miner_acc, tx_8);


  // check gw addresses' balances
  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ m_gw_addr1_view.pub, tx8_gw1_native_out_tx_amount }));
  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ m_gw_addr1_view.pub, 43, m_asset1_id }));
  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ m_gw_addr1_view.pub, 0,  m_asset2_id }));
  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ m_gw_addr2_view.pub, MK_TEST_COINS(10) }));
  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ m_gw_addr2_view.pub, 7,  m_asset1_id }));
  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ m_gw_addr2_view.pub, 0,  m_asset2_id }));

  REWIND_BLOCKS_N_WITH_TIME(events, blk_8r, blk_8, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  DO_CALLBACK(events, "c2");


  //
  // INs              | Extra       | OUTs
  // -----------------+-------------+------------
  // GW2 native 10                    GW1 native 9

  sources.clear();
  // manually add tx_source_entry for gw inputs
  {
    tx_source_entry& tse = sources.emplace_back();
    tse.gateway_origin = m_gw_addr2_view.pub;
    tse.asset_id = native_coin_asset_id;
    tse.amount = MK_TEST_COINS(10);
    tse.nonce = CURRENCY_GATEWAY_ADDRESS_NONCE_STARTER + 2; // the 3rd spend of the 2nd gw address (after tx_7 and tx_8)
  }

  uint64_t tx9_gw1_native_out_tx_amount = MK_TEST_COINS(10) - TESTS_DEFAULT_FEE;

  destinations.clear();
  destinations.emplace_back(tx9_gw1_native_out_tx_amount,     m_gw_addr1_view.pub);

  tx_hardfork_id = 0;
  tx_version = get_tx_version_and_hardfork_id(get_block_height(blk_7r) + 1, m_hardforks, tx_hardfork_id);

  // negative case: creation a tx_9 with ado shouldn't be possible
  transaction tx_9_bad{};
  r = construct_tx(account_keys{}, sources, destinations, std::vector<extra_v>({ ado }), empty_attachment, tx_9_bad, tx_version, tx_hardfork_id, tx_key, 0);
  CHECK_AND_ASSERT_MES(!r, false, "construct_tx_to_key succeeded, but should failed");
  // positive case
  transaction tx_9{};
  r = construct_tx(account_keys{}, sources, destinations, empty_extra, empty_attachment, tx_9, tx_version, tx_hardfork_id, tx_key, 0);
  CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key failed");

  r = sign_gw_inputs_in_tx([&](const crypto::public_key& gw_addr, crypto::secret_key& gw_spend_secret) -> bool {
    gw_spend_secret = (gw_addr == m_gw_addr1_view.pub) ? m_gw_addr1_spend.sec : m_gw_addr2_spend.sec;
    return true;
  }, tx_9, tx_key);

  ADD_CUSTOM_EVENT(events, tx_9);
  MAKE_NEXT_BLOCK_TX1(events, blk_9, blk_8r, miner_acc, tx_9);


  // check gw addresses' balances
  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ m_gw_addr1_view.pub, tx8_gw1_native_out_tx_amount + tx9_gw1_native_out_tx_amount }));
  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ m_gw_addr1_view.pub, 43, m_asset1_id }));
  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ m_gw_addr1_view.pub, 0,  m_asset2_id }));
  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ m_gw_addr2_view.pub, 0 }));
  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ m_gw_addr2_view.pub, 7,  m_asset1_id }));
  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ m_gw_addr2_view.pub, 0,  m_asset2_id }));

  return true;
}

bool hard_fork_6_full_gw_tx_test::c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry> &events)
{
  std::shared_ptr<tools::wallet2> bob_wlt = init_playtime_test_wallet(events, c, BOB_ACC_IDX);
  bob_wlt->refresh();

  CHECK_AND_ASSERT_MES(check_balance_via_wallet(*bob_wlt.get(), "Bob", MK_TEST_COINS(9), 0, MK_TEST_COINS(9), 0, 0), false, "");
  CHECK_AND_ASSERT_MES(check_balance_via_wallet(*bob_wlt.get(), "Bob", 0, 0, 0, 0, 0, m_asset1_id, 0), false, "");
  CHECK_AND_ASSERT_MES(check_balance_via_wallet(*bob_wlt.get(), "Bob", 7 + 17, 0, 7 + 17, 0, 0, m_asset2_id, 0), false, "");

  return true;
}

bool hard_fork_6_full_gw_tx_test::c2(currency::core& c, size_t ev_index, const std::vector<test_event_entry> &events)
{
  std::shared_ptr<tools::wallet2> carol_wlt = init_playtime_test_wallet(events, c, CAROL_ACC_IDX);
  carol_wlt->refresh();

  CHECK_AND_ASSERT_MES(check_balance_via_wallet(*carol_wlt.get(), "Carol", 0, 0, 0, 0, 0), false, "");
  CHECK_AND_ASSERT_MES(check_balance_via_wallet(*carol_wlt.get(), "Carol", 0, 0, 0, 0, 0, m_asset1_id, 0), false, "");
  CHECK_AND_ASSERT_MES(check_balance_via_wallet(*carol_wlt.get(), "Carol", 0, 0, 0, 0, 0, m_asset2_id, 0), false, "");

  return true;
}


//------------------------------------------------------------------------------

hard_fork_6_and_alt_chain::hard_fork_6_and_alt_chain()
{
  REGISTER_CALLBACK_METHOD(hard_fork_6_and_alt_chain, c1);
}

bool hard_fork_6_and_alt_chain::generate(std::vector<test_event_entry>& events) const
{
  bool r = false;
  uint64_t ts = test_core_time::get_time();
  m_accounts.resize(TOTAL_ACCS_COUNT);
  account_base& miner_acc = m_accounts[MINER_ACC_IDX]; miner_acc.generate(); miner_acc.set_createtime(ts);
  //account_base& alice_acc = m_accounts[ALICE_ACC_IDX]; alice_acc.generate(); alice_acc.set_createtime(ts);
  //account_base& bob_acc   = m_accounts[BOB_ACC_IDX];   bob_acc.generate();   bob_acc.set_createtime(ts);
  //account_base& carol_acc = m_accounts[CAROL_ACC_IDX]; carol_acc.generate(); carol_acc.set_createtime(ts);

  MAKE_GENESIS_BLOCK(events, blk_0, miner_acc, ts);

  DO_CALLBACK(events, "configure_core"); // default configure_core callback will initialize core runtime config with m_hardforks
  REWIND_BLOCKS_N_WITH_TIME(events, blk_0r, blk_0, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW * 2);

  DO_CALLBACK_PARAMS(events, "check_hardfork_active", static_cast<size_t>(ZANO_HARDFORK_06));

  std::list<currency::account_base> miner_stake_sources( {miner_acc} );
  MAKE_NEXT_POS_BLOCK(events, blk_1, blk_0r, miner_acc, miner_stake_sources);

  MAKE_NEXT_BLOCK(events, blk_2, blk_1, miner_acc);

  MAKE_NEXT_BLOCK(events, blk_3, blk_2, miner_acc);
  MAKE_NEXT_BLOCK(events, blk_3a, blk_2, miner_acc);

  MAKE_NEXT_BLOCK(events, blk_4, blk_3, miner_acc);
  MAKE_NEXT_BLOCK(events, blk_4a, blk_3a, miner_acc);

  MAKE_NEXT_BLOCK(events, blk_5, blk_4, miner_acc);
  MAKE_NEXT_BLOCK(events, blk_5a, blk_4a, miner_acc);

  MAKE_NEXT_BLOCK(events, blk_6a, blk_5a, miner_acc);

  return true;
}

bool hard_fork_6_and_alt_chain::c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry> &events)
{
  return true;
}

//------------------------------------------------------------------------------

hard_fork_6_and_self_directed_tx_with_payment_id::hard_fork_6_and_self_directed_tx_with_payment_id()
{
  REGISTER_CALLBACK_METHOD(hard_fork_6_and_self_directed_tx_with_payment_id, c1);
}

bool hard_fork_6_and_self_directed_tx_with_payment_id::generate(std::vector<test_event_entry>& events) const
{
  bool r = false;
  uint64_t ts = test_core_time::get_time();
  m_accounts.resize(TOTAL_ACCS_COUNT);
  account_base& miner_acc = m_accounts[MINER_ACC_IDX]; miner_acc.generate(); miner_acc.set_createtime(ts);
  account_base& alice_acc = m_accounts[ALICE_ACC_IDX]; alice_acc.generate(); alice_acc.set_createtime(ts);

  MAKE_GENESIS_BLOCK(events, blk_0, miner_acc, ts);

  DO_CALLBACK(events, "configure_core"); // default configure_core callback will initialize core runtime config with m_hardforks
  REWIND_BLOCKS_N_WITH_TIME(events, blk_0r, blk_0, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  DO_CALLBACK_PARAMS(events, "check_hardfork_active", static_cast<size_t>(ZANO_HARDFORK_06));

  // tx_0 : miner -> Alice (10 x 10 test coins)
  transaction tx_0{};
  r = construct_tx_with_many_outputs(m_hardforks, events, blk_0r, miner_acc.get_keys(), alice_acc.get_public_address(), MK_TEST_COINS(10) * 10, 10, TESTS_DEFAULT_FEE, tx_0);
  CHECK_AND_ASSERT_MES(r, false, "construct_tx_with_many_outputs failed");
  ADD_CUSTOM_EVENT(events, tx_0);

  MAKE_NEXT_BLOCK_TX1(events, blk_1, blk_0r, miner_acc, tx_0);
  REWIND_BLOCKS_N_WITH_TIME(events, blk_1r, blk_1, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  //
  // tx_1 : Alice -> Alice; no payment id (normal self-directed)
  //
  std::vector<tx_destination_entry> destinations;
  destinations.push_back(tx_destination_entry(MK_TEST_COINS(11), alice_acc.get_public_address()));
  destinations.back().payment_id = 0; // effectively payment id is not set

  transaction tx_1{};
  r = construct_tx_to_key(m_hardforks, events, tx_1, blk_1r, alice_acc, destinations);
  CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key failed");
  ADD_CUSTOM_EVENT(events, tx_1);
  //m_tx_1_id = get_transaction_hash(tx_1);

  //
  // tx_2 : Alice -> Alice; intrinsic payment id only (no tx-wide payment id); should be processed but skipped by wallet
  //
  destinations.clear();
  destinations.push_back(tx_destination_entry(MK_TEST_COINS(10), alice_acc.get_public_address()));
  destinations.back().payment_id = 0; // effectively payment id is not set
  destinations.push_back(tx_destination_entry(MK_TEST_COINS(9), alice_acc.get_public_address()));
  destinations.back().payment_id = 1;

  transaction tx_2{};
  r = construct_tx_to_key(m_hardforks, events, tx_2, blk_1r, alice_acc, destinations);
  CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key failed");
  ADD_CUSTOM_EVENT(events, tx_2);
  //m_tx_2_id = get_transaction_hash(tx_2);


  //
  // tx_3 : Alice -> Alice; legacy tx-wide payment id; should be processed but skipped by wallet
  //
  destinations.clear();
  destinations.push_back(tx_destination_entry(MK_TEST_COINS(8), alice_acc.get_public_address()));
  destinations.back().payment_id = 0; // effectively payment id is not set
  destinations.push_back(tx_destination_entry(MK_TEST_COINS(11), alice_acc.get_public_address()));
  destinations.back().payment_id = 0; // effectively payment id is not set

  std::vector<payload_items_v> extra;
  payment_id_t tx_wide_payment_id = "abcdefghi";
  r = set_payment_id_to_tx(extra, tx_wide_payment_id, true);
  CHECK_AND_ASSERT_MES(r, false, "set_payment_id_to_tx failed");

  transaction tx_3{};
  r = construct_tx_to_key(m_hardforks, events, tx_3, blk_1r, alice_acc, destinations, TESTS_DEFAULT_FEE, 0, 0, extra);
  CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key failed");
  ADD_CUSTOM_EVENT(events, tx_3);
  //m_tx_3_id = get_transaction_hash(tx_3);

  MAKE_NEXT_BLOCK_TX_LIST(events, blk_2, blk_1r, miner_acc, std::list({ tx_1, tx_2, tx_3 }));

  REWIND_BLOCKS_N(events, blk_2r, blk_2, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  DO_CALLBACK(events, "c1");
  return true;
}

bool hard_fork_6_and_self_directed_tx_with_payment_id::c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry> &events)
{
  std::shared_ptr<tools::wallet2> alice_wlt = init_playtime_test_wallet(events, c, ALICE_ACC_IDX);
  alice_wlt->refresh();

  std::list<tools::payment_details> payments;
  alice_wlt->get_payments(convert_payment_id(1), payments);
  CHECK_AND_ASSERT_EQ(payments.size(), 0);
  alice_wlt->get_payments("abcdefghi", payments);
  CHECK_AND_ASSERT_EQ(payments.size(), 0);

  // tx_2 and tx_3 should be skipped by wallet, so their inputs are lost and only tx_1 is processed (self-directed, taking fee into account)
  uint64_t expected_alice_balance = MK_TEST_COINS(10) * 10 - MK_TEST_COINS(20) - MK_TEST_COINS(20) - TESTS_DEFAULT_FEE;
  CHECK_AND_ASSERT_MES(check_balance_via_wallet(*alice_wlt.get(), "Alice", expected_alice_balance, UINT64_MAX, expected_alice_balance, 0, 0), false, "");

  return true;
}
//------------------------------------------------------------------------------
hard_fork_6_coinbase_size_rules::hard_fork_6_coinbase_size_rules()
{
  REGISTER_CALLBACK_METHOD(hard_fork_6_coinbase_size_rules, c1);
  REGISTER_CALLBACK_METHOD(hard_fork_6_coinbase_size_rules, set_far_checkpoint);

  m_hardforks.clear();
  m_hardforks.set_hardfork_height(ZANO_HARDFORK_04_ZARCANUM, 1);
  m_hardforks.set_hardfork_height(ZANO_HARDFORK_05, 1);
  m_hardforks.set_hardfork_height(ZANO_HARDFORK_06, 40);
}

bool hard_fork_6_coinbase_size_rules::set_far_checkpoint(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events)
{
  currency::checkpoints cp;
  cp.add_checkpoint(1000, "c0ffee0fdeadbeefc0ffeeeec0ffeec0ffeec0ffeec0ffeec0ffeec0ffeec0ff");
  c.set_checkpoints(std::move(cp));
  return true;
}

bool hard_fork_6_coinbase_size_rules::generate(std::vector<test_event_entry>& events) const
{
  // test idea: validate HF6 coinbase size and etc_coinbase_block_cumulative_size rules
  // 1. HF5 - coinbase size > CURRENCY_COINBASE_BLOB_RESERVED_SIZE_HF6 is accepted
  // 2. HF6 - coinbase size > CURRENCY_COINBASE_BLOB_RESERVED_SIZE_HF6 is rejected cuz hard limit
  // 3. HF6 - coinbase without etc_coinbase_block_cumulative_size in extra is rejected
  // 4. HF6 - etc_coinbase_block_cumulative_size.v mismatching real cumulative size outside checkpoint zone is rejected
  // 5. HF6 - good coinbase below the limit with correct etc_coinbase_block_cumulative_size is accepted
  // 6. HF6 - block with a real tx and ecbs.v equal to txs blob size only is accepted - proves coinbase size is NOT included in cumulative_block_size
  // 7. HF6 - inside checkpoint zone, block with arbitrary wrong ecbs.v is accepted - zone trusts ecbs without validation

  uint64_t ts = test_core_time::get_time();
  m_accounts.resize(TOTAL_ACCS_COUNT);
  account_base& miner_acc = m_accounts[MINER_ACC_IDX]; miner_acc.generate(); miner_acc.set_createtime(ts);

  MAKE_GENESIS_BLOCK(events, blk_0, miner_acc, ts);
  DO_CALLBACK(events, "configure_core");
  REWIND_BLOCKS_N(events, blk_0r, blk_0, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW + 1);

  DO_CALLBACK_PARAMS(events, "check_hardfork_active", static_cast<size_t>(ZANO_HARDFORK_05));
  DO_CALLBACK_PARAMS(events, "check_hardfork_inactive", static_cast<size_t>(ZANO_HARDFORK_06));

  // it need cuz construct_miner_tx insert `tx.extra.push_back(extra_padding());` and extra etc_coinbase_block_cumulative_size affect on proof
  //   before_construct - mutates miner_tx.extra BEFORE construct_miner_tx - wthout proof regen, and padding handling
  //   after_construct  - mutates miner_tx.extra AFTER construct_miner_tx that mean REGENERATING PROOFS
  using extra_cb_t = std::function<void(transaction&)>;
  auto build_specific_cumnul_block = [&](const block& prev_block, const extra_cb_t& before_construct, const extra_cb_t& after_construct, const std::list<transaction>& tx_list, block& out_block) -> bool
  {
    crypto::hash prev_id = get_block_hash(prev_block);
    boost::multiprecision::uint128_t already_generated_coins = generator.get_already_generated_coins(prev_block);
    std::vector<size_t> block_sizes;
    generator.get_last_n_block_sizes(block_sizes, prev_id, CURRENCY_REWARD_BLOCKS_WINDOW);
    size_t height = static_cast<size_t>(get_block_height(prev_block)) + 1;
    size_t median = epee::misc_utils::median(block_sizes);

    size_t tx_hardfork_id = 0;
    uint64_t tx_version = get_tx_version_and_hardfork_id(height, m_hardforks, tx_hardfork_id);

    // collect tx hashes and total blob size of included txs
    std::vector<crypto::hash> tx_hashes;
    size_t txs_sizes = 0;
    for (const auto& t : tx_list)
    {
      tx_hashes.push_back(get_transaction_hash(t));
      txs_sizes += get_object_blobsize(t);
    }

    transaction miner_tx{};
    if (before_construct)
      before_construct(miner_tx);

    uint64_t block_reward_without_fee = 0, block_reward = 0;
    tx_generation_context ogc{};
    bool r = construct_miner_tx(height, median, already_generated_coins, 0, 0, miner_acc.get_public_address(), miner_acc.get_public_address(),
      miner_tx, block_reward_without_fee, block_reward, tx_version, tx_hardfork_id, blobdata(), 1, false, pos_entry(), &ogc);
    CHECK_AND_ASSERT_MES(r, false, "construct_miner_tx failed");

    if (after_construct)
    {
      after_construct(miner_tx);
      // tx_id changed because extra changed; regen zc proofs using the captured tx_generation_context.
      if (miner_tx.version > TRANSACTION_VERSION_PRE_HF4)
      {
        miner_tx.proofs.clear();
        crypto::hash tx_id = get_transaction_hash(miner_tx);
        r = generate_asset_surjection_proof(tx_id, true, ogc, miner_tx);
        CHECK_AND_ASSERT_MES(r, false, "generate_asset_surjection_proof failed");
        r = generate_zc_outs_range_proof(tx_id, ogc, miner_tx);
        CHECK_AND_ASSERT_MES(r, false, "generate_zc_outs_range_proof failed");
        r = generate_tx_balance_proof(tx_id, ogc, block_reward, miner_tx);
        CHECK_AND_ASSERT_MES(r, false, "generate_tx_balance_proof failed");
      }
      // the prefix and the proofs have been changed, seal the tx again (HF8+, does nothing for earlier txs)
      r = generate_transacion_proofs_witness(miner_tx, ogc);
      CHECK_AND_ASSERT_MES(r, false, "generate_transacion_proofs_witness failed");
    }

    int flags = test_generator::bf_miner_tx | test_generator::bf_major_ver | test_generator::bf_minor_ver;
    if (!tx_hashes.empty())
      flags |= test_generator::bf_tx_hashes;
    return generator.construct_block_manually(out_block, prev_block, miner_acc, flags, m_hardforks.get_block_major_version_by_height(height),
      m_hardforks.get_block_minor_version_by_height(height), 0, prev_id, 0, miner_tx, tx_hashes, txs_sizes);
  };

  // factories for the two callback
  auto seed_ecbs = [](uint64_t v) -> extra_cb_t
  {
    return [v](transaction& mt)
    {
      etc_coinbase_block_cumulative_size ecbs{};
      ecbs.v = v;
      mt.extra.push_back(ecbs);
    };
  };

  auto pad_coinbase_to = [](size_t target) -> extra_cb_t
  {
    return [target](transaction& mt)
    {
      // find extra padding
      extra_padding* padding = nullptr;
      for (auto& e : mt.extra)
      {
        if (e.type() == typeid(extra_padding)) 
        {
          padding = &boost::get<extra_padding>(e);
          break;
        }
      }
      CHECK_AND_ASSERT_MES_NO_RET(padding != nullptr, "construct_miner_tx did not add extra_padding as expected");
      // rounds for exact target suze, cant do one step only cuz SMART variant prefix grow by himself when padding grow 
      for (int attempt = 0; attempt < 10; ++attempt)
      {
        size_t cur = get_object_blobsize(mt);
        if (cur == target)
        {
          return;
        }
        if (cur < target)
        {
          padding->buff.insert(padding->buff.end(), target - cur, '$');
        }
        else
        {
          size_t over = cur - target;
          if (padding->buff.size() < over)
            return;
          padding->buff.resize(padding->buff.size() - over);
        }
      }
    };
  };

  // #1
  const size_t big_coinbase_target = CURRENCY_COINBASE_BLOB_RESERVED_SIZE_HF6 + 256;
  block blk_hf5_big{};
  {
    bool r = build_specific_cumnul_block(blk_0r, {}, pad_coinbase_to(big_coinbase_target), {}, blk_hf5_big);
    CHECK_AND_ASSERT_MES(r, false, "HF5 big-coinbase block construction failed");
    CHECK_AND_ASSERT_MES(get_object_blobsize(blk_hf5_big.miner_tx) > CURRENCY_COINBASE_BLOB_RESERVED_SIZE_HF6, false,
      "HF5 big coinbase resulting coinbase is not above CURRENCY_COINBASE_BLOB_RESERVED_SIZE_HF6");
    events.push_back(blk_hf5_big);
  }

  // activate hf6
  const uint64_t hf6_active_after = m_hardforks.get_height_the_hardfork_active_after(ZANO_HARDFORK_06);
  const uint64_t cur_h = get_block_height(blk_hf5_big);
  CHECK_AND_ASSERT_MES(cur_h < hf6_active_after + 1, false, "subtest1 block already past HF6 activation");
  const size_t blocks_to_hf6 = static_cast<size_t>(hf6_active_after + 1 - cur_h);
  REWIND_BLOCKS_N(events, blk_hf6_ancestor, blk_hf5_big, miner_acc, blocks_to_hf6);

  DO_CALLBACK_PARAMS(events, "check_hardfork_active", static_cast<size_t>(ZANO_HARDFORK_06));

  { // #2
    block blk_bad{};
    bool r = build_specific_cumnul_block(blk_hf6_ancestor, seed_ecbs(0), pad_coinbase_to(big_coinbase_target), {}, blk_bad);
    CHECK_AND_ASSERT_MES(r, false, "HF6 big-coinbase block construction failed");
    CHECK_AND_ASSERT_MES(get_object_blobsize(blk_bad.miner_tx) > CURRENCY_COINBASE_BLOB_RESERVED_SIZE_HF6, false,
      "HF6 big coinbase resulting coinbase is not above CURRENCY_COINBASE_BLOB_RESERVED_SIZE_HF6");
    DO_CALLBACK(events, "mark_invalid_block");
    events.push_back(blk_bad);
  }

  { // #2b: coinbase size == CURRENCY_COINBASE_BLOB_RESERVED_SIZE_HF6 + 1 - rejected, one over
    block blk_bad{};
    bool r = build_specific_cumnul_block(blk_hf6_ancestor, seed_ecbs(0), pad_coinbase_to(CURRENCY_COINBASE_BLOB_RESERVED_SIZE_HF6 + 1), {}, blk_bad);
    CHECK_AND_ASSERT_MES(r, false, "HF6 boundary (==limit+1) block construction failed");
    CHECK_AND_ASSERT_MES(get_object_blobsize(blk_bad.miner_tx) == CURRENCY_COINBASE_BLOB_RESERVED_SIZE_HF6 + 1, false,
      "HF6 boundary+1: coinbase size did not converge to exactly CURRENCY_COINBASE_BLOB_RESERVED_SIZE_HF6 + 1");
    DO_CALLBACK(events, "mark_invalid_block");
    events.push_back(blk_bad);
  }

  { // #3
    block blk_bad{};
    bool r = build_specific_cumnul_block(blk_hf6_ancestor, {}, {}, {}, blk_bad); // no ecbs seeded - none extra
    CHECK_AND_ASSERT_MES(r, false, "HF6 missing ecbs block construction failed");
    DO_CALLBACK(events, "mark_invalid_block");
    events.push_back(blk_bad);
  }

  { // #4
    block blk_bad{};
    bool r = build_specific_cumnul_block(blk_hf6_ancestor, seed_ecbs(123456), {}, {}, blk_bad);
    CHECK_AND_ASSERT_MES(r, false, "HF6 wrong ecbs block construction failed");
    DO_CALLBACK(events, "mark_invalid_block");
    events.push_back(blk_bad);
  }

  block blk_hf6_boundary_ok{};
  { // #2a: coinbase size == CURRENCY_COINBASE_BLOB_RESERVED_SIZE_HF6 - accepted boundary inclusive
    bool r = build_specific_cumnul_block(blk_hf6_ancestor, seed_ecbs(0), pad_coinbase_to(CURRENCY_COINBASE_BLOB_RESERVED_SIZE_HF6), {}, blk_hf6_boundary_ok);
    CHECK_AND_ASSERT_MES(r, false, "HF6 boundary (==limit) block construction failed");
    CHECK_AND_ASSERT_MES(get_object_blobsize(blk_hf6_boundary_ok.miner_tx) == CURRENCY_COINBASE_BLOB_RESERVED_SIZE_HF6, false,
      "HF6 boundary: coinbase size did not converge to exactly CURRENCY_COINBASE_BLOB_RESERVED_SIZE_HF6");
    events.push_back(blk_hf6_boundary_ok);
  }

  block blk_hf6_sanity{};
  { // #5
    bool r = build_specific_cumnul_block(blk_hf6_boundary_ok, seed_ecbs(0), {}, {}, blk_hf6_sanity);
    CHECK_AND_ASSERT_MES(r, false, "HF6 sanity block construction failed");
    CHECK_AND_ASSERT_MES(get_object_blobsize(blk_hf6_sanity.miner_tx) <= CURRENCY_COINBASE_BLOB_RESERVED_SIZE_HF6, false, "HF6 unexpectedly big coinbase");
    events.push_back(blk_hf6_sanity);
  }

  // real tx to include into the next block - proves coinbase is not counted toward cumulative_block_size
  MAKE_TX(events, tx_for_hf6_block, miner_acc, miner_acc, MK_TEST_COINS(1), blk_hf6_sanity);
  const size_t tx_for_hf6_block_size = get_object_blobsize(tx_for_hf6_block);

  block blk_hf6_with_tx{};
  { // #6
    bool r = build_specific_cumnul_block(blk_hf6_sanity, seed_ecbs(tx_for_hf6_block_size), {}, { tx_for_hf6_block }, blk_hf6_with_tx);
    CHECK_AND_ASSERT_MES(r, false, "HF6 block with tx construction failed");
    events.push_back(blk_hf6_with_tx);
  }

  DO_CALLBACK(events, "set_far_checkpoint");

  { // #7
    block blk_ok{};
    bool r = build_specific_cumnul_block(blk_hf6_with_tx, seed_ecbs(999), {}, {}, blk_ok);
    CHECK_AND_ASSERT_MES(r, false, "HF6 in-zone bogus-ecbs block construction failed");
    events.push_back(blk_ok);
  }

  DO_CALLBACK(events, "c1");
  return true;
}

bool hard_fork_6_coinbase_size_rules::c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events)
{
  return true;
}

//------------------------------------------------------------------------------

bool hard_fork_6_gw_incompatible_with_mode_separate::generate(std::vector<test_event_entry>& events) const
{
  // Test idea: make sure gateway ins/outs are rejected in TX_FLAG_SIGNATURE_MODE_SEPARATE txs (HF6+).

  bool r = false;
  uint64_t ts = test_core_time::get_time();
  m_accounts.resize(TOTAL_ACCS_COUNT);
  account_base& miner_acc = m_accounts[MINER_ACC_IDX]; miner_acc.generate(); miner_acc.set_createtime(ts);

  MAKE_GENESIS_BLOCK(events, blk_0, miner_acc, ts);
  DO_CALLBACK(events, "configure_core");
  REWIND_BLOCKS_N(events, blk_0r, blk_0, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW + 1);

  // register a gateway address (gw outputs require it)
  keypair gw_view  = keypair::generate();
  keypair gw_spend = keypair::generate();
  gateway_address_descriptor_operation gwdo{};
  gateway_address_descriptor_operation_register gwdo_reg{};
  gwdo_reg.view_pub_key = gw_view.pub;
  gwdo_reg.descriptor.meta_info = "it's giving unencrypted balance vibes";
  CHECK_AND_ASSERT_TRUE(set_gw_descriptor_single_owner(gwdo_reg.descriptor, gw_spend.pub));
  gwdo.operation = gwdo_reg;
  MAKE_TX_EXTRA_ATTACH_FEE(events, tx_reg, miner_acc, miner_acc, 0, CURRENCY_GATEWAY_ADDRESS_REGISTRATION_FEE, blk_0r, std::vector<extra_v>({ gwdo }), empty_attachment);
  MAKE_NEXT_BLOCK_TX1(events, blk_1, blk_0r, miner_acc, tx_reg);
  REWIND_BLOCKS_N(events, blk_1r, blk_1, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  // both txs below send the same gateway output (miner -> gw addr); the only difference is the separate-mode flag

  // 1/2, error: gateway output in a complete separate-mode (consolidated) tx must be rejected
  std::vector<tx_source_entry> sources;
  r = fill_tx_sources(sources, events, blk_1r, miner_acc.get_keys(), MK_TEST_COINS(13) + TESTS_DEFAULT_FEE, 10);
  CHECK_AND_ASSERT_MES(r, false, "fill_tx_sources failed");
  uint64_t change = get_sources_total_amount(sources) - MK_TEST_COINS(13) - TESTS_DEFAULT_FEE;
  sources.back().separately_signed_tx_complete = true; // requires TX_FLAG_SIGNATURE_MODE_SEPARATE

  std::vector<tx_destination_entry> destinations;
  destinations.emplace_back(MK_TEST_COINS(13), gw_view.pub); // gateway output
  if (change != 0)
    destinations.push_back(tx_destination_entry(change, miner_acc.get_public_address()));

  size_t tx_hardfork_id{};
  uint64_t tx_version = get_tx_version_and_harfork_id_from_events(events, tx_hardfork_id);
  crypto::secret_key one_time{};
  tx_generation_context gen_context{};
  transaction tx{};
  r = construct_tx(miner_acc.get_keys(), sources, destinations, empty_extra, empty_attachment, tx, tx_version, tx_hardfork_id, one_time,
    0, 0, 0, true, TX_FLAG_SIGNATURE_MODE_SEPARATE, TESTS_DEFAULT_FEE, gen_context);
  CHECK_AND_ASSERT_MES(r, false, "construct_tx failed");

  DO_CALLBACK(events, "mark_invalid_tx");
  ADD_CUSTOM_EVENT(events, tx);

  // 2/2, control: the exact same flow without TX_FLAG_SIGNATURE_MODE_SEPARATE is accepted
  sources.clear();
  r = fill_tx_sources(sources, events, blk_1r, miner_acc.get_keys(), MK_TEST_COINS(13) + TESTS_DEFAULT_FEE, 10);
  CHECK_AND_ASSERT_MES(r, false, "fill_tx_sources failed");
  change = get_sources_total_amount(sources) - MK_TEST_COINS(13) - TESTS_DEFAULT_FEE;

  destinations.clear();
  destinations.emplace_back(MK_TEST_COINS(13), gw_view.pub); // gateway output
  if (change != 0)
    destinations.push_back(tx_destination_entry(change, miner_acc.get_public_address()));

  gen_context = {};
  tx = {};
  r = construct_tx(miner_acc.get_keys(), sources, destinations, empty_extra, empty_attachment, tx, tx_version, tx_hardfork_id, one_time,
    0, 0, 0, true, 0 /* no TX_FLAG_SIGNATURE_MODE_SEPARATE */, TESTS_DEFAULT_FEE, gen_context);
  CHECK_AND_ASSERT_MES(r, false, "construct_tx failed");

  ADD_CUSTOM_EVENT(events, tx);
  MAKE_NEXT_BLOCK_TX1(events, blk_2, blk_1r, miner_acc, tx);
  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ gw_view.pub, MK_TEST_COINS(13) }));

  return true;
}

//------------------------------------------------------------------------------

hard_fork_6_asset_descriptor_limits::hard_fork_6_asset_descriptor_limits()
{
}

bool hard_fork_6_asset_descriptor_limits::generate(std::vector<test_event_entry>& events) const
{
  // Test idea: check size/format limits for asset's meta_info, ticker, and full_name:
  // <  HF6 : wallet / rpc level
  // >= HF6 : consensus level

  const size_t ASSET_META_MAX = 4000; // mirrors ASSET_META_INFO_MAX_SIZE (currency_format_utils.cpp)
  const size_t ASSET_NAME_MAX = 400;

  bool r = false;
  uint64_t ts = test_core_time::get_time();
  m_accounts.resize(TOTAL_ACCS_COUNT);
  account_base& miner_acc = m_accounts[MINER_ACC_IDX]; miner_acc.generate(); miner_acc.set_createtime(ts);
  account_base& alice_acc = m_accounts[ALICE_ACC_IDX]; alice_acc.generate(); alice_acc.set_createtime(ts);

  size_t latest_hardfork = ZANO_HARDFORKS_TOTAL - 1; // test up to the latest hardfork

  m_hardforks.clear();
  m_hardforks.last_supported_hardfork_id = latest_hardfork;  // it schedules the latest known hardfork, so the build must be ready for it
  m_hardforks.set_hardfork_height(ZANO_HARDFORK_04_ZARCANUM, 1);
  m_hardforks.set_hardfork_height(ZANO_HARDFORK_05, 1);
  m_hardforks.set_hardfork_height(latest_hardfork,  26);

  MAKE_GENESIS_BLOCK(events, blk_0, miner_acc, ts);
  DO_CALLBACK(events, "configure_core");

  test_gentime_settings tgts = generator.get_test_gentime_settings(); // HF4+ requires a minimum of 2 outputs
  tgts.split_strategy = tests_random_split_strategy;
  generator.set_test_gentime_settings(tgts);

  REWIND_BLOCKS_N_WITH_TIME(events, blk_0r, blk_0, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  // fund Alice with a few ZC UTXOs
  transaction tx_a0{};
  CHECK_AND_ASSERT_SUCCESS(construct_tx_with_many_outputs(m_hardforks, events, blk_0r, miner_acc.get_keys(), alice_acc.get_public_address(), MK_TEST_COINS(1000), 10, TESTS_DEFAULT_FEE, tx_a0));
  ADD_CUSTOM_EVENT(events, tx_a0);
  MAKE_NEXT_BLOCK_TX1(events, blk_1, blk_0r, miner_acc, tx_a0);
  REWIND_BLOCKS_N_WITH_TIME(events, blk_1r, blk_1, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  // here: HF5 active, HF6 not yet
  DO_CALLBACK_PARAMS(events, "check_hardfork_active",   static_cast<size_t>(ZANO_HARDFORK_05));
  DO_CALLBACK_PARAMS(events, "check_hardfork_inactive", static_cast<size_t>(ZANO_HARDFORK_06));

  const std::string good_ticker = "BERYLLIM8DECAY";
  const std::string good_name(ASSET_NAME_MAX, 'b');
  const std::string good_meta(ASSET_META_MAX, 'g');
  const std::string big_meta(ASSET_META_MAX + 1, 'n');  // 4001 > ASSET_META_INFO_MAX_SIZE (4000)
  const std::string bad_ticker  = "BERYLLIM8STABLE";    // 15 > 14 chars (ASSET_TICKER_REGEXP)
  const std::string long_name(ASSET_NAME_MAX + 1, 'n'); // 401 > 400 chars (ASSET_FULL_NAME_REGEXP)

  auto make_reg_tx = [&](const currency::block& head, const std::string& ticker, const std::string& full_name,
                         const std::string& meta_info, uint32_t salt, currency::asset_descriptor_base* p_adb, crypto::public_key* p_asset_id, currency::transaction& out_tx) -> bool
  {
    // build a REGISTER tx for a descriptor with the given (possibly invalid) fields; asset_id/proofs are derived
    // from them, so the tx is well-formed except for whatever the consensus limit would flag
    size_t hf_id = m_hardforks.get_the_most_recent_hardfork_id_for_height(get_block_height(head));
    currency::asset_descriptor_base adb;
    adb.total_max_supply = 1000;
    adb.decimal_point    = 0;
    adb.ticker           = ticker;
    adb.full_name        = full_name;
    adb.meta_info        = meta_info;
    currency::asset_descriptor_operation ado{};
    fill_ado_version_based_onhardfork(ado, hf_id);
    ado.opt_descriptor = adb;
    fill_adb_version_based_onhardfork(*ado.opt_descriptor, hf_id);
    ado.operation_type = ASSET_DESCRIPTOR_OPERATION_REGISTER;
    if (hf_id >= ZANO_HARDFORK_05)
      ado.opt_asset_id_salt = salt;
    // ado is complete
    std::vector<currency::tx_destination_entry> dsts;
    dsts.emplace_back(1, alice_acc.get_public_address(), null_pkey);
    dsts.emplace_back(1, alice_acc.get_public_address(), null_pkey);

    if (!construct_tx_to_key(m_hardforks, events, out_tx, head, alice_acc, dsts, TESTS_DEFAULT_FEE, 0, 0, std::vector<currency::attachment_v>({ ado })))
      return false;

    if (p_asset_id || p_adb)
    {
      // store asset id into p_asset_id upon request
      // (owner and current_supply fields are filled on tx creation, and we need the full adb to calculate the correct asset_id)
      const asset_descriptor_operation& ado_actual = get_type_in_variant_container_by_ref<asset_descriptor_operation>(out_tx.extra);
      if (!ado_actual.opt_descriptor.has_value())
        return false;
      if (p_asset_id && !get_or_calculate_asset_id(ado_actual, nullptr, p_asset_id))
        return false;
      if (p_adb)
        *p_adb = ado_actual.opt_descriptor.get();
    }

    return true;
  };

  auto make_update_tx = [&](const currency::block& head, const currency::asset_descriptor_base& adb, const crypto::public_key& asset_id,
                            const std::string& meta_info, currency::transaction& out_tx) -> bool
  {
    size_t hf_id = m_hardforks.get_the_most_recent_hardfork_id_for_height(get_block_height(head));
    asset_descriptor_operation ado{};
    fill_ado_version_based_onhardfork(ado, hf_id);
    ado.opt_descriptor = adb;
    ado.opt_descriptor->meta_info = meta_info;
    ado.operation_type = ASSET_DESCRIPTOR_OPERATION_UPDATE;
    ado.opt_asset_id = asset_id;
    std::vector<tx_destination_entry> destinations;
    destinations.emplace_back(TESTS_DEFAULT_FEE, alice_acc.get_public_address());
    return construct_tx_to_key(m_hardforks, events, out_tx, head, alice_acc, destinations, TESTS_DEFAULT_FEE, 0, 0, std::vector<currency::attachment_v>({ ado }));
  };

  //
  // before HF6: each bad descriptor is accepted at the pool (ADD_CUSTOM_EVENT) and in a block (MAKE_NEXT_BLOCK_TX1)
  //
  crypto::public_key asset_id{}; // store the first one (with big_meta) here for future update
  asset_descriptor_base adb{};
  transaction tx_pre_meta{};
  CHECK_AND_ASSERT_MES(make_reg_tx(blk_1r, good_ticker, good_name, big_meta, 1, &adb, &asset_id, tx_pre_meta), false, "build pre-HF6 oversized-meta reg failed");
  ADD_CUSTOM_EVENT(events, tx_pre_meta);
  MAKE_NEXT_BLOCK_TX1(events, blk_2, blk_1r, miner_acc, tx_pre_meta);
  LOG_PRINT_GREEN_L0("asset_id = " << asset_id);

  transaction tx_pre_ticker{};
  CHECK_AND_ASSERT_MES(make_reg_tx(blk_2, bad_ticker, good_name, good_meta, 2, nullptr, nullptr, tx_pre_ticker), false, "build pre-HF6 bad-ticker reg failed");
  ADD_CUSTOM_EVENT(events, tx_pre_ticker);
  MAKE_NEXT_BLOCK_TX1(events, blk_3, blk_2, miner_acc, tx_pre_ticker);

  transaction tx_pre_name{};
  CHECK_AND_ASSERT_MES(make_reg_tx(blk_3, good_ticker, long_name, good_meta, 3, nullptr, nullptr, tx_pre_name), false, "build pre-HF6 long-full_name reg failed");
  ADD_CUSTOM_EVENT(events, tx_pre_name);
  MAKE_NEXT_BLOCK_TX1(events, blk_4, blk_3, miner_acc, tx_pre_name);

  transaction tx_pre_meta_update{};
  CHECK_AND_ASSERT_MES(make_update_tx(blk_4, adb, asset_id, big_meta + "even bigger", tx_pre_meta_update), false, "build pre-HF6 oversized meta update failed");
  ADD_CUSTOM_EVENT(events, tx_pre_meta_update);
  MAKE_NEXT_BLOCK_TX1(events, blk_5, blk_4, miner_acc, tx_pre_meta_update);

  // cross the HF5 -> latest_hardfork boundary
  REWIND_BLOCKS_N_WITH_TIME(events, blk_5r, blk_5, miner_acc, 2);
  LOG_PRINT_GREEN_L0("blk_5r is at " << get_block_height(blk_5r));
  DO_CALLBACK_PARAMS(events, "check_hardfork_active", static_cast<size_t>(latest_hardfork));

  //
  // after HF6: build the same bad descriptors against the post-HF6 tip (blk_5r), then assert each is rejected at
  // the pool (mark_invalid_tx) and in a block (mark_invalid_block)
  //

  transaction tx_post_meta{};
  CHECK_AND_ASSERT_MES(make_reg_tx(blk_5r, good_ticker, good_name, big_meta, 11, nullptr, nullptr, tx_post_meta), false, "build post-HF6 oversized-meta reg failed");
  DO_CALLBACK(events, "mark_invalid_tx");
  ADD_CUSTOM_EVENT(events, tx_post_meta);
  DO_CALLBACK(events, "mark_invalid_block");
  MAKE_NEXT_BLOCK_TX1(events, blk_post_meta, blk_5r, miner_acc, tx_post_meta);

  transaction tx_post_ticker{};
  CHECK_AND_ASSERT_MES(make_reg_tx(blk_5r, bad_ticker, good_name, good_meta, 12, nullptr, nullptr, tx_post_ticker), false, "build post-HF6 bad-ticker reg failed");
  DO_CALLBACK(events, "mark_invalid_tx");
  ADD_CUSTOM_EVENT(events, tx_post_ticker);
  DO_CALLBACK(events, "mark_invalid_block");
  MAKE_NEXT_BLOCK_TX1(events, blk_post_ticker, blk_5r, miner_acc, tx_post_ticker);

  transaction tx_post_name{};
  CHECK_AND_ASSERT_MES(make_reg_tx(blk_5r, good_ticker, long_name, good_meta, 13, nullptr, nullptr, tx_post_name),  false, "build post-HF6 long-full_name reg failed");
  DO_CALLBACK(events, "mark_invalid_tx");
  ADD_CUSTOM_EVENT(events, tx_post_name);
  DO_CALLBACK(events, "mark_invalid_block");
  MAKE_NEXT_BLOCK_TX1(events, blk_post_name, blk_5r, miner_acc, tx_post_name);

  transaction tx_post_meta_update{};
  CHECK_AND_ASSERT_MES(make_update_tx(blk_5r, adb, asset_id, big_meta + "even bigger", tx_post_meta_update),  false, "build post-HF6 oversized meta update failed");
  DO_CALLBACK(events, "mark_invalid_tx");
  ADD_CUSTOM_EVENT(events, tx_post_meta_update);
  DO_CALLBACK(events, "mark_invalid_block");
  MAKE_NEXT_BLOCK_TX1(events, blk_post_meta_update, blk_5r, miner_acc, tx_post_meta_update);

  // positive control: a valid descriptor is still accepted after HF6
  transaction tx_post_good{};
  CHECK_AND_ASSERT_MES(make_reg_tx(blk_5r, good_ticker, good_name, good_meta, 14, nullptr, nullptr, tx_post_good),  false, "build post-HF6 valid reg failed");
  ADD_CUSTOM_EVENT(events, tx_post_good);
  MAKE_NEXT_BLOCK_TX1(events, blk_6, blk_5r, miner_acc, tx_post_good);

  // positive control: a valid update operation is accepted, even if meta_info was previously too large
  transaction tx_post_good_meta_update{};
  CHECK_AND_ASSERT_MES(make_update_tx(blk_6, adb, asset_id, good_meta, tx_post_good_meta_update),  false, "build post-HF6 valid update failed");
  ADD_CUSTOM_EVENT(events, tx_post_good_meta_update);
  MAKE_NEXT_BLOCK_TX1(events, blk_7, blk_6, miner_acc, tx_post_good_meta_update);

  return true;
}

//------------------------------------------------------------------------------

hard_fork_6_gw_bad_ins_outs_base::hard_fork_6_gw_bad_ins_outs_base(bool play_bad_ins)
  : m_play_bad_ins(play_bad_ins)
{
  REGISTER_CALLBACK_METHOD(hard_fork_6_gw_bad_ins_outs_base, c1);
}

bool hard_fork_6_gw_bad_ins_outs_base::generate(std::vector<test_event_entry>& events) const
{
  // Test idea: gw inputs and outputs must name a registered asset, a non-zero amount, a known gw address and (inputs) a sufficient balance
  // case | gw in / out                      | pool   | main block | alt block
  // -----+----------------------------------+--------+------------+---------------------------
  // hard_fork_6_gw_bad_outs (ZC inputs only):
  // O1   | out: -A (mints A)                | reject | reject     | reject
  // O2   | out: -H (mints native coins)     | reject | reject     | reject
  // O3   | out: A, zero amount              | reject | reject     | reject
  // O4   | out: small-order point asset id  | reject | reject     | reject
  // O5   | out: unknown gw address          | accept | reject     | accept, chain switch fails
  // then a valid gw withdrawal and a same-tx registration in an alt block that becomes main
  // c1: registration moved away and back by chain switches, emission in a fresh alt block
  // hard_fork_6_gw_bad_ins (gw inputs only, all from one gw address, as HF8 requires; the fee is paid by a native gw input):
  // I1   | in:  A, zero amount              | reject | reject     | reject
  // I2   | in:  -A                          | reject | reject     | reject
  // I3   | in:  A over the balance          | accept | reject     | accept, chain switch fails
  // I4   | in:  A, bad signature            | reject | reject     | accept, chain switch fails
  // I5   | in:  unknown gw address          | reject | reject     | accept, chain switch fails
  // I6   | in:  A twice, over the balance   | accept | reject     | accept, chain switch fails
  // then a valid gw withdrawal built the same way (control)

  bool r = false;
  uint64_t ts = test_core_time::get_time();
  m_accounts.resize(TOTAL_ACCS_COUNT);
  account_base& miner_acc = m_accounts[MINER_ACC_IDX]; miner_acc.generate(); miner_acc.set_createtime(ts);
  account_base& alice_acc = m_accounts[ALICE_ACC_IDX]; alice_acc.generate(); alice_acc.set_createtime(ts);
  account_base& bob_acc   = m_accounts[BOB_ACC_IDX];   bob_acc.generate();   bob_acc.set_createtime(ts);
  const account_public_address& alice_addr = alice_acc.get_public_address();
  const account_public_address& bob_addr   = bob_acc.get_public_address();

  MAKE_GENESIS_BLOCK(events, blk_0, miner_acc, ts);

  DO_CALLBACK(events, "configure_core"); // default configure_core callback will initialize core runtime config with m_hardforks
  REWIND_BLOCKS_N(events, blk_0r, blk_0, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW + 1);
  MAKE_NEXT_BLOCK(events, blk_1, blk_0r, miner_acc);
  
  // tx_0b: small ZC outputs to Alice
  transaction tx_0b{};
  CHECK_AND_ASSERT_SUCCESS(construct_tx_with_many_outputs(m_hardforks, events, blk_1, miner_acc.get_keys(), alice_addr, MK_TEST_COINS(301), 10, TESTS_DEFAULT_FEE, tx_0b));
  ADD_CUSTOM_EVENT(events, tx_0b);

  MAKE_NEXT_BLOCK_TX1(events, blk_2, blk_1, miner_acc, tx_0b);

  REWIND_BLOCKS_N(events, blk_2r, blk_2, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  // register gw address
  m_gw_addr_view  = keypair::generate();
  m_gw_addr_spend = keypair::generate();

  gateway_address_descriptor_operation gwdo{};
  gateway_address_descriptor_operation_register gwdo_reg{};
  gwdo_reg.view_pub_key = m_gw_addr_view.pub;
  gwdo_reg.descriptor.meta_info = "prevention-reversal asymmetry is the direct dynamical consequence of hysteresis";
  CHECK_AND_ASSERT_TRUE(set_gw_descriptor_single_owner(gwdo_reg.descriptor, m_gw_addr_spend.pub));
  gwdo.operation = gwdo_reg;
  MAKE_TX_EXTRA_ATTACH_FEE(events, tx_3, miner_acc, miner_acc, 0, CURRENCY_GATEWAY_ADDRESS_REGISTRATION_FEE, blk_2r, std::vector<extra_v>({ gwdo }), empty_attachment);
  MAKE_NEXT_BLOCK_TX1(events, blk_3, blk_2r, miner_acc, tx_3);

  // register asset A (tx_1: Alice to herself + gw)
  size_t current_hardfork_id = m_hardforks.get_the_most_recent_hardfork_id_for_height(get_block_height(blk_2r));
  std::vector<tx_destination_entry> destinations;
  transaction tx_1{};
  asset_descriptor_base adb{};
  {
    adb.total_max_supply = 420;
    adb.ticker = "CIIS";
    adb.full_name = "Cognitive Immunization and Intervention Strategies";
    adb.meta_info = "immunization can act as reducing the probability that ordinary LLM use develops into persistent dependency";
    asset_descriptor_operation ado{};
    fill_ado_version_based_onhardfork(ado, current_hardfork_id);
    ado.opt_descriptor = adb;
    fill_adb_version_based_onhardfork(*ado.opt_descriptor, current_hardfork_id);
    ado.operation_type = ASSET_DESCRIPTOR_OPERATION_REGISTER;
    for(size_t i = 0; i < 12; ++i)
      destinations.emplace_back(10, alice_addr, null_pkey);
    destinations.emplace_back(1, m_gw_addr_view.pub, null_pkey); // 1 unit of new asset goes to the gw address in the same tx
    destinations.emplace_back(MK_TEST_COINS(100), alice_addr);
    r = construct_tx_to_key(m_hardforks, events, tx_1, blk_2r, alice_acc, destinations, TESTS_DEFAULT_FEE, 0, 0, std::vector<attachment_v>({ado}));
    CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key failed");
    CHECK_AND_ASSERT_TRUE(get_type_in_variant_container(tx_1.extra, ado));
    CHECK_AND_ASSERT_TRUE(get_or_calculate_asset_id(ado, nullptr, &m_asset_id));
    ADD_CUSTOM_EVENT(events, tx_1);
  }
  MAKE_NEXT_BLOCK_TX_LIST(events, blk_4, blk_3, miner_acc, std::list<transaction>({ tx_1 }));

  REWIND_BLOCKS_N(events, blk_4r, blk_4, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ m_gw_addr_view.pub, 0 }));

  // Alice sends native coins and the asset to gw addr
  destinations.clear();
  destinations.emplace_back(MK_TEST_COINS(13), m_gw_addr_view.pub);
  destinations.emplace_back(100, m_gw_addr_view.pub, m_asset_id);
  transaction tx_5{};
  r = construct_tx_to_key(m_hardforks, events, tx_5, blk_4r, alice_acc, destinations);
  CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key failed");
  ADD_CUSTOM_EVENT(events, tx_5);
  
  MAKE_NEXT_BLOCK_TX_LIST(events, blk_5, blk_4r, miner_acc, std::list<transaction>({ tx_5 }));

  const uint64_t gw_native_balance = MK_TEST_COINS(13);
  const uint64_t gw_asset_balance  = 100 + 1;
  auto check_gw_balances_untouched = [&]() {
    DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ m_gw_addr_view.pub, gw_native_balance }));
    DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ m_gw_addr_view.pub, gw_asset_balance, m_asset_id }));
  };
  check_gw_balances_untouched();

  ///
  /// bad gw inputs and outputs
  ///
  crypto::public_key anti_asset_id = (-crypto::point_t(m_asset_id)).to_public_key();
  crypto::public_key anti_native_coin_asset_id = (-currency::native_coin_asset_id_pt).to_public_key();
  CHECK_AND_ASSERT_TRUE(crypto::point_t(anti_native_coin_asset_id) + crypto::point_t(native_coin_asset_id_pt) == crypto::c_point_0);
  crypto::public_key pk_small_order{};
  CHECK_AND_ASSERT_TRUE(epee::string_tools::hex_to_pod("26e8958fc2b227b045c3f489f2ef98f0d5dfac05d3c63339b13802886d53fc05", pk_small_order));
  CHECK_AND_ASSERT_TRUE(!crypto::point_t(pk_small_order).is_in_main_subgroup());
  crypto::public_key pk_unknown_gw_addr = keypair::generate().pub;
  const crypto::secret_key& gw_sec = m_gw_addr_spend.sec;

  // ZC sources shared by all the txs below: native coins for the fee and 20 units of A
  std::unordered_map<crypto::public_key, uint64_t> amounts;
  amounts[native_coin_asset_id] = TESTS_DEFAULT_FEE;
  amounts[m_asset_id] = 20;
  std::vector<tx_source_entry> sources_zc;
  r = fill_tx_sources(sources_zc, events, blk_5, alice_acc.get_keys(), amounts, 0, std::vector<tx_source_entry>(), fts_default);
  CHECK_AND_ASSERT_MES(r, false, "fill_tx_sources failed");
  std::unordered_map<crypto::public_key, uint64_t> found_amounts;
  get_sources_total_amount(sources_zc, found_amounts);
  CHECK_AND_ASSERT_EQ(amounts.size(), found_amounts.size());
  CHECK_AND_ASSERT_EQ(amounts[m_asset_id], found_amounts[m_asset_id]); // should be exact amount found
  uint64_t change_native = found_amounts[native_coin_asset_id] - amounts[native_coin_asset_id];

  REWIND_BLOCKS_N(events, blk_6, blk_5, miner_acc, 2); // bad blocks are tried on top of it (main) and on top of blk_5 (alt, one block shorter than main)

  size_t tx_hardfork_id{};
  uint64_t tx_version = get_tx_version_and_hardfork_id(get_block_height(blk_6) + 1, m_hardforks, tx_hardfork_id);
  epee::misc_utils::events_dispatcher ed_replace_fee_by_standard;
  ed_replace_fee_by_standard.SUBSCIRBE_EVENT<wde_construct_tx_before_prefix_hash_sealing>([&](const wde_construct_tx_before_prefix_hash_sealing& w){
    // replace autocalculated fee
    auto it = std::remove_if(w.tx->extra.begin(), w.tx->extra.end(), [](const payload_items_v& pi) { return pi.type() == typeid(zarcanum_tx_data_v1); });
    w.tx->extra.erase(it, w.tx->extra.end());
    w.tx->extra.push_back(zarcanum_tx_data_v1{ TESTS_DEFAULT_FEE });
  });

  auto gw_source = [](const crypto::public_key& gw_addr, const crypto::public_key& asset_id, uint64_t amount) -> tx_source_entry {
    tx_source_entry tse{};
    tse.gateway_origin = gw_addr;
    tse.asset_id = asset_id;
    tse.amount = amount;
    tse.nonce = CURRENCY_GATEWAY_ADDRESS_NONCE_STARTER; // every gw tx of this test is the first spend of its gw address on the chain it is tried on
    return tse;
  };

  auto construct_gw_tx = [&](const std::vector<tx_source_entry>& sources, const std::vector<tx_destination_entry>& destinations, const crypto::secret_key& gw_spend_sec, transaction& tx) -> bool {
    finalize_tx_param ftp{};
    ftp.tx_version = tx_version;
    ftp.tx_hardfork_id = tx_hardfork_id;
    ftp.sources = sources;
    ftp.prepared_destinations = destinations;
    ftp.shuffle = true;
    ftp.pevents_dispatcher = &ed_replace_fee_by_standard;
    finalized_tx ft{};
    CHECK_AND_ASSERT_MES(construct_tx(alice_acc.get_keys(), ftp, ft), false, "construct_tx failed");
    CHECK_AND_ASSERT_TRUE(sign_gw_inputs_in_tx([&](const crypto::public_key&, crypto::secret_key& sec) -> bool { sec = gw_spend_sec; return true; }, ft.tx, ft.one_time_key));
    tx = ft.tx;
    return true;
  };

  // a bad tx is tried in the pool, in a main chain block on top of blk_6 and in an alt block on top of blk_5;
  // if the alt block is accepted, two more empty alt blocks trigger a chain switch, which must fail and leave the main chain and gw balances intact
  auto play_bad_gw_tx = [&](const transaction& tx, bool pool_accepts, bool alt_accepts) {
    if (pool_accepts)
    {
      ADD_CUSTOM_EVENT(events, tx);
      DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(1));
    }
    else
    {
      DO_CALLBACK(events, "mark_invalid_tx");
      ADD_CUSTOM_EVENT(events, tx);
      events.push_back(event_visitor_settings(event_visitor_settings::set_txs_kept_by_block, true));
      ADD_CUSTOM_EVENT(events, tx);
    }
    DO_CALLBACK(events, "mark_invalid_block");
    MAKE_NEXT_BLOCK_TX_LIST(events, blk_bad_main, blk_6, miner_acc, std::list<transaction>({ tx }));

    if (pool_accepts)
    {
      // the tx failed as a part of a block, so it is blacklisted and removed from the pool
      DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(0));
      events.push_back(event_visitor_settings(event_visitor_settings::set_txs_kept_by_block, true));
    }
    // the alt block carries the tx itself (as a block from the network does)
    ADD_CUSTOM_EVENT(events, tx);
    if (alt_accepts)
    {
      MAKE_NEXT_BLOCK_TX_LIST(events, blk_bad_alt, blk_5, miner_acc, std::list<transaction>({ tx }));
      MAKE_NEXT_BLOCK(events, blk_bad_alt_2, blk_bad_alt, miner_acc);
      DO_CALLBACK(events, "mark_invalid_block");
      MAKE_NEXT_BLOCK(events, blk_bad_alt_3, blk_bad_alt_2, miner_acc);
    }
    else
    {
      DO_CALLBACK(events, "mark_invalid_block");
      MAKE_NEXT_BLOCK_TX_LIST(events, blk_bad_alt, blk_5, miner_acc, std::list<transaction>({ tx }));
    }

    events.push_back(event_visitor_settings(event_visitor_settings::set_txs_kept_by_block, false));
    DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(0));
    DO_CALLBACK_PARAMS(events, "check_top_block", params_top_block(blk_6));
    check_gw_balances_untouched();
  };

  std::vector<tx_source_entry> sources;
  transaction tx{};

  if (m_play_bad_ins)
  {
    // every tx below has gw inputs only, all from one gw address:
    // a native input that covers the fee and two outputs to Alice, followed by the inputs under test
    const uint64_t gw_native_in = TESTS_DEFAULT_FEE + MK_TEST_COINS(2);
    auto reset_sources_and_destinations = [&](const crypto::public_key& gw_addr) {
      sources.clear();
      sources.push_back(gw_source(gw_addr, native_coin_asset_id, gw_native_in));
      destinations.clear();
      destinations.emplace_back(MK_TEST_COINS(1),               alice_addr);
      destinations.emplace_back(MK_TEST_COINS(1),               alice_addr);
    };

    // I1: gw in of A with zero amount
    reset_sources_and_destinations(m_gw_addr_view.pub);
    sources.push_back(gw_source(m_gw_addr_view.pub, m_asset_id, 0));
    CHECK_AND_ASSERT_TRUE(construct_gw_tx(sources, destinations, gw_sec, tx));
    play_bad_gw_tx(tx, false, false);

    // I2: gw in of -A (cancels one of the two units of A taken by another gw input)
    reset_sources_and_destinations(m_gw_addr_view.pub);
    sources.push_back(gw_source(m_gw_addr_view.pub, m_asset_id, 2));
    sources.push_back(gw_source(m_gw_addr_view.pub, anti_asset_id, 1));
    destinations.emplace_back(1,                                alice_addr,           m_asset_id);
    CHECK_AND_ASSERT_TRUE(construct_gw_tx(sources, destinations, gw_sec, tx));
    play_bad_gw_tx(tx, false, false);

    // I3: gw in of A over the gw balance
    reset_sources_and_destinations(m_gw_addr_view.pub);
    sources.push_back(gw_source(m_gw_addr_view.pub, m_asset_id, gw_asset_balance + 1));
    destinations.emplace_back(gw_asset_balance + 1,             bob_addr,             m_asset_id);
    CHECK_AND_ASSERT_TRUE(construct_gw_tx(sources, destinations, gw_sec, tx));
    play_bad_gw_tx(tx, true, true);

    // I4: gw ins signed with a wrong key
    reset_sources_and_destinations(m_gw_addr_view.pub);
    sources.push_back(gw_source(m_gw_addr_view.pub, m_asset_id, 1));
    destinations.emplace_back(1,                                alice_addr,           m_asset_id);
    CHECK_AND_ASSERT_TRUE(construct_gw_tx(sources, destinations, keypair::generate().sec, tx));
    play_bad_gw_tx(tx, false, true);

    // I5: gw ins from an unregistered gw address
    reset_sources_and_destinations(pk_unknown_gw_addr);
    sources.push_back(gw_source(pk_unknown_gw_addr, m_asset_id, 1));
    destinations.emplace_back(1,                                alice_addr,           m_asset_id);
    CHECK_AND_ASSERT_TRUE(construct_gw_tx(sources, destinations, gw_sec, tx));
    play_bad_gw_tx(tx, false, true);

    // I6: two gw ins of A, each within the gw balance, over it together
    reset_sources_and_destinations(m_gw_addr_view.pub);
    sources.push_back(gw_source(m_gw_addr_view.pub, m_asset_id, 60));
    sources.push_back(gw_source(m_gw_addr_view.pub, m_asset_id, 50));
    destinations.emplace_back(110,                              bob_addr,             m_asset_id);
    CHECK_AND_ASSERT_TRUE(construct_gw_tx(sources, destinations, gw_sec, tx));
    play_bad_gw_tx(tx, true, true);

    // control: a valid gw withdrawal built the same way is accepted
    reset_sources_and_destinations(m_gw_addr_view.pub);
    sources.push_back(gw_source(m_gw_addr_view.pub, m_asset_id, 7));
    destinations.emplace_back(7,                                bob_addr,             m_asset_id);
    transaction tx_good{};
    CHECK_AND_ASSERT_TRUE(construct_gw_tx(sources, destinations, gw_sec, tx_good));
    ADD_CUSTOM_EVENT(events, tx_good);
    DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(1));
    MAKE_NEXT_BLOCK_TX_LIST(events, blk_7, blk_6, miner_acc, std::list<transaction>({ tx_good }));
    DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(0));
    DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ m_gw_addr_view.pub, gw_native_balance - gw_native_in }));
    DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ m_gw_addr_view.pub, gw_asset_balance - 7,  m_asset_id }));
    DO_CALLBACK_PARAMS(events, "check_balance", params_check_balance(BOB_ACC_IDX, 7, m_asset_id, 0));

    return true;
  }

  // O1: gw out of -A, balanced by A minted to Bob
  destinations.clear();
  destinations.emplace_back(change_native,                    alice_addr);
  destinations.emplace_back(20,                               alice_addr,           m_asset_id);
  destinations.emplace_back(1'000'000,                        bob_addr,             m_asset_id);
  destinations.emplace_back(1'000'000,                        m_gw_addr_view.pub,   anti_asset_id);
  CHECK_AND_ASSERT_TRUE(construct_gw_tx(sources_zc, destinations, gw_sec, tx));
  play_bad_gw_tx(tx, false, false);

  // O2: gw out of -H, balanced by native coins minted to Bob
  destinations.clear();
  destinations.emplace_back(change_native,                    alice_addr);
  destinations.emplace_back(20,                               alice_addr,           m_asset_id);
  destinations.emplace_back(MK_TEST_COINS(1'000'000),         bob_addr,             native_coin_asset_id);
  destinations.emplace_back(MK_TEST_COINS(1'000'000),         m_gw_addr_view.pub,   anti_native_coin_asset_id);
  CHECK_AND_ASSERT_TRUE(construct_gw_tx(sources_zc, destinations, gw_sec, tx));
  play_bad_gw_tx(tx, false, false);

  // O3: gw out of A with zero amount
  destinations.clear();
  destinations.emplace_back(change_native,                    alice_addr);
  destinations.emplace_back(20,                               alice_addr,           m_asset_id);
  destinations.emplace_back(0,                                m_gw_addr_view.pub,   m_asset_id);
  CHECK_AND_ASSERT_TRUE(construct_gw_tx(sources_zc, destinations, gw_sec, tx));
  play_bad_gw_tx(tx, false, false);

  // O4: gw out with a small-order point as asset id (lifts to the zero point, contributes nothing to the balance)
  destinations.clear();
  destinations.emplace_back(change_native,                    alice_addr);
  destinations.emplace_back(20,                               alice_addr,           m_asset_id);
  destinations.emplace_back(1'000'000,                        m_gw_addr_view.pub,   pk_small_order);
  CHECK_AND_ASSERT_TRUE(construct_gw_tx(sources_zc, destinations, gw_sec, tx));
  play_bad_gw_tx(tx, false, false);

  // O5: gw out of A to an unregistered gw address
  destinations.clear();
  destinations.emplace_back(change_native,                    alice_addr);
  destinations.emplace_back(19,                               alice_addr,           m_asset_id);
  destinations.emplace_back(1,                                pk_unknown_gw_addr,   m_asset_id);
  CHECK_AND_ASSERT_TRUE(construct_gw_tx(sources_zc, destinations, gw_sec, tx));
  play_bad_gw_tx(tx, true, true);

  //
  // tx_6_good: the same ZC sources, legit destinations
  //
  destinations.clear();
  destinations.emplace_back(change_native,                    alice_addr);
  destinations.emplace_back(20,                               bob_addr,             m_asset_id);
  transaction tx_6_good{};
  CHECK_AND_ASSERT_TRUE(construct_gw_tx(sources_zc, destinations, gw_sec, tx_6_good));
  ADD_CUSTOM_EVENT(events, tx_6_good);
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(1));
  MAKE_NEXT_BLOCK_TX_LIST(events, blk_7, blk_6, miner_acc, std::list<transaction>({ tx_6_good }));
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(0));
  MAKE_NEXT_BLOCK(events, blk_8, blk_7, miner_acc);

  //
  // asset 3: Alice registers it and sends to the gw address within the same tx (tx_7); tx_8 withdraws 7 units of A from the gw address to Bob
  // both are confirmed in an alt block first, then in the main chain via a chain switch
  //
  transaction tx_7{};
  crypto::public_key asset_3_id{};
  {
    asset_descriptor_base adb_3{};
    adb_3.total_max_supply = 420;
    adb_3.ticker = "CIIS3";
    adb_3.full_name = "Cognitive Immunization and Intervention Strategies 3";
    asset_descriptor_operation ado{};
    fill_ado_version_based_onhardfork(ado, current_hardfork_id);
    ado.opt_descriptor = adb_3;
    fill_adb_version_based_onhardfork(*ado.opt_descriptor, current_hardfork_id);
    ado.operation_type = ASSET_DESCRIPTOR_OPERATION_REGISTER;
    destinations.clear();
    for(size_t i = 0; i < 12; ++i)
      destinations.emplace_back(10, alice_addr, null_pkey);
    destinations.emplace_back(1, m_gw_addr_view.pub, null_pkey);
    destinations.emplace_back(MK_TEST_COINS(10), alice_addr);
    r = construct_tx_to_key(m_hardforks, events, tx_7, blk_6, alice_acc, destinations, TESTS_DEFAULT_FEE, 0, 0, std::vector<attachment_v>({ado})); // ZC sources, exist on both branches
    CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key failed");
    CHECK_AND_ASSERT_TRUE(get_type_in_variant_container(tx_7.extra, ado));
    CHECK_AND_ASSERT_TRUE(get_or_calculate_asset_id(ado, nullptr, &asset_3_id));
  }
  ADD_CUSTOM_EVENT(events, tx_7);
  transaction tx_8{};
  {
    // gw inputs only, all from one gw address (as HF8 requires): the fee is paid by a native gw input
    sources.clear();
    sources.push_back(gw_source(m_gw_addr_view.pub, native_coin_asset_id, TESTS_DEFAULT_FEE));
    sources.push_back(gw_source(m_gw_addr_view.pub, m_asset_id, 7));
    destinations.clear();
    destinations.emplace_back(3, bob_addr, m_asset_id);
    destinations.emplace_back(4, bob_addr, m_asset_id);
    CHECK_AND_ASSERT_TRUE(construct_gw_tx(sources, destinations, gw_sec, tx_8));
  }
  ADD_CUSTOM_EVENT(events, tx_8);
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(2));
  MAKE_NEXT_BLOCK_TX_LIST(events, blk_8a, blk_6, miner_acc, std::list<transaction>({ tx_7, tx_8 })); // alt
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(2));
  check_gw_balances_untouched();
  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ m_gw_addr_view.pub, 0,                     asset_3_id }));
  MAKE_NEXT_BLOCK(events, blk_9a, blk_8a, miner_acc);
  MAKE_NEXT_BLOCK(events, blk_10a, blk_9a, miner_acc); // chain switch
  DO_CALLBACK_PARAMS(events, "check_top_block", params_top_block(blk_10a));
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(1)); // tx_6_good is back in the pool
  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ m_gw_addr_view.pub, gw_asset_balance - 7,  m_asset_id }));
  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ m_gw_addr_view.pub, 1,                     asset_3_id }));
  MAKE_NEXT_BLOCK_TX_LIST(events, blk_11, blk_10a, miner_acc, std::list<transaction>({ tx_6_good }));
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(0));

  DO_CALLBACK_PARAMS(events, "check_balance", params_check_balance(BOB_ACC_IDX, 20 + 7, m_asset_id, 0));
  DO_CALLBACK_PARAMS(events, "check_balance", params_check_balance(BOB_ACC_IDX, MK_TEST_COINS(0)));

  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ m_gw_addr_view.pub, gw_asset_balance - 7,  m_asset_id }));
  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ m_gw_addr_view.pub, gw_native_balance - TESTS_DEFAULT_FEE })); // tx_8's fee

  DO_CALLBACK(events, "c1");

  return true;
}

bool hard_fork_6_gw_bad_ins_outs_base::c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events)
{
  // split -- A (asset 2 reg) -- A+1 (asset 2 emitted to gw) -- A+2 (2nd emission, fresh alt block)  --  4 blocks
  //      \-- 4 blocks        -- reg (emissions aren't ready yet)  -- both emissions

  const blockchain_storage& bcs = c.get_blockchain_storage();
  const account_public_address& miner_addr = m_accounts[MINER_ACC_IDX].get_public_address();
  std::shared_ptr<tools::wallet2> alice_wlt = init_playtime_test_wallet(events, c, ALICE_ACC_IDX);
  alice_wlt->refresh();

  auto gw_get_balance = [&](const crypto::public_key& asset_id) -> uint64_t {
    std::shared_ptr<const gateway_address_data> pd = bcs.get_gateway_address_info(m_gw_addr_view.pub);
    CHECK_AND_ASSERT_THROW_MES(pd, "gw address not found: " << m_gw_addr_view.pub);
    auto it = pd->balances.find(asset_id);
    return it == pd->balances.end() ? 0 : it->second.amount;
  };

  uint64_t split_block_height = 0;
  const crypto::hash split_block_id = bcs.get_top_block_id(split_block_height);

  asset_descriptor_base adb{};
  adb.total_max_supply = 1000;
  adb.ticker = "CIIS2";
  std::vector<tx_destination_entry> destinations;
  destinations.emplace_back(10, m_accounts[ALICE_ACC_IDX].get_public_address(), null_pkey);
  transaction tx_reg{};
  crypto::public_key asset_2_id{};
  alice_wlt->deploy_new_asset(adb, destinations, tx_reg, asset_2_id);

  CHECK_AND_ASSERT_EQ(c.get_pool_transactions_count(), 1);
  CHECK_AND_ASSERT_TRUE(mine_next_pow_block_in_playtime(miner_addr, c));
  CHECK_AND_ASSERT_EQ(c.get_pool_transactions_count(), 0);

  alice_wlt->refresh();
  destinations.clear();
  destinations.emplace_back(7, m_gw_addr_view.pub, null_pkey);
  transaction tx_emit{};
  alice_wlt->emit_asset(asset_2_id, destinations, tx_emit);

  CHECK_AND_ASSERT_EQ(c.get_pool_transactions_count(), 1);
  block blk_a1{};
  CHECK_AND_ASSERT_TRUE(mine_next_pow_block_in_playtime(miner_addr, c, &blk_a1));
  CHECK_AND_ASSERT_EQ(c.get_pool_transactions_count(), 0);
  CHECK_AND_ASSERT_EQ(gw_get_balance(asset_2_id), 7);

  // 2nd emission stays in the pool
  alice_wlt->refresh();
  destinations.clear();
  destinations.emplace_back(3, m_gw_addr_view.pub, null_pkey);
  transaction tx_emit_2{};
  alice_wlt->emit_asset(asset_2_id, destinations, tx_emit_2);
  CHECK_AND_ASSERT_EQ(c.get_pool_transactions_count(), 1);

  // switch away from A
  CHECK_AND_ASSERT_TRUE(mine_next_pow_blocks_in_playtime_with_given_txs(miner_addr, std::vector<transaction>(), c, 4, split_block_id));
  CHECK_AND_ASSERT_EQ(bcs.get_top_block_height(), split_block_height + 4);
  CHECK_AND_ASSERT_EQ(c.get_pool_transactions_count(), 3);
  asset_descriptor_base adb_2{};
  CHECK_AND_ASSERT_TRUE(!bcs.get_asset_info(asset_2_id, adb_2));
  CHECK_AND_ASSERT_EQ(gw_get_balance(asset_2_id), 0);

  // fresh alt block on top of A+1 with the 2nd emission: asset 2 is registered in the alt chain only
  block blk_a2{};
  CHECK_AND_ASSERT_TRUE(mine_next_pow_block_in_playtime_with_given_txs(miner_addr, c, std::vector<transaction>({ tx_emit_2 }), get_block_hash(blk_a1), get_block_height(blk_a1) + 1, &blk_a2));
  CHECK_AND_ASSERT_EQ(bcs.get_top_block_height(), split_block_height + 4); // no switch
  CHECK_AND_ASSERT_EQ(c.get_pool_transactions_count(), 3);
  CHECK_AND_ASSERT_TRUE(!bcs.get_asset_info(asset_2_id, adb_2));
  CHECK_AND_ASSERT_EQ(gw_get_balance(asset_2_id), 0);

  CHECK_AND_ASSERT_TRUE(mine_next_pow_block_in_playtime(miner_addr, c));
  CHECK_AND_ASSERT_EQ(c.get_pool_transactions_count(), 2);
  CHECK_AND_ASSERT_TRUE(c.get_tx_pool().have_tx(get_transaction_hash(tx_emit)));
  CHECK_AND_ASSERT_TRUE(c.get_tx_pool().have_tx(get_transaction_hash(tx_emit_2)));
  CHECK_AND_ASSERT_TRUE(bcs.get_asset_info(asset_2_id, adb_2));
  CHECK_AND_ASSERT_EQ(gw_get_balance(asset_2_id), 0);

  CHECK_AND_ASSERT_TRUE(mine_next_pow_block_in_playtime(miner_addr, c));
  CHECK_AND_ASSERT_EQ(c.get_pool_transactions_count(), 0);
  CHECK_AND_ASSERT_EQ(gw_get_balance(asset_2_id), 10);

  // switch back to A
  CHECK_AND_ASSERT_TRUE(mine_next_pow_blocks_in_playtime_with_given_txs(miner_addr, std::vector<transaction>(), c, 4, get_block_hash(blk_a2)));
  CHECK_AND_ASSERT_EQ(bcs.get_top_block_height(), split_block_height + 7);
  CHECK_AND_ASSERT_EQ(bcs.get_block_id_by_height(split_block_height + 2), get_block_hash(blk_a1));
  CHECK_AND_ASSERT_EQ(bcs.get_block_id_by_height(split_block_height + 3), get_block_hash(blk_a2));
  CHECK_AND_ASSERT_EQ(c.get_pool_transactions_count(), 0);
  CHECK_AND_ASSERT_EQ(gw_get_balance(asset_2_id), 10);

  return true;
}

//------------------------------------------------------------------------------

bool hard_fork_6_gw_reorg_refund_overflow::generate(std::vector<test_event_entry>& events) const
{
  // Test idea: a tx spends and returns X to the same gw asset balance S, with S + X > UINT64_MAX.
  // Detaching its block must restore both asset and native balances; the tx must be accepted again.
  // S = 2^63 + 10, X = 2^63; applying or reverting the tx leaves S unchanged.
  // Then one block deposits Y to a gw native balance B < Y and withdraws Y from it to another gw address.
  // Detaching that block must restore B; both txs must be accepted again.

  bool r = false;
  uint64_t ts = test_core_time::get_time();
  m_accounts.resize(TOTAL_ACCS_COUNT);
  account_base& miner_acc = m_accounts[MINER_ACC_IDX]; miner_acc.generate(); miner_acc.set_createtime(ts);
  account_base& alice_acc = m_accounts[ALICE_ACC_IDX]; alice_acc.generate(); alice_acc.set_createtime(ts);
  const account_public_address& alice_addr = alice_acc.get_public_address();

  MAKE_GENESIS_BLOCK(events, blk_0, miner_acc, ts);
  DO_CALLBACK(events, "configure_core");
  REWIND_BLOCKS_N(events, blk_0r, blk_0, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW + 1);

  transaction tx_0{};
  CHECK_AND_ASSERT_SUCCESS(construct_tx_with_many_outputs(m_hardforks, events, blk_0r, miner_acc.get_keys(), alice_addr, MK_TEST_COINS(301), 10, TESTS_DEFAULT_FEE, tx_0));
  ADD_CUSTOM_EVENT(events, tx_0);
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(1));
  MAKE_NEXT_BLOCK_TX1(events, blk_1, blk_0r, miner_acc, tx_0);
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(0));
  REWIND_BLOCKS_N(events, blk_1r, blk_1, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  const keypair gw_addr_view  = keypair::generate();
  const keypair gw_addr_spend = keypair::generate();
  gateway_address_descriptor_operation gwdo{};
  gateway_address_descriptor_operation_register gwdo_reg{};
  gwdo_reg.view_pub_key = gw_addr_view.pub;
  CHECK_AND_ASSERT_TRUE(set_gw_descriptor_single_owner(gwdo_reg.descriptor, gw_addr_spend.pub));
  gwdo.operation = gwdo_reg;
  MAKE_TX_EXTRA_ATTACH_FEE(events, tx_1, miner_acc, miner_acc, 0, CURRENCY_GATEWAY_ADDRESS_REGISTRATION_FEE, blk_1r, std::vector<extra_v>({ gwdo }), empty_attachment);
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(1));
  MAKE_NEXT_BLOCK_TX1(events, blk_2, blk_1r, miner_acc, tx_1);
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(0));

  constexpr uint64_t gw_asset_balance = (UINT64_C(1) << 63) + 10;
  constexpr uint64_t loop_amount = UINT64_C(1) << 63;
  static_assert(gw_asset_balance > UINT64_MAX - loop_amount, "S + X must overflow uint64");
  const uint64_t gw_native_balance = MK_TEST_COINS(5);

  size_t current_hardfork_id = m_hardforks.get_the_most_recent_hardfork_id_for_height(get_block_height(blk_2) + 1);
  crypto::public_key asset_id{};
  std::vector<tx_destination_entry> destinations;
  transaction tx_2{};
  {
    asset_descriptor_base adb{};
    adb.total_max_supply = UINT64_MAX;
    adb.ticker = "BIGSUP";
    adb.full_name = "Big supply asset";
    asset_descriptor_operation ado{};
    fill_ado_version_based_onhardfork(ado, current_hardfork_id);
    ado.opt_descriptor = adb;
    fill_adb_version_based_onhardfork(*ado.opt_descriptor, current_hardfork_id);
    ado.operation_type = ASSET_DESCRIPTOR_OPERATION_REGISTER;
    destinations.emplace_back(gw_asset_balance, gw_addr_view.pub, null_pkey);
    destinations.emplace_back(MK_TEST_COINS(100), alice_addr);
    r = construct_tx_to_key(m_hardforks, events, tx_2, blk_2, alice_acc, destinations, TESTS_DEFAULT_FEE, 0, 0, std::vector<attachment_v>({ ado }));
    CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key failed");
    CHECK_AND_ASSERT_TRUE(get_type_in_variant_container(tx_2.extra, ado));
    CHECK_AND_ASSERT_TRUE(get_or_calculate_asset_id(ado, nullptr, &asset_id));
  }
  ADD_CUSTOM_EVENT(events, tx_2);
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(1));
  MAKE_NEXT_BLOCK_TX1(events, blk_3, blk_2, miner_acc, tx_2);
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(0));

  destinations.clear();
  destinations.emplace_back(gw_native_balance, gw_addr_view.pub);
  transaction tx_3{};
  r = construct_tx_to_key(m_hardforks, events, tx_3, blk_3, alice_acc, destinations);
  CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key failed");
  ADD_CUSTOM_EVENT(events, tx_3);
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(1));
  MAKE_NEXT_BLOCK_TX1(events, blk_4, blk_3, miner_acc, tx_3);
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(0));

  auto check_gw_balances = [&](uint64_t native_balance) {
    DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ gw_addr_view.pub, gw_asset_balance, asset_id }));
    DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ gw_addr_view.pub, native_balance }));
  };
  check_gw_balances(gw_native_balance);

  std::vector<tx_source_entry> sources;
  {
    tx_source_entry& tse = sources.emplace_back();
    tse.gateway_origin = gw_addr_view.pub;
    tse.asset_id = asset_id;
    tse.amount = loop_amount;
    tse.nonce = CURRENCY_GATEWAY_ADDRESS_NONCE_STARTER; // tx_4 is the first spend of the gw address; it keeps this nonce when it is confirmed again in blk_8a
  }
  {
    tx_source_entry& tse = sources.emplace_back();
    tse.gateway_origin = gw_addr_view.pub;
    tse.asset_id = native_coin_asset_id;
    tse.amount = TESTS_DEFAULT_FEE;
    tse.nonce = CURRENCY_GATEWAY_ADDRESS_NONCE_STARTER; // all gw inputs of a tx carry the same nonce
  }
  destinations.clear();
  destinations.emplace_back(loop_amount, gw_addr_view.pub, asset_id);

  size_t tx_hardfork_id{};
  uint64_t tx_version = get_tx_version_and_hardfork_id(get_block_height(blk_4) + 1, m_hardforks, tx_hardfork_id);
  transaction tx_4{};
  crypto::secret_key tx_key{};
  r = construct_tx(account_keys{}, sources, destinations, empty_extra, empty_attachment, tx_4, tx_version, tx_hardfork_id, tx_key, 0); // gw-only tx: no sender keys needed
  CHECK_AND_ASSERT_MES(r, false, "construct_tx failed");
  r = sign_gw_inputs_in_tx([&](const crypto::public_key&, crypto::secret_key& gw_spend_secret) -> bool {
    gw_spend_secret = gw_addr_spend.sec;
    return true;
  }, tx_4, tx_key);
  CHECK_AND_ASSERT_MES(r, false, "sign_gw_inputs_in_tx failed");

  ADD_CUSTOM_EVENT(events, tx_4);
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(1));
  MAKE_NEXT_BLOCK_TX1(events, blk_5, blk_4, miner_acc, tx_4);
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(0));
  check_gw_balances(gw_native_balance - TESTS_DEFAULT_FEE);
  MAKE_NEXT_BLOCK(events, blk_6, blk_5, miner_acc);

  MAKE_NEXT_BLOCK(events, blk_5a, blk_4, miner_acc);
  MAKE_NEXT_BLOCK(events, blk_6a, blk_5a, miner_acc);
  MAKE_NEXT_BLOCK(events, blk_7a, blk_6a, miner_acc);
  DO_CALLBACK_PARAMS(events, "check_top_block", params_top_block(blk_7a));
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(1));
  check_gw_balances(gw_native_balance);

  MAKE_NEXT_BLOCK_TX1(events, blk_8a, blk_7a, miner_acc, tx_4);
  DO_CALLBACK_PARAMS(events, "check_top_block", params_top_block(blk_8a));
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(0));
  check_gw_balances(gw_native_balance - TESTS_DEFAULT_FEE);

  //
  // deposit and withdrawal in the same block
  //
  const keypair gw_addr_2_view = keypair::generate();
  gateway_address_descriptor_operation_register gwdo_reg_2{};
  gwdo_reg_2.view_pub_key = gw_addr_2_view.pub;
  CHECK_AND_ASSERT_TRUE(set_gw_descriptor_single_owner(gwdo_reg_2.descriptor, keypair::generate().pub));
  gwdo.operation = gwdo_reg_2;
  MAKE_TX_EXTRA_ATTACH_FEE(events, tx_5, miner_acc, miner_acc, 0, CURRENCY_GATEWAY_ADDRESS_REGISTRATION_FEE, blk_8a, std::vector<extra_v>({ gwdo }), empty_attachment);
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(1));
  MAKE_NEXT_BLOCK_TX1(events, blk_9, blk_8a, miner_acc, tx_5);
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(0));

  const uint64_t gw_native_balance_b = gw_native_balance - TESTS_DEFAULT_FEE;
  const uint64_t deposit_amount = MK_TEST_COINS(50);
  CHECK_AND_ASSERT_MES(deposit_amount > gw_native_balance_b, false, "the deposit must exceed the gw native balance");
  auto check_gw_native_balances = [&](uint64_t native_balance, uint64_t native_balance_2) {
    DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ gw_addr_view.pub, native_balance }));
    DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ gw_addr_2_view.pub, native_balance_2 }));
  };
  check_gw_native_balances(gw_native_balance_b, 0);

  destinations.clear();
  destinations.emplace_back(deposit_amount, gw_addr_view.pub);
  transaction tx_6{};
  r = construct_tx_to_key(m_hardforks, events, tx_6, blk_9, alice_acc, destinations);
  CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key failed");

  sources.clear();
  {
    tx_source_entry& tse = sources.emplace_back();
    tse.gateway_origin = gw_addr_view.pub;
    tse.asset_id = native_coin_asset_id;
    tse.amount = deposit_amount;
    tse.nonce = CURRENCY_GATEWAY_ADDRESS_NONCE_STARTER + 1; // tx_7 is the second spend of the gw address (after tx_4)
  }
  destinations.clear();
  destinations.emplace_back(deposit_amount - TESTS_DEFAULT_FEE, gw_addr_2_view.pub);
  tx_version = get_tx_version_and_hardfork_id(get_block_height(blk_9) + 1, m_hardforks, tx_hardfork_id);
  transaction tx_7{};
  r = construct_tx(account_keys{}, sources, destinations, empty_extra, empty_attachment, tx_7, tx_version, tx_hardfork_id, tx_key, 0); // gw-only tx: no sender keys needed
  CHECK_AND_ASSERT_MES(r, false, "construct_tx failed");
  r = sign_gw_inputs_in_tx([&](const crypto::public_key&, crypto::secret_key& gw_spend_secret) -> bool {
    gw_spend_secret = gw_addr_spend.sec;
    return true;
  }, tx_7, tx_key);
  CHECK_AND_ASSERT_MES(r, false, "sign_gw_inputs_in_tx failed");

  ADD_CUSTOM_EVENT(events, tx_6);
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(1));
  events.push_back(event_visitor_settings(event_visitor_settings::set_txs_kept_by_block, true));
  ADD_CUSTOM_EVENT(events, tx_7); // delivered inside the block: only tx_6 in the same block covers its gw input
  events.push_back(event_visitor_settings(event_visitor_settings::set_txs_kept_by_block, false));
  MAKE_NEXT_BLOCK_TX_LIST(events, blk_10, blk_9, miner_acc, std::list<transaction>({ tx_6, tx_7 }));
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(0));
  check_gw_native_balances(gw_native_balance_b, deposit_amount - TESTS_DEFAULT_FEE);
  MAKE_NEXT_BLOCK(events, blk_11, blk_10, miner_acc);

  MAKE_NEXT_BLOCK(events, blk_10b, blk_9, miner_acc);
  MAKE_NEXT_BLOCK(events, blk_11b, blk_10b, miner_acc);
  MAKE_NEXT_BLOCK(events, blk_12b, blk_11b, miner_acc);
  DO_CALLBACK_PARAMS(events, "check_top_block", params_top_block(blk_12b));
  // tx_6 returns to the pool; tx_7 came with blk_10 only and never passed the pool's checks, so it doesn't go to the pool
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(1));
  check_gw_native_balances(gw_native_balance_b, 0);

  events.push_back(event_visitor_settings(event_visitor_settings::set_txs_kept_by_block, true));
  ADD_CUSTOM_EVENT(events, tx_7); // delivered inside the block again
  events.push_back(event_visitor_settings(event_visitor_settings::set_txs_kept_by_block, false));
  MAKE_NEXT_BLOCK_TX_LIST(events, blk_13b, blk_12b, miner_acc, std::list<transaction>({ tx_6, tx_7 }));
  DO_CALLBACK_PARAMS(events, "check_top_block", params_top_block(blk_13b));
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(0));
  check_gw_native_balances(gw_native_balance_b, deposit_amount - TESTS_DEFAULT_FEE);

  return true;
}

//------------------------------------------------------------------------------

bool hard_fork_8_gw_input_composition::generate(std::vector<test_event_entry>& events) const
{
  // Test idea: starting from HF8 a tx that has a gw input must have gw inputs only, and all of them must name the same gw address.
  // case | inputs                                   | before HF8 | HF8+ (pool, main block, alt block)
  // -----+------------------------------------------+------------+-----------------------------------
  // M1   | ZC + gw address 1                        | accept     | reject
  // M2   | gw address 1 + gw address 2              | accept     | reject
  // M3   | gw address 1: native coins and asset A   | accept     | accept

  bool r = false;
  uint64_t ts = test_core_time::get_time();
  m_accounts.resize(TOTAL_ACCS_COUNT);
  account_base& miner_acc = m_accounts[MINER_ACC_IDX]; miner_acc.generate(); miner_acc.set_createtime(ts);
  account_base& alice_acc = m_accounts[ALICE_ACC_IDX]; alice_acc.generate(); alice_acc.set_createtime(ts);
  account_base& bob_acc   = m_accounts[BOB_ACC_IDX];   bob_acc.generate();   bob_acc.set_createtime(ts);
  const account_public_address& alice_addr = alice_acc.get_public_address();
  const account_public_address& bob_addr   = bob_acc.get_public_address();

  MAKE_GENESIS_BLOCK(events, blk_0, miner_acc, ts);
  DO_CALLBACK(events, "configure_core"); // default configure_core callback will initialize core runtime config with m_hardforks
  REWIND_BLOCKS_N(events, blk_0r, blk_0, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW + 1);
  MAKE_NEXT_BLOCK(events, blk_1, blk_0r, miner_acc);

  // tx_0: small ZC outputs to Alice
  transaction tx_0{};
  CHECK_AND_ASSERT_SUCCESS(construct_tx_with_many_outputs(m_hardforks, events, blk_1, miner_acc.get_keys(), alice_addr, MK_TEST_COINS(301), 10, TESTS_DEFAULT_FEE, tx_0));
  ADD_CUSTOM_EVENT(events, tx_0);
  MAKE_NEXT_BLOCK_TX1(events, blk_2, blk_1, miner_acc, tx_0);
  REWIND_BLOCKS_N(events, blk_2r, blk_2, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  // register two gw addresses
  // gw inputs of a tx are sorted by gw address, and before HF8 the nonce of a tx is checked against (and taken from) the gw address of its last gw input only;
  // make the address 2 the greater one, so M2 (which spends from both addresses) always uses the nonce of the address 2
  keypair gw_1_view  = keypair::generate();
  keypair gw_2_view  = keypair::generate();
  if (!(gw_1_view.pub < gw_2_view.pub))
    std::swap(gw_1_view, gw_2_view);
  const keypair gw_1_spend = keypair::generate();
  const keypair gw_2_spend = keypair::generate();
  gateway_address_descriptor_operation gwdo{};
  gateway_address_descriptor_operation_register gwdo_reg{};
  gwdo_reg.view_pub_key = gw_1_view.pub;
  CHECK_AND_ASSERT_TRUE(set_gw_descriptor_single_owner(gwdo_reg.descriptor, gw_1_spend.pub));
  gwdo.operation = gwdo_reg;
  MAKE_TX_EXTRA_ATTACH_FEE(events, tx_1, miner_acc, miner_acc, 0, CURRENCY_GATEWAY_ADDRESS_REGISTRATION_FEE, blk_2r, std::vector<extra_v>({ gwdo }), empty_attachment);
  MAKE_NEXT_BLOCK_TX1(events, blk_3, blk_2r, miner_acc, tx_1);
  gwdo_reg.view_pub_key = gw_2_view.pub;
  CHECK_AND_ASSERT_TRUE(set_gw_descriptor_single_owner(gwdo_reg.descriptor, gw_2_spend.pub));
  gwdo.operation = gwdo_reg;
  MAKE_TX_EXTRA_ATTACH_FEE(events, tx_2, miner_acc, miner_acc, 0, CURRENCY_GATEWAY_ADDRESS_REGISTRATION_FEE, blk_3, std::vector<extra_v>({ gwdo }), empty_attachment);
  MAKE_NEXT_BLOCK_TX1(events, blk_4, blk_3, miner_acc, tx_2);

  // register asset A (tx_3: Alice to herself)
  size_t current_hardfork_id = m_hardforks.get_the_most_recent_hardfork_id_for_height(get_block_height(blk_4));
  crypto::public_key asset_id{};
  std::vector<tx_destination_entry> destinations;
  transaction tx_3{};
  {
    asset_descriptor_base adb{};
    adb.total_max_supply = 420;
    adb.ticker = "GWIC";
    adb.full_name = "Gateway input composition";
    asset_descriptor_operation ado{};
    fill_ado_version_based_onhardfork(ado, current_hardfork_id);
    ado.opt_descriptor = adb;
    fill_adb_version_based_onhardfork(*ado.opt_descriptor, current_hardfork_id);
    ado.operation_type = ASSET_DESCRIPTOR_OPERATION_REGISTER;
    for(size_t i = 0; i < 12; ++i)
      destinations.emplace_back(10, alice_addr, null_pkey);
    destinations.emplace_back(MK_TEST_COINS(100), alice_addr);
    r = construct_tx_to_key(m_hardforks, events, tx_3, blk_4, alice_acc, destinations, TESTS_DEFAULT_FEE, 0, 0, std::vector<attachment_v>({ ado }));
    CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key failed");
    CHECK_AND_ASSERT_TRUE(get_type_in_variant_container(tx_3.extra, ado));
    CHECK_AND_ASSERT_TRUE(get_or_calculate_asset_id(ado, nullptr, &asset_id));
    ADD_CUSTOM_EVENT(events, tx_3);
  }
  MAKE_NEXT_BLOCK_TX_LIST(events, blk_5, blk_4, miner_acc, std::list<transaction>({ tx_3 }));
  REWIND_BLOCKS_N(events, blk_5r, blk_5, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  // Alice funds both gw addresses
  const uint64_t gw_1_native_balance = MK_TEST_COINS(13);
  const uint64_t gw_1_asset_balance  = 100;
  const uint64_t gw_2_native_balance = MK_TEST_COINS(13);
  destinations.clear();
  destinations.emplace_back(gw_1_native_balance, gw_1_view.pub);
  destinations.emplace_back(gw_1_asset_balance,  gw_1_view.pub, asset_id);
  destinations.emplace_back(gw_2_native_balance, gw_2_view.pub);
  transaction tx_4{};
  r = construct_tx_to_key(m_hardforks, events, tx_4, blk_5r, alice_acc, destinations);
  CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key failed");
  ADD_CUSTOM_EVENT(events, tx_4);
  MAKE_NEXT_BLOCK_TX_LIST(events, blk_6, blk_5r, miner_acc, std::list<transaction>({ tx_4 }));

  auto check_gw_balances = [&](uint64_t native_balance_1, uint64_t asset_balance_1, uint64_t native_balance_2) {
    DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ gw_1_view.pub, native_balance_1 }));
    DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ gw_1_view.pub, asset_balance_1, asset_id }));
    DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ gw_2_view.pub, native_balance_2 }));
  };
  check_gw_balances(gw_1_native_balance, gw_1_asset_balance, gw_2_native_balance);

  // ZC sources for M1: Alice's native coins for the fee
  std::unordered_map<crypto::public_key, uint64_t> amounts;
  amounts[native_coin_asset_id] = TESTS_DEFAULT_FEE;
  std::vector<tx_source_entry> sources_zc;
  r = fill_tx_sources(sources_zc, events, blk_6, alice_acc.get_keys(), amounts, 0, std::vector<tx_source_entry>(), fts_default);
  CHECK_AND_ASSERT_MES(r, false, "fill_tx_sources failed");
  std::unordered_map<crypto::public_key, uint64_t> found_amounts;
  get_sources_total_amount(sources_zc, found_amounts);
  const uint64_t change_native = found_amounts[native_coin_asset_id] - TESTS_DEFAULT_FEE;
  CHECK_AND_ASSERT_MES(change_native > 0, false, "no change for M1");

  REWIND_BLOCKS_N(events, blk_7, blk_6, miner_acc, 2); // rejected txs are tried in a block on top of it (main) and on top of blk_6 (alt, one block shorter than main)

  size_t tx_hardfork_id{};
  uint64_t tx_version = get_tx_version_and_hardfork_id(get_block_height(blk_7) + 1, m_hardforks, tx_hardfork_id);
  const bool hf8_rule_active = m_hardforks.is_hardfork_active_for_height(ZANO_HARDFORK_08, get_block_height(blk_7) + 1);

  epee::misc_utils::events_dispatcher ed_replace_fee_by_standard;
  ed_replace_fee_by_standard.SUBSCIRBE_EVENT<wde_construct_tx_before_prefix_hash_sealing>([&](const wde_construct_tx_before_prefix_hash_sealing& w){
    // replace autocalculated fee
    auto it = std::remove_if(w.tx->extra.begin(), w.tx->extra.end(), [](const payload_items_v& pi) { return pi.type() == typeid(zarcanum_tx_data_v1); });
    w.tx->extra.erase(it, w.tx->extra.end());
    w.tx->extra.push_back(zarcanum_tx_data_v1{ TESTS_DEFAULT_FEE });
  });

  auto gw_source = [](const crypto::public_key& gw_addr, const crypto::public_key& asset_id, uint64_t amount, uint64_t nonce) -> tx_source_entry {
    tx_source_entry tse{};
    tse.gateway_origin = gw_addr;
    tse.asset_id = asset_id;
    tse.amount = amount;
    tse.nonce = nonce;
    return tse;
  };

  // gw nonces: before HF8 all three txs are confirmed: M2 in blk_8, then M1 and M3 in blk_9; from HF8 only M3 is confirmed
  // M1 is the 1st spend of the address 1; M2 uses the nonce of the address 2 (its 1st spend, the nonce of the address 1 is not touched by M2);
  // M3 is the 2nd spend of the address 1 before HF8 (after M1), and the 1st one from HF8
  const uint64_t m1_nonce = CURRENCY_GATEWAY_ADDRESS_NONCE_STARTER;
  const uint64_t m2_nonce = CURRENCY_GATEWAY_ADDRESS_NONCE_STARTER;
  const uint64_t m3_nonce = hf8_rule_active ? CURRENCY_GATEWAY_ADDRESS_NONCE_STARTER : CURRENCY_GATEWAY_ADDRESS_NONCE_STARTER + 1;

  auto construct_gw_tx = [&](const std::vector<tx_source_entry>& sources, const std::vector<tx_destination_entry>& destinations, transaction& tx) -> bool {
    finalize_tx_param ftp{};
    ftp.tx_version = tx_version;
    ftp.tx_hardfork_id = tx_hardfork_id;
    ftp.sources = sources;
    ftp.prepared_destinations = destinations;
    ftp.shuffle = true;
    ftp.pevents_dispatcher = &ed_replace_fee_by_standard;
    finalized_tx ft{};
    CHECK_AND_ASSERT_MES(construct_tx(alice_acc.get_keys(), ftp, ft), false, "construct_tx failed");
    CHECK_AND_ASSERT_TRUE(sign_gw_inputs_in_tx([&](const crypto::public_key& gw_addr, crypto::secret_key& sec) -> bool {
      sec = gw_addr == gw_2_view.pub ? gw_2_spend.sec : gw_1_spend.sec;
      return true;
    }, ft.tx, ft.one_time_key));
    tx = ft.tx;
    return true;
  };

  // the tx is tried in the pool, in a main chain block on top of blk_7 and in an alt block on top of blk_6: all three must refuse it
  auto play_rejected_tx = [&](const transaction& tx) {
    DO_CALLBACK(events, "mark_invalid_tx");
    ADD_CUSTOM_EVENT(events, tx);
    events.push_back(event_visitor_settings(event_visitor_settings::set_txs_kept_by_block, true));
    ADD_CUSTOM_EVENT(events, tx);
    DO_CALLBACK(events, "mark_invalid_block");
    MAKE_NEXT_BLOCK_TX_LIST(events, blk_bad_main, blk_7, miner_acc, std::list<transaction>({ tx }));
    ADD_CUSTOM_EVENT(events, tx);
    DO_CALLBACK(events, "mark_invalid_block");
    MAKE_NEXT_BLOCK_TX_LIST(events, blk_bad_alt, blk_6, miner_acc, std::list<transaction>({ tx }));
    events.push_back(event_visitor_settings(event_visitor_settings::set_txs_kept_by_block, false));
    DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(0));
    DO_CALLBACK_PARAMS(events, "check_top_block", params_top_block(blk_7));
    check_gw_balances(gw_1_native_balance, gw_1_asset_balance, gw_2_native_balance);
  };

  // M1: Alice's ZC input pays the fee, a gw input of address 1 gives 7 units of A to Bob
  std::vector<tx_source_entry> sources = sources_zc;
  sources.push_back(gw_source(gw_1_view.pub, asset_id, 7, m1_nonce));
  destinations.clear();
  destinations.emplace_back(change_native,                    alice_addr);
  destinations.emplace_back(7,                                bob_addr,             asset_id);
  transaction tx_m1{};
  CHECK_AND_ASSERT_TRUE(construct_gw_tx(sources, destinations, tx_m1));

  // M2: native gw inputs of address 1 (covers the fee) and of address 2
  sources.clear();
  sources.push_back(gw_source(gw_1_view.pub, native_coin_asset_id, TESTS_DEFAULT_FEE + MK_TEST_COINS(1), m2_nonce));
  sources.push_back(gw_source(gw_2_view.pub, native_coin_asset_id, MK_TEST_COINS(1), m2_nonce));
  destinations.clear();
  destinations.emplace_back(MK_TEST_COINS(1),                 alice_addr);
  destinations.emplace_back(MK_TEST_COINS(1),                 alice_addr);
  transaction tx_m2{};
  CHECK_AND_ASSERT_TRUE(construct_gw_tx(sources, destinations, tx_m2));

  // M3: two gw inputs of address 1: native coins (covers the fee) and 5 units of A to Bob
  sources.clear();
  sources.push_back(gw_source(gw_1_view.pub, native_coin_asset_id, TESTS_DEFAULT_FEE + MK_TEST_COINS(1), m3_nonce));
  sources.push_back(gw_source(gw_1_view.pub, asset_id, 5, m3_nonce));
  destinations.clear();
  destinations.emplace_back(MK_TEST_COINS(1),                 alice_addr);
  destinations.emplace_back(5,                                bob_addr,             asset_id);
  transaction tx_m3{};
  CHECK_AND_ASSERT_TRUE(construct_gw_tx(sources, destinations, tx_m3));

  if (hf8_rule_active)
  {
    play_rejected_tx(tx_m1);
    play_rejected_tx(tx_m2);

    ADD_CUSTOM_EVENT(events, tx_m3);
    DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(1));
    MAKE_NEXT_BLOCK_TX_LIST(events, blk_8, blk_7, miner_acc, std::list<transaction>({ tx_m3 }));
  }
  else
  {
    // the pool tracks the nonce of every gw input of a tx, so M1 and M2 can't wait in the pool together (both carry the nonce 1 for the address 1):
    // M2 is confirmed first (it takes the nonce of the address 2 only), then M1 and M3 are confirmed one after another
    ADD_CUSTOM_EVENT(events, tx_m2);
    DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(1));
    MAKE_NEXT_BLOCK_TX_LIST(events, blk_8, blk_7, miner_acc, std::list<transaction>({ tx_m2 }));
    DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(0));

    ADD_CUSTOM_EVENT(events, tx_m1);
    ADD_CUSTOM_EVENT(events, tx_m3);
    DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(2));
    MAKE_NEXT_BLOCK_TX_LIST(events, blk_9, blk_8, miner_acc, std::list<transaction>({ tx_m1, tx_m3 }));
  }
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(0));

  const uint64_t gw_native_spend = TESTS_DEFAULT_FEE + MK_TEST_COINS(1); // native coins taken from gw address 1 by M2 and by M3
  if (hf8_rule_active)
  {
    check_gw_balances(gw_1_native_balance - gw_native_spend, gw_1_asset_balance - 5, gw_2_native_balance);
    DO_CALLBACK_PARAMS(events, "check_balance", params_check_balance(BOB_ACC_IDX, 5, asset_id, 0));
  }
  else
  {
    check_gw_balances(gw_1_native_balance - 2 * gw_native_spend, gw_1_asset_balance - 7 - 5, gw_2_native_balance - MK_TEST_COINS(1));
    DO_CALLBACK_PARAMS(events, "check_balance", params_check_balance(BOB_ACC_IDX, 7 + 5, asset_id, 0));
  }

  return true;
}

//------------------------------------------------------------------------------

bool hard_fork_6_gw_to_gw_transfer::generate(std::vector<test_event_entry>& events) const
{
  // Test idea: a tx with gw inputs and gw outputs only has no balance proof: each asset's input and output amounts must match (plus the fee, native coins),
  // and from HF8 its tx key is proven by the HF8 witness alone
  // case | tx                                                        | pool, main block | alt block
  // -----+-----------------------------------------------------------+------------------+---------------------------
  // G1   | asset A goes in, the same amount of asset B goes out      | reject           | accept, chain switch fails
  // G2   | the declared fee is 1 more than native inputs minus outs  | reject           | accept, chain switch fails
  // G3   | the declared fee is 1 less than native inputs minus outs  | reject           | accept, chain switch fails
  // G4   | balanced, but carries a zc_balance_proof                  | reject           | accept, chain switch fails
  // G5   | balanced, but carries a zc_gw_balance_proof               | reject           | accept, chain switch fails
  // G6   | HF8+ only: the HF8 witness signed with another key        | reject           | reject
  // then two balanced transfers with no proofs at all (controls): asset A with a native fee, and native coins only

  bool r = false;
  uint64_t ts = test_core_time::get_time();
  m_accounts.resize(TOTAL_ACCS_COUNT);
  account_base& miner_acc = m_accounts[MINER_ACC_IDX]; miner_acc.generate(); miner_acc.set_createtime(ts);
  account_base& alice_acc = m_accounts[ALICE_ACC_IDX]; alice_acc.generate(); alice_acc.set_createtime(ts);

  MAKE_GENESIS_BLOCK(events, blk_0, miner_acc, ts);
  DO_CALLBACK(events, "configure_core"); // default configure_core callback will initialize core runtime config with m_hardforks
  REWIND_BLOCKS_N(events, blk_0r, blk_0, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW + 1);

  // register two gw addresses (before anything else, as their fees need the premine outputs)
  const keypair gw_1_view  = keypair::generate();
  const keypair gw_1_spend = keypair::generate();
  const keypair gw_2_view  = keypair::generate();
  const keypair gw_2_spend = keypair::generate();
  gateway_address_descriptor_operation gwdo{};
  gateway_address_descriptor_operation_register gwdo_reg{};
  gwdo_reg.view_pub_key = gw_1_view.pub;
  CHECK_AND_ASSERT_TRUE(set_gw_descriptor_single_owner(gwdo_reg.descriptor, gw_1_spend.pub));
  gwdo.operation = gwdo_reg;
  MAKE_TX_EXTRA_ATTACH_FEE(events, tx_1, miner_acc, miner_acc, 0, CURRENCY_GATEWAY_ADDRESS_REGISTRATION_FEE, blk_0r, std::vector<extra_v>({ gwdo }), empty_attachment);
  MAKE_NEXT_BLOCK_TX1(events, blk_1, blk_0r, miner_acc, tx_1);
  gwdo_reg.view_pub_key = gw_2_view.pub;
  CHECK_AND_ASSERT_TRUE(set_gw_descriptor_single_owner(gwdo_reg.descriptor, gw_2_spend.pub));
  gwdo.operation = gwdo_reg;
  MAKE_TX_EXTRA_ATTACH_FEE(events, tx_2, miner_acc, miner_acc, 0, CURRENCY_GATEWAY_ADDRESS_REGISTRATION_FEE, blk_1, std::vector<extra_v>({ gwdo }), empty_attachment);
  MAKE_NEXT_BLOCK_TX1(events, blk_2, blk_1, miner_acc, tx_2);

  // fund Alice with two ZC outputs, one per asset registration: registering an asset needs ZC inputs, and the miner still has bare outputs
  transaction tx_3{};
  CHECK_AND_ASSERT_SUCCESS(construct_tx_with_many_outputs(m_hardforks, events, blk_2, miner_acc.get_keys(), alice_acc.get_public_address(), MK_TEST_COINS(40), 2, TESTS_DEFAULT_FEE, tx_3));
  ADD_CUSTOM_EVENT(events, tx_3);
  MAKE_NEXT_BLOCK_TX1(events, blk_3, blk_2, miner_acc, tx_3);
  REWIND_BLOCKS_N(events, blk_3r, blk_3, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  // Alice registers asset A, the whole emission goes to gw address 1 along with native coins (tx_4), then asset B, its emission goes to her (tx_5)
  const uint64_t gw_1_native_balance = MK_TEST_COINS(13);
  const uint64_t gw_1_asset_balance  = 100;
  size_t current_hardfork_id = m_hardforks.get_the_most_recent_hardfork_id_for_height(get_block_height(blk_3r));
  auto make_asset_register_op = [&](const std::string& ticker) -> asset_descriptor_operation {
    asset_descriptor_base adb{};
    adb.total_max_supply = 420;
    adb.ticker = ticker;
    adb.full_name = "Gateway to gateway";
    asset_descriptor_operation ado{};
    fill_ado_version_based_onhardfork(ado, current_hardfork_id);
    ado.opt_descriptor = adb;
    fill_adb_version_based_onhardfork(*ado.opt_descriptor, current_hardfork_id);
    ado.operation_type = ASSET_DESCRIPTOR_OPERATION_REGISTER;
    return ado;
  };

  crypto::public_key asset_a_id{};
  std::vector<tx_destination_entry> destinations;
  asset_descriptor_operation ado = make_asset_register_op("GWGWA");
  destinations.emplace_back(gw_1_asset_balance,  gw_1_view.pub, null_pkey);
  destinations.emplace_back(gw_1_native_balance, gw_1_view.pub);
  transaction tx_4{};
  r = construct_tx_to_key(m_hardforks, events, tx_4, blk_3r, alice_acc, destinations, TESTS_DEFAULT_FEE, 0, 0, std::vector<attachment_v>({ ado }));
  CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key failed");
  CHECK_AND_ASSERT_TRUE(get_type_in_variant_container(tx_4.extra, ado));
  CHECK_AND_ASSERT_TRUE(get_or_calculate_asset_id(ado, nullptr, &asset_a_id));
  ADD_CUSTOM_EVENT(events, tx_4);
  MAKE_NEXT_BLOCK_TX1(events, blk_4, blk_3r, miner_acc, tx_4);

  crypto::public_key asset_b_id{};
  ado = make_asset_register_op("GWGWB");
  destinations.clear();
  destinations.emplace_back(gw_1_asset_balance, alice_acc.get_public_address(), null_pkey);
  transaction tx_5{};
  r = construct_tx_to_key(m_hardforks, events, tx_5, blk_4, alice_acc, destinations, TESTS_DEFAULT_FEE, 0, 0, std::vector<attachment_v>({ ado }));
  CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key failed");
  CHECK_AND_ASSERT_TRUE(get_type_in_variant_container(tx_5.extra, ado));
  CHECK_AND_ASSERT_TRUE(get_or_calculate_asset_id(ado, nullptr, &asset_b_id));
  ADD_CUSTOM_EVENT(events, tx_5);
  MAKE_NEXT_BLOCK_TX1(events, blk_4b, blk_4, miner_acc, tx_5);

  auto check_gw_balances = [&](uint64_t native_balance_1, uint64_t asset_balance_1, uint64_t asset_balance_2) {
    DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ gw_1_view.pub, native_balance_1 }));
    DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ gw_1_view.pub, asset_balance_1, asset_a_id }));
    DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ gw_2_view.pub, asset_balance_2, asset_a_id }));
    DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ gw_2_view.pub, 0, asset_b_id }));
  };
  check_gw_balances(gw_1_native_balance, gw_1_asset_balance, 0);

  REWIND_BLOCKS_N(events, blk_5, blk_4b, miner_acc, 2); // bad txs are tried in a block on top of it (main) and on top of blk_4b (alt, one block shorter than main)

  size_t tx_hardfork_id{};
  uint64_t tx_version = get_tx_version_and_hardfork_id(get_block_height(blk_5) + 1, m_hardforks, tx_hardfork_id);
  const bool hf8_active = m_hardforks.is_hardfork_active_for_height(ZANO_HARDFORK_08, get_block_height(blk_5) + 1);
  DO_CALLBACK_PARAMS(events, hf8_active ? "check_hardfork_active" : "check_hardfork_inactive", static_cast<size_t>(ZANO_HARDFORK_08));

  const uint64_t gw_tx_fee = 2 * TESTS_DEFAULT_FEE; // G3 declares gw_tx_fee - 1, which must still pass the pool's minimum fee
  auto set_declared_fee = [](transaction& tx, uint64_t fee) {
    auto it = std::remove_if(tx.extra.begin(), tx.extra.end(), [](const payload_items_v& pi) { return pi.type() == typeid(zarcanum_tx_data_v1); });
    tx.extra.erase(it, tx.extra.end());
    tx.extra.push_back(zarcanum_tx_data_v1{ fee });
  };

  epee::misc_utils::events_dispatcher ed_replace_fee;
  ed_replace_fee.SUBSCIRBE_EVENT<wde_construct_tx_before_prefix_hash_sealing>([&](const wde_construct_tx_before_prefix_hash_sealing& w){
    set_declared_fee(*w.tx, gw_tx_fee); // replace autocalculated fee
  });

  auto gw_source = [](const crypto::public_key& gw_addr, const crypto::public_key& asset_id, uint64_t amount) -> tx_source_entry {
    tx_source_entry tse{};
    tse.gateway_origin = gw_addr;
    tse.asset_id = asset_id;
    tse.amount = amount;
    return tse;
  };

  const uint64_t transfer_amount = 5;
  std::vector<tx_source_entry> sources;
  sources.push_back(gw_source(gw_1_view.pub, native_coin_asset_id, gw_tx_fee));
  sources.push_back(gw_source(gw_1_view.pub, asset_a_id, transfer_amount));
  std::vector<tx_destination_entry> balanced_destinations;
  balanced_destinations.emplace_back(transfer_amount, gw_2_view.pub, asset_a_id);

  // patch_tx is applied to the constructed (balanced) tx before its gw inputs are signed;
  // gw_nonce is the nonce the gw address 1 expects next: none of the bad txs is ever confirmed, so each of them is its first spend
  auto construct_gw_to_gw_tx = [&](const std::function<void(transaction&)>& patch_tx, transaction& tx, uint64_t gw_nonce = CURRENCY_GATEWAY_ADDRESS_NONCE_STARTER) -> bool {
    finalize_tx_param ftp{};
    ftp.tx_version = tx_version;
    ftp.tx_hardfork_id = tx_hardfork_id;
    ftp.sources = sources;
    for (auto& src : ftp.sources)
      src.nonce = gw_nonce;
    ftp.prepared_destinations = balanced_destinations;
    ftp.shuffle = true;
    ftp.pevents_dispatcher = &ed_replace_fee;
    finalized_tx ft{};
    CHECK_AND_ASSERT_MES(construct_tx(miner_acc.get_keys(), ftp, ft), false, "construct_tx failed");
    CHECK_AND_ASSERT_TRUE(ft.tx.proofs.empty());
    tx = ft.tx;
    if (patch_tx)
      patch_tx(tx);
    CHECK_AND_ASSERT_TRUE(sign_gw_inputs_in_tx([&](const crypto::public_key&, crypto::secret_key& sec) -> bool { sec = gw_1_spend.sec; return true; }, tx, ft.one_time_key));
    return true;
  };

  // a bad tx is tried in the pool, in a main chain block on top of blk_5 and in an alt block on top of blk_4b;
  // if the alt block is accepted, two more empty alt blocks trigger a chain switch, which must fail and leave the main chain and gw balances intact;
  // the tx never gets into the pool, as it comes with blocks only
  auto play_bad_tx = [&](const transaction& tx, bool alt_accepts) {
    DO_CALLBACK(events, "mark_invalid_tx");
    ADD_CUSTOM_EVENT(events, tx);
    events.push_back(event_visitor_settings(event_visitor_settings::set_txs_kept_by_block, true));
    ADD_CUSTOM_EVENT(events, tx);
    DO_CALLBACK(events, "mark_invalid_block");
    MAKE_NEXT_BLOCK_TX_LIST(events, blk_bad_main, blk_5, miner_acc, std::list<transaction>({ tx }));
    ADD_CUSTOM_EVENT(events, tx);
    if (alt_accepts)
    {
      MAKE_NEXT_BLOCK_TX_LIST(events, blk_bad_alt, blk_4b, miner_acc, std::list<transaction>({ tx }));
      MAKE_NEXT_BLOCK(events, blk_bad_alt_2, blk_bad_alt, miner_acc);
      DO_CALLBACK(events, "mark_invalid_block");
      MAKE_NEXT_BLOCK(events, blk_bad_alt_3, blk_bad_alt_2, miner_acc);
    }
    else
    {
      DO_CALLBACK(events, "mark_invalid_block");
      MAKE_NEXT_BLOCK_TX_LIST(events, blk_bad_alt, blk_4b, miner_acc, std::list<transaction>({ tx }));
    }
    events.push_back(event_visitor_settings(event_visitor_settings::set_txs_kept_by_block, false));
    DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(0));
    DO_CALLBACK_PARAMS(events, "check_top_block", params_top_block(blk_5));
    check_gw_balances(gw_1_native_balance, gw_1_asset_balance, 0);
  };

  transaction tx{};

  // G1
  CHECK_AND_ASSERT_TRUE(construct_gw_to_gw_tx([&](transaction& tx) {
    boost::get<tx_out_gateway>(tx.vout.front()).asset_id = (crypto::c_scalar_1div8 * crypto::point_t(asset_b_id)).to_public_key();
  }, tx));
  play_bad_tx(tx, true);

  // G2
  CHECK_AND_ASSERT_TRUE(construct_gw_to_gw_tx([&](transaction& tx) { set_declared_fee(tx, gw_tx_fee + 1); }, tx));
  play_bad_tx(tx, true);

  // G3
  CHECK_AND_ASSERT_TRUE(construct_gw_to_gw_tx([&](transaction& tx) { set_declared_fee(tx, gw_tx_fee - 1); }, tx));
  play_bad_tx(tx, true);

  // G4
  CHECK_AND_ASSERT_TRUE(construct_gw_to_gw_tx([](transaction& tx) { tx.proofs.push_back(zc_balance_proof{}); }, tx));
  play_bad_tx(tx, true);

  // G5
  CHECK_AND_ASSERT_TRUE(construct_gw_to_gw_tx([](transaction& tx) { tx.proofs.push_back(zc_gw_balance_proof{}); }, tx));
  play_bad_tx(tx, true);

  if (hf8_active)
  {
    // G6
    CHECK_AND_ASSERT_TRUE(construct_gw_to_gw_tx(nullptr, tx));
    tx.proofs_witness.assign(1, crypto::generic_schnorr_sig_s{});
    CHECK_AND_ASSERT_TRUE(crypto::generate_schnorr_sig(crypto::hash_helper_t::h(std::string("not a witness")), keypair::generate().sec, tx.proofs_witness[0]));
    play_bad_tx(tx, false);
  }

  // control: asset A
  CHECK_AND_ASSERT_TRUE(construct_gw_to_gw_tx(nullptr, tx));
  ADD_CUSTOM_EVENT(events, tx);
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(1));
  MAKE_NEXT_BLOCK_TX1(events, blk_6, blk_5, miner_acc, tx);
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(0));
  check_gw_balances(gw_1_native_balance - gw_tx_fee, gw_1_asset_balance - transfer_amount, transfer_amount);

  // control: native coins only
  const uint64_t native_transfer_amount = MK_TEST_COINS(3);
  sources.clear();
  sources.push_back(gw_source(gw_1_view.pub, native_coin_asset_id, native_transfer_amount + gw_tx_fee));
  balanced_destinations.clear();
  balanced_destinations.emplace_back(native_transfer_amount, gw_2_view.pub);
  CHECK_AND_ASSERT_TRUE(construct_gw_to_gw_tx(nullptr, tx, CURRENCY_GATEWAY_ADDRESS_NONCE_STARTER + 1));
  ADD_CUSTOM_EVENT(events, tx);
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(1));
  MAKE_NEXT_BLOCK_TX1(events, blk_7, blk_6, miner_acc, tx);
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(0));
  check_gw_balances(gw_1_native_balance - native_transfer_amount - 2 * gw_tx_fee, gw_1_asset_balance - transfer_amount, transfer_amount);
  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ gw_2_view.pub, native_transfer_amount }));

  return true;
}

//------------------------------------------------------------------------------

bool hard_fork_6_gw_multisig::generate(std::vector<test_event_entry>& events) const
{
  // Test idea: a 2-of-3 gw address (owner keys: #0 Schnorr, #1 ETH, #2 SLH-DSA) is spent and updated by any 2 of its owners, and only so;
  // gw address B is another gw address with a single owner
  // case | tx                                                              | expected
  // -----+-----------------------------------------------------------------+---------------------------
  // R1   | register a descriptor without an SLH-DSA owner key              | reject: pool, block
  // R2   | register a descriptor with the same owner key twice             | reject: pool, block
  // S1   | spend signed by #0                                              | reject: pool, block
  // S2   | spend signed by #2, #0                                          | reject: pool, block
  // S3   | spend signed by #0, #0                                          | reject: pool, block
  // S4   | spend signed by #0, #3                                          | reject: pool, block
  // S5   | spend signed by a non-owner as #0, and #1                       | reject: pool, block
  // S6   | spend signed by #1, #2                                          | accept
  // S7   | spend signed by #0, #1                                          | accept
  // U1   | update to 1-of-2 (new Schnorr #0, SLH-DSA #1), signed by #0     | reject: pool, block
  // U2   | the same update, signed by #0, #2 over the transfer hash        | reject: pool, block
  // U3   | the same update with no gw input, paid by Alice's ZC input      | reject: pool, block
  // U4   | the same update, spends from gw address B, signed by B's owner  | reject: pool, block
  // U5   | the same update, signed by #0, #2                               | accept
  // S8   | spend signed by the previous #0, #1                             | reject: pool, block
  // S9   | spend signed by the new #0                                      | accept

  bool r = false;
  uint64_t ts = test_core_time::get_time();
  m_accounts.resize(TOTAL_ACCS_COUNT);
  account_base& miner_acc = m_accounts[MINER_ACC_IDX]; miner_acc.generate(); miner_acc.set_createtime(ts);
  account_base& alice_acc = m_accounts[ALICE_ACC_IDX]; alice_acc.generate(); alice_acc.set_createtime(ts);

  MAKE_GENESIS_BLOCK(events, blk_0, miner_acc, ts);
  DO_CALLBACK(events, "configure_core"); // default configure_core callback will initialize core runtime config with m_hardforks
  REWIND_BLOCKS_N(events, blk_0r, blk_0, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW + 1);

  const keypair gw_view = keypair::generate();
  const keypair owner_0 = keypair::generate();
  crypto::eth_secret_key owner_1_sec{};
  crypto::eth_public_key owner_1_pub{};
  CHECK_AND_ASSERT_TRUE(crypto::generate_eth_key_pair(owner_1_sec, owner_1_pub));
  crypto::slh_dsa_secret_key owner_2_sec{};
  crypto::slh_dsa_public_key owner_2_pub{};
  CHECK_AND_ASSERT_TRUE(crypto::generate_slh_dsa_keypair(owner_2_sec, owner_2_pub));
  const gw_owner_signer signer_0{ 0, owner_0.sec };
  const gw_owner_signer signer_1{ 1, owner_1_sec };
  const gw_owner_signer signer_2{ 2, owner_2_sec };

  auto play_rejected_tx = [&](const transaction& tx, const block& top_block) {
    DO_CALLBACK(events, "mark_invalid_tx");
    ADD_CUSTOM_EVENT(events, tx);
    events.push_back(event_visitor_settings(event_visitor_settings::set_txs_kept_by_block, true));
    ADD_CUSTOM_EVENT(events, tx);
    DO_CALLBACK(events, "mark_invalid_block");
    MAKE_NEXT_BLOCK_TX_LIST(events, blk_rejected, top_block, miner_acc, std::list<transaction>({ tx }));
    events.push_back(event_visitor_settings(event_visitor_settings::set_txs_kept_by_block, false));
    DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(0));
    DO_CALLBACK_PARAMS(events, "check_top_block", params_top_block(top_block));
  };

  auto construct_gw_register_tx = [&](const gateway_address_descriptor_base& descriptor, transaction& tx) -> bool {
    gateway_address_descriptor_operation_register gwdo_reg{};
    gwdo_reg.view_pub_key = gw_view.pub;
    gwdo_reg.descriptor = descriptor;
    gateway_address_descriptor_operation gwdo{};
    gwdo.operation = gwdo_reg;
    CHECK_AND_ASSERT_MES(construct_tx_to_key(generator.get_hardforks(), events, tx, blk_0r, miner_acc, miner_acc, 0, CURRENCY_GATEWAY_ADDRESS_REGISTRATION_FEE, 0,
      generator.last_tx_generated_secret_key, CURRENCY_TO_KEY_OUT_RELAXED, std::vector<extra_v>({ gwdo }), empty_attachment), false, "construct_tx_to_key failed");
    return true;
  };

  gateway_address_descriptor_base gadb{};
  gadb.minimum_sigs = 1;
  transaction tx{};

  // R1
  gadb.owner_keys = { owner_0.pub, keypair::generate().pub };
  CHECK_AND_ASSERT_TRUE(construct_gw_register_tx(gadb, tx));
  play_rejected_tx(tx, blk_0r);

  // R2
  gadb.owner_keys = { owner_0.pub, owner_0.pub, owner_2_pub };
  CHECK_AND_ASSERT_TRUE(construct_gw_register_tx(gadb, tx));
  play_rejected_tx(tx, blk_0r);

  gadb.owner_keys = { owner_0.pub, owner_1_pub, owner_2_pub };
  gadb.minimum_sigs = 2;
  transaction tx_reg{};
  CHECK_AND_ASSERT_TRUE(construct_gw_register_tx(gadb, tx_reg));
  ADD_CUSTOM_EVENT(events, tx_reg);
  MAKE_NEXT_BLOCK_TX1(events, blk_1, blk_0r, miner_acc, tx_reg);

  const keypair gw_b_view  = keypair::generate();
  const keypair gw_b_owner = keypair::generate();
  gateway_address_descriptor_operation_register gwdo_reg_b{};
  gwdo_reg_b.view_pub_key = gw_b_view.pub;
  CHECK_AND_ASSERT_TRUE(set_gw_descriptor_single_owner(gwdo_reg_b.descriptor, gw_b_owner.pub));
  gateway_address_descriptor_operation gwdo_b{};
  gwdo_b.operation = gwdo_reg_b;
  MAKE_TX_EXTRA_ATTACH_FEE(events, tx_reg_b, miner_acc, miner_acc, 0, CURRENCY_GATEWAY_ADDRESS_REGISTRATION_FEE, blk_1, std::vector<extra_v>({ gwdo_b }), empty_attachment);
  MAKE_NEXT_BLOCK_TX1(events, blk_1b, blk_1, miner_acc, tx_reg_b);

  uint64_t gw_balance = MK_TEST_COINS(10);
  const uint64_t gw_b_balance = MK_TEST_COINS(10);
  std::vector<tx_destination_entry> fund_destinations;
  fund_destinations.emplace_back(gw_balance, gw_view.pub);
  transaction tx_fund{};
  r = construct_tx_to_key(m_hardforks, events, tx_fund, blk_1b, miner_acc, fund_destinations);
  CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key failed");
  ADD_CUSTOM_EVENT(events, tx_fund);
  MAKE_NEXT_BLOCK_TX1(events, blk_2, blk_1b, miner_acc, tx_fund);

  fund_destinations.clear();
  fund_destinations.emplace_back(gw_b_balance, gw_b_view.pub);
  transaction tx_fund_b{};
  r = construct_tx_to_key(m_hardforks, events, tx_fund_b, blk_2, miner_acc, fund_destinations);
  CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key failed");
  ADD_CUSTOM_EVENT(events, tx_fund_b);
  MAKE_NEXT_BLOCK_TX1(events, blk_2b, blk_2, miner_acc, tx_fund_b);

  // Alice's ZC outputs need the HF4 minimum coinage before she can spend them (U3)
  MAKE_TX(events, tx_alice, miner_acc, alice_acc, MK_TEST_COINS(20), blk_2b);
  MAKE_NEXT_BLOCK_TX1(events, blk_2c, blk_2b, miner_acc, tx_alice);
  REWIND_BLOCKS_N(events, blk_2r, blk_2c, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);
  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ gw_view.pub, gw_balance }));
  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ gw_b_view.pub, gw_b_balance }));

  // gw-only self-transfer: the whole native balance of the gw address goes back to it, minus the fee
  uint64_t gw_nonce = CURRENCY_GATEWAY_ADDRESS_NONCE_STARTER;
  auto construct_gw_spend_tx = [&](const block& top_block, const std::vector<extra_v>& extra, transaction& tx, crypto::secret_key& tx_key) -> bool {
    tx_source_entry tse{};
    tse.gateway_origin = gw_view.pub;
    tse.asset_id = native_coin_asset_id;
    tse.amount = gw_balance;
    tse.nonce = gw_nonce;
    std::vector<tx_destination_entry> destinations;
    destinations.emplace_back(gw_balance - TESTS_DEFAULT_FEE, gw_view.pub);
    size_t tx_hardfork_id{};
    uint64_t tx_version = get_tx_version_and_hardfork_id(get_block_height(top_block) + 1, m_hardforks, tx_hardfork_id);
    CHECK_AND_ASSERT_MES(construct_tx(account_keys{}, std::vector<tx_source_entry>({ tse }), destinations, extra, empty_attachment, tx, tx_version, tx_hardfork_id, tx_key, 0), false, "construct_tx failed");
    return true;
  };

  auto make_gw_spend_tx = [&](const block& top_block, const std::vector<gw_owner_signer>& signers, transaction& tx) -> bool {
    crypto::secret_key tx_key{};
    CHECK_AND_ASSERT_TRUE(construct_gw_spend_tx(top_block, empty_extra, tx, tx_key));
    CHECK_AND_ASSERT_TRUE(sign_gw_inputs_in_tx_multisig(tx, tx_key, signers));
    return true;
  };

  auto play_accepted_tx = [&](const transaction& tx) {
    ADD_CUSTOM_EVENT(events, tx);
    DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(1));
    gw_balance -= TESTS_DEFAULT_FEE;
    ++gw_nonce;
  };

  // S1
  CHECK_AND_ASSERT_TRUE(make_gw_spend_tx(blk_2r, { signer_0 }, tx));
  play_rejected_tx(tx, blk_2r);

  // S2
  CHECK_AND_ASSERT_TRUE(make_gw_spend_tx(blk_2r, { signer_2, signer_0 }, tx));
  play_rejected_tx(tx, blk_2r);

  // S3
  CHECK_AND_ASSERT_TRUE(make_gw_spend_tx(blk_2r, { signer_0, signer_0 }, tx));
  play_rejected_tx(tx, blk_2r);

  // S4
  CHECK_AND_ASSERT_TRUE(make_gw_spend_tx(blk_2r, { signer_0, gw_owner_signer{ 3, keypair::generate().sec } }, tx));
  play_rejected_tx(tx, blk_2r);

  // S5
  CHECK_AND_ASSERT_TRUE(make_gw_spend_tx(blk_2r, { gw_owner_signer{ 0, keypair::generate().sec }, signer_1 }, tx));
  play_rejected_tx(tx, blk_2r);

  // S6
  CHECK_AND_ASSERT_TRUE(make_gw_spend_tx(blk_2r, { signer_1, signer_2 }, tx));
  play_accepted_tx(tx);
  MAKE_NEXT_BLOCK_TX1(events, blk_3, blk_2r, miner_acc, tx);
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(0));
  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ gw_view.pub, gw_balance }));

  // S7
  CHECK_AND_ASSERT_TRUE(make_gw_spend_tx(blk_3, { signer_0, signer_1 }, tx));
  play_accepted_tx(tx);
  MAKE_NEXT_BLOCK_TX1(events, blk_4, blk_3, miner_acc, tx);
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(0));
  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ gw_view.pub, gw_balance }));

  const keypair owner_0_new = keypair::generate();
  gateway_address_descriptor_operation_update gwdo_upd{};
  gwdo_upd.address_id = gw_view.pub;
  gwdo_upd.descriptor.owner_keys = { owner_0_new.pub, owner_2_pub };
  gwdo_upd.descriptor.minimum_sigs = 1;
  gateway_address_descriptor_operation gwdo{};
  gwdo.operation = gwdo_upd;

  auto make_gw_update_tx = [&](const std::vector<gw_owner_signer>& signers, transaction& tx) -> bool {
    crypto::secret_key tx_key{};
    CHECK_AND_ASSERT_TRUE(construct_gw_spend_tx(blk_4, std::vector<extra_v>({ gwdo }), tx, tx_key));
    CHECK_AND_ASSERT_TRUE(sign_gw_inputs_in_tx_multisig(tx, tx_key, signers));
    return true;
  };

  // U1
  CHECK_AND_ASSERT_TRUE(make_gw_update_tx({ signer_0 }, tx));
  play_rejected_tx(tx, blk_4);

  // U2
  {
    crypto::secret_key tx_key{};
    CHECK_AND_ASSERT_TRUE(construct_gw_spend_tx(blk_4, std::vector<extra_v>({ gwdo }), tx, tx_key));
    const crypto::hash transfer_hash = crypto::hash_helper_t::h(CRYPTO_HDS_GW_INPUT_SIGNATURE, prepare_prefix_hash_for_sign(tx, 0, get_transaction_hash(tx)));
    CHECK_AND_ASSERT_TRUE(generate_gw_owner_multisig(transfer_hash, { signer_0, signer_2 }, boost::get<gateway_sig>(tx.signatures[0]).multisig));
    CHECK_AND_ASSERT_MES(generate_transacion_proofs_witness(tx, tx_key), false, "generate_transacion_proofs_witness failed");
    play_rejected_tx(tx, blk_4);
  }

  // U3
  {
    std::vector<tx_source_entry> sources;
    uint64_t alice_amount = 0;
    r = fill_tx_sources(sources, events, blk_4, alice_acc.get_keys(), TESTS_DEFAULT_FEE, 0, std::vector<tx_source_entry>(), fts_default, &alice_amount);
    CHECK_AND_ASSERT_MES(r, false, "fill_tx_sources failed");
    std::vector<tx_destination_entry> destinations;
    destinations.emplace_back(MK_TEST_COINS(1), alice_acc.get_public_address());
    destinations.emplace_back(alice_amount - MK_TEST_COINS(1) - TESTS_DEFAULT_FEE, alice_acc.get_public_address());
    size_t tx_hardfork_id{};
    uint64_t tx_version = get_tx_version_and_hardfork_id(get_block_height(blk_4) + 1, m_hardforks, tx_hardfork_id);
    crypto::secret_key tx_key{};
    r = construct_tx(alice_acc.get_keys(), sources, destinations, std::vector<extra_v>({ gwdo }), empty_attachment, tx, tx_version, tx_hardfork_id, tx_key, 0);
    CHECK_AND_ASSERT_MES(r, false, "construct_tx failed");
    CHECK_AND_ASSERT_EQ(count_type_in_variant_container<txin_gateway>(tx.vin), 0);
    play_rejected_tx(tx, blk_4);
  }

  // U4
  {
    tx_source_entry tse{};
    tse.gateway_origin = gw_b_view.pub;
    tse.asset_id = native_coin_asset_id;
    tse.amount = gw_b_balance;
    tse.nonce = CURRENCY_GATEWAY_ADDRESS_NONCE_STARTER;
    std::vector<tx_destination_entry> destinations;
    destinations.emplace_back(gw_b_balance - TESTS_DEFAULT_FEE, gw_b_view.pub);
    size_t tx_hardfork_id{};
    uint64_t tx_version = get_tx_version_and_hardfork_id(get_block_height(blk_4) + 1, m_hardforks, tx_hardfork_id);
    crypto::secret_key tx_key{};
    r = construct_tx(account_keys{}, std::vector<tx_source_entry>({ tse }), destinations, std::vector<extra_v>({ gwdo }), empty_attachment, tx, tx_version, tx_hardfork_id, tx_key, 0);
    CHECK_AND_ASSERT_MES(r, false, "construct_tx failed");
    CHECK_AND_ASSERT_TRUE(sign_gw_inputs_in_tx_multisig(tx, tx_key, { gw_owner_signer{ 0, gw_b_owner.sec } }));
    play_rejected_tx(tx, blk_4);
  }

  // U5
  CHECK_AND_ASSERT_TRUE(make_gw_update_tx({ signer_0, signer_2 }, tx));
  play_accepted_tx(tx);
  MAKE_NEXT_BLOCK_TX1(events, blk_5, blk_4, miner_acc, tx);
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(0));
  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ gw_view.pub, gw_balance }));

  // S8
  CHECK_AND_ASSERT_TRUE(make_gw_spend_tx(blk_5, { signer_0, signer_1 }, tx));
  play_rejected_tx(tx, blk_5);

  // S9
  CHECK_AND_ASSERT_TRUE(make_gw_spend_tx(blk_5, { gw_owner_signer{ 0, owner_0_new.sec } }, tx));
  play_accepted_tx(tx);
  MAKE_NEXT_BLOCK_TX1(events, blk_6, blk_5, miner_acc, tx);
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(0));
  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ gw_view.pub, gw_balance }));

  return true;
}

//------------------------------------------------------------------------------

bool hard_fork_6_gw_mixed_tx_multisig::generate(std::vector<test_event_entry>& events) const
{
  // Test idea: before HF8 a gw transfer may mix gw inputs with ZC inputs and gw outputs with ZC outputs; in such a tx a gw input
  // with an empty multisig uses the closest preceding multisig, which must belong to a gw input of the same gw address
  // case | inputs                                 | multisig                               | expected
  // -----+----------------------------------------+----------------------------------------+---------------------
  // X1   | ZC, gw address 1                       | none                                   | reject: pool, block
  // X2   | ZC, gw address 1, gw address 2         | gw address 1 only                      | reject: pool, block
  // X3   | ZC, gw address 1, gw address 1         | the 1st gw input only                  | accept
  // every tx pays to Bob (ZC), to gw address 2 (gw output) or both, plus Alice's change

  bool r = false;
  uint64_t ts = test_core_time::get_time();
  m_accounts.resize(TOTAL_ACCS_COUNT);
  account_base& miner_acc = m_accounts[MINER_ACC_IDX]; miner_acc.generate(); miner_acc.set_createtime(ts);
  account_base& alice_acc = m_accounts[ALICE_ACC_IDX]; alice_acc.generate(); alice_acc.set_createtime(ts);
  account_base& bob_acc   = m_accounts[BOB_ACC_IDX];   bob_acc.generate();   bob_acc.set_createtime(ts);

  MAKE_GENESIS_BLOCK(events, blk_0, miner_acc, ts);
  DO_CALLBACK(events, "configure_core"); // default configure_core callback will initialize core runtime config with m_hardforks
  REWIND_BLOCKS_N(events, blk_0r, blk_0, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW + 1);

  // gw inputs are sorted by gw address: make address 1 the smaller one, so in X2 its input precedes the input of address 2
  keypair gw_1_view = keypair::generate();
  keypair gw_2_view = keypair::generate();
  if (!(gw_1_view.pub < gw_2_view.pub))
    std::swap(gw_1_view, gw_2_view);
  const keypair gw_1_spend = keypair::generate();
  const keypair gw_2_spend = keypair::generate();
  const uint64_t gw_initial_balance = MK_TEST_COINS(10);

  // register and fund both gw addresses (before anything else, as the registration fees need the premine outputs)
  gateway_address_descriptor_operation gwdo{};
  gateway_address_descriptor_operation_register gwdo_reg{};
  gwdo_reg.view_pub_key = gw_1_view.pub;
  CHECK_AND_ASSERT_TRUE(set_gw_descriptor_single_owner(gwdo_reg.descriptor, gw_1_spend.pub));
  gwdo.operation = gwdo_reg;
  MAKE_TX_EXTRA_ATTACH_FEE(events, tx_1, miner_acc, miner_acc, 0, CURRENCY_GATEWAY_ADDRESS_REGISTRATION_FEE, blk_0r, std::vector<extra_v>({ gwdo }), empty_attachment);
  MAKE_NEXT_BLOCK_TX1(events, blk_1, blk_0r, miner_acc, tx_1);
  gwdo_reg.view_pub_key = gw_2_view.pub;
  CHECK_AND_ASSERT_TRUE(set_gw_descriptor_single_owner(gwdo_reg.descriptor, gw_2_spend.pub));
  gwdo.operation = gwdo_reg;
  MAKE_TX_EXTRA_ATTACH_FEE(events, tx_2, miner_acc, miner_acc, 0, CURRENCY_GATEWAY_ADDRESS_REGISTRATION_FEE, blk_1, std::vector<extra_v>({ gwdo }), empty_attachment);
  MAKE_NEXT_BLOCK_TX1(events, blk_2, blk_1, miner_acc, tx_2);

  std::vector<tx_destination_entry> destinations;
  destinations.emplace_back(gw_initial_balance, gw_1_view.pub);
  transaction tx_3{};
  r = construct_tx_to_key(m_hardforks, events, tx_3, blk_2, miner_acc, destinations);
  CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key failed");
  ADD_CUSTOM_EVENT(events, tx_3);
  MAKE_NEXT_BLOCK_TX1(events, blk_3, blk_2, miner_acc, tx_3);

  destinations.clear();
  destinations.emplace_back(gw_initial_balance, gw_2_view.pub);
  transaction tx_4{};
  r = construct_tx_to_key(m_hardforks, events, tx_4, blk_3, miner_acc, destinations);
  CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key failed");
  ADD_CUSTOM_EVENT(events, tx_4);
  MAKE_NEXT_BLOCK_TX1(events, blk_4, blk_3, miner_acc, tx_4);

  // Alice gets several ZC outputs, one per case: at gen time a rejected tx delivered with a block still counts as a spend of its inputs;
  // the outputs need the HF4 minimum coinage before she can spend them
  transaction tx_5{};
  CHECK_AND_ASSERT_SUCCESS(construct_tx_with_many_outputs(m_hardforks, events, blk_4, miner_acc.get_keys(), alice_acc.get_public_address(), MK_TEST_COINS(30), 5, TESTS_DEFAULT_FEE, tx_5));
  ADD_CUSTOM_EVENT(events, tx_5);
  MAKE_NEXT_BLOCK_TX1(events, blk_5, blk_4, miner_acc, tx_5);
  REWIND_BLOCKS_N(events, blk_5r, blk_5, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ gw_1_view.pub, gw_initial_balance }));
  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ gw_2_view.pub, gw_initial_balance }));

  auto gw_source = [](const keypair& gw_view, uint64_t amount) -> tx_source_entry {
    tx_source_entry tse{};
    tse.gateway_origin = gw_view.pub;
    tse.asset_id = native_coin_asset_id;
    tse.amount = amount;
    tse.nonce = CURRENCY_GATEWAY_ADDRESS_NONCE_STARTER;
    return tse;
  };

  // Alice's ZC input pays the fee; gw_signers: gw view pub -> spend secret of the gw addresses whose 1st gw input is signed
  auto construct_mixed_tx = [&](const std::vector<tx_source_entry>& gw_sources, const std::vector<tx_destination_entry>& mixed_destinations,
    const std::map<crypto::public_key, crypto::secret_key>& gw_signers, transaction& tx) -> bool {
    std::vector<tx_source_entry> sources;
    uint64_t alice_amount = 0;
    CHECK_AND_ASSERT_MES(fill_tx_sources(sources, events, blk_5r, alice_acc.get_keys(), TESTS_DEFAULT_FEE, 0, std::vector<tx_source_entry>(), fts_default, &alice_amount), false, "fill_tx_sources failed");
    uint64_t gw_amount = 0;
    for(const tx_source_entry& tse : gw_sources)
    {
      sources.push_back(tse);
      gw_amount += tse.amount;
    }
    std::vector<tx_destination_entry> all_destinations = mixed_destinations;
    uint64_t destinations_amount = 0;
    for(const tx_destination_entry& de : mixed_destinations)
      destinations_amount += de.amount;
    CHECK_AND_ASSERT_MES(alice_amount + gw_amount > destinations_amount + TESTS_DEFAULT_FEE, false, "inputs don't cover the destinations and the fee");
    all_destinations.emplace_back(alice_amount + gw_amount - destinations_amount - TESTS_DEFAULT_FEE, alice_acc.get_public_address());

    size_t tx_hardfork_id{};
    uint64_t tx_version = get_tx_version_and_hardfork_id(get_block_height(blk_5r) + 1, m_hardforks, tx_hardfork_id);
    crypto::secret_key tx_key{};
    CHECK_AND_ASSERT_MES(construct_tx(alice_acc.get_keys(), sources, all_destinations, empty_extra, empty_attachment, tx, tx_version, tx_hardfork_id, tx_key, 0), false, "construct_tx failed");
    CHECK_AND_ASSERT_EQ(count_type_in_variant_container<txin_zc_input>(tx.vin), 1);

    std::set<crypto::public_key> signed_gw_addresses;
    CHECK_AND_ASSERT_TRUE(sign_gw_inputs_in_tx([&](const crypto::public_key& gw_addr, crypto::secret_key& sec) -> bool {
      auto it = gw_signers.find(gw_addr);
      if (it == gw_signers.end() || !signed_gw_addresses.insert(gw_addr).second)
        return false;
      sec = it->second;
      return true;
    }, tx, tx_key));
    return true;
  };

  auto play_rejected_tx = [&](const transaction& tx) {
    DO_CALLBACK(events, "mark_invalid_tx");
    ADD_CUSTOM_EVENT(events, tx);
    events.push_back(event_visitor_settings(event_visitor_settings::set_txs_kept_by_block, true));
    ADD_CUSTOM_EVENT(events, tx);
    DO_CALLBACK(events, "mark_invalid_block");
    MAKE_NEXT_BLOCK_TX_LIST(events, blk_rejected, blk_5r, miner_acc, std::list<transaction>({ tx }));
    events.push_back(event_visitor_settings(event_visitor_settings::set_txs_kept_by_block, false));
    DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(0));
    DO_CALLBACK_PARAMS(events, "check_top_block", params_top_block(blk_5r));
  };

  std::vector<tx_destination_entry> mixed_destinations;
  mixed_destinations.emplace_back(MK_TEST_COINS(1), bob_acc.get_public_address());
  mixed_destinations.emplace_back(MK_TEST_COINS(2), gw_2_view.pub);
  transaction tx{};

  // X1
  CHECK_AND_ASSERT_TRUE(construct_mixed_tx({ gw_source(gw_1_view, MK_TEST_COINS(3)) }, mixed_destinations, {}, tx));
  play_rejected_tx(tx);

  // X2
  CHECK_AND_ASSERT_TRUE(construct_mixed_tx({ gw_source(gw_1_view, MK_TEST_COINS(2)), gw_source(gw_2_view, MK_TEST_COINS(2)) }, { mixed_destinations.front() },
    { { gw_1_view.pub, gw_1_spend.sec } }, tx));
  play_rejected_tx(tx);

  // X3
  const uint64_t gw_1_spent = MK_TEST_COINS(2) + MK_TEST_COINS(1);
  CHECK_AND_ASSERT_TRUE(construct_mixed_tx({ gw_source(gw_1_view, MK_TEST_COINS(2)), gw_source(gw_1_view, MK_TEST_COINS(1)) }, mixed_destinations,
    { { gw_1_view.pub, gw_1_spend.sec } }, tx));
  CHECK_AND_ASSERT_TRUE(boost::get<gateway_sig>(tx.signatures.back()).multisig.empty());
  ADD_CUSTOM_EVENT(events, tx);
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(1));
  MAKE_NEXT_BLOCK_TX1(events, blk_6, blk_5r, miner_acc, tx);
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(0));

  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ gw_1_view.pub, gw_initial_balance - gw_1_spent }));
  DO_CALLBACK_PARAMS_STR(events, "check_gw_balance", t_serializable_object_to_blob(gw_address_balance_check_param{ gw_2_view.pub, gw_initial_balance + MK_TEST_COINS(2) }));

  return true;
}

//------------------------------------------------------------------------------

hard_fork_8_gw_multisig_size_limits::hard_fork_8_gw_multisig_size_limits()
{
  REGISTER_CALLBACK_METHOD(hard_fork_8_gw_multisig_size_limits, c_tx_too_big_for_pool);
  REGISTER_CALLBACK_METHOD(hard_fork_8_gw_multisig_size_limits, c1);
}

bool hard_fork_8_gw_multisig_size_limits::generate(std::vector<test_event_entry>& events) const
{
  // Test idea: measure gw txs signed by all owners of a set with a growing number of SLH-DSA keys, and compare their size with the gw tx limit of the pool.
  // Every owner set has its own gw address and gets two txs, both with 2 gw inputs and 2 ZC outputs:
  // transfer     | one multisig: the 2nd gw input uses the 1st one's
  // owner change | the same, plus a descriptor update (the same owner set); the multisig signs the owner change hash
  // a tx that fits is accepted and mined; a bigger one is refused by the pool: as too big for a block template, or as invalid
  // when it reaches CURRENCY_MAX_TRANSACTION_BLOB_SIZE; the sizes are printed as a table

  struct owner_set
  {
    size_t slh_dsa_keys;
    size_t schnorr_keys;
  };
  std::vector<owner_set> owner_sets = { { 1, 0 } };
  for(size_t slh_dsa_keys = 1; slh_dsa_keys <= 13; ++slh_dsa_keys)
    owner_sets.push_back({ slh_dsa_keys, 1 });

  struct gw_state
  {
    keypair view;
    gateway_address_descriptor_base descriptor;
    std::vector<gw_owner_signer> signers;
    uint64_t nonce = CURRENCY_GATEWAY_ADDRESS_NONCE_STARTER;
  };

  const uint64_t gw_initial_balance = MK_TEST_COINS(12);
  const uint64_t gw_tx_pool_limit = get_tx_pool_max_tx_blob_size(true, true);

  uint64_t ts = test_core_time::get_time();
  m_accounts.resize(TOTAL_ACCS_COUNT);
  account_base& miner_acc = m_accounts[MINER_ACC_IDX]; miner_acc.generate(); miner_acc.set_createtime(ts);
  account_base& alice_acc = m_accounts[ALICE_ACC_IDX]; alice_acc.generate(); alice_acc.set_createtime(ts);
  account_base& bob_acc   = m_accounts[BOB_ACC_IDX];   bob_acc.generate();   bob_acc.set_createtime(ts);

  MAKE_GENESIS_BLOCK(events, blk_0, miner_acc, ts);

  // the premine is split: one registration fee per gw address for the miner, one funding output per gw address for Alice, the rest to Bob
  std::vector<tx_destination_entry> destinations;
  for(size_t i = 0; i < owner_sets.size(); ++i)
  {
    destinations.emplace_back(CURRENCY_GATEWAY_ADDRESS_REGISTRATION_FEE + COIN, miner_acc.get_public_address());
    destinations.emplace_back(COIN, alice_acc.get_public_address());
  }
  destinations.emplace_back(COIN, bob_acc.get_public_address());
  CHECK_AND_ASSERT_MES(replace_coinbase_in_genesis_block(destinations, generator, events, blk_0), false, "replace_coinbase_in_genesis_block failed");

  DO_CALLBACK(events, "configure_core"); // default configure_core callback will initialize core runtime config with m_hardforks
  REWIND_BLOCKS_N(events, blk_0r, blk_0, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW + 1);

  // gw address i is registered in the same block that funds gw address i - 1
  std::vector<gw_state> gws(owner_sets.size());
  block top_block = blk_0r;
  for(size_t i = 0; i <= gws.size(); ++i)
  {
    std::list<transaction> txs;
    if (i < gws.size())
    {
      gw_state& gw = gws[i];
      gw.view = keypair::generate();
      for(size_t j = 0; j < owner_sets[i].slh_dsa_keys; ++j)
      {
        crypto::slh_dsa_secret_key sk{};
        crypto::slh_dsa_public_key pk{};
        CHECK_AND_ASSERT_TRUE(crypto::generate_slh_dsa_keypair(sk, pk));
        gw.signers.push_back(gw_owner_signer{ static_cast<uint8_t>(gw.descriptor.owner_keys.size()), sk });
        gw.descriptor.owner_keys.push_back(pk);
      }
      for(size_t j = 0; j < owner_sets[i].schnorr_keys; ++j)
      {
        const keypair kp = keypair::generate();
        gw.signers.push_back(gw_owner_signer{ static_cast<uint8_t>(gw.descriptor.owner_keys.size()), kp.sec });
        gw.descriptor.owner_keys.push_back(kp.pub);
      }
      gw.descriptor.minimum_sigs = static_cast<uint8_t>(gw.descriptor.owner_keys.size());

      gateway_address_descriptor_operation_register gwdo_reg{};
      gwdo_reg.view_pub_key = gw.view.pub;
      gwdo_reg.descriptor = gw.descriptor;
      gateway_address_descriptor_operation gwdo{};
      gwdo.operation = gwdo_reg;
      transaction tx_reg{};
      CHECK_AND_ASSERT_MES(construct_tx_to_key(generator.get_hardforks(), events, tx_reg, top_block, miner_acc, miner_acc, COIN / 2, CURRENCY_GATEWAY_ADDRESS_REGISTRATION_FEE, 0, // COIN / 2 + change: HF4+ requires >= 2 outputs
        generator.last_tx_generated_secret_key, CURRENCY_TO_KEY_OUT_RELAXED, std::vector<extra_v>({ gwdo }), empty_attachment), false, "construct_tx_to_key failed");
      ADD_CUSTOM_EVENT(events, tx_reg);
      txs.push_back(tx_reg);
    }
    if (i > 0)
    {
      std::vector<tx_destination_entry> fund_destinations;
      fund_destinations.emplace_back(gw_initial_balance, gws[i - 1].view.pub);
      transaction tx_fund{};
      CHECK_AND_ASSERT_MES(construct_tx_to_key(m_hardforks, events, tx_fund, top_block, alice_acc, fund_destinations), false, "construct_tx_to_key failed");
      ADD_CUSTOM_EVENT(events, tx_fund);
      txs.push_back(tx_fund);
    }
    MAKE_NEXT_BLOCK_TX_LIST(events, blk, top_block, miner_acc, txs);
    top_block = blk;
  }

  // a tx with placeholder signatures has the size of the signed one; only a tx that fits is signed for real
  auto fill_multisig = [](const crypto::hash& m, const std::vector<gw_owner_signer>& signers, bool real_sigs, std::vector<gateway_owner_multisig_item>& multisig) -> bool {
    if (real_sigs)
      return generate_gw_owner_multisig(m, signers, multisig);
    multisig.clear();
    for(const gw_owner_signer& signer : signers)
    {
      gateway_owner_multisig_item& msi = multisig.emplace_back();
      msi.pk_index = signer.pk_index;
      if (signer.secret_key.type() == typeid(crypto::slh_dsa_secret_key))
        msi.sig = crypto::slh_dsa_signature{};
      else
        msi.sig = crypto::generic_schnorr_sig_s{};
    }
    return true;
  };

  auto fill_gw_tx_sigs = [&](const gw_state& gw, bool real_sigs, const crypto::secret_key& tx_key, transaction& tx) -> bool {
    size_t gw_sig_index = 0;
    while (gw_sig_index < tx.signatures.size() && tx.signatures[gw_sig_index].type() != typeid(gateway_sig))
      ++gw_sig_index;
    CHECK_AND_ASSERT_MES(gw_sig_index < tx.signatures.size(), false, "no gateway_sig in the tx");
    crypto::hash hash_to_sign{};
    CHECK_AND_ASSERT_TRUE(get_gw_input_hash_to_sign(tx, gw_sig_index, get_transaction_hash(tx), hash_to_sign));
    CHECK_AND_ASSERT_TRUE(fill_multisig(hash_to_sign, gw.signers, real_sigs, boost::get<gateway_sig>(tx.signatures[gw_sig_index]).multisig));
    CHECK_AND_ASSERT_MES(generate_transacion_proofs_witness(tx, tx_key), false, "generate_transacion_proofs_witness failed");
    return true;
  };

  m_size_table.push_back("SLH-DSA | Schnorr | k-of-n | transfer, B | owner change, B | gw tx pool limit: " + epst::num_to_string_fast(gw_tx_pool_limit) +
    " B, tx blob size limit: " + epst::num_to_string_fast(CURRENCY_MAX_TRANSACTION_BLOB_SIZE) + " B");

  for(size_t i = 0; i < gws.size(); ++i)
  {
    gw_state& gw = gws[i];
    std::string row = epst::num_to_string_fast(owner_sets[i].slh_dsa_keys) + " | " + epst::num_to_string_fast(owner_sets[i].schnorr_keys) + " | " +
      epst::num_to_string_fast(gw.descriptor.minimum_sigs) + "-of-" + epst::num_to_string_fast(gw.descriptor.owner_keys.size());

    for(bool owner_change : { false, true })
    {
      std::vector<tx_source_entry> sources;
      for(uint64_t amount : { MK_TEST_COINS(3), MK_TEST_COINS(2) })
      {
        tx_source_entry& tse = sources.emplace_back();
        tse.gateway_origin = gw.view.pub;
        tse.asset_id = native_coin_asset_id;
        tse.amount = amount;
        tse.nonce = gw.nonce;
      }
      std::vector<tx_destination_entry> zc_destinations;
      zc_destinations.emplace_back(MK_TEST_COINS(3), alice_acc.get_public_address());
      zc_destinations.emplace_back(MK_TEST_COINS(1), alice_acc.get_public_address());

      std::vector<extra_v> extra;
      if (owner_change)
      {
        gateway_address_descriptor_operation_update gwdo_upd{};
        gwdo_upd.address_id = gw.view.pub;
        gwdo_upd.descriptor = gw.descriptor;
        gateway_address_descriptor_operation gwdo{};
        gwdo.operation = gwdo_upd;
        extra.push_back(gwdo);
      }

      size_t tx_hardfork_id{};
      uint64_t tx_version = get_tx_version_and_hardfork_id(get_block_height(top_block) + 1, m_hardforks, tx_hardfork_id);
      transaction tx{};
      crypto::secret_key tx_key{};
      CHECK_AND_ASSERT_MES(construct_tx(account_keys{}, sources, zc_destinations, extra, empty_attachment, tx, tx_version, tx_hardfork_id, tx_key, 0), false, "construct_tx failed");
      CHECK_AND_ASSERT_EQ(count_type_in_variant_container<txin_gateway>(tx.vin), 2);

      CHECK_AND_ASSERT_TRUE(fill_gw_tx_sigs(gw, false, tx_key, tx));
      const uint64_t tx_size = get_object_blobsize(tx);
      row += " | " + epst::num_to_string_fast(tx_size);
      if (tx_size >= CURRENCY_MAX_TRANSACTION_BLOB_SIZE)
        row += " (over tx blob size limit)";
      else if (tx_size > gw_tx_pool_limit)
        row += " (over gw tx pool limit)";

      if (tx_size > gw_tx_pool_limit)
      {
        DO_CALLBACK_PARAMS_STR(events, "c_tx_too_big_for_pool", t_serializable_object_to_blob(tx));
        continue;
      }

      CHECK_AND_ASSERT_TRUE(fill_gw_tx_sigs(gw, true, tx_key, tx));
      CHECK_AND_ASSERT_EQ(get_object_blobsize(tx), tx_size);
      ADD_CUSTOM_EVENT(events, tx);
      DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(1));
      MAKE_NEXT_BLOCK_TX1(events, blk, top_block, miner_acc, tx);
      DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(0));
      top_block = blk;
      ++gw.nonce;
    }
    m_size_table.push_back(row);
  }

  DO_CALLBACK(events, "c1");

  return true;
}

bool hard_fork_8_gw_multisig_size_limits::c_tx_too_big_for_pool(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events)
{
  transaction tx{};
  CHECK_AND_ASSERT_MES(t_unserializable_object_from_blob(tx, boost::get<callback_entry>(events[ev_index]).callback_params), false, "couldn't deserialize the tx");

  const size_t pool_count = c.get_pool_transactions_count();
  tx_verification_context tvc{};
  CHECK_AND_ASSERT_FALSE(c.get_tx_pool().add_tx(tx, tvc, false));
  if (get_object_blobsize(tx) >= CURRENCY_MAX_TRANSACTION_BLOB_SIZE)
    CHECK_AND_ASSERT_TRUE(tvc.m_verification_failed);
  else
    CHECK_AND_ASSERT_EQ(tvc.m_error_code, std::string(API_RETURN_CODE_TX_IS_TOO_BIG));
  CHECK_AND_ASSERT_EQ(c.get_pool_transactions_count(), pool_count);
  return true;
}

bool hard_fork_8_gw_multisig_size_limits::c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events)
{
  for(const std::string& row : m_size_table)
    LOG_PRINT_L0("gw multisig size: " << row);
  return true;
}
