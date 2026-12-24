// Copyright (c) 2014-2026 Zano Project
// Copyright (c) 2014-2018 The Louisdor Project
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#pragma once
#include "currency_core/currency_core.h"
#include "currency_core/currency_format_utils.h"
#include "currency_core/miner.h"
#include "wallet/wallet2.h"
#include "test_core_time.h"
#include "chaingen.h"
#include "wallet/wallet_rpc_server.h"
#include "currency_protocol/currency_protocol_handler.h"
#include "rpc/core_rpc_server.h"
#include "currency_core/bc_offers_service.h"
#include "p2p/net_node.h"
#include "currency_core/crypto_config.h"

// chaingen-independent helpers that may be used outside of core_tests (for ex. in functional_tests)


template<typename t_callbacktype>
inline bool mine_next_pow_block_in_playtime(const currency::account_public_address& miner_addr, currency::core& c, t_callbacktype modify_block_cb, currency::block* output = nullptr)
{
  currency::create_block_template_params cbtp{};
  cbtp.ignore_pow_ts_check = true;
  cbtp.miner_address = miner_addr;
  currency::create_block_template_response cbtr{};
  bool r = c.get_block_template(cbtp, cbtr);
  CHECK_AND_ASSERT_MES(r, false, "get_block_template failed");
  currency::block& b = cbtr.b;

  // adjust block's timestamp to keep difficulty low
  currency::block last_block{};
  c.get_blockchain_storage().get_top_block(last_block);
  b.timestamp = last_block.timestamp + DIFFICULTY_POW_TARGET;
  // keep global time up with blocks' timestamps
  test_core_time::adjust(b.timestamp);

  modify_block_cb(b);
  r = currency::find_nonce_for_given_block(b, cbtr.diffic, cbtr.height);
  CHECK_AND_ASSERT_MES(r, false, "find_nonce_for_given_block failed");

  currency::block_verification_context bvc{};
  c.handle_incoming_block(t_serializable_object_to_blob(b), bvc);
  CHECK_AND_NO_ASSERT_MES(!bvc.m_verification_failed && !bvc.m_marked_as_orphaned && !bvc.m_already_exists, false, "block verification context check failed");

  if (output)
    *output = b;

  return true;
}

inline bool mine_next_pow_block_in_playtime(const currency::account_public_address& miner_addr, currency::core& c, currency::block* output = nullptr)
{
  auto cb = [&](currency::block& b)
  {};
  return mine_next_pow_block_in_playtime(miner_addr, c, cb, output);
}

