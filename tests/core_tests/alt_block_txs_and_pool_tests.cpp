// Copyright (c) 2026 Zano Project
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "chaingen.h"
#include "alt_block_txs_and_pool_tests.h"
#include "chaingen_helpers.h"

using namespace currency;

namespace
{
  bool is_in_pool(currency::core& c, const transaction& tx)
  {
    transaction pool_tx{};
    return c.get_tx_pool().get_transaction(get_transaction_hash(tx), pool_tx);
  }

  // moves the core time beyond the pool lifetime of every tx that is in the pool now and runs the pool cleanup
  bool expire_pool_txs(currency::core& c, test_core_time::scoped_time& core_time)
  {
    core_time.set_time(test_core_time::get_time() + CURRENCY_MEMPOOL_TX_LIVETIME + 1);
    return c.get_tx_pool().remove_stuck_transactions();
  }

  bool has_tx_id(const block& b, const crypto::hash& tx_id)
  {
    return std::find(b.tx_hashes.begin(), b.tx_hashes.end(), tx_id) != b.tx_hashes.end();
  }
} // namespace

bool chain_switch_with_txs_absent_in_pool::c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events)
{
  // Test idea: tx_memory_pool::remove_stuck_transactions() may remove a tx that is related to an alt block (too old, expired, ...).
  // A chain switch must not need the pool for such a tx: an alt block keeps its txs with it (alt_block_extended_info::onboard_transactions).
  // T0 is the top block at the start, both branches grow from it:   T0 - B(tx_2) - B2 - B3
  //                                                                   \- A1(tx_1) - A2
  // step | action                                                              | expected
  // -----+---------------------------------------------------------------------+---------------------------------------------------------
  // S1   | tx_2 goes to the pool, block B from the block template              | B is the top block, tx_2 is confirmed
  // S2   | tx_1 goes to the pool, alt block A1 on top of T0 carries tx_1       | A1 is alternative, tx_1 is in the pool and related to A1
  // S3   | the pool lifetime of tx_1 passes, remove_stuck_transactions()       | tx_1 leaves the pool, it is still related to A1;
  //      |                                                                     | the pool also forgets that it has ever accepted tx_1 and tx_2
  // S4   | alt block A2 on top of A1                                           | switch to A1-A2; tx_1 confirmed; tx_2 is unconfirmed, related
  //      |                                                                     | to B and does not return to the pool (the pool forgot it)
  // S5   | alt blocks B2 and B3 on top of B                                    | switch back to B-B2-B3; tx_2 confirmed; tx_1 is unconfirmed
  //      |                                                                     | and does not return to the pool

  // The core time stands still while the scenario is played and moves only when the test moves it.
  // The pool counts the age of a tx in whole seconds of the core time; with a running clock the age would depend on
  // where a second of the real clock ends between two steps, and the blocks made below would set the clock anew.
  test_core_time::scoped_time core_time(test_core_time::get_time());

  blockchain_storage& bcs = c.get_blockchain_storage();
  std::shared_ptr<tools::wallet2> miner_wlt = init_playtime_test_wallet(events, c, MINER_ACC_IDX);
  miner_wlt->refresh();
  CHECK_AND_ASSERT_EQ(c.get_pool_transactions_count(), 0);

  // both txs are made now: each of them is confirmed at the height of the next block (tx_2 in B, tx_1 in A1)
  finalized_tx ft_1{}, ft_2{};
  CHECK_AND_ASSERT_TRUE(make_tx(*miner_wlt, ft_1));
  CHECK_AND_ASSERT_TRUE(make_tx(*miner_wlt, ft_2));
  const crypto::hash tx_1_id = get_transaction_hash(ft_1.tx);
  const crypto::hash tx_2_id = get_transaction_hash(ft_2.tx);

  block blk_t0{};
  CHECK_AND_ASSERT_TRUE(bcs.get_top_block(blk_t0));
  const uint64_t h = get_block_height(blk_t0);

  // S1
  CHECK_AND_ASSERT_TRUE(push_tx(c, ft_2.tx, accepted, "S1"));
  block blk_b{};
  CHECK_AND_ASSERT_TRUE(make_block(c, blk_b));
  CHECK_AND_ASSERT_MES(has_tx_id(blk_b, tx_2_id), false, "S1: tx_2 is not in the block template");
  CHECK_AND_ASSERT_TRUE(push_block(c, blk_b, accepted, "S1"));
  CHECK_AND_ASSERT_MES(bcs.have_tx(tx_2_id), false, "S1: tx_2 is not confirmed");
  CHECK_AND_ASSERT_EQ(c.get_pool_transactions_count(), 0);

  // S2
  CHECK_AND_ASSERT_TRUE(push_tx(c, ft_1.tx, accepted, "S2"));
  block blk_a1{};
  CHECK_AND_ASSERT_TRUE(mine_block_with_txs(c, { ft_1.tx }, accepted, "S2, alt block A1", get_block_hash(blk_t0), h + 1, &blk_a1));
  CHECK_AND_ASSERT_MES(c.get_tail_id() == get_block_hash(blk_b), false, "S2: A1 must not change the main chain");
  CHECK_AND_ASSERT_MES(bcs.is_tx_related_to_altblock(tx_1_id), false, "S2: tx_1 is not related to an alt block");
  CHECK_AND_ASSERT_MES(is_in_pool(c, ft_1.tx), false, "S2: tx_1 is not in the pool");

  // S3
  CHECK_AND_ASSERT_TRUE(expire_pool_txs(c, core_time));
  CHECK_AND_ASSERT_MES(!is_in_pool(c, ft_1.tx), false, "S3: tx_1 is still in the pool");
  CHECK_AND_ASSERT_MES(bcs.is_tx_related_to_altblock(tx_1_id), false, "S3: tx_1 is not related to an alt block any more");
  CHECK_AND_ASSERT_EQ(c.get_pool_transactions_count(), 0);

  // S4
  block blk_a2{};
  CHECK_AND_ASSERT_TRUE(mine_block_with_txs(c, {}, accepted, "S4, alt block A2", get_block_hash(blk_a1), h + 2, &blk_a2));
  CHECK_AND_ASSERT_MES(c.get_tail_id() == get_block_hash(blk_a2), false, "S4: the switch to A1-A2 did not happen");
  CHECK_AND_ASSERT_MES(bcs.have_tx(tx_1_id), false, "S4: tx_1 is not confirmed");
  CHECK_AND_ASSERT_MES(!bcs.have_tx(tx_2_id), false, "S4: tx_2 is still confirmed");
  // the record of tx_2 in the pool's cache of accepted txs is older than CURRENCY_MEMPOOL_TX_LIVETIME, it was removed at S3
  CHECK_AND_ASSERT_MES(!is_in_pool(c, ft_2.tx), false, "S4: tx_2 returned to the pool, though the pool must have forgotten it");
  CHECK_AND_ASSERT_MES(bcs.is_tx_related_to_altblock(tx_2_id), false, "S4: tx_2 is not related to an alt block");
  CHECK_AND_ASSERT_EQ(c.get_pool_transactions_count(), 0);

  // S5
  block blk_b2{}, blk_b3{};
  CHECK_AND_ASSERT_TRUE(mine_block_with_txs(c, {}, accepted, "S5, alt block B2", get_block_hash(blk_b), h + 2, &blk_b2));
  CHECK_AND_ASSERT_TRUE(mine_block_with_txs(c, {}, accepted, "S5, alt block B3", get_block_hash(blk_b2), h + 3, &blk_b3));
  CHECK_AND_ASSERT_MES(c.get_tail_id() == get_block_hash(blk_b3), false, "S5: the switch back to B-B2-B3 did not happen");
  CHECK_AND_ASSERT_MES(bcs.have_tx(tx_2_id), false, "S5: tx_2 is not confirmed");
  CHECK_AND_ASSERT_MES(!bcs.have_tx(tx_1_id), false, "S5: tx_1 is still confirmed");
  CHECK_AND_ASSERT_MES(!is_in_pool(c, ft_1.tx), false, "S5: tx_1 returned to the pool, though the pool must have forgotten it");
  CHECK_AND_ASSERT_MES(bcs.is_tx_related_to_altblock(tx_1_id), false, "S5: tx_1 is not related to an alt block");
  CHECK_AND_ASSERT_EQ(c.get_pool_transactions_count(), 0);

  return true;
}
