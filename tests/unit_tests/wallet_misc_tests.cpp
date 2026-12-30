// Copyright (c) 2026 Zano Project
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <sstream>
#include <boost/property_tree/json_parser.hpp>
#include "gtest/gtest.h"
#include "epee/include/include_base_utils.h"
#include "wallet/wallet2.h"
#include "wallet/view_iface.h"
#include "wallet/plain_wallet_api.h"
#include "wallet/wallet_helpers.h"
#include "../core_tests/random_helper.h"
#include "wallet/wallet_rpc_server.h"
#include "currency_core/currency_core.h"
#include "currency_core/bc_offers_service.h"
#include "rpc/core_rpc_server.h"

using namespace currency;

TEST(gui_password_json, gui_request_fields_preserve_password_bytes)
{
  const std::pair<std::string, std::string> cases[] = {
    {"", ""},
    {R"(pa\x41ss)", "cGFceDQxc3M="},
    {"\xC3\xA8\xF0\x9F\x98\x80", "w6jwn5iA"}
  };

  for (const auto& [password, encoded] : cases)
  {
    SCOPED_TRACE(encoded);
    const std::string password_json = R"({"pass":")" + encoded + R"("})";
    view::password_data master{};
    ASSERT_TRUE(epee::serialization::load_t_from_json(master, password_json));
    EXPECT_EQ(password, master.pass);

    view::reset_pass_request reset{};
    ASSERT_TRUE(epee::serialization::load_t_from_json(reset, R"({"wallet_id":7,"pass":")" + encoded + R"("})"));
    EXPECT_EQ(7u, reset.wallet_id);
    EXPECT_EQ(password, reset.pass);

    view::request_get_smart_wallet_info seed{};
    ASSERT_TRUE(epee::serialization::load_t_from_json(seed, R"({"wallet_id":7,"seed_password_base64":")" + encoded + R"("})"));
    EXPECT_EQ(7u, seed.wallet_id);
    ASSERT_TRUE(seed.seed_password_base64.has_value());
    ASSERT_TRUE(tools::apply_base64_seed_password(seed.seed_password_base64, seed.seed_password));
    EXPECT_EQ(password, seed.seed_password);

    view::seed_info_param check{};
    ASSERT_TRUE(epee::serialization::load_t_from_json(check, R"({"seed_phrase":"test phrase","seed_password_base64":")" + encoded + R"("})"));
    ASSERT_TRUE(check.seed_password_base64.has_value());
    ASSERT_TRUE(tools::apply_base64_seed_password(check.seed_password_base64, check.seed_password));
    EXPECT_EQ(password, check.seed_password);
  }
}

TEST(gui_password_json, shared_request_fields_preserve_transport_and_plain_api)
{
  view::open_wallet_request open{};
  ASSERT_TRUE(epee::serialization::load_t_from_json(open, R"({"path":"test.wallet","pass_base64":"TVRJek5EVTI="})"));
  EXPECT_EQ("test.wallet", open.path);
  ASSERT_TRUE(tools::apply_base64_password(open.pass_base64, open.pass));
  EXPECT_EQ("MTIzNDU2", open.pass);

  view::restore_wallet_request restore{};
  ASSERT_TRUE(epee::serialization::load_t_from_json(restore,
    R"({"pass_base64":"cGFceDQxc3M=","seed_pass_base64":"w6jwn5iA","seed_phrase":"test phrase","path":"test.wallet"})"));
  EXPECT_EQ("test phrase", restore.seed_phrase);
  EXPECT_EQ("test.wallet", restore.path);
  ASSERT_TRUE(tools::apply_base64_password(restore.pass_base64, restore.pass));
  ASSERT_TRUE(tools::apply_base64_password(restore.seed_pass_base64, restore.seed_pass));
  EXPECT_EQ(R"(pa\x41ss)", restore.pass);
  EXPECT_EQ("\xC3\xA8\xF0\x9F\x98\x80", restore.seed_pass);

  ASSERT_TRUE(epee::serialization::load_t_from_json(open, R"({"pass":"plain password"})"));
  ASSERT_TRUE(tools::apply_base64_password(open.pass_base64, open.pass));
  EXPECT_EQ("plain password", open.pass);
  ASSERT_TRUE(epee::serialization::load_t_from_json(restore, R"({"pass":"plain password","seed_pass":"MTIzNDU2"})"));
  ASSERT_TRUE(tools::apply_base64_password(restore.pass_base64, restore.pass));
  ASSERT_TRUE(tools::apply_base64_password(restore.seed_pass_base64, restore.seed_pass));
  EXPECT_EQ("plain password", restore.pass);
  EXPECT_EQ("MTIzNDU2", restore.seed_pass);
  view::seed_info_param seed{};
  ASSERT_TRUE(epee::serialization::load_t_from_json(seed, R"({"seed_phrase":"test phrase","seed_password":"MTIzNDU2"})"));
  EXPECT_EQ("test phrase", seed.seed_phrase);
  ASSERT_TRUE(tools::apply_base64_seed_password(seed.seed_password_base64, seed.seed_password));
  EXPECT_EQ("MTIzNDU2", seed.seed_password);

  view::request_get_smart_wallet_info export_request{};
  ASSERT_TRUE(epee::serialization::load_t_from_json(export_request, R"({"wallet_id":7,"seed_password":"old","seed_password_base64":""})"));
  EXPECT_FALSE(tools::apply_base64_seed_password(export_request.seed_password_base64, export_request.seed_password));
}

