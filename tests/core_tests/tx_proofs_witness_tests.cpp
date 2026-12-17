// Copyright (c) 2026 Zano Project
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "chaingen.h"
#include "tx_proofs_witness_tests.h"
#include "chaingen_helpers.h"

using namespace currency;

//
// tx proofs witness tests (HF8): validation in the tx pool, in blocks and on a chain switch
//
// Rules under test:
//   1) a tx with hardfork_id >= ZANO_HARDFORK_08 carries exactly one witness: a Schnorr signature made with the tx secret key
//      over the whole tx (prefix, attachment, signatures, proofs) without the witness itself;
//   2) the tx pool rejects a tx whose witness is missing, duplicated, taken from another tx, made with another key,
//      or made before the sealed data was changed;
//   3) a block is rejected if one of its txs or its coinbase tx breaks rule 2 (PoW and PoS);
//   4) an alternative block is checked for rule 2 when it arrives (its txs and its coinbase tx): a block with a changed copy is refused
//      and not stored, so the same block with the untouched txs is accepted later; a copy changed and sealed again with the tx secret key
//      passes this check, and if its proofs are broken, only the chain switch notices that: the switch fails and the main chain stays;
//   5) a tx with hardfork_id < ZANO_HARDFORK_08 has no witness and is acceptable before HF8 only.
//
// Neither the tx id nor the block id depends on signatures, proofs or the witness, so a changed copy keeps the id of the original.
//

namespace
{
  const uint64_t c_tx_amount = TESTS_DEFAULT_FEE;

  // changes the order of the proofs: every check finds a proof by its type, so the tx stays valid in everything but the witness
  bool reorder_proofs(transaction& tx)
  {
    CHECK_AND_ASSERT_MES(tx.proofs.size() >= 2, false, "not enough proofs to reorder: " << tx.proofs.size());
    const blobdata blob_before = t_serializable_object_to_blob(tx);
    std::rotate(tx.proofs.begin(), tx.proofs.begin() + 1, tx.proofs.end());
    CHECK_AND_ASSERT_MES(t_serializable_object_to_blob(tx) != blob_before, false, "the reordering did not change the tx blob");
    return true;
  }

  bool has_valid_witness(const transaction& tx)
  {
    return tx.hardfork_id >= ZANO_HARDFORK_08 && tx.proofs_witness.size() == 1 && verify_transacion_proofs_witness(tx);
  }

  bool has_tx_id(const block& b, const transaction& tx)
  {
    return std::find(b.tx_hashes.begin(), b.tx_hashes.end(), get_transaction_hash(tx)) != b.tx_hashes.end();
  }
} // namespace

//------------------------------------------------------------------------------

tx_proofs_witness_playtime_base::tx_proofs_witness_playtime_base()
{
  REGISTER_CALLBACK_METHOD(tx_proofs_witness_playtime_base, c1);
}

bool tx_proofs_witness_playtime_base::generate(std::vector<test_event_entry>& events) const
{
  uint64_t ts = test_core_time::get_time();
  m_accounts.resize(TOTAL_ACCS_COUNT);
  account_base& miner_acc = m_accounts[MINER_ACC_IDX]; miner_acc.generate(); miner_acc.set_createtime(ts);
  account_base& alice_acc = m_accounts[ALICE_ACC_IDX]; alice_acc.generate(); alice_acc.set_createtime(ts);

  MAKE_GENESIS_BLOCK(events, blk_0, miner_acc, ts);
  DO_CALLBACK(events, "configure_core"); // default configure_core callback will initialize core runtime config with m_hardforks
  REWIND_BLOCKS_N_WITH_TIME(events, blk_0r, blk_0, miner_acc, CURRENCY_MINED_MONEY_UNLOCK_WINDOW + 20); // mature coinbase outputs for the txs made in c1

  DO_CALLBACK(events, "c1");
  return true;
}

bool tx_proofs_witness_playtime_base::make_tx(tools::wallet2& miner_wlt, currency::finalized_tx& ft) const
{
  ft = finalized_tx{};
  try
  {
    miner_wlt.refresh();
    tools::construct_tx_param ctp = miner_wlt.get_default_construct_tx_param();
    ctp.dsts.emplace_back(c_tx_amount, m_accounts[ALICE_ACC_IDX].get_public_address());
    ctp.fee = TESTS_DEFAULT_FEE;
    miner_wlt.transfer(ctp, ft, false /* send_to_network */, nullptr);
  }
  catch (const std::exception& e)
  {
    LOG_ERROR("wallet transfer failed: " << e.what());
    return false;
  }

  CHECK_AND_ASSERT_MES(!ft.was_not_prepared, false, "the tx was not prepared");
  CHECK_AND_ASSERT_MES(ft.one_time_key != null_skey, false, "the tx secret key is not set");
  return true;
}

