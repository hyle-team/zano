// Copyright (c) 2026 Zano Project
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "gtest/gtest.h"
#include "serialization/serialization.h"
#include "common/crypto_serialization.h"
#include "currency_core/currency_basic.h"
#include "currency_core/crypto_config.h"
#include "currency_core/currency_format_utils.h"
#include "common/boost_serialization_helper.h"

namespace currency
{
  // defined in currency_format_utils_transactions.cpp; redeclared here because no header declares it yet
  bool get_transaction_full_hash_without_witness(const transaction& tx, crypto::hash& h);
}

using namespace currency;

namespace
{
  crypto::public_key random_pub_key()
  {
    return (crypto::scalar_t::random() * crypto::c_point_G).to_public_key();
  }

  crypto::generic_schnorr_sig_s random_sig()
  {
    crypto::generic_schnorr_sig_s s{};
    s.c = crypto::scalar_t::random();
    s.y = crypto::scalar_t::random();
    return s;
  }

  // Makes a tx with data in every container that goes to the blob. The tx is not valid for the chain,
  // it only has to serialize. ctx gets the tx key pair, its public key goes to extra.
  void make_tx(transaction& tx, tx_generation_context& ctx, uint8_t hardfork_id = ZANO_HARDFORK_08, uint64_t version = CURRENT_TRANSACTION_VERSION)
  {
    tx = transaction{};
    ctx.set_tx_key(keypair::generate());

    tx.version = version;
    tx.hardfork_id = hardfork_id;

    txin_gen in{};
    in.height = 12345;
    tx.vin.push_back(in);

    tx.extra.push_back(ctx.tx_key.pub);

    tx_out_zarcanum out{};
    out.stealth_address = random_pub_key();
    out.concealing_point = random_pub_key();
    out.amount_commitment = random_pub_key();
    out.blinded_asset_id = random_pub_key();
    out.encrypted_amount = 777;
    tx.vout.push_back(out);

    tx.attachment.push_back(std::string("attachment"));

    gateway_owner_multisig_item msi{};
    msi.sig = random_sig();
    gateway_sig gs{};
    gs.multisig.push_back(msi);
    tx.signatures.push_back(gs);

    zc_balance_proof balance_proof{};
    balance_proof.dss.c  = crypto::scalar_t::random();
    balance_proof.dss.y0 = crypto::scalar_t::random();
    balance_proof.dss.y1 = crypto::scalar_t::random();
    tx.proofs.push_back(balance_proof);
  }

  void set_random_witness(transaction& tx)
  {
    tx.proofs_witness.assign(1, random_sig());
  }

  crypto::hash full_hash_without_witness(const transaction& tx)
  {
    crypto::hash h = null_hash;
    bool r = get_transaction_full_hash_without_witness(tx, h);
    EXPECT_TRUE(r);
    return h;
  }

  typedef std::pair<std::string, std::function<void(transaction&)>> tx_change_t;

  // one change for every part of a tx that the witness has to seal (that is, everything except proofs_witness)
  std::vector<tx_change_t> get_sealed_data_changes()
  {
    return std::vector<tx_change_t>
    {
      { "hardfork_id",        [](transaction& tx) { tx.hardfork_id += 1; } },
      { "vin",                [](transaction& tx) { boost::get<txin_gen>(tx.vin[0]).height += 1; } },
      { "extra, item added",  [](transaction& tx) { tx.extra.push_back(std::string("x")); } },
      { "extra, tx pub key",  [](transaction& tx) { boost::get<crypto::public_key>(tx.extra[0]) = random_pub_key(); } },
      { "vout",               [](transaction& tx) { boost::get<tx_out_zarcanum>(tx.vout[0]).encrypted_amount += 1; } },
      { "attachment",         [](transaction& tx) { boost::get<std::string>(tx.attachment[0]) += "x"; } },
      { "attachment removed", [](transaction& tx) { tx.attachment.clear(); } },
      { "signature",          [](transaction& tx) { boost::get<gateway_sig>(tx.signatures[0]).multisig[0].sig = random_sig(); } },
      { "signature added",    [](transaction& tx) { tx.signatures.push_back(void_sig{}); } },
      { "signature removed",  [](transaction& tx) { tx.signatures.clear(); } },
      { "proof",              [](transaction& tx) { boost::get<zc_balance_proof>(tx.proofs[0]).dss.c = crypto::scalar_t::random(); } },
      { "proof added",        [](transaction& tx) { tx.proofs.push_back(zc_balance_proof{}); } },
      { "proof removed",      [](transaction& tx) { tx.proofs.clear(); } }
    };
  }
} // namespace


