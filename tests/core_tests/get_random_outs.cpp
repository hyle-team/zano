// Copyright (c) 2014-2018 Zano Project
// Copyright (c) 2014-2018 The Louisdor Project
// Copyright (c) 2012-2013 The Boolberry developers
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "chaingen.h"
#include "get_random_outs.h"
#include "random_helper.h"
#include "wallet/decoy_selection.h"

#include <array>
#include <cmath>
#include <unordered_set>

// call the wallet picker directly with test pools
namespace tools
{
  void pick_decoys_from_pools(std::vector<currency::COMMAND_RPC_GET_RANDOM_OUTPUTS_FOR_AMOUNTS::out_entry>& coinbase_candidates,
    std::vector<currency::COMMAND_RPC_GET_RANDOM_OUTPUTS_FOR_AMOUNTS::out_entry>& noncb_candidates,
    size_t wanted_decoys_count, uint64_t real_gindex, decoy_selection_generator::dist_kind mode,
    std::vector<currency::COMMAND_RPC_GET_RANDOM_OUTPUTS_FOR_AMOUNTS::out_entry>& decoy_storage_out, bool real_is_opposite_class);
}

using namespace currency;

wallet_decoy_pool_selection::wallet_decoy_pool_selection()
{
  REGISTER_CALLBACK_METHOD(wallet_decoy_pool_selection, check_selection);
}

bool wallet_decoy_pool_selection::generate(std::vector<test_event_entry>& events) const
{
  GENERATE_ACCOUNT(miner_account);
  MAKE_GENESIS_BLOCK(events, blk_0, miner_account, test_core_time::get_time());
  DO_CALLBACK(events, "check_selection");
  return true;
}

