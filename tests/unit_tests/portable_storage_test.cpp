#include <algorithm>
#include <sstream>
#include <utility>
#include <vector>
#include <boost/property_tree/json_parser.hpp>
#include "gtest/gtest.h"
#define UTF_CPP_CPLUSPLUS 201703L
#include "common/utf8.h"
#include "string_tools.h"
#include "epee/include/serialization/keyvalue_serialization.h"
#include "epee/include/storages/portable_storage_template_helper.h"

// output of the 2.2.3.609 JSON writer for bytes 00..FF
static const std::string g_json_released_writer_256(R"string(\u0000\u0001\u0002\u0003\u0004\u0005\u0006\u0007\b\t\n\u000b\f\r\u000e\u000f\u0010\u0011\u0012\u0013\u0014\u0015\u0016\u0017\u0018\u0019\u001a\u001b\u001c\u001d\u001e\u001f)string" " !\\\"#$%&'()*+,-.\\/0123456789:;<=>?@ABCDEFGHIJKLMNOPQRSTUVWXYZ[\\\\]^_`abcdefghijklmnopqrstuvwxyz{|}~\x7f\x80\x81\x82\x83\x84\x85\x86\x87\x88\x89\x8a\x8b\x8c\x8d\x8e\x8f\x90\x91\x92\x93\x94\x95\x96\x97\x98\x99\x9a\x9b\x9c\x9d\x9e\x9f\xa0\xa1\xa2\xa3\xa4\xa5\xa6\xa7\xa8\xa9\xaa\xab\xac\xad\xae\xaf\xb0\xb1\xb2\xb3\xb4\xb5\xb6\xb7\xb8\xb9\xba\xbb\xbc\xbd\xbe\xbf\xc0\xc1\xc2\xc3\xc4\xc5\xc6\xc7\xc8\xc9\xca\xcb\xcc\xcd\xce\xcf\xd0\xd1\xd2\xd3\xd4\xd5\xd6\xd7\xd8\xd9\xda\xdb\xdc\xdd\xde\xdf\xe0\xe1\xe2\xe3\xe4\xe5\xe6\xe7\xe8\xe9\xea\xeb\xec\xed\xee\xef\xf0\xf1\xf2\xf3\xf4\xf5\xf6\xf7\xf8\xf9\xfa\xfb\xfc\xfd\xfe\xff");

struct test_struct_1
{
  std::string str;

  BEGIN_KV_SERIALIZE_MAP()
    KV_SERIALIZE(str)
  END_KV_SERIALIZE_MAP()
};

struct test_pod_32
{
  unsigned char data[32];
};

struct test_struct_blob
{
  test_pod_32 blob;

  BEGIN_KV_SERIALIZE_MAP()
    KV_SERIALIZE_VAL_POD_AS_BLOB(blob)
  END_KV_SERIALIZE_MAP()
};

static std::string json_escape(const std::string& bytes)
{
  return epee::misc_utils::parse::transform_to_json_escape_sequence(bytes);
}

static std::string json_unescape(const std::string& escaped)
{
  const std::string token = '"' + escaped + '"';
  std::string result;
  auto it = token.cbegin();
  epee::misc_utils::parse::match_string2(it, token.cend(), result);
  EXPECT_TRUE(it == token.cend() - 1);
  return result;
}

static std::string json_document(const std::string& escaped)
{
  return "{\r\n  \"str\": \"" + escaped + "\"\r\n}";
}

// "str" as seen by a JSON parser that knows nothing about \xHH markers
static std::string standard_reader(const std::string& json)
{
  std::istringstream stream(json);
  boost::property_tree::ptree tree;
  boost::property_tree::read_json(stream, tree);
  return tree.get<std::string>("str");
}

