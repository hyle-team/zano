// Copyright (c) 2026 Zano Project
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
#pragma once
#include "chaingen.h"
#include "wallet_tests_basic.h"

// base for the playtime tests of the tx proofs witness (HF8):
// generate() only gives mature coins to the miner, all the scenarios are played inside c1()
struct tx_proofs_witness_playtime_base : public wallet_test
{
  tx_proofs_witness_playtime_base();
  bool generate(std::vector<test_event_entry>& events) const;
  virtual bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events) = 0;

protected:
  enum push_result { accepted, rejected };

  // tx (miner -> Alice) made and sealed by the wallet and NOT sent to the network; ft.one_time_key is the tx secret key
  bool make_tx(tools::wallet2& miner_wlt, currency::finalized_tx& ft) const;
  // pushes the tx to the core in the same way as a tx coming from the network and checks the outcome
  bool push_tx(currency::core& c, const currency::transaction& tx, push_result expected, const std::string& descr) const;
  // PoW block on top of the main chain made from the block template (txs come from the pool), with the nonce found, NOT sent to the core;
  // p_miner_tx_tgc receives the generation context of the coinbase tx (it holds the tx secret key)
  bool make_block(currency::core& c, currency::block& b, currency::tx_generation_context* p_miner_tx_tgc = nullptr) const;
  // pushes the block to the core in the same way as a block coming from the network and checks the outcome
  bool push_block(currency::core& c, const currency::block& b, push_result expected, const std::string& descr) const;
  // builds a PoW block with the given txs on top of prev_id (null_hash: on top of the main chain) bypassing the pool, pushes it and checks the outcome
  bool mine_block_with_txs(currency::core& c, const std::vector<currency::transaction>& txs, push_result expected, const std::string& descr,
    const crypto::hash& prev_id = currency::null_hash, uint64_t height = SIZE_MAX, currency::block* p_block = nullptr) const;
  // pushes a ready block together with the given copies of its txs (as a block from the network comes) and checks that it is refused and not stored (rejected)
  // or stored as an alternative block (accepted); the main chain must stay as it is in both cases
  bool push_alt_block_with_txs(currency::core& c, const currency::block& b, const std::vector<currency::transaction>& txs, push_result expected, const std::string& descr) const;
};

// witness of regular txs: tx pool, blocks, chain switch
struct tx_proofs_witness_pool_and_blocks : public tx_proofs_witness_playtime_base
{
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events) override;
};

// witness of coinbase txs: PoW and PoS blocks
struct tx_proofs_witness_coinbase : public tx_proofs_witness_playtime_base
{
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events) override;
};

// HF7 -> HF8: no witness before the activation, mandatory after it, a tx of the old format is not accepted any more
struct tx_proofs_witness_hf8_activation : public tx_proofs_witness_playtime_base
{
  tx_proofs_witness_hf8_activation();
  bool configure_core(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events);
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events) override;
};