TEST(plain_wallet_password_json, password_fields_are_independent)
{
  view::open_wallet_request open{};
  ASSERT_TRUE(epee::serialization::load_t_from_json(open, R"({"pass":"MTIzNDU2"})"));
  ASSERT_TRUE(tools::apply_base64_password(open.pass_base64, open.pass));
  EXPECT_EQ("MTIzNDU2", open.pass);
  EXPECT_EQ(std::string::npos, epee::serialization::store_t_to_json(open).find("pass_base64"));

  ASSERT_TRUE(epee::serialization::load_t_from_json(open, R"({"pass_base64":"cGFceDQxc3M=","pass":"old"})"));
  ASSERT_TRUE(tools::apply_base64_password(open.pass_base64, open.pass));
  EXPECT_EQ(R"(pa\x41ss)", open.pass);

  const struct { const char* json; const char* pass; const char* seed_pass; } cases[] = {
    {R"({"pass":"old","seed_pass":"legacy","pass_base64":"cGFceDQxc3M=","seed_pass_base64":"MTIzNDU2"})", R"(pa\x41ss)", "123456"},
    {R"({"pass":"old","seed_pass_base64":"MTIzNDU2"})", "old", "123456"},
    {R"({"pass_base64":"cGFceDQxc3M=","seed_pass":"legacy"})", R"(pa\x41ss)", "legacy"},
    {R"({"pass_base64":"cGFceDQxc3M="})", R"(pa\x41ss)", ""},
    {R"({"seed_pass_base64":"MTIzNDU2"})", "", "123456"}
  };
  for (const auto& test : cases)
  {
    SCOPED_TRACE(test.json);
    view::restore_wallet_request restore{};
    ASSERT_TRUE(epee::serialization::load_t_from_json(restore, test.json));
    ASSERT_TRUE(tools::apply_base64_password(restore.pass_base64, restore.pass));
    ASSERT_TRUE(tools::apply_base64_password(restore.seed_pass_base64, restore.seed_pass));
    EXPECT_EQ(test.pass, restore.pass);
    EXPECT_EQ(test.seed_pass, restore.seed_pass);
  }

  view::restore_wallet_from_derivation_request derivation{};
  ASSERT_TRUE(epee::serialization::load_t_from_json(derivation, R"({"pass_base64":"w6jwn5iA"})"));
  ASSERT_TRUE(tools::apply_base64_password(derivation.pass_base64, derivation.pass));
  EXPECT_EQ("\xC3\xA8\xF0\x9F\x98\x80", derivation.pass);
}