inline bool mine_next_pow_block_in_playtime_with_given_txs(const currency::account_public_address& miner_addr, currency::core& c, const std::vector<currency::transaction>& txs, const crypto::hash& prev_id, uint64_t height, currency::block* output = nullptr)
{
  struct loc_helper
  {
    static bool fill_block_template_func(currency::block &bl, bool pos, size_t median_size, const boost::multiprecision::uint128_t& already_generated_coins, size_t &total_size, uint64_t &fee, uint64_t height)
    {
      fee = 0;
      total_size = 0;
      const std::vector<currency::transaction>& txs = *txs_accessor();
      for (auto& tx : txs)
      {
        bl.tx_hashes.push_back(currency::get_transaction_hash(tx));
        fee += currency::get_tx_fee(tx);
        total_size += currency::get_object_blobsize(tx);
      }
      return true;
    }

    static const std::vector<currency::transaction>*& txs_accessor()
    {
      static const std::vector<currency::transaction>* txs = nullptr;
      return txs;
    }
  };
  static epee::critical_section s_locker;

  CHECK_AND_ASSERT_MES((height == SIZE_MAX) == (prev_id == currency::null_hash), false, "invalid agruments: height and prev_id should be specified or not specified together");
  currency::create_block_template_params cbtp{};
  cbtp.ignore_pow_ts_check = true;
  cbtp.miner_address = miner_addr;
  cbtp.pcustom_fill_block_template_func = loc_helper::fill_block_template_func;
  currency::create_block_template_response cbtr{};
  bool r = false;
  {
    CRITICAL_REGION_LOCAL(s_locker);
    loc_helper::txs_accessor() = &txs;
    r = c.get_block_template(cbtp, cbtr);

  }
  CHECK_AND_ASSERT_MES(r, false, "get_block_template failed");
  currency::block& b = cbtr.b;

  // adjust block's timestamp to keep difficulty low
  currency::block last_block{};
  if (prev_id == currency::null_hash)
    r = c.get_blockchain_storage().get_top_block(last_block);
  else
    r = c.get_blockchain_storage().get_block_by_hash(prev_id, last_block);
  CHECK_AND_ASSERT_MES(r, false, "failed to obtain last block, prev_id = " << prev_id);
  b.timestamp = last_block.timestamp + DIFFICULTY_POW_TARGET;
  // keep global time up with blocks' timestamps
  test_core_time::adjust(b.timestamp);

  if (prev_id != currency::null_hash)
  {
    b.prev_id = prev_id;
    CHECK_AND_ASSERT_MES(b.miner_tx.vin.size() > 0, false, "invalid miner_tx.vin");
    CHECKED_GET_SPECIFIC_VARIANT(b.miner_tx.vin[0], currency::txin_gen, in, false);
    in.height = height;

    // etc_tx_details_unlock_time forbidden for hf6+
    bool has_etc_unlock_time = false;
    for (const auto& ev : b.miner_tx.extra)
    {
      if (ev.type() == typeid(currency::etc_tx_details_unlock_time))
      {
        has_etc_unlock_time = true;
        break;
      }
    }
    if (has_etc_unlock_time)
      set_tx_unlock_time(b.miner_tx, height + CURRENCY_MINED_MONEY_UNLOCK_WINDOW);

    //for hf6+ coinbase new unlock time regenerate proof when height changed
    bool has_zc_range_proof = false;
    bool has_zc_balance_proof = false;
    for (const auto& pv : b.miner_tx.proofs)
    {
      if (pv.type() == typeid(currency::zc_outs_range_proof))
        has_zc_range_proof = true;
      if (pv.type() == typeid(currency::zc_balance_proof))
        has_zc_balance_proof = true;
    }
    if (has_zc_range_proof || has_zc_balance_proof)
    {
      crypto::hash new_tx_id = currency::get_transaction_hash(b.miner_tx);
      if (has_zc_range_proof)
      {
        // re-generate RP
        b.miner_tx.proofs.erase(std::remove_if(b.miner_tx.proofs.begin(), b.miner_tx.proofs.end(), [](const auto& pv)
          {
            return pv.type() == typeid(currency::zc_outs_range_proof);
          }), b.miner_tx.proofs.end());
        bool ok = currency::generate_zc_outs_range_proof(new_tx_id, cbtr.miner_tx_tgc, b.miner_tx);
        CHECK_AND_ASSERT_MES(ok, false, "generate_zc_outs_range_proof failed for alt-chain coinbase");
      }
      if (has_zc_balance_proof)
      {
        // re-generate balance proof
        b.miner_tx.proofs.erase(std::remove_if(b.miner_tx.proofs.begin(), b.miner_tx.proofs.end(), [](const auto& pv)
          { 
            return pv.type() == typeid(currency::zc_balance_proof); 
          }), b.miner_tx.proofs.end());
        bool ok = currency::generate_tx_balance_proof_hf6(new_tx_id, cbtr.miner_tx_tgc, cbtr.block_reward, b.miner_tx);
        CHECK_AND_ASSERT_MES(ok, false, "generate_tx_balance_proof_hf6 failed for alt-chain coinbase");
      }
    }

    // the coinbase prefix (and maybe its proofs) has been changed, so the tx must be sealed again (HF8+, does nothing for earlier txs)
    r = currency::generate_transacion_proofs_witness(b.miner_tx, cbtr.miner_tx_tgc);
    CHECK_AND_ASSERT_MES(r, false, "generate_transacion_proofs_witness failed for alt-chain coinbase");
  }
  else
  {
    height = cbtr.height;
  }

  r = currency::find_nonce_for_given_block(b, cbtr.diffic, cbtr.height);
  CHECK_AND_ASSERT_MES(r, false, "find_nonce_for_given_block failed");

  // the block is given out before it is pushed: a caller that expects the core to refuse it may need it (to push it again with other copies of its txs)
  if (output)
    *output = b;

  currency::block_verification_context bvc{};
  for (auto& tx : txs)
  {
    crypto::hash tx_id = currency::get_transaction_hash(tx);
    bvc.m_onboard_transactions[tx_id] = tx;
  }
  c.handle_incoming_block(t_serializable_object_to_blob(b), bvc);
  CHECK_AND_NO_ASSERT_MES(!bvc.m_verification_failed && !bvc.m_marked_as_orphaned && !bvc.m_already_exists, false, "block verification context check failed");

  return true;
}