TEST(portable_storage_tests, json_string_to_uint64_with_whitespace)
{
  epee::serialization::portable_storage storage;
  uint64_t amount = 0;
  ASSERT_TRUE(storage.load_from_json(R"({"amount":" \t10\r\n "})"));
  ASSERT_TRUE(storage.get_value("amount", amount, nullptr));
  EXPECT_EQ(10u, amount);

  for (const char* json : {R"({"amount":"10 5"})", R"({"amount":" 10.5 "})", R"({"amount":" \t "})"})
  {
    SCOPED_TRACE(json);
    ASSERT_TRUE(storage.load_from_json(json));
    EXPECT_THROW(storage.get_value("amount", amount, nullptr), std::runtime_error);
  }
}

TEST(portable_storage_tests, json_string_escaping)
{
  const std::pair<std::string, std::string> cases[] = {
    {"", ""},
    {" !#$%&'()*+,-./09:;<=>?@AZ[]^_`az{|}~", " !#$%&'()*+,-./09:;<=>?@AZ[]^_`az{|}~"},
    {"\"/", R"(\"/)"},
    {R"(\\)", R"(\\\\)"},
    {R"(https:\/\/)", R"(https:\\/\\/)"},
    {std::string("\0\t\n\r\x1F\x7F", 6), R"(\u0000\u0009\u000A\u000D\u001F\u007F)"},
    // valid UTF-8: the first and the last code point of each encoded length, both sides of the surrogate range
    {"\xC2\x80\xDF\xBF", R"(\u0080\u07FF)"},
    {"\xE0\xA0\x80\xEF\xBF\xBF", R"(\u0800\uFFFF)"},
    {"\xED\x9F\xBF\xEE\x80\x80", R"(\uD7FF\uE000)"},
    {"\xF0\x90\x80\x80\xF4\x8F\xBF\xBF", R"(\uD800\uDC00\uDBFF\uDFFF)"},
    {"\xC2\xA6", R"(\u00A6)"},
    {"\xF0\x9F\x98\x80", R"(\uD83D\uDE00)"},
    // not UTF-8: a stray byte, truncated sequences, overlongs, a surrogate, a value above U+10FFFF
    {"\xA6", R"(\\xA6)"},
    {"\xC2\xA6\xA6", R"(\u00A6\\xA6)"},
    {"\xE2\x82", R"(\\xE2\\x82)"},
    {"\xF0\x9F\x98", R"(\\xF0\\x9F\\x98)"},
    {"\xC0\xAF", R"(\\xC0\\xAF)"},
    {"\xE0\x9F\xBF", R"(\\xE0\\x9F\\xBF)"},
    {"\xED\xA0\x80", R"(\\xED\\xA0\\x80)"},
    {"\xF4\x90\x80\x80", R"(\\xF4\\x90\\x80\\x80)"},
    // text that reads as a marker gets its backslash spelled as \x5C
    {R"(\xA6)", R"(\\x5CxA6)"},
    {R"(\\xA6)", R"(\\\\x5CxA6)"},
    {R"(\\\xA6)", R"(\\\\\\x5CxA6)"},
    {R"(\x00\xa6\xAf\xA6F)", R"(\\x5Cx00\\x5Cxa6\\x5CxAf\\x5CxA6F)"},
    {std::string(R"(\x5C)") + "\xA6", R"(\\x5Cx5C\\xA6)"},
    // a backslash that does not start a marker is only JSON-escaped
    {R"(\xZZ)", R"(\\xZZ)"},
    {R"(\X41\xA\xG1\)", R"(\\X41\\xA\\xG1\\)"},
    {"\\\xA6", R"(\\\\xA6)"},
    {"\\\\\xA6", R"(\\\\\\xA6)"},
    {std::string(R"(\x)") + "\xEF\xBC\xA1" + "6", R"(\\x\uFF216)"}
  };
  for (const auto& [bytes, escaped] : cases)
  {
    SCOPED_TRACE(escaped);
    test_struct_1 sent{}, received{};
    sent.str = bytes;
    const std::string json = epee::serialization::store_t_to_json(sent);
    ASSERT_EQ(json_document(escaped), json);
    ASSERT_NO_THROW(standard_reader(json));
    ASSERT_TRUE(epee::serialization::load_t_from_json(received, json));
    ASSERT_EQ(bytes, received.str);
  }
}