//
// the witness is a part of every general-purpose serialization of an HF8+ tx
//

TEST(tx_proofs_witness, binary_blob_includes_witness)
{
  transaction tx{};
  tx_generation_context ctx{};
  make_tx(tx, ctx);

  const blobdata blob_no_witness = t_serializable_object_to_blob(tx);
  ASSERT_FALSE(blob_no_witness.empty());
  ASSERT_EQ(blob_no_witness.back(), '\0'); // empty proofs_witness is the last field: a zero items count

  set_random_witness(tx);
  const blobdata sig_blob = t_serializable_object_to_blob(tx.proofs_witness[0]);
  ASSERT_EQ(sig_blob.size(), 64u);

  const blobdata blob = t_serializable_object_to_blob(tx);
  ASSERT_EQ(blob.size(), blob_no_witness.size() + sig_blob.size());
  const size_t count_pos = blob_no_witness.size() - 1;
  ASSERT_EQ(blob.substr(0, count_pos), blob_no_witness.substr(0, count_pos)); // the rest of the tx is the same
  ASSERT_EQ(blob[count_pos], '\x01');                                         // one witness
  ASSERT_EQ(blob.substr(count_pos + 1), sig_blob);                            // and the signature itself at the very end

  // other ways to get the blob and its size
  ASSERT_EQ(tx_to_blob(tx), blob);
  ASSERT_EQ(get_object_blobsize(tx), blob.size());

  // loading
  transaction tx_loaded{};
  ASSERT_TRUE(t_unserializable_object_from_blob(tx_loaded, blob));
  ASSERT_EQ(tx_loaded.proofs_witness.size(), 1u);
  ASSERT_TRUE(tx_loaded.proofs_witness[0] == tx.proofs_witness[0]);
  ASSERT_EQ(t_serializable_object_to_blob(tx_loaded), blob);

  transaction tx_parsed{};
  ASSERT_TRUE(parse_and_validate_tx_from_blob(blob, tx_parsed));
  ASSERT_EQ(tx_parsed.proofs_witness.size(), 1u);
  ASSERT_TRUE(tx_parsed.proofs_witness[0] == tx.proofs_witness[0]);

  // a blob cut inside the witness is not a tx
  transaction tx_cut{};
  ASSERT_FALSE(t_unserializable_object_from_blob(tx_cut, blob.substr(0, blob.size() - 1)));
}

TEST(tx_proofs_witness, object_hash_includes_witness_tx_id_does_not)
{
  transaction tx{};
  tx_generation_context ctx{};
  make_tx(tx, ctx);

  const crypto::hash id_0 = get_transaction_hash(tx);
  const crypto::hash full_0 = get_object_hash(tx);

  set_random_witness(tx);
  const crypto::hash id_1 = get_transaction_hash(tx);
  const crypto::hash full_1 = get_object_hash(tx);

  set_random_witness(tx);
  const crypto::hash id_2 = get_transaction_hash(tx);
  const crypto::hash full_2 = get_object_hash(tx);

  ASSERT_NE(full_0, full_1);
  ASSERT_NE(full_0, full_2);
  ASSERT_NE(full_1, full_2);

  // tx id is the hash of the prefix, the witness is not in it
  ASSERT_EQ(id_0, id_1);
  ASSERT_EQ(id_0, id_2);
}

TEST(tx_proofs_witness, json_includes_witness)
{
  transaction tx{};
  tx_generation_context ctx{};
  make_tx(tx, ctx);
  set_random_witness(tx);

  const std::string json = obj_to_json_str(tx);
  ASSERT_NE(json.find("proofs_witness"), std::string::npos);
  ASSERT_NE(json.find(epee::string_tools::buff_to_hex_nodelimer(t_serializable_object_to_blob(tx.proofs_witness[0].c))), std::string::npos);
  ASSERT_NE(json.find(epee::string_tools::buff_to_hex_nodelimer(t_serializable_object_to_blob(tx.proofs_witness[0].y))), std::string::npos);
}

