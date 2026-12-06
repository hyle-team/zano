// Copyright (c) 2026 Zano Project
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
//
#pragma once
#include <cstdint>
#include "hash.h"

namespace crypto
{

  //
  // SLH-DSA-SHAKE-128s with OpenSSL 3.5.7 LTS as the back-end
  //

  struct slh_dsa_seed
  {
    uint8_t data[48];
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

  bool generate_slh_dsa_keypair(slh_dsa_secret_key& sk, slh_dsa_public_key& pk) noexcept;
  bool generate_slh_dsa_keypair_from_seed(const slh_dsa_seed& seed, slh_dsa_secret_key& sk, slh_dsa_public_key& pk) noexcept;

  bool generate_slh_dsa_signature(const hash& m, const slh_dsa_secret_key& sk, slh_dsa_signature& sig) noexcept;

  bool verify_slh_dsa_signature(const hash& m, const slh_dsa_public_key& pk, const slh_dsa_signature& sig) noexcept;

  // TODO: add low-level gen/sig implementation to support NIST ACVP sigGen/sigVer vectors
  // (need a lower-level sign/verify taking an arbitrary-length message, a context string and opt_rand (16 bytes or deterministic))

}