bool tx_proofs_witness_playtime_base::push_tx(currency::core& c, const currency::transaction& tx, push_result expected, const std::string& descr) const
{
  const crypto::hash tx_id = get_transaction_hash(tx);
  tx_verification_context tvc{};
  c.handle_incoming_tx(t_serializable_object_to_blob(tx), tvc, false);

  transaction pool_tx{};
  const bool in_pool = c.get_tx_pool().get_transaction(tx_id, pool_tx);
  if (expected == accepted)
  {
    CHECK_AND_ASSERT_MES(tvc.m_added_to_pool && !tvc.m_verification_failed, false, descr << ": tx " << tx_id << " must be accepted by the pool, but it is not");
    CHECK_AND_ASSERT_MES(in_pool, false, descr << ": tx " << tx_id << " is accepted, but it is not in the pool");
    CHECK_AND_ASSERT_MES(t_serializable_object_to_blob(pool_tx) == t_serializable_object_to_blob(tx), false, descr << ": the pool holds another copy of tx " << tx_id);
  }
  else
  {
    // a hard failure: the peer that sent such a tx is dropped
    CHECK_AND_ASSERT_MES(tvc.m_verification_failed && !tvc.m_added_to_pool, false, descr << ": tx " << tx_id << " must be rejected by the pool, but it is not");
    CHECK_AND_ASSERT_MES(!in_pool, false, descr << ": tx " << tx_id << " is rejected, but it is in the pool");
  }
  return true;
}

bool tx_proofs_witness_playtime_base::make_block(currency::core& c, currency::block& b, currency::tx_generation_context* p_miner_tx_tgc /* = nullptr */) const
{
  currency::create_block_template_params cbtp{};
  cbtp.ignore_pow_ts_check = true;
  cbtp.miner_address = m_accounts[MINER_ACC_IDX].get_public_address();
  currency::create_block_template_response cbtr{};
  bool r = c.get_block_template(cbtp, cbtr);
  CHECK_AND_ASSERT_MES(r, false, "get_block_template failed");
  b = cbtr.b;

  // adjust block's timestamp to keep difficulty low, and keep global time up with blocks' timestamps
  block last_block{};
  r = c.get_blockchain_storage().get_top_block(last_block);
  CHECK_AND_ASSERT_MES(r, false, "get_top_block failed");
  b.timestamp = last_block.timestamp + DIFFICULTY_POW_TARGET;
  test_core_time::adjust(b.timestamp);

  r = find_nonce_for_given_block(b, cbtr.diffic, cbtr.height);
  CHECK_AND_ASSERT_MES(r, false, "find_nonce_for_given_block failed");

  if (p_miner_tx_tgc)
    *p_miner_tx_tgc = cbtr.miner_tx_tgc;
  return true;
}

bool tx_proofs_witness_playtime_base::push_block(currency::core& c, const currency::block& b, push_result expected, const std::string& descr) const
{
  const crypto::hash block_id = get_block_hash(b);
  const crypto::hash tail_id_before = c.get_tail_id();
  block_verification_context bvc{};
  c.handle_incoming_block(t_serializable_object_to_blob(b), bvc);

  if (expected == accepted)
  {
    CHECK_AND_ASSERT_MES(!bvc.m_verification_failed && !bvc.m_marked_as_orphaned && !bvc.m_already_exists && bvc.m_added_to_main_chain, false,
      descr << ": block " << block_id << " must be accepted, but it is not");
    CHECK_AND_ASSERT_MES(c.get_tail_id() == block_id, false, descr << ": block " << block_id << " is accepted, but it is not the top one");
  }
  else
  {
    CHECK_AND_ASSERT_MES(bvc.m_verification_failed && !bvc.m_added_to_main_chain, false, descr << ": block " << block_id << " must be rejected, but it is not");
    CHECK_AND_ASSERT_MES(c.get_tail_id() == tail_id_before, false, descr << ": block " << block_id << " is rejected, but the top block has changed");
  }
  return true;
}