TEST(tx_proofs_witness, boost_serialization_includes_witness)
{
  transaction tx{};
  tx_generation_context ctx{};
  make_tx(tx, ctx);
  set_random_witness(tx);

  std::string buff;
  ASSERT_TRUE(tools::serialize_obj_to_buff(tx, buff));

  transaction tx_loaded{};
  ASSERT_TRUE(tools::unserialize_obj_from_buff(tx_loaded, buff));
  ASSERT_EQ(tx_loaded.proofs_witness.size(), 1u);
  ASSERT_TRUE(tx_loaded.proofs_witness[0] == tx.proofs_witness[0]);
  ASSERT_EQ(t_serializable_object_to_blob(tx_loaded), t_serializable_object_to_blob(tx));
}

TEST(tx_proofs_witness, block_blob_includes_miner_tx_witness)
{
  transaction tx{};
  tx_generation_context ctx{};
  make_tx(tx, ctx);

  block b = AUTO_VAL_INIT(b);
  b.major_version = CURRENT_BLOCK_MAJOR_VERSION;
  b.miner_tx = tx;
  b.tx_hashes.push_back(get_transaction_hash(tx));
  const blobdata block_blob_no_witness = block_to_blob(b);

  set_random_witness(b.miner_tx);
  const blobdata block_blob = block_to_blob(b);
  ASSERT_EQ(block_blob.size(), block_blob_no_witness.size() + 64);
  ASSERT_NE(block_blob.find(t_serializable_object_to_blob(b.miner_tx.proofs_witness[0])), std::string::npos);

  block b_loaded = AUTO_VAL_INIT(b_loaded);
  ASSERT_TRUE(parse_and_validate_block_from_blob(block_blob, b_loaded));
  ASSERT_EQ(b_loaded.miner_tx.proofs_witness.size(), 1u);
  ASSERT_TRUE(b_loaded.miner_tx.proofs_witness[0] == b.miner_tx.proofs_witness[0]);
  ASSERT_EQ(b_loaded.tx_hashes, b.tx_hashes);
}


//
// ... and it is not a part of a tx made before HF8
//

TEST(tx_proofs_witness, not_serialized_before_hf8)
{
  transaction tx{};
  tx_generation_context ctx{};
  make_tx(tx, ctx, ZANO_HARDFORK_07);

  const blobdata blob_no_witness = t_serializable_object_to_blob(tx);
  set_random_witness(tx);
  const blobdata blob = t_serializable_object_to_blob(tx);
  ASSERT_EQ(blob, blob_no_witness);
  ASSERT_EQ(obj_to_json_str(tx).find("proofs_witness"), std::string::npos);

  transaction tx_loaded{};
  ASSERT_TRUE(t_unserializable_object_from_blob(tx_loaded, blob));
  ASSERT_TRUE(tx_loaded.proofs_witness.empty());

  // extra bytes after a pre-HF8 tx are not taken for a witness
  transaction tx_tail{};
  ASSERT_FALSE(t_unserializable_object_from_blob(tx_tail, blob + '\0'));
}

TEST(tx_proofs_witness, not_serialized_for_tx_versions_without_hardfork_id)
{
  // hardfork_id is in the blob only since TRANSACTION_VERSION_POST_HF5. For an older version it is whatever the object holds
  // in memory, so it must not decide whether the witness is stored or loaded: otherwise storing and loading disagree.
  transaction tx{};
  tx_generation_context ctx{};
  make_tx(tx, ctx, ZANO_HARDFORK_08, TRANSACTION_VERSION_POST_HF4);

  const blobdata blob_no_witness = t_serializable_object_to_blob(tx);
  set_random_witness(tx);
  const blobdata blob = t_serializable_object_to_blob(tx);
  EXPECT_EQ(blob.size(), blob_no_witness.size()) << "a witness is stored for a tx of version " << tx.version;

  // what was stored has to load back
  transaction tx_loaded{};
  EXPECT_TRUE(t_unserializable_object_from_blob(tx_loaded, blob)) << "a stored tx of version " << tx.version << " does not load";
  EXPECT_TRUE(tx_loaded.proofs_witness.empty());

  // a blob of this version loaded into an object that was an HF8 tx before
  tx.proofs_witness.clear();
  tx.hardfork_id = 0;
  const blobdata blob_old = t_serializable_object_to_blob(tx);
  transaction tx_reused{};
  tx_generation_context ctx_reused{};
  make_tx(tx_reused, ctx_reused, ZANO_HARDFORK_08);
  EXPECT_TRUE(t_unserializable_object_from_blob(tx_reused, blob_old)) << "a tx of version " << tx.version << " does not load into a reused object";
}


