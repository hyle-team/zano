// Copyright (c) 2026 Zano Project
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "gtest/gtest.h"
#include <boost/optional.hpp>
#include "crypto/pq.h"
#include "serialization/keyvalue_serialization.h"
#include "storages/portable_storage_template_helper.h"

namespace
{
  template<size_t N>
  struct test_pod
  {
    uint8_t data[N];
  };

  template<size_t N>
  test_pod<N - 1> pod_from_str(const char (&s)[N])
  {
    test_pod<N - 1> p{};
    memcpy(p.data, s, N - 1);
    return p;
  }

  template<class t_pod>
  t_pod make_pattern_pod(uint8_t seed)
  {
    t_pod p{};
    for (size_t i = 0; i < sizeof p.data; ++i)
      p.data[i] = static_cast<uint8_t>(seed + i * 37);
    return p;
  }

  template<class t_pod>
  bool pod_eq(const t_pod& a, const t_pod& b)
  {
    return memcmp(&a, &b, sizeof a) == 0;
  }

  struct kv_base64_test_struct
  {
    crypto::slh_dsa_public_key pk{};
    std::optional<crypto::slh_dsa_signature> opt_sig;

    BEGIN_KV_SERIALIZE_MAP()
      KV_SERIALIZE_POD_AS_BASE64_STRING(pk)
      KV_SERIALIZE_POD_AS_BASE64_STRING(opt_sig)
    END_KV_SERIALIZE_MAP()
  };

  struct kv_base64_blob_struct
  {
    std::string blob;

    BEGIN_KV_SERIALIZE_MAP()
      KV_SERIALIZE_BLOB_AS_BASE64_STRING(blob)
    END_KV_SERIALIZE_MAP()
  };

  struct kv_base64_blob_raw_struct
  {
    std::string blob;

    BEGIN_KV_SERIALIZE_MAP()
      KV_SERIALIZE(blob)
    END_KV_SERIALIZE_MAP()
  };

  std::string make_all_bytes_blob()
  {
    std::string b;
    for (size_t i = 0; i < 256; ++i)
      b += static_cast<char>(i);
    return b;
  }

  // same field names, read as plain strings to see the wire value
  struct kv_base64_raw_struct
  {
    std::string pk;
    std::string opt_sig;

    BEGIN_KV_SERIALIZE_MAP()
      KV_SERIALIZE(pk)
      KV_SERIALIZE(opt_sig)
    END_KV_SERIALIZE_MAP()
  };
}

TEST(kv_serialization_base64, rfc4648_vectors)
{
  EXPECT_EQ("Zg==",     epee::transform_t_pod_to_base64_str(pod_from_str("f")));
  EXPECT_EQ("Zm8=",     epee::transform_t_pod_to_base64_str(pod_from_str("fo")));
  EXPECT_EQ("Zm9v",     epee::transform_t_pod_to_base64_str(pod_from_str("foo")));
  EXPECT_EQ("Zm9vYmFy", epee::transform_t_pod_to_base64_str(pod_from_str("foobar")));

  EXPECT_TRUE(pod_eq(pod_from_str("f"),      epee::transform_base64_str_to_t_pod<test_pod<1>>("Zg==")));
  EXPECT_TRUE(pod_eq(pod_from_str("fo"),     epee::transform_base64_str_to_t_pod<test_pod<2>>("Zm8=")));
  EXPECT_TRUE(pod_eq(pod_from_str("foo"),    epee::transform_base64_str_to_t_pod<test_pod<3>>("Zm9v")));
  EXPECT_TRUE(pod_eq(pod_from_str("foobar"), epee::transform_base64_str_to_t_pod<test_pod<6>>("Zm9vYmFy")));
}

TEST(kv_serialization_base64, pq_types_roundtrip)
{
  const crypto::slh_dsa_public_key pk = make_pattern_pod<crypto::slh_dsa_public_key>(1);
  const std::string pk_b64 = epee::transform_t_pod_to_base64_str(pk);
  EXPECT_EQ(44, pk_b64.size()); // 4 * ceil(32 / 3)
  EXPECT_TRUE(pod_eq(pk, epee::transform_base64_str_to_t_pod<crypto::slh_dsa_public_key>(pk_b64)));

  const crypto::slh_dsa_signature sig = make_pattern_pod<crypto::slh_dsa_signature>(2);
  const std::string sig_b64 = epee::transform_t_pod_to_base64_str(sig);
  EXPECT_EQ(10476, sig_b64.size()); // 4 * ceil(7856 / 3)
  EXPECT_TRUE(pod_eq(sig, epee::transform_base64_str_to_t_pod<crypto::slh_dsa_signature>(sig_b64)));
}

TEST(kv_serialization_base64, empty_string)
{
  EXPECT_TRUE(pod_eq(crypto::slh_dsa_public_key{}, epee::transform_base64_str_to_t_pod<crypto::slh_dsa_public_key>("")));
  EXPECT_FALSE(epee::transform_base64_str_to_t_pod<std::optional<crypto::slh_dsa_public_key>>("").has_value());
  EXPECT_FALSE(epee::transform_base64_str_to_t_pod<boost::optional<crypto::slh_dsa_public_key>>("").has_value());
}