bool wallet_decoy_pool_selection::check_selection(currency::core&, size_t, const std::vector<test_event_entry>&)
{
  using out_entry = COMMAND_RPC_GET_RANDOM_OUTPUTS_FOR_AMOUNTS::out_entry;
  using dist_kind = decoy_selection_generator::dist_kind;
  constexpr size_t decoy_count = CURRENCY_HF4_MANDATORY_DECOY_SET_SIZE;
  constexpr uint64_t real_gindex = 1;
  constexpr uint64_t first_coinbase = 2;
  constexpr uint64_t first_noncb = first_coinbase + decoy_count;

  auto make_pool = [](uint64_t first_index, size_t count, bool coinbase) -> std::vector<out_entry>
  {
    std::vector<out_entry> pool;
    for (size_t i = 0; i < count; ++i)
    {
      out_entry entry{};
      entry.global_amount_index = first_index + i;
      if (coinbase)
        entry.flags = RANDOM_OUTPUTS_FOR_AMOUNTS_FLAGS_COINBASE;
      pool.push_back(entry);
    }
    return pool;
  };

  auto select = [&](dist_kind mode, bool real_is_opposite_class, size_t coinbase_count, size_t noncb_count,
                    size_t wanted_decoys_count, size_t& picked_opposite) -> bool
  {
    auto coinbase = make_pool(first_coinbase, coinbase_count, true);
    auto noncb = make_pool(first_noncb, noncb_count, false);

    // include duplicates and the real output to check they get skipped
    if (!coinbase.empty())
    {
      const auto duplicate = coinbase.front();
      coinbase.push_back(duplicate);
    }
    if (!noncb.empty())
    {
      const auto duplicate = noncb.front();
      noncb.push_back(duplicate);
    }
    out_entry real{};
    real.global_amount_index = real_gindex;
    const bool real_is_coinbase = mode == dist_kind::regular ? real_is_opposite_class : !real_is_opposite_class;
    if (real_is_coinbase)
    {
      real.flags = RANDOM_OUTPUTS_FOR_AMOUNTS_FLAGS_COINBASE;
      coinbase.push_back(real);
    }
    else
      noncb.push_back(real);

    std::vector<out_entry> decoys;
    tools::pick_decoys_from_pools(coinbase, noncb, wanted_decoys_count, real_gindex, mode, decoys, real_is_opposite_class);
    CHECK_AND_ASSERT_EQ(decoys.size(), std::min(wanted_decoys_count, coinbase_count + noncb_count));

    std::unordered_set<uint64_t> seen{real_gindex};
    picked_opposite = 0;
    for (const auto& decoy : decoys)
    {
      const uint64_t index = decoy.global_amount_index;
      CHECK_AND_ASSERT_MES(seen.insert(index).second, false, "selector returned the real output or a duplicate: " << index);
      const bool is_coinbase = (decoy.flags & RANDOM_OUTPUTS_FOR_AMOUNTS_FLAGS_COINBASE) != 0;
      const bool valid_index = is_coinbase
        ? index >= first_coinbase && index < first_coinbase + coinbase_count
        : index >= first_noncb && index < first_noncb + noncb_count;
      CHECK_AND_ASSERT_MES(valid_index, false, "selector returned a candidate outside its pool: " << index);
      if (is_coinbase != (mode == dist_kind::coinbase))
        ++picked_opposite;
    }
    return true;
  };

  random_state_test_restorer random_restorer;
  random_restorer.reset_random(517);
  size_t picked_opposite = 0;
  auto check_case = [&](const char* name, dist_kind mode, bool real_is_opposite_class,
                        size_t coinbase_count, size_t ordinary_count, size_t expected_opposite) -> bool
  {
    CHECK_AND_ASSERT_MES(select(mode, real_is_opposite_class, coinbase_count, ordinary_count, decoy_count, picked_opposite),
      false, "selection failed for " << name);
    LOG_PRINT_L3("DECOY_TEST_STATS test=wallet_decoy_pool_selection case=" << name
      << " mode=" << (mode == dist_kind::regular ? "regular" : "pos")
      << " opposite_class=" << (mode == dist_kind::regular ? "coinbase" : "ordinary")
      << " coinbase_candidates=" << coinbase_count << " ordinary_candidates=" << ordinary_count
      << " requested_decoys=" << decoy_count << " selected_decoys=" << std::min(decoy_count, coinbase_count + ordinary_count)
      << " opposite_decoys=" << picked_opposite << " expected_opposite_decoys=" << expected_opposite
      << " real_is_opposite_class=" << real_is_opposite_class);
    CHECK_AND_ASSERT_EQ(picked_opposite, expected_opposite);
    return true;
  };
  CHECK_AND_ASSERT_MES(check_case("reward_fallback", dist_kind::regular, true, 2, decoy_count - 2, 2),
    false, "selection with two missing ordinary candidates failed");
  CHECK_AND_ASSERT_MES(check_case("pos_short_preferred", dist_kind::coinbase, false, decoy_count - 1, 1, 1),
    false, "PoS selection with one missing preferred candidate failed");
  CHECK_AND_ASSERT_MES(check_case("empty_opposite", dist_kind::regular, true, 0, decoy_count, 0),
    false, "selection with no eligible opposite candidates failed");
  CHECK_AND_ASSERT_MES(check_case("both_pools_exhausted", dist_kind::regular, false, 4, decoy_count - 5, 4),
    false, "selection with both pools exhausted failed");
  CHECK_AND_ASSERT_MES(select(dist_kind::coinbase, true, 1, 1, 0, picked_opposite), false, "zero-decoy PoS selection failed");
  CHECK_AND_ASSERT_MES(select(dist_kind::coinbase, true, 1, 1, 1, picked_opposite), false, "single-decoy PoS selection failed");
  CHECK_AND_ASSERT_EQ(picked_opposite, 0);

  // Both calls use the same pools and the same ordinary real output. Changing the mode makes that output count toward the PoS quota.
  std::array<bool, 3> observed_draws{};
  for (size_t i = 0; i < 128; ++i)
  {
    size_t first_roll = 0;
    size_t accepted_roll = 0;
    {
      random_state_test_restorer replay;
      CHECK_AND_ASSERT_MES(select(dist_kind::regular, false, decoy_count, decoy_count, decoy_count, first_roll), false, "regular draw failed");
      // The regular call has already shuffled both pools and consumed one complete roll.
      accepted_roll = first_roll;
      while (accepted_roll == 0)
        for (size_t slot = 0; slot < decoy_count; ++slot)
          if (crypto::rand<uint32_t>() % 100 < 5)
            ++accepted_roll;
    }
    CHECK_AND_ASSERT_MES(select(dist_kind::coinbase, true, decoy_count, decoy_count, decoy_count, picked_opposite), false, "PoS draw failed");
    CHECK_AND_ASSERT_EQ(picked_opposite, accepted_roll - 1);
    if (first_roll < observed_draws.size())
      observed_draws[first_roll] = true;
  }
  CHECK_AND_ASSERT_MES(observed_draws[0] && observed_draws[1] && observed_draws[2], false, "missing a draw of 0, 1 or 2 opposite slots");

  auto check_full_pools = [&](dist_kind mode, bool real_is_opposite_class) -> bool
  {
    constexpr size_t samples = 8192;
    random_restorer.reset_random(518);
    size_t opposite_total = 0;
    std::array<size_t, 4> opposite_histogram{};
    for (size_t i = 0; i < samples; ++i)
    {
      CHECK_AND_ASSERT_MES(select(mode, real_is_opposite_class, decoy_count, decoy_count, decoy_count, picked_opposite),
        false, "selection with two full pools failed");
      opposite_total += picked_opposite;
      ++opposite_histogram[std::min<size_t>(picked_opposite, 3)];
    }

    const double mean = static_cast<double>(opposite_total) / samples;
    // An opposite-class real input requires a nonzero roll and fills one of the slots.
    constexpr double p = 0.05;
    const double p0 = std::pow(1 - p, decoy_count);
    const double p1 = p0 * decoy_count * p / (1 - p);
    const double p2 = p1 * (decoy_count - 1) * p / (2 * (1 - p));
    const double p3 = p2 * (decoy_count - 2) * p / (3 * (1 - p));
    const double p_accepted = 1 - p0;
    const double expected_mean = real_is_opposite_class ? decoy_count * p / p_accepted - 1 : decoy_count * p;
    const std::array<double, 4> expected_share = real_is_opposite_class
      ? std::array<double, 4>{p1 / p_accepted, p2 / p_accepted, p3 / p_accepted, (p_accepted - p1 - p2 - p3) / p_accepted}
      : std::array<double, 4>{p0, p1, p2, 1 - p0 - p1 - p2};
    LOG_PRINT_L3("DECOY_TEST_STATS test=wallet_decoy_pool_selection case=full_pools"
      << " mode=" << (mode == dist_kind::regular ? "regular" : "pos")
      << " opposite_class=" << (mode == dist_kind::regular ? "coinbase" : "ordinary")
      << " real_is_opposite_class=" << real_is_opposite_class
      << " rings=" << samples << " decoys_per_ring=" << decoy_count
      << " coinbase_candidates=" << decoy_count << " ordinary_candidates=" << decoy_count
      << " opposite_decoys_total=" << opposite_total
      << " opposite_pct=" << 100.0 * mean / decoy_count << " expected_opposite_pct=" << 100.0 * expected_mean / decoy_count
      << " opposite_per_ring=" << mean << " seed=518"
      << " rings_0=" << opposite_histogram[0] << " rings_1=" << opposite_histogram[1]
      << " rings_2=" << opposite_histogram[2] << " rings_3plus=" << opposite_histogram[3]);
    CHECK_AND_ASSERT_MES(std::abs(mean - expected_mean) <= 0.08, false,
      "wrong opposite decoy mean: got " << mean << ", expected " << expected_mean);
    for (size_t i = 0; i < expected_share.size(); ++i)
    {
      const double share = static_cast<double>(opposite_histogram[i]) / samples;
      CHECK_AND_ASSERT_MES(std::abs(share - expected_share[i]) <= 0.03, false,
        "wrong share for opposite decoy bin " << i << ": got " << share << ", expected " << expected_share[i]);
    }
    return true;
  };
  for (auto mode : {dist_kind::regular, dist_kind::coinbase})
  {
    CHECK_AND_ASSERT_MES(check_full_pools(mode, false), false, "full pools with a preferred-class real input");
    CHECK_AND_ASSERT_MES(check_full_pools(mode, true), false, "full pools with an opposite-class real input");
  }
  return true;
}

