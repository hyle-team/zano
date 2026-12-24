// Copyright (c) 2018-2026 Zano Project
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
#include "currency_format_utils_transactions.h"
#include "serialization/serialization.h"
#include "currency_format_utils.h"
#include "currency_format_utils_abstract.h"
#include "common/variant_helper.h"
#include "crypto/zarcanum.h"
#include "crypto_config.h"

#define DBG_VAL_PRINT(x) ((void)0) // LOG_PRINT_CYAN(std::setw(42) << std::left << #x ":" << x, LOG_LEVEL_0)

namespace currency
{
  bool generate_tx_balance_proof_hf4(const transaction &tx, const crypto::hash& tx_id, const tx_generation_context& ogc, uint64_t block_reward_for_miner_tx, currency::zc_balance_proof& proof)
  {
    CHECK_AND_ASSERT_MES(tx.version > TRANSACTION_VERSION_PRE_HF4, false, "unsupported tx.version: " << tx.version);
    CHECK_AND_ASSERT_MES(count_type_in_variant_container<zc_balance_proof>(tx.proofs) == 0, false, "zc_balance_proof is already present");
    bool r = false;

    uint64_t bare_inputs_sum = block_reward_for_miner_tx;
    size_t zc_inputs_count = 0;
    for(auto& vin : tx.vin)
    {
      VARIANT_SWITCH_BEGIN(vin);
      VARIANT_CASE_CONST(txin_to_key, tk)
        bare_inputs_sum += tk.amount;
      VARIANT_CASE_CONST(txin_multisig, ms);
        //bare_inputs_sum += ms.amount;
        CHECK_AND_ASSERT_MES(false, false, "unexpected txin_multisig input"); // TODO @#@# check support for multisig inputs
      VARIANT_CASE_CONST(txin_zc_input, foo);
        ++zc_inputs_count;
      VARIANT_SWITCH_END();
    }

    uint64_t fee = 0;
    CHECK_AND_ASSERT_MES(get_tx_fee(tx, fee), false, "unable to get tx fee");

    if (zc_inputs_count == 0)
    {
      // no ZC inputs => all inputs are bare inputs; all outputs have explicit asset_id = native_coin_asset_id; in main balance equation we only need to cancel out G-component
      CHECK_AND_ASSERT_MES(count_type_in_variant_container<ZC_sig>(tx.signatures) == 0, false, "ZC_sig is unexpected");
      CHECK_AND_ASSERT_MES(ogc.asset_id_blinding_mask_x_amount_sum.is_zero(), false, "it's expected that all asset ids for this tx are obvious and thus explicit"); // because this tx has no ZC inputs => all outs clearly have native asset id
      CHECK_AND_ASSERT_MES(ogc.ao_amount_blinding_mask.is_zero(), false, "asset emmission is not allowed for txs without ZC inputs");

      // (sum(bare inputs' amounts) - fee) * H - sum(outputs' commitments) = lin(G)

      crypto::point_t commitment_to_zero = (crypto::scalar_t(bare_inputs_sum) - crypto::scalar_t(fee)) * currency::native_coin_asset_id_pt - ogc.amount_commitments_sum;
      crypto::scalar_t secret_x = -ogc.amount_blinding_masks_sum;
#ifndef NDEBUG
      CHECK_AND_ASSERT_MES(commitment_to_zero == secret_x * crypto::c_point_G, false, "internal error: commitment_to_zero is malformed (G)");
#endif
      r = crypto::generate_double_schnorr_sig<crypto::gt_G, crypto::gt_G>(tx_id, commitment_to_zero, secret_x, ogc.tx_pub_key_p, ogc.tx_key.sec, proof.dss);
      CHECK_AND_ASSERT_MES(r, false, "generate_double_schnorr_sig (G, G) failed");
    }
    else // i.e. zc_inputs_count != 0
    {
      // there're ZC inputs => in main balance equation we only need to cancel out X-component, because G-component cancelled out by choosing blinding mask for the last pseudo out amount commitment

      // (sum(bare inputs' amounts) - fee) * H + sum(pseudo out amount commitments) + asset_op_commitment - sum(outputs' commitments) = lin(X)

      crypto::point_t commitment_to_zero = (crypto::scalar_t(bare_inputs_sum) - crypto::scalar_t(fee)) * currency::native_coin_asset_id_pt + ogc.pseudo_out_amount_commitments_sum + (ogc.ao_commitment_in_outputs ? -ogc.ao_amount_commitment : ogc.ao_amount_commitment) - ogc.amount_commitments_sum;
      crypto::scalar_t secret_x = ogc.real_in_asset_id_blinding_mask_x_amount_sum - ogc.asset_id_blinding_mask_x_amount_sum;

      DBG_VAL_PRINT(bare_inputs_sum);
      DBG_VAL_PRINT(fee);
      DBG_VAL_PRINT(ogc.pseudo_out_amount_commitments_sum);
      DBG_VAL_PRINT((int)ogc.ao_commitment_in_outputs);
      DBG_VAL_PRINT(ogc.ao_amount_commitment);
      DBG_VAL_PRINT(ogc.amount_commitments_sum);
      DBG_VAL_PRINT(ogc.real_in_asset_id_blinding_mask_x_amount_sum);
      DBG_VAL_PRINT(ogc.asset_id_blinding_mask_x_amount_sum);
      DBG_VAL_PRINT(commitment_to_zero);
      DBG_VAL_PRINT(secret_x);

#ifndef NDEBUG
      bool commitment_to_zero_is_sane = commitment_to_zero == secret_x * crypto::c_point_X;
      CHECK_AND_ASSERT_MES(commitment_to_zero_is_sane, false, "internal error: commitment_to_zero is malformed (X)");
#endif
      r = crypto::generate_double_schnorr_sig<crypto::gt_X, crypto::gt_G>(tx_id, commitment_to_zero, secret_x, ogc.tx_pub_key_p, ogc.tx_key.sec, proof.dss);
      CHECK_AND_ASSERT_MES(r, false, "generate_double_schnorr_sig (X, G) failed");
    }

    return true;
  }
  //------------------------------------------------------------------
  bool verify_balance_proof_hf4(const transaction& tx, const crypto::hash& tx_id, uint64_t additional_inputs_amount_and_fees_for_mining_tx /* = 0 */)
  {
    CHECK_AND_ASSERT_MES(tx.version >= TRANSACTION_VERSION_POST_HF4, false, "unexpected tx version: " << tx.version);

    zc_balance_proof balance_proof = AUTO_VAL_INIT(balance_proof);
    bool r = get_type_in_variant_container<zc_balance_proof>(tx.proofs, balance_proof);
    CHECK_AND_ASSERT_MES(r, false, "zc_balance_proof is missing in tx proofs");

    crypto::public_key tx_pub_key = get_tx_pub_key_from_extra(tx);

    size_t zc_inputs_count = 0;
    uint64_t bare_inputs_sum = additional_inputs_amount_and_fees_for_mining_tx;
    for(auto& vin : tx.vin)
    {
      VARIANT_SWITCH_BEGIN(vin);
      VARIANT_CASE_CONST(txin_to_key, tk)
        bare_inputs_sum += tk.amount;
      VARIANT_CASE_CONST(txin_multisig, ms);
        bare_inputs_sum += ms.amount;
      VARIANT_CASE_CONST(txin_zc_input, foo);
        ++zc_inputs_count;
      VARIANT_SWITCH_END();
    }

    crypto::point_t outs_commitments_sum = crypto::c_point_0; // TODO: consider adding additional commitments / spends / burns here
    for(auto& vout : tx.vout)
    {
      CHECK_AND_ASSERT_MES(vout.type() == typeid(tx_out_zarcanum), false, "unexpected type in outs: " << vout.type().name());
      const tx_out_zarcanum& ozc = boost::get<tx_out_zarcanum>(vout);
      outs_commitments_sum += crypto::point_t(ozc.amount_commitment); // amount_commitment premultiplied by 1/8
    }

    uint64_t fee = 0;
    CHECK_AND_ASSERT_MES(get_tx_fee(tx, fee) || additional_inputs_amount_and_fees_for_mining_tx > 0, false, "unable to get fee for a non-mining tx");

    CHECK_AND_ASSERT_MES(additional_inputs_amount_and_fees_for_mining_tx == 0 || fee == 0, false, "invalid tx: fee = " << print_money_brief(fee) <<
      ", additional inputs + fees = " << print_money_brief(additional_inputs_amount_and_fees_for_mining_tx));

    crypto::point_t sum_of_pseudo_out_amount_commitments = crypto::c_point_0;
    // take into account generated/burnt assets
    asset_descriptor_operation ado = AUTO_VAL_INIT(ado);
    if (get_type_in_variant_container(tx.extra, ado))
    {
      if (ado.operation_type == ASSET_DESCRIPTOR_OPERATION_REGISTER || ado.operation_type == ASSET_DESCRIPTOR_OPERATION_EMIT)
      {
        CHECK_AND_ASSERT_MES(ado.opt_amount_commitment.has_value(), false, "opt_amount_commitment is missing");
        // amount_commitment supposed to be validated earlier in validate_asset_operation_amount_commitment()
        sum_of_pseudo_out_amount_commitments += crypto::point_t(ado.opt_amount_commitment.get()); // *1/8
      }
      else if (ado.operation_type == ASSET_DESCRIPTOR_OPERATION_PUBLIC_BURN)
      {
        CHECK_AND_ASSERT_MES(ado.opt_amount_commitment.has_value(), false, "opt_amount_commitment is missing");
        outs_commitments_sum += crypto::point_t(ado.opt_amount_commitment.get()); // *1/8
      }
    }
    size_t zc_sigs_count = 0;
    for(auto& sig_v : tx.signatures)
    {
      VARIANT_SWITCH_BEGIN(sig_v);
      VARIANT_CASE_CONST(ZC_sig, zc_sig);
        sum_of_pseudo_out_amount_commitments += crypto::point_t(zc_sig.pseudo_out_amount_commitment); // *1/8
        ++zc_sigs_count;
      VARIANT_CASE_CONST(zarcanum_sig, sig);
        sum_of_pseudo_out_amount_commitments += crypto::point_t(sig.pseudo_out_amount_commitment); // *1/8
        ++zc_sigs_count;
      VARIANT_SWITCH_END();
    }

    outs_commitments_sum.modify_mul8();
    sum_of_pseudo_out_amount_commitments.modify_mul8();

    // (sum(bare inputs' amounts) - fee) * H + sum(pseudo outs commitments for ZC inputs) - sum(outputs' commitments) = lin(X)  OR  = lin(G)
    crypto::point_t commitment_to_zero = (crypto::scalar_t(bare_inputs_sum) - crypto::scalar_t(fee)) * currency::native_coin_asset_id_pt + sum_of_pseudo_out_amount_commitments - outs_commitments_sum;

    DBG_VAL_PRINT(tx_id);
    DBG_VAL_PRINT(tx_pub_key);
    DBG_VAL_PRINT(bare_inputs_sum);
    DBG_VAL_PRINT(fee);
    DBG_VAL_PRINT(sum_of_pseudo_out_amount_commitments);
    DBG_VAL_PRINT(outs_commitments_sum);
    DBG_VAL_PRINT(commitment_to_zero);

    CHECK_AND_ASSERT_MES(zc_inputs_count == zc_sigs_count, false, "zc inputs count (" << zc_inputs_count << ") and zc sigs count (" << zc_sigs_count << ") missmatch");
    if (zc_inputs_count > 0)
    {
      r = crypto::verify_double_schnorr_sig<crypto::gt_X, crypto::gt_G>(tx_id, commitment_to_zero, tx_pub_key, balance_proof.dss);
      CHECK_AND_ASSERT_MES(r, false, "verify_double_schnorr_sig (X, G) is invalid");
    }
    else
    {
      r = crypto::verify_double_schnorr_sig<crypto::gt_G, crypto::gt_G>(tx_id, commitment_to_zero, tx_pub_key, balance_proof.dss);
      CHECK_AND_ASSERT_MES(r, false, "verify_double_schnorr_sig (G, G) is invalid");
    }
    return true;
  }
  //------------------------------------------------------------------
  bool generate_tx_balance_proof_hf6(const crypto::hash& tx_id, const tx_generation_context& ogc, uint64_t block_reward_for_miner_tx, transaction& tx)
  {
    CHECK_AND_ASSERT_MES(tx.version >= TRANSACTION_VERSION_POST_HF6, false, "unsupported tx.version: " << tx.version);
    CHECK_AND_ASSERT_MES(count_type_in_variant_container<zc_balance_proof>(tx.proofs) == 0, false, "zc_balance_proof is already present");
    CHECK_AND_ASSERT_MES(count_type_in_variant_container<zc_gw_balance_proof>(tx.proofs) == 0, false, "zc_gw_balance_proof is already present");
    bool r = false;

    // inputs
    uint64_t bare_inputs_native_amounts_sum = block_reward_for_miner_tx;
    crypto::point_t bare_inputs_commitments_sum = crypto::c_point_0;
    bool has_only_native_coin_bare_inputs = true; // txin_to_key, bgw native
    size_t confidential_inputs_count = 0;
    for(const auto& in_v : tx.vin)
    {
      VARIANT_SWITCH_BEGIN(in_v)
        VARIANT_CASE_CONST(txin_gen, in_g)
        VARIANT_CASE_CONST(txin_to_key, in_tk)
          bare_inputs_native_amounts_sum += in_tk.amount;
        VARIANT_CASE_CONST(txin_zc_input, in_zc)
          has_only_native_coin_bare_inputs = false;
          ++confidential_inputs_count;
        VARIANT_CASE_CONST(txin_gateway, in_gw)
          if (in_gw.asset_id == native_coin_asset_id_1div8)
          {
            bare_inputs_native_amounts_sum += in_gw.amount;
          }
          else
          {
            has_only_native_coin_bare_inputs = false;
            bare_inputs_commitments_sum += in_gw.amount * crypto::point_t(in_gw.asset_id).modify_mul8();
          }
    //  VARIANT_CASE_CONST(txin_confidential_gateway, in_cgw)
    //    has_only_native_coin_bare_inputs = false;
    //    ++confidential_inputs_count;
        VARIANT_CASE_OTHER()
          CHECK_AND_ASSERT_MES(false, false, "unexpected input type: " << in_v.type().name());
      VARIANT_SWITCH_END()
    }

    // outputs
    
    uint64_t bare_outs_native_amounts_sum = 0;
    crypto::point_t bare_outs_commitments_sum = crypto::c_point_0;
    size_t confidential_outs_count = 0;
    for(size_t j = 0; j < tx.vout.size(); ++j)
    {
      const auto& out_v = tx.vout[j];
      VARIANT_SWITCH_BEGIN(out_v)
        VARIANT_CASE_CONST(tx_out_zarcanum, out_zc)
          ++confidential_outs_count;
        VARIANT_CASE_CONST(tx_out_gateway, out_gw)
          if (out_gw.asset_id == native_coin_asset_id_1div8)
            bare_outs_native_amounts_sum += out_gw.amount;
          else
            bare_outs_commitments_sum += out_gw.amount * crypto::point_t(out_gw.asset_id).modify_mul8(); // consider moving to construct_tx_out_gateway()
    //  VARIANT_CASE_CONST(tx_out_confidential_gateway, out_cgw)
    //    ++confidential_outs_count;
        VARIANT_CASE_OTHER()
          // nothing
      VARIANT_SWITCH_END()
    }

    uint64_t fee = 0;
    CHECK_AND_ASSERT_MES(get_tx_fee(tx, fee), false, "unable to get tx fee");

    // full commitment to zero:
    //   sum(bare non-native inputs' commitments) + (sum(bare inputs' amounts) - fee - sum(bare outs' amount)) * H
    //   + sum(pseudo out amount commitments) + asset_op_commitment - sum(outputs' commitments) - sum(bare non-native outs' commitments)
    crypto::point_t commitment_to_zero = bare_inputs_commitments_sum + (crypto::scalar_t(bare_inputs_native_amounts_sum) - crypto::scalar_t(fee) - crypto::scalar_t(bare_outs_native_amounts_sum)) * currency::native_coin_asset_id_pt
        + ogc.pseudo_out_amount_commitments_sum + (ogc.ao_commitment_in_outputs ? -ogc.ao_amount_commitment : ogc.ao_amount_commitment) - ogc.amount_commitments_sum - bare_outs_commitments_sum;
    
    DBG_VAL_PRINT(bare_inputs_commitments_sum);
    DBG_VAL_PRINT(bare_inputs_native_amounts_sum);
    DBG_VAL_PRINT(fee);
    DBG_VAL_PRINT(bare_outs_native_amounts_sum);
    DBG_VAL_PRINT(ogc.pseudo_out_amount_commitments_sum);
    DBG_VAL_PRINT((int)ogc.ao_commitment_in_outputs);
    DBG_VAL_PRINT(ogc.ao_amount_commitment);
    DBG_VAL_PRINT(ogc.amount_commitments_sum);
    DBG_VAL_PRINT(bare_outs_commitments_sum);
    DBG_VAL_PRINT(commitment_to_zero);

    if (confidential_inputs_count == 0)
    {
      CHECK_AND_ASSERT_MES(count_type_in_variant_container<ZC_sig>(tx.signatures) == 0, false, "ZC_sig is unexpected");
      CHECK_AND_ASSERT_MES(ogc.real_in_asset_id_blinding_mask_x_amount_sum.is_zero(), false, "real_in_asset_id_blinding_mask_x_amount_sum must be zero if there's no confidential inputs");

      if (has_only_native_coin_bare_inputs && confidential_outs_count > 0)
      {
        // all inputs are bare NATIVE coins;
        // can't compensate G-component using POAC => commitment_to_zero = lin(G)
        // avoid X-component => all outputs must have explicit asset_id
        // asset operation is not allowed (because of explicit asset id in outputs)
        CHECK_AND_ASSERT_MES(ogc.asset_id_blinding_mask_x_amount_sum.is_zero(), false, "it's expected that all asset ids for this tx are obvious and thus explicit"); // because this tx has no ZC inputs => all outs clearly have native asset id
        CHECK_AND_ASSERT_MES(ogc.ao_amount_blinding_mask.is_zero(), false, "asset emmission is not allowed for txs without ZC inputs");

        // (sum(bare inputs' amounts) - fee - sum(bare outs' amount)) * H - sum(outputs' commitments) - sum(bare non-native outs' commitments) = lin(G)
        crypto::scalar_t secret_x = -ogc.amount_blinding_masks_sum;
  #ifndef NDEBUG
        r = commitment_to_zero == secret_x * crypto::c_point_G;
        CHECK_AND_ASSERT_MES(r, false, "internal error: commitment_to_zero is malformed (G)");
  #endif
        zc_balance_proof zc_proof{};
        r = crypto::generate_double_schnorr_sig<crypto::gt_G, crypto::gt_G>(tx_id, commitment_to_zero, secret_x, ogc.tx_pub_key_p, ogc.tx_key.sec, zc_proof.dss);
        CHECK_AND_ASSERT_MES(r, false, "generate_double_schnorr_sig (G, G) failed");
        tx.proofs.push_back(std::move(zc_proof));
      }
      else
      {
        if (confidential_outs_count == 0)
        {
          // we don't need a balance proof in such a case
          // but asset operations are not allowed
          CHECK_AND_ASSERT_MES(ogc.ao_amount_blinding_mask.is_zero(), false, "asset emmission is not allowed for txs no confidential inputs and outputs");
          CHECK_AND_ASSERT_MES(commitment_to_zero.is_zero(), false, "commitment_to_zero must be zero");
        }
        else
        {
          // all inputs are BARE native and asset coins; but have confidential outputs
          // can't compensate G-component using POAC => lin(G) to proof
          // outputs must NOT have explicit asset id => lin(X) to proof
          // asset operation is allowed
          // in main balance equation we only need to cancel out both G- and X-components
          CHECK_AND_ASSERT_MES(!ogc.asset_id_blinding_mask_x_amount_sum.is_zero(), false, "it's expected that all asset ids for this tx are NOT explicit");

          // (sum(bare inputs' amounts) - fee) * H - sum(outputs' commitments) = lin(G)

          crypto::scalar_t secret_g = -ogc.amount_blinding_masks_sum;
          crypto::scalar_t secret_x = -ogc.asset_id_blinding_mask_x_amount_sum;
    #ifndef NDEBUG
          CHECK_AND_ASSERT_MES(commitment_to_zero == secret_g * crypto::c_point_G + secret_x * crypto::c_point_X, false, "internal error: commitment_to_zero is malformed (G, X)");
    #endif
          zc_gw_balance_proof zc_gw_proof{};
          r = crypto::generate_linear_composition_and_schnorr_sig<crypto::gt_G, crypto::gt_X, crypto::gt_G>(tx_id, commitment_to_zero, secret_g, secret_x, ogc.tx_pub_key_p, ogc.tx_key.sec, zc_gw_proof.lcss);
          CHECK_AND_ASSERT_MES(r, false, "generate_linear_composition_and_schnorr_sig (G, X, G) failed");
          tx.proofs.push_back(std::move(zc_gw_proof));
        }
      }
    }
    else // i.e. confidential_inputs_count != 0
    {
      // there're confidential inputs => in main balance equation we only need to cancel out X-component, because G-component cancelled out by choosing blinding mask for the last pseudo out amount commitment
      // sum(bare non-native inputs' commitments) + (sum(bare inputs' amounts) - fee - sum(bare outs' amount)) * H
      // + sum(pseudo out amount commitments) + asset_op_commitment - sum(outputs' commitments) - sum(bare non-native outs' commitments)
      // = lin(X)
      crypto::scalar_t secret_x = ogc.real_in_asset_id_blinding_mask_x_amount_sum - ogc.asset_id_blinding_mask_x_amount_sum;

      DBG_VAL_PRINT(ogc.real_in_asset_id_blinding_mask_x_amount_sum);
      DBG_VAL_PRINT(ogc.asset_id_blinding_mask_x_amount_sum);
      DBG_VAL_PRINT(secret_x);

#ifndef NDEBUG
      bool commitment_to_zero_is_sane = commitment_to_zero == secret_x * crypto::c_point_X;
      CHECK_AND_ASSERT_MES(commitment_to_zero_is_sane, false, "internal error: commitment_to_zero is malformed (X)");
#endif

      zc_balance_proof zc_proof{};
      r = crypto::generate_double_schnorr_sig<crypto::gt_X, crypto::gt_G>(tx_id, commitment_to_zero, secret_x, ogc.tx_pub_key_p, ogc.tx_key.sec, zc_proof.dss);
      CHECK_AND_ASSERT_MES(r, false, "generate_double_schnorr_sig (X, G) failed");
      tx.proofs.push_back(std::move(zc_proof));
    }

    return true;
  }
  //------------------------------------------------------------------
  bool verify_balance_proof_hf6(const transaction& tx, const crypto::hash& tx_id, uint64_t additional_inputs_amount_and_fees_for_mining_tx /* = 0 */) noexcept
  {
    TRY_ENTRY()
    bool r = false;
    CHECK_AND_ASSERT_MES(tx.version >= TRANSACTION_VERSION_POST_HF6, false, "unexpected tx version: " << tx.version);

    struct bare_amount_t
    {
      uint64_t inputs_sum = 0;
      uint64_t outputs_sum = 0;
    };

    std::map<crypto::public_key, bare_amount_t> bare_amounts_sum; // asset_id *1/8 -> amounts
    size_t zc_inputs_count = 0;
    size_t confidential_inputs_count = 0;
    bare_amounts_sum[native_coin_asset_id_1div8].inputs_sum = additional_inputs_amount_and_fees_for_mining_tx;
    uint64_t& bare_inputs_native_amounts_sum = bare_amounts_sum[native_coin_asset_id_1div8].inputs_sum;
    crypto::point_t inputs_commitments_sum = crypto::c_point_0;
    bool has_only_native_coin_bare_inputs = true; // txin_to_key, bgw native
    for(const auto& in_v : tx.vin)
    {
      VARIANT_SWITCH_BEGIN(in_v)
        VARIANT_CASE_CONST(txin_gen, in_g)
        VARIANT_CASE_CONST(txin_to_key, in_tk)
          CHECK_AND_ASSERT_MES(assign_add_with_overflow_check(in_tk.amount, bare_inputs_native_amounts_sum), false, "txin_to_key amount overflow");
        VARIANT_CASE_CONST(txin_zc_input, in_zc)
          has_only_native_coin_bare_inputs = false;
          ++zc_inputs_count;
          ++confidential_inputs_count;
        VARIANT_CASE_CONST(txin_gateway, in_gw)
          if (in_gw.asset_id != native_coin_asset_id_1div8)
          {
            has_only_native_coin_bare_inputs = false;
            inputs_commitments_sum += in_gw.amount * crypto::point_t(in_gw.asset_id); // *1/8
          }
          CHECK_AND_ASSERT_MES(assign_add_with_overflow_check(in_gw.amount, bare_amounts_sum[in_gw.asset_id].inputs_sum), false, "txin_gateway amount overflow (asset)");
    //  VARIANT_CASE_CONST(txin_confidential_gateway, in_cgw)
    //    has_only_native_coin_bare_inputs = false;
    //    ++confidential_inputs_count;
    //    inputs_commitments_sum += crypto::point_t(in_cgw.amount_commitment); // *1/8
        VARIANT_CASE_OTHER()
          CHECK_AND_ASSERT_MES(false, false, "unexpected input type: " << in_v.type().name());
      VARIANT_SWITCH_END()
    }

    uint64_t& bare_outs_native_amounts_sum_plus_fee = bare_amounts_sum[native_coin_asset_id_1div8].outputs_sum;
    crypto::point_t outs_commitments_sum = crypto::c_point_0; // *1/8
    size_t confidential_outs_count = 0;
    for(size_t j = 0; j < tx.vout.size(); ++j)
    {
      const auto& out_v = tx.vout[j];
      VARIANT_SWITCH_BEGIN(out_v)
        VARIANT_CASE_CONST(tx_out_zarcanum, out_zc)
          ++confidential_outs_count;
          outs_commitments_sum += crypto::point_t(out_zc.amount_commitment); // amount_commitment premultiplied by 1/8
        VARIANT_CASE_CONST(tx_out_gateway, out_gw)
          if (out_gw.asset_id != native_coin_asset_id_1div8)
            outs_commitments_sum += out_gw.amount * crypto::point_t(out_gw.asset_id); // *1/8
          CHECK_AND_ASSERT_MES(assign_add_with_overflow_check(out_gw.amount, bare_amounts_sum[out_gw.asset_id].outputs_sum), false, "tx_out_gateway amount overflow");
    //  VARIANT_CASE_CONST(tx_out_confidential_gateway, out_cgw)
    //    ++confidential_outs_count;
    //    outs_commitments_sum += crypto::point_t(out_cgw.amount_commitment);
        VARIANT_CASE_OTHER()
          // nothing
      VARIANT_SWITCH_END()
    }

    uint64_t fee = 0;
    CHECK_AND_ASSERT_MES(get_tx_fee(tx, fee) || additional_inputs_amount_and_fees_for_mining_tx > 0, false, "unable to get fee for a non-mining tx");

    CHECK_AND_ASSERT_MES(additional_inputs_amount_and_fees_for_mining_tx == 0 || fee == 0, false, "invalid tx: fee = " << print_money_brief(fee) <<
      ", additional inputs + fees = " << print_money_brief(additional_inputs_amount_and_fees_for_mining_tx));

    CHECK_AND_ASSERT_MES(assign_add_with_overflow_check(fee, bare_outs_native_amounts_sum_plus_fee), false, "bare_outs_native_amounts_sum_plus_fee overflow");

    // take into account generated/burnt assets
    bool has_asset_operation = false;
    asset_descriptor_operation ado{};
    if (get_type_in_variant_container(tx.extra, ado))
    {
      if (ado.operation_type == ASSET_DESCRIPTOR_OPERATION_REGISTER || ado.operation_type == ASSET_DESCRIPTOR_OPERATION_EMIT)
      {
        CHECK_AND_ASSERT_MES(ado.opt_amount_commitment.has_value(), false, "opt_amount_commitment is missing");
        // amount_commitment supposed to be validated earlier in validate_asset_operation_amount_commitment()
        inputs_commitments_sum += crypto::point_t(ado.opt_amount_commitment.get()); // *1/8
        has_asset_operation = true;
      }
      else if (ado.operation_type == ASSET_DESCRIPTOR_OPERATION_PUBLIC_BURN)
      {
        CHECK_AND_ASSERT_MES(ado.opt_amount_commitment.has_value(), false, "opt_amount_commitment is missing");
        outs_commitments_sum += crypto::point_t(ado.opt_amount_commitment.get()); // *1/8
        has_asset_operation = true;
      }
    }
    size_t zc_sigs_count = 0;
    for(auto& sig_v : tx.signatures)
    {
      VARIANT_SWITCH_BEGIN(sig_v);
      VARIANT_CASE_CONST(ZC_sig, zc_sig);
        inputs_commitments_sum += crypto::point_t(zc_sig.pseudo_out_amount_commitment); // *1/8
        ++zc_sigs_count;
      VARIANT_CASE_CONST(zarcanum_sig, sig);
        inputs_commitments_sum += crypto::point_t(sig.pseudo_out_amount_commitment); // *1/8
        ++zc_sigs_count;
      VARIANT_SWITCH_END();
    }
    CHECK_AND_ASSERT_MES(zc_inputs_count == zc_sigs_count, false, "zc inputs count (" << zc_inputs_count << ") and zc sigs count (" << zc_sigs_count << ") missmatch");

    if (confidential_inputs_count == 0 && confidential_outs_count == 0)
    {
      // handle non-ECC case of bare-amounts-only-tx, we don't need a balance proof in such a case
      CHECK_AND_ASSERT_MES(!has_asset_operation, false, "asset operation is not allowed (no confidential inputs and outputs)");
      for(auto& [asset_id, amounts] : bare_amounts_sum)
      {
        CHECK_AND_ASSERT_EQ(amounts.inputs_sum, amounts.outputs_sum);
      }
      CHECK_AND_ASSERT_MES(count_type_in_variant_container<zc_balance_proof>(tx.proofs) == 0, false, "zc_balance_proof is present while not expected");
      CHECK_AND_ASSERT_MES(count_type_in_variant_container<zc_gw_balance_proof>(tx.proofs) == 0, false, "zc_gw_balance_proof is present while not expected");
      return true;
    }

    outs_commitments_sum.modify_mul8();
    inputs_commitments_sum.modify_mul8();

    // (sum(bare inputs' amounts) - fee - sum(bare outs' amounts)) * H + sum(pseudo outs commitments for ZC inputs) - sum(outputs' commitments) = lin(X)  OR  = lin(G)
    crypto::point_t commitment_to_zero = (crypto::scalar_t(bare_inputs_native_amounts_sum) - crypto::scalar_t(bare_outs_native_amounts_sum_plus_fee)) * currency::native_coin_asset_id_pt
      + inputs_commitments_sum - outs_commitments_sum;

    crypto::public_key tx_pub_key = get_tx_pub_key_from_extra(tx);

    DBG_VAL_PRINT(tx_id);
    DBG_VAL_PRINT(tx_pub_key);
    DBG_VAL_PRINT(bare_inputs_native_amounts_sum);
    DBG_VAL_PRINT(fee);
    DBG_VAL_PRINT(bare_outs_native_amounts_sum_plus_fee);
    DBG_VAL_PRINT(inputs_commitments_sum);
    DBG_VAL_PRINT(outs_commitments_sum);
    DBG_VAL_PRINT(commitment_to_zero);

    if (confidential_inputs_count == 0)
    {
      if (has_only_native_coin_bare_inputs)
      {
        zc_balance_proof balance_proof{};
        r = get_type_in_variant_container<zc_balance_proof>(tx.proofs, balance_proof);
        CHECK_AND_ASSERT_MES(r, false, "zc_balance_proof is missing in tx proofs");
        r = crypto::verify_double_schnorr_sig<crypto::gt_G, crypto::gt_G>(tx_id, commitment_to_zero, tx_pub_key, balance_proof.dss);
        CHECK_AND_ASSERT_MES(r, false, "verify_double_schnorr_sig (G, G) is invalid");
      }
      else
      {
        if (confidential_outs_count == 0)
        {
          // already handled above, just safecheck
          CHECK_AND_ASSERT_MES(false, false, "non-confidential ins and outs balance check: internal error");
        }
        else
        {
          zc_gw_balance_proof balance_proof{};
          r = get_type_in_variant_container<zc_gw_balance_proof>(tx.proofs, balance_proof);
          CHECK_AND_ASSERT_MES(r, false, "zc_gw_balance_proof is missing in tx proofs");
          r = crypto::verify_linear_composition_and_schnorr_sig<crypto::gt_G, crypto::gt_X, crypto::gt_G>(tx_id, commitment_to_zero, tx_pub_key, balance_proof.lcss);
          CHECK_AND_ASSERT_MES(r, false, "verify_linear_composition_and_schnorr_sig (G, X, G) failed");
        }
      }
    }
    else // i.e. confidential_inputs_count > 0
    {
      zc_balance_proof balance_proof{};
      r = get_type_in_variant_container<zc_balance_proof>(tx.proofs, balance_proof);
      CHECK_AND_ASSERT_MES(r, false, "zc_balance_proof is missing in tx proofs");
      r = crypto::verify_double_schnorr_sig<crypto::gt_X, crypto::gt_G>(tx_id, commitment_to_zero, tx_pub_key, balance_proof.dss);
      CHECK_AND_ASSERT_MES(r, false, "verify_double_schnorr_sig (X, G) is invalid");
    }

    return true;
    CATCH_ENTRY_L0_RED(LOCATION_SS, false);
  }
  //---------------------------------------------------------------
  bool verify_gateway_multisig(const crypto::hash& m, const gateway_address_descriptor_base& gadb, const std::vector<gateway_owner_multisig_item>& multisig) noexcept
  {
    TRY_ENTRY()
    bool r = false;

    const size_t n = gadb.owner_keys.size();
    const size_t k = multisig.size();

    if (k == 0)
      return false;

    CHECK_AND_ASSERT_MES(k >= gadb.minimum_sigs, false, "gw multisig: k = " << k << "  <  min_sigs = " << (int)gadb.minimum_sigs);

    uint8_t pk_index_prev = UINT8_MAX;
    for(size_t i = 0; i < k; ++i)
    {
      const gateway_owner_multisig_item& msi = multisig[i];
      CHECK_AND_ASSERT_MES(msi.pk_index < n, false, "gw multisig [" << i << "] OOB: msi.pk_index = " << (int)msi.pk_index << ", n = " << n);
      // msi.pk_index should be monotonically increasing sequence
      CHECK_AND_ASSERT_MES(i == 0 || msi.pk_index > pk_index_prev, false, "gw multisig [" << i << "]: msi.pk_index = " << (int)msi.pk_index << ", pk_index_prev = " << (int)pk_index_prev);
      pk_index_prev = msi.pk_index;

      const gateway_owner_key_v& gw_owner_pk = gadb.owner_keys[msi.pk_index];
      VARIANT_SWITCH_BEGIN(gw_owner_pk);
      VARIANT_CASE_CONST(crypto::public_key, pkey)
      {
        CHECK_AND_ASSERT_MES(msi.sig.type() == typeid(crypto::generic_schnorr_sig_s), false, "gw multisig [" << i << "]: unexpected signature type: " << msi.sig.type().name() << ", expected: generic_schnorr_sig_s");
        const crypto::generic_schnorr_sig_s& signature = boost::get<crypto::generic_schnorr_sig_s>(msi.sig);
        r = crypto::verify_schnorr_sig(m, pkey, signature);
        CHECK_AND_ASSERT_MES(r, false, "gw multisig [" << i << "]: verify_schnorr_sig failed");
      }
      VARIANT_CASE_CONST(crypto::eth_public_key, pkey)
      {
        CHECK_AND_ASSERT_MES(msi.sig.type() == typeid(crypto::eth_signature), false, "gw multisig [" << i << "]: unexpected signature type: " << msi.sig.type().name() << ", expected: eth_signature");
        const crypto::eth_signature& signature = boost::get<crypto::eth_signature>(msi.sig);
        r = crypto::verify_eth_signature(m, pkey, signature);
        CHECK_AND_ASSERT_MES(r, false, "gw multisig [" << i << "]: verify_eth_signature failed");
      }
      VARIANT_CASE_CONST(crypto::eddsa_public_key, pkey)
      {
        CHECK_AND_ASSERT_MES(msi.sig.type() == typeid(crypto::eddsa_signature), false, "gw multisig [" << i << "]: unexpected signature type (" << msi.sig.type().name() << ", expected: eddsa_signature");
        const crypto::eddsa_signature& signature = boost::get<crypto::eddsa_signature>(msi.sig);
        r = crypto::verify_eddsa_signature(m, pkey, signature);
        CHECK_AND_ASSERT_MES(r, false, "gw multisig [" << i << "]: verify_eddsa_signature failed");
      }
      VARIANT_CASE_CONST(crypto::slh_dsa_public_key, pkey)
      {
        CHECK_AND_ASSERT_MES(msi.sig.type() == typeid(crypto::slh_dsa_signature), false, "gw multisig [" << i << "]: unexpected signature type (" << msi.sig.type().name() << ", expected: slh_dsa_signature");
        const crypto::slh_dsa_signature& signature = boost::get<crypto::slh_dsa_signature>(msi.sig);
        r = crypto::verify_slh_dsa_signature(m, pkey, signature);
        CHECK_AND_ASSERT_MES(r, false, "gw multisig [" << i << "]: verify_slh_dsa_signature failed");
      }
      VARIANT_CASE_THROW_ON_OTHER();
      VARIANT_SWITCH_END();
    }
    return true;
    CATCH_ENTRY_L0_RED(LOCATION_SS, false);
  }
  //---------------------------------------------------------------
  account_public_address get_crypt_address_from_destinations(const account_keys& sender_account_keys, const std::vector<tx_destination_entry>& destinations)
  {
    for (const auto& de : destinations)
    {
      if (de.addr.size() == 1)
      {
        if (de.addr.back().type() == typeid(gateway_address_id_type))
        {
          account_public_address fake_account_address = AUTO_VAL_INIT(fake_account_address);// TODO: refactoring might be needed, this probably not the best idea
          fake_account_address.spend_public_key = boost::get<gateway_address_id_type>(de.addr.back());
          fake_account_address.view_public_key = boost::get<gateway_address_id_type>(de.addr.back());
          return fake_account_address;
        }
        else if (de.addr.back().type() == typeid(account_public_address))
        {
          if (sender_account_keys.account_address != boost::get<account_public_address>(de.addr.back()))
            return boost::get<account_public_address>(de.addr.back());                    // return the first destination address that is non-multisig and not equal to the sender's address
        }

      }
    }
    return sender_account_keys.account_address; // otherwise, fallback to sender's address
  }
  //------------------------------------------------------------------
  bool is_tx_expired(const transaction& tx, uint64_t expiration_ts_median)
  {
    if (expiration_ts_median == 0)
      return false;
    /// tx expiration condition (tx is ok if the following is true)
    /// tx_expiration_time - TX_EXPIRATION_MEDIAN_SHIFT > get_last_n_blocks_timestamps_median(TX_EXPIRATION_TIMESTAMP_CHECK_WINDOW)
    uint64_t expiration_time = get_tx_expiration_time(tx);
    if (expiration_time == 0)
      return false; // 0 means it never expires
    return expiration_time <= expiration_ts_median + TX_EXPIRATION_MEDIAN_SHIFT;
  }
  //---------------------------------------------------------------
  uint64_t get_burned_amount(const transaction& tx)
  {
    uint64_t res = 0;
    for (auto& o : tx.vout)
    {
      VARIANT_SWITCH_BEGIN(o);
      VARIANT_CASE_CONST(tx_out_bare, o)
        if (o.target.type() == typeid(txout_to_key))
        {
          if (boost::get<txout_to_key>(o.target).key == null_pkey)
            res += o.amount;
        }
      VARIANT_CASE_CONST(tx_out_zarcanum, o)
        // impossible to obtain amount from confidential output
      VARIANT_CASE_CONST(tx_out_gateway, out_gw)
        // TODO @#@# reconsider this -- sowle
      VARIANT_CASE_THROW_ON_OTHER();        
      VARIANT_SWITCH_END();
    }
    return res;
  }
  //---------------------------------------------------------------
  uint64_t get_tx_max_unlock_time(const transaction& tx)
  {
    // etc_tx_details_unlock_time have priority over etc_tx_details_unlock_time2
    uint64_t v = get_tx_x_detail<etc_tx_details_unlock_time>(tx);
    if (v)
      return v;

    etc_tx_details_unlock_time2 ut2 = AUTO_VAL_INIT(ut2);
    get_type_in_variant_container(tx.extra, ut2);
    if (!ut2.unlock_time_array.size())
      return 0;

    uint64_t max_unlock_time = 0;
    CHECK_AND_ASSERT_THROW_MES(ut2.unlock_time_array.size() == tx.vout.size(), "unlock_time_array.size=" << ut2.unlock_time_array.size()
      << " is not the same as  tx.vout.size =" << tx.vout.size() << " in tx: " << get_transaction_hash(tx));
    for (size_t i = 0; i != tx.vout.size(); i++)
    {
      if (ut2.unlock_time_array[i] > max_unlock_time)
        max_unlock_time = ut2.unlock_time_array[i];
    }

    return max_unlock_time;
  }

