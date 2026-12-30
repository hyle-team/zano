// Copyright (c) 2022-2025 Zano Project
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
//
#pragma once
#include "crypto/range_proofs.h"
#include "currency_config.h"
#include "crypto_hds_formation_ver.h"

static_assert(crypto::bpp_crypto_trait_ZC_out::c_bpp_values_max == CURRENCY_TX_MAX_ALLOWED_OUTS, "max BPP aggregation values count and max allowed tx outs missmatch");

// hash domain separation strings, 32 bytes long (31 chars + \0)
//

#define CRYPTO_HDS_OUT_AMOUNT_MASK                  "ZANO_HDS_OUT_AMOUNT_MASK_______"
#define CRYPTO_HDS_OUT_AMOUNT_BLINDING_MASK         "ZANO_HDS_OUT_AMOUNT_BLIND_MASK_"
#define CRYPTO_HDS_OUT_ASSET_BLINDING_MASK          "ZANO_HDS_OUT_ASSET_BLIND_MASK__"
#define CRYPTO_HDS_OUT_CONCEALING_POINT             "ZANO_HDS_OUT_CONCEALING_POINT__"
                                                    
#define CRYPTO_HDS_CLSAG_GG_LAYER_0                 "ZANO_HDS_CLSAG_GG_LAYER_ZERO___"
#define CRYPTO_HDS_CLSAG_GG_LAYER_1                 "ZANO_HDS_CLSAG_GG_LAYER_ONE____"
#define CRYPTO_HDS_CLSAG_GG_CHALLENGE               "ZANO_HDS_CLSAG_GG_CHALLENGE____"
                                                    
#define CRYPTO_HDS_CLSAG_GGX_LAYER_0                "ZANO_HDS_CLSAG_GGX_LAYER_ZERO__"
#define CRYPTO_HDS_CLSAG_GGX_LAYER_1                "ZANO_HDS_CLSAG_GGX_LAYER_ONE___"
#define CRYPTO_HDS_CLSAG_GGX_LAYER_2                "ZANO_HDS_CLSAG_GGX_LAYER_TWO___"
#define CRYPTO_HDS_CLSAG_GGX_CHALLENGE              "ZANO_HDS_CLSAG_GGX_CHALLENGE___"
                                                    
#define CRYPTO_HDS_CLSAG_GGXG_LAYER_0               "ZANO_HDS_CLSAG_GGXG_LAYER_ZERO_"
#define CRYPTO_HDS_CLSAG_GGXG_LAYER_1               "ZANO_HDS_CLSAG_GGXG_LAYER_ONE__"
#define CRYPTO_HDS_CLSAG_GGXG_LAYER_2               "ZANO_HDS_CLSAG_GGXG_LAYER_TWO__"
#define CRYPTO_HDS_CLSAG_GGXG_LAYER_3               "ZANO_HDS_CLSAG_GGXG_LAYER_THREE"
#define CRYPTO_HDS_CLSAG_GGXG_CHALLENGE             "ZANO_HDS_CLSAG_GGXG_CHALLENGE__"
                                                    
#define CRYPTO_HDS_CLSAG_GGXXG_LAYER_0              "ZANO_HDS_CLSAG_GGXXG_LAYER_ZERO"
#define CRYPTO_HDS_CLSAG_GGXXG_LAYER_1              "ZANO_HDS_CLSAG_GGXXG_LAYER_ONE_"
#define CRYPTO_HDS_CLSAG_GGXXG_LAYER_2              "ZANO_HDS_CLSAG_GGXXG_LAYER_TWO_"
#define CRYPTO_HDS_CLSAG_GGXXG_LAYER_3              "ZANO_HDS_CLSAG_GGXXG_LAYER_3___"
#define CRYPTO_HDS_CLSAG_GGXXG_LAYER_4              "ZANO_HDS_CLSAG_GGXXG_LAYER_FOUR"
#define CRYPTO_HDS_CLSAG_GGXXG_CHALLENGE            "ZANO_HDS_CLSAG_GGXXG_CHALLENGE_"
                                                    