inline bool mine_next_pow_block_in_playtime_with_given_txs(const currency::account_public_address& miner_addr, currency::core& c, const std::vector<currency::transaction>& txs, currency::block* output = nullptr)
{
  return mine_next_pow_block_in_playtime_with_given_txs(miner_addr, c, txs, currency::null_hash, SIZE_MAX, output);
}

inline bool mine_next_pow_blocks_in_playtime(const currency::account_public_address& miner_addr, currency::core& c, size_t blocks_count)
{
  for (size_t i = 0; i != blocks_count; i++)
    if (!mine_next_pow_block_in_playtime(miner_addr, c))
      return false;

  return true;
}

inline bool mine_next_pow_blocks_in_playtime_with_given_txs(const currency::account_public_address& miner_addr, const std::vector<currency::transaction>& txs, currency::core& c, size_t blocks_count, const crypto::hash& prev_id)
{
  std::vector<currency::transaction> txs_local = txs;

  crypto::hash prev_id_internal = prev_id;
  currency::block prv_block{};
  bool r = c.get_blockchain_storage().get_block_by_hash(prev_id, prv_block);
  CHECK_AND_ASSERT_MES(r, false, "block with id " << prev_id  << " not found");

  for (size_t i = 0; i != blocks_count; i++)
  {
    if (!mine_next_pow_block_in_playtime_with_given_txs(miner_addr, c, txs_local, prev_id_internal, currency::get_block_height(prv_block)+1, &prv_block))
      return false;
    prev_id_internal = get_block_hash(prv_block);
    txs_local.clear();
  }
  return true;
}



// NOTE: stake coins return back to the wallet, newly generated coins go to miner_address (by default they are the same destinations)
inline bool mine_next_pos_block_in_playtime_with_wallet(tools::wallet2& w, const currency::account_public_address& miner_address, size_t& pos_entries_count)
{
  tools::wallet2::mining_context ctx{};
  w.fill_mining_context(ctx);
  if (!ctx.is_pos_allowed)
    return false;
 

  std::atomic<bool> stop(false);
  w.scan_pos(ctx, stop, [&w](){size_t blocks_fetched; w.refresh(blocks_fetched); return blocks_fetched == 0; }, w.get_core_runtime_config());
  
  pos_entries_count = ctx.total_items_checked;
  if (ctx.status != API_RETURN_CODE_OK)
    return false;
  
  return w.build_minted_block(ctx, miner_address);
}


struct log_level_scope_changer
{
  log_level_scope_changer(int desired_log_level)
  {
    m_original_log_level = epee::log_space::get_set_log_detalisation_level();
    epee::log_space::get_set_log_detalisation_level(true, desired_log_level);
  }

  ~log_level_scope_changer()
  {
    epee::log_space::get_set_log_detalisation_level(true, m_original_log_level);
  }

  int m_original_log_level;
};

inline bool resign_tx(const currency::account_keys& sender_keys, const std::vector<currency::tx_source_entry>& sources,
  currency::transaction& tx /* IN/OUT */,
  const currency::transaction* p_source_tx = nullptr /* IN */)
{
  if (sources.size() != tx.vin.size())
    return false;

  tx.signatures.clear();
  crypto::hash tx_prefix_hash = get_transaction_hash(tx);

  size_t i = 0;
  for (const currency::tx_source_entry& se : sources)
  {
    crypto::hash tx_hash_for_signature = prepare_prefix_hash_for_sign(tx, i, tx_prefix_hash);
    if (tx_hash_for_signature == currency::null_hash)
      return false;

    crypto::secret_key in_ephemeral_sec = AUTO_VAL_INIT(in_ephemeral_sec);
    crypto::key_derivation recv_derivation = AUTO_VAL_INIT(recv_derivation);
    if (!crypto::generate_key_derivation(se.real_out_tx_key, sender_keys.view_secret_key, recv_derivation))
      return false;
    crypto::derive_secret_key(recv_derivation, se.real_output_in_tx_index, sender_keys.spend_secret_key, in_ephemeral_sec);

    tx.signatures.push_back(currency::NLSAG_sig());
    std::vector<crypto::signature>& sigs = boost::get<currency::NLSAG_sig>(tx.signatures.back()).s;

    if (se.is_multisig())
    {
      // multisig
      if (p_source_tx == nullptr)
        return false;

      bool r = false, tx_fully_signed = false;
      size_t ms_input_index = get_multisig_in_index(tx.vin);
      size_t ms_input_sigs_count = boost::get<currency::txin_multisig>(tx.vin[ms_input_index]).sigs_count;
      sigs.resize(ms_input_sigs_count);

      r = sign_multisig_input_in_tx(tx, ms_input_index, sender_keys, *p_source_tx, &tx_fully_signed);
      CHECK_AND_ASSERT_MES(r && !tx_fully_signed, false, "sign_multisig_input_in_tx failed, returned: " << r << ", tx_fully_signed: " << tx_fully_signed);
    }
    else
    {
      std::vector<const crypto::public_key*> keys_ptrs;
      for (const currency::tx_source_entry::output_entry& o : se.outputs)
        keys_ptrs.push_back(&o.stealth_address);

      sigs.resize(se.outputs.size());
      generate_ring_signature(tx_hash_for_signature, boost::get<currency::txin_to_key>(tx.vin[i]).k_image, keys_ptrs, in_ephemeral_sec, se.real_output, sigs.data());
    }
    i++;
  }

  return true;
}

