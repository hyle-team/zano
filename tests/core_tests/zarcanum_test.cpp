// Copyright (c) 2014-2022 Zano Project
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "chaingen.h"
#include "zarcanum_test.h"
#include "wallet_test_core_proxy.h"

#include "random_helper.h"
#include "tx_builder.h"
#include "pos_block_builder.h"


using namespace currency;

//------------------------------------------------------------------------------
// helpers

void invalidate_CLSAG_GGXXG_sig(crypto::CLSAG_GGXXG_signature& sig)
{
  sig.c = 7;
}

void invalidate_bppe_sig(crypto::bppe_signature& sig)
{
  sig.delta_1.make_random();
}

void invalidate_pub_key(crypto::public_key& pk)
{
  pk.data[5] ^= 0x01;
}

bool invalidate_zarcanum_sig(size_t n, zarcanum_sig& sig)
{
  switch(n)
  {
  case 0:                                                         break;
  case 1:  invalidate_pub_key(sig.C);                             break;
  case 2:  sig.c.make_random();                                   break;
  case 3:  invalidate_CLSAG_GGXXG_sig(sig.clsag_ggxxg);           break;
  case 4:  invalidate_pub_key(sig.C_prime);                       break;
  case 5:  sig.d.make_random();                                   break;
  case 6:  invalidate_pub_key(sig.E);                             break;
  case 7:  invalidate_bppe_sig(sig.E_range_proof);                break;
  case 8:  invalidate_pub_key(sig.pseudo_out_amount_commitment);  break;
  case 9:  sig.y0.make_random();                                  break;
  case 10: sig.y1.make_random();                                  break;
  case 11: sig.y2.make_random();                                  break;
  case 12: sig.y3.make_random();                                  break;
  case 13: sig.y4.make_random();                                  break;
  default:                                                        return false;
  }
  return true;
}

bool make_next_pos_block(test_generator& generator, std::vector<test_event_entry>& events, const block& prev_block, const account_base& stake_acc,
  uint64_t amount_to_find, size_t nmix, const std::vector<transaction>& transactions, uint64_t fts_flags, block& result)
{
  bool r = false;
  std::vector<tx_source_entry> sources;

  size_t height = get_block_height(prev_block) + 1;
  crypto::hash prev_id = get_block_hash(prev_block);
  r = fill_tx_sources(sources, events, prev_block, stake_acc.get_keys(), amount_to_find, nmix, std::vector<tx_source_entry>{}, fts_flags & ~fts_use_ref_by_id);
  CHECK_AND_ASSERT_MES(r, false, "fill_tx_sources failed");
  CHECK_AND_ASSERT_MES(shuffle_source_entries(sources), false, "");
  auto it = std::max_element(sources.begin(), sources.end(), [&](const tx_source_entry& lhs, const tx_source_entry& rhs){ return lhs.amount < rhs.amount; });
  tx_source_entry se = *it;
  uint64_t stake_output_gindex = boost::get<uint64_t>(se.outputs[se.real_output].out_reference);

  if (fts_flags & fts_use_ref_by_id)
  {
    // the stake kernel needs the gindex, so the same source is looked up once more with ref_by_id references
    std::vector<tx_source_entry> sources_rbi;
    r = fill_tx_sources(sources_rbi, events, prev_block, stake_acc.get_keys(), amount_to_find, nmix, std::vector<tx_source_entry>{}, fts_flags);
    CHECK_AND_ASSERT_MES(r, false, "fill_tx_sources failed");
    auto it_rbi = std::find_if(sources_rbi.begin(), sources_rbi.end(), [&](const tx_source_entry& el){ return el.real_out_tx_key == se.real_out_tx_key && el.real_output_in_tx_index == se.real_output_in_tx_index; });
    CHECK_AND_ASSERT_MES(it_rbi != sources_rbi.end(), false, "stake source with ref_by_id references not found");
    se = *it_rbi;
  }

  crypto::key_image stake_output_key_image  {};
  currency::keypair ephemeral_keys          {};
  r = generate_key_image_helper(stake_acc.get_keys(), se.real_out_tx_key, se.real_output_in_tx_index, ephemeral_keys, stake_output_key_image);
  CHECK_AND_ASSERT_MES(r, false, "generate_key_image_helper failed");

  currency::wide_difficulty_type pos_diff{};
  crypto::hash last_pow_block_hash{}, last_pos_block_kernel_hash{};
  r = generator.get_params_for_next_pos_block(prev_id, pos_diff, last_pow_block_hash, last_pos_block_kernel_hash);
  CHECK_AND_ASSERT_MES(r, false, "get_params_for_next_pos_block failed");

  pos_block_builder pb;
  pb.step1_init_header(generator.get_hardforks(), height, prev_id);
  pb.step2_set_txs(transactions);

  pb.step3a(pos_diff, last_pow_block_hash, last_pos_block_kernel_hash);

  pb.step3b(se.amount, stake_output_key_image, se.real_out_tx_key, se.real_output_in_tx_index, se.real_out_amount_blinding_mask, stake_acc.get_keys().view_secret_key,
    stake_output_gindex, prev_block.timestamp, POS_SCAN_WINDOW, POS_SCAN_STEP);

  pb.step4_generate_coinbase_tx(generator.get_timestamps_median(prev_id), generator.get_already_generated_coins(prev_block), stake_acc.get_public_address());

  pb.step5_sign(se, stake_acc.get_keys());
  result = pb.m_block;
  return true;
}

//------------------------------------------------------------------------------


zarcanum_basic_test::zarcanum_basic_test()
{
  REGISTER_CALLBACK_METHOD(zarcanum_basic_test, configure_core);
  REGISTER_CALLBACK_METHOD(zarcanum_basic_test, c1);

  m_hardforks.set_hardfork_height(1, 1);
  m_hardforks.set_hardfork_height(2, 1);
  m_hardforks.set_hardfork_height(3, 1);
  m_hardforks.set_hardfork_height(4, 14);
}

bool zarcanum_basic_test::generate(std::vector<test_event_entry>& events) const
{
  uint64_t ts = test_core_time::get_time();
  m_accounts.resize(TOTAL_ACCS_COUNT);
  account_base& miner_acc = m_accounts[MINER_ACC_IDX]; miner_acc.generate(); miner_acc.set_createtime(ts);
  account_base& alice_acc = m_accounts[ALICE_ACC_IDX]; alice_acc.generate(); alice_acc.set_createtime(ts);
  account_base& bob_acc =   m_accounts[BOB_ACC_IDX];   bob_acc.generate();   bob_acc.set_createtime(ts);
  //account_base& carol_acc = m_accounts[CAROL_ACC_IDX]; carol_acc.generate(); carol_acc.set_createtime(ts);

  MAKE_GENESIS_BLOCK(events, blk_0, miner_acc, ts);
  DO_CALLBACK(events, "configure_core"); // default configure_core callback will initialize core runtime config with m_hardforks
  //TODO: Need to make sure REWIND_BLOCKS_N and other coretests codebase are capable of following hardfork4 rules
  //in this test hardfork4 moment moved to runtime section
  REWIND_BLOCKS_N(events, blk_0r, blk_0, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW + 3);

  DO_CALLBACK(events, "c1");

  return true;
}

bool zarcanum_basic_test::c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events)
{
  bool r = false;
  std::shared_ptr<tools::wallet2> miner_wlt = init_playtime_test_wallet(events, c, MINER_ACC_IDX);
  std::shared_ptr<tools::wallet2> alice_wlt = init_playtime_test_wallet(events, c, ALICE_ACC_IDX);
  std::shared_ptr<tools::wallet2> bob_wlt   = init_playtime_test_wallet(events, c, BOB_ACC_IDX);

  // check passing over the hardfork
  CHECK_AND_ASSERT_MES(!c.get_blockchain_storage().is_hardfork_active(ZANO_HARDFORK_04_ZARCANUM), false, "ZANO_HARDFORK_04_ZARCANUM is active");
  r = mine_next_pow_blocks_in_playtime(miner_wlt->get_account().get_public_address(), c, 2);
  CHECK_AND_ASSERT_MES(r, false, "mine_next_pow_blocks_in_playtime failed");
  CHECK_AND_ASSERT_MES(c.get_blockchain_storage().is_hardfork_active(ZANO_HARDFORK_04_ZARCANUM), false, "ZANO_HARDFORK_04_ZARCANUM is not active");

  miner_wlt->refresh();
  alice_wlt->refresh();


  CHECK_AND_FORCE_ASSERT_MES(c.get_pool_transactions_count() == 0, false, "Incorrect txs count in the pool");

  //create transfer from pre-zarcanum inputs to post-zarcanum inputs
  uint64_t transfer_amount = TESTS_DEFAULT_FEE*10 + TESTS_DEFAULT_FEE;
  const size_t batches_to_Alice_count = 4;
  for(size_t i = 0; i < batches_to_Alice_count; ++i)
  {
    miner_wlt->transfer(transfer_amount, alice_wlt->get_account().get_public_address());
    LOG_PRINT_MAGENTA("Legacy-2-zarcanum transaction sent to Alice: " << print_money_brief(transfer_amount), LOG_LEVEL_0);
  }

  CHECK_AND_FORCE_ASSERT_MES(c.get_pool_transactions_count() == batches_to_Alice_count, false, "Incorrect txs count in the pool");


  r = mine_next_pow_blocks_in_playtime(miner_wlt->get_account().get_public_address(), c, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);
  CHECK_AND_ASSERT_MES(r, false, "mine_next_pow_blocks_in_playtime failed");

  CHECK_AND_FORCE_ASSERT_MES(c.get_pool_transactions_count() == 0, false, "Incorrect txs count in the pool");

  alice_wlt->refresh();
  
  CHECK_AND_ASSERT_MES(check_balance_via_wallet(*alice_wlt, "Alice", transfer_amount * batches_to_Alice_count, UINT64_MAX, transfer_amount * batches_to_Alice_count), false, "");

  //create transfer from post-zarcanum inputs to post-zarcanum inputs with mixins
  uint64_t transfer_amount2 = TESTS_DEFAULT_FEE*10;
  size_t nmix = 10;
  alice_wlt->transfer(transfer_amount2, nmix, m_accounts[BOB_ACC_IDX].get_public_address());
  LOG_PRINT_MAGENTA("Zarcanum-2-zarcanum transaction sent from Alice to Bob " << print_money_brief(transfer_amount2), LOG_LEVEL_0);


  CHECK_AND_FORCE_ASSERT_MES(c.get_pool_transactions_count() == 1, false, "Incorrect txs count in the pool");
  
  r = mine_next_pow_blocks_in_playtime(miner_wlt->get_account().get_public_address(), c, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);
  CHECK_AND_ASSERT_MES(r, false, "mine_next_pow_blocks_in_playtime failed");

  bob_wlt->refresh();
  CHECK_AND_ASSERT_MES(check_balance_via_wallet(*bob_wlt, "Bob", transfer_amount2, UINT64_MAX, transfer_amount2), false, "");

  account_base staker_benefeciary_acc;
  staker_benefeciary_acc.generate();
  std::shared_ptr<tools::wallet2> staker_benefeciary_acc_wlt = init_playtime_test_wallet(events, c, staker_benefeciary_acc);

  account_base miner_benefeciary_acc;
  miner_benefeciary_acc.generate();
  std::shared_ptr<tools::wallet2> miner_benefeciary_acc_wlt = init_playtime_test_wallet(events, c, miner_benefeciary_acc);

  size_t pos_entries_count = 0;
  //do staking 
  for(size_t i = 0; i < batches_to_Alice_count - 1; i++)
  {
    alice_wlt->refresh();
    r = mine_next_pos_block_in_playtime_with_wallet(*alice_wlt.get(), staker_benefeciary_acc_wlt->get_account().get_public_address(), pos_entries_count);
    CHECK_AND_ASSERT_MES(r, false, "mine_next_pos_block_in_playtime_with_wallet failed, pos_entries_count = " << pos_entries_count);

    r = mine_next_pow_block_in_playtime(miner_benefeciary_acc.get_public_address(), c);
    CHECK_AND_ASSERT_MES(r, false, "mine_next_pow_block_in_playtime failed");
  }

  // make sure all mined coins in staker_benefeciary_acc_wlt and miner_benefeciary_acc_wlt are now spendable
  r = mine_next_pow_blocks_in_playtime(miner_wlt->get_account().get_public_address(), c, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);
  CHECK_AND_ASSERT_MES(r, false, "mine_next_pow_blocks_in_playtime failed");

  //attempt to spend staked and mined coinbase outs
  staker_benefeciary_acc_wlt->refresh();
  miner_benefeciary_acc_wlt->refresh();

  uint64_t mined_amount = (batches_to_Alice_count - 1) * COIN;

  CHECK_AND_ASSERT_MES(check_balance_via_wallet(*staker_benefeciary_acc_wlt, "staker_benefeciary", mined_amount, INVALID_BALANCE_VAL, mined_amount), false, "");
  CHECK_AND_ASSERT_MES(check_balance_via_wallet(*miner_benefeciary_acc_wlt, "miner_benefeciary", mined_amount, INVALID_BALANCE_VAL, mined_amount), false, "");


  staker_benefeciary_acc_wlt->transfer(transfer_amount2, bob_wlt->get_account().get_public_address());
  LOG_PRINT_MAGENTA("Zarcanum(pos-coinbase)-2-zarcanum transaction sent from Staker to Bob " << print_money_brief(transfer_amount2), LOG_LEVEL_0);

  miner_benefeciary_acc_wlt->transfer(transfer_amount2, bob_wlt->get_account().get_public_address());
  LOG_PRINT_MAGENTA("Zarcanum(pow-coinbase)-2-zarcanum transaction sent from Staker to Bob " << print_money_brief(transfer_amount2), LOG_LEVEL_0);

  CHECK_AND_FORCE_ASSERT_MES(c.get_pool_transactions_count() == 2, false, "Incorrect txs count in the pool");

  r = mine_next_pow_blocks_in_playtime(miner_wlt->get_account().get_public_address(), c, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);
  CHECK_AND_ASSERT_MES(r, false, "mine_next_pow_blocks_in_playtime failed");

  CHECK_AND_FORCE_ASSERT_MES(c.get_pool_transactions_count() == 0, false, "Incorrect txs count in the pool");


  bob_wlt->refresh();
  CHECK_AND_ASSERT_MES(check_balance_via_wallet(*bob_wlt, "Bob", transfer_amount2*3, INVALID_BALANCE_VAL, transfer_amount2*3), false, "");

  //try to make pre-zarcanum block after hardfork 4
  currency::core_runtime_config rc = alice_wlt->get_core_runtime_config();
  rc.hard_forks.set_hardfork_height(4, ZANO_HARDFORK_04_AFTER_HEIGHT);  // <-- TODO: this won't help to build pre-hardfork block,
                                                                        // because blocktemplate is created by the core.
                                                                        // (wallet2::build_minted_block will fail instead)
                                                                        // We need to use pos block builder or smth -- sowle
  alice_wlt->set_core_runtime_config(rc);
  r = mine_next_pos_block_in_playtime_with_wallet(*alice_wlt.get(), staker_benefeciary_acc_wlt->get_account().get_public_address(), pos_entries_count);
  CHECK_AND_ASSERT_MES(!r, false, "Pre-zarcanum block accepted in post-zarcanum era");


  return true;
}