TEST(kv_serialization_base64, optional)
{
  const crypto::slh_dsa_public_key pk = make_pattern_pod<crypto::slh_dsa_public_key>(3);
  const std::string pk_b64 = epee::transform_t_pod_to_base64_str(pk);

  EXPECT_EQ("", epee::transform_t_pod_to_base64_str(std::optional<crypto::slh_dsa_public_key>{}));
  EXPECT_EQ("", epee::transform_t_pod_to_base64_str(boost::optional<crypto::slh_dsa_public_key>{}));
  EXPECT_EQ(pk_b64, epee::transform_t_pod_to_base64_str(std::optional<crypto::slh_dsa_public_key>{pk}));
  EXPECT_EQ(pk_b64, epee::transform_t_pod_to_base64_str(boost::optional<crypto::slh_dsa_public_key>{pk}));

  const auto std_opt = epee::transform_base64_str_to_t_pod<std::optional<crypto::slh_dsa_public_key>>(pk_b64);
  ASSERT_TRUE(std_opt.has_value());
  EXPECT_TRUE(pod_eq(pk, *std_opt));

  const auto boost_opt = epee::transform_base64_str_to_t_pod<boost::optional<crypto::slh_dsa_public_key>>(pk_b64);
  ASSERT_TRUE(boost_opt.has_value());
  EXPECT_TRUE(pod_eq(pk, *boost_opt));
}

TEST(kv_serialization_base64, wrong_size_throws)
{
  const std::string short_b64 = epee::transform_t_pod_to_base64_str(make_pattern_pod<test_pod<31>>(4));
  const std::string long_b64  = epee::transform_t_pod_to_base64_str(make_pattern_pod<test_pod<33>>(5));

  EXPECT_THROW(epee::transform_base64_str_to_t_pod<crypto::slh_dsa_public_key>(short_b64), std::runtime_error);
  EXPECT_THROW(epee::transform_base64_str_to_t_pod<crypto::slh_dsa_public_key>(long_b64), std::runtime_error);
  EXPECT_THROW(epee::transform_base64_str_to_t_pod<std::optional<crypto::slh_dsa_public_key>>(short_b64), std::runtime_error);
  EXPECT_THROW(epee::transform_base64_str_to_t_pod<boost::optional<crypto::slh_dsa_public_key>>(long_b64), std::runtime_error);
  EXPECT_THROW(epee::transform_base64_str_to_t_pod<test_pod<6>>("Zm9v!mFy"), std::runtime_error); // base64_decode stops at the first non-alphabet char
}

TEST(kv_serialization_base64, macro_json_roundtrip)
{
  kv_base64_test_struct s{};
  s.pk = make_pattern_pod<crypto::slh_dsa_public_key>(6);
  s.opt_sig = make_pattern_pod<crypto::slh_dsa_signature>(7);
  const std::string json = epee::serialization::store_t_to_json(s);

  kv_base64_raw_struct raw{};
  ASSERT_TRUE(epee::serialization::load_t_from_json(raw, json));
  EXPECT_EQ(epee::transform_t_pod_to_base64_str(s.pk), raw.pk);
  EXPECT_EQ(epee::transform_t_pod_to_base64_str(*s.opt_sig), raw.opt_sig);

  kv_base64_test_struct loaded{};
  ASSERT_TRUE(epee::serialization::load_t_from_json(loaded, json));
  EXPECT_TRUE(pod_eq(s.pk, loaded.pk));
  ASSERT_TRUE(loaded.opt_sig.has_value());
  EXPECT_TRUE(pod_eq(*s.opt_sig, *loaded.opt_sig));
}

TEST(kv_serialization_base64, macro_empty_optional)
{
  kv_base64_test_struct s{};
  const std::string json = epee::serialization::store_t_to_json(s);

  kv_base64_raw_struct raw{};
  ASSERT_TRUE(epee::serialization::load_t_from_json(raw, json));
  EXPECT_EQ("", raw.opt_sig);

  kv_base64_test_struct loaded{};
  loaded.opt_sig = make_pattern_pod<crypto::slh_dsa_signature>(8);
  ASSERT_TRUE(epee::serialization::load_t_from_json(loaded, json));
  EXPECT_FALSE(loaded.opt_sig.has_value());
}

TEST(kv_serialization_base64, macro_rejects_wrong_size)
{
  kv_base64_raw_struct raw{};
  raw.pk = epee::transform_t_pod_to_base64_str(make_pattern_pod<test_pod<31>>(9));
  const std::string json = epee::serialization::store_t_to_json(raw);

  kv_base64_test_struct loaded{};
  EXPECT_FALSE(epee::serialization::load_t_from_json(loaded, json));
}

