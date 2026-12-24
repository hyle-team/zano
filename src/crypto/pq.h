// Copyright (c) 2026 Zano Project
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
//
#pragma once
#include <cstdint>
#include <string_view>
#include "hash.h"
#include "generic-ops.h"

namespace crypto
{

  //
  // SLH-DSA-SHAKE-128s with OpenSSL 3.5.7 LTS as the back-end
  //

  struct slh_dsa_seed
  {
    uint8_t data[48];
  };
  
  struct slh_dsa_opt_randomness
  {
    uint8_t data[16];     // 16 bytes for every 128-bit parameter set, including SHAKE-128s
  };

  struct slh_dsa_secret_key
  {
    uint8_t data[64];
  };

  struct slh_dsa_public_key
  {
    uint8_t data[32];
  };

  struct slh_dsa_signature
  {
    uint8_t data[7856];
  };

  bool generate_slh_dsa_keypair_from_seed(const slh_dsa_seed& seed, slh_dsa_secret_key& sk, slh_dsa_public_key& pk) noexcept;
  bool generate_slh_dsa_keypair(slh_dsa_secret_key& sk, slh_dsa_public_key& pk) noexcept;

  bool is_slh_dsa_pub_key_valid_nonzero(const slh_dsa_public_key& pk) noexcept;

  bool generate_slh_dsa_signature(const hash& m, const slh_dsa_secret_key& sk, slh_dsa_signature& sig) noexcept;

  bool verify_slh_dsa_signature(const hash& m, const slh_dsa_public_key& pk, const slh_dsa_signature& sig) noexcept;

  //
  // low-level gen/sig implementation (mainly to support NIST ACVP sigGen/sigVer vectors for tests)
  //
  
  // opt_rand - optional randomness (manly for tests), opt_rand = nullptr is the default option and means OpenSSL handles the randomness by itself
  // deterministic - if true, the signature is deterministic; if optional randomness is passed then deterministic shouldn't be 'true'
  bool generate_slh_dsa_signature(std::string_view message, std::string_view context_string, const slh_dsa_secret_key& sk, slh_dsa_signature& sig, const slh_dsa_opt_randomness* opt_rand, bool deterministic) noexcept;
  
  bool verify_slh_dsa_signature(std::string_view message, std::string_view context_string, const slh_dsa_public_key& pk, const slh_dsa_signature& sig) noexcept;

} // namespace crypto

POD_MAKE_COMPARABLE(crypto, slh_dsa_secret_key);
POD_MAKE_COMPARABLE(crypto, slh_dsa_public_key);
POD_MAKE_COMPARABLE(crypto, slh_dsa_signature);

POD_MAKE_LESS_OPERATOR(crypto, slh_dsa_secret_key);
POD_MAKE_LESS_OPERATOR(crypto, slh_dsa_public_key);
POD_MAKE_LESS_OPERATOR(crypto, slh_dsa_signature);