TEST(portable_storage_tests, json_string_escaping_single_bytes)
{
  static const char hex[] = "0123456789ABCDEF";
  for (unsigned b = 0; b < 256; ++b)
  {
    const std::string digits{hex[b >> 4], hex[b & 0xf]};
    SCOPED_TRACE(digits);
    std::string expected(1, static_cast<char>(b));
    if (b < 0x20 || b == 0x7f)
      expected = "\\u00" + digits;
    else if (b >= 0x80)
      expected = "\\\\x" + digits;
    else if (b == '"' || b == '\\')
      expected.insert(0, 1, '\\');
    EXPECT_EQ(expected, json_escape(std::string(1, static_cast<char>(b))));
  }
}

TEST(portable_storage_tests, json_string_unescaping_match_string2)
{
  const std::pair<std::string, std::string> cases[] = {
    {"", ""},
    {R"(\b\f\n\r\t\"\\\/)", "\b\f\n\r\t\"\\/"},
    {R"(it\'s\vok)", "it's\vok"},
    // an unknown escape loses its backslash
    {R"(a\qb)", "aqb"},
    {std::string("\\") + "\xC3\xA8", "\xC3\xA8"},
    {R"(\u0000)", std::string(1, '\0')},
    {R"(\u0041\u007F)", "A\x7F"},
    {R"(\u0080\u07FF)", "\xC2\x80\xDF\xBF"},
    {R"(\u00e8\u00E8)", "\xC3\xA8\xC3\xA8"},
    {R"(\u0800\uFFFF)", "\xE0\xA0\x80\xEF\xBF\xBF"},
    {R"(\uD7FF\uE000)", "\xED\x9F\xBF\xEE\x80\x80"},
    {R"(\uD800\uDC00\uDBFF\uDFFF)", "\xF0\x90\x80\x80\xF4\x8F\xBF\xBF"},
    {R"(\ud83d\ude00)", "\xF0\x9F\x98\x80"},
    {R"(\u0100\u7707\uD83D\uDE00)", "\xC4\x80\xE7\x9C\x87\xF0\x9F\x98\x80"},
    {"\xC3\xA8 \x7F", "\xC3\xA8 \x7F"}
  };
  for (const auto& [escaped, bytes] : cases)
  {
    SCOPED_TRACE(escaped);
    EXPECT_EQ(bytes, json_unescape(escaped));
  }
}

TEST(portable_storage_tests, json_string_unescaping_byte_markers)
{
  const std::pair<std::string, std::string> cases[] = {
    {R"(\\xA6)", "\xA6"},
    {R"(\\x00\\xff)", std::string("\0\xFF", 2)},
    {R"(\\x41\\xAf\\xaF\\x414)", std::string("A\xAF\xAF") + "A4"},
    {R"(\\x004)", std::string("\0" "4", 2)},
    // any JSON spelling of the same characters is a marker
    {R"(\u005C\u0078\u0041\u0036)", "\xA6"},
    {R"(\u005CxA6)", "\xA6"},
    // a decoded backslash is not scanned again
    {R"(\\x5CxA6)", R"(\xA6)"},
    {R"(\\x5Cx5C)", R"(\x5C)"},
    {R"(\\x5C\\x41)", R"(\A)"},
    {R"(\\\\x5CxA6)", R"(\\xA6)"},
    // a backslash that does not start a marker is kept
    {R"(\\\\)", R"(\\)"},
    {R"(\u005C\u005CxA6)", "\\\xA6"},
    {R"(\\\\\\xA6)", "\\\\\xA6"},
    {R"(\\X41\\xG1\\xA\\)", R"(\X41\xG1\xA\)"},
    {R"(\\x\uFF216)", std::string(R"(\x)") + "\xEF\xBC\xA1" + "6"},
    {R"(\\x)", R"(\x)"},
    {R"(\\x4)", R"(\x4)"}
  };
  for (const auto& [escaped, bytes] : cases)
  {
    SCOPED_TRACE(escaped);
    EXPECT_EQ(bytes, json_unescape(escaped));
  }
}