TEST(kv_serialization_base64, blob_rfc4648_vectors)
{
  EXPECT_EQ("",         epee::transfrom_binbuf_to_base64(""));
  EXPECT_EQ("Zg==",     epee::transfrom_binbuf_to_base64("f"));
  EXPECT_EQ("Zm8=",     epee::transfrom_binbuf_to_base64("fo"));
  EXPECT_EQ("Zm9v",     epee::transfrom_binbuf_to_base64("foo"));
  EXPECT_EQ("Zm9vYmFy", epee::transfrom_binbuf_to_base64("foobar"));

  EXPECT_EQ("",       epee::transform_base64_to_binbuf(""));
  EXPECT_EQ("f",      epee::transform_base64_to_binbuf("Zg=="));
  EXPECT_EQ("fo",     epee::transform_base64_to_binbuf("Zm8="));
  EXPECT_EQ("foo",    epee::transform_base64_to_binbuf("Zm9v"));
  EXPECT_EQ("foobar", epee::transform_base64_to_binbuf("Zm9vYmFy"));
}

TEST(kv_serialization_base64, blob_all_bytes_roundtrip)
{
  const std::string blob = make_all_bytes_blob();
  const std::string b64 = epee::transfrom_binbuf_to_base64(blob);
  EXPECT_EQ(344, b64.size()); // 4 * ceil(256 / 3)
  EXPECT_EQ(blob, epee::transform_base64_to_binbuf(b64));
}

TEST(kv_serialization_base64, blob_macro_json_roundtrip)
{
  kv_base64_blob_struct s{};
  s.blob = make_all_bytes_blob();
  const std::string json = epee::serialization::store_t_to_json(s);

  kv_base64_blob_raw_struct raw{};
  ASSERT_TRUE(epee::serialization::load_t_from_json(raw, json));
  EXPECT_EQ(epee::transfrom_binbuf_to_base64(s.blob), raw.blob);

  kv_base64_blob_struct loaded{};
  ASSERT_TRUE(epee::serialization::load_t_from_json(loaded, json));
  EXPECT_EQ(s.blob, loaded.blob);
}

TEST(kv_serialization_base64, blob_macro_empty)
{
  kv_base64_blob_struct s{};
  const std::string json = epee::serialization::store_t_to_json(s);

  kv_base64_blob_raw_struct raw{};
  ASSERT_TRUE(epee::serialization::load_t_from_json(raw, json));
  EXPECT_EQ("", raw.blob);

  kv_base64_blob_struct loaded{};
  loaded.blob = "foo";
  ASSERT_TRUE(epee::serialization::load_t_from_json(loaded, json));
  EXPECT_EQ("", loaded.blob);
}

TEST(kv_serialization_base64, blob_invalid_input_truncates)
{
  EXPECT_EQ("foo", epee::transform_base64_to_binbuf("Zm9v!mFy"));
  EXPECT_EQ("foo", epee::transform_base64_to_binbuf("Zm9v\nYmFy"));
  EXPECT_EQ("foo", epee::transform_base64_to_binbuf("Zm9v-_8="));   // base64url alphabet is not accepted
  EXPECT_EQ("f",   epee::transform_base64_to_binbuf("Zg==Zm9v"));
  EXPECT_EQ("foo", epee::transform_base64_to_binbuf("Zm9vY"));      // a lone trailing char yields no byte
  EXPECT_EQ("f",   epee::transform_base64_to_binbuf("Zg"));
  EXPECT_EQ("fo",  epee::transform_base64_to_binbuf("Zm8"));
  EXPECT_EQ("",    epee::transform_base64_to_binbuf("!Zm9v"));
  EXPECT_EQ("",    epee::transform_base64_to_binbuf("===="));
}

TEST(kv_serialization_base64, blob_macro_invalid_input_truncates)
{
  kv_base64_blob_raw_struct raw{};
  raw.blob = "Zm9v!mFy";
  const std::string json = epee::serialization::store_t_to_json(raw);

  kv_base64_blob_struct loaded{};
  ASSERT_TRUE(epee::serialization::load_t_from_json(loaded, json));
  EXPECT_EQ("foo", loaded.blob);
}

TEST(kv_serialization_base64, pod_invalid_input_accepted_if_size_matches)
{
  EXPECT_TRUE(pod_eq(pod_from_str("foobar"), epee::transform_base64_str_to_t_pod<test_pod<6>>("Zm9vYmFy!garbage")));
  EXPECT_TRUE(pod_eq(pod_from_str("f"),      epee::transform_base64_str_to_t_pod<test_pod<1>>("Zg")));
  EXPECT_TRUE(pod_eq(pod_from_str("fo"),     epee::transform_base64_str_to_t_pod<test_pod<2>>("Zm8")));

  kv_base64_raw_struct raw{};
  raw.pk = epee::transform_t_pod_to_base64_str(make_pattern_pod<crypto::slh_dsa_public_key>(10)) + "!garbage";
  const std::string json = epee::serialization::store_t_to_json(raw);

  kv_base64_test_struct loaded{};
  ASSERT_TRUE(epee::serialization::load_t_from_json(loaded, json));
  EXPECT_TRUE(pod_eq(make_pattern_pod<crypto::slh_dsa_public_key>(10), loaded.pk));
}
