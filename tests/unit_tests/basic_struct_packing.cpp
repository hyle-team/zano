// Copyright (c) 2022-2024 Zano Project
// Copyright (c) 2012-2014 The Boolberry developers
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "gtest/gtest.h"

#include <cstdint>
#include <vector>

#include "currency_core/currency_format_utils.h"
#include "common/boost_serialization_helper.h"
#include "currency_core/currency_boost_serialization.h"
#include "currency_core/difficulty.h"
#include "common/difficulty_boost_serialization.h"

using namespace currency;

TEST(block_pack_unpack, basic_struct_packing)
{
  currency::block b = AUTO_VAL_INIT(b);
  currency::generate_genesis_block(b);
  currency::blobdata blob = ::t_serializable_object_to_blob(b);
  currency::block b_loaded = AUTO_VAL_INIT(b_loaded);
  currency::parse_and_validate_block_from_blob(blob, b_loaded);
  crypto::hash original_id = get_block_hash(b);
  crypto::hash loaded_id = get_block_hash(b_loaded);
  ASSERT_EQ(original_id, loaded_id);

  std::stringstream ss;
  boost::archive::binary_oarchive a(ss);
  a << b;
  currency::block b_loaded_from_boost = AUTO_VAL_INIT(b_loaded_from_boost);
  boost::archive::binary_iarchive a2(ss);
  a2 >> b_loaded_from_boost;
  crypto::hash loaded_boost_id = get_block_hash(b_loaded_from_boost);
  ASSERT_EQ(original_id, loaded_boost_id);

  currency::transaction tx = AUTO_VAL_INIT(tx);
  currency::tx_service_attachment att;
  att.service_id = "N";
  att.instruction = "ADD";
  att.body = "sdsdsdsd";
  tx.attachment.push_back(att);
}

TEST(boost_multiprecision_serizlization, basic_struct_packing)
{
  std::vector<currency::wide_difficulty_type> v_origial;
  for(int i = 0; i != 1; i++)
  {
    v_origial.push_back(currency::wide_difficulty_type("117868131154734361989189100"));
    if(v_origial.size() > 1)
      v_origial.back() *= v_origial[v_origial.size()-2];
  }
   

  std::stringstream ss;
  boost::archive::binary_oarchive a(ss);
  a << v_origial;

  std::vector<currency::wide_difficulty_type> v_unserialized;

  boost::archive::binary_iarchive a2(ss);
  a2 >> v_unserialized;

  if(v_origial != v_unserialized)
  {
    ASSERT_EQ(v_origial, v_unserialized);
  }
  ASSERT_EQ(v_origial, v_unserialized);
}

////////////////////////////////////////////////////////////////////////////////