inline std::string gen_random_alias(size_t len)
{
  const char allowed_chars[] = "abcdefghijklmnopqrstuvwxyz0123456789";
  char buffer[2048] = "";
  if (len >= sizeof buffer)
    return "";

  crypto::generate_random_bytes(len, buffer);
  buffer[len] = 0;
  for(size_t i = 0; i < len; ++i)
    buffer[i] = allowed_chars[buffer[i] % (sizeof allowed_chars - 1)];
  return buffer;
}

template<typename alias_entry_t>
inline bool construct_alias_tx(std::vector<test_event_entry>& events,
    const currency::block& head_block,
    const currency::account_base& miner_acc,
    const alias_entry_t& ae,
    test_generator& generator,
    currency::transaction& tx)
{
  std::vector<currency::extra_v> extra;
  extra.push_back(ae);
  currency::account_base reward_acc;
  currency::account_keys& ak = const_cast<currency::account_keys&>(reward_acc.get_keys());
  currency::get_aliases_reward_account(ak.account_address, ak.view_secret_key);

  uint64_t alias_reward = 0;
  if (get_block_height(head_block) < ALIAS_MEDIAN_RECALC_INTERWAL)
  {
    alias_reward = currency::get_alias_coast_from_fee(ae.m_alias, ALIAS_VERY_INITAL_COAST); // don't ask why
  }
  else
  {
    LOCAL_ASSERT(false); // not implemented yet, see also all the mess around blockchain_storage::get_tx_fee_median(), get_tx_fee_median_effective_index() etc.
  }

  std::vector<currency::tx_source_entry> sources;
  std::vector<currency::tx_destination_entry> destinations;
  bool r = fill_tx_sources_and_destinations(events, head_block, miner_acc, reward_acc, alias_reward, TESTS_DEFAULT_FEE, 0, sources, destinations);
  CHECK_AND_ASSERT_MES(r, false, "alias: fill_tx_sources_and_destinations failed");

  for(auto& el : destinations)
  {
    if (boost::get<currency::account_public_address>(el.addr.front()) == reward_acc.get_public_address())
      el.flags |= currency::tx_destination_entry_flags::tdef_explicit_native_asset_id | currency::tx_destination_entry_flags::tdef_zero_amount_blinding_mask; // all alias-burn outputs must have explicit native asset id and zero amount mask
  }

  size_t tx_hardfork_id{};
  uint64_t tx_version = currency::get_tx_version_and_hardfork_id(get_block_height(head_block) + 1, generator.get_hardforks(), tx_hardfork_id); // assuming the tx will be in the next block (head_block + 1)
  r = construct_tx(miner_acc.get_keys(), sources, destinations, extra, empty_attachment, tx, tx_version, tx_hardfork_id, generator.last_tx_generated_secret_key, 0);
  CHECK_AND_ASSERT_MES(r, false, "alias: construct_tx failed");

  // make sure the tx's amount commitments balance each other correctly 
  uint64_t burnt_amount = 0;
  if (!check_native_coins_amount_burnt_in_outs(tx, alias_reward, &burnt_amount))
  {
    CHECK_AND_ASSERT_MES(false, false, "alias reward was not found, expected: " << currency::print_money_brief(alias_reward)
      << "; burnt: " << (tx.version <= TRANSACTION_VERSION_PRE_HF4 ? currency::print_money_brief(burnt_amount) : "hidden") << "; tx: " << get_transaction_hash(tx));
  }

  return true;
}