TEST(portable_storage_tests, json_string_unescaping_rejects_invalid)
{
  const std::string cases[] = {
    // lone or mispaired surrogates
    R"(\uDC00)", R"(\uD800)", R"(\uD800\u0041)", R"(\uD800\uD800)", R"(\uD800A)", R"(\uD800\n)",
    // malformed \u escapes
    R"(\u012T)", R"(\u031)", R"(\u21)", R"(\u2)", R"(\u)", R"(\uDDDD\u012T\u0100\u7707)",
    // literal control characters
    "\n", "\t", "\x01", "\x1F", std::string(1, '\0'), "\\\n"
  };
  for (const auto& escaped : cases)
  {
    SCOPED_TRACE(::testing::PrintToString(escaped));
    EXPECT_THROW(json_unescape(escaped), std::runtime_error);
  }

  for (const std::string unterminated : {R"(")", R"("abc)", R"("abc\)", R"("abc\")"})
  {
    SCOPED_TRACE(unterminated);
    std::string result;
    auto it = unterminated.cbegin();
    EXPECT_THROW(epee::misc_utils::parse::match_string2(it, unterminated.cend(), result), std::runtime_error);
  }
}

TEST(portable_storage_tests, json_invalid_string_fails_load)
{
  test_struct_1 value{};
  ASSERT_TRUE(epee::serialization::load_t_from_json(value, R"({"str":"ok"})"));
  for (const std::string json : {R"({"str":"\uD800"})", "{\"str\":\"a\nb\"}", R"({"str":"abc})", R"({"\uDC00":"abc"})"})
  {
    SCOPED_TRACE(::testing::PrintToString(json));
    EXPECT_FALSE(epee::serialization::load_t_from_json(value, json));
  }
}

TEST(portable_storage_tests, json_released_writer_compatibility)
{
  std::string all_bytes;
  for (unsigned b = 0; b < 256; ++b)
    all_bytes += static_cast<char>(b);
  EXPECT_EQ(all_bytes, json_unescape(g_json_released_writer_256));

  const std::string raw_bytes = "\xE8\x80 \xE2\x82 \xC0\xAF \xED\xA0\x80 \xF4\x90\x80\x80 \xC3\xA8";
  const std::pair<std::string, std::string> cases[] = {
    // bytes >= 0x80 were copied as is, valid UTF-8 or not
    {raw_bytes, raw_bytes},
    {R"(https:\\\/\\\/zano.org\/)", R"(https:\/\/zano.org/)"},
    {R"(\\\\)", R"(\\)"},
    // the only difference: released-writer text that spells a marker is read as a byte
    {R"(\\x41)", "A"}
  };
  for (const auto& [escaped, bytes] : cases)
  {
    SCOPED_TRACE(escaped);
    EXPECT_EQ(bytes, json_unescape(escaped));
  }
}

TEST(portable_storage_tests, json_marker_in_keys_and_array_values)
{
  const std::string byte = "\xA6", literal = R"(\xA6)";
  epee::serialization::portable_storage sent, received;
  ASSERT_TRUE(sent.set_value(literal, byte, nullptr));
  auto array = sent.insert_first_value(byte, literal, nullptr);
  ASSERT_TRUE(array != nullptr);
  ASSERT_TRUE(sent.insert_next_value(array, byte));

  std::string wire;
  ASSERT_TRUE(sent.dump_as_json(wire));
  EXPECT_NE(std::string::npos, wire.find(R"("\\x5CxA6":)"));
  EXPECT_NE(std::string::npos, wire.find(R"("\\xA6":)"));
  ASSERT_TRUE(received.load_from_json(wire));
  std::string value;
  ASSERT_TRUE(received.get_value(literal, value, nullptr));
  EXPECT_EQ(byte, value);
  array = received.get_first_value(byte, value, nullptr);
  ASSERT_TRUE(array != nullptr);
  EXPECT_EQ(literal, value);
  ASSERT_TRUE(received.get_next_value(array, value));
  EXPECT_EQ(byte, value);
}