//------------------------------------------------------------------------------

get_random_outs_test::get_random_outs_test()
  : m_amount(0)
{
  REGISTER_CALLBACK_METHOD(get_random_outs_test, check_get_rand_outs);
}

bool get_random_outs_test::generate(std::vector<test_event_entry>& events) const
{
  uint64_t ts_start = 1338224400;
  GENERATE_ACCOUNT(miner_account);

  //                                                                                                    event index
  MAKE_GENESIS_BLOCK(events, blk_0, miner_account, ts_start);                                           //  0
  events.push_back(event_core_time(ts_start));                                                          //  1
  MAKE_ACCOUNT(events, bob_account);                                                                    //  2
  MAKE_NEXT_BLOCK(events, blk_1, blk_0, miner_account);                                                 //  3
  MAKE_NEXT_BLOCK(events, blk_2, blk_1, miner_account);                                                 //  4
  MAKE_NEXT_BLOCK(events, blk_3, blk_2, miner_account);                                                 //  5
  REWIND_BLOCKS_N_WITH_TIME(events, blk_3r, blk_3, miner_account, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);  //  2N+5  (N == CURRENCY_MINED_MONEY_UNLOCK_WINDOW)

  uint64_t first_blocks_reward = get_outs_money_amount(blk_1.miner_tx), stub;
  bool r = calculate_amounts_many_outs_have_and_no_outs_have(first_blocks_reward, stub, m_amount);
  CHECK_AND_ASSERT_MES(r, false, "calculate_amounts_many_outs_have_and_no_outs_have failed");

  MAKE_TX_LIST_START(events, txs_blk_4, miner_account, miner_account, m_amount, blk_3r);                //  2N+6

  MAKE_TX_LIST(events, txs_blk_4, miner_account, miner_account, m_amount, blk_3r);                      //  2N+7
  MAKE_TX_LIST(events, txs_blk_4, miner_account, miner_account, m_amount, blk_3r);                      //  2N+8
  MAKE_TX_LIST(events, txs_blk_4, miner_account, bob_account, m_amount, blk_3r);                        //  2N+9

  MAKE_NEXT_BLOCK_TX_LIST(events, blk_4, blk_3r, miner_account, txs_blk_4);                             //  2N+10

  MAKE_TX_LIST_START(events, txs_blk_5, bob_account, miner_account, m_amount - TESTS_DEFAULT_FEE, blk_4); // 2N+11
  MAKE_NEXT_BLOCK_TX_LIST(events, blk_5, blk_4, miner_account, txs_blk_5);                              //  2N+12
  REWIND_BLOCKS_N_WITH_TIME(events, blk_5r, blk_5, miner_account, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);  //  4N+12
  DO_CALLBACK(events, "check_get_rand_outs");                                                           //  4N+13     
  return true;
}