//------------------------------------------------------------------------------

zarcanum_test_n_inputs_validation::zarcanum_test_n_inputs_validation()
{
  REGISTER_CALLBACK_METHOD(zarcanum_basic_test, configure_core);

  m_hardforks.set_hardfork_height(1, 1);
  m_hardforks.set_hardfork_height(2, 1);
  m_hardforks.set_hardfork_height(3, 1);
  m_hardforks.set_hardfork_height(4, 12);
}  


bool zarcanum_test_n_inputs_validation::generate(std::vector<test_event_entry>& events) const
{
  uint64_t ts_start = 1338224400;
  GENERATE_ACCOUNT(miner_account);
  MAKE_GENESIS_BLOCK(events, blk_0, miner_account, ts_start);
  DO_CALLBACK(events, "configure_core"); // necessary to set m_hardforks
  REWIND_BLOCKS(events, blk_0r, blk_0, miner_account);

  std::vector<tx_source_entry> sources;
  std::vector<tx_destination_entry> destinations;
  fill_tx_sources_and_destinations(events, blk_0r, miner_account, miner_account, MK_TEST_COINS(1), TESTS_DEFAULT_FEE, 0, sources, destinations);
  destinations.resize(1);

  tx_builder builder;
  builder.step1_init(TRANSACTION_VERSION_PRE_HF4);
  builder.step2_fill_inputs(miner_account.get_keys(), sources);
  builder.step3_fill_outputs(destinations);
  builder.step4_calc_hash();
  builder.step5_sign(sources);

//  DO_CALLBACK(events, "mark_invalid_tx");
  events.push_back(builder.m_tx);

  MAKE_NEXT_BLOCK_TX1(events, blk_11, blk_0r, miner_account, builder.m_tx);
  REWIND_BLOCKS_N(events, blk_14, blk_11, miner_account, 4);


  sources.clear();
  destinations.clear();
  fill_tx_sources_and_destinations(events, blk_0r, miner_account, miner_account, MK_TEST_COINS(1), TESTS_DEFAULT_FEE, 0, sources, destinations);
  destinations.resize(1);
  tx_builder builder2;
  //TODO: implement configuring for zarcanum type outputs
  builder2.step1_init(TRANSACTION_VERSION_POST_HF4);
  builder2.step2_fill_inputs(miner_account.get_keys(), sources);
  builder2.step3_fill_outputs(destinations);
  builder2.step4_calc_hash();
  builder2.step5_sign(sources);

  DO_CALLBACK(events, "mark_invalid_tx");
  events.push_back(builder2.m_tx);
  REWIND_BLOCKS_N(events, blk_16, blk_14, miner_account, 2);

  return true;
}

//------------------------------------------------------------------------------

zarcanum_gen_time_balance::zarcanum_gen_time_balance()
{
  m_hardforks.set_hardfork_height(ZANO_HARDFORK_04_ZARCANUM, 1);
}