bool tx_proofs_witness_playtime_base::mine_block_with_txs(currency::core& c, const std::vector<currency::transaction>& txs, push_result expected, const std::string& descr,
  const crypto::hash& prev_id /* = currency::null_hash */, uint64_t height /* = SIZE_MAX */, currency::block* p_block /* = nullptr */) const
{
  const crypto::hash tail_id_before = c.get_tail_id();
  // the helper returns false if the core has not accepted the block (as a main chain block or as an alternative one)
  bool r = mine_next_pow_block_in_playtime_with_given_txs(m_accounts[MINER_ACC_IDX].get_public_address(), c, txs, prev_id, height, p_block);
  if (expected == accepted)
  {
    CHECK_AND_ASSERT_MES(r, false, descr << ": the block must be accepted, but it is not");
  }
  else
  {
    CHECK_AND_ASSERT_MES(!r, false, descr << ": the block must be rejected, but it is not");
    CHECK_AND_ASSERT_MES(c.get_tail_id() == tail_id_before, false, descr << ": the block is rejected, but the top block has changed");
  }
  return true;
}

bool tx_proofs_witness_playtime_base::push_alt_block_with_txs(currency::core& c, const currency::block& b, const std::vector<currency::transaction>& txs, push_result expected, const std::string& descr) const
{
  const crypto::hash block_id = get_block_hash(b);
  const crypto::hash tail_id_before = c.get_tail_id();
  const size_t alt_blocks_before = c.get_alternative_blocks_count();
  block_verification_context bvc{};
  for (const auto& tx : txs)
    bvc.m_onboard_transactions[get_transaction_hash(tx)] = tx;
  c.handle_incoming_block(t_serializable_object_to_blob(b), bvc);

  if (expected == accepted)
  {
    CHECK_AND_ASSERT_MES(!bvc.m_verification_failed && !bvc.m_marked_as_orphaned && !bvc.m_already_exists && bvc.m_added_to_altchain, false,
      descr << ": block " << block_id << " must be accepted as alternative, but it is not");
    CHECK_AND_ASSERT_MES(c.get_alternative_blocks_count() == alt_blocks_before + 1, false, descr << ": block " << block_id << " is accepted, but it is not stored as alternative");
  }
  else
  {
    CHECK_AND_ASSERT_MES(bvc.m_verification_failed && !bvc.m_added_to_altchain && !bvc.m_added_to_main_chain, false, descr << ": block " << block_id << " must be rejected, but it is not");
    CHECK_AND_ASSERT_MES(c.get_alternative_blocks_count() == alt_blocks_before, false, descr << ": block " << block_id << " is rejected, but it is stored as alternative");
  }
  CHECK_AND_ASSERT_MES(c.get_tail_id() == tail_id_before, false, descr << ": the top block has changed");
  return true;
}

//------------------------------------------------------------------------------