  //---------------------------------------------------------------
  uint64_t get_tx_unlock_time(const transaction& tx, uint64_t o_i)
  { 
    // etc_tx_details_expiration_time have priority over etc_tx_details_expiration_time2
    uint64_t v = get_tx_x_detail<etc_tx_details_unlock_time>(tx); 
    if (v)
      return v;

    CHECK_AND_ASSERT_THROW_MES(tx.vout.size() > o_i, "tx.vout.size=" << tx.vout.size()
      << " is not bigger then o_i=" << o_i << " in tx: " << get_transaction_hash(tx));


    etc_tx_details_unlock_time2 ut2 = AUTO_VAL_INIT(ut2);
    get_type_in_variant_container(tx.extra, ut2);
    if (!ut2.unlock_time_array.size())
      return 0;
    
    CHECK_AND_ASSERT_THROW_MES(ut2.unlock_time_array.size() > o_i, "unlock_time_array.size=" << ut2.unlock_time_array.size() 
      << " is less or equal to o_i=" << o_i << " in tx: " << get_transaction_hash(tx));

    return ut2.unlock_time_array[o_i];
  }
  //---------------------------------------------------------------
  bool get_tx_max_min_unlock_time(const transaction& tx, uint64_t& max_unlock_time, uint64_t& min_unlock_time)
  {
    max_unlock_time = min_unlock_time = 0;
    // etc_tx_details_expiration_time have priority over etc_tx_details_expiration_time2
    uint64_t v = get_tx_x_detail<etc_tx_details_unlock_time>(tx);
    if (v)
    {
      max_unlock_time = min_unlock_time = v;
      return true;
    }

    etc_tx_details_unlock_time2 ut2 = AUTO_VAL_INIT(ut2);
    get_type_in_variant_container(tx.extra, ut2);
    if (!ut2.unlock_time_array.size())
    {
      return true;
    }
    CHECK_AND_ASSERT_THROW_MES(ut2.unlock_time_array.size() == tx.vout.size(), "unlock_time_array.size=" << ut2.unlock_time_array.size()
      << " is not equal tx.vout.size()=" << tx.vout.size() << " in tx: " << get_transaction_hash(tx));
    if (ut2.unlock_time_array.size())
    {
      max_unlock_time = min_unlock_time = ut2.unlock_time_array[0];
      for (size_t i = 1; i != ut2.unlock_time_array.size(); i++)
      {
        if (ut2.unlock_time_array[i] > max_unlock_time)
          max_unlock_time = ut2.unlock_time_array[i];
        if (ut2.unlock_time_array[i] < min_unlock_time)
          min_unlock_time = ut2.unlock_time_array[i];
      }
    }


    return true;
  }
  //---------------------------------------------------------------
  void get_transaction_prefix_hash(const transaction_prefix& tx, crypto::hash& h)
  {
    std::ostringstream s;
    binary_archive<true> a(s);
    bool r = ::serialization::serialize(a, const_cast<transaction_prefix&>(tx));
    CHECK_AND_ASSERT_THROW_MES(r, "Failed to serialize transaction prefix");
    std::string data = s.str();
    crypto::cn_fast_hash(data.data(), data.size(), h);
  }
  //---------------------------------------------------------------
  crypto::hash get_transaction_prefix_hash(const transaction_prefix& tx)
  {
    crypto::hash h = null_hash;
    get_transaction_prefix_hash(tx, h);
    return h;
  }
  //---------------------------------------------------------------
  bool parse_and_validate_tx_from_blob(const blobdata& tx_blob, transaction& tx)
  {
    std::stringstream ss;
    ss << tx_blob;
    binary_archive<false> ba(ss);
    bool r = ::serialization::serialize(ba, tx);
    CHECK_AND_ASSERT_MES(r, false, "Failed to parse transaction from blob");
    return true;
  }
  //---------------------------------------------------------------
  bool parse_and_validate_tx_from_blob(const blobdata& tx_blob, transaction& tx, crypto::hash& tx_hash)
  {
    std::stringstream ss;
    ss << tx_blob;
    binary_archive<false> ba(ss);
    bool r = ::serialization::serialize(ba, tx);
    CHECK_AND_ASSERT_MES(r, false, "Failed to parse transaction from blob");
    //TODO: validate tx

    try
    {
      get_transaction_prefix_hash(tx, tx_hash);
    }
    catch(const std::exception& e)
    {
      LOG_ERROR("Failed to calculate transaction id, parsed transaction does not serialize back: " << e.what());
      return false;
    }
    return true;
  }
  //---------------------------------------------------------------
  crypto::hash get_transaction_hash(const transaction& t)
  {
    return get_transaction_prefix_hash(t);
  }
  //---------------------------------------------------------------
  bool get_transaction_hash(const transaction& t, crypto::hash& res)
  {
    uint64_t blob_size = 0;
    return get_object_hash(static_cast<const transaction_prefix&>(t), res, blob_size);
  }
  //---------------------------------------------------------------
  bool get_transaction_hash(const transaction& t, crypto::hash& res, uint64_t& blob_size)
  {
    blob_size = 0;
    bool r = get_object_hash(static_cast<const transaction_prefix&>(t), res, blob_size);
    if (t.hardfork_id < ZANO_HARDFORK_06)
    {
      blob_size = get_object_blobsize_legacy(t, blob_size);
    }
    else
    {
      blob_size = get_object_blobsize(t);
    }
    return r;
  }
  //---------------------------------------------------------------
  size_t get_object_blobsize(const transaction& t)
  {
    if (t.hardfork_id < ZANO_HARDFORK_06)
    {
      size_t tx_blob_size = get_object_blobsize(static_cast<const transaction_prefix&>(t));
      return get_object_blobsize_legacy(t, tx_blob_size);
    }
    blobdata b = t_serializable_object_to_blob(t);
    return b.size();
  }
  //---------------------------------------------------------------
  size_t get_tx_real_blobsize(const transaction& t)
  {
    blobdata b = t_serializable_object_to_blob(t);
    return b.size();
  }
  //---------------------------------------------------------------
  size_t get_objects_blobsize(const std::list<transaction>& ls)
  {
    size_t total = 0;
    for (const auto& tx : ls)
    {
      total += get_object_blobsize(tx);
    }
    return total;
  }
  //---------------------------------------------------------------
  inline size_t get_input_expected_signature_size_local(const txin_v& tx_in, bool last_input_in_separately_signed_tx)
  {
    struct txin_signature_size_visitor : public boost::static_visitor<size_t>
    {
      txin_signature_size_visitor(size_t add) : a(add) {}
      size_t a;
      size_t operator()(const txin_gen& /*txin*/) const   { return 0; }
      size_t operator()(const txin_to_key& txin) const    { return tools::get_varint_packed_size(txin.key_offsets.size() + a) + sizeof(crypto::signature) * (txin.key_offsets.size() + a); }
      size_t operator()(const txin_multisig& txin) const  { return tools::get_varint_packed_size(txin.sigs_count + a) + sizeof(crypto::signature) * (txin.sigs_count + a); }
      size_t operator()(const txin_gateway& txin) const   { return 68; }
      size_t operator()(const txin_zc_input& txin) const  { return 96 + tools::get_varint_packed_size(txin.key_offsets.size()) + txin.key_offsets.size() * 32; }
    };

    return boost::apply_visitor(txin_signature_size_visitor(last_input_in_separately_signed_tx ? 1 : 0), tx_in);
  }
  //---------------------------------------------------------------
  size_t get_object_blobsize_legacy(const transaction& t, uint64_t prefix_blob_size)
  {
    CHECK_AND_ASSERT_THROW_MES(t.hardfork_id < ZANO_HARDFORK_06, "get_object_blobsize_legacy is not expected to be called for HF6+ txs");


    size_t tx_blob_size = prefix_blob_size;

    if (is_coinbase(t))
    {
      if (is_pos_miner_tx(t) && t.version > TRANSACTION_VERSION_PRE_HF4)
      {
        // Zarcanum
        return tx_blob_size;
      }
      return tx_blob_size;
    }

    // for purged tx, with empty signatures and attachments, this function should return the blob size
    // which the tx would have if the signatures and attachments were correctly filled with actual data

    // 1. signatures
    bool separately_signed_tx = get_tx_flags(t) & TX_FLAG_SIGNATURE_MODE_SEPARATE;

    tx_blob_size += tools::get_varint_packed_size(t.vin.size()); // size of transaction::signatures (equals to total inputs count)
    if (t.version > TRANSACTION_VERSION_PRE_HF4)
      tx_blob_size += t.vin.size(); // for HF4 txs 'signatures' is a verctor of variants, so it's +1 byte per signature (assuming sigs count equals to inputs count) 

    for (size_t i = 0; i != t.vin.size(); i++)
    {
      size_t sig_size = get_input_expected_signature_size_local(t.vin[i], separately_signed_tx && i == t.vin.size() - 1);
      tx_blob_size += sig_size;
    }

    // 2. attachments (try to find extra_attachment_info in tx prefix and count it in if succeed)
    extra_attachment_info eai = AUTO_VAL_INIT(eai);
    bool got_eai = false;
    if (separately_signed_tx && !t.vin.empty())
    {
      // for separately-signed tx, try to obtain extra_attachment_info from the last input's etc_details
      const std::vector<txin_etc_details_v>* p_etc_details = get_input_etc_details(t.vin.back());
      got_eai = p_etc_details != nullptr && get_type_in_variant_container(*p_etc_details, eai);
    }
    if (!got_eai)
      got_eai = get_type_in_variant_container(t.extra, eai); // then from the extra

    if (got_eai)
      tx_blob_size += eai.sz; // sz is a size of whole serialized attachment blob, including attachments vector size
    else
      tx_blob_size += tools::get_varint_packed_size(static_cast<size_t>(0)); // no extra_attachment_info found - just add zero vector's size, 'cause it's serialized anyway

    return tx_blob_size;
  }
  //---------------------------------------------------------------
  blobdata tx_to_blob(const transaction& tx)
  {
    return t_serializable_object_to_blob(tx);
  }
  //---------------------------------------------------------------
  bool tx_to_blob(const transaction& tx, blobdata& b_blob)
  {
    return t_serializable_object_to_blob(tx, b_blob);
  }
  //---------------------------------------------------------------
  bool read_keyimages_from_tx(const transaction& tx, std::list<crypto::key_image>& kil)
  {
    std::unordered_set<crypto::key_image> ki;
    for(const auto& in : tx.vin)
    {
      if (in.type() == typeid(txin_to_key) || in.type() == typeid(txin_zc_input))
      {
         
        if (!ki.insert(get_key_image_from_txin_v(in)).second)
          return false;
      }
    }
    return true;
  }
  //---------------------------------------------------------------
  bool validate_inputs_sorting(const transaction& tx)
  {
    if (get_tx_flags(tx) & TX_FLAG_SIGNATURE_MODE_SEPARATE)
      return true;


    size_t i = 0;
    for(; i+1 < tx.vin.size(); i++)
    {
      //same less_txin_v() function should be used for sorting inputs during transacction creation
      if (less_txin_v(tx.vin[i+1], tx.vin[i]))
      {
        return false;
      }
    }
    return true;
  }
  //---------------------------------------------------------------
  bool is_asset_emitting_transaction(const transaction& tx, asset_descriptor_operation* p_ado /* = nullptr */)
  {
    if (tx.version <= TRANSACTION_VERSION_PRE_HF4)
      return false;

    asset_descriptor_operation local_ado{};
    if (p_ado == nullptr)
      p_ado = &local_ado;

    if (!get_type_in_variant_container(tx.extra, *p_ado))
      return false;
    
    if (p_ado->operation_type == ASSET_DESCRIPTOR_OPERATION_REGISTER || p_ado->operation_type == ASSET_DESCRIPTOR_OPERATION_EMIT)
      return true;

    return false;
  }
  //---------------------------------------------------------------
  // Prepapres vector of output_entry to be used in key_offsets in a transaction input:
  // 1) sort all entries by gindex (while moving all ref_by_id to the end, keeping they relative order)
  // 2) convert absolute global indices to relative key_offsets 
  std::vector<tx_source_entry::output_entry> prepare_outputs_entries_for_key_offsets(const std::vector<tx_source_entry::output_entry>& outputs, size_t old_real_index, size_t& new_real_index) noexcept
  {
    TRY_ENTRY()

    std::vector<tx_source_entry::output_entry> result = outputs;
    if (outputs.size() < 2)
    {
      new_real_index = old_real_index;
      return result;
    }

    std::sort(result.begin(), result.end(), [](const tx_source_entry::output_entry& lhs, const tx_source_entry::output_entry& rhs)
    {
      if (lhs.out_reference.type() == typeid(uint64_t))
      {
        if (rhs.out_reference.type() == typeid(uint64_t))
          return boost::get<uint64_t>(lhs.out_reference) < boost::get<uint64_t>(rhs.out_reference);
        if (rhs.out_reference.type() == typeid(ref_by_id))
          return true;
        CHECK_AND_ASSERT_THROW_MES(false, "unexpected type in out_reference 1: " << rhs.out_reference.type().name());
      }
      else if (lhs.out_reference.type() == typeid(ref_by_id))
      {
        if (rhs.out_reference.type() == typeid(uint64_t))
          return false;
        if (rhs.out_reference.type() == typeid(ref_by_id))
          return false; // don't change the order of ref_by_id elements
        CHECK_AND_ASSERT_THROW_MES(false, "unexpected type in out_reference 2: " << rhs.out_reference.type().name());
      }
      return false;
    });

    // restore index of the selected element, if needed
    if (old_real_index != SIZE_MAX)
    {
      CHECK_AND_ASSERT_THROW_MES(old_real_index < outputs.size(), "old_real_index is OOB");
      auto it = std::find(result.begin(), result.end(), outputs[old_real_index]);
      CHECK_AND_ASSERT_THROW_MES(it != result.end(), "internal error: cannot find old_real_index");
      new_real_index = it - result.begin();
    }

    // find the last uint64_t entry - skip ref_by_id entries goint from the end to the beginnning
    size_t i = result.size() - 1;
    while (i != 0 && result[i].out_reference.type() == typeid(ref_by_id))
      --i;

    for (; i != 0; i--)
    {
      boost::get<uint64_t>(result[i].out_reference) -= boost::get<uint64_t>(result[i - 1].out_reference);
    }

    return result;

    CATCH_ENTRY2(std::vector<tx_source_entry::output_entry>{});
  }
  //---------------------------------------------------------------
  bool validate_tx_details_against_tx_generation_context(const transaction& tx, const tx_generation_context& tgc)
  {
    CHECK_AND_ASSERT_MES(tx.version >= TRANSACTION_VERSION_POST_HF4, false, "validate_tx_details_against_tx_generation_context should never be called for pre-HF4 txs");

    //
    // outputs
    // (all outputs are ZC outputs, because we require tx.version to be post-HF4)
    size_t tx_outs_count = tx.vout.size();
    CHECK_AND_ASSERT_EQ(tgc.asset_ids.size(),               tx_outs_count);
    CHECK_AND_ASSERT_EQ(tgc.blinded_asset_ids.size(),       tx_outs_count);
    CHECK_AND_ASSERT_EQ(tgc.amount_commitments.size(),      tx_outs_count);
    CHECK_AND_ASSERT_EQ(tgc.asset_id_blinding_masks.size(), tx_outs_count);
    CHECK_AND_ASSERT_EQ(tgc.amounts.size(),                 tx_outs_count);
    CHECK_AND_ASSERT_EQ(tgc.amount_blinding_masks.size(),   tx_outs_count);

    crypto::point_t amount_commitments_sum = crypto::c_point_0;
    crypto::scalar_t amount_blinding_masks_sum{};
    crypto::scalar_t asset_id_blinding_mask_x_amount_sum{};
    for(size_t i = 0; i < tx_outs_count; ++i)
    {
      crypto::point_t calculated_T = tgc.asset_ids[i] + tgc.asset_id_blinding_masks[i] * crypto::c_point_X;
      CHECK_AND_ASSERT_MES(calculated_T.is_in_main_subgroup(), false, "calculated_T isn't in the main subgroup");
      CHECK_AND_ASSERT_EQ(tgc.blinded_asset_ids[i], calculated_T);

      crypto::point_t calculated_A = tgc.amounts[i] * calculated_T + tgc.amount_blinding_masks[i] * crypto::c_point_G;
      CHECK_AND_ASSERT_MES(calculated_A.is_in_main_subgroup(), false, "calculated_A isn't in the main subgroup");
      CHECK_AND_ASSERT_EQ(tgc.amount_commitments[i], calculated_A);
      
      const tx_out_zarcanum& tx_out_zc = boost::get<tx_out_zarcanum>(tx.vout[i]);
      crypto::point_t tx_T = crypto::point_t(tx_out_zc.blinded_asset_id).modify_mul8();
      CHECK_AND_ASSERT_EQ(tgc.blinded_asset_ids[i], tx_T);
      crypto::point_t tx_A = crypto::point_t(tx_out_zc.amount_commitment).modify_mul8();
      CHECK_AND_ASSERT_EQ(tgc.amount_commitments[i], tx_A);
      amount_commitments_sum += calculated_A;
      amount_blinding_masks_sum += tgc.amount_blinding_masks[i];
      asset_id_blinding_mask_x_amount_sum += tgc.asset_id_blinding_masks[i] * tgc.amounts[i];
    }
    CHECK_AND_ASSERT_EQ(tgc.amount_commitments_sum,               amount_commitments_sum);
    CHECK_AND_ASSERT_EQ(tgc.amount_blinding_masks_sum,            amount_blinding_masks_sum);
    CHECK_AND_ASSERT_EQ(tgc.asset_id_blinding_mask_x_amount_sum,  asset_id_blinding_mask_x_amount_sum);

    //
    // inputs
    //

    size_t tx_inputs_count = tx.vin.size();
    size_t tx_zc_inputs_count = count_type_in_variant_container<txin_zc_input>(tx.vin);
    size_t tx_bare_inputs_count = count_type_in_variant_container<txin_to_key>(tx.vin);
    CHECK_AND_ASSERT_EQ(tx_inputs_count, tx_zc_inputs_count + tx_bare_inputs_count);
    CHECK_AND_ASSERT_EQ(tx.signatures.size(), tx.vin.size()); // can do this because we shouldn't face additional signature so far

    CHECK_AND_ASSERT_EQ(tgc.pseudo_outs_blinded_asset_ids.size(),             tx_zc_inputs_count);
    CHECK_AND_ASSERT_EQ(tgc.pseudo_outs_plus_real_out_blinding_masks.size(),  tx_zc_inputs_count);
    CHECK_AND_ASSERT_EQ(tgc.real_zc_ins_asset_ids.size(),                     tx_zc_inputs_count);
    CHECK_AND_ASSERT_EQ(tgc.zc_input_amounts.size(),                          tx_zc_inputs_count);

    crypto::point_t pseudo_out_amount_commitments_sum = crypto::c_point_0;

    for(size_t input_index = 0, zc_input_index = 0; input_index < tx.vin.size(); ++input_index)
    {
      const txin_v& in_v = tx.vin[input_index];
      if (in_v.type() == typeid(txin_zc_input))
      {
        CHECK_AND_ASSERT_EQ(tx.signatures[input_index].type(), typeid(ZC_sig));
        const ZC_sig& sig = boost::get<ZC_sig>(tx.signatures[input_index]);

        crypto::point_t sig_pseudo_out_amount_commitment = crypto::point_t(sig.pseudo_out_amount_commitment).modify_mul8();
        crypto::point_t sig_pseudo_out_blinded_asset_id = crypto::point_t(sig.pseudo_out_blinded_asset_id).modify_mul8();

        crypto::point_t pseudo_out_blinded_asset_id_calculated = tgc.real_zc_ins_asset_ids[zc_input_index] + tgc.pseudo_outs_plus_real_out_blinding_masks[zc_input_index] * crypto::c_point_X; // T^P = H_i + r_pi*X + r'_i*X
        CHECK_AND_ASSERT_EQ(sig_pseudo_out_blinded_asset_id, pseudo_out_blinded_asset_id_calculated);
        CHECK_AND_ASSERT_EQ(tgc.pseudo_outs_blinded_asset_ids[zc_input_index], pseudo_out_blinded_asset_id_calculated);
        CHECK_AND_ASSERT_MES(pseudo_out_blinded_asset_id_calculated.is_in_main_subgroup(), false, "pseudo_out_blinded_asset_id_calculated isn't in the main subgroup");
        // cannot be verified:
        // tgc.zc_input_amounts[zc_input_index];                        // ZC only input amounts

        pseudo_out_amount_commitments_sum += sig_pseudo_out_amount_commitment;
        ++zc_input_index;
      }
      else if (in_v.type() == typeid(txin_to_key))
      {
        // do nothing
      }
      else
      {
        // should never get here
        CHECK_AND_ASSERT_MES(false, false, "internal error, unexpected type: " << in_v.type().name());
      }
    }

    // tx secret and public keys
    CHECK_AND_ASSERT_MES(tgc.tx_pub_key_p.is_in_main_subgroup(), false, "tgc.tx_pub_key_p isn't in the main subgroup");
    CHECK_AND_ASSERT_EQ(tgc.tx_pub_key_p.to_public_key(), tgc.tx_key.pub);
    CHECK_AND_ASSERT_EQ(crypto::scalar_t(tgc.tx_key.sec) * crypto::c_point_G, tgc.tx_pub_key_p);

    // no ongoing asset operation
    CHECK_AND_ASSERT_EQ(tgc.ao_asset_id, currency::null_pkey);
    CHECK_AND_ASSERT_EQ(tgc.ao_asset_id_pt, crypto::c_point_0);
    CHECK_AND_ASSERT_EQ(tgc.ao_amount_commitment, crypto::c_point_0);
    CHECK_AND_ASSERT_EQ(tgc.ao_amount_blinding_mask, crypto::c_scalar_0);

    // cannot be verified:
    // tgc.pseudo_out_amount_blinding_masks_sum
    // tgc.real_in_asset_id_blinding_mask_x_amount_sum

    return true;
  }