TEST(plain_wallet_password_json, opened_wallets_password_for_standard_json_readers)
{
  epee::json_rpc::response<std::list<view::open_wallet_response>, epee::json_rpc::dummy_error> response{};
  auto& wallet = response.result.emplace_back();
  EXPECT_EQ(std::string::npos, epee::serialization::store_t_to_json(response).find("pass_base64"));

  const std::pair<std::string, std::string> cases[] = {
    {R"(pa\x41ss)", R"(pa\x5Cx41ss)"},
    {"MTIzNDU2", "MTIzNDU2"},
    {"\xC3\xA8\xF0\x9F\x98\x80", "\xC3\xA8\xF0\x9F\x98\x80"},
    {"", ""}
  };
  for (const auto& [password, legacy_view] : cases)
  {
    wallet.pass = password;
    wallet.pass_base64 = epee::string_encoding::base64_encode(wallet.pass);
    std::istringstream stream(epee::serialization::store_t_to_json(response));
    boost::property_tree::ptree json;
    boost::property_tree::read_json(stream, json);
    const auto& result = json.get_child("result");
    ASSERT_EQ(1u, result.size());
    const auto& item = result.front().second;
    EXPECT_EQ(legacy_view, item.get<std::string>("pass"));
    EXPECT_EQ(password, epee::string_encoding::base64_decode(item.get<std::string>("pass_base64")));
  }
}

TEST(plain_wallet_password_json, malformed_password_does_not_fall_back)
{
  for (const char* method : {"open", "restore", "restore_from_derivations", "get_seed_phrase_info"})
  {
    SCOPED_TRACE(method);
    const std::string params = std::string(method) == "get_seed_phrase_info" ?
      R"({"seed_password":"old","seed_password_base64":"!!!"})" : R"({"pass":"old","pass_base64":"MTIz!"})";
    view::api_response response{};
    ASSERT_TRUE(epee::serialization::load_t_from_json(response, plain_wallet::sync_call(method, 0, params)));
    EXPECT_EQ("Wrong parameter", response.error_code);
  }
  view::api_response response{};
  ASSERT_TRUE(epee::serialization::load_t_from_json(response, plain_wallet::sync_call("restore", 0,
    R"({"pass_base64":"MTIz","seed_pass":"old","seed_pass_base64":"Zg="})")));
  EXPECT_EQ("Wrong parameter", response.error_code);
}

TEST(plain_wallet_password_json, null_and_empty_arrays_are_not_missing_passwords)
{
  for (const char* value : {"null", "[]"})
  {
    SCOPED_TRACE(value);
    const std::pair<const char*, std::string> cases[] = {
      {"open", std::string(R"({"pass":)") + value + "}"},
      {"open", std::string(R"({"pass":"old","pass_base64":)") + value + "}"},
      {"restore", std::string(R"({"pass_base64":)") + value + "}"},
      {"restore", std::string(R"({"seed_pass":)") + value + "}"},
      {"restore", std::string(R"({"seed_pass":"old","seed_pass_base64":)") + value + "}"},
      {"restore_from_derivations", std::string(R"({"pass_base64":)") + value + "}"},
      {"get_seed_phrase_info", std::string(R"({"seed_password":)") + value + "}"},
      {"get_seed_phrase_info", std::string(R"({"seed_password":"old","seed_password_base64":)") + value + "}"}
    };
    for (const auto& [method, params] : cases)
    {
      SCOPED_TRACE(params);
      view::api_response response{};
      ASSERT_TRUE(epee::serialization::load_t_from_json(response, plain_wallet::sync_call(method, 0, params)));
      EXPECT_EQ("Wrong parameter", response.error_code);
    }
  }
}

TEST(gui_password_json, null_and_empty_arrays_are_not_missing_passwords)
{
  view::password_data master{};
  view::reset_pass_request reset{};
  view::request_get_smart_wallet_info seed{};
  EXPECT_FALSE(epee::serialization::load_t_from_json(master, R"({"pass":null})"));
  EXPECT_FALSE(epee::serialization::load_t_from_json(reset, R"({"wallet_id":7,"pass":[]})"));
  EXPECT_FALSE(epee::serialization::load_t_from_json(seed, R"({"wallet_id":7,"seed_password_base64":null})"));
  EXPECT_FALSE(epee::serialization::load_t_from_json(seed, R"({"wallet_id":7,"seed_password":[]})"));
}