bool tx_proofs_witness_pool_and_blocks::c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events)
{
  // Test idea: the witness of a regular tx is checked by the tx pool, by a main chain block and by a chain switch.
  // "Reordered proofs" is the reference change here: nothing but the witness notices it (P7 proves that).
  // step | tx / block                                                          | expected
  // -----+---------------------------------------------------------------------+------------------------------------------------
  // P1   | tx made by the wallet                                               | one valid witness; the pool accepts
  // P2   | no witness                                                          | reject
  // P3   | two witnesses (the valid one twice)                                 | reject
  // P4   | witness of another tx                                               | reject
  // P5   | proofs reordered, witness untouched                                 | reject
  // P6   | proofs reordered, sealed again with a foreign key                   | reject
  // P7   | proofs reordered, sealed again with the tx secret key               | accept (P2..P7 are copies of one tx, same tx id)
  // P8   | block from the block template                                       | accept, it carries the txs of P1 and P7
  // B1   | hand-built block with a tx without a witness                        | reject
  // B2   | hand-built block with a tx with reordered proofs                    | reject
  // B3   | hand-built block with an untouched tx                               | accept
  // A1.1 | alt block with a copy of a tx sealed with a foreign key             | reject, the block is not stored
  // A1.2 | the same block, untouched tx, coinbase sealed with a foreign key    | reject, the block is not stored (same block id)
  // A1.3 | the same block, untouched tx and coinbase                           | accepted as alternative: A1.1 and A1.2 left no trace
  // A1.4 | one more alt block on top of it                                     | the switch succeeds
  // A2   | alt chain of 3 blocks, the 1st one carries a copy of a tx with a    | the 1st is accepted as alternative (proofs are not
  //      | foreign balance proof, sealed again with the tx secret key          | checked there), the switch fails, the main chain stays

  std::shared_ptr<tools::wallet2> miner_wlt = init_playtime_test_wallet(events, c, MINER_ACC_IDX);
  miner_wlt->refresh();
  CHECK_AND_ASSERT_MES(c.get_blockchain_storage().is_hardfork_active(ZANO_HARDFORK_08), false, "HF8 is not active");
  CHECK_AND_ASSERT_EQ(c.get_pool_transactions_count(), 0);

  // P1
  finalized_tx ft_1{};
  CHECK_AND_ASSERT_TRUE(make_tx(*miner_wlt, ft_1));
  CHECK_AND_ASSERT_MES(ft_1.tx.hardfork_id >= ZANO_HARDFORK_08, false, "P1: unexpected hardfork_id: " << (int)ft_1.tx.hardfork_id);
  CHECK_AND_ASSERT_EQ(ft_1.tx.proofs_witness.size(), 1);
  CHECK_AND_ASSERT_MES(verify_transacion_proofs_witness(ft_1.tx), false, "P1: the witness of a wallet tx is not valid");
  CHECK_AND_ASSERT_TRUE(push_tx(c, ft_1.tx, accepted, "P1"));

  // P2
  finalized_tx ft_2{};
  CHECK_AND_ASSERT_TRUE(make_tx(*miner_wlt, ft_2));
  const crypto::hash tx_2_id = get_transaction_hash(ft_2.tx);
  transaction tx = ft_2.tx;
  tx.proofs_witness.clear();
  CHECK_AND_ASSERT_EQ(get_transaction_hash(tx), tx_2_id);
  CHECK_AND_ASSERT_TRUE(push_tx(c, tx, rejected, "P2"));

  // P3
  tx = ft_2.tx;
  tx.proofs_witness.push_back(tx.proofs_witness.front());
  CHECK_AND_ASSERT_TRUE(push_tx(c, tx, rejected, "P3"));

  // P4
  tx = ft_2.tx;
  tx.proofs_witness = ft_1.tx.proofs_witness;
  CHECK_AND_ASSERT_TRUE(push_tx(c, tx, rejected, "P4"));

  // P5
  transaction tx_2_reordered = ft_2.tx;
  CHECK_AND_ASSERT_TRUE(reorder_proofs(tx_2_reordered));
  CHECK_AND_ASSERT_EQ(get_transaction_hash(tx_2_reordered), tx_2_id);
  CHECK_AND_ASSERT_TRUE(push_tx(c, tx_2_reordered, rejected, "P5"));

  // P6
  tx = tx_2_reordered;
  CHECK_AND_ASSERT_TRUE(generate_transacion_proofs_witness(tx, keypair::generate().sec));
  CHECK_AND_ASSERT_TRUE(push_tx(c, tx, rejected, "P6"));

  // P7
  CHECK_AND_ASSERT_TRUE(generate_transacion_proofs_witness(tx_2_reordered, ft_2.one_time_key));
  CHECK_AND_ASSERT_TRUE(push_tx(c, tx_2_reordered, accepted, "P7"));
  CHECK_AND_ASSERT_EQ(c.get_pool_transactions_count(), 2);

  // P8
  block blk{};
  CHECK_AND_ASSERT_TRUE(make_block(c, blk));
  CHECK_AND_ASSERT_EQ(blk.tx_hashes.size(), 2);
  CHECK_AND_ASSERT_MES(has_tx_id(blk, ft_1.tx) && has_tx_id(blk, tx_2_reordered), false, "P8: unexpected txs in the block template");
  CHECK_AND_ASSERT_TRUE(push_block(c, blk, accepted, "P8"));
  CHECK_AND_ASSERT_EQ(c.get_pool_transactions_count(), 0);

  // B1
  // the txs for A1 and A2 are made here too: their alt blocks have the height of the block of B3, and a tx made after B3
  // would spend outputs that are too young for that height (coinage rule)
  finalized_tx ft_3{}, ft_4{}, ft_5{}, ft_6{}, ft_7{};
  CHECK_AND_ASSERT_TRUE(make_tx(*miner_wlt, ft_3));
  CHECK_AND_ASSERT_TRUE(make_tx(*miner_wlt, ft_4));
  CHECK_AND_ASSERT_TRUE(make_tx(*miner_wlt, ft_5));
  CHECK_AND_ASSERT_TRUE(make_tx(*miner_wlt, ft_6));
  CHECK_AND_ASSERT_TRUE(make_tx(*miner_wlt, ft_7));
  tx = ft_3.tx;
  tx.proofs_witness.clear();
  CHECK_AND_ASSERT_TRUE(mine_block_with_txs(c, { tx }, rejected, "B1"));

  // B2
  tx = ft_4.tx;
  CHECK_AND_ASSERT_TRUE(reorder_proofs(tx));
  CHECK_AND_ASSERT_TRUE(mine_block_with_txs(c, { tx }, rejected, "B2"));

  // B3
  CHECK_AND_ASSERT_TRUE(mine_block_with_txs(c, { ft_5.tx }, accepted, "B3", null_hash, SIZE_MAX, &blk));
  CHECK_AND_ASSERT_MES(c.get_tail_id() == get_block_hash(blk) && has_tx_id(blk, ft_5.tx), false, "B3: the block with the tx is not the top one");

  // A1
  block top{};
  CHECK_AND_ASSERT_TRUE(c.get_blockchain_storage().get_top_block(top));
  const uint64_t top_height = get_block_height(top);
  block alt_1{}, alt_2{};
  const size_t alt_blocks_count = c.get_alternative_blocks_count();

  // A1.1
  // the copy is sealed with a foreign key and not stripped of the witness: it keeps the size of the original,
  // and the coinbase of the block commits to the total size of the block's txs
  tx = ft_6.tx;
  CHECK_AND_ASSERT_TRUE(generate_transacion_proofs_witness(tx, keypair::generate().sec));
  CHECK_AND_ASSERT_EQ(get_transaction_hash(tx), get_transaction_hash(ft_6.tx));
  CHECK_AND_ASSERT_EQ(get_object_blobsize(tx), get_object_blobsize(ft_6.tx));
  CHECK_AND_ASSERT_MES(!verify_transacion_proofs_witness(tx), false, "A1.1: the copy sealed with a foreign key has a valid witness");
  CHECK_AND_ASSERT_TRUE(mine_block_with_txs(c, { tx }, rejected, "A1.1, alt block with a changed copy of the tx", top.prev_id, top_height, &alt_1));
  CHECK_AND_ASSERT_MES(alt_1.prev_id == top.prev_id && has_tx_id(alt_1, ft_6.tx), false, "A1.1: the alt block was not built");
  CHECK_AND_ASSERT_EQ(c.get_alternative_blocks_count(), alt_blocks_count);
  const crypto::hash alt_1_id = get_block_hash(alt_1);

  // A1.2
  block alt_1_changed_coinbase = alt_1;
  CHECK_AND_ASSERT_TRUE(generate_transacion_proofs_witness(alt_1_changed_coinbase.miner_tx, keypair::generate().sec));
  CHECK_AND_ASSERT_EQ(get_block_hash(alt_1_changed_coinbase), alt_1_id);
  CHECK_AND_ASSERT_MES(!verify_transacion_proofs_witness(alt_1_changed_coinbase.miner_tx), false, "A1.2: the coinbase sealed with a foreign key has a valid witness");
  CHECK_AND_ASSERT_TRUE(push_alt_block_with_txs(c, alt_1_changed_coinbase, { ft_6.tx }, rejected, "A1.2, the same alt block with a changed coinbase"));

  // A1.3
  CHECK_AND_ASSERT_TRUE(push_alt_block_with_txs(c, alt_1, { ft_6.tx }, accepted, "A1.3, the same alt block, untouched"));

  // A1.4
  CHECK_AND_ASSERT_TRUE(mine_block_with_txs(c, {}, accepted, "A1.4, the 2nd alt block", alt_1_id, top_height + 1, &alt_2));
  CHECK_AND_ASSERT_MES(c.get_tail_id() == get_block_hash(alt_2), false, "A1.4: the chain switch did not happen");
  CHECK_AND_ASSERT_EQ(c.get_top_block_height(), top_height + 1);
  CHECK_AND_ASSERT_MES(c.get_blockchain_storage().have_tx(get_transaction_hash(ft_6.tx)), false, "A1.4: the tx of the 1st alt block is not in the main chain");

  // A2
  // the main chain is now ... - alt_1 - alt_2; the new alt chain starts next to alt_1, so its 1st block is lighter than the main chain
  // (an alt block as heavy as the main chain and with more fees in it would trigger the switch at once, see is_reorganize_required)
  const crypto::hash main_tip_id_2 = c.get_tail_id();
  const size_t alt_blocks_count_2 = c.get_alternative_blocks_count();
  zc_balance_proof foreign_balance_proof{};
  CHECK_AND_ASSERT_MES(get_type_in_variant_container(ft_5.tx.proofs, foreign_balance_proof), false, "A2: no balance proof in the tx of B3");
  tx = ft_7.tx;
  zc_balance_proof* p_balance_proof = get_type_in_variant_container<zc_balance_proof>(tx.proofs);
  CHECK_AND_ASSERT_MES(p_balance_proof != nullptr, false, "A2: no balance proof in the tx");
  *p_balance_proof = foreign_balance_proof;
  CHECK_AND_ASSERT_MES(t_serializable_object_to_blob(tx) != t_serializable_object_to_blob(ft_7.tx), false, "A2: the tx is not changed");
  CHECK_AND_ASSERT_TRUE(generate_transacion_proofs_witness(tx, ft_7.one_time_key));
  CHECK_AND_ASSERT_EQ(get_transaction_hash(tx), get_transaction_hash(ft_7.tx));
  CHECK_AND_ASSERT_MES(verify_transacion_proofs_witness(tx), false, "A2: the copy sealed again with the tx secret key has no valid witness");
  block alt_3{}, alt_4{};
  CHECK_AND_ASSERT_TRUE(mine_block_with_txs(c, { tx }, accepted, "A2, the 1st alt block", top.prev_id, top_height, &alt_3));
  CHECK_AND_ASSERT_MES(c.get_tail_id() == main_tip_id_2, false, "A2: the 1st alt block must not change the main chain");
  CHECK_AND_ASSERT_EQ(c.get_alternative_blocks_count(), alt_blocks_count_2 + 1);
  // two more alt blocks make the alt chain heavier than the main one. Which of them triggers the switch depends on the weights of the two chains
  // at the same height, so the results of the two calls are not checked: the outcome is.
  const account_public_address& miner_addr = m_accounts[MINER_ACC_IDX].get_public_address();
  mine_next_pow_block_in_playtime_with_given_txs(miner_addr, c, {}, get_block_hash(alt_3), top_height + 1, &alt_4);
  CHECK_AND_ASSERT_MES(alt_4.prev_id == get_block_hash(alt_3), false, "A2: the 2nd alt block was not built");
  mine_next_pow_block_in_playtime_with_given_txs(miner_addr, c, {}, get_block_hash(alt_4), top_height + 2);
  CHECK_AND_ASSERT_MES(c.get_tail_id() == main_tip_id_2, false, "A2: the main chain has changed");
  // a failed switch erases the alt blocks it could not connect, the 1st one included; if they are still stored, the switch was not tried
  CHECK_AND_ASSERT_MES(c.get_alternative_blocks_count() == alt_blocks_count_2, false, "A2: the switch was not tried, alt blocks: " << c.get_alternative_blocks_count());
  CHECK_AND_ASSERT_EQ(c.get_top_block_height(), top_height + 1);
  CHECK_AND_ASSERT_MES(!c.get_blockchain_storage().have_tx(get_transaction_hash(ft_7.tx)), false, "A2: the changed tx is in the main chain");

  return true;
}

