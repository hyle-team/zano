// Copyright (c) 2026 Zano Project
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "gtest/gtest.h"
#include "currency_core/currency_format_utils.h"
#include "currency_core/currency_format_utils_transactions.h"

using namespace currency;

namespace
{
  const size_t GW_META_INFO_MAX = 4000; // mirrors GATEWAY_ADDRESS_META_INFO_MAX_SIZE

  struct test_owners
  {
    keypair schnorr;
    crypto::eth_secret_key eth_sec{};
    crypto::eth_public_key eth_pub{};
    crypto::slh_dsa_secret_key slh_sec{};
    crypto::slh_dsa_public_key slh_pub{};
  };

  const test_owners& get_test_owners()
  {
    static const test_owners owners = [] {
      test_owners o{};
      o.schnorr = keypair::generate();
      EXPECT_TRUE(crypto::generate_eth_key_pair(o.eth_sec, o.eth_pub));
      EXPECT_TRUE(crypto::generate_slh_dsa_keypair(o.slh_sec, o.slh_pub));
      return o;
    }();
    return owners;
  }

  // #0 Schnorr, #1 ETH, #2 SLH-DSA
  gateway_address_descriptor_base make_2_of_3_descriptor()
  {
    const test_owners& o = get_test_owners();
    gateway_address_descriptor_base gadb{};
    gadb.owner_keys = { o.schnorr.pub, o.eth_pub, o.slh_pub };
    gadb.minimum_sigs = 2;
    return gadb;
  }

  const crypto::hash& get_test_message()
  {
    static const std::string m_str = "gw multisig test message";
    static const crypto::hash m = crypto::cn_fast_hash(m_str.data(), m_str.size());
    return m;
  }

  gateway_owner_multisig_item make_schnorr_item(uint8_t pk_index, const crypto::secret_key& sk, const crypto::hash& m = get_test_message())
  {
    crypto::generic_schnorr_sig_s sig{};
    EXPECT_TRUE(crypto::generate_schnorr_sig(m, sk, sig));
    gateway_owner_multisig_item msi{};
    msi.pk_index = pk_index;
    msi.sig = sig;
    return msi;
  }

  gateway_owner_multisig_item make_eth_item(uint8_t pk_index)
  {
    crypto::eth_signature sig{};
    EXPECT_TRUE(crypto::generate_eth_signature(get_test_message(), get_test_owners().eth_sec, sig));
    gateway_owner_multisig_item msi{};
    msi.pk_index = pk_index;
    msi.sig = sig;
    return msi;
  }

  // SLH-DSA signing is slow, the signature of the test message is made once
  gateway_owner_multisig_item make_slh_dsa_item(uint8_t pk_index)
  {
    static const crypto::slh_dsa_signature sig = [] {
      crypto::slh_dsa_signature s{};
      EXPECT_TRUE(crypto::generate_slh_dsa_signature(get_test_message(), get_test_owners().slh_sec, s));
      return s;
    }();
    gateway_owner_multisig_item msi{};
    msi.pk_index = pk_index;
    msi.sig = sig;
    return msi;
  }
  // key bytes don't matter for the size of a tx, only the key types and counts do
  gateway_address_descriptor_base make_descriptor(size_t slh_dsa_keys, size_t schnorr_keys, uint8_t minimum_sigs)
  {
    gateway_address_descriptor_base gadb{};
    for(size_t i = 0; i < slh_dsa_keys; ++i)
    {
      crypto::slh_dsa_public_key pk{};
      crypto::generate_random_bytes(sizeof pk.data, pk.data);
      gadb.owner_keys.push_back(pk);
    }
    for(size_t i = 0; i < schnorr_keys; ++i)
      gadb.owner_keys.push_back(keypair::generate().pub);
    gadb.minimum_sigs = minimum_sigs;
    return gadb;
  }
} // namespace

//
// descriptor rules
//

TEST(gw_multisig, descriptor_valid)
{
  gateway_address_descriptor_base gadb = make_2_of_3_descriptor();
  ASSERT_TRUE(validate_gateway_descriptor_base(gadb));

  gadb.minimum_sigs = 3;
  ASSERT_TRUE(validate_gateway_descriptor_base(gadb));

  gadb.owner_keys = { get_test_owners().slh_pub };
  gadb.minimum_sigs = 1;
  ASSERT_TRUE(validate_gateway_descriptor_base(gadb));
}

TEST(gw_multisig, descriptor_minimum_sigs)
{
  gateway_address_descriptor_base gadb = make_2_of_3_descriptor();
  gadb.minimum_sigs = 0;
  ASSERT_FALSE(validate_gateway_descriptor_base(gadb));

  gadb.minimum_sigs = 4;
  ASSERT_FALSE(validate_gateway_descriptor_base(gadb));
}

TEST(gw_multisig, descriptor_requires_slh_dsa_key)
{
  gateway_address_descriptor_base gadb = make_2_of_3_descriptor();
  gadb.owner_keys.pop_back();
  ASSERT_FALSE(validate_gateway_descriptor_base(gadb));
}