TEST(plain_wallet_password_json, invalid_seed_password_type_prevents_rpc_export)
{
  account_base acc;
  acc.generate();
  auto wallet = std::make_shared<tools::wallet2>();
  wallet->assign_account(acc);
  tools::wallet_rpc_server rpc(wallet);
  tools::wallet_rpc_server::connection_context ctx{};

  for (const char* params : {
    R"({"seed_password_base64":null})",
    R"({"seed_password_base64":[]})",
    R"({"seed_password":"old","seed_password_base64":null})",
    R"({"seed_password":"old","seed_password_base64":[ ]})",
    R"({"seed_password":null})",
    R"({"seed_password":[]})",
    R"({"seed_password_\u0062ase64":null})"})
  {
    SCOPED_TRACE(params);
    epee::net_utils::http::http_request_info query{};
    epee::net_utils::http::http_response_info response{};
    bool found = false;
    query.m_URI = "/json_rpc";
    query.m_body = std::string(R"({"jsonrpc":"2.0","id":"1","method":"get_restore_info","params":)") + params + "}";
    ASSERT_TRUE(rpc.handle_http_request_map(query, response, ctx, found));
    ASSERT_TRUE(found);
    std::istringstream input(response.m_body);
    boost::property_tree::ptree json;
    boost::property_tree::read_json(input, json);
    EXPECT_EQ(-32602, json.get<int>("error.code"));
    EXPECT_EQ(0u, json.count("result"));
  }
}

TEST(plain_wallet_password_json, seed_export_and_verification)
{
  using export_rpc = tools::wallet_public::COMMAND_RPC_GET_WALLET_RESTORE_INFO;
  account_base acc;
  acc.generate();
  auto wallet = std::make_shared<tools::wallet2>();
  wallet->assign_account(acc);
  tools::wallet_rpc_server rpc(wallet);
  tools::wallet_rpc_server::connection_context ctx{};
  epee::json_rpc::error error{};
  export_rpc::request req{};
  export_rpc::response res{};
  ASSERT_TRUE(epee::serialization::load_t_from_json(req, R"({"seed_password_base64":"TVRJek5EVTI="})"));
  ASSERT_TRUE(rpc.on_getwallet_restore_info(req, res, error, ctx));
  ASSERT_TRUE(res.seed_phrase == acc.get_seed_phrase("MTIzNDU2"));

  view::seed_info_param check{};
  check.seed_phrase = res.seed_phrase;
  check.seed_password = "old";
  check.seed_password_base64 = "TVRJek5EVTI=";
  view::seed_phrase_info info{};
  ASSERT_TRUE(rpc.on_get_seed_phrase_info(check, info, error, ctx));
  EXPECT_TRUE(info.hash_sum_matched);
  EXPECT_EQ(acc.get_public_address_str(), info.address);

  view::api_response_t<view::seed_phrase_info> result{};
  const auto json = epee::serialization::store_t_to_json(check);
  ASSERT_TRUE(epee::serialization::load_t_from_json(result, plain_wallet::sync_call("get_seed_phrase_info", 0, json)));
  ASSERT_EQ(API_RETURN_CODE_OK, result.error_code);
  EXPECT_TRUE(result.response_data.hash_sum_matched);
  EXPECT_EQ(acc.get_public_address_str(), result.response_data.address);

  for (const char* invalid : {"!", ""})
  {
    check.seed_password_base64 = invalid;
    EXPECT_FALSE(rpc.on_get_seed_phrase_info(check, info, error, ctx));
    EXPECT_EQ(WALLET_RPC_ERROR_CODE_WRONG_ARGUMENT, error.code);
  }

  view::api_response response{};
  ASSERT_TRUE(epee::serialization::load_t_from_json(response, plain_wallet::sync_call("get_seed_phrase_info", 0,
    R"({"seed_password":"old","seed_password_base64":""})")));
  EXPECT_EQ("Wrong parameter", response.error_code);
}