//------------------------------------------------------------------------------

bool tx_proofs_witness_coinbase::c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events)
{
  // Test idea: the witness of a coinbase tx is checked for PoW and PoS blocks. The block id does not depend on the witness or on the proofs,
  // so a changed copy has the id of the original block; a rejected copy must not stop the original from being accepted.
  // step | block                                                               | expected
  // -----+---------------------------------------------------------------------+------------------------------------------------
  // C1   | PoS block made by the wallet                                        | accept, the coinbase has one valid witness
  // C2   | PoW block from the block template                                   | accept, the coinbase has one valid witness
  // C3   | PoW block, coinbase witness removed                                 | reject; then the untouched block (same id) is accepted
  // C4   | PoW block, two coinbase witnesses                                   | reject
  // C5   | PoW block, coinbase witness made with a foreign key                 | reject
  // C6   | PoW block, coinbase proofs reordered, witness untouched             | reject
  // C7   | the block of C6, coinbase sealed again with its tx secret key       | accept (same id as in C4..C6)

  std::shared_ptr<tools::wallet2> miner_wlt = init_playtime_test_wallet(events, c, MINER_ACC_IDX);
  miner_wlt->refresh();
  CHECK_AND_ASSERT_MES(c.get_blockchain_storage().is_hardfork_active(ZANO_HARDFORK_08), false, "HF8 is not active");

  // C1
  block top{};
  uint64_t height_before = c.get_top_block_height();
  size_t pos_entries_count = 0;
  bool r = mine_next_pos_block_in_playtime_with_wallet(*miner_wlt, m_accounts[MINER_ACC_IDX].get_public_address(), pos_entries_count);
  CHECK_AND_ASSERT_MES(r, false, "C1: mine_next_pos_block_in_playtime_with_wallet failed, pos_entries_count: " << pos_entries_count);
  CHECK_AND_ASSERT_EQ(c.get_top_block_height(), height_before + 1);
  CHECK_AND_ASSERT_TRUE(c.get_blockchain_storage().get_top_block(top));
  CHECK_AND_ASSERT_MES(is_pos_block(top), false, "C1: the top block is not a PoS one");
  CHECK_AND_ASSERT_MES(has_valid_witness(top.miner_tx), false, "C1: PoS coinbase has no valid witness, witnesses: " << top.miner_tx.proofs_witness.size());

  // C2
  block blk{};
  CHECK_AND_ASSERT_TRUE(make_block(c, blk));
  CHECK_AND_ASSERT_MES(has_valid_witness(blk.miner_tx), false, "C2: PoW coinbase has no valid witness, witnesses: " << blk.miner_tx.proofs_witness.size());
  CHECK_AND_ASSERT_TRUE(push_block(c, blk, accepted, "C2"));

  // C3
  CHECK_AND_ASSERT_TRUE(make_block(c, blk));
  block blk_changed = blk;
  blk_changed.miner_tx.proofs_witness.clear();
  CHECK_AND_ASSERT_EQ(get_block_hash(blk_changed), get_block_hash(blk));
  CHECK_AND_ASSERT_TRUE(push_block(c, blk_changed, rejected, "C3"));
  CHECK_AND_ASSERT_TRUE(push_block(c, blk, accepted, "C3, the untouched block"));

  // C4
  tx_generation_context miner_tx_tgc{};
  CHECK_AND_ASSERT_TRUE(make_block(c, blk, &miner_tx_tgc));
  blk_changed = blk;
  blk_changed.miner_tx.proofs_witness.push_back(blk_changed.miner_tx.proofs_witness.front());
  CHECK_AND_ASSERT_TRUE(push_block(c, blk_changed, rejected, "C4"));

  // C5
  blk_changed = blk;
  CHECK_AND_ASSERT_TRUE(generate_transacion_proofs_witness(blk_changed.miner_tx, keypair::generate().sec));
  CHECK_AND_ASSERT_TRUE(push_block(c, blk_changed, rejected, "C5"));

  // C6
  blk_changed = blk;
  CHECK_AND_ASSERT_TRUE(reorder_proofs(blk_changed.miner_tx));
  CHECK_AND_ASSERT_EQ(get_block_hash(blk_changed), get_block_hash(blk));
  CHECK_AND_ASSERT_TRUE(push_block(c, blk_changed, rejected, "C6"));

  // C7
  CHECK_AND_ASSERT_TRUE(generate_transacion_proofs_witness(blk_changed.miner_tx, miner_tx_tgc));
  CHECK_AND_ASSERT_TRUE(push_block(c, blk_changed, accepted, "C7"));

  return true;
}