//
// get_transaction_full_hash_without_witness() is the only place where the witness is left out
//

TEST(tx_proofs_witness, full_hash_without_witness_is_calculated)
{
  transaction tx{};
  tx_generation_context ctx{};
  make_tx(tx, ctx);
  set_random_witness(tx);
  const blobdata blob_before = t_serializable_object_to_blob(tx);

  crypto::hash h = null_hash;
  ASSERT_TRUE(get_transaction_full_hash_without_witness(tx, h));
  ASSERT_NE(h, null_hash);

  crypto::hash h_again = null_hash;
  ASSERT_TRUE(get_transaction_full_hash_without_witness(tx, h_again));
  ASSERT_EQ(h, h_again);

  // the tx itself is not touched
  ASSERT_EQ(t_serializable_object_to_blob(tx), blob_before);

  // it is the hash of the blob that the tx has with no witnesses in it, followed by the domain separation tag
  // (32 bytes: 31 chars and the terminating zero, the same bytes hash_helper_t::h() takes for a tag);
  // this is the message that is signed, so its format is fixed here
  transaction tx_no_witness = tx;
  tx_no_witness.proofs_witness.clear();
  const std::string tag(CRYPTO_HDS_TX_PROOFS_WITNESS, sizeof(CRYPTO_HDS_TX_PROOFS_WITNESS));
  ASSERT_EQ(tag.size(), 32u);
  ASSERT_EQ(tag.back(), '\0');
  ASSERT_EQ(h, get_blob_hash(tag + t_serializable_object_to_blob(tx_no_witness)));
  ASSERT_NE(h, get_object_hash(tx_no_witness)); // not the bare blob hash

  // another tx gives another hash
  transaction tx_other{};
  tx_generation_context ctx_other{};
  make_tx(tx_other, ctx_other);
  ASSERT_NE(full_hash_without_witness(tx_other), h);
}

TEST(tx_proofs_witness, full_hash_without_witness_excludes_witness)
{
  transaction tx{};
  tx_generation_context ctx{};
  make_tx(tx, ctx);

  set_random_witness(tx);
  const crypto::hash h_1 = full_hash_without_witness(tx);
  const crypto::hash full_1 = get_object_hash(tx);

  set_random_witness(tx);
  const crypto::hash h_2 = full_hash_without_witness(tx);
  const crypto::hash full_2 = get_object_hash(tx);

  ASSERT_NE(full_1, full_2); // the witness is in the full hash
  ASSERT_EQ(h_1, h_2);       // and not in this one
  ASSERT_NE(h_1, full_1);
  ASSERT_NE(h_1, get_transaction_hash(tx)); // more than the prefix is hashed
}

TEST(tx_proofs_witness, full_hash_without_witness_excludes_witness_count)
{
  // The hash is taken to make the witness, when the tx has none yet, and then again to check it, when the tx has one.
  // Both must give the same value, whatever number of witnesses the tx holds at the moment.
  transaction tx{};
  tx_generation_context ctx{};
  make_tx(tx, ctx);

  const crypto::hash h_0 = full_hash_without_witness(tx);
  set_random_witness(tx);
  const crypto::hash h_1 = full_hash_without_witness(tx);
  tx.proofs_witness.push_back(random_sig());
  const crypto::hash h_2 = full_hash_without_witness(tx);

  ASSERT_EQ(h_0, h_1);
  ASSERT_EQ(h_0, h_2);
}

TEST(tx_proofs_witness, full_hash_without_witness_covers_everything_else)
{
  transaction tx{};
  tx_generation_context ctx{};
  make_tx(tx, ctx);
  set_random_witness(tx);
  const crypto::hash h = full_hash_without_witness(tx);

  for (const auto& change : get_sealed_data_changes())
  {
    transaction tx_changed = tx;
    change.second(tx_changed);
    EXPECT_NE(full_hash_without_witness(tx_changed), h) << "changed: " << change.first;
  }
}


//
// generate_transacion_proofs_witness() / verify_transacion_proofs_witness()
//

