// Copyright (c) 2026 Zano Project
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
#pragma once
#include "chaingen.h"
#include "tx_proofs_witness_tests.h"

// a chain switch takes the txs of alt blocks from the blocks themselves (onboard txs), so it must work
// when the tx pool no longer has them; the scenario is played inside c1()
struct chain_switch_with_txs_absent_in_pool : public tx_proofs_witness_playtime_base
{
  bool c1(currency::core& c, size_t ev_index, const std::vector<test_event_entry>& events) override;
};