  //----------------------------------------------------------------------------------------------------
  std::string transform_tx_to_str(const currency::transaction& tx)
  {
    return currency::obj_to_json_str(tx);
  }
  //----------------------------------------------------------------------------------------------------
  transaction transform_str_to_tx(const std::string& tx_str)
  {
    CHECK_AND_ASSERT_THROW_MES(false, "transform_str_to_tx shoruld never be called");
    return transaction();
  }


  tx_destination_entry::tx_destination_entry(uint64_t a, const std::list<account_public_address>& addr_)
    : amount(a)
    , minimum_sigs(addr_.size()) 
  {
    for(const auto& ad: addr_)
      addr.push_back(ad);
  }
  tx_destination_entry::tx_destination_entry(uint64_t a, const std::list<account_public_address>& addr_, const crypto::public_key& aid)
    : amount(a)
    , minimum_sigs(addr_.size())
    , asset_id(aid) 
  {
    for (const auto& ad : addr_)
      addr.push_back(ad);
  }
  //---------------------------------------------------------------------------------
  bool check_single_tx_range_proofs(const transaction& tx, const crypto::hash& tx_id)
  {
    std::vector<zc_outs_range_proofs_with_commitments> range_proofs_agregated;

    CHECK_AND_ASSERT_MES(collect_rangeproofs_data_from_tx(tx, tx_id, range_proofs_agregated), false, "tx " << tx_id << ": collect_rangeproofs_data_from_tx failed");

    CHECK_AND_ASSERT_MES(verify_multiple_zc_outs_range_proofs(range_proofs_agregated), false, "tx " << tx_id << " has invalid range proofs");

    return true;
  }
  //---------------------------------------------------------------------------------
  bool get_transaction_full_hash_without_witness(const transaction& tx, crypto::hash& h)
  {
    transaction tx_local = tx;
    tx_local.proofs_witness.clear();

    std::stringstream ss;
    static_assert(sizeof(CRYPTO_HDS_TX_PROOFS_WITNESS) == 32, "hash domain separation tag must be 32 bytes long (31 chars + \\0)");
    ss.write(CRYPTO_HDS_TX_PROOFS_WITNESS, sizeof(CRYPTO_HDS_TX_PROOFS_WITNESS));

    if (!t_serializable_object_to_stream(tx_local, ss))
      return false;
    
    h = currency::get_blob_hash(ss.str());
    return true;
  }
  //---------------------------------------------------------------------------------
  bool generate_transacion_proofs_witness(transaction& tx, const tx_generation_context& ctx)
  {
    return generate_transacion_proofs_witness(tx, ctx.tx_key.sec, ctx.tx_key.pub);
  }
  //---------------------------------------------------------------------------------
  bool generate_transacion_proofs_witness(transaction& tx, const crypto::secret_key& tx_secret_key, const crypto::public_key& tx_public_key)
  {
    if(tx.hardfork_id < ZANO_HARDFORK_08)
    {
      // skip earlier transactions, as they don't have proofs_witness field
      return true;
    }

    crypto::hash h { };
    if(!get_transaction_full_hash_without_witness(tx, h))
    {
      LOG_ERROR("Failed to get transaction full hash without witness");
      return false;
    }

    tx.proofs_witness.resize(1);
    bool r = false;
    if (tx_public_key != currency::null_pkey)
      r = crypto::generate_schnorr_sig(h, tx_public_key, tx_secret_key, tx.proofs_witness.back());
    else
      r = crypto::generate_schnorr_sig(h, tx_secret_key, tx.proofs_witness.back());
    
    if (!r)
    {
      LOG_ERROR("Failed to generate schnorr signature for proofs witness");
      return false;
    }

    return true;
  }
  //---------------------------------------------------------------------------------
  bool verify_transacion_proofs_witness(const transaction& tx)
  {
    if(tx.hardfork_id < ZANO_HARDFORK_08)
    {
      // skip earlier transactions, as they don't have proofs_witness field
      return true;
    }
    crypto::hash h { };
    if(!get_transaction_full_hash_without_witness(tx, h))
    {
      LOG_ERROR("Failed to get transaction full hash without witness");
      return false;
    }

    if (tx.proofs_witness.size() != 1)
    {
      LOG_ERROR("[verify_transacion_proofs_witness]: proofs_witness size it wrong: " << tx.proofs_witness.size());
      return false;
    }
    crypto::public_key tx_pub_key = get_tx_pub_key_from_extra(tx);
    crypto::point_t tx_pub_key_pt = crypto::c_point_0;
    if(!tx_pub_key_pt.from_public_key(tx_pub_key) || tx_pub_key_pt.is_zero() || !tx_pub_key_pt.is_in_main_subgroup())
      return false;

    if(!crypto::verify_schnorr_sig(h, tx_pub_key, tx.proofs_witness[0]))
    {
      LOG_ERROR("[verify_transacion_proofs_witness] Failed to verify sig");
      return false;
    }

    return true;
  }
  //---------------------------------------------------------------
  bool get_transaction_raw_hash(const transaction& tx, crypto::hash& h)
  {
    // Hash of the tx exactly as it is serialized: prefix, attachment, signatures, proofs and, since HF8, proofs_witness.
    // The tx id (get_transaction_hash) covers the prefix only, so copies of one tx that differ in anything else
    // have the same id and different raw hashes.
    // It is always calculated from the object, never from a received blob: the same object gives the same value
    // when the tx enters the pool and when it is taken back from a block.

    h = null_hash;
    blobdata blob;
    if(!tx_to_blob(tx, blob))
    {
      LOG_ERROR("[get_transaction_raw_hash]: failed to serialize tx " << get_transaction_hash(tx));
      return false;
    }
    get_blob_hash(blob, h);
    return true;
  }

} // namespace currency