TEST(tx_proofs_witness, generate_and_verify)
{
  transaction tx{};
  tx_generation_context ctx{};
  make_tx(tx, ctx);
  const blobdata blob_before = t_serializable_object_to_blob(tx);

  ASSERT_FALSE(verify_transacion_proofs_witness(tx)); // no witness yet

  ASSERT_TRUE(generate_transacion_proofs_witness(tx, ctx));
  ASSERT_EQ(tx.proofs_witness.size(), 1u);
  ASSERT_FALSE(tx.proofs_witness[0].is_zero());
  ASSERT_TRUE(verify_transacion_proofs_witness(tx));

  // nothing but the witness is changed in the tx, tx id is the same
  transaction tx_no_witness = tx;
  tx_no_witness.proofs_witness.clear();
  ASSERT_EQ(t_serializable_object_to_blob(tx_no_witness), blob_before);
  ASSERT_EQ(get_transaction_hash(tx), get_transaction_hash(tx_no_witness));

  // the witness survives the blob
  transaction tx_loaded{};
  ASSERT_TRUE(t_unserializable_object_from_blob(tx_loaded, t_serializable_object_to_blob(tx)));
  ASSERT_TRUE(verify_transacion_proofs_witness(tx_loaded));
}

TEST(tx_proofs_witness, generate_replaces_existing_witness)
{
  transaction tx{};
  tx_generation_context ctx{};
  make_tx(tx, ctx);
  ASSERT_TRUE(generate_transacion_proofs_witness(tx, ctx));
  ASSERT_TRUE(verify_transacion_proofs_witness(tx));

  // one more signature is added to a sealed tx: the old witness is void, a new one replaces it
  tx.signatures.push_back(void_sig{});
  ASSERT_FALSE(verify_transacion_proofs_witness(tx));
  ASSERT_TRUE(generate_transacion_proofs_witness(tx, ctx));
  ASSERT_EQ(tx.proofs_witness.size(), 1u);
  ASSERT_TRUE(verify_transacion_proofs_witness(tx));

  // whatever the container holds is replaced as well
  tx.proofs_witness.assign(2, random_sig());
  ASSERT_FALSE(verify_transacion_proofs_witness(tx));
  ASSERT_TRUE(generate_transacion_proofs_witness(tx, ctx));
  ASSERT_EQ(tx.proofs_witness.size(), 1u);
  ASSERT_TRUE(verify_transacion_proofs_witness(tx));
}

TEST(tx_proofs_witness, generate_with_tx_secret_key)
{
  // the overload for the places that have no tx_generation_context: gateway RPC, externally signed asset operations
  transaction tx{};
  tx_generation_context ctx{};
  make_tx(tx, ctx);

  // the public key is derived from the secret one
  ASSERT_TRUE(generate_transacion_proofs_witness(tx, ctx.tx_key.sec));
  ASSERT_EQ(tx.proofs_witness.size(), 1u);
  ASSERT_TRUE(verify_transacion_proofs_witness(tx));

  // the public key is given by the caller
  tx.proofs_witness.clear();
  ASSERT_TRUE(generate_transacion_proofs_witness(tx, ctx.tx_key.sec, ctx.tx_key.pub));
  ASSERT_EQ(tx.proofs_witness.size(), 1u);
  ASSERT_TRUE(verify_transacion_proofs_witness(tx));

  // a sealed tx gets one more proof (what the gateway RPC and the wallet do with an external signature) and is sealed again
  tx.proofs.push_back(zc_balance_proof{});
  ASSERT_FALSE(verify_transacion_proofs_witness(tx));
  ASSERT_TRUE(generate_transacion_proofs_witness(tx, ctx.tx_key.sec));
  ASSERT_EQ(tx.proofs_witness.size(), 1u);
  ASSERT_TRUE(verify_transacion_proofs_witness(tx));

  // a key that is not the tx secret key seals nothing: the generation succeeds, the verification does not
  ASSERT_TRUE(generate_transacion_proofs_witness(tx, keypair::generate().sec));
  ASSERT_FALSE(verify_transacion_proofs_witness(tx));

  // the same for a zero key: this is what the daemon gets from a gateway client that sends no tx_secret_key
  generate_transacion_proofs_witness(tx, null_skey);
  ASSERT_FALSE(verify_transacion_proofs_witness(tx));
}

