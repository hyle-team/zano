// Copyright (c) 2014-2026 Zano Project
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
#pragma once

//
// Wallet Debug Events
//
struct wde_construct_tx_handle_asset_descriptor_operation
{
  currency::asset_descriptor_operation* pado;
};


struct wde_construct_tx_handle_asset_descriptor_operation_before_seal
{
  currency::asset_descriptor_operation* pado;
};

struct wde_construct_tx_handle_asset_descriptor_operation_before_burn
{
  currency::asset_descriptor_operation* pado;
};



struct wde_construct_tx_after_asset_ownership_proof_generated
{
  currency::asset_operation_ownership_proof* pownership_proof;
};

struct wde_construct_tx_after_asset_ownership_eth_proof_generated
{
  currency::asset_operation_ownership_proof_eth* pownership_proof_eth;
};

enum wde_error_type
{
  wde_pulling_hardforks_missmatch, 
};



struct wde_construct_tx_before_prefix_hash_sealing
{
  currency::transaction* tx;
};


struct wde_construct_tx_before_proofs_witness
{
  const crypto::hash& tx_id;
  currency::transaction& tx;
};