TEST(gw_multisig, descriptor_duplicate_keys)
{
  const test_owners& o = get_test_owners();
  gateway_address_descriptor_base gadb = make_2_of_3_descriptor();
  gadb.owner_keys = { o.schnorr.pub, o.slh_pub, o.schnorr.pub };
  ASSERT_FALSE(validate_gateway_descriptor_base(gadb));

  gadb.owner_keys = { o.eth_pub, o.slh_pub, o.slh_pub };
  ASSERT_FALSE(validate_gateway_descriptor_base(gadb));
}

TEST(gw_multisig, descriptor_owner_keys_count)
{
  gateway_address_descriptor_base gadb{};
  gadb.minimum_sigs = 1;
  gadb.owner_keys.push_back(get_test_owners().slh_pub);
  while (gadb.owner_keys.size() < UINT8_MAX)
    gadb.owner_keys.push_back(keypair::generate().pub);
  ASSERT_TRUE(validate_gateway_descriptor_base(gadb));

  gadb.owner_keys.push_back(keypair::generate().pub);
  ASSERT_FALSE(validate_gateway_descriptor_base(gadb));
}

TEST(gw_multisig, descriptor_meta_info_and_etc)
{
  gateway_address_descriptor_base gadb = make_2_of_3_descriptor();
  gadb.meta_info.assign(GW_META_INFO_MAX, 'x');
  ASSERT_TRUE(validate_gateway_descriptor_base(gadb));

  gadb.meta_info.push_back('x');
  ASSERT_FALSE(validate_gateway_descriptor_base(gadb));

  gadb.meta_info.clear();
  gadb.etc.push_back(dummy{});
  ASSERT_FALSE(validate_gateway_descriptor_base(gadb));
}

//
// signature rules, 2-of-3 descriptor
//

TEST(gw_multisig, verify_k_of_n)
{
  const gateway_address_descriptor_base gadb = make_2_of_3_descriptor();
  const crypto::hash& m = get_test_message();
  const crypto::secret_key& schnorr_sec = get_test_owners().schnorr.sec;

  ASSERT_TRUE(verify_gateway_multisig(m, gadb, { make_schnorr_item(0, schnorr_sec), make_eth_item(1) }));
  ASSERT_TRUE(verify_gateway_multisig(m, gadb, { make_schnorr_item(0, schnorr_sec), make_slh_dsa_item(2) }));
  ASSERT_TRUE(verify_gateway_multisig(m, gadb, { make_eth_item(1), make_slh_dsa_item(2) }));
  ASSERT_TRUE(verify_gateway_multisig(m, gadb, { make_schnorr_item(0, schnorr_sec), make_eth_item(1), make_slh_dsa_item(2) }));
}

TEST(gw_multisig, verify_too_few_sigs)
{
  const gateway_address_descriptor_base gadb = make_2_of_3_descriptor();
  const crypto::hash& m = get_test_message();

  ASSERT_FALSE(verify_gateway_multisig(m, gadb, {}));
  ASSERT_FALSE(verify_gateway_multisig(m, gadb, { make_schnorr_item(0, get_test_owners().schnorr.sec) }));
  ASSERT_FALSE(verify_gateway_multisig(m, gadb, { make_slh_dsa_item(2) }));
}

TEST(gw_multisig, verify_pk_index)
{
  const gateway_address_descriptor_base gadb = make_2_of_3_descriptor();
  const crypto::hash& m = get_test_message();
  const crypto::secret_key& schnorr_sec = get_test_owners().schnorr.sec;

  ASSERT_FALSE(verify_gateway_multisig(m, gadb, { make_eth_item(1), make_schnorr_item(0, schnorr_sec) }));
  ASSERT_FALSE(verify_gateway_multisig(m, gadb, { make_schnorr_item(0, schnorr_sec), make_schnorr_item(0, schnorr_sec) }));
  ASSERT_FALSE(verify_gateway_multisig(m, gadb, { make_schnorr_item(0, schnorr_sec), make_schnorr_item(3, schnorr_sec) }));
}

TEST(gw_multisig, verify_bad_sigs)
{
  const gateway_address_descriptor_base gadb = make_2_of_3_descriptor();
  const crypto::hash& m = get_test_message();
  const crypto::hash other_m = crypto::cn_fast_hash(&m, sizeof m);

  ASSERT_FALSE(verify_gateway_multisig(m, gadb, { make_schnorr_item(0, keypair::generate().sec), make_eth_item(1) }));
  ASSERT_FALSE(verify_gateway_multisig(m, gadb, { make_schnorr_item(0, get_test_owners().schnorr.sec, other_m), make_eth_item(1) }));
  ASSERT_FALSE(verify_gateway_multisig(m, gadb, { make_eth_item(1), make_schnorr_item(2, get_test_owners().schnorr.sec) })); // owner #2 is an SLH-DSA key
}

//
// descriptors whose owners could no longer fit their signatures into a gw tx
//

TEST(gw_multisig, future_limits)
{
  ASSERT_TRUE(validate_gateway_descriptor_future_limits(make_descriptor(12, 1, 13)));
  ASSERT_FALSE(validate_gateway_descriptor_future_limits(make_descriptor(13, 1, 14)));

  // only min(minimum_sigs, SLH-DSA keys) SLH-DSA signatures are counted
  ASSERT_TRUE(validate_gateway_descriptor_future_limits(make_descriptor(13, 0, 12)));

  // small signatures add up too
  ASSERT_FALSE(validate_gateway_descriptor_future_limits(make_descriptor(12, 243, 255)));
}