TEST(plain_wallet_password_json, seed_export_password_combinations)
{
  using export_rpc = tools::wallet_public::COMMAND_RPC_GET_WALLET_RESTORE_INFO;
  account_base acc;
  acc.generate();
  auto wallet = std::make_shared<tools::wallet2>();
  wallet->assign_account(acc);
  tools::wallet_rpc_server rpc(wallet);
  tools::wallet_rpc_server::connection_context ctx{};

  // Both fields can be absent, explicitly empty or populated. A malformed string must fail.
  const std::pair<const char*, const char*> cases[] = {
    {R"({})", ""},
    {R"({"seed_password":""})", ""},
    {R"({"seed_password":"MTIzNDU2"})", "MTIzNDU2"},
    {R"({"seed_password_base64":""})", ""},
    {R"({"seed_password":"","seed_password_base64":""})", ""},
    {R"({"seed_password":"old","seed_password_base64":""})", nullptr},
    {R"({"seed_password_base64":"MTIzNDU2"})", "123456"},
    {R"({"seed_password_base64":"MTIzNDU2","extra":null,"list":[],"nested":{"seed_password_base64":null}})", "123456"},
    {R"({"seed_password":"","seed_password_base64":"MTIzNDU2"})", "123456"},
    {R"({"seed_password":"old","seed_password_base64":"MTIzNDU2"})", "123456"},
    {R"({"seed_password_base64":"!"})", nullptr},
    {R"({"seed_password":"","seed_password_base64":"MTIz!"})", nullptr},
    {R"({"seed_password":"old","seed_password_base64":"Zg="})", nullptr},
    {R"({"seed_password_base64":"Zh=="})", nullptr},
    {R"({"seed_password_base64":"Zg==junk"})", nullptr}
  };
  for (const auto& [json, expected_password] : cases)
  {
    SCOPED_TRACE(json);
    export_rpc::request req{};
    ASSERT_TRUE(epee::serialization::load_t_from_json(req, json));
    export_rpc::response res{};
    epee::json_rpc::error error{};
    if (expected_password)
    {
      ASSERT_TRUE(rpc.on_getwallet_restore_info(req, res, error, ctx));
      EXPECT_TRUE(res.seed_phrase == acc.get_seed_phrase(expected_password));
      continue;
    }
    ASSERT_FALSE(rpc.on_getwallet_restore_info(req, res, error, ctx));
    EXPECT_EQ(WALLET_RPC_ERROR_CODE_WRONG_ARGUMENT, error.code);
    EXPECT_TRUE(res.seed_phrase.empty());
    EXPECT_TRUE(res.derivation_secret.empty());
  }
}

TEST(wallet, encrypt_buffer)
{
  account_base acc;
  acc.generate();
  
  tools::wallet2 wallet;
  wallet.assign_account(acc);

  std::string message = get_random_text(129);
  std::string ciphertext;
  ASSERT_TRUE(wallet.encrypt_buffer(message, ciphertext)) << "encryption failed";

  std::string decrypted_message;
  ASSERT_TRUE(wallet.decrypt_buffer(ciphertext, decrypted_message)) << "decryption failed";

  ASSERT_EQ(message, decrypted_message);


  // another acc, same message
  acc.generate();
  wallet.assign_account(acc);

  std::string ciphertext2;
  ASSERT_TRUE(wallet.encrypt_buffer(message, ciphertext2)) << "encryption2 failed";
  ASSERT_NE(ciphertext, ciphertext2);

  std::string decrypted_message2;
  ASSERT_TRUE(wallet.decrypt_buffer(ciphertext2, decrypted_message2)) << "decryption2 failed";

  ASSERT_EQ(message, decrypted_message2);

  // 1 bytes message
  message = "A";
  ASSERT_TRUE(wallet.encrypt_buffer(message, ciphertext)) << "encryption failed";
  ASSERT_TRUE(wallet.decrypt_buffer(ciphertext, decrypted_message)) << "decryption failed";
  ASSERT_EQ(message, decrypted_message);

  // 0 bytes message
  message = "";
  ASSERT_TRUE(wallet.encrypt_buffer(message, ciphertext)) << "encryption failed";
  ASSERT_TRUE(wallet.decrypt_buffer(ciphertext, decrypted_message)) << "decryption failed";
  ASSERT_EQ(message, decrypted_message);
}

// Same wallet + same plaintext must produce different ciphertexts
TEST(wallet, encrypt_buffer_nonce_is_fresh_per_call)
{
  account_base acc;
  acc.generate();
  tools::wallet2 wallet;
  wallet.assign_account(acc);

  std::string message = get_random_text(64);

  std::string ct1, ct2;
  ASSERT_TRUE(wallet.encrypt_buffer(message, ct1));
  ASSERT_TRUE(wallet.encrypt_buffer(message, ct2));
  ASSERT_NE(ct1, ct2) << "two encryptions of the same plaintext under the same key produced identical ciphertext";

  std::string pt1, pt2;
  ASSERT_TRUE(wallet.decrypt_buffer(ct1, pt1));
  ASSERT_TRUE(wallet.decrypt_buffer(ct2, pt2));
  ASSERT_EQ(message, pt1);
  ASSERT_EQ(message, pt2);
}