bool get_random_outs_test::check_get_rand_outs(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events)
{
  currency::COMMAND_RPC_GET_RANDOM_OUTPUTS_FOR_AMOUNTS::request req = AUTO_VAL_INIT(req);
  req.amounts.push_back(m_amount);
  req.decoys_count = 4;
  req.use_forced_mix_outs = false;
  currency::COMMAND_RPC_GET_RANDOM_OUTPUTS_FOR_AMOUNTS::response res = AUTO_VAL_INIT(res);
  c.get_blockchain_storage().get_random_outs_for_amounts(req, res);
  CHECK_AND_ASSERT_MES(res.outs[0].outs.size() == 3, false, "Incorrect number of random outs returned.");

  return true;
}

//------------------------------------------------------------------------------

random_outs_and_burnt_coins::random_outs_and_burnt_coins()
{
  REGISTER_CALLBACK_METHOD(random_outs_and_burnt_coins, c1);
}

bool random_outs_and_burnt_coins::generate(std::vector<test_event_entry>& events) const
{
  // Test idead: make sure burned coins (that are technically will NEVER EVER been spent)
  // cannot be used for mixing in, as it reduces anonimity.

  bool r = false;

  m_accounts.resize(TOTAL_ACCS_COUNT);
  account_base& miner_acc = m_accounts[MINER_ACC_IDX]; miner_acc.generate();
  account_base& alice_acc = m_accounts[ALICE_ACC_IDX]; alice_acc.generate();
  account_base& bob_acc   = m_accounts[BOB_ACC_IDX];   bob_acc.generate();

  MAKE_GENESIS_BLOCK(events, blk_0, miner_acc, test_core_time::get_time());
  REWIND_BLOCKS_N(events, blk_0r, blk_0, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW + 4);

  // find unique amount and store it to m_amount
  uint64_t stub;
  r = calculate_amounts_many_outs_have_and_no_outs_have(get_outs_money_amount(blk_0r.miner_tx), stub, m_amount);
  CHECK_AND_ASSERT_MES(r, false, "calculate_amounts_many_outs_have_and_no_outs_have failed");

  // prepare fake outputs and burn it
  // make m_fake_amounts_count outputs each of amount amount_no_outs_have
  std::vector<tx_destination_entry> destinations;
  for(size_t i = 0; i < m_fake_amounts_count; ++i)
    destinations.push_back(tx_destination_entry(m_amount, null_pub_addr));
  std::vector<tx_source_entry> sources;

  r = fill_tx_sources(sources, events, blk_0r, miner_acc.get_keys(), m_amount * m_fake_amounts_count + TESTS_DEFAULT_FEE, 0);
  CHECK_AND_ASSERT_MES(r, false, "fill_tx_sources failed");

  transaction tx_0{};
  r = construct_tx(miner_acc.get_keys(), sources, destinations, events, this, tx_0);
  CHECK_AND_ASSERT_MES(r, false, "construct_tx failed");

  uint64_t burned_tx_amount_total = get_burned_amount(tx_0);
  CHECK_AND_ASSERT_MES(burned_tx_amount_total == m_fake_amounts_count * m_amount, false, "incorrect value of burned amount: " << burned_tx_amount_total << ", expected: " << m_fake_amounts_count * m_amount);

  events.push_back(tx_0);

  // send to Alice amount_no_outs_have coins
  MAKE_TX(events, tx_1, miner_acc, alice_acc, m_amount, blk_0r);
  
  MAKE_NEXT_BLOCK_TX_LIST(events, blk_1, blk_0r, miner_acc, std::list<transaction>({tx_0, tx_1}));

  MAKE_NEXT_BLOCK(events, blk_2, blk_1, miner_acc);

  DO_CALLBACK(events, "c1");

  return true;
}