TEST(tx_signatures_packing, 1)
{
  std::vector<signature_v> sigs;

  sigs.clear();
  ASSERT_EQ(1, get_object_blobsize(sigs));

  //
  // Notation:
  //  v(x)  =  tools::get_varint_packed_size(x)
  //

  {
    // empty NLSAG
    // v(1) + (1 + v(0) + 0 * 2 * 32) = 3                                                    
    sigs.clear();
    sigs.emplace_back(std::move(NLSAG_sig()));
    ASSERT_EQ(3, t_serializable_object_to_blob(sigs).size());
    ASSERT_EQ(3, get_object_blobsize(sigs));
  }

  {
    // 128 empty NLSAGs
    // v(128) + 128 * (1 + v(0) + 0 * 2 * 32) = 258
    sigs.clear();
    for(size_t i = 0; i < 128; ++i)
      sigs.emplace_back(std::move(NLSAG_sig()));
    ASSERT_EQ(258, t_serializable_object_to_blob(sigs).size());
    ASSERT_EQ(258, get_object_blobsize(sigs));
  }

  {
    // 128 10-ring NLSAGs
    // v(128) + 128 * (1 + v(10) + 10 * 2 * 32) = 82178
    sigs.clear();
    NLSAG_sig nlsag{};
    nlsag.s.resize(10);
    for(size_t i = 0; i < 128; ++i)
      sigs.push_back(nlsag);
    ASSERT_EQ(82178, t_serializable_object_to_blob(sigs).size());
    ASSERT_EQ(82178, get_object_blobsize(sigs));
  }

  // the following tests cases should be redone, do we really need them? -- sowle
  // TODO @#@#

  {
    // empty ZC_sig
    // v(1) + 1 * (1 + 32 + 32 + (1 + 32 + v(0)+0*2*32 + 32 + 32)) = 164
    sigs.clear();
    sigs.emplace_back(std::move(ZC_sig()));
    ASSERT_EQ(164, t_serializable_object_to_blob(sigs).size());
    ASSERT_EQ(164, get_object_blobsize(sigs));
  }

  {
    // 128 empty ZC_sigs
    // v(128) + 128 * (1 + 32 + 32 + (1 + 32 + v(0)+0*2*32 + 32 + 32)) = 20866
    sigs.clear();
    for(size_t i = 0; i < 128; ++i)
      sigs.emplace_back(std::move(ZC_sig()));
    ASSERT_EQ(20866, t_serializable_object_to_blob(sigs).size());
    ASSERT_EQ(20866, get_object_blobsize(sigs));
  }

  {
    // 128 10-ring ZC_sigs
    // v(128) + 128 * (1 + 32 + 32 + (1 + 32 + v(10)+10*2*32 + 32 + 32)) = 102786
    ZC_sig zc{};
    zc.clsags_ggx.r_x.resize(10);
    zc.clsags_ggx.r_g.resize(10);
    sigs.clear();
    for(size_t i = 0; i < 128; ++i)
      sigs.emplace_back(zc);
    ASSERT_EQ(102786, t_serializable_object_to_blob(sigs).size());
    ASSERT_EQ(102786, get_object_blobsize(sigs));
  }

  //
  // GW
  //

  auto make_gw_sig = [](const gateway_owner_signature_v& sig, size_t items_count) {
    gateway_sig gws{};
    for(size_t i = 0; i < items_count; ++i)
    {
      gateway_owner_multisig_item msi{};
      msi.pk_index = static_cast<uint8_t>(i);
      msi.sig = sig;
      gws.multisig.push_back(msi);
    }
    return gws;
  };

  {
    // 1 gateway_sig / empty multisig
    // v(1) + 1 * (1 + v(0) + v(0)) = 4
    sigs.clear();
    sigs.push_back(make_gw_sig(crypto::generic_schnorr_sig_s{}, 0));

    ASSERT_EQ(4, t_serializable_object_to_blob(sigs).size());
    ASSERT_EQ(4, get_object_blobsize(sigs));
  }

  {
    // 1 gateway_sig / 1 generic_schnorr_sig_s
    // v(1) + 1 * (1 + v(0) + v(1) + 1 * (v(0) + 1 + 1 + (32 + 32))) = 71
    sigs.clear();
    sigs.push_back(make_gw_sig(crypto::generic_schnorr_sig_s{}, 1));

    ASSERT_EQ(71, t_serializable_object_to_blob(sigs).size());
    ASSERT_EQ(71, get_object_blobsize(sigs));
  }

  {
    // 128 gateway_sig / 1 generic_schnorr_sig_s
    // v(128) + 128 * (1 + v(0) + v(1) + 1 * (v(0) + 1 + 1 + (32 + 32))) = 8962
    sigs.clear();
    for(size_t i = 0; i < 128; ++i)
      sigs.push_back(make_gw_sig(crypto::generic_schnorr_sig_s{}, 1));

    ASSERT_EQ(8962, t_serializable_object_to_blob(sigs).size());
    ASSERT_EQ(8962, get_object_blobsize(sigs));
  }

  {
    // 1 gateway_sig / 3 generic_schnorr_sig_s
    // v(1) + 1 * (1 + v(0) + v(3) + 3 * (v(0) + 1 + 1 + (32 + 32))) = 205
    sigs.clear();
    sigs.push_back(make_gw_sig(crypto::generic_schnorr_sig_s{}, 3));

    ASSERT_EQ(205, t_serializable_object_to_blob(sigs).size());
    ASSERT_EQ(205, get_object_blobsize(sigs));
  }

  {
    // 1 gateway_sig / 1 eth_signature
    // v(1) + 1 * (1 + v(0) + v(1) + 1 * (v(0) + 1 + 1 + (32 + 32))) = 71
    sigs.clear();
    sigs.push_back(make_gw_sig(crypto::eth_signature{}, 1));

    ASSERT_EQ(71, t_serializable_object_to_blob(sigs).size());
    ASSERT_EQ(71, get_object_blobsize(sigs));
  }

  {
    // 128 gateway_sig / 1 eth_signature
    // v(128) + 128 * (1 + v(0) + v(1) + 1 * (v(0) + 1 + 1 + (32 + 32))) = 8962
    sigs.clear();
    for(size_t i = 0; i < 128; ++i)
      sigs.push_back(make_gw_sig(crypto::eth_signature{}, 1));

    ASSERT_EQ(8962, t_serializable_object_to_blob(sigs).size());
    ASSERT_EQ(8962, get_object_blobsize(sigs));
  }

  {
    // 1 gateway_sig / 1 eddsa_signature
    // v(1) + 1 * (1 + v(0) + v(1) + 1 * (v(0) + 1 + 1 + (32 + 32))) = 71
    sigs.clear();
    sigs.push_back(make_gw_sig(crypto::eddsa_signature{}, 1));

    ASSERT_EQ(71, t_serializable_object_to_blob(sigs).size());
    ASSERT_EQ(71, get_object_blobsize(sigs));
  }

  {
    // 128 gateway_sig / 1 eddsa_signature
    // v(128) + 128 * (1 + v(0) + v(1) + 1 * (v(0) + 1 + 1 + (32 + 32))) = 8962
    sigs.clear();
    for(size_t i = 0; i < 128; ++i)
      sigs.push_back(make_gw_sig(crypto::eddsa_signature{}, 1));

    ASSERT_EQ(8962, t_serializable_object_to_blob(sigs).size());
    ASSERT_EQ(8962, get_object_blobsize(sigs));
  }

  {
    // 1 gateway_sig / 1 slh_dsa_signature
    // v(1) + 1 * (1 + v(0) + v(1) + 1 * (v(0) + 1 + 1 + 7856)) = 7863
    sigs.clear();
    sigs.push_back(make_gw_sig(crypto::slh_dsa_signature{}, 1));

    ASSERT_EQ(7863, t_serializable_object_to_blob(sigs).size());
    ASSERT_EQ(7863, get_object_blobsize(sigs));
  }

}