template<typename alias_entry_t>
inline bool put_alias_via_tx_to_list(const currency::hard_forks_descriptor& hf, // <-- TODO: remove this
    std::vector<test_event_entry>& events,
    std::list<currency::transaction>& tx_set,
    const currency::block& head_block,
    const currency::account_base& miner_acc,
    const alias_entry_t& ae,
    test_generator& generator,
    const crypto::secret_key* p_alias_proof_sk = nullptr, // HF8+: alias_operation_proof is made with this key (alias owner or alias authority)
    bool alias_registration = false)
{
  tx_set.emplace_back();
  bool r = construct_alias_tx(events, head_block, miner_acc, ae, generator, tx_set.back());
  CHECK_AND_ASSERT_MES(r, false, "construct_alias_tx failed");
  if (p_alias_proof_sk)
  {
    r = currency::generate_alias_operation_proof(alias_registration, get_transaction_hash(tx_set.back()), *p_alias_proof_sk, ae, tx_set.back());
    CHECK_AND_ASSERT_MES(r, false, "generate_alias_operation_proof failed");
    r = currency::generate_transacion_proofs_witness(tx_set.back(), generator.last_tx_generated_secret_key); // the witness covers tx.proofs
    CHECK_AND_ASSERT_MES(r, false, "generate_transacion_proofs_witness failed");
  }
  PRINT_EVENT_N_TEXT(events, "put_alias_via_tx_to_list()");
  events.push_back(tx_set.back());
  return true;
}

namespace details
{
  template<typename C, typename R>
  void print_tx_size_breakdown_processor(C& container, R& result)
  {
    for(auto& el : container)
      result.emplace_back(el.type().name(), t_serializable_object_to_blob(el).size());
  }
}

inline std::string print_tx_size_breakdown(const currency::transaction& tx)
{
  std::vector<std::pair<std::string, size_t>> sizes;

  details::print_tx_size_breakdown_processor(tx.vin, sizes);
  details::print_tx_size_breakdown_processor(tx.signatures, sizes);
  details::print_tx_size_breakdown_processor(tx.extra, sizes);
  details::print_tx_size_breakdown_processor(tx.vout, sizes);
  details::print_tx_size_breakdown_processor(tx.attachment, sizes);
  details::print_tx_size_breakdown_processor(tx.proofs, sizes);

  size_t len_max = 0;
  for(auto& el : sizes)
  {
    boost::ireplace_all(el.first, "struct ", "");
    boost::ireplace_all(el.first, "currency::", "");
    boost::ireplace_all(el.first, "crypto::", "");
    len_max = std::max(len_max, el.first.size());
  }

  std::stringstream ss;
  ss << "total tx size: " << t_serializable_object_to_blob(tx).size() << ENDL;
  for(auto& el : sizes)
    ss << el.first << std::string(len_max - el.first.size() + 4, ' ') << el.second << ENDL;

  return ss.str();
}

//---------------------------------------------------------------

namespace currency
{
  //this lookup_acc_outs overload is mostly for backward compatibility for tests, ineffective from performance perspective, should not be used in wallet
  inline bool lookup_acc_outs(const currency::account_keys& acc, const currency::transaction& tx, std::vector<currency::wallet_out_info>& outs, uint64_t& sum_of_native_outs, crypto::key_derivation& derivation)
  {
    outs.clear();
    sum_of_native_outs = 0;
    bool res = currency::lookup_acc_outs(acc, tx, outs, derivation);
    for (const auto& o : outs)
    {
      if (o.asset_id == currency::native_coin_asset_id)
      {
        sum_of_native_outs += o.amount;
      }
    }
    return res;
  }

  //this lookup_acc_outs overload is mostly for backward compatibility for tests, ineffective from performance perspective, should not be used in wallet
  inline bool lookup_acc_outs(const currency::account_keys& acc, const currency::transaction& tx, const crypto::public_key& /*tx_onetime_pubkey*/, std::vector<currency::wallet_out_info>& outs, uint64_t& sum_of_native_outs, crypto::key_derivation& derivation)
  {
    sum_of_native_outs = 0;
    bool res = currency::lookup_acc_outs(acc, tx, outs, derivation);
    for (const auto& o : outs)
    {
      if (o.asset_id == currency::native_coin_asset_id)
      {
        sum_of_native_outs += o.amount;
      }
    }
    return res;
  }
 

} // namespace currency

//---------------------------------------------------------------

template<typename server_t>
struct tests_rpc_transport
{
  server_t& m_rpc_srv;
  tests_rpc_transport(server_t& rpc_srv) :m_rpc_srv(rpc_srv)
  {}
  epee::net_utils::http::http_response_info m_response;