TEST(tx_proofs_witness, verify_fails_if_sealed_data_is_changed)
{
  transaction tx{};
  tx_generation_context ctx{};
  make_tx(tx, ctx);
  ASSERT_TRUE(generate_transacion_proofs_witness(tx, ctx));
  ASSERT_TRUE(verify_transacion_proofs_witness(tx));

  for (const auto& change : get_sealed_data_changes())
  {
    transaction tx_changed = tx;
    change.second(tx_changed);
    EXPECT_FALSE(verify_transacion_proofs_witness(tx_changed)) << "changed: " << change.first;
  }
}

TEST(tx_proofs_witness, verify_fails_on_bad_witness)
{
  transaction tx{};
  tx_generation_context ctx{};
  make_tx(tx, ctx);
  ASSERT_TRUE(generate_transacion_proofs_witness(tx, ctx));
  ASSERT_TRUE(verify_transacion_proofs_witness(tx));

  {
    transaction t = tx;
    t.proofs_witness.clear();
    EXPECT_FALSE(verify_transacion_proofs_witness(t)) << "no witness";
  }
  {
    transaction t = tx;
    t.proofs_witness.push_back(t.proofs_witness[0]);
    EXPECT_FALSE(verify_transacion_proofs_witness(t)) << "two witnesses";
  }
  {
    transaction t = tx;
    t.proofs_witness[0].c += crypto::scalar_t(1);
    EXPECT_FALSE(verify_transacion_proofs_witness(t)) << "c is changed";
  }
  {
    transaction t = tx;
    t.proofs_witness[0].y += crypto::scalar_t(1);
    EXPECT_FALSE(verify_transacion_proofs_witness(t)) << "y is changed";
  }
  {
    transaction t = tx;
    t.proofs_witness[0] = crypto::generic_schnorr_sig_s{};
    EXPECT_FALSE(verify_transacion_proofs_witness(t)) << "zero signature";
  }
  {
    transaction t = tx;
    t.proofs_witness[0] = random_sig();
    EXPECT_FALSE(verify_transacion_proofs_witness(t)) << "random signature";
  }
  {
    // a valid witness of another tx made with the same tx key
    transaction tx_other = tx;
    boost::get<tx_out_zarcanum>(tx_other.vout[0]).encrypted_amount += 1;
    ASSERT_TRUE(generate_transacion_proofs_witness(tx_other, ctx));
    ASSERT_TRUE(verify_transacion_proofs_witness(tx_other));
    transaction t = tx;
    t.proofs_witness = tx_other.proofs_witness;
    EXPECT_FALSE(verify_transacion_proofs_witness(t)) << "witness of another tx";
  }
  {
    // a witness made for this tx with a key that is not its tx key
    tx_generation_context ctx_other{};
    ctx_other.set_tx_key(keypair::generate());
    transaction t = tx;
    ASSERT_TRUE(generate_transacion_proofs_witness(t, ctx_other));
    EXPECT_FALSE(verify_transacion_proofs_witness(t)) << "witness made with another key";
  }
}

TEST(tx_proofs_witness, witness_is_not_interchangeable_with_other_tx_key_signatures)
{
  // the tx secret key also signs other messages (balance proofs sign the tx id), so the witness must sign a different one
  transaction tx{};
  tx_generation_context ctx{};
  make_tx(tx, ctx);
  ASSERT_TRUE(generate_transacion_proofs_witness(tx, ctx));
  ASSERT_TRUE(verify_transacion_proofs_witness(tx));

  const crypto::hash tx_id = get_transaction_hash(tx);
  ASSERT_NE(full_hash_without_witness(tx), tx_id);

  // the witness is not a signature of the tx id
  ASSERT_FALSE(crypto::verify_schnorr_sig(tx_id, ctx.tx_key.pub, tx.proofs_witness[0]));

  {
    // a signature of the tx id is not a witness
    crypto::generic_schnorr_sig_s tx_id_sig{};
    ASSERT_TRUE(crypto::generate_schnorr_sig(tx_id, ctx.tx_key.sec, tx_id_sig));
    ASSERT_TRUE(crypto::verify_schnorr_sig(tx_id, ctx.tx_key.pub, tx_id_sig));
    transaction t = tx;
    t.proofs_witness[0] = tx_id_sig;
    EXPECT_FALSE(verify_transacion_proofs_witness(t)) << "a signature of the tx id is taken for a witness";
  }
  {
    // a signature of the bare blob hash (no domain separation tag) is not a witness
    transaction tx_no_witness = tx;
    tx_no_witness.proofs_witness.clear();
    const crypto::hash bare_hash = get_object_hash(tx_no_witness);
    crypto::generic_schnorr_sig_s bare_sig{};
    ASSERT_TRUE(crypto::generate_schnorr_sig(bare_hash, ctx.tx_key.sec, bare_sig));
    ASSERT_TRUE(crypto::verify_schnorr_sig(bare_hash, ctx.tx_key.pub, bare_sig));
    transaction t = tx;
    t.proofs_witness[0] = bare_sig;
    EXPECT_FALSE(verify_transacion_proofs_witness(t)) << "a signature of the untagged hash is taken for a witness";
  }
}