//------------------------------------------------------------------------------

namespace
{
  const uint64_t c_hf8_active_after_height = CURRENCY_MINED_MONEY_UNLOCK_WINDOW + 20 + 4; // generate() makes UNLOCK_WINDOW + 20 blocks, HF8 starts 5 blocks later
}

tx_proofs_witness_hf8_activation::tx_proofs_witness_hf8_activation()
{
  REGISTER_CALLBACK_METHOD(tx_proofs_witness_hf8_activation, configure_core);

  m_hardforks.clear();
  m_hardforks.set_hardfork_height(ZANO_HARDFORK_07, 1);
  m_hardforks.set_hardfork_height(ZANO_HARDFORK_08, c_hf8_active_after_height);
  m_hardforks.last_supported_hardfork_id = ZANO_HARDFORK_08;
}

bool tx_proofs_witness_hf8_activation::configure_core(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events)
{
  CHECK_AND_ASSERT_MES(test_chain_unit_enchanced::configure_core(c, ev_index, events), false, "default configure_core failed");
  currency::core_runtime_config pc = c.get_blockchain_storage().get_core_runtime_config();
  pc.pre_hardfork_tx_freeze_period = 0; // the test sends txs right before the activation
  c.get_blockchain_storage().set_core_runtime_config(pc);
  return true;
}