  bool is_connected() { return true; }
  template<typename t_a, typename t_b, typename t_c>
  bool connect(t_a ta, t_b tb, t_c tc) { return true; }

  template<typename dummy_t>
  bool invoke(const std::string uri, const std::string method_, const std::string& body, const epee::net_utils::http::http_response_info** ppresponse_info, const dummy_t& d)
  {
    epee::net_utils::http::http_request_info query_info;
    query_info.m_URI = uri;
    query_info.m_body = body;
    tools::wallet_rpc_server::connection_context ctx;
    bool r = m_rpc_srv.handle_http_request(query_info, m_response, ctx);
    if (ppresponse_info)
      *ppresponse_info = &m_response;
    return r;
  }
};

template<typename request_t, typename response_t, typename t_rpc_server>
bool invoke_text_json_for_rpc(t_rpc_server& srv, const std::string& method_name, const request_t& req, response_t& resp)
{
  tests_rpc_transport<t_rpc_server> tr(srv);

  bool r = epee::net_utils::invoke_http_json_rpc("/json_rpc", method_name, req, resp, tr);
  return r;
}

template<typename request_t, typename response_t, typename t_rpc_server>
bool invoke_text_json_for_rpc_and_check_status(t_rpc_server& srv, const std::string& method_name, const request_t& req, response_t& resp)
{
  bool r = invoke_text_json_for_rpc(srv, method_name, req, resp);
  CHECK_AND_ASSERT_MES(resp.status == API_RETURN_CODE_OK, false, "RPC '" << method_name << "' finished with status '" << resp.status << "'");
  return r;
}

template<typename request_t, typename response_t>
bool invoke_text_json_for_wallet(std::shared_ptr<tools::wallet2> wlt, const std::string& method_name, const request_t& req, response_t& resp)
{
  tools::wallet_rpc_server wlt_rpc_wrapper(wlt);
  return invoke_text_json_for_rpc(wlt_rpc_wrapper, method_name, req, resp);
}

template<typename request_t, typename response_t>
bool invoke_text_json_for_core(currency::core& c, const std::string& method_name, const request_t& req, response_t& resp)
{
  currency::t_currency_protocol_handler<currency::core> m_cprotocol(c, nullptr);
  nodetool::node_server<currency::t_currency_protocol_handler<currency::core> > p2p(m_cprotocol);
  bc_services::bc_offers_service of(nullptr); 

  currency::core_rpc_server core_rpc_wrapper(c, p2p, of);
  core_rpc_wrapper.set_ignore_connectivity_status(true); 
  core_rpc_wrapper.set_enabled_admin_api(true);
  
  return invoke_text_json_for_rpc(core_rpc_wrapper, method_name, req, resp);
}

//---------------------------------------------------------------

inline bool generate_slh_dsa_pub_key(crypto::slh_dsa_public_key& pk)
{
  crypto::slh_dsa_secret_key sk{};
  CHECK_AND_ASSERT_MES(crypto::generate_slh_dsa_keypair(sk, pk), false, "generate_slh_dsa_keypair failed");
  return true;
}

// 1-of-2: owner_pk alone signs; the SLH-DSA key is there only because a gw descriptor must have one
inline bool set_gw_descriptor_single_owner(currency::gateway_address_descriptor_base& gadb, const crypto::public_key& owner_pk)
{
  crypto::slh_dsa_public_key slh_pk{};
  CHECK_AND_ASSERT_TRUE(generate_slh_dsa_pub_key(slh_pk));
  gadb.owner_keys = { owner_pk, slh_pk };
  gadb.minimum_sigs = 1;
  return true;
}

inline currency::gateway_owner_pubkey_entry make_gw_owner_pubkey_entry(const crypto::public_key& pk)       { currency::gateway_owner_pubkey_entry e{}; e.opt_custom_schnorr_pub_key = pk; return e; }
inline currency::gateway_owner_pubkey_entry make_gw_owner_pubkey_entry(const crypto::eth_public_key& pk)   { currency::gateway_owner_pubkey_entry e{}; e.opt_ecdsa_pub_key = pk; return e; }
inline currency::gateway_owner_pubkey_entry make_gw_owner_pubkey_entry(const crypto::eddsa_public_key& pk) { currency::gateway_owner_pubkey_entry e{}; e.opt_eddsa_pub_key = pk; return e; }
inline currency::gateway_owner_pubkey_entry make_gw_owner_pubkey_entry(const crypto::slh_dsa_public_key& pk) { currency::gateway_owner_pubkey_entry e{}; e.opt_slh_dsa_pub_key = pk; return e; }

