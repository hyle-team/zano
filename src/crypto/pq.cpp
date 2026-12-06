// Copyright (c) 2026 Zano Project
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
//
#include "pq.h"
#include <openssl/core_names.h>
#include <openssl/evp.h>
#include "misc_language.h"
#include "crypto.h"

#if !OPENSSL_VERSION_PREREQ(3, 5)
#  error "OpenSSL 3.5.7 is required"
#endif

#define CRYPTO_HDS_PQ_SLH_DSA_SHAKE128S "ZANO_HDS_PQ_SLH_DSA_SHAKE_128S_"

namespace crypto
{

constexpr const char* ALGORITHM_NAME = "SLH-DSA-SHAKE-128s";

bool generate_slh_dsa_keypair_from_seed(const slh_dsa_seed& seed, slh_dsa_secret_key& sk, slh_dsa_public_key& pk) noexcept
{
  try
  {
    EVP_PKEY_CTX* ctx = EVP_PKEY_CTX_new_from_name(nullptr, ALGORITHM_NAME, nullptr);
    if (!ctx)
      return false;

    auto slh = epee::misc_utils::create_scope_leave_handler([&](){ EVP_PKEY_CTX_free(ctx); });

    if (EVP_PKEY_keygen_init(ctx) != 1)
      return false;

    OSSL_PARAM params[] = { OSSL_PARAM_construct_octet_string(OSSL_PKEY_PARAM_SLH_DSA_SEED, const_cast<uint8_t*>(seed.data), sizeof seed.data),OSSL_PARAM_construct_end() };
    if (EVP_PKEY_CTX_set_params(ctx, params) != 1)
      return false;

    EVP_PKEY* pkey = nullptr;
    if (EVP_PKEY_generate(ctx, &pkey) != 1)
      return false;

    auto slh2 = epee::misc_utils::create_scope_leave_handler([&](){ EVP_PKEY_free(pkey); });

    size_t out_sz = 0;
    if (EVP_PKEY_get_octet_string_param(pkey, OSSL_PKEY_PARAM_PUB_KEY, pk.data, sizeof pk, &out_sz) != 1 || out_sz != sizeof pk)
      return false;
      
    if (EVP_PKEY_get_octet_string_param(pkey, OSSL_PKEY_PARAM_PRIV_KEY, sk.data, sizeof sk, &out_sz) != 1 || out_sz != sizeof sk)
      return false;

    return true;
  }
  catch(...)
  {
    return false;
  }
}


bool generate_slh_dsa_keypair(slh_dsa_secret_key& sk, slh_dsa_public_key& pk) noexcept
{
  try
  {
    slh_dsa_seed seed{};
    generate_random_bytes(sizeof seed.data, seed.data);
    bool r = generate_slh_dsa_keypair_from_seed(seed, sk, pk);
    wipe(seed);
    return r;
  }
  catch(...)
  {
    return false;
  }
}

EVP_PKEY* load_slh_dsa_secret_key_from_64_bytes(const uint8_t* raw_sk_64)
{
    EVP_PKEY_CTX* ctx = EVP_PKEY_CTX_new_from_name(nullptr, ALGORITHM_NAME, nullptr);
    if (!ctx)
      return nullptr;

    auto slh = epee::misc_utils::create_scope_leave_handler([&](){ EVP_PKEY_CTX_free(ctx); });

    if (EVP_PKEY_fromdata_init(ctx) != 1)
      return nullptr;

    OSSL_PARAM params[] = { OSSL_PARAM_construct_octet_string(OSSL_PKEY_PARAM_PRIV_KEY, const_cast<uint8_t*>(raw_sk_64), 64), OSSL_PARAM_construct_end() };

    EVP_PKEY* pkey = nullptr;
    if (EVP_PKEY_fromdata(ctx, &pkey, EVP_PKEY_KEYPAIR, params) != 1)
      return nullptr;

    return pkey;
}

EVP_PKEY* load_slh_dsa_public_key_from_32_bytes(const uint8_t* raw_pk_32)
{
    EVP_PKEY_CTX* ctx = EVP_PKEY_CTX_new_from_name(nullptr, ALGORITHM_NAME, nullptr);
    if (!ctx)
      return nullptr;

    auto slh = epee::misc_utils::create_scope_leave_handler([&](){ EVP_PKEY_CTX_free(ctx); });

    if (EVP_PKEY_fromdata_init(ctx) != 1)
      return nullptr;

    OSSL_PARAM params[] = { OSSL_PARAM_construct_octet_string(OSSL_PKEY_PARAM_PUB_KEY, const_cast<uint8_t*>(raw_pk_32), 32), OSSL_PARAM_construct_end() };

    EVP_PKEY* pkey = nullptr;
    if (EVP_PKEY_fromdata(ctx, &pkey, EVP_PKEY_KEYPAIR, params) != 1)
      return nullptr;

    return pkey;
}


bool generate_slh_dsa_signature(const hash& m, const slh_dsa_secret_key& sk, slh_dsa_signature& sig) noexcept
{
  try
  {
    EVP_SIGNATURE* sig_algo = EVP_SIGNATURE_fetch(nullptr, ALGORITHM_NAME, nullptr);
    if (!sig_algo)
      return false;

    auto slh = epee::misc_utils::create_scope_leave_handler([&](){ EVP_SIGNATURE_free(sig_algo); });

    EVP_PKEY* pkey = load_slh_dsa_secret_key_from_64_bytes(sk.data);
    if (!pkey)
      return false;

    auto slh2 = epee::misc_utils::create_scope_leave_handler([&](){ EVP_PKEY_free(pkey); });

    EVP_PKEY_CTX* ctx = EVP_PKEY_CTX_new_from_pkey(nullptr, pkey, nullptr);
    if (!ctx)
      return false;

    auto slh3 = epee::misc_utils::create_scope_leave_handler([&](){ EVP_PKEY_CTX_free(ctx); });

    if (EVP_PKEY_pairwise_check(ctx) != 1)
      return false;

    static const char domain[] = CRYPTO_HDS_PQ_SLH_DSA_SHAKE128S;
    const OSSL_PARAM sig_params[] = { OSSL_PARAM_construct_octet_string( OSSL_SIGNATURE_PARAM_CONTEXT_STRING, const_cast<char*>(domain), sizeof(domain)), OSSL_PARAM_construct_end() };

    if (EVP_PKEY_sign_message_init(ctx, sig_algo, sig_params) != 1)
      return false;

    size_t sig_len = sizeof sig;
    if (EVP_PKEY_sign(ctx, sig.data, &sig_len, reinterpret_cast<const uint8_t*>(&m), sizeof m) != 1 || sig_len != sizeof sig.data)
      return false;

    return true;
  }
  catch(...)
  {
    return false;
  }
}

bool verify_slh_dsa_signature(const hash& m, const slh_dsa_public_key& pk, const slh_dsa_signature& sig) noexcept
{
  try
  {
    EVP_SIGNATURE* sig_algo = EVP_SIGNATURE_fetch(nullptr, ALGORITHM_NAME, nullptr);
    if (!sig_algo)
      return false;

    auto slh = epee::misc_utils::create_scope_leave_handler([&](){ EVP_SIGNATURE_free(sig_algo); });

    EVP_PKEY* pkey = load_slh_dsa_public_key_from_32_bytes(pk.data);
    if (!pkey)
      return false;

    auto slh2 = epee::misc_utils::create_scope_leave_handler([&](){ EVP_PKEY_free(pkey); });

    EVP_PKEY_CTX* ctx = EVP_PKEY_CTX_new_from_pkey(nullptr, pkey, nullptr);
    if (!ctx)
      return false;

    auto slh3 = epee::misc_utils::create_scope_leave_handler([&](){ EVP_PKEY_CTX_free(ctx); });

    static const char domain[] = CRYPTO_HDS_PQ_SLH_DSA_SHAKE128S;
    const OSSL_PARAM sig_params[] = { OSSL_PARAM_construct_octet_string( OSSL_SIGNATURE_PARAM_CONTEXT_STRING, const_cast<char*>(domain), sizeof(domain)), OSSL_PARAM_construct_end() };

    if (EVP_PKEY_verify_message_init(ctx, sig_algo, sig_params) != 1)
      return false;
    
    if (EVP_PKEY_verify(ctx, sig.data, sizeof sig, reinterpret_cast<const uint8_t*>(&m), sizeof m) != 1)
      return false;

    return true;
  }
  catch(...)
  {
    return false;
  }
}



} // namespace crypto