TEST(tx_proofs_witness, tx_before_hf8_is_skipped)
{
  // a tx made before HF8 has no proofs_witness field: there is nothing to generate and nothing to check,
  // both functions report success and leave the tx as it is
  transaction tx{};
  tx_generation_context ctx{};
  make_tx(tx, ctx, ZANO_HARDFORK_07);
  const blobdata blob_before = t_serializable_object_to_blob(tx);

  ASSERT_TRUE(generate_transacion_proofs_witness(tx, ctx));
  ASSERT_TRUE(tx.proofs_witness.empty());
  ASSERT_EQ(t_serializable_object_to_blob(tx), blob_before);
  ASSERT_TRUE(verify_transacion_proofs_witness(tx));

  // the same tx with hardfork_id 8 is not skipped: it is invalid until it gets a witness
  transaction tx_hf8 = tx;
  tx_hf8.hardfork_id = ZANO_HARDFORK_08;
  ASSERT_FALSE(verify_transacion_proofs_witness(tx_hf8));
  ASSERT_TRUE(generate_transacion_proofs_witness(tx_hf8, ctx));
  ASSERT_EQ(tx_hf8.proofs_witness.size(), 1u);
  ASSERT_TRUE(verify_transacion_proofs_witness(tx_hf8));
}

TEST(tx_proofs_witness, verify_fails_for_tx_pub_key_of_small_order)
{
  // The witness has to prove that its author knows the tx secret key. A key of a small order has no secret to know:
  // c * A is one of a few known points, so a fitting (c, y) is found by trying, see try_to_forge below.
  // An all-zero key (what a tx with no key in extra gives) is a point of order 4, the identity point has order 1.
  auto try_to_forge = [](transaction& tx, const crypto::public_key& tx_pub_key) -> bool
  {
    crypto::hash h = null_hash;
    if (!get_transaction_full_hash_without_witness(tx, h))
      return false;

    crypto::point_t A = crypto::c_point_0;
    if (!A.from_public_key(tx_pub_key))
      return false;

    tx.proofs_witness.resize(1);
    for (size_t attempt = 0; attempt < 64; ++attempt)
    {
      crypto::scalar_t y = crypto::scalar_t::random();
      for (uint64_t j = 0; j < 8; ++j)
      {
        // guess that c * A == j * A, then R = y * G + j * A is what the verifier will get
        crypto::point_t jA = crypto::scalar_t(j) * A;
        crypto::hash_helper_t::hs_t hsc(3);
        hsc.add_hash(h);
        hsc.add_pub_key(tx_pub_key);
        hsc.add_point(y * crypto::c_point_G + jA);
        crypto::scalar_t c = hsc.calc_hash();
        if (!(c * A == jA))
          continue; // wrong guess

        tx.proofs_witness[0].c = c;
        tx.proofs_witness[0].y = y;
        if (verify_transacion_proofs_witness(tx))
          return true;
      }
    }
    return false;
  };

  {
    transaction tx{};
    tx_generation_context ctx{};
    make_tx(tx, ctx);
    tx.extra.clear(); // no tx pub key at all
    ASSERT_TRUE(get_tx_pub_key_from_extra(tx) == null_pkey);
    EXPECT_FALSE(try_to_forge(tx, null_pkey)) << "a witness is forged for a tx with no tx pub key";
  }
  {
    transaction tx{};
    tx_generation_context ctx{};
    make_tx(tx, ctx);
    const crypto::public_key identity = crypto::c_point_0.to_public_key();
    boost::get<crypto::public_key>(tx.extra[0]) = identity;
    EXPECT_FALSE(try_to_forge(tx, identity)) << "a witness is forged for a tx with the identity point as tx pub key";
  }
}