inline currency::gateway_multisig_entry make_gw_multisig_entry(uint8_t pk_index, const crypto::generic_schnorr_sig_s& sig) { currency::gateway_multisig_entry e{}; e.pk_index = pk_index; e.opt_custom_schnorr_signature = sig; return e; }
inline currency::gateway_multisig_entry make_gw_multisig_entry(uint8_t pk_index, const crypto::eth_signature& sig)         { currency::gateway_multisig_entry e{}; e.pk_index = pk_index; e.opt_ecdsa_signature = sig; return e; }
inline currency::gateway_multisig_entry make_gw_multisig_entry(uint8_t pk_index, const crypto::eddsa_signature& sig)       { currency::gateway_multisig_entry e{}; e.pk_index = pk_index; e.opt_eddsa_signature = sig; return e; }
inline currency::gateway_multisig_entry make_gw_multisig_entry(uint8_t pk_index, const crypto::slh_dsa_signature& sig)     { currency::gateway_multisig_entry e{}; e.pk_index = pk_index; e.opt_slh_dsa_signature = sig; return e; }

// RPC counterpart of set_gw_descriptor_single_owner
template<typename pub_key_t>
bool set_gw_descriptor_info_single_owner(currency::gateway_descriptor_api_info& gdai, const pub_key_t& owner_pk)
{
  crypto::slh_dsa_public_key slh_pk{};
  CHECK_AND_ASSERT_TRUE(generate_slh_dsa_pub_key(slh_pk));
  gdai.owner_pub_keys = { make_gw_owner_pubkey_entry(owner_pk), make_gw_owner_pubkey_entry(slh_pk) };
  gdai.minimum_sigs = 1;
  return true;
}

inline bool is_gw_descriptor_info_owners_equal(const currency::gateway_descriptor_api_info& a, const currency::gateway_descriptor_api_info& b)
{
  if (a.minimum_sigs != b.minimum_sigs || a.owner_pub_keys.size() != b.owner_pub_keys.size())
    return false;
  for(size_t i = 0; i < a.owner_pub_keys.size(); ++i)
  {
    const currency::gateway_owner_pubkey_entry& x = a.owner_pub_keys[i];
    const currency::gateway_owner_pubkey_entry& y = b.owner_pub_keys[i];
    if (x.opt_custom_schnorr_pub_key != y.opt_custom_schnorr_pub_key || x.opt_ecdsa_pub_key != y.opt_ecdsa_pub_key ||
        x.opt_eddsa_pub_key != y.opt_eddsa_pub_key || x.opt_slh_dsa_pub_key != y.opt_slh_dsa_pub_key)
      return false;
  }
  return true;
}

//---------------------------------------------------------------

// the gw inputs of a tx with a gw descriptor update are signed over the owner change hash, all others over the gw input hash
inline bool get_gw_input_hash_to_sign(const currency::transaction& tx, size_t in_index, const crypto::hash& tx_id, crypto::hash& hash_to_sign)
{
  const crypto::hash tx_hash_for_input_sig = currency::prepare_prefix_hash_for_sign(tx, in_index, tx_id);
  CHECK_AND_ASSERT_MES(tx_hash_for_input_sig != currency::null_hash, false, "prepare_prefix_hash_for_sign failed");
  const currency::gateway_address_descriptor_operation* p_gw_op = currency::get_type_in_variant_container<const currency::gateway_address_descriptor_operation>(tx.extra);
  const bool is_gw_update = p_gw_op && p_gw_op->operation.type() == typeid(currency::gateway_address_descriptor_operation_update);
  hash_to_sign = is_gw_update ? crypto::hash_helper_t::h(CRYPTO_HDS_GW_CHANGE_OWNER_SIGNATURE, tx_hash_for_input_sig) : crypto::hash_helper_t::h(CRYPTO_HDS_GW_INPUT_SIGNATURE, tx_hash_for_input_sig);
  return true;
}

typedef boost::variant<crypto::secret_key, crypto::eth_secret_key, crypto::slh_dsa_secret_key> gw_owner_secret_key_v;

struct gw_owner_signer
{
  uint8_t pk_index = 0;
  gw_owner_secret_key_v secret_key;
};