// Ciphertext produced by one wallet must not decrypt under a different wallet's key
TEST(wallet, decrypt_buffer_rejects_other_wallets_ciphertext)
{
  account_base acc1, acc2;
  acc1.generate();
  acc2.generate();

  tools::wallet2 wallet1, wallet2;
  wallet1.assign_account(acc1);
  wallet2.assign_account(acc2);

  std::string ct;
  ASSERT_TRUE(wallet1.encrypt_buffer(get_random_text(100), ct));

  std::string pt;
  ASSERT_FALSE(wallet2.decrypt_buffer(ct, pt)) << "ciphertext from wallet1 unexpectedly decrypted under wallet2's key";
}

// must reject any single-bit modification of the ciphertext blob.
TEST(wallet, decrypt_buffer_detects_tampering)
{
  account_base acc;
  acc.generate();
  tools::wallet2 wallet;
  wallet.assign_account(acc);

  std::string message = get_random_text(128);
  std::string ct;
  ASSERT_TRUE(wallet.encrypt_buffer(message, ct));
  ASSERT_GE(ct.size(), 16u);

  std::string pt;

  // tail bit flip (inside encrypted_data - most likely inside the embedded MAC).
  std::string ct_tampered = ct;
  ct_tampered[ct_tampered.size() - 1] ^= 0x01;
  ASSERT_FALSE(wallet.decrypt_buffer(ct_tampered, pt)) << "tail tampering not detected";

  // middle bit flip (likely iv_nonce or encrypted_data body).
  ct_tampered = ct;
  ct_tampered[ct_tampered.size() / 2] ^= 0x80;
  ASSERT_FALSE(wallet.decrypt_buffer(ct_tampered, pt)) << "middle tampering not detected";

  // head bit flip (magic number byte 0). Should be rejected before MAC even
  // runs, by the explicit magic-number check.
  ct_tampered = ct;
  ct_tampered[0] ^= 0x01;
  ASSERT_FALSE(wallet.decrypt_buffer(ct_tampered, pt)) << "magic-number corruption not detected";
}

// Truncation, empty input, and arbitrary garbage must be rejected without crashing
TEST(wallet, decrypt_buffer_rejects_malformed_input)
{
  account_base acc;
  acc.generate();
  tools::wallet2 wallet;
  wallet.assign_account(acc);

  std::string message = get_random_text(64);
  std::string ct;
  ASSERT_TRUE(wallet.encrypt_buffer(message, ct));
  ASSERT_GE(ct.size(), 16u);

  std::string pt;

  // truncate the last byte.
  ASSERT_FALSE(wallet.decrypt_buffer(ct.substr(0, ct.size() - 1), pt)) << "1-byte truncation accepted";

  // truncate enough to drop the embedded 16-byte MAC plus more - should hit
  // either deserialize failure or the explicit "too small data buffer" guard.
  ASSERT_FALSE(wallet.decrypt_buffer(ct.substr(0, ct.size() / 2), pt)) << "half-truncation accepted";

  // empty input.
  ASSERT_FALSE(wallet.decrypt_buffer(std::string(), pt)) << "empty ciphertext accepted";

  // arbitrary garbage of similar length.
  ASSERT_FALSE(wallet.decrypt_buffer(get_random_text(ct.size()), pt)) << "random garbage accepted as ciphertext";

  // garbage that happens to share the magic-number prefix should still fail at
  // either deserialization or the MAC step.
  std::string garbage_with_magic = ct.substr(0, 4) + get_random_text(ct.size() - 4);
  ASSERT_FALSE(wallet.decrypt_buffer(garbage_with_magic, pt)) << "magic-prefixed garbage accepted";
}

// Round-trip a payload large enough to exercise multi-block chacha20 and a
// non-trivial keccak input
TEST(wallet, encrypt_buffer_large_payload_round_trip)
{
  account_base acc;
  acc.generate();
  tools::wallet2 wallet;
  wallet.assign_account(acc);

  std::string message = get_random_text(64 * 1024); // 64 KiB
  std::string ct;
  ASSERT_TRUE(wallet.encrypt_buffer(message, ct));
  ASSERT_GT(ct.size(), message.size()); // header + MAC must add bytes

  std::string pt;
  ASSERT_TRUE(wallet.decrypt_buffer(ct, pt));
  ASSERT_EQ(message, pt);
}