bool random_outs_and_burnt_coins::c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events)
{
  CHECK_AND_ASSERT_MES(c.get_pool_transactions_count() == 0, false, "Incorrect txs count in the pool: " << c.get_pool_transactions_count());

  std::shared_ptr<tools::wallet2> miner_wlt = init_playtime_test_wallet(events, c, m_accounts[MINER_ACC_IDX]);
  std::shared_ptr<tools::wallet2> alice_wlt = init_playtime_test_wallet(events, c, m_accounts[ALICE_ACC_IDX]);
  std::shared_ptr<tools::wallet2> bob_wlt   = init_playtime_test_wallet(events, c, m_accounts[BOB_ACC_IDX]);

  bool r = mine_next_pow_blocks_in_playtime(m_accounts[MINER_ACC_IDX].get_public_address(), c, WALLET_DEFAULT_TX_SPENDABLE_AGE);
  CHECK_AND_ASSERT_MES(r, false, "mine_next_pow_blocks_in_playtime failed");

  CHECK_AND_ASSERT_MES(refresh_wallet_and_check_balance("", "Alice", alice_wlt,
    m_amount, // expected total
    false,
    CURRENCY_MINED_MONEY_UNLOCK_WINDOW + 6 + WALLET_DEFAULT_TX_SPENDABLE_AGE,
    m_amount // expected unlocked
    ), false, "");

  std::vector<tx_destination_entry> destinations({tx_destination_entry(m_amount - TESTS_DEFAULT_FEE, m_accounts[BOB_ACC_IDX].get_public_address())});
  
  // make sure it's impossible to mixin an output with m_amount amount (because each one is burned)
  for (uint64_t fake_outs = m_fake_amounts_count + 1; fake_outs > 0; --fake_outs)
  {
    LOG_PRINT_L0("trying transfer with fake_outs = " << fake_outs);
    r = false;
    try
    {
      alice_wlt->transfer(destinations, fake_outs, 0, TESTS_DEFAULT_FEE, empty_extra, empty_attachment);
    }
    catch (tools::error::not_enough_outs_to_mix&)
    {
      r = true;
    }
    CHECK_AND_ASSERT_MES(r, false, "exception was not cought as expected for fake_outs = " << fake_outs);
  }


  // make normal output with m_amount amount and try to use it as mixin
  miner_wlt->refresh();
  miner_wlt->transfer(m_amount, m_accounts[BOB_ACC_IDX].get_public_address());

  // miner few blocks to make it mixable
  r = mine_next_pow_blocks_in_playtime(m_accounts[MINER_ACC_IDX].get_public_address(), c, WALLET_DEFAULT_TX_SPENDABLE_AGE);
  CHECK_AND_ASSERT_MES(r, false, "mine_next_pow_blocks_in_playtime failed");

  alice_wlt->refresh();
  
  // try with 2 fake outputs -- should not work, as we've just added to the blockchain only one
  r = false;
  try
  {
    alice_wlt->transfer(destinations, 2 /* fake outs count */, 0, TESTS_DEFAULT_FEE, empty_extra, empty_attachment);
  }
  catch (tools::error::not_enough_outs_to_mix&)
  {
    r = true;
  }
  CHECK_AND_ASSERT_MES(r, false, "exception was not cought as expected");

  // one mixin should perfectly work
  alice_wlt->transfer(destinations, 1 /* fake outs count */, 0, TESTS_DEFAULT_FEE, empty_extra, empty_attachment);

  // check Bob's balance
  CHECK_AND_ASSERT_MES(refresh_wallet_and_check_balance("", "Bob", bob_wlt, m_amount * 2 - TESTS_DEFAULT_FEE, false, CURRENCY_MINED_MONEY_UNLOCK_WINDOW + 6 + WALLET_DEFAULT_TX_SPENDABLE_AGE * 2), false, "");


  return true;
}