// one multisig item per signer, in the given order
inline bool generate_gw_owner_multisig(const crypto::hash& m, const std::vector<gw_owner_signer>& signers, std::vector<currency::gateway_owner_multisig_item>& multisig)
{
  multisig.clear();
  for(const gw_owner_signer& signer : signers)
  {
    currency::gateway_owner_multisig_item& msi = multisig.emplace_back();
    msi.pk_index = signer.pk_index;
    VARIANT_SWITCH_BEGIN(signer.secret_key)
      VARIANT_CASE_CONST(crypto::secret_key, sk)
      {
        crypto::generic_schnorr_sig_s sig{};
        CHECK_AND_ASSERT_TRUE(crypto::generate_schnorr_sig(m, sk, sig));
        msi.sig = sig;
      }
      VARIANT_CASE_CONST(crypto::eth_secret_key, sk)
      {
        crypto::eth_signature sig{};
        CHECK_AND_ASSERT_TRUE(crypto::generate_eth_signature(m, sk, sig));
        msi.sig = sig;
      }
      VARIANT_CASE_CONST(crypto::slh_dsa_secret_key, sk)
      {
        crypto::slh_dsa_signature sig{};
        CHECK_AND_ASSERT_TRUE(crypto::generate_slh_dsa_signature(m, sk, sig));
        msi.sig = sig;
      }
    VARIANT_SWITCH_END()
  }
  return true;
}

// puts the signers' multisig into every gw input and seals the tx, like sign_gw_inputs_in_tx
inline bool sign_gw_inputs_in_tx_multisig(currency::transaction& tx, const crypto::secret_key& tx_secret_key, const std::vector<gw_owner_signer>& signers)
{
  const crypto::hash tx_id = get_transaction_hash(tx);
  for(size_t i = 0; i < tx.signatures.size(); ++i)
  {
    if (tx.signatures[i].type() != typeid(currency::gateway_sig))
      continue;
    crypto::hash hash_to_sign{};
    CHECK_AND_ASSERT_TRUE(get_gw_input_hash_to_sign(tx, i, tx_id, hash_to_sign));
    CHECK_AND_ASSERT_TRUE(generate_gw_owner_multisig(hash_to_sign, signers, boost::get<currency::gateway_sig>(tx.signatures[i]).multisig));
  }
  CHECK_AND_ASSERT_MES(currency::generate_transacion_proofs_witness(tx, tx_secret_key), false, "generate_transacion_proofs_witness failed");
  return true;
}

//---------------------------------------------------------------

// callback: bool cb(const crypto::public_key& gw_addr, crypto::secret_key& gw_spend_secret) -- should populate gw_spend_secret; returns true to sign with generic_schnorr_sig as owner key #0, false to leave the input's multisig empty
// tx_secret_key: signatures are covered by the tx proofs witness, so the tx is sealed again after the signing (HF8+, does nothing for earlier txs)
template<typename callback_t>
bool sign_gw_inputs_in_tx(callback_t gw_addr_spend_secrec_key_getter, currency::transaction& tx, const crypto::secret_key& tx_secret_key)
{
  crypto::hash tx_id_for_signing = get_transaction_hash(tx);
  for(size_t i = 0; i < tx.signatures.size(); ++i)
  {
    auto& sig = tx.signatures[i];
    if (sig.type() != typeid(currency::gateway_sig))
      continue;
    const auto& in_v = tx.vin[i];
    CHECKED_GET_SPECIFIC_VARIANT(in_v, const currency::txin_gateway, in_gw, false);
    crypto::hash hash_to_sign{};
    CHECK_AND_ASSERT_TRUE(get_gw_input_hash_to_sign(tx, i, tx_id_for_signing, hash_to_sign));
    currency::gateway_sig& gws = boost::get<currency::gateway_sig>(sig);
    crypto::secret_key sk{};
    if (gw_addr_spend_secrec_key_getter(in_gw.gateway_addr, sk))
    {
      crypto::scalar_t ss = sk;
      crypto::generic_schnorr_sig_s gss{};
      CHECK_AND_ASSERT_TRUE(crypto::generate_schnorr_sig<crypto::gt_G>(hash_to_sign, ss * crypto::c_point_G, ss, gss));
      currency::gateway_owner_multisig_item msi{};
      msi.pk_index = 0;
      msi.sig = gss;
      gws.multisig = { msi };
    }
  }
  CHECK_AND_ASSERT_MES(currency::generate_transacion_proofs_witness(tx, tx_secret_key), false, "generate_transacion_proofs_witness failed");
  return true;
}

//---------------------------------------------------------------