bool tx_proofs_witness_hf8_activation::c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events)
{
  // Test idea: the witness appears exactly at HF8, and a tx of the old format cannot be used to get around it after the activation.
  // step | tx / block                                                          | expected
  // -----+---------------------------------------------------------------------+------------------------------------------------
  // H1   | HF7: tx made by the wallet                                          | hardfork_id 7, no witness; the pool accepts
  // H2   | HF7: PoW block from the block template                              | accept; coinbase has hardfork_id 7 and no witness
  // H3   | HF7: one more wallet tx, kept aside                                 | hardfork_id 7, no witness
  // H4   | blocks up to the activation                                         | HF8 is active
  // H5   | HF8: the tx of H3                                                   | reject by the pool; a hand-built block with it is rejected too
  // H6   | HF8: tx made by the wallet                                          | hardfork_id 8, one valid witness; the pool accepts
  // H7   | HF8: PoW block from the block template                              | accept; coinbase has hardfork_id 8 and one valid witness

  const account_public_address& miner_addr = m_accounts[MINER_ACC_IDX].get_public_address();
  std::shared_ptr<tools::wallet2> miner_wlt = init_playtime_test_wallet(events, c, MINER_ACC_IDX);
  miner_wlt->refresh();
  CHECK_AND_ASSERT_MES(!c.get_blockchain_storage().is_hardfork_active(ZANO_HARDFORK_08), false, "HF8 is active too early");

  // H1
  finalized_tx ft_1{};
  CHECK_AND_ASSERT_TRUE(make_tx(*miner_wlt, ft_1));
  CHECK_AND_ASSERT_EQ((int)ft_1.tx.hardfork_id, ZANO_HARDFORK_07);
  CHECK_AND_ASSERT_EQ(ft_1.tx.proofs_witness.size(), 0);
  CHECK_AND_ASSERT_TRUE(push_tx(c, ft_1.tx, accepted, "H1"));

  // H2
  block blk{};
  CHECK_AND_ASSERT_TRUE(make_block(c, blk));
  CHECK_AND_ASSERT_EQ((int)blk.miner_tx.hardfork_id, ZANO_HARDFORK_07);
  CHECK_AND_ASSERT_EQ(blk.miner_tx.proofs_witness.size(), 0);
  CHECK_AND_ASSERT_MES(has_tx_id(blk, ft_1.tx), false, "H2: the tx of H1 is not in the block template");
  CHECK_AND_ASSERT_TRUE(push_block(c, blk, accepted, "H2"));

  // H3
  finalized_tx ft_2{};
  CHECK_AND_ASSERT_TRUE(make_tx(*miner_wlt, ft_2));
  CHECK_AND_ASSERT_EQ((int)ft_2.tx.hardfork_id, ZANO_HARDFORK_07);
  CHECK_AND_ASSERT_EQ(ft_2.tx.proofs_witness.size(), 0);

  // H4
  CHECK_AND_ASSERT_MES(c.get_top_block_height() < c_hf8_active_after_height, false, "the chain is already too long: " << c.get_top_block_height());
  while (c.get_top_block_height() < c_hf8_active_after_height)
  {
    CHECK_AND_ASSERT_TRUE(mine_next_pow_block_in_playtime(miner_addr, c));
  }
  CHECK_AND_ASSERT_MES(c.get_blockchain_storage().is_hardfork_active(ZANO_HARDFORK_08), false, "HF8 is not active");

  // H5
  CHECK_AND_ASSERT_TRUE(push_tx(c, ft_2.tx, rejected, "H5"));
  CHECK_AND_ASSERT_TRUE(mine_block_with_txs(c, { ft_2.tx }, rejected, "H5, block"));

  // H6
  finalized_tx ft_3{};
  CHECK_AND_ASSERT_TRUE(make_tx(*miner_wlt, ft_3));
  CHECK_AND_ASSERT_EQ((int)ft_3.tx.hardfork_id, ZANO_HARDFORK_08);
  CHECK_AND_ASSERT_MES(has_valid_witness(ft_3.tx), false, "H6: the wallet tx has no valid witness, witnesses: " << ft_3.tx.proofs_witness.size());
  CHECK_AND_ASSERT_TRUE(push_tx(c, ft_3.tx, accepted, "H6"));

  // H7
  CHECK_AND_ASSERT_TRUE(make_block(c, blk));
  CHECK_AND_ASSERT_EQ((int)blk.miner_tx.hardfork_id, ZANO_HARDFORK_08);
  CHECK_AND_ASSERT_MES(has_valid_witness(blk.miner_tx), false, "H7: the coinbase has no valid witness, witnesses: " << blk.miner_tx.proofs_witness.size());
  CHECK_AND_ASSERT_MES(has_tx_id(blk, ft_3.tx), false, "H7: the tx of H6 is not in the block template");
  CHECK_AND_ASSERT_TRUE(push_block(c, blk, accepted, "H7"));

  return true;
}