#define CRYPTO_HDS_ZARCANUM_LAST_POW_HASH           "ZANO_HDS_ZARCANUM_LAST_POW_HASH"
#define CRYPTO_HDS_ZARCANUM_PROOF_HASH              "ZANO_HDS_ZARCANUM_PROOF_HASH___"
                                                    
#define CRYPTO_HDS_ASSET_CONTROL_KEY                "ZANO_HDS_ASSET_CONTROL_KEY_____"
#define CRYPTO_HDS_ASSET_CONTROL_ABM                "ZANO_HDS_ASSET_CONTROL_ABM_____"
#define CRYPTO_HDS_ASSET_ID                         "ZANO_HDS_ASSET_ID______________"
#define CRYPTO_HDS_DETERMINISTIC_TX_KEY             "ZANO_HDS_DETERMINISTIC_TX_KEY__"

#define CRYPTO_HDS_CHACHA_TX_PAYLOAD_ITEMS          "ZANO_HDS_CHACHA_TX_PAYLOAD_ITEM"
#define CRYPTO_HDS_CHACHA_TX_PI_ISOLATE_AUDITABLE   "ZANO_HDS_CHACHA_TX_PI_ISLT_AUDT"
#define CRYPTO_HDS_CHACHA_TX_PAYLOAD_SENDER_DER     "ZANO_HDS_CHACHA_TX_PI_SENDR_DER"

#define CRYPTO_HDS_GW_OUT_AMOUNT_MASK               "ZANO_HDS_GW_OUT_AMOUNT_MASK" CRYPTO_HDS_FORMATION_VER_4
#define CRYPTO_HDS_GW_INPUT_SIGNATURE               "ZANO_HDS_GW_INPUT_SIGNATURE" CRYPTO_HDS_FORMATION_VER_4
#define CRYPTO_HDS_GW_CHANGE_OWNER_SIGNATURE        "ZANO_HDS_GW_CHANGE_OWNR_SIG" CRYPTO_HDS_FORMATION_VER_4

#define CRYPTO_HDS_CHACHA_WALLET_HEADER             "ZANO_HDS_CHACHA_WALLET_HEADER__"
#define CRYPTO_HDS_CHACHA_WALLET_BODY               "ZANO_HDS_CHACHA_WALLET_BODY____"
#define CRYPTO_HDS_CHACHA_WALLET_GENERIC_ENCODE     "ZANO_HDS_CHACHA_WALLET_GEN_ENC_"
#define CRYPTO_HDS_WALLET_KDF_ROMIX                 "ZANO_HDS_WALLET_KDF_ROMIX______"
#define CRYPTO_HDS_CHACHA_APP_CONFIG                "ZANO_HDS_CHACHA_APP_CONFIG_____"
#define CRYPTO_HDS_APP_CONFIG_KDF_ROMIX             "ZANO_HDS_APP_CONFIG_KDF_ROMIX__"
#define CRYPTO_HDS_APP_CONFIG_MAC                   "ZANO_HDS_APP_CONFIG_MAC________"
#define CRYPTO_HDS_WALLET_GENERIC_SIGN_WITH_SPK     "ZANO_HDS_WALLET_GENERIC_SIGN_SP"
#define CRYPTO_HDS_WALLET_WHITELIST_SIG             "ZANO_HDS_WALLET_WHITELIST_SIG__"

#define CRYPTO_HDS_ZC_TX_PUB_KEY_PROOF              "ZANO_HDS_ZC_TX_PUB_KEY_PROOF___"

#define CRYPTO_HDS_ALIAS_OP_REGISTER_PROOF          "ZANO_HDS_ALIAS_OP_REG_PROOF____"
#define CRYPTO_HDS_ALIAS_OP_UPDATE_PROOF            "ZANO_HDS_ALIAS_OP_UPDATE_PROOF_"

#define CRYPTO_HDS_TX_PROOFS_WITNESS                "ZANO_HDS_TX_PROOFS_WITNESS_____"