TEST(wallet, decrypt_buffer_legacy_round_trip_and_isolation_from_new_path)
{
  account_base acc;
  acc.generate();
  tools::wallet2 wallet;
  wallet.assign_account(acc);

  std::string message = get_random_text(200);

  // produce legacy-format ciphertext directly using the same primitive the old
  // encrypt_buffer used.
  std::string legacy_ct = message;
  crypto::chacha_crypt_legacy(legacy_ct, acc.get_keys().view_secret_key);
  ASSERT_NE(legacy_ct, message); // sanity: encryption actually changed the bytes

  std::string pt;
  ASSERT_TRUE(wallet.decrypt_buffer_legacy(legacy_ct, pt));
  ASSERT_EQ(message, pt);

  // legacy ciphertext must not be silently accepted by the new decrypt path -
  // it has no magic/version framing.
  std::string pt_new;
  ASSERT_FALSE(wallet.decrypt_buffer(legacy_ct, pt_new)) << "legacy ciphertext unexpectedly accepted by new decrypt_buffer";
}

TEST(wallet, rpc_rejects_oversized_alias_comment_before_daemon_lookup)
{
  account_base acc;
  acc.generate();
  auto wallet = std::make_shared<tools::wallet2>();
  wallet->assign_account(acc);
  wallet->set_core_proxy(std::make_shared<tools::i_core_proxy>()); // all daemon lookups fail
  tools::wallet_rpc_server rpc(wallet);
  tools::wallet_rpc_server::connection_context ctx{};

  tools::wallet_public::COMMAND_RPC_REGISTER_ALIAS::request register_req{};
  register_req.al.alias = "alicealice";
  register_req.al.details.address = acc.get_public_address_str();
  register_req.al.details.comment = std::string(ALIAS_COMMENT_MAX_SIZE_BYTES - 1, 'a') + "\xC3\xA9"; // U+00E9 takes two bytes
  tools::wallet_public::COMMAND_RPC_REGISTER_ALIAS::response register_res{};
  epee::json_rpc::error register_error{};
  ASSERT_FALSE(rpc.on_register_alias(register_req, register_res, register_error, ctx));
  EXPECT_EQ(WALLET_RPC_ERROR_CODE_WRONG_ARGUMENT, register_error.code);

  tools::wallet_public::COMMAND_RPC_UPDATE_ALIAS::request update_req{};
  update_req.al = register_req.al;
  tools::wallet_public::COMMAND_RPC_UPDATE_ALIAS::response update_res{};
  epee::json_rpc::error update_error{};
  ASSERT_FALSE(rpc.on_update_alias(update_req, update_res, update_error, ctx));
  EXPECT_EQ(WALLET_RPC_ERROR_CODE_WRONG_ARGUMENT, update_error.code);
}