TEST(portable_storage_tests, json_pod_as_blob_round_trip)
{
  const std::string patterns[] = {std::string(1, '\0'), "\xA6", "\xFF", "\\", R"(\x41)", "\xC3\xA9", "\xDA\x81X\x87", "\"\n"};
  for (const auto& pattern : patterns)
  {
    SCOPED_TRACE(epee::string_tools::buff_to_hex(pattern));
    test_struct_blob sent{}, received{};
    for (size_t i = 0; i < sizeof(sent.blob.data); ++i)
      sent.blob.data[i] = static_cast<unsigned char>(pattern[i % pattern.size()]);
    const std::string json = epee::serialization::store_t_to_json(sent);
    ASSERT_TRUE(epee::serialization::load_t_from_json(received, json));
    EXPECT_EQ(epee::string_tools::pod_to_hex(sent.blob), epee::string_tools::pod_to_hex(received.blob));
  }
}

TEST(portable_storage_tests, json_unicode_round_trip)
{
  const std::string utf8 = "\xC3\xA8\xF0\x9F\x98\x80";
  for (const std::string& escaped : {utf8, std::string(R"(\u00e8\uD83D\uDE00)")})
  {
    SCOPED_TRACE(escaped);
    test_struct_1 value{}, decoded{};
    ASSERT_TRUE(epee::serialization::load_t_from_json(value, R"({"str":")" + escaped + R"("})"));
    EXPECT_EQ(utf8, value.str);
    const std::string json = epee::serialization::store_t_to_json(value);
    EXPECT_EQ(json_document(R"(\u00E8\uD83D\uDE00)"), json);
    EXPECT_EQ(utf8, standard_reader(json));
    ASSERT_TRUE(epee::serialization::load_t_from_json(decoded, json));
    EXPECT_EQ(utf8, decoded.str);
  }
}

TEST(portable_storage_tests, json_standard_reader_view)
{
  const std::pair<std::string, std::string> cases[] = {
    {"caf\xC3\xA9 a\\b \"q\"", "caf\xC3\xA9 a\\b \"q\""},
    {"caf\xE9", R"(caf\xE9)"},
    {R"(caf\xE9)", R"(caf\x5CxE9)"}
  };
  for (const auto& [bytes, view] : cases)
  {
    SCOPED_TRACE(view);
    test_struct_1 sent{};
    sent.str = bytes;
    EXPECT_EQ(view, standard_reader(epee::serialization::store_t_to_json(sent)));
  }
}

TEST(portable_storage_tests, json_nested_json_standard_reader)
{
  const std::string meta_info = R"({"url":"https:\/\/example.org","path":"C:\\tmp","label":"Zano"})";
  test_struct_1 original{}, decoded{};
  original.str = meta_info;
  const std::string json = epee::serialization::store_t_to_json(original);
  ASSERT_EQ(meta_info, standard_reader(json));

  std::istringstream inner_stream(meta_info);
  boost::property_tree::ptree inner;
  ASSERT_NO_THROW(boost::property_tree::read_json(inner_stream, inner));
  EXPECT_EQ("https://example.org", inner.get<std::string>("url"));
  EXPECT_EQ(R"(C:\tmp)", inner.get<std::string>("path"));
  EXPECT_EQ("Zano", inner.get<std::string>("label"));

  ASSERT_TRUE(epee::serialization::load_t_from_json(decoded, json));
  EXPECT_EQ(meta_info, decoded.str);
}