decoy_set_oob_on_multisig_out::decoy_set_oob_on_multisig_out()
{
  REGISTER_CALLBACK_METHOD(decoy_set_oob_on_multisig_out, c1);
}

bool decoy_set_oob_on_multisig_out::generate(std::vector<test_event_entry>& events) const
{
  account_base genesis_acc;
  genesis_acc.generate();
  m_mining_accunt.generate();
  m_accunt_a.generate();
  m_accunt_b.generate();

  block blk_0 = AUTO_VAL_INIT(blk_0);
  generator.construct_genesis_block(blk_0, genesis_acc, test_core_time::get_time());
  events.push_back(blk_0);

  REWIND_BLOCKS_N(events, blk_0r, blk_0, m_mining_accunt, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  DO_CALLBACK(events, "c1");
  return true;
}

bool decoy_set_oob_on_multisig_out::c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events)
{
  // Test case: a block contains a multisig output with a non-decomposable amount and thus a stub global index 0. 
  // when the decoy collector iterates every output of a sampled block without skipping them, it throws an out-of-range exception 
  // upon trying to access the empty m_db_outputs bucket
  std::shared_ptr<tools::wallet2> miner_wlt = init_playtime_test_wallet(events, c, m_mining_accunt);
  size_t blocks_fetched = 0;
  bool received_money = false;
  std::atomic<bool> atomic_false = ATOMIC_VAR_INIT(false);
  miner_wlt->refresh(blocks_fetched, received_money, atomic_false);

  const uint64_t ms_amount = TESTS_DEFAULT_FEE * 13;

  std::vector<currency::extra_v> extra;
  std::vector<currency::attachment_v> attachments;
  std::vector<tx_destination_entry> dst(1);
  dst.back().addr.push_back(m_accunt_a.get_public_address());
  dst.back().addr.push_back(m_accunt_b.get_public_address());
  dst.back().amount = ms_amount;
  dst.back().minimum_sigs = dst.back().addr.size();

  transaction ms_tx = AUTO_VAL_INIT(ms_tx);
  miner_wlt->transfer(dst, 0, 0, TESTS_DEFAULT_FEE, extra, attachments, tools::detail::ssi_digit, tools::tx_dust_policy(DEFAULT_DUST_THRESHOLD), ms_tx);

  const uint64_t ms_tx_height = c.get_current_blockchain_size();

  bool r = mine_next_pow_blocks_in_playtime(m_mining_accunt.get_public_address(), c, 3 * CURRENCY_MINED_MONEY_UNLOCK_WINDOW);
  CHECK_AND_ASSERT_MES(r, false, "mine_next_pow_blocks_in_playtime failed");

  // check locate the multisig output and confirm the stub-gindex situation
  size_t ms_vout_idx = SIZE_MAX;
  uint64_t ms_vout_amount = 0;
  for (size_t i = 0; i < ms_tx.vout.size(); ++i)
  {
    if (ms_tx.vout[i].type() == typeid(tx_out_bare) && boost::get<tx_out_bare>(ms_tx.vout[i]).target.type() == typeid(txout_multisig))
    {
      ms_vout_idx = i;
      ms_vout_amount = boost::get<tx_out_bare>(ms_tx.vout[i]).amount;
      break;
    }
  }
  CHECK_AND_ASSERT_MES(ms_vout_idx != SIZE_MAX, false, "multisig output not found in ms_tx");
  CHECK_AND_ASSERT_MES(ms_vout_amount != 0, false, "multisig output has zero (hidden) amount, can't reproduce");

  const crypto::hash ms_txid = get_transaction_hash(ms_tx);
  std::vector<uint64_t> gindexes;
  r = c.get_blockchain_storage().get_tx_outputs_gindexs(ms_txid, gindexes);
  CHECK_AND_ASSERT_MES(r, false, "get_tx_outputs_gindexs failed for multisig tx (tx must be on the main chain)");
  CHECK_AND_ASSERT_MES(gindexes.size() == ms_tx.vout.size(), false, "gindexes size mismatch");
  // the multisig output carries a STUB global index 0 and is absent from m_db_outputs
  CHECK_AND_ASSERT_MES(gindexes[ms_vout_idx] == 0, false, "expected stub global index 0 for the multisig output");

  bool oob_direct = false;
  try
  {
    std::vector<COMMAND_RPC_GET_RANDOM_OUTPUTS_FOR_AMOUNTS::out_entry> outs;
    c.get_blockchain_storage().collect_all_outs_in_block(ms_vout_amount, ms_tx_height, outs);
  }
  catch (const std::out_of_range& e)
  {
    oob_direct = true;
    LOG_PRINT_RED("collect_all_outs_in_block: " << e.what(), LOG_LEVEL_0);
  }

  bool oob_rpc = false;
  try
  {
    COMMAND_RPC_GET_RANDOM_OUTPUTS_FOR_AMOUNTS4::request req = AUTO_VAL_INIT(req);
    req.look_up_strategy = LOOK_UP_STRATEGY_REGULAR_TX;
    req.height_upper_limit = 0;
    COMMAND_RPC_GET_RANDOM_OUTPUTS_FOR_AMOUNTS4::request_batch batch = AUTO_VAL_INIT(batch);
    batch.input_amount = ms_vout_amount;
    batch.heights.push_back(ms_tx_height);
    req.batches.push_back(batch);
    COMMAND_RPC_GET_RANDOM_OUTPUTS_FOR_AMOUNTS4::response resp = AUTO_VAL_INIT(resp);
    c.get_blockchain_storage().get_random_outs_for_amounts4(req, resp);
  }
  catch (const std::out_of_range& e)
  {
    oob_rpc = true;
    LOG_PRINT_RED("get_random_outs_for_amounts4: " << e.what(), LOG_LEVEL_0);
  }

  CHECK_AND_ASSERT_MES(!oob_direct, false, "collect_all_outs_in_block() threw out_of_range on a block with a multisig output (amount=" 
    << ms_vout_amount << ", height=" << ms_tx_height << ")");
  CHECK_AND_ASSERT_MES(!oob_rpc, false, "get_random_outs_for_amounts4() threw out_of_range on a block with a multisig output (height=" 
    << ms_tx_height << ")");

  return true;
}