TEST(wallet, rpc_sign_message)
{
  // setup wallet
  account_base acc;
  acc.generate();
  std::shared_ptr<tools::wallet2> wallet_ptr = std::make_shared<tools::wallet2>();
  wallet_ptr->assign_account(acc);

  // wallet RPC server
  tools::wallet_rpc_server wallet_rpc(wallet_ptr);
  epee::json_rpc::error je;
  tools::wallet_rpc_server::connection_context cntx;

  // core RPC server
  currency::core core(nullptr);
  t_currency_protocol_handler<currency::core> cprotocol(core, nullptr);
  core.set_currency_protocol(&cprotocol);
  nodetool::node_server<t_currency_protocol_handler<currency::core> > dummy_p2p(cprotocol);
  bc_services::bc_offers_service dummy_bc(nullptr);
  core_rpc_server core_rpc(core, dummy_p2p, dummy_bc);
  core_rpc.set_ignore_connectivity_status(true); 
  core_rpc.set_enabled_admin_api(true);

  std::string message = get_random_text(200);
  
  // happy-path
  tools::wallet_public::COMMAND_SIGN_MESSAGE::request sign_req{};
  sign_req.buff = message;
  tools::wallet_public::COMMAND_SIGN_MESSAGE::response sign_res{};

  ASSERT_TRUE(wallet_rpc.on_sign_message(sign_req, sign_res, je, cntx));
  ASSERT_EQ(sign_res.pkey, acc.get_public_address().spend_public_key);

  COMMAND_VALIDATE_SIGNATURE::request val_req{};
  val_req.buff = message;
  val_req.pkey = sign_res.pkey;
  val_req.sig = sign_res.sig;
  COMMAND_VALIDATE_SIGNATURE::response val_res{};
  ASSERT_TRUE(core_rpc.on_validate_signature(val_req, val_res, je, cntx));
  ASSERT_EQ(val_res.status, API_RETURN_CODE_OK) << "normal signature wasn't accepted";
  ASSERT_EQ(val_res.sig_format, "v2");

  // legacy sig (no domain separation)
  crypto::signature legacy_sig{};
  crypto::hash h = crypto::cn_fast_hash(message.data(), message.size());
  crypto::generate_signature(h, acc.get_keys().account_address.spend_public_key, acc.get_keys().spend_secret_key, legacy_sig);
  val_req.sig = legacy_sig;
  ASSERT_TRUE(core_rpc.on_validate_signature(val_req, val_res, je, cntx));
  ASSERT_EQ(val_res.status, API_RETURN_CODE_OK) << "legacy signature wasn't accepted";
  ASSERT_EQ(val_res.sig_format, "legacy");

  // trivially invalid sig
  crypto::signature invalid_sig{};
  invalid_sig.c.data[0] = (char)137; // inverse fine structure
  val_req.sig = invalid_sig;
  ASSERT_TRUE(core_rpc.on_validate_signature(val_req, val_res, je, cntx));
  ASSERT_NE(val_res.status, API_RETURN_CODE_OK) << "trivially invalid signature was accepted";
  ASSERT_EQ(val_res.sig_format, "");

  // alias path with no aliases registered (no core init) -- must reject
  val_req.alias = "fine";
  val_req.pkey = null_pkey;
  val_req.sig = legacy_sig;
  ASSERT_TRUE(core_rpc.on_validate_signature(val_req, val_res, je, cntx));
  ASSERT_NE(val_res.status, API_RETURN_CODE_OK) << "request unexpectedly accepted despite alias->pkey lookup having no candidate";
  ASSERT_EQ(val_res.sig_format, "");

  // valid sig, no pkey, no alias -- request must be rejected
  val_req.alias = "";
  val_req.pkey = null_pkey;
  val_req.sig = legacy_sig;
  ASSERT_TRUE(core_rpc.on_validate_signature(val_req, val_res, je, cntx));
  ASSERT_NE(val_res.status, API_RETURN_CODE_OK) << "no pkey with valid signature was accepted";
  ASSERT_EQ(val_res.sig_format, "");

  // both pkey and alias -- pkey wins, alias ignored
  val_req.alias = "anything";
  val_req.pkey = sign_res.pkey;
  val_req.sig = sign_res.sig;
  val_req.buff = message;
  ASSERT_TRUE(core_rpc.on_validate_signature(val_req, val_res, je, cntx));
  ASSERT_EQ(val_res.status, API_RETURN_CODE_OK) << "pkey-provided path didn't ignore alias";
  ASSERT_EQ(val_res.sig_format, "v2");

  // data mismatch -- sig over `message`, validate against different buff
  val_req.alias = "";
  val_req.buff = message + 'X';
  val_req.pkey = sign_res.pkey;
  val_req.sig = sign_res.sig;
  ASSERT_TRUE(core_rpc.on_validate_signature(val_req, val_res, je, cntx));
  ASSERT_NE(val_res.status, API_RETURN_CODE_OK) << "signature accepted for different message";
  ASSERT_EQ(val_res.sig_format, "");

  // binary input -- random bytes incl. NULs and high-bit
  std::string binary_message(200, '\0');
  crypto::generate_random_bytes(binary_message.size(), &binary_message[0]);
  sign_req.buff = binary_message;
  ASSERT_TRUE(wallet_rpc.on_sign_message(sign_req, sign_res, je, cntx));
  val_req.alias = "";
  val_req.buff = binary_message;
  val_req.pkey = sign_res.pkey;
  val_req.sig = sign_res.sig;
  ASSERT_TRUE(core_rpc.on_validate_signature(val_req, val_res, je, cntx));
  ASSERT_EQ(val_res.status, API_RETURN_CODE_OK) << "binary message v2 signature wasn't accepted";
  ASSERT_EQ(val_res.sig_format, "v2");
}