bool zarcanum_gen_time_balance::generate(std::vector<test_event_entry>& events) const
{
  // Test idea: make sure post HF4 transactions with ZC inputs and outputs are handled properly by chaingen gen-time routines
  // (including balance check)

  bool r = false;

  uint64_t ts = test_core_time::get_time();
  m_accounts.resize(TOTAL_ACCS_COUNT);
  account_base& miner_acc = m_accounts[MINER_ACC_IDX]; miner_acc.generate(); miner_acc.set_createtime(ts);
  account_base& alice_acc = m_accounts[ALICE_ACC_IDX]; alice_acc.generate(); alice_acc.set_createtime(ts);
  account_base& bob_acc =   m_accounts[BOB_ACC_IDX];   bob_acc.generate();   bob_acc.set_createtime(ts);


  MAKE_GENESIS_BLOCK(events, blk_0, miner_acc, ts);
  DO_CALLBACK(events, "configure_core"); // necessary to set m_hardforks
  REWIND_BLOCKS_N_WITH_TIME(events, blk_0r, blk_0, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW + 3);

  std::vector<tx_source_entry> sources;
  std::vector<tx_destination_entry> destinations;

  //
  // tx_0: alice_amount from miner to Alice
  uint64_t alice_amount = MK_TEST_COINS(99);
  CHECK_AND_ASSERT_MES(fill_tx_sources_and_destinations(events, blk_0r, miner_acc, alice_acc, alice_amount, TESTS_DEFAULT_FEE, 0, sources, destinations), false, "");

  std::vector<extra_v> extra;
  transaction tx_0 = AUTO_VAL_INIT(tx_0);
  crypto::secret_key tx_sec_key;
  r = construct_tx(miner_acc.get_keys(), sources, destinations, extra, empty_attachment, tx_0, get_tx_version_from_events(events), tx_sec_key, 0);
  CHECK_AND_ASSERT_MES(r, false, "construct_tx failed");
  ADD_CUSTOM_EVENT(events, tx_0);

  // add tx_0 to the block
  MAKE_NEXT_BLOCK_TX1(events, blk_1, blk_0r, miner_acc, tx_0);

  // rewind and check unlocked balance
  REWIND_BLOCKS_N_WITH_TIME(events, blk_1r, blk_1, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  DO_CALLBACK_PARAMS(events, "check_balance", params_check_balance(ALICE_ACC_IDX, alice_amount, alice_amount, 0, 0, 0));

  // do a gen-time balance check
  CREATE_TEST_WALLET(alice_wlt, alice_acc, blk_0);
  REFRESH_TEST_WALLET_AT_GEN_TIME(events, alice_wlt, blk_1r, 2 * CURRENCY_MINED_MONEY_UNLOCK_WINDOW + 4);
  CHECK_TEST_WALLET_BALANCE_AT_GEN_TIME(alice_wlt, alice_amount);
  
  //
  // tx_1: bob_amount, Alice -> Bob
  uint64_t bob_amount = MK_TEST_COINS(15);

  MAKE_TX(events, tx_1, alice_acc, bob_acc, bob_amount, blk_1r);
  MAKE_NEXT_BLOCK_TX1(events, blk_2__, blk_1r, miner_acc, tx_1);

  // check Bob's balance in play time...
  DO_CALLBACK_PARAMS(events, "check_balance", params_check_balance(BOB_ACC_IDX, bob_amount, 0, 0, 0, 0));

  REWIND_BLOCKS_N_WITH_TIME(events, blk_2, blk_2__, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  // ... and in gen time
  CREATE_TEST_WALLET(bob_wlt, bob_acc, blk_0);
  REFRESH_TEST_WALLET_AT_GEN_TIME(events, bob_wlt, blk_2, 2 * CURRENCY_MINED_MONEY_UNLOCK_WINDOW + 15);
  CHECK_TEST_WALLET_BALANCE_AT_GEN_TIME(bob_wlt, bob_amount);

  // try to construct tx with only one output (that is wrong for HF4)
  test_gentime_settings_restorer tgsr;
  test_gentime_settings tgs = test_generator::get_test_gentime_settings();
  tgs.split_strategy = tests_void_split_strategy; // amount won't be splitted by test_genertor::construct_tx()
  test_generator::set_test_gentime_settings(tgs);

  DO_CALLBACK(events, "mark_invalid_tx");
  // transfer all Bob's coins -- they should be put in one out
  MAKE_TX(events, tx_2_bad, bob_acc, alice_acc, bob_amount - TESTS_DEFAULT_FEE, blk_2);
  CHECK_AND_ASSERT_MES(tx_2_bad.vout.size() == 1, false, "tx_2_bad.vout.size() = " << tx_2_bad.vout.size());

  DO_CALLBACK(events, "mark_invalid_block");
  MAKE_NEXT_BLOCK_TX1(events, blk_3_bad, blk_2, miner_acc, tx_2_bad);

  // now change split strategy and make a tx with more outputs
  tgs.split_strategy = tests_random_split_strategy;
  test_generator::set_test_gentime_settings(tgs);

  size_t nmix = 7;
  MAKE_TX_FEE_MIX(events, tx_2, bob_acc, alice_acc, bob_amount - TESTS_DEFAULT_FEE, TESTS_DEFAULT_FEE, nmix, blk_2);
  CHECK_AND_ASSERT_MES(tx_2.vout.size() != 1, false, "tx_2.vout.size() = " << tx_2.vout.size());
  MAKE_NEXT_BLOCK_TX1(events, blk_3, blk_2, miner_acc, tx_2);
  REWIND_BLOCKS_N_WITH_TIME(events, blk_4, blk_3, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);


  REFRESH_TEST_WALLET_AT_GEN_TIME(events, alice_wlt, blk_4, 22);
  CHECK_TEST_WALLET_BALANCE_AT_GEN_TIME(alice_wlt, alice_amount - 2 * TESTS_DEFAULT_FEE);

  REFRESH_TEST_WALLET_AT_GEN_TIME(events, bob_wlt, blk_4, 11);
  CHECK_TEST_WALLET_BALANCE_AT_GEN_TIME(bob_wlt, 0);

  DO_CALLBACK_PARAMS(events, "check_balance", params_check_balance(ALICE_ACC_IDX, alice_amount - 2 * TESTS_DEFAULT_FEE, alice_amount - 2 * TESTS_DEFAULT_FEE, 0, 0, 0));

  DO_CALLBACK_PARAMS(events, "check_balance", params_check_balance(BOB_ACC_IDX, 0, 0, 0, 0, 0));

  return true;
}

//------------------------------------------------------------------------------

zarcanum_pos_block_math::zarcanum_pos_block_math()
{
  m_hardforks.set_hardfork_height(ZANO_HARDFORK_04_ZARCANUM, 0);
}

bool zarcanum_pos_block_math::generate(std::vector<test_event_entry>& events) const
{
  GENERATE_ACCOUNT(miner_acc);
  MAKE_GENESIS_BLOCK(events, blk_0, miner_acc, test_core_time::get_time());
  DO_CALLBACK(events, "configure_core"); // necessary to set m_hardforks
  MAKE_NEXT_BLOCK(events, blk_1, blk_0, miner_acc);
  REWIND_BLOCKS_N_WITH_TIME(events, blk_1r, blk_1, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW + 10);

  //std::list<currency::account_base> miner_stake_sources( {miner_acc} );
  //MAKE_NEXT_POS_BLOCK(events, blk_2, blk_1r, miner_acc, miner_stake_sources);

  // blocks with an invalid zarcanum sig
  for(size_t i = 1; ; ++i)
  {
    block blk_1_pos_bad;
    CHECK_AND_ASSERT_MES(make_next_pos_block(generator, events, blk_1r, miner_acc, COIN, 10, std::vector<transaction>(), fts_default, blk_1_pos_bad), false, "");
    LOG_PRINT_CYAN("i = " << i, LOG_LEVEL_0);
    if (!invalidate_zarcanum_sig(i, boost::get<zarcanum_sig>(blk_1_pos_bad.miner_tx.signatures[0])))
      break;
    generator.add_block_info(blk_1_pos_bad, std::list<transaction>{});
    DO_CALLBACK(events, "mark_invalid_block");
    ADD_CUSTOM_EVENT(events, blk_1_pos_bad);
  }

  // make a normal PoS block
  std::list<currency::account_base> miner_stake_sources( {miner_acc} );
  MAKE_NEXT_POS_BLOCK(events, blk_2, blk_1r, miner_acc, miner_stake_sources);
  // ... and a PoW block
  MAKE_NEXT_BLOCK(events, blk_3, blk_2, miner_acc);

  // make a PoS block and than change its nonce, so its hash also changes
  // this block should fail
  MAKE_NEXT_POS_BLOCK(events, blk_4_bad, blk_3, miner_acc, miner_stake_sources);
  generator.remove_block_info(blk_4_bad);
  events.pop_back();
  blk_4_bad.nonce = 0xc0ffee; // this will change block's hash
  generator.add_block_info(blk_4_bad, std::list<transaction>{});
  DO_CALLBACK(events, "mark_invalid_block");
  ADD_CUSTOM_EVENT(events, blk_4_bad);

  // finally, make a normal block
  MAKE_NEXT_POS_BLOCK(events, blk_4, blk_3, miner_acc, miner_stake_sources);

  return true;
}

//------------------------------------------------------------------------------

zarcanum_txs_with_big_shuffled_decoy_set_shuffled::zarcanum_txs_with_big_shuffled_decoy_set_shuffled()
{
  m_hardforks.set_hardfork_height(ZANO_HARDFORK_04_ZARCANUM, 24);
}

bool zarcanum_txs_with_big_shuffled_decoy_set_shuffled::generate(std::vector<test_event_entry>& events) const
{
  // Test idea: make few txs with a big decoy set, each time shuffling the sources (decoy set) before constructing a tx => to make sure real_output can be any.
  // Then do the same after HF4.

  bool r = false;

  uint64_t ts = test_core_time::get_time();
  m_accounts.resize(TOTAL_ACCS_COUNT);
  account_base& miner_acc = m_accounts[MINER_ACC_IDX]; miner_acc.generate(); miner_acc.set_createtime(ts);
  account_base& alice_acc = m_accounts[ALICE_ACC_IDX]; alice_acc.generate(); alice_acc.set_createtime(ts);
  account_base& bob_acc =   m_accounts[BOB_ACC_IDX];   bob_acc.generate();   bob_acc.set_createtime(ts);

  MAKE_GENESIS_BLOCK(events, blk_0, miner_acc, ts);
  DO_CALLBACK(events, "configure_core"); // necessary to set m_hardforks

  REWIND_BLOCKS_N_WITH_TIME(events, blk_0r, blk_0, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  uint64_t alice_amount = CURRENCY_BLOCK_REWARD;
  MAKE_TX(events, tx_0_a, miner_acc, alice_acc, alice_amount, blk_0r);
  MAKE_TX(events, tx_0_b, miner_acc, alice_acc, alice_amount, blk_0r);
  MAKE_NEXT_BLOCK_TX_LIST(events, blk_1, blk_0r, miner_acc, std::list<transaction>({ tx_0_a, tx_0_b }));

  REWIND_BLOCKS_N_WITH_TIME(events, blk_1r, blk_1, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  // do a gen-time balance check
  CREATE_TEST_WALLET(alice_wlt, alice_acc, blk_0);
  REFRESH_TEST_WALLET_AT_GEN_TIME(events, alice_wlt, blk_1r, 2 * CURRENCY_MINED_MONEY_UNLOCK_WINDOW + 1);
  CHECK_TEST_WALLET_BALANCE_AT_GEN_TIME(alice_wlt, 2 * alice_amount);

  DO_CALLBACK_PARAMS(events, "check_balance", params_check_balance(ALICE_ACC_IDX, 2 * alice_amount, 2 * alice_amount, 0, 0, 0));

  std::vector<tx_source_entry> sources;
  std::vector<tx_destination_entry> destinations;

  // tx_1: Alice -> miner with big decoy set
  size_t nmix = 10;
  CHECK_AND_ASSERT_MES(fill_tx_sources_and_destinations(events, blk_1r, alice_acc, miner_acc, alice_amount - TESTS_DEFAULT_FEE, TESTS_DEFAULT_FEE, nmix, sources, destinations), false, "");

  // randomly source entries (real_output will be changed accordingly)
  CHECK_AND_ASSERT_MES(shuffle_source_entries(sources), false, "shuffle_source_entries failed");

  transaction tx_1_a{};
  r = construct_tx(alice_acc.get_keys(), sources, destinations, events, this, tx_1_a);
  CHECK_AND_ASSERT_MES(r, false, "construct_tx failed");
  ADD_CUSTOM_EVENT(events, tx_1_a);
  MAKE_NEXT_BLOCK_TX1(events, blk_2, blk_1r, miner_acc, tx_1_a);

  // tx_2 (the same as tx_1): Alice -> miner, big decoy set, all coins are back now
  sources.clear();
  destinations.clear();
  nmix = 10;
  CHECK_AND_ASSERT_MES(fill_tx_sources_and_destinations(events, blk_2, alice_acc, miner_acc, alice_amount - TESTS_DEFAULT_FEE, TESTS_DEFAULT_FEE, nmix, sources, destinations), false, "");
  CHECK_AND_ASSERT_MES(shuffle_source_entries(sources), false, "shuffle_source_entries failed");
  transaction tx_1_b{};
  r = construct_tx(alice_acc.get_keys(), sources, destinations, events, this, tx_1_b);
  CHECK_AND_ASSERT_MES(r, false, "construct_tx failed");
  ADD_CUSTOM_EVENT(events, tx_1_b);
  MAKE_NEXT_BLOCK_TX1(events, blk_3, blk_2, miner_acc, tx_1_b);

  // make sure Alice has no coins left
  DO_CALLBACK_PARAMS(events, "check_balance", params_check_balance(ALICE_ACC_IDX, 0, 0, 0, 0, 0));


  //
  // now do the same after HF4
  //


  // make sure the hardfork goes well
  DO_CALLBACK_PARAMS(events, "check_hardfork_inactive", static_cast<size_t>(ZANO_HARDFORK_04_ZARCANUM));
  MAKE_NEXT_BLOCK(events, blk_4, blk_3, miner_acc);
  DO_CALLBACK_PARAMS(events, "check_hardfork_active", static_cast<size_t>(ZANO_HARDFORK_04_ZARCANUM));

  // tx_3_a, tx_3_b: miner -> Alice, alice_amount x 2
  MAKE_TX(events, tx_2_a, miner_acc, alice_acc, alice_amount, blk_4);
  MAKE_TX(events, tx_2_b, miner_acc, alice_acc, alice_amount, blk_4);
  MAKE_NEXT_BLOCK_TX_LIST(events, blk_5, blk_4, miner_acc, std::list<transaction>({ tx_2_a, tx_2_b }));

  REWIND_BLOCKS_N_WITH_TIME(events, blk_5r, blk_5, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  // do a gen-time balance check
  REFRESH_TEST_WALLET_AT_GEN_TIME(events, alice_wlt, blk_5r, CURRENCY_MINED_MONEY_UNLOCK_WINDOW + 4);
  CHECK_TEST_WALLET_BALANCE_AT_GEN_TIME(alice_wlt, 2 * alice_amount);

  DO_CALLBACK_PARAMS(events, "check_balance", params_check_balance(ALICE_ACC_IDX, 2 * alice_amount, 2 * alice_amount, 0, 0, 0));

  // tx_3_a: Alice -> miner, alice_amount - TESTS_DEFAULT_FEE, big decoy set
  sources.clear();
  destinations.clear();
  nmix = 10;
  CHECK_AND_ASSERT_MES(fill_tx_sources_and_destinations(events, blk_5r, alice_acc, miner_acc, alice_amount - TESTS_DEFAULT_FEE, TESTS_DEFAULT_FEE, nmix, sources, destinations), false, "");
  CHECK_AND_ASSERT_MES(shuffle_source_entries(sources), false, "shuffle_source_entries failed");
  transaction tx_3_a{};
  r = construct_tx(alice_acc.get_keys(), sources, destinations, events, this, tx_3_a);
  CHECK_AND_ASSERT_MES(r, false, "construct_tx failed");
  ADD_CUSTOM_EVENT(events, tx_3_a);
  MAKE_NEXT_BLOCK_TX1(events, blk_6, blk_5r, miner_acc, tx_3_a);

  // tx_3_b: Alice -> miner, alice_amount - TESTS_DEFAULT_FEE, big decoy set
  sources.clear();
  destinations.clear();
  nmix = 10;
  CHECK_AND_ASSERT_MES(fill_tx_sources_and_destinations(events, blk_6, alice_acc, miner_acc, alice_amount - TESTS_DEFAULT_FEE, TESTS_DEFAULT_FEE, nmix, sources, destinations), false, "");
  CHECK_AND_ASSERT_MES(shuffle_source_entries(sources), false, "shuffle_source_entries failed");
  transaction tx_3_b{};
  r = construct_tx(alice_acc.get_keys(), sources, destinations, events, this, tx_3_b);
  CHECK_AND_ASSERT_MES(r, false, "construct_tx failed");
  ADD_CUSTOM_EVENT(events, tx_3_b);
  MAKE_NEXT_BLOCK_TX1(events, blk_7, blk_6, miner_acc, tx_3_b);

  // make sure Alice has no coins left
  DO_CALLBACK_PARAMS(events, "check_balance", params_check_balance(ALICE_ACC_IDX, 0, 0, 0, 0, 0));

  return true;
}

//------------------------------------------------------------------------------

zarcanum_in_alt_chain::zarcanum_in_alt_chain()
{
  REGISTER_CALLBACK_METHOD(zarcanum_in_alt_chain, c1);
  m_hardforks.set_hardfork_height(ZANO_HARDFORK_04_ZARCANUM, 23);
}

bool zarcanum_in_alt_chain::generate(std::vector<test_event_entry>& events) const
{
  uint64_t ts = test_core_time::get_time();
  m_accounts.resize(TOTAL_ACCS_COUNT);
  account_base& miner_acc = m_accounts[MINER_ACC_IDX]; miner_acc.generate(); miner_acc.set_createtime(ts);
  account_base& alice_acc = m_accounts[ALICE_ACC_IDX]; alice_acc.generate(); alice_acc.set_createtime(ts);
  account_base& bob_acc =   m_accounts[BOB_ACC_IDX];   bob_acc.generate();   bob_acc.set_createtime(ts);
  MAKE_GENESIS_BLOCK(events, blk_0, miner_acc, ts);
  DO_CALLBACK(events, "configure_core"); // necessary to set m_hardforks
  REWIND_BLOCKS_N_WITH_TIME(events, blk_0r, blk_0, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  uint64_t alice_amount = COIN * 100;
  MAKE_TX(events, tx_0, miner_acc, alice_acc, alice_amount, blk_0r);
  MAKE_NEXT_BLOCK_TX1(events, blk_1, blk_0r, miner_acc, tx_0);

  REWIND_BLOCKS_N_WITH_TIME(events, blk_1r, blk_1, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  std::list<currency::account_base> alice_stake_sources({ alice_acc });
  MAKE_NEXT_POS_BLOCK(events, blk_2, blk_1r, alice_acc, alice_stake_sources);

  DO_CALLBACK_PARAMS(events, "check_hardfork_inactive", static_cast<size_t>(ZANO_HARDFORK_04_ZARCANUM));
  MAKE_NEXT_BLOCK(events, blk_3, blk_2, miner_acc);
  DO_CALLBACK_PARAMS(events, "check_hardfork_active", static_cast<size_t>(ZANO_HARDFORK_04_ZARCANUM));
  
  uint64_t bob_amount = COIN * 100;
  MAKE_TX(events, tx_1, miner_acc, bob_acc, bob_amount, blk_3);
  //make another tx just to create more decoys to fit hf4 rules of 16 decoys
  account_base carol_acc; carol_acc.generate();
  MAKE_TX(events, tx_1_1, miner_acc, carol_acc, bob_amount, blk_3);
  MAKE_NEXT_BLOCK_TX_LIST(events, blk_4, blk_3, miner_acc, std::list<transaction>({ tx_1, tx_1_1 }));

  //                                   HF4
  //                                    |
  //  0     10    11    21    22    23  | 24    34    35    36   <- blockchain height
  // (0 )..(0r)- (1 )..(1r)- !2 !- (3 )- (4 )..(4r)- (5 )        <- main chain
  //             tx_0                    tx_1    \   tx_2a
  //                                              \  tx_2b
  //                                                -!5a!- (6a)  <- alt chain

  REWIND_BLOCKS_N_WITH_TIME(events, blk_4r, blk_4, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  // Bob: move all to miner
  MAKE_TX(events, tx_2a, bob_acc, miner_acc, bob_amount - TESTS_DEFAULT_FEE, blk_4r);
  // Miner: a little to Alice
  MAKE_TX(events, tx_2b, miner_acc, alice_acc, COIN, blk_4r);
  MAKE_NEXT_BLOCK_TX_LIST(events, blk_5, blk_4r, miner_acc, std::list<transaction>({ tx_2a, tx_2b }));

  // now in the main chain Bob has zero coins
  // check it in gen time ...
  CREATE_TEST_WALLET(bob_wlt, bob_acc, blk_0);
  REFRESH_TEST_WALLET_AT_GEN_TIME(events, bob_wlt, blk_5, 3 * CURRENCY_MINED_MONEY_UNLOCK_WINDOW + 5);
  CHECK_TEST_WALLET_BALANCE_AT_GEN_TIME(bob_wlt, 0);
  // ... and in play time
  DO_CALLBACK_PARAMS(events, "check_balance", params_check_balance(BOB_ACC_IDX, 0));

  // TODO: check PoS mining against already spent key image 

  //                                   HF4
  //                                    |
  //  0  .. 10    11    21    22    23  | 24 .. 34    35    36 .. 45    46    47   <- blockchain height
  // (0 )..(0r)- (1 )..(1r)- !2 !- (3 )- (4 )..(4r)- (5 )-                         <- alt chain
  //             tx_0                    tx_1    \   tx_2a
  //                                              \  tx_2b
  //                                               \                       c1
  //                                                -!5a!- (6a)- . . . (6ar)|(c1)  <- main chain

  std::list<currency::account_base> bob_stake_sources({ bob_acc });
  MAKE_NEXT_POS_BLOCK(events, blk_5a, blk_4r, bob_acc, bob_stake_sources); // NOTE: tx_2a and blk_5a spend the same Bob's output 
  MAKE_NEXT_BLOCK(events, blk_6a, blk_5a, miner_acc);

  DO_CALLBACK_PARAMS(events, "check_top_block", params_top_block(blk_6a));

  REWIND_BLOCKS_N_WITH_TIME(events, blk_6ar, blk_6a, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  DO_CALLBACK(events, "c1");

  //                                   HF4
  //                                    |
  //  0  .. 10    11    21    22    23  | 24 .. 34    35    36 .. 45    46    47   <- blockchain height
  // (0 )..(0r)- (1 )..(1r)- !2 !- (3 )- (4 )..(4r)- (5 )- . . . (5r)- !6 !- (7 )  <- main chain
  //             tx_0                    tx_1    \   tx_2a
  //                                              \  tx_2b
  //                                               \                        c1
  //                                                -!5a!- (6a)- . . . (6ar)|(c1)  <- alt chain

  REWIND_BLOCKS_N_WITH_TIME(events, blk_5r, blk_5, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  MAKE_NEXT_POS_BLOCK(events, blk_6, blk_5r, alice_acc, alice_stake_sources);
  MAKE_NEXT_BLOCK(events, blk_7, blk_6, miner_acc);
  MAKE_NEXT_BLOCK(events, blk_8, blk_7, miner_acc);

  DO_CALLBACK_PARAMS(events, "check_top_block", params_top_block(blk_8));

  return true;
}

bool zarcanum_in_alt_chain::c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events)
{
  bool r = false;
  std::shared_ptr<tools::wallet2> alice_wlt = init_playtime_test_wallet(events, c, ALICE_ACC_IDX);
  alice_wlt->refresh();
  std::shared_ptr<tools::wallet2> bob_wlt = init_playtime_test_wallet(events, c, BOB_ACC_IDX);
  bob_wlt->refresh();

  // tx_2a, tx_2b
  CHECK_AND_FORCE_ASSERT_MES(c.get_pool_transactions_count() == 2, false, "Incorrect txs count in the pool: " << c.get_pool_transactions_count());

  uint64_t stub = 0;
  uint64_t alice_balance_before = alice_wlt->balance(stub);
  uint64_t bob_balance_before   = bob_wlt->balance(stub);

  uint64_t transfer_amount  = COIN;
  uint64_t transfer_fee     = TESTS_DEFAULT_FEE * 3;
  size_t nmix = 36;
  try {
    bob_wlt->transfer(transfer_amount, nmix, m_accounts[ALICE_ACC_IDX].get_public_address(), transfer_fee);
  }  
  catch (...)
  {
  }

  CHECK_AND_FORCE_ASSERT_MES(c.get_pool_transactions_count() == 3, false, "Incorrect txs count in the pool: " << c.get_pool_transactions_count());

  r = mine_next_pow_block_in_playtime(m_accounts[MINER_ACC_IDX].get_public_address(), c);
  CHECK_AND_ASSERT_MES(r, false, "mine_next_pow_block_in_playtime failed");

  // tx_2a can't be added as it's ki is spent
  CHECK_AND_FORCE_ASSERT_MES(c.get_pool_transactions_count() == 1, false, "Incorrect txs count in the pool: " << c.get_pool_transactions_count());

  alice_wlt->refresh();
  CHECK_AND_ASSERT_MES(check_balance_via_wallet(*alice_wlt, "Alice", alice_balance_before + transfer_amount + COIN), false, ""); // COIN is from tx_2b

  bob_wlt->refresh();
  CHECK_AND_ASSERT_MES(check_balance_via_wallet(*bob_wlt, "Bob", bob_balance_before - transfer_amount- transfer_fee), false, "");

  return true;
}

//------------------------------------------------------------------------------

zarcanum_block_with_txs::zarcanum_block_with_txs()
{
  REGISTER_CALLBACK_METHOD(zarcanum_block_with_txs, c1);
  m_hardforks.set_hardfork_height(ZANO_HARDFORK_03,           0);
  m_hardforks.set_hardfork_height(ZANO_HARDFORK_04_ZARCANUM, 23);
}

bool zarcanum_block_with_txs::generate(std::vector<test_event_entry>& events) const
{
  // Test idea: make sure Zarcanum PoS block can have txs and the sum of fees is correctly added to the block reward

  uint64_t ts = test_core_time::get_time();
  m_accounts.resize(TOTAL_ACCS_COUNT);
  account_base& miner_acc = m_accounts[MINER_ACC_IDX]; miner_acc.generate(); miner_acc.set_createtime(ts);
  account_base& alice_acc = m_accounts[ALICE_ACC_IDX]; alice_acc.generate(); alice_acc.set_createtime(ts);
  account_base& bob_acc =   m_accounts[BOB_ACC_IDX];   bob_acc.generate();   bob_acc.set_createtime(ts);
  MAKE_GENESIS_BLOCK(events, blk_0, miner_acc, ts);
  DO_CALLBACK(events, "configure_core"); // necessary to set m_hardforks
  REWIND_BLOCKS_N_WITH_TIME(events, blk_0r, blk_0, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  //
  // before HF4
  //
  DO_CALLBACK_PARAMS(events, "check_hardfork_active",   static_cast<size_t>(ZANO_HARDFORK_03));
  DO_CALLBACK_PARAMS(events, "check_hardfork_inactive", static_cast<size_t>(ZANO_HARDFORK_04_ZARCANUM));

  // transfer few coins to Alice (one UTXO)
  m_alice_balance = MK_TEST_COINS(100);
  MAKE_TX(events, tx_0, miner_acc, alice_acc, m_alice_balance, blk_0r);
  MAKE_NEXT_BLOCK_TX1(events, blk_1, blk_0r, miner_acc, tx_0);

  // rewind blocks and make sure Alice has received the coins
  REWIND_BLOCKS_N_WITH_TIME(events, blk_1r, blk_1, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  DO_CALLBACK_PARAMS(events, "check_balance", params_check_balance(ALICE_ACC_IDX, m_alice_balance, m_alice_balance, 0, 0, 0));

  // then miner sends few coins to Bob via a tx with a big fee amount
  std::list<currency::account_base> alice_stake_sources({ alice_acc });
  uint64_t fee = MK_TEST_COINS(123);
  MAKE_TX_FEE(events, tx_1, miner_acc, bob_acc, MK_TEST_COINS(1000), fee, blk_1r);

  // and Alice mines a PoS block with this tx -- so Alice is expected to receive the fee
  MAKE_NEXT_POS_BLOCK_TX1(events, blk_2, blk_1r, alice_acc, alice_stake_sources, tx_1);

  // make sure Alice received both block reward and the fee
  uint64_t mined_amount = COIN + fee;
  DO_CALLBACK_PARAMS(events, "check_balance", params_check_balance(ALICE_ACC_IDX, m_alice_balance + mined_amount, 0, mined_amount, 0, 0));
  m_alice_balance += mined_amount;

  //
  // after HF4
  //
  MAKE_NEXT_BLOCK(events, blk_3_, blk_2, miner_acc);
  MAKE_NEXT_BLOCK(events, blk_3, blk_3_, miner_acc);
  DO_CALLBACK_PARAMS(events, "check_hardfork_active", static_cast<size_t>(ZANO_HARDFORK_04_ZARCANUM));

  MAKE_TX(events, tx_2, miner_acc, alice_acc, MK_TEST_COINS(200), blk_3);
  MAKE_NEXT_BLOCK_TX1(events, blk_4, blk_3, miner_acc, tx_2);
  m_alice_balance += MK_TEST_COINS(200);

  REWIND_BLOCKS_N_WITH_TIME(events, blk_4r, blk_4, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW+5);
  DO_CALLBACK_PARAMS(events, "check_balance", params_check_balance(ALICE_ACC_IDX, m_alice_balance, m_alice_balance, mined_amount, 0, 0));

  // then miner sends few coins to Bob via a tx with a big fee amount
  fee = MK_TEST_COINS(456);
  MAKE_TX_FEE(events, tx_3, miner_acc, bob_acc, MK_TEST_COINS(1000), fee, blk_4r);

  // and Alice mines a PoS block with this tx -- so Alice is expected to receive the fee
  MAKE_NEXT_POS_BLOCK_TX1(events, blk_5, blk_4r, alice_acc, alice_stake_sources, tx_3);

  // make sure Alice received block reward but not received the fee
  uint64_t mined_amount_2 = COIN /* + fee */;
  DO_CALLBACK_PARAMS(events, "check_balance", params_check_balance(ALICE_ACC_IDX, m_alice_balance + mined_amount_2, UINT64_MAX, mined_amount + mined_amount_2, 0, 0));
  m_alice_balance += mined_amount_2;



  return true;
}

bool zarcanum_block_with_txs::c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events)
{
  return true;
}

//------------------------------------------------------------------------------

zarcanum_in_alt_chain_2::zarcanum_in_alt_chain_2()
{
  REGISTER_CALLBACK_METHOD(zarcanum_in_alt_chain_2, c1);
  REGISTER_CALLBACK_METHOD(zarcanum_in_alt_chain_2, configure_core);
}

bool zarcanum_in_alt_chain_2::configure_core(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events)
{
  if (!wallet_test::configure_core(c, ev_index, events))
    return false;

  currency::core_runtime_config pc = c.get_blockchain_storage().get_core_runtime_config();
  pc.min_coinstake_age = POS_MINIMUM_COINSTAKE_AGE; // note using main chain setting here
  c.get_blockchain_storage().set_core_runtime_config(pc);

  return true;
}

bool zarcanum_in_alt_chain_2::generate(std::vector<test_event_entry>& events) const
{
  //
  // Test idea:
  // (test is intended to be used for >= HF4)
  // 

  // if any of the following constants changed in future this test sould be carefully reviewed
  static_assert(CURRENCY_HF4_MANDATORY_MIN_COINAGE == 10);
  static_assert(POS_MINIMUM_COINSTAKE_AGE == 10);
  static_assert(CURRENCY_MINED_MONEY_UNLOCK_WINDOW == 10);

  bool r = false;
  uint64_t ts = test_core_time::get_time();
  m_accounts.resize(TOTAL_ACCS_COUNT);
  account_base& miner_acc = m_accounts[MINER_ACC_IDX]; miner_acc.generate(); miner_acc.set_createtime(ts);
  account_base& alice_acc = m_accounts[ALICE_ACC_IDX]; alice_acc.generate(); alice_acc.set_createtime(ts);
  account_base& bob_acc =   m_accounts[BOB_ACC_IDX];   bob_acc.generate();   bob_acc.set_createtime(ts);
  account_base& carol_acc = m_accounts[CAROL_ACC_IDX]; carol_acc.generate(); carol_acc.set_createtime(ts);
  MAKE_GENESIS_BLOCK(events, blk_0, miner_acc, ts);
  DO_CALLBACK(events, "configure_core"); // default configure_core callback will initialize core runtime config with m_hardforks
  REWIND_BLOCKS_N(events, blk_0r, blk_0, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  // this test requires at least HF4
  DO_CALLBACK_PARAMS(events, "check_hardfork_active", static_cast<size_t>(ZANO_HARDFORK_04_ZARCANUM));

  // transfer some coins to Alice, Bob and Carol in a single tx
  std::vector<tx_destination_entry> destinations;
  destinations.emplace_back(MK_TEST_COINS(99), alice_acc.get_public_address());
  destinations.emplace_back(MK_TEST_COINS(98), bob_acc.get_public_address());
  destinations.emplace_back(MK_TEST_COINS(97), carol_acc.get_public_address());
  transaction tx_0{};
  r = construct_tx_to_key(m_hardforks, events, tx_0, blk_0r, miner_acc, destinations);
  CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key failed");
  ADD_CUSTOM_EVENT(events, tx_0);

  // create blk_1 (height 11), note that all stake sources originate from this block
  MAKE_NEXT_BLOCK_TX1(events, blk_1, blk_0r, miner_acc, tx_0);

  //std::list<currency::account_base> alice_stake_sources({ alice_acc });

  //
  // main chain checks
  //

  // rewind 8 blocks
  REWIND_BLOCKS_N_WITH_TIME(events, blk_1r, blk_1, miner_acc, 8);

  {
    // PoS block at height 20 cannot use stake output from block 11 (20 - 11 = 9, 9 < 10)
    block blk_2_pos_bad{};
    CHECK_AND_ASSERT_MES(make_next_pos_block(generator, events, blk_1r, alice_acc, MK_TEST_COINS(1), 0, std::vector<transaction>{}, fts_none, blk_2_pos_bad), false, "");
    generator.add_block_info(blk_2_pos_bad, std::list<transaction>{});
    DO_CALLBACK(events, "mark_invalid_block");
    ADD_CUSTOM_EVENT(events, blk_2_pos_bad);
  }

  // rewind 1 block
  MAKE_NEXT_BLOCK(events, blk_2, blk_1r, miner_acc);

  // PoS block at height 21 CAN use stake output from block 11 (21 - 11 = 10)
  block blk_3{};
  CHECK_AND_ASSERT_MES(make_next_pos_block(generator, events, blk_2, alice_acc, MK_TEST_COINS(1), 0, std::vector<transaction>{}, fts_none, blk_3), false, "");
  generator.add_block_info(blk_3, std::list<transaction>{});
  ADD_CUSTOM_EVENT(events, blk_3);

  // PoS block at height 22 CAN use stake output from block 11 (22 - 11 = 11)
  // note using Bob account for staking
  block blk_4{};
  CHECK_AND_ASSERT_MES(make_next_pos_block(generator, events, blk_3, bob_acc, MK_TEST_COINS(1), 0, std::vector<transaction>{}, fts_none, blk_4), false, "");
  generator.add_block_info(blk_4, std::list<transaction>{});
  ADD_CUSTOM_EVENT(events, blk_4);


  //
  // alt chain checks
  //

  // make an alt chain
  MAKE_NEXT_BLOCK(events, blk_2a, blk_1r, miner_acc);
  MAKE_NEXT_BLOCK(events, blk_3a, blk_2a, miner_acc);
  MAKE_NEXT_BLOCK(events, blk_4a, blk_3a, miner_acc);
  REWIND_POS_BLOCKS_N_WITH_TIME(events, blk_between_4a_and_blk_5a, blk_4a, miner_acc, { miner_acc }, 2)   //event 41
  MAKE_NEXT_BLOCK(events, blk_5a, blk_between_4a_and_blk_5a, miner_acc);                                                     //event 43
  // this altchain should win and previous PoS block are now in alt chain
  DO_CALLBACK_PARAMS(events, "check_top_block", params_top_block{blk_5a});

  {
    // alt PoS block at height 20 cannot use stake output from block 11 (20 - 11 = 9, 9 < 10)
    // note using carol_acc
    block blk_2a_pos_bad{};
    CHECK_AND_ASSERT_MES(make_next_pos_block(generator, events, blk_1r, carol_acc, MK_TEST_COINS(1), 0, std::vector<transaction>{}, fts_none, blk_2a_pos_bad), false, "");
    generator.add_block_info(blk_2a_pos_bad, std::list<transaction>{});
    DO_CALLBACK(events, "mark_invalid_block");
    ADD_CUSTOM_EVENT(events, blk_2a_pos_bad);
  }

  // rewind 1 block
  MAKE_NEXT_BLOCK(events, blk_2b, blk_1r, miner_acc);

  // alt PoS block at height 21 CAN use stake output from block 11 (21 - 11 = 10)
  block blk_3b{};
  CHECK_AND_ASSERT_MES(make_next_pos_block(generator, events, blk_2b, carol_acc, MK_TEST_COINS(1), 0, std::vector<transaction>{}, fts_none, blk_3b), false, "");
  generator.add_block_info(blk_3b, std::list<transaction>{});
  ADD_CUSTOM_EVENT(events, blk_3b);

  // alt PoS block at height 22 CAN use stake output from block 11 (22 - 11 = 11)
  // note using Bob account for staking
  block blk_4b{};
  CHECK_AND_ASSERT_MES(make_next_pos_block(generator, events, blk_3b, bob_acc, MK_TEST_COINS(1), 0, std::vector<transaction>{}, fts_none, blk_4b), false, "");
  generator.add_block_info(blk_4b, std::list<transaction>{});
  ADD_CUSTOM_EVENT(events, blk_4b);


  // make sure the chain switching did not occured
  DO_CALLBACK_PARAMS(events, "check_top_block", params_top_block{blk_5a});


  // in 10th block we can stake the output
  //MAKE_NEXT_POS_BLOCK(events, blk_2, blk_1r, alice_acc, alice_stake_sources);

  //DO_CALLBACK_PARAMS(events, "check_hardfork_inactive", static_cast<size_t>(ZANO_HARDFORK_04_ZARCANUM));
  //MAKE_NEXT_BLOCK(events, blk_3, blk_2, miner_acc);
  //DO_CALLBACK_PARAMS(events, "check_hardfork_active", static_cast<size_t>(ZANO_HARDFORK_04_ZARCANUM));

  //uint64_t bob_amount = COIN * 100;
  //MAKE_TX(events, tx_1, miner_acc, bob_acc, bob_amount, blk_3);
  ////make another tx just to create more decoys to fit hf4 rules of 16 decoys
  //account_base carol_acc; carol_acc.generate();
  //MAKE_TX(events, tx_1_1, miner_acc, carol_acc, bob_amount, blk_3);
  //MAKE_NEXT_BLOCK_TX_LIST(events, blk_4, blk_3, miner_acc, std::list<transaction>({ tx_1, tx_1_1 }));

  //                                   HF4
  //                                    |
  //  0     10    11    21    22    23  | 24    34    35    36   <- blockchain height
  // (0 )..(0r)- (1 )..(1r)- !2 !- (3 )- (4 )..(4r)- (5 )        <- main chain
  //             tx_0                    tx_1    \   tx_2a
  //                                              \  tx_2b
  //                                                -!5a!- (6a)  <- alt chain

  //REWIND_BLOCKS_N_WITH_TIME(events, blk_4r, blk_4, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  //// Bob: move all to miner
  //MAKE_TX(events, tx_2a, bob_acc, miner_acc, bob_amount - TESTS_DEFAULT_FEE, blk_4r);
  //// Miner: a little to Alice
  //MAKE_TX(events, tx_2b, miner_acc, alice_acc, COIN, blk_4r);
  //MAKE_NEXT_BLOCK_TX_LIST(events, blk_5, blk_4r, miner_acc, std::list<transaction>({ tx_2a, tx_2b }));

  //// now in the main chain Bob has zero coins
  //// check it in gen time ...
  //CREATE_TEST_WALLET(bob_wlt, bob_acc, blk_0);
  //REFRESH_TEST_WALLET_AT_GEN_TIME(events, bob_wlt, blk_5, 3 * CURRENCY_MINED_MONEY_UNLOCK_WINDOW + 5);
  //CHECK_TEST_WALLET_BALANCE_AT_GEN_TIME(bob_wlt, 0);
  //// ... and in play time
  //DO_CALLBACK_PARAMS(events, "check_balance", params_check_balance(BOB_ACC_IDX, 0));


  return true;
}

bool zarcanum_in_alt_chain_2::c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events)
{
  return true;
}

//------------------------------------------------------------------------------
// block_template_and_invalid_tx_proofs
//------------------------------------------------------------------------------

// ways to make a tx's range proof or asset surjection proof invalid
enum bad_proof_kind : uint64_t
{
  // zc_outs_range_proof (Bulletproof+)
  bpk_rp_a0_off_curve,                // A0 set off-curve
  bpk_rp_a0_torsion,                  // A0 set to a torsion point
  bpk_rp_commitment_off_curve,        // an aggregation commitment set off-curve
  bpk_rp_scalar_tampered,             // bpp.r shifted by one
  bpk_rp_aggregation_scalar_tampered, // aggregation_proof.y0s[0] shifted by one
  bpk_rp_removed,                     // the range proof removed
  bpk_rp_from_other_tx,               // the range proof replaced with the one of another valid tx
  // zc_asset_surjection_proof (BGE)
  bpk_asp_bge_A_off_curve,            // bge_proofs[0].A set off-curve
  bpk_asp_bge_B_off_curve,            // bge_proofs[0].B set off-curve
  bpk_asp_bge_Pk0_off_curve,          // bge_proofs[0].Pk[0] set off-curve
  bpk_asp_bge_scalar_tampered,        // bge_proofs[0].y shifted by one
  bpk_asp_removed,                    // the ASP removed
  bpk_asp_from_other_tx,              // the ASP replaced with the one of another valid tx
  bpk_asp_blinded_asset_id_off_curve, // an output's blinded_asset_id set off-curve
  bpk_asp_pseudo_out_off_curve,       // an input's pseudo_out_blinded_asset_id set off-curve
};

// an off-curve point encoding and an on-curve order-8 torsion point
static bool get_invalid_test_points(crypto::public_key& pk_off_curve, crypto::public_key& pk_torsion)
{
  CHECK_AND_ASSERT_TRUE(epee::string_tools::hex_to_pod("02b056c3eba674f2dcd0e3b7679d1ba29e7745a41b84a0d731cdfd6805539bda", pk_off_curve));
  CHECK_AND_ASSERT_TRUE(epee::string_tools::hex_to_pod("26e8958fc2b227b045c3f489f2ef98f0d5dfac05d3c63339b13802886d53fc05", pk_torsion));

  crypto::point_t tmp{};
  CHECK_AND_ASSERT_TRUE(!tmp.from_public_key(pk_off_curve)); // off-curve encoding really doesn't decode
  CHECK_AND_ASSERT_TRUE(tmp.from_public_key(pk_torsion));
  CHECK_AND_ASSERT_TRUE(!tmp.is_in_main_subgroup());
  return true;
}

const char* get_bad_proof_kind_name(bad_proof_kind k)
{
  switch (k)
  {
  case bpk_rp_a0_off_curve:                return "range-proof A0 off-curve";
  case bpk_rp_a0_torsion:                  return "range-proof A0 torsion";
  case bpk_rp_commitment_off_curve:        return "range-proof aggregation commitment off-curve";
  case bpk_rp_scalar_tampered:             return "range-proof scalar tampered";
  case bpk_rp_aggregation_scalar_tampered: return "range-proof aggregation scalar tampered";
  case bpk_rp_removed:                     return "range-proof removed";
  case bpk_rp_from_other_tx:               return "range-proof from another tx";
  case bpk_asp_bge_A_off_curve:            return "ASP BGE A off-curve";
  case bpk_asp_bge_B_off_curve:            return "ASP BGE B off-curve";
  case bpk_asp_bge_Pk0_off_curve:          return "ASP BGE Pk[0] off-curve";
  case bpk_asp_bge_scalar_tampered:        return "ASP BGE scalar tampered";
  case bpk_asp_removed:                    return "ASP removed";
  case bpk_asp_from_other_tx:              return "ASP from another tx";
  case bpk_asp_blinded_asset_id_off_curve: return "ASP output blinded_asset_id off-curve";
  case bpk_asp_pseudo_out_off_curve:       return "ASP input pseudo_out_blinded_asset_id off-curve";
  default:                                 return "unknown";
  }
}

// corrupt an element of the zc_outs_range_proof (Bulletproof+) of tx
static bool corrupt_zc_outs_range_proof(currency::transaction& tx, bad_proof_kind k, const crypto::public_key& pk_off_curve, const crypto::public_key& pk_torsion)
{
  for (auto& pv : tx.proofs)
  {
    if (pv.type() == typeid(currency::zc_outs_range_proof))
    {
      currency::zc_outs_range_proof& zcrp = boost::get<currency::zc_outs_range_proof>(pv);
      switch (k)
      {
      case bpk_rp_a0_off_curve:    zcrp.bpp.A0 = pk_off_curve;      break;
      case bpk_rp_a0_torsion:      zcrp.bpp.A0 = pk_torsion;        break;
      case bpk_rp_scalar_tampered: zcrp.bpp.r += crypto::c_scalar_1; break;
      case bpk_rp_commitment_off_curve:
        CHECK_AND_ASSERT_MES(!zcrp.aggregation_proof.amount_commitments_for_rp_aggregation.empty(), false, "no aggregation commitments to corrupt");
        zcrp.aggregation_proof.amount_commitments_for_rp_aggregation[0] = pk_off_curve;
        break;
      case bpk_rp_aggregation_scalar_tampered:
        CHECK_AND_ASSERT_MES(!zcrp.aggregation_proof.y0s.empty(), false, "no aggregation proof scalars to corrupt");
        zcrp.aggregation_proof.y0s[0] += crypto::c_scalar_1;
        break;
      default: CHECK_AND_ASSERT_MES(false, false, "unexpected kind for range-proof corruption");
      }
      return true;
    }
  }
  LOG_ERROR("tx " << get_transaction_hash(tx) << " has no zc_outs_range_proof to corrupt");
  return false;
}

// corrupt an element of a BGE_proof of the zc_asset_surjection_proof of tx
static bool corrupt_zc_asset_surjection_proof(currency::transaction& tx, bad_proof_kind k, const crypto::public_key& pk_off_curve)
{
  for (auto& pv : tx.proofs)
  {
    if (pv.type() == typeid(currency::zc_asset_surjection_proof))
    {
      currency::zc_asset_surjection_proof& asp = boost::get<currency::zc_asset_surjection_proof>(pv);
      CHECK_AND_ASSERT_MES(!asp.bge_proofs.empty(), false, "no bge_proofs to corrupt");
      crypto::BGE_proof_s& bge = asp.bge_proofs[0];
      switch (k)
      {
      case bpk_asp_bge_A_off_curve:     bge.A = pk_off_curve;         break;
      case bpk_asp_bge_B_off_curve:     bge.B = pk_off_curve;         break;
      case bpk_asp_bge_scalar_tampered: bge.y += crypto::c_scalar_1;  break;
      case bpk_asp_bge_Pk0_off_curve:
        CHECK_AND_ASSERT_MES(!bge.Pk.empty(), false, "bge_proofs[0] has no Pk to corrupt");
        bge.Pk[0] = pk_off_curve;
        break;
      default: CHECK_AND_ASSERT_MES(false, false, "unexpected kind for ASP BGE corruption");
      }
      return true;
    }
  }
  LOG_ERROR("tx " << get_transaction_hash(tx) << " has no zc_asset_surjection_proof to corrupt");
  return false;
}

template<typename proof_t>
static bool remove_tx_proof(currency::transaction& tx)
{
  const size_t proofs_count = tx.proofs.size();
  tx.proofs.erase(std::remove_if(tx.proofs.begin(), tx.proofs.end(), [](const auto& pv) { return pv.type() == typeid(proof_t); }), tx.proofs.end());
  return tx.proofs.size() != proofs_count;
}

template<typename proof_t>
static bool replace_tx_proof_with_other_tx_one(currency::transaction& tx, const currency::transaction& other_tx)
{
  const proof_t* p_other_proof = currency::get_type_in_variant_container<const proof_t>(other_tx.proofs);
  CHECK_AND_ASSERT_MES(p_other_proof != nullptr, false, "other tx " << get_transaction_hash(other_tx) << " has no " << typeid(proof_t).name());
  for (auto& pv : tx.proofs)
  {
    if (pv.type() == typeid(proof_t))
    {
      pv = *p_other_proof;
      return true;
    }
  }
  LOG_ERROR("tx " << get_transaction_hash(tx) << " has no " << typeid(proof_t).name() << " to replace");
  return false;
}

// dispatch a corruption of the requested kind into the appropriate part of tx; other_tx is a valid tx of the same shape
bool corrupt_tx_proof(currency::transaction& tx, bad_proof_kind k, const currency::transaction& other_tx)
{
  crypto::public_key pk_off_curve{}, pk_torsion{};
  CHECK_AND_ASSERT_TRUE(get_invalid_test_points(pk_off_curve, pk_torsion));

  switch (k)
  {
  case bpk_rp_a0_off_curve:
  case bpk_rp_a0_torsion:
  case bpk_rp_commitment_off_curve:
  case bpk_rp_scalar_tampered:
  case bpk_rp_aggregation_scalar_tampered:
    return corrupt_zc_outs_range_proof(tx, k, pk_off_curve, pk_torsion);

  case bpk_rp_removed:
    return remove_tx_proof<currency::zc_outs_range_proof>(tx);

  case bpk_rp_from_other_tx:
    return replace_tx_proof_with_other_tx_one<currency::zc_outs_range_proof>(tx, other_tx);

  case bpk_asp_bge_A_off_curve:
  case bpk_asp_bge_B_off_curve:
  case bpk_asp_bge_Pk0_off_curve:
  case bpk_asp_bge_scalar_tampered:
    return corrupt_zc_asset_surjection_proof(tx, k, pk_off_curve);

  case bpk_asp_removed:
    return remove_tx_proof<currency::zc_asset_surjection_proof>(tx);

  case bpk_asp_from_other_tx:
    return replace_tx_proof_with_other_tx_one<currency::zc_asset_surjection_proof>(tx, other_tx);

  case bpk_asp_blinded_asset_id_off_curve:
    // corrupt the blinded_asset_id of the first zarcanum output
    for (auto& out_v : tx.vout)
    {
      if (out_v.type() == typeid(currency::tx_out_zarcanum))
      {
        boost::get<currency::tx_out_zarcanum>(out_v).blinded_asset_id = pk_off_curve;
        return true;
      }
    }
    LOG_ERROR("tx " << get_transaction_hash(tx) << " has no tx_out_zarcanum to corrupt");
    return false;

  case bpk_asp_pseudo_out_off_curve:
    // corrupt the pseudo_out_blinded_asset_id of the first ZC input
    for (auto& s : tx.signatures)
    {
      if (s.type() == typeid(currency::ZC_sig))
      {
        boost::get<currency::ZC_sig>(s).pseudo_out_blinded_asset_id = pk_off_curve;
        return true;
      }
    }
    LOG_ERROR("tx " << get_transaction_hash(tx) << " has no ZC_sig to corrupt");
    return false;
  }
  CHECK_AND_ASSERT_MES(false, false, "unknown bad_proof_kind");
}

block_template_and_invalid_tx_proofs::block_template_and_invalid_tx_proofs()
{
  REGISTER_CALLBACK_METHOD(block_template_and_invalid_tx_proofs, c1);
}

bool block_template_and_invalid_tx_proofs::generate(std::vector<test_event_entry>& events) const
{
  // Test idea: a tx with an invalid RP or ASP (corrupted in several ways each, see bad_proof_kind) is rejected by the
  // tx pool. With partial tx proof validation the pool admits it; then it must not break block-template creation or
  // simulation: the bad tx gets blacklisted, leaves the pool and is not admitted again, while a valid good tx in the pool
  // keeps being processed normally.

  GENERATE_ACCOUNT(miner_acc);
  GENERATE_ACCOUNT(alice_acc);
  GENERATE_ACCOUNT(bob_acc);
  m_miner_acc = miner_acc;
  MAKE_GENESIS_BLOCK(events, blk_0, miner_acc, test_core_time::get_time());
  DO_CALLBACK(events, "configure_core"); // necessary to set m_hardforks

  // mine enough
  REWIND_BLOCKS_N(events, blk_0r, blk_0, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW + 1);

  // fund Alice and Bob from separate coinbase outputs, so the good tx (from Alice) and the bad txs (from Bob) never share a key image
  std::vector<currency::tx_destination_entry> fund_dsts;
  fund_dsts.emplace_back(MK_TEST_COINS(100), alice_acc.get_public_address());
  fund_dsts.emplace_back(MK_TEST_COINS(100), bob_acc.get_public_address());
  currency::transaction tx_fund{};
  bool r = construct_tx_to_key(m_hardforks, events, tx_fund, blk_0r, miner_acc, fund_dsts);
  CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key(fund) failed");
  ADD_CUSTOM_EVENT(events, tx_fund);
  MAKE_NEXT_BLOCK_TX1(events, blk_1, blk_0r, miner_acc, tx_fund);
  REWIND_BLOCKS_N(events, blk_1r, blk_1, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  // prepare (but do not mine) a valid good tx: Alice -> miner
  {
    std::vector<currency::tx_destination_entry> dsts;
    dsts.emplace_back(MK_TEST_COINS(10), miner_acc.get_public_address());
    r = construct_tx_to_key(m_hardforks, events, m_good_tx, blk_1r, alice_acc, dsts);
    CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key(good) failed");
  }

  // prepare one bad tx (Bob -> miner) per invalid-proof flavour; all spend Bob's single output (distinct amounts -> distinct tx ids),
  // which is fine because c1 processes them one at a time
  const bad_proof_kind kinds[] = {
    bpk_rp_a0_off_curve, bpk_rp_a0_torsion, bpk_rp_commitment_off_curve,               // RP
    bpk_rp_scalar_tampered, bpk_rp_aggregation_scalar_tampered,
    bpk_rp_removed, bpk_rp_from_other_tx,                                              // RP (whole proof)
    bpk_asp_bge_A_off_curve, bpk_asp_bge_B_off_curve, bpk_asp_bge_Pk0_off_curve,       // ASP (BGE elements)
    bpk_asp_bge_scalar_tampered,
    bpk_asp_removed, bpk_asp_from_other_tx,                                            // ASP (whole proof)
    bpk_asp_blinded_asset_id_off_curve, bpk_asp_pseudo_out_off_curve                   // ASP (non BGE)
  };
  size_t i = 0;
  for (bad_proof_kind bpk : kinds)
  {
    currency::transaction bad_tx{};
    crypto::secret_key bad_tx_secret_key{};
    r = construct_tx_to_key(m_hardforks, events, bad_tx, blk_1r, bob_acc, miner_acc, MK_TEST_COINS(10 + i), TESTS_DEFAULT_FEE, 0, bad_tx_secret_key);
    CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key(bad) failed");
    r = corrupt_tx_proof(bad_tx, bpk, m_good_tx);
    CHECK_AND_ASSERT_MES(r, false, "corrupt_tx_proof failed for variant " << get_bad_proof_kind_name(bpk));
    // proofs are covered by the tx proofs witness (HF8+): seal the tx again, so that the bad proof is the only thing wrong with it
    r = generate_transacion_proofs_witness(bad_tx, bad_tx_secret_key);
    CHECK_AND_ASSERT_MES(r, false, "generate_transacion_proofs_witness failed for variant " << get_bad_proof_kind_name(bpk));
    m_bad_txs.emplace_back(static_cast<uint64_t>(bpk), bad_tx);
    ++i;
  }

  DO_CALLBACK(events, "c1");
  return true;
}

bool block_template_and_invalid_tx_proofs::c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events)
{
  const currency::account_public_address miner_addr = m_miner_acc.get_public_address();
  const crypto::hash good_tx_id = get_transaction_hash(m_good_tx);

  // submit blocks via the submitblock2 RPC, which triggers block-template simulation when a block is rejected
  currency::t_currency_protocol_handler<currency::core> cph(c, nullptr);
  nodetool::node_server<currency::t_currency_protocol_handler<currency::core>> p2p(cph);
  bc_services::bc_offers_service offers_service(nullptr);
  currency::core_rpc_server core_rpc(c, p2p, offers_service);
  core_rpc.set_ignore_connectivity_status(true);
  boost::program_options::options_description core_desc_options;
  currency::core_rpc_server::init_options(core_desc_options);
  boost::program_options::variables_map vm;
  const char* const argv[] = { "", "--rpc-bind-port=0" };
  boost::program_options::store(boost::program_options::parse_command_line(static_cast<int>(sizeof argv / sizeof argv[0]), argv, core_desc_options), vm);
  CHECK_AND_ASSERT_MES(core_rpc.init(vm), false, "core_rpc.init() failed");

  // the pool starts empty (the funding tx has already been mined)
  CHECK_AND_ASSERT_EQ(c.get_pool_transactions_count(), 0);

  // the good tx is admitted to the pool
  currency::tx_verification_context tvc{};
  CHECK_AND_ASSERT_MES(c.handle_incoming_tx(m_good_tx, tvc, false) && tvc.m_added_to_pool, false, "good tx was not accepted into the pool");
  CHECK_AND_ASSERT_EQ(c.get_pool_transactions_count(), 1);

  // all bad txs share Bob's key image, so an admitted one must be removed before the next is processed
  auto take_tx_from_pool = [&](const crypto::hash& tx_id) -> bool
  {
    currency::transaction removed_tx{};
    size_t removed_blob_size = 0;
    uint64_t removed_fee = 0;
    return c.get_tx_pool().take_tx(tx_id, removed_tx, removed_blob_size, removed_fee);
  };

  // each variant is exercised and checked independently; we record a per-variant verdict and fail once at
  // the end, so a single run reports the outcome for every variant
  size_t violations = 0;
  for (const auto& kv : m_bad_txs)
  {
    const bad_proof_kind bpk = static_cast<bad_proof_kind>(kv.first);
    const currency::transaction& bad_tx = kv.second;
    const crypto::hash bad_tx_id = get_transaction_hash(bad_tx);
    const char* bpk_name = get_bad_proof_kind_name(bpk);
    LOG_PRINT_CYAN("=== invalid-proof variant: " << bpk_name << " ===", LOG_LEVEL_0);

    // full tx proof validation (default): the bad tx is rejected
    tvc = currency::tx_verification_context{};
    c.handle_incoming_tx(bad_tx, tvc, false);
    if (!tvc.m_verification_failed || tvc.m_added_to_pool)
    {
      LOG_PRINT_RED("  variant " << bpk_name << ": NOT rejected by the pool with full tx proof validation", LOG_LEVEL_0);
      ++violations;
      if (tvc.m_added_to_pool)
        CHECK_AND_ASSERT_MES(take_tx_from_pool(bad_tx_id), false, "failed to remove bad tx " << bpk_name << " from the pool");
      continue;
    }
    CHECK_AND_ASSERT_EQ(c.get_pool_transactions_count(), 1);

    // partial tx proof validation (without ASP and RP): the bad tx is admitted, unless its input signatures are broken too
    c.get_tx_pool().set_cli_flag_use_partial_tx_proof_validation(true);
    tvc = currency::tx_verification_context{};
    const bool admitted = c.handle_incoming_tx(bad_tx, tvc, false) && tvc.m_added_to_pool;
    c.get_tx_pool().set_cli_flag_use_partial_tx_proof_validation(false);
    const bool bpk_breaks_input_signatures = (bpk == bpk_asp_blinded_asset_id_off_curve || bpk == bpk_asp_pseudo_out_off_curve);
    if (bpk_breaks_input_signatures)
    {
      // these corruptions invalidate the input signatures as well, so the tx is rejected regardless of the pool's proof validation mode
      if (admitted)
      {
        LOG_PRINT_RED("  variant " << bpk_name << ": NOT rejected by the pool with partial tx proof validation", LOG_LEVEL_0);
        ++violations;
        CHECK_AND_ASSERT_MES(take_tx_from_pool(bad_tx_id), false, "failed to remove bad tx " << bpk_name << " from the pool");
      }
      else
      {
        LOG_PRINT_GREEN("  variant " << bpk_name << ": handled correctly (rejected by the pool in both modes)", LOG_LEVEL_0);
      }
      continue;
    }
    if (!admitted)
    {
      LOG_PRINT_RED("  variant " << bpk_name << ": NOT admitted by the pool with partial tx proof validation", LOG_LEVEL_0);
      ++violations;
      continue;
    }
    CHECK_AND_ASSERT_EQ(c.get_pool_transactions_count(), 2);
    CHECK_AND_ASSERT_MES(!c.get_tx_pool().is_tx_raw_id_blacklisted(bad_tx), false, "bad tx " << bpk_name << " was blacklisted before the simulation");

    // build a block template from the pool (now holding the bad tx) and mine it, exactly as a miner would
    currency::block top_block{};
    c.get_blockchain_storage().get_top_block(top_block);
    currency::create_block_template_params cbtp{};
    cbtp.ignore_pow_ts_check = true;
    cbtp.miner_address = miner_addr;
    currency::create_block_template_response cbtr{};
    CHECK_AND_ASSERT_MES(c.get_block_template(cbtp, cbtr), false, "get_block_template failed (variant " << bpk_name << ")");
    currency::block tmpl = cbtr.b;
    tmpl.timestamp = top_block.timestamp + DIFFICULTY_POW_TARGET;
    test_core_time::adjust(tmpl.timestamp);
    CHECK_AND_ASSERT_MES(currency::find_nonce_for_given_block(tmpl, cbtr.diffic, cbtr.height), false, "find_nonce_for_given_block failed (variant " << bpk_name << ")");

    // submit it via the submitblock2 RPC (triggers block-template simulation)
    currency::COMMAND_RPC_SUBMITBLOCK2::request sb_req{};
    sb_req.b = t_serializable_object_to_blob(tmpl);
    currency::COMMAND_RPC_SUBMITBLOCK2::response sb_res{};
    invoke_text_json_for_rpc(core_rpc, "submitblock2", sb_req, sb_res);

    // desired outcome: the bad tx is blacklisted and gone from the pool, the good tx is neither, and the submitted block was not accepted
    const bool bad_blacklisted  = c.get_tx_pool().is_tx_raw_id_blacklisted(bad_tx);
    const bool good_blacklisted = c.get_tx_pool().is_tx_raw_id_blacklisted(m_good_tx);
    const bool bad_in_pool      = c.get_tx_pool().have_tx(bad_tx_id);
    const bool good_in_pool     = c.get_tx_pool().have_tx(good_tx_id);
    currency::block new_top{};
    c.get_blockchain_storage().get_top_block(new_top);
    const bool chain_unchanged = get_block_hash(new_top) == get_block_hash(top_block);

    // a blacklisted tx is not admitted again, even with partial tx proof validation
    c.get_tx_pool().set_cli_flag_use_partial_tx_proof_validation(true);
    tvc = currency::tx_verification_context{};
    c.handle_incoming_tx(bad_tx, tvc, false);
    c.get_tx_pool().set_cli_flag_use_partial_tx_proof_validation(false);
    const bool admitted_again = tvc.m_added_to_pool || c.get_tx_pool().have_tx(bad_tx_id);

    if (bad_blacklisted && !good_blacklisted && !bad_in_pool && good_in_pool && !admitted_again && chain_unchanged)
    {
      LOG_PRINT_GREEN("  variant " << bpk_name << ": handled correctly (bad tx blacklisted, removed from the pool and not admitted again, good tx preserved, chain unchanged)", LOG_LEVEL_0);
    }
    else
    {
      LOG_PRINT_RED("  variant " << bpk_name << ": NOT handled correctly -- bad_blacklisted=" << bad_blacklisted
        << ", good_blacklisted=" << good_blacklisted << ", bad_in_pool=" << bad_in_pool << ", good_in_pool=" << good_in_pool
        << ", admitted_again=" << admitted_again << ", chain_unchanged=" << chain_unchanged, LOG_LEVEL_0);
      ++violations;
      // all bad txs share Bob's key image: make sure this one is out of the way of the next variant
      if (c.get_tx_pool().have_tx(bad_tx_id))
        CHECK_AND_ASSERT_MES(take_tx_from_pool(bad_tx_id), false, "failed to remove bad tx " << bpk_name << " from the pool");
    }

    // the good tx stays put for the next variant
    CHECK_AND_ASSERT_EQ(c.get_pool_transactions_count(), 1);
  }

  // none of the bad txs was ever mined; the good tx, still in the pool and not blacklisted, now passes
  // mine a block to confirm it
  CHECK_AND_ASSERT_MES(mine_next_pow_block_in_playtime(miner_addr, c), false, "the good tx block was not accepted");
  CHECK_AND_ASSERT_MES(c.get_blockchain_storage().have_tx(good_tx_id), false, "the good tx did not make it into the blockchain");
  CHECK_AND_ASSERT_EQ(c.get_pool_transactions_count(), 0);

  // fail once, after every variant has been exercised and logged
  CHECK_AND_ASSERT_MES(violations == 0, false, violations << " invalid-proof variant(s) were NOT handled correctly (see the per-variant log above)");
  return true;
}

//------------------------------------------------------------------------------

bool alt_chain_ring_members_age::generate(std::vector<test_event_entry>& events) const
{
  // Test idea: make sure alt blocks follow the same ring member age rules as main chain blocks:
  //   tx ring member    : at least CURRENCY_HF4_MANDATORY_MIN_COINAGE blocks old, both from the main chain and from the alt chain itself
  //   stake ring member : not newer than the last PoW block
  // Both sides of each boundary are checked. The main chain is kept heavier, so no chain switching occurs.
  //
  //  0  .. 10    11    12 .. 19    20    21 .. 29    30    31    32 .. 36    37    38    39 .. 47    48    49    50    51   <- height
  // (0 )..(0r)- (1 )- (  )..(1r)- (2 )- (  )..(  )- (  )- (  )- (  )..(2r)- (3 )- !4 !- !  !..!4r!- (5 )- !6 !- (7 )- !8 !  <- main chain
  //             tx_0           |     |                                      tx_3  tx_4           |
  //                            |     |                                                           |- !5c!      stake from 37: accepted (37 <= 37, the last PoW)
  //                            |     |                                                           \- #5c_bad#  stake from 38: rejected (38 > 37)
  //                            |     |- (3a)                                                                  tx_5 from 11: accepted (21 - 11 = 10)
  //                            |     \- (3b)..(  )- (4b)- (5b)                                                tx_8, tx_9 from 21: accepted (31 - 21 = 10)
  //                            |        tx_6     |- #4b_bad_1#                                                tx_8 from 21: rejected (30 - 21 = 9)
  //                            |        tx_7     \- #4b_bad_2#                                                tx_9 from 21: rejected (refs by id, HF4 only)
  //                            \- #2a_bad#                                                                    tx_5 from 11: rejected (20 - 11 = 9)

  static_assert(CURRENCY_HF4_MANDATORY_MIN_COINAGE == 10); // the heights above rely on it

  bool r = false;
  GENERATE_ACCOUNT(miner_acc);
  GENERATE_ACCOUNT(alice_acc);
  GENERATE_ACCOUNT(bob_acc);
  GENERATE_ACCOUNT(carol_acc);
  GENERATE_ACCOUNT(dan_acc);
  GENERATE_ACCOUNT(eve_acc);
  std::list<account_base> miner_stake_sources({ miner_acc });

  MAKE_GENESIS_BLOCK(events, blk_0, miner_acc, test_core_time::get_time());
  DO_CALLBACK(events, "configure_core"); // necessary to set m_hardforks
  REWIND_BLOCKS_N_WITH_TIME(events, blk_0r, blk_0, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);
  DO_CALLBACK_PARAMS(events, "check_hardfork_active", static_cast<size_t>(ZANO_HARDFORK_04_ZARCANUM));

  std::vector<tx_destination_entry> destinations;
  destinations.emplace_back(MK_TEST_COINS(10), alice_acc.get_public_address());
  destinations.emplace_back(MK_TEST_COINS(10), bob_acc.get_public_address());
  destinations.emplace_back(MK_TEST_COINS(10), carol_acc.get_public_address());
  destinations.emplace_back(MK_TEST_COINS(10), dan_acc.get_public_address());
  destinations.emplace_back(MK_TEST_COINS(10), eve_acc.get_public_address());
  transaction tx_0{};
  r = construct_tx_to_key(m_hardforks, events, tx_0, blk_0r, miner_acc, destinations);
  CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key failed");
  ADD_CUSTOM_EVENT(events, tx_0);
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(1));
  MAKE_NEXT_BLOCK_TX1(events, blk_1, blk_0r, miner_acc, tx_0);
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(0));

  REWIND_BLOCKS_N_WITH_TIME(events, blk_1r, blk_1, miner_acc, 8);
  MAKE_NEXT_BLOCK(events, blk_2, blk_1r, miner_acc);
  REWIND_BLOCKS_N_WITH_TIME(events, blk_2r, blk_2, miner_acc, 16);

  // Eve and Dan move their coins to the last PoW block and to the first of 10 PoS blocks following it
  MAKE_TX(events, tx_3, eve_acc, eve_acc, MK_TEST_COINS(5), blk_2r);
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(1));
  MAKE_NEXT_BLOCK_TX1(events, blk_3, blk_2r, miner_acc, tx_3);
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(0));
  MAKE_TX(events, tx_4, dan_acc, dan_acc, MK_TEST_COINS(5), blk_3);
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(1));
  MAKE_NEXT_POS_BLOCK_TX1(events, blk_4, blk_3, miner_acc, miner_stake_sources, tx_4);
  DO_CALLBACK_PARAMS(events, "check_tx_pool_count", static_cast<size_t>(0));
  REWIND_POS_BLOCKS_N_WITH_TIME(events, blk_4r, blk_4, miner_acc, miner_stake_sources, 9);

  MAKE_NEXT_BLOCK(events, blk_5, blk_4r, miner_acc);
  MAKE_NEXT_POS_BLOCK(events, blk_6, blk_5, miner_acc, miner_stake_sources);
  MAKE_NEXT_BLOCK(events, blk_7, blk_6, miner_acc);
  MAKE_NEXT_POS_BLOCK(events, blk_8, blk_7, miner_acc, miner_stake_sources);
  DO_CALLBACK_PARAMS(events, "check_top_block", params_top_block(blk_8));

  // tx ring member from the main chain
  MAKE_TX(events, tx_5, alice_acc, alice_acc, MK_TEST_COINS(5), blk_2);
  DO_CALLBACK(events, "mark_invalid_block");
  MAKE_NEXT_BLOCK_TX1(events, blk_2a_bad, blk_1r, miner_acc, tx_5);
  MAKE_NEXT_BLOCK_TX1(events, blk_3a, blk_2, miner_acc, tx_5);

  // tx ring member from the alt chain, referred to by gindex (Bob) and by id (Carol)
  MAKE_TX(events, tx_6, bob_acc, bob_acc, MK_TEST_COINS(5), blk_2);
  MAKE_TX(events, tx_7, carol_acc, carol_acc, MK_TEST_COINS(5), blk_2);
  MAKE_NEXT_BLOCK_TX_LIST(events, blk_3b, blk_2, miner_acc, std::list<transaction>({ tx_6, tx_7 }));
  REWIND_BLOCKS_N(events, blk_3br, blk_3b, miner_acc, 8);
  MAKE_NEXT_BLOCK(events, blk_4b, blk_3br, miner_acc);

  // these txs spend alt chain outputs, so they go with their blocks and are not returned to the pool once a block is rejected
  auto add_tx_kept_by_block = [&events](const transaction& tx) {
    events.push_back(event_visitor_settings(event_visitor_settings::set_txs_kept_by_block, true));
    events.push_back(tx);
    events.push_back(event_visitor_settings(event_visitor_settings::set_txs_kept_by_block, false));
  };

  transaction tx_8{};
  r = construct_tx_to_key(m_hardforks, events, tx_8, blk_4b, bob_acc, bob_acc, MK_TEST_COINS(2), TESTS_DEFAULT_FEE, 0);
  CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key failed");
  add_tx_kept_by_block(tx_8);
  DO_CALLBACK(events, "mark_invalid_block");
  MAKE_NEXT_BLOCK_TX1(events, blk_4b_bad_1, blk_3br, miner_acc, tx_8);
  std::list<transaction> blk_5b_txs({ tx_8 });

  if (!m_hardforks.is_hardfork_active_for_height(ZANO_HARDFORK_05, get_block_height(blk_4b))) // refs by id are not allowed since HF5
  {
    transaction tx_9{};
    r = construct_tx_to_key(m_hardforks, events, tx_9, blk_4b, carol_acc, std::vector<tx_destination_entry>{ tx_destination_entry(MK_TEST_COINS(2), carol_acc.get_public_address()) },
      TESTS_DEFAULT_FEE, 0, CURRENCY_TO_KEY_OUT_RELAXED, empty_extra, empty_attachment, true, true, true /* use_ref_by_id */);
    CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key failed");
    add_tx_kept_by_block(tx_9);
    DO_CALLBACK(events, "mark_invalid_block");
    MAKE_NEXT_BLOCK_TX1(events, blk_4b_bad_2, blk_3br, miner_acc, tx_9);
    blk_5b_txs.push_back(tx_9);
  }

  for (const transaction& tx : blk_5b_txs)
    add_tx_kept_by_block(tx);
  MAKE_NEXT_BLOCK_TX_LIST(events, blk_5b, blk_4b, miner_acc, blk_5b_txs);

  // stake ring member vs the last PoW block
  block blk_5c_bad{};
  r = make_next_pos_block(generator, events, blk_4r, dan_acc, MK_TEST_COINS(1), 0, std::vector<transaction>{}, fts_check_for_spends, blk_5c_bad);
  CHECK_AND_ASSERT_MES(r, false, "make_next_pos_block failed");
  generator.add_block_info(blk_5c_bad, std::list<transaction>{});
  DO_CALLBACK(events, "mark_invalid_block");
  ADD_CUSTOM_EVENT(events, blk_5c_bad);

  block blk_5c{};
  r = make_next_pos_block(generator, events, blk_4r, eve_acc, MK_TEST_COINS(1), 0, std::vector<transaction>{}, fts_check_for_spends, blk_5c);
  CHECK_AND_ASSERT_MES(r, false, "make_next_pos_block failed");
  generator.add_block_info(blk_5c, std::list<transaction>{});
  ADD_CUSTOM_EVENT(events, blk_5c);

  DO_CALLBACK_PARAMS(events, "check_top_block", params_top_block(blk_8));

  return true;
}

//------------------------------------------------------------------------------

bool pos_block_stake_input_ref_by_id::generate(std::vector<test_event_entry>& events) const
{
  // Test idea: PoS block with the stake input referring to its ring by ref_by_id, in the main chain and in an alt chain:
  // <  HF8 : accepted
  // >= HF8 : rejected
  // The same block with a gindex reference is accepted in both cases.

  static_assert(CURRENCY_HF4_MANDATORY_MIN_COINAGE == 10);

  bool r = false;
  GENERATE_ACCOUNT(miner_acc);
  GENERATE_ACCOUNT(alice_acc);
  GENERATE_ACCOUNT(bob_acc);
  GENERATE_ACCOUNT(carol_acc);
  GENERATE_ACCOUNT(dan_acc);
  uint64_t ts = test_core_time::get_time();
  MAKE_GENESIS_BLOCK(events, blk_0, miner_acc, ts);
  DO_CALLBACK(events, "configure_core");
  REWIND_BLOCKS_N(events, blk_0r, blk_0, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  std::vector<tx_destination_entry> destinations;
  GENERATE_ACCOUNT(eve_acc);
  for(const account_base* acc : { &alice_acc, &bob_acc, &carol_acc, &dan_acc, &eve_acc })
    destinations.emplace_back(MK_TEST_COINS(100), acc->get_public_address());
  transaction tx_0{};
  r = construct_tx_to_key(m_hardforks, events, tx_0, blk_0r, miner_acc, destinations);
  CHECK_AND_ASSERT_MES(r, false, "construct_tx_to_key failed");
  ADD_CUSTOM_EVENT(events, tx_0);
  MAKE_NEXT_BLOCK_TX1(events, blk_1, blk_0r, miner_acc, tx_0);
  REWIND_BLOCKS_N_WITH_TIME(events, blk_1r, blk_1, miner_acc, CURRENCY_HF4_MANDATORY_MIN_COINAGE);

  const bool hf8_active = m_hardforks.is_hardfork_active_for_height(ZANO_HARDFORK_08, get_block_height(blk_1r) + 1);
  DO_CALLBACK_PARAMS(events, hf8_active ? "check_hardfork_active" : "check_hardfork_inactive", static_cast<size_t>(ZANO_HARDFORK_08));

  auto is_stake_input_ref_by_id = [](const block& b) -> bool
  {
    const std::vector<txout_ref_v>& key_offsets = boost::get<txin_zc_input>(b.miner_tx.vin[1]).key_offsets;
    return !key_offsets.empty() && std::all_of(key_offsets.begin(), key_offsets.end(), [](const txout_ref_v& ref){ return ref.type() == typeid(ref_by_id); });
  };

  // main chain

  block blk_2_rbi{};
  r = make_next_pos_block(generator, events, blk_1r, alice_acc, MK_TEST_COINS(1), 0, std::vector<transaction>{}, fts_use_ref_by_id, blk_2_rbi);
  CHECK_AND_ASSERT_MES(r, false, "make_next_pos_block failed");
  CHECK_AND_ASSERT_MES(is_stake_input_ref_by_id(blk_2_rbi), false, "blk_2_rbi: stake input doesn't use ref_by_id");
  generator.add_block_info(blk_2_rbi, std::list<transaction>{});
  if (hf8_active)
    DO_CALLBACK(events, "mark_invalid_block");
  ADD_CUSTOM_EVENT(events, blk_2_rbi);
  const block& blk_2 = hf8_active ? blk_1r : blk_2_rbi;
  DO_CALLBACK_PARAMS(events, "check_top_block", params_top_block(blk_2));

  block blk_3{};
  r = make_next_pos_block(generator, events, blk_2, carol_acc, MK_TEST_COINS(1), 0, std::vector<transaction>{}, fts_none, blk_3);
  CHECK_AND_ASSERT_MES(r, false, "make_next_pos_block failed");
  generator.add_block_info(blk_3, std::list<transaction>{});
  ADD_CUSTOM_EVENT(events, blk_3);
  DO_CALLBACK_PARAMS(events, "check_top_block", params_top_block(blk_3));

  block blk_4{}; // PoS, so a PoS alt block at the same height can't outweigh the main chain
  r = make_next_pos_block(generator, events, blk_3, eve_acc, MK_TEST_COINS(1), 0, std::vector<transaction>{}, fts_none, blk_4);
  CHECK_AND_ASSERT_MES(r, false, "make_next_pos_block failed");
  generator.add_block_info(blk_4, std::list<transaction>{});
  ADD_CUSTOM_EVENT(events, blk_4);
  MAKE_NEXT_BLOCK(events, blk_5, blk_4, miner_acc);

  // alt chain

  block blk_4a_rbi{};
  r = make_next_pos_block(generator, events, blk_3, bob_acc, MK_TEST_COINS(1), 0, std::vector<transaction>{}, fts_use_ref_by_id, blk_4a_rbi);
  CHECK_AND_ASSERT_MES(r, false, "make_next_pos_block failed");
  CHECK_AND_ASSERT_MES(is_stake_input_ref_by_id(blk_4a_rbi), false, "blk_4a_rbi: stake input doesn't use ref_by_id");
  generator.add_block_info(blk_4a_rbi, std::list<transaction>{});
  if (hf8_active)
    DO_CALLBACK(events, "mark_invalid_block");
  ADD_CUSTOM_EVENT(events, blk_4a_rbi);

  block blk_4b{};
  r = make_next_pos_block(generator, events, blk_3, dan_acc, MK_TEST_COINS(1), 0, std::vector<transaction>{}, fts_none, blk_4b);
  CHECK_AND_ASSERT_MES(r, false, "make_next_pos_block failed");
  generator.add_block_info(blk_4b, std::list<transaction>{});
  ADD_CUSTOM_EVENT(events, blk_4b);

  DO_CALLBACK_PARAMS(events, "check_top_block", params_top_block(blk_5));

  return true;
}