//------------------------------------------------------------------------------

decoy_set_on_zero_output_tx::decoy_set_on_zero_output_tx()
{
  REGISTER_CALLBACK_METHOD(decoy_set_on_zero_output_tx, check_decoys);
}

bool decoy_set_on_zero_output_tx::generate(std::vector<test_event_entry>& events) const
{

// Test case: a block contains a transaction with ZERO outputs

  GENERATE_ACCOUNT(miner_account);
  GENERATE_ACCOUNT(alice_account);
  MAKE_GENESIS_BLOCK(events, blk_0, miner_account, test_core_time::get_time());
  REWIND_BLOCKS_N(events, blk_0r, blk_0, miner_account, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  MAKE_TX(events, fund_tx, miner_account, alice_account, TESTS_DEFAULT_FEE, blk_0r);
  MAKE_NEXT_BLOCK_TX_LIST(events, blk_1, blk_0r, miner_account, std::list<transaction>({ fund_tx }));
  REWIND_BLOCKS_N(events, blk_1r, blk_1, miner_account, CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

  std::vector<tx_source_entry> sources;
  std::vector<tx_destination_entry> destinations;
  bool r = fill_tx_sources(sources, events, blk_1r, alice_account.get_keys(), TESTS_DEFAULT_FEE, 0);
  CHECK_AND_ASSERT_MES(r, false, "fill_tx_sources failed");

  transaction zero_out_tx = AUTO_VAL_INIT(zero_out_tx);
  r = construct_tx(alice_account.get_keys(), sources, destinations, events, this, zero_out_tx);
  CHECK_AND_ASSERT_MES(r, false, "construct_tx (zero-output) failed");
  CHECK_AND_ASSERT_MES(zero_out_tx.vout.empty(), false, "internal test error: constructed tx has " << zero_out_tx.vout.size() << " output(s), expected 0");

  events.push_back(zero_out_tx);
  MAKE_NEXT_BLOCK_TX_LIST(events, blk_2, blk_1r, miner_account, std::list<transaction>({ zero_out_tx }));

  m_zero_out_txid = get_transaction_hash(zero_out_tx);
  m_zero_out_tx_height = get_block_height(blk_2);

  DO_CALLBACK(events, "check_decoys");
  return true;
}

bool decoy_set_on_zero_output_tx::check_decoys(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events)
{
  std::vector<uint64_t> gindexes;
  bool g = c.get_blockchain_storage().get_tx_outputs_gindexs(m_zero_out_txid, gindexes);
  CHECK_AND_ASSERT_MES(!g, false, "get_tx_outputs_gindexs() unexpectedly succeeded (gindexes=" << gindexes.size() << ") for the zero-output tx " << m_zero_out_txid);


  std::vector<COMMAND_RPC_GET_RANDOM_OUTPUTS_FOR_AMOUNTS::out_entry> outs;
  bool collected = c.get_blockchain_storage().collect_all_outs_in_block(0, m_zero_out_tx_height, outs);
  CHECK_AND_ASSERT_MES(collected, false, "collect_all_outs_in_block() aborted on a block containing a zero-output tx at height " << m_zero_out_tx_height);

  COMMAND_RPC_GET_RANDOM_OUTPUTS_FOR_AMOUNTS4::request req = AUTO_VAL_INIT(req);
  req.look_up_strategy = LOOK_UP_STRATEGY_REGULAR_TX;
  req.height_upper_limit = 0;
  COMMAND_RPC_GET_RANDOM_OUTPUTS_FOR_AMOUNTS4::request_batch batch = AUTO_VAL_INIT(batch);
  batch.input_amount = 0;
  batch.heights.push_back(m_zero_out_tx_height);
  req.batches.push_back(batch);
  COMMAND_RPC_GET_RANDOM_OUTPUTS_FOR_AMOUNTS4::response resp = AUTO_VAL_INIT(resp);
  bool ok = c.get_blockchain_storage().get_random_outs_for_amounts4(req, resp);
  CHECK_AND_ASSERT_MES(ok, false, "get_random_outs_for_amounts4() failed on a block with a zero-output tx at height " << m_zero_out_tx_height);

  return true;
}