static std::vector<std::string> json_byte_inputs()
{
  std::vector<std::string> inputs = {""};
  for (unsigned first = 0; first < 256; ++first)
  {
    inputs.emplace_back(1, static_cast<char>(first));
    for (unsigned second = 0; second < 256; ++second)
      inputs.push_back({static_cast<char>(first), static_cast<char>(second)});
  }

  const std::string fragments[] = {
    "", std::string("\0\"\\", 3), R"(\u00a6)", R"(\xA6)", R"(\xa6)", R"(\x5C)", R"(\\)", R"(\\\)", "\x80", "\xBF", "\xFF", "\xC3\xA8",
    // valid UTF-8 at the three- and four-byte boundaries, including either side of the surrogate range
    "\xE0\xA0\x80", "\xED\x9F\xBF", "\xEE\x80\x80", "\xEF\xBF\xBF", "\xF0\x90\x80\x80", "\xF4\x8F\xBF\xBF",
    // overlongs, a surrogate, a value above U+10FFFF, and incomplete sequences
    "\xE0\x9F\xBF", "\xED\xA0\x80", "\xF0\x8F\xBF\xBF", "\xF4\x90\x80\x80", "\xE2\x82", "\xF0\x9F\x98"
  };
  for (const auto& prefix : fragments)
    for (const auto& suffix : fragments)
      inputs.push_back(prefix + suffix);
  return inputs;
}

static void check_json_byte_string_round_trip(const std::string& input)
{
  SCOPED_TRACE(epee::string_tools::buff_to_hex(input));
  const std::string escaped = json_escape(input);
  ASSERT_TRUE(std::all_of(escaped.begin(), escaped.end(), [](unsigned char c) { return c >= 0x20 && c <= 0x7e; }));
  ASSERT_EQ(input, json_unescape(escaped));

  test_struct_1 original{}, decoded{};
  original.str = input;
  const std::string json = epee::serialization::store_t_to_json(original);
  ASSERT_EQ(json_document(escaped), json);
  // valid UTF-8 text reaches a standard reader unchanged, unless the text itself spells a marker
  if (utf8::is_valid(input.begin(), input.end()) && input.find(R"(\x)") == std::string::npos)
    ASSERT_EQ(input, standard_reader(json));
  else
    ASSERT_NO_THROW(standard_reader(json));
  ASSERT_TRUE(epee::serialization::load_t_from_json(decoded, json));
  ASSERT_EQ(input, decoded.str);
}

TEST(portable_storage_tests, json_byte_string_round_trip)
{
  for (const auto& input : json_byte_inputs())
    ASSERT_NO_FATAL_FAILURE(check_json_byte_string_round_trip(input));
}

TEST(portable_storage_tests, json_marker_alphabet_round_trip)
{
  const std::vector<std::string> alphabet = {"\\", "x", "X", "5", "C", "c", "A", "6", "\"", "/", "u", "0", " ", "\n", std::string(1, '\0'), "\x7F",
    "\xA6", "\xC3", "\xA9", "\xE2\x80\x94", "\xF0\x9F\x98\x80"};
  uint32_t state = 785;
  const auto next = [&state](size_t bound) { state = state * 1664525u + 1013904223u; return (state >> 16) % bound; };
  for (size_t i = 0; i < 20000; ++i)
  {
    std::string input;
    for (size_t n = next(17); n != 0; --n)
      input += alphabet[next(alphabet.size())];
    ASSERT_NO_FATAL_FAILURE(check_json_byte_string_round_trip(input));
  }
}

void populate_storate(epee::serialization::portable_storage& ps, epee::serialization::portable_storage::hsection h_sec, size_t recursion_count)
{
  recursion_count++;
  if (recursion_count > 7)
    return;

  epee::serialization::portable_storage::hsection h_child = nullptr;
  auto h_array = ps.insert_first_section("n", h_child, h_sec);
  populate_storate(ps, h_child, recursion_count);
  for (size_t i = 0; i != recursion_count; i++)
  {
    ps.insert_next_section(h_array, h_child);
    populate_storate(ps, h_child, recursion_count);
  }
}



TEST(portable_storage_tests, mem_limitations_test)
{

  epee::serialization::portable_storage ps;
  size_t recursion_counter = 0;
  populate_storate(ps, nullptr, recursion_counter);

  bool caught = false;
  bool res = false;
  try
  {
    std::string buff;
    ps.store_to_binary(buff);

    epee::serialization::portable_storage ps2;
    bool res = ps2.load_from_binary(buff, epee::serialization::gdefault_portable_storage_limits);
  }
  catch (...)
  {
    caught = true;
  }
  ASSERT_TRUE(caught || !res);

}
