// Copyright (c) 2014-2026 Zano Project
// Copyright (c) 2014-2018 The Louisdor Project
// Copyright (c) 2012-2013 The Cryptonote developers
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "chaingen.h"
#include "chaingen_tests_list.h"
#include "transaction_tests.h"
#include "../../src/wallet/core_fast_rpc_proxy.h"
#include "test_core_proxy.h"
#include "currency_core/bc_offers_service.h"
#include "random_helper.h"
#include "core_state_helper.h"
#include "common/db_backend_selector.h"
#include "parallel/parallel_test_runner.h"
#include "chaingen_args.h"
#include <boost/property_tree/json_parser.hpp>
#include "common/callstack_helper.h"

#define TX_BLOBSIZE_CHECKER_LOG_FILENAME "get_object_blobsize(tx).log"
#define BLOCK_STATS_LOG_FILENAME         "coretests_block_stats.log"

using namespace chaingen_args;

namespace po = boost::program_options;
namespace pt = boost::property_tree;

namespace
{
  boost::program_options::variables_map g_vm;
  std::unique_ptr<parallel_test_runner> g_runner;
  std::vector<test_job> g_test_jobs;
  coretests_shm::shared_state* g_shm_state = nullptr;
  std::unique_ptr<boost::interprocess::mapped_region> g_shm_region;
  thread_local int32_t g_current_job_idx = -1;
  bool g_report_block_stats = false;
  std::vector<std::pair<std::string, test_block_stats>> g_test_block_stats;
  thread_local std::string g_current_test_name;
}

#define GENERATE(filename, genclass) \
  { \
    test_core_time::init(); \
    test_generator::set_test_gentime_settings_default(); \
    std::vector<test_event_entry> events; \
    genclass g; \
    g.on_test_constructed(); \
    g.generate(events); \
    if (!tools::serialize_obj_to_file(events, filename)) \
    { \
      std::cout << concolor::magenta << "Failed to serialize data to file: " << filename << concolor::normal << std::endl; \
      throw std::runtime_error("Failed to serialize data to file"); \
    } \
  }

#define PLAY(filename, genclass) \
  if(!do_replay_file<genclass>(filename)) \
  { \
    std::cout << concolor::magenta << "Failed to pass test : " << #genclass << concolor::normal << std::endl; \
    return 1; \
  }

std::vector<size_t> parse_hardfork_str_mask(std::string s /* intentionally passing by value */)
{
  // "*"        -> 0, 1, 2, ..., ZANO_HARDFORKS_TOTAL-1
  // "2-4,0"    -> 2, 3, 4, 0
  // "1, 3-*"   -> 1, 3, 4, ..., ZANO_HARDFORKS_TOTAL-1

  std::vector<size_t> result;

  auto error_result =  []() -> std::vector<size_t> { return std::vector<size_t>(); };
  auto all_hardforks = []() -> std::vector<size_t> { std::vector<size_t> r; for(size_t i = 0; i < ZANO_HARDFORKS_TOTAL; ++i) r.push_back(i); return r; };

  // remove all spaces
  s.erase(std::remove_if(s.begin(), s.end(), [](char c){ return std::isspace(static_cast<unsigned char>(c)); }), s.end());
  std::vector<std::string> ranges;
  boost::split(ranges, s, boost::is_any_of(","));
  for(auto& range : ranges)
  {
    std::vector<std::string> segments;
    boost::split(segments, range, boost::is_any_of("-"));
    if (segments.size() == 1)
    {
      if (segments.front() == "*")
        return all_hardforks();
      size_t hfid = SIZE_MAX;
      if (!epee::string_tools::string_to_num_fast(segments.front(), (int64_t&)hfid) || hfid == SIZE_MAX || hfid >= ZANO_HARDFORKS_TOTAL)
        return error_result();
      result.push_back(hfid);
    }
    else if (segments.size() == 2)
    {
      if (segments.front() == "*")
        return all_hardforks();

      size_t hfid_a = SIZE_MAX;
      if (!epee::string_tools::string_to_num_fast(segments.front(), (int64_t&)hfid_a) || hfid_a == SIZE_MAX || hfid_a >= ZANO_HARDFORKS_TOTAL)
        return error_result();

      size_t hfid_b = SIZE_MAX;
      if (segments.back() == "*")
        hfid_b = ZANO_HARDFORKS_TOTAL - 1;
      else
      {
        if (!epee::string_tools::string_to_num_fast(segments.back(), (int64_t&)hfid_b))
          hfid_b = SIZE_MAX;
      }
      if (hfid_b == SIZE_MAX || hfid_b >= ZANO_HARDFORKS_TOTAL || hfid_b < hfid_a)
        return error_result();
      for(size_t i = hfid_a; i <= hfid_b; ++i)
        result.push_back(i);
      if (segments.back() == "*")
        return result; // don't keep parsing if the last range was ?-*
    }
    else // i.e. segments.size() == 0 || segments.size() > 2
      return error_result();
  }
  return result;
}

bool test_parse_hardfork_str_mask()
{
  static_assert(ZANO_HARDFORKS_TOTAL >= 5, "this test was made in assumption that this condition holds");
  auto v_range = [](size_t a, size_t b) -> std::vector<size_t> { std::vector<size_t> r; for(size_t i = a; i <= b; ++i) r.push_back(i); return r; };
  //auto v_concat = [](const std::vector<size_t>& a, const std::vector<size_t>& b) -> std::vector<size_t> { std::vector<size_t> r = a; r.insert(r.end(), b.begin(), b.end()); return r; };
  const std::vector<size_t> res_empty;
  const std::vector<size_t> res_all_hf = v_range(0, ZANO_HARDFORKS_TOTAL - 1);
  std::string hf_total_num_str_m_1 = epee::string_tools::num_to_string_fast(ZANO_HARDFORKS_TOTAL - 1);
  std::string hf_total_num_str = epee::string_tools::num_to_string_fast(ZANO_HARDFORKS_TOTAL);

  CHECK_AND_ASSERT_MES(parse_hardfork_str_mask("")          == res_empty, false, "");
  CHECK_AND_ASSERT_MES(parse_hardfork_str_mask("*")         == res_all_hf, false, "");
  CHECK_AND_ASSERT_MES(parse_hardfork_str_mask("1,2")       == v_range(1, 2), false, "");
  CHECK_AND_ASSERT_MES(parse_hardfork_str_mask("0,*, 3")    == res_all_hf, false, "");
  CHECK_AND_ASSERT_MES(parse_hardfork_str_mask("1-4")       == v_range(1, 4), false, "");
  CHECK_AND_ASSERT_MES(parse_hardfork_str_mask("4-1")       == res_empty, false, "");
  CHECK_AND_ASSERT_MES(parse_hardfork_str_mask("3-1,2")     == res_empty, false, "");
  CHECK_AND_ASSERT_MES(parse_hardfork_str_mask("1,2-1")     == res_empty, false, "");
  CHECK_AND_ASSERT_MES(parse_hardfork_str_mask("0, 2 - 2")  == std::vector<size_t>({0, 2}), false, "");
  CHECK_AND_ASSERT_MES(parse_hardfork_str_mask("2-*")       == v_range(2, ZANO_HARDFORKS_TOTAL - 1), false, "");
  CHECK_AND_ASSERT_MES(parse_hardfork_str_mask(" 2-*, 1")   == v_range(2, ZANO_HARDFORKS_TOTAL - 1), false, "");
  CHECK_AND_ASSERT_MES(parse_hardfork_str_mask("2- *,3")    == v_range(2, ZANO_HARDFORKS_TOTAL - 1), false, "");
  CHECK_AND_ASSERT_MES(parse_hardfork_str_mask("1,3,2")     == std::vector<size_t>({1, 3, 2}), false, "");

  CHECK_AND_ASSERT_MES(parse_hardfork_str_mask(hf_total_num_str_m_1)                  == std::vector<size_t>({ZANO_HARDFORKS_TOTAL - 1}), false, "");
  CHECK_AND_ASSERT_MES(parse_hardfork_str_mask(hf_total_num_str)                      == res_empty, false, "");
  CHECK_AND_ASSERT_MES(parse_hardfork_str_mask(std::string("2-") + hf_total_num_str)  == res_empty, false, "");
  return true;
}

bool clean_data_directory()
{
  std::string config_folder = command_line::get_arg(g_vm, command_line::arg_data_dir);

  static const std::set<std::string> files = { CURRENCY_POOLDATA_FOLDERNAME_OLD, CURRENCY_BLOCKCHAINDATA_FOLDERNAME_OLD, P2P_NET_DATA_FILENAME, MINER_CONFIG_FILENAME, GUI_SECURE_CONFIG_FILENAME, GUI_CONFIG_FILENAME, GUI_INTERNAL_CONFIG2 };
  static const std::set<std::string> prefixes = { CURRENCY_POOLDATA_FOLDERNAME_PREFIX, CURRENCY_BLOCKCHAINDATA_FOLDERNAME_PREFIX };

  std::vector<boost::filesystem::path> entries_to_remove;

  for(auto& entry : boost::make_iterator_range(boost::filesystem::directory_iterator(config_folder), {}))
  {
    std::string fn_str = entry.path().filename().string();
    if (files.count(fn_str) != 0)
    {
      entries_to_remove.push_back(entry.path());
      continue;
    }

    for(auto& p : prefixes)
    {
      if (fn_str.find(p) == 0)
      {
        entries_to_remove.push_back(entry.path());
        break;
      }
    }
  }

  for (auto& entry : entries_to_remove)
  {
    if (!boost::filesystem::exists(entry))
      continue;

    if (boost::filesystem::remove_all(entry))
    {
      LOG_PRINT_L1("coretests: clean_data_directory: " << entry.string() << " removed");
    }
    else
    {
      CHECK_AND_ASSERT_MES(false, false, "boost::filesystem::remove failed to remove this: " << entry.string());
    }
  }


  return true;
}

template<class genclass>
bool generate_and_play(const char* const genclass_name, size_t hardfork_id = SIZE_MAX)
{
  std::vector<test_event_entry> events;
  bool generated = false;
  bool result = false;
  //std::cout << ENDL << concolor::bright_white << "#TEST# >>>> " << genclass_name << " <<<<" << ENDL << ENDL;
  LOG_PRINT_MAGENTA( "#TEST# >>>> " << genclass_name << " <<<<" << ENDL, LOG_LEVEL_0);

  LOG_PRINT2("get_object_blobsize.log", "#TEST# " << genclass_name, LOG_LEVEL_3);

  if (!clean_data_directory())
    return false;

  test_core_time::init();
  test_generator::set_test_gentime_settings_default();
  genclass g;

  static const test_chain_unit_base tcub;
  bool has_non_default_hardforks = g.get_hardforks() != tcub.get_hardforks(); // compare with the defaults
  currency::hard_forks_descriptor hfd_local{};
  if (hardfork_id != SIZE_MAX)
  {
    static test_chain_unit_base tcub;
    if (has_non_default_hardforks) // compare with the defaults
    {
      LOG_ERROR(ENDL << "hardforks setting have been changed in ctor of " << genclass_name << " test" << ENDL << ENDL);
      return false;
    }
    g.get_hardforks().clear();
    g.get_hardforks().set_hardfork_height(hardfork_id, 1 /* <- height_the_hardfork_is_active_after */);
    if(g.get_hardforks().last_supported_hardfork_id < hardfork_id)
      g.get_hardforks().last_supported_hardfork_id = hardfork_id;
  }
  hfd_local = g.get_hardforks(); // save a copy for the safety checking at the end

  g.on_test_constructed();

  try
  {
    generated = g.generate(events);
    if (generated)
    {
      LOG_PRINT_MAGENTA( events.size() << " events generated successfully" << std::endl, LOG_LEVEL_0);
      if (has_non_default_hardforks || g.get_hardforks() != tcub.get_hardforks())
      {
        size_t configure_core_events_count = std::count_if(events.begin(), events.end(), [](auto& ev){ return ev.type() == typeid(callback_entry) && boost::get<callback_entry>(ev).callback_name == "configure_core"; });  
        CHECK_AND_ASSERT_THROW_MES(configure_core_events_count != 0, "Test " << genclass_name << " has non-default hardfork settings and therefore must use 'configure_core' callback");
      }

      LOG_PRINT_MAGENTA(std::string(100, '=') << std::endl <<
        "#TEST# >>>> " << genclass_name << " <<<< start replaying events" << std::endl <<
        std::string(100, '=') << std::endl, LOG_LEVEL_0);

      if (g_report_block_stats)
        g_current_test_name = genclass_name;
      result = do_replay_events(events, g);
      if (g_report_block_stats)
        g_current_test_name.clear();
    }
  }
  catch (const std::exception& ex)
  {
    LOG_ERROR(">>>>>  got an exception during " << genclass_name << (generated ? " replaying: " : " generation: ") << ex.what());
  }
  catch (...)
  {
    LOG_ERROR(">>>>>  got an unknown exception during " << genclass_name << (generated ? " replaying" : " generation"));
  }

  if (hardfork_id != SIZE_MAX && g.get_hardforks() != hfd_local)
  {
    // conflict detected: hardfork settings are either controlled by the test itself or by the chaingen
    LOG_ERROR("hardforks setting have been changed during generation or execution of test " << genclass_name);
    result = false;
  }

  if (result)
  {
    LOG_PRINT_GREEN(std::string(72, '=') << std::endl <<
      "#TEST# >>>> " << genclass_name << " <<<< Succeeded" << std::endl <<
      std::string(100, '=') << std::endl, LOG_LEVEL_0 );
  }
  else
  {
    LOG_PRINT_RED( std::string(72, '=') << std::endl <<
      "#TEST# >>>> " << genclass_name << " <<<< FAILED" << std::endl <<
      std::string(100, '=') << std::endl, LOG_LEVEL_0);
    result = false;
  }
  //std::cout << std::endl;
  return result;
}

template<class genclass>
bool gen_and_play_intermitted_by_blockchain_saveload(const char* const genclass_name)
{
  const size_t blockchain_store_events_interval = 7; // after every such number of events blockchain will be stored and then loaded, chosen arbitrary
  bool r = false;

  misc_utils::auto_scope_leave_caller scope_exit_handler = misc_utils::create_scope_leave_handler([&]()
  {
    if (r)
      std::cout << concolor::green << "#TEST# Succeeded " << genclass_name << concolor::normal << std::endl;
    else
      std::cout << concolor::magenta << "#TEST# Failed " << genclass_name << concolor::normal << std::endl;
    std::cout << std::endl;
  });

  std::vector<test_event_entry> events;
  std::cout << concolor::bright_white << "#TEST# " << genclass_name << concolor::normal << std::endl;

  if (!clean_data_directory())
    return false;

  // STAGE 0: generete events
 
  test_core_time::init();
  test_generator::set_test_gentime_settings_default();
  genclass g;
  g.on_test_constructed();
  try
  {
    r = g.generate(events);
  }
  catch (const std::exception& ex)
  {
    LOG_ERROR(genclass_name << " generation failed: what=" << ex.what());
  }
  catch (...)
  {
    LOG_ERROR(genclass_name << " generation failed: generic exception");
  }

  if (!r)
    return false;

  
  // STAGE 1: replay all events normally and remember state of the core
  core_state_helper core_state_before;
  uint64_t core_time = test_core_time::get_time();
  {
    random_state_test_restorer random_restorer; // use it to achive equal random generator's state before Stage 1 and before Stage 2
    if (g_report_block_stats)
      g_current_test_name = genclass_name;
    r = do_replay_events(events, g, 0, SIZE_MAX, false, [](currency::core&) {}, [&core_state_before](currency::core& c) { core_state_before.fill(c); });
    if (g_report_block_stats)
      g_current_test_name.clear();
    if (!r)
      return false;
    std::cout << concolor::green << "#TEST# " << genclass_name << ": STAGE 1: Succeeded (all events were played back normally)" << concolor::normal << std::endl;
    // random_restorer::dtor is expected to be invoked here
  }

  if (!clean_data_directory())
    return false;

  // STAGE 2: replay all events chunk by chunk, storing and loading blockchain every time. Then remember state of the core.
  core_state_helper core_state_after;
  currency::core_runtime_config crc = currency::get_default_core_runtime_config(); // to store runtime config between chunks replaying
  // Note: blockchain_storage doesn't dump alt blocks onto disk by design. It means on each do_replay_events() call blockchain_storage will load the blockchain from file where alt blocks are absent.
  // In the production environment it is not a issue, because node sync protocol will always start syncing from the most recent common block. Thus a node can't stuck on altchain.
  // Here, in this specific case we DO need to keep all the altchains, just because we have no aid from sync protocol in tests. Removing alt blocks between events chunks would break the tests.
  // So, here is a coniainer for them:
  currency::blockchain_storage::alt_chain_container alt_chains;
  currency::checkpoints cps;

  for (size_t i = 0; i <= events.size() / blockchain_store_events_interval; ++i)
  {
    size_t ev_idx_from = blockchain_store_events_interval * i;
    size_t ev_idx_to = std::min(blockchain_store_events_interval * (i + 1) - 1, events.size() - 1);
    bool last_iter = (ev_idx_to == events.size() - 1);
    
    std::cout << ENDL << ENDL << concolor::yellow << "===== #TEST# " << genclass_name << ": playing chunk of events from " << ev_idx_from << " to " << ev_idx_to << " (of " << events.size() << ")" << concolor::normal << ENDL;
    
    auto after_init_cb = [crc, &alt_chains, &cps, core_time](currency::core& c)
    {
      c.get_blockchain_storage().set_core_runtime_config(crc);           // restore runtime config
      c.get_blockchain_storage().set_alternative_chains(alt_chains);     // restore alt chains
      c.get_blockchain_storage().get_checkpoints() = cps;                // restore checkpoints
      test_core_time::adjust(core_time);                                 // restore core time
    };

    auto before_deinit_cb = [&core_state_after, last_iter, &crc, &alt_chains, &cps, &core_time](currency::core& c)
    {
      core_time = test_core_time::get_time();                            // save core time
      crc = c.get_blockchain_storage().get_core_runtime_config();        // save runtime config
      c.get_blockchain_storage().get_alternative_chains(alt_chains);     // save altchains
      cps = c.get_blockchain_storage().get_checkpoints();                // save checkpoints
      if (last_iter)
        core_state_after.fill(c);
    };

    r = do_replay_events(events, g, ev_idx_from, ev_idx_to, true, after_init_cb, before_deinit_cb);
    if (!r)
      return false;
  }

  // STAGE 3: compare core state from stage 1 and 2
  r = core_state_before == core_state_after;

  return r;
}

#define GENERATE_AND_PLAY(genclass)                                                                        \
  do {                                                                                                     \
    const std::string __test_name = #genclass;                                                             \
    auto __is_test_eligible_to_run = is_test_eligible_to_run;                                              \
    g_test_jobs.push_back(test_job{                                                                        \
      __test_name,                                                                                         \
      [&, __test_name, __is_test_eligible_to_run]() -> bool {                                              \
        if (!__is_test_eligible_to_run(__test_name))                                                       \
          return true;                                                                                     \
        return run_one_test_job(                                                                           \
          __test_name,                                                                                     \
          [&]() -> bool { return generate_and_play<genclass>(__test_name.c_str()); },                      \
          stop_on_first_fail,                                                                              \
          skip_all_till_the_end,                                                                           \
          tests_count,                                                                                     \
          unique_tests_count,                                                                              \
          failed_tests,                                                                                    \
          tests_running_time);                                                                             \
      }                                                                                                    \
    });                                                                                                    \
  } while (0)

#define GENERATE_AND_PLAY_INTERMITTED_BY_BLOCKCHAIN_SAVELOAD(genclass)                                     \
  do {                                                                                                     \
    const std::string __test_name = std::string(#genclass) + " (BC saveload)";                             \
    auto __is_test_eligible_to_run = is_test_eligible_to_run;                                              \
    g_test_jobs.push_back(test_job{                                                                        \
      __test_name,                                                                                         \
      [&, __test_name, __is_test_eligible_to_run]() -> bool {                                              \
        if (!__is_test_eligible_to_run(#genclass))                                                         \
          return true;                                                                                     \
        return run_one_test_job(                                                                           \
          __test_name,                                                                                     \
          [&]() -> bool { return gen_and_play_intermitted_by_blockchain_saveload<genclass>(__test_name.c_str()); }, \
          stop_on_first_fail,                                                                              \
          skip_all_till_the_end,                                                                           \
          tests_count,                                                                                     \
          unique_tests_count,                                                                              \
          failed_tests,                                                                                    \
          tests_running_time);                                                                             \
      }                                                                                                    \
    });                                                                                                    \
  } while (0)

// The hardfork(s) the main network lives on today, as a mask for GENERATE_AND_PLAY_HF.
// It is for the tests that check how the software works now (and not a hardfork transition or the rules of an old hardfork):
// they are registered with this mask, and they all move on when this single line is changed.
#define TESTS_CURRENT_MAINNET_HARDFORKS "7"

#define GENERATE_AND_PLAY_HF(genclass, hardfork_str_mask)                                                  \
  do {                                                                                                     \
    const std::string __gen_name = #genclass;                                                              \
    std::vector<size_t> __hardforks = parse_hardfork_str_mask(hardfork_str_mask);                          \
    CHECK_AND_ASSERT_MES_CUSTOM(!__hardforks.empty(), /*fail_ret_val=*/,                                   \
      /*custom_code=*/skip_all_till_the_end = true, "invalid hardforks mask: " << hardfork_str_mask << " for test " << __gen_name); \
    auto __hf_filter = is_hf_test_eligible_to_run;                                                         \
    for (size_t __i = 0; __i < __hardforks.size(); ++__i)                                                  \
    {                                                                                                      \
      const size_t __hf_id = __hardforks[__i];                                                             \
      const std::string __test_name = __gen_name + " @ HF " + epee::string_tools::num_to_string_fast(__hf_id);  \
      g_test_jobs.push_back(test_job{                                                                      \
        __test_name,                                                                                       \
        [&, __test_name, __gen_name, __hf_id, __hf_filter]() -> bool {                                     \
          if (!__hf_filter(__gen_name, __hf_id))                                                           \
            return true;                                                                                   \
          return run_one_test_job(                                                                         \
            __test_name,                                                                                   \
            [&]() -> bool { return generate_and_play<genclass>(__test_name.c_str(), __hf_id); },           \
            stop_on_first_fail,                                                                            \
            skip_all_till_the_end,                                                                         \
            tests_count,                                                                                   \
            unique_tests_count,                                                                            \
            failed_tests,                                                                                  \
            tests_running_time);                                                                           \
        }                                                                                                  \
      });                                                                                                  \
    }                                                                                                      \
  } while (0)

//#define GENERATE_AND_PLAY(genclass) GENERATE_AND_PLAY_INTERMITTED_BY_BLOCKCHAIN_SAVELOAD(genclass)

#define CALL_TEST(test_name, function)                                                                     \
  {                                                                                                        \
    if(!function())                                                                                        \
    {                                                                                                      \
      std::cout << concolor::magenta << "#TEST# Failed " << test_name << concolor::normal << std::endl;    \
      LOCAL_ASSERT(false);                                                                                 \
      return 1;                                                                                            \
    }                                                                                                      \
    else                                                                                                   \
    {                                                                                                      \
      std::cout << concolor::green << "#TEST# Succeeded " << test_name << concolor::normal << std::endl;   \
    }                                                                                                      \
  }

class tx_blobsize_checker : public test_core_listener
{
public:
  bool m_status;
  tx_blobsize_checker() : m_status(true) {}
  // test_core_listener
  virtual void before_tx_pushed_to_core(const currency::transaction& tx, const currency::blobdata& blob, currency::core& c, bool invalid_tx) override
  {
    if (invalid_tx)
      return; // skip certainly invalid txs

    bool b_cp = c.get_blockchain_storage().is_in_checkpoint_zone();
    if (b_cp && tx.signatures.empty() && tx.attachment.empty())
      return; // skip pruned txs in CP zone

    size_t tx_expected_blob_size = get_object_blobsize(tx);
    if (!b_cp && tx_expected_blob_size != blob.size())
    {

      size_t prefix_blobsize = currency::get_object_blobsize(static_cast<const currency::transaction_prefix&>(tx));
      currency::blobdata prefix_blob = t_serializable_object_to_blob(static_cast<const currency::transaction_prefix&>(tx));
      currency::blobdata full_blob_test = t_serializable_object_to_blob(tx);

      std::stringstream s;
      s << "CP zone: " << b_cp << ", transaction: " << get_transaction_hash(tx) << ENDL <<
        "prefix_blobsize=" << prefix_blobsize << " prefix_blob.size()=" << prefix_blob.size() << " tx_expected_blob_size=" << tx_expected_blob_size << " blob.size()=" << blob.size();
      LOG_PRINT2(TX_BLOBSIZE_CHECKER_LOG_FILENAME, s.str() << ENDL << obj_to_json_str(tx) << ENDL << ENDL, LOG_LEVEL_3);
      LOG_PRINT_RED_L0("transaction blobsize check failed: " << s.str());
      m_status = false;
    }
    else
    {
      // tx seems to be correct (  tx_expected_blob_size == blob.size()  ) or BCS is in CP zone, prune sigs and attachments and check again
      currency::transaction pruned_tx = tx;
      pruned_tx.signatures.clear();
      pruned_tx.attachment.clear();
      size_t pruned_tx_expected_blob_size = get_object_blobsize(pruned_tx);

      if (pruned_tx_expected_blob_size != tx_expected_blob_size)
      {
        size_t prefix_blobsize = currency::get_object_blobsize(static_cast<const currency::transaction_prefix&>(tx));
        currency::blobdata prefix_blob = t_serializable_object_to_blob(static_cast<const currency::transaction_prefix&>(tx));
        std::stringstream s;
        s << "PRUNED TX MISSMATCH! CP zone: " << b_cp << ", transaction: " << get_transaction_hash(tx) << ENDL <<
          "pruned_tx_expected_blob_size=" << pruned_tx_expected_blob_size << " prefix_blobsize=" << prefix_blobsize << " prefix_blob.size()=" << prefix_blob.size() << " tx_expected_blob_size=" << tx_expected_blob_size << " blob.size()=" << blob.size();
        LOG_PRINT2(TX_BLOBSIZE_CHECKER_LOG_FILENAME, s.str() << ENDL << obj_to_json_str(tx) << ENDL << ENDL, LOG_LEVEL_3);
        LOG_PRINT_RED_L0("transaction blobsize check failed: " << s.str());
        m_status = false;
      }
    }

    if (!m_status)
    {
      LOG_PRINT_YELLOW(ENDL << "blobsize check FAILED (see above), but it's TEMPORARY disabled. TODO: solve this!", LOG_LEVEL_0); // TODO @#@#
      m_status = true;
    }
  }
};

/************************************************************************/
/* push_core_event_visitor                                              */
/************************************************************************/
template<class t_test_class>
struct push_core_event_visitor : public boost::static_visitor<bool>
{
private:
  currency::core& m_c;
  const std::vector<test_event_entry>& m_events;
  t_test_class& m_validator;
  size_t m_ev_index;
  test_core_listener* m_core_listener;

  mutable std::unordered_map<crypto::hash, currency::transaction> m_onboard_txs;
  bool m_txs_kept_by_block;
  bool m_skip_txs_blobsize_check;

public:
  push_core_event_visitor(currency::core& c, const std::vector<test_event_entry>& events, t_test_class& validator, test_core_listener* core_listener)
    : m_c(c)
    , m_events(events)
    , m_validator(validator)
    , m_ev_index(0)
    , m_txs_kept_by_block(false)
    , m_skip_txs_blobsize_check(false)
    , m_core_listener(core_listener)
  {
  }

  void event_index(size_t ev_index)
  {
    m_ev_index = ev_index;
  }

  bool handle_tx(const currency::transaction& tx, const currency::blobdata& tx_blob) const
  {
    if (m_core_listener)
    {
      bool invalid_tx = m_ev_index > 0 && m_events[m_ev_index - 1].type().hash_code() == typeid(callback_entry).hash_code() && boost::get<callback_entry>(m_events[m_ev_index - 1]).callback_name == "mark_invalid_tx";
      m_core_listener->before_tx_pushed_to_core(tx, tx_blob, m_c, invalid_tx || m_skip_txs_blobsize_check);
    }

    size_t pool_size = m_c.get_pool_transactions_count();
    currency::tx_verification_context tvc = AUTO_VAL_INIT(tvc);
    if (m_txs_kept_by_block)
    {
      m_onboard_txs[get_transaction_hash(tx)] = tx;
    }
    else
    {
      try
      {
        m_c.handle_incoming_tx(tx_blob, tvc, m_txs_kept_by_block);
      }
      catch (const std::exception& e)
      {
        // the core rejects some txs by throwing (e.g. an unverifiable service entry in extra); for the replay that is a plain rejection
        LOG_PRINT_YELLOW("handle_incoming_tx threw for event #" << m_ev_index << ": " << e.what(), LOG_LEVEL_0);
        tvc = AUTO_VAL_INIT(tvc);
        tvc.m_verification_failed = true;
      }
      size_t pool_size_after = m_c.get_pool_transactions_count();
      // a tx that replaces a pooled one (the same gw nonce, higher fee) is added while the pool size stays the same
      bool tx_added = pool_size + 1 == pool_size_after || (tvc.m_added_to_pool && pool_size == pool_size_after);
      bool r = check_tx_verification_context(tvc, tx_added, m_ev_index, tx, m_validator);
      LOCAL_ASSERT(r);
      CHECK_AND_NO_ASSERT_MES(r, false, "tx verification context check failed");
    }

    return true;
  }

  bool handle_block(const currency::block& b, const currency::blobdata& blob_blk) const
  {
    if (m_core_listener)
      m_core_listener->before_block_pushed_to_core(b, blob_blk, m_c);

    currency::block_verification_context bvc = AUTO_VAL_INIT(bvc);
    bvc.m_onboard_transactions.swap(m_onboard_txs);
    m_c.handle_incoming_block(blob_blk, bvc);
    bool r = check_block_verification_context(bvc, m_ev_index, b, m_validator);
    CHECK_AND_NO_ASSERT_MES(r, false, "block verification context check failed");
    return true;
  }

  bool operator()(const event_visitor_settings& settings)
  {
    log_event("event_visitor_settings");

    if (settings.valid_mask & event_visitor_settings::set_txs_kept_by_block)
      m_txs_kept_by_block = settings.txs_kept_by_block;
    if (settings.valid_mask & event_visitor_settings::set_skip_txs_blobsize_check)
      m_skip_txs_blobsize_check = settings.skip_txs_blobsize_check;

    return true;
  }

  bool operator()(const currency::transaction& tx) const
  {
    log_event("currency::transaction");

    return handle_tx(tx, t_serializable_object_to_blob(tx));
  }

  bool operator()(const currency::block& b) const
  {
    log_event("currency::block");

    return handle_block(b, t_serializable_object_to_blob(b));
  }

  bool operator()(const event_special_block& sp) const
  {
    if (sp.special_flags & event_special_block::flag_skip)
    {
      log_event("currency::block -- SKIPPED!");
      return true;
    }
    CHECK_AND_NO_ASSERT_MES(sp.special_flags == 0, false, "unsupported special flag");

    // fallback to normal block handling
    return operator()(sp.block);
  }

  bool operator()(const callback_entry& cb) const
  {
    log_event(std::string("callback_entry ") + cb.callback_name);
    return m_validator.verify(cb.callback_name, m_c, m_ev_index, m_events);
  }

  bool operator()(const currency::account_base& ab) const
  {
    log_event("currency::account_base");
    return true;
  }

  bool operator()(const serialized_block& sr_block) const
  {
    log_event("serialized_block");

    currency::block b = AUTO_VAL_INIT(b);
    bool r = ::t_unserializable_object_from_blob(b, sr_block.data);
    CHECK_AND_ASSERT_MES(r, false, "failed to deserialize block from blob");
    return handle_block(b, sr_block.data);
  }

  bool operator()(const serialized_transaction& sr_tx) const
  {
    log_event("serialized_transaction");

    currency::transaction tx = AUTO_VAL_INIT(tx);
    bool r = ::t_unserializable_object_from_blob(tx, sr_tx.data);
    CHECK_AND_ASSERT_MES(r, false, "failed, to deserialize tx from blob");
    return handle_tx(tx, sr_tx.data);
  }

  bool operator()(const event_core_time& e) const
  {
    test_core_time::adjust(e.time_shift, e.relative);
    std::stringstream ss; ss << "core_time (shift: " << e.time_shift << ", now is: " << test_core_time::get_time() << ")";
    log_event(ss.str());

    // make sure the core is using special time function
    currency::core_runtime_config crc = m_c.get_blockchain_storage().get_core_runtime_config();
    CHECK_AND_ASSERT_MES(crc.get_core_time == &test_core_time::get_time, false, "Time function in the core runtime config is wrong. Have you rewritten the config accidentally?");
    return true;
  }

  bool operator()(const core_hardforks_config& e) const
  {
    currency::core_runtime_config crc = m_c.get_blockchain_storage().get_core_runtime_config();
    crc.hard_forks.m_height_the_hardfork_n_active_after = e.hardforks;
    m_c.get_blockchain_storage().set_core_runtime_config(crc);
    std::stringstream ss; ss << "core_hardforks updated:" << ENDL;
    for (size_t i = 0; i != crc.hard_forks.m_height_the_hardfork_n_active_after.size(); i++)
    {
      ss << i << ": " << crc.hard_forks.m_height_the_hardfork_n_active_after[i] << ENDL;
    }
    log_event(ss.str());
    return true;
  }

private:
  void log_event(const std::string& event_type) const
  {
    LOG_PRINT_COLOR_NO_PREFIX("=== EVENT # " << m_ev_index << ": " << event_type, LOG_LEVEL_0, LOG_COLOR_YELLOW);
  }
};
//--------------------------------------------------------------------------
template<class t_test_class>
inline bool replay_events_through_core(currency::core& cr, const std::vector<test_event_entry>& events, t_test_class& validator, test_core_listener* core_listener, size_t event_index_from = 0, size_t event_index_to = SIZE_MAX)
{
  TRY_ENTRY();

  bool r = true;
  push_core_event_visitor<t_test_class> visitor(cr, events, validator, core_listener);
  event_index_to = std::min(event_index_to, events.size() - 1);
  for (size_t i = event_index_from; i <= event_index_to && r; ++i)
  {
    if (i == 0)
    {
      CHECK_AND_ASSERT_MES(typeid(currency::block) == events[i].type(), false, "First event must be genesis block creation");
      cr.set_genesis_block(boost::get<currency::block>(events[i]));
      continue;
    }

    visitor.event_index(i);
    r = boost::apply_visitor(visitor, events[i]);
  }

  return r;

  CATCH_ENTRY_L0("replay_events_through_core", false);
}
//--------------------------------------------------------------------------
template<class t_test_class>
inline bool do_replay_events(const std::vector<test_event_entry>& events, t_test_class& validator,
  size_t event_index_from = 0, size_t event_index_to = SIZE_MAX, bool deinit_core = true)
{
  auto stub = [](currency::core&) {};
  return do_replay_events(events, validator, event_index_from, event_index_to, deinit_core, stub, stub);
}

template<class t_test_class, typename cb_1_t, typename cb_2_t>
inline bool do_replay_events(const std::vector<test_event_entry>& events, t_test_class& validator,
  size_t event_index_from, size_t event_index_to, bool deinit_core, cb_1_t after_init_cb, cb_2_t before_deinit_cb)
{
  std::shared_ptr<tx_blobsize_checker> core_listener = nullptr;
  // todo: make tx_blobsize_checker creation conditional (some test may want not to enable it)
  {
    std::shared_ptr<tx_blobsize_checker> checker(new tx_blobsize_checker);
    core_listener = checker;
  }

  bool r = false;
  currency::core c(nullptr);
  test_protocol_handler protocol_handler(c, core_listener.get());
  protocol_handler.init(g_vm);
  c.set_currency_protocol(&protocol_handler);
  if (!c.init(g_vm))
  {
    std::cout << concolor::magenta << "Failed to init core" << concolor::normal << std::endl;
    return false;
  }

  after_init_cb(c);

  bc_services::bc_offers_service offers_service(nullptr);
  c.get_blockchain_storage().get_attachment_services_manager().add_service(&offers_service);

  c.get_blockchain_storage().set_core_runtime_config(validator.get_runtime_info_for_core());
  c.get_blockchain_storage().override_non_pruning_mode_state_after_init(false);

  if (validator.need_core_proxy())
  {
    test_node_server p2psrv(protocol_handler);
    currency::core_rpc_server rpc_server(c, p2psrv, offers_service);
    std::shared_ptr<tools::core_fast_rpc_proxy> fast_proxy(new tools::core_fast_rpc_proxy(rpc_server));
    validator.set_core_proxy(fast_proxy);
    r = replay_events_through_core<t_test_class>(c, events, validator, core_listener.get(), event_index_from, event_index_to); // call it here to make easier objects lifetime control; we don't need all that proxy stuff after this func has returned
    validator.set_core_proxy(nullptr);
    CHECK_AND_ASSERT_MES(fast_proxy.unique(), false, "Seems that test class has wrongly given core proxy to a 3rd party");
  }
  else
  {
    r = replay_events_through_core<t_test_class>(c, events, validator, core_listener.get(), event_index_from, event_index_to);
  }

  before_deinit_cb(c);

  // capture end-of-test block stats when the feature is enabled --report-block-stats
  if (g_report_block_stats && !g_current_test_name.empty())
  {
    test_block_stats stats;
    stats.blockchain_size  = c.get_blockchain_storage().get_current_blockchain_size();
    stats.top_block_height = c.get_blockchain_storage().get_top_block_height();
    stats.alt_blocks_count = c.get_blockchain_storage().get_alternative_blocks_count();
    stats.pool_tx_count    = c.get_pool_transactions_count();

    bool replaced = false;
    for (auto& p : g_test_block_stats)
    {
      if (p.first == g_current_test_name)
      {
        p.second = stats;
        replaced = true;
        break;
      }
    }
    if (!replaced)
      g_test_block_stats.emplace_back(g_current_test_name, stats);

    const int32_t wid = command_line::get_arg(g_vm, chaingen_args::arg_worker_id);
    LOG_PRINT2(BLOCK_STATS_LOG_FILENAME,
      "#TEST# " << g_current_test_name
      << (wid >= 0 ? " [w" + std::to_string(wid) + "]" : std::string())
      << "  chain_size=" << stats.blockchain_size
      << "  top_height=" << stats.top_block_height
      << "  alt_blocks=" << stats.alt_blocks_count
      << "  pool_txs="   << stats.pool_tx_count,
      LOG_LEVEL_0);
  }

  c.deinit(); // always deinitialize the core
  protocol_handler.deinit();

  if (!core_listener->m_status)
    LOG_PRINT_RED("transaction blobsize check failed. See " << TX_BLOBSIZE_CHECKER_LOG_FILENAME << " for details.", LOG_LEVEL_0);
  
  return r && core_listener->m_status;
}
//--------------------------------------------------------------------------
template<class t_test_class>
inline bool do_replay_file(const std::string& filename)
{
  std::vector<test_event_entry> events;
  if (!tools::unserialize_obj_from_file(events, filename))
  {
    std::cout << concolor::magenta << "Failed to deserialize data from file: " << filename << concolor::normal << std::endl;
    return false;
  }
  t_test_class g;
  return do_replay_events(events, g);
}
//--------------------------------------------------------------------------
bool parse_cmd_specific_tests_to_run(std::unordered_multimap<std::string, size_t>& specific_tests_to_run)
{
  auto parse_test = [](const std::string& str, std::string& test_name, size_t& hardfork, bool& show_error_and_stop) -> bool {
    show_error_and_stop = false;
    std::string line = boost::replace_first_copy(str, "FAILED:", "");
    line = boost::replace_first_copy(line, " HF ", "");
    line = boost::replace_all_copy(line, " ", "");
    std::vector<std::string> items;
    boost::split(items, line, boost::is_any_of("@"));
    CHECK_AND_ASSERT_MES_CUSTOM(items.size() == 1 || items.size() == 2, false, show_error_and_stop = true, "Too many '@' symbols: " + line);
    test_name = items[0];
    if (test_name.empty())
      return false;
    hardfork = SIZE_MAX;
    if (items.size() > 1)
    {
      int64_t val = 0;
      epee::string_tools::string_to_num_fast(items[1], val);
      hardfork = val;
    }
    return true;
  };

  bool show_error_and_stop = false;
  if (command_line::has_arg(g_vm, arg_run_single_test))
  {
    std::string test_name;
    size_t hardfork = SIZE_MAX; // SIZE_MAX means all hard forks, other values mean hardfork id
    std::string arg = command_line::get_arg(g_vm, arg_run_single_test);
    bool parsed = parse_test(arg, test_name, hardfork, show_error_and_stop);
    CHECK_AND_ASSERT_MES(parsed && !show_error_and_stop, false, "unable to parse --run-single-test");
    specific_tests_to_run.insert(std::make_pair(test_name, hardfork));
  }

  if (command_line::has_arg(g_vm, arg_run_multiple_tests))
  {
    CHECK_AND_ASSERT_MES(specific_tests_to_run.empty(), false, "--run-single-test and --run-multiple-tests cannot be used at the same time");
    std::string arg = command_line::get_arg(g_vm, arg_run_multiple_tests);
    if (arg[0] == '@')
    {
      // handle file with tests names
      std::string filename = arg.substr(1);
      std::filesystem::path filepath = filename;
      CHECK_AND_ASSERT_MES(std::filesystem::exists(filepath), false, "Specified file does not exist: " + filename);
      std::ifstream f(filepath, std::ios::in);
      CHECK_AND_ASSERT_MES(f.is_open(), false, "Specified file could not be opened: " + filename);
      std::string line, test_name;
      size_t hardfork = SIZE_MAX;
      while(std::getline(f, line))
      {
        if (parse_test(line, test_name, hardfork, show_error_and_stop))
          specific_tests_to_run.insert(std::make_pair(test_name, hardfork));
        CHECK_AND_ASSERT_MES(!show_error_and_stop, false, "Error on processing line: " + line);
      }
      f.close();
    }
    else
    {
      // handle comma-separated list of tests
      std::string test_name;
      size_t hardfork = SIZE_MAX;
      std::vector<std::string> items;
      boost::split(items, arg, boost::is_any_of(","));
      for(const auto& item : items)
      {
        if (parse_test(item, test_name, hardfork, show_error_and_stop))
          specific_tests_to_run.insert(std::make_pair(test_name, hardfork));
        CHECK_AND_ASSERT_MES(!show_error_and_stop, false, "Could not parse test name: " + item);
      }
    }
  }

  return true;
}
//--------------------------------------------------------------------------
static bool run_one_test_job(const std::string& test_name, const std::function<bool()>& fn, bool& stop_on_first_fail, bool& skip_all_till_the_end,
  size_t& tests_count, size_t& unique_tests_count, std::set<std::string>& failed_tests, std::vector<std::pair<std::string, uint64_t>>& tests_running_time)
{
  if (skip_all_till_the_end)
    return true;

  TIME_MEASURE_START_MS(t);

  ++tests_count;
  ++unique_tests_count;

  if (g_runner)
    g_runner->log_test_taken_by_this_process(test_name);

  const int32_t wid = command_line::get_arg(g_vm, chaingen_args::arg_worker_id);
  const bool publish_status = (g_shm_state != nullptr && g_current_job_idx >= 0 && wid >= 0);

  if (publish_status)
    g_shm_state->mark_running(static_cast<uint32_t>(g_current_job_idx), static_cast<uint32_t>(wid));

  bool ok = fn();

  if (publish_status)
    g_shm_state->mark_finished(static_cast<uint32_t>(g_current_job_idx), static_cast<uint32_t>(wid), ok);

  if (!ok)
  {
    failed_tests.insert(test_name);
    if (publish_status)
      g_shm_state->record_fail(static_cast<uint32_t>(wid), test_name.c_str());
    LOCAL_ASSERT(false);

    if (stop_on_first_fail)
      skip_all_till_the_end = true;
  }

  TIME_MEASURE_FINISH_MS(t);
  tests_running_time.push_back(std::make_pair(test_name, t));

  return ok;
}

static bool run_registered_tests(bool& stop_on_first_fail, bool& skip_all_till_the_end, size_t& tests_count, size_t& unique_tests_count, std::set<std::string>& failed_tests,
  std::vector<std::pair<std::string, uint64_t>>& tests_running_time, const std::function<bool(const std::string&)>& /*is_test_eligible_to_run*/,const std::function<bool(const std::string&, size_t)>& /*is_hf_test_eligible_to_run*/)
{
  bool all_ok = true;

  const int32_t worker_id = command_line::get_arg(g_vm, arg_worker_id);
  const bool is_worker = (worker_id >= 0);

  if (!is_worker)
  {
    for (size_t i = 0; i < g_test_jobs.size() && !skip_all_till_the_end; ++i)
    {
      const bool ok = g_test_jobs[i].run();
      all_ok = all_ok && ok;
    }
    return all_ok;
  }

  while (!skip_all_till_the_end)
  {
    if (g_shm_state->stop_all.load(std::memory_order_acquire))
      break;

    uint32_t job_idx = 0;
    if (!g_shm_state->try_take_next(job_idx))
      break;

    if (job_idx >= g_test_jobs.size())
      continue;

    g_current_job_idx = static_cast<int32_t>(job_idx);
    const bool ok = g_test_jobs[job_idx].run();
    g_current_job_idx = -1;
    if (ok)
      continue;

    all_ok = false;

    if (stop_on_first_fail)
    {
      skip_all_till_the_end = true;
      g_shm_state->stop_all.store(true, std::memory_order_release);
      break;
    }
  }

  return all_ok;
}
//--------------------------------------------------------------------------
// parameters are used inside macros
static void register_all_tests(bool& stop_on_first_fail, bool& skip_all_till_the_end, size_t& tests_count, size_t& unique_tests_count,
  std::set<std::string>& failed_tests, std::vector<std::pair<std::string, uint64_t>>& tests_running_time,
  std::function<bool(const std::string&)> is_test_eligible_to_run, std::function<bool(const std::string&, size_t)> is_hf_test_eligible_to_run)
{
  g_test_jobs.clear();

    // TODO // GENERATE_AND_PLAY(wallet_spend_form_auditable_and_track);
    GENERATE_AND_PLAY(gen_block_big_major_version);

    GENERATE_AND_PLAY(pos_minting_tx_packing);

    GENERATE_AND_PLAY(multisig_wallet_test);
    GENERATE_AND_PLAY(multisig_wallet_test_many_dst);
    GENERATE_AND_PLAY(multisig_wallet_heterogenous_dst);
    GENERATE_AND_PLAY(multisig_wallet_same_dst_addr);
    GENERATE_AND_PLAY(multisig_wallet_ms_to_ms);
    GENERATE_AND_PLAY(multisig_minimum_sigs);
    GENERATE_AND_PLAY(multisig_and_fake_outputs);
    GENERATE_AND_PLAY(multisig_and_unlock_time);
    GENERATE_AND_PLAY(multisig_and_coinbase);
    GENERATE_AND_PLAY(multisig_with_same_id_in_pool);
    GENERATE_AND_PLAY_HF(multisig_and_checkpoints, "0"); // TODO: fix for HF 1-3 (checkpoint hash check)
    GENERATE_AND_PLAY(multisig_and_checkpoints_bad_txs);
    GENERATE_AND_PLAY(multisig_and_altchains);
    GENERATE_AND_PLAY(multisig_out_make_and_spent_in_altchain);
    GENERATE_AND_PLAY(multisig_unconfirmed_transfer_and_multiple_scan_pool_calls);
    GENERATE_AND_PLAY(multisig_out_spent_in_altchain_case_b4);
    GENERATE_AND_PLAY(multisig_n_participants_seq_signing);

    GENERATE_AND_PLAY(ref_by_id_basics);
    GENERATE_AND_PLAY(ref_by_id_mixed_inputs_types);

    GENERATE_AND_PLAY(escrow_wallet_test);
    GENERATE_AND_PLAY(escrow_w_and_fake_outputs);
    GENERATE_AND_PLAY(escrow_incorrect_proposal);
    GENERATE_AND_PLAY(escrow_proposal_expiration);
    GENERATE_AND_PLAY(escrow_proposal_and_accept_expiration);
    GENERATE_AND_PLAY(escrow_incorrect_proposal_acceptance);
    GENERATE_AND_PLAY(escrow_custom_test);
    GENERATE_AND_PLAY(escrow_incorrect_cancel_proposal);
    GENERATE_AND_PLAY(escrow_proposal_not_enough_money);
    GENERATE_AND_PLAY(escrow_cancellation_and_tx_order);
    GENERATE_AND_PLAY(escrow_cancellation_proposal_expiration);
    GENERATE_AND_PLAY(escrow_cancellation_acceptance_expiration);
    // GENERATE_AND_PLAY(escrow_proposal_acceptance_in_alt_chain); -- work in progress
    GENERATE_AND_PLAY(escrow_zero_amounts);
    GENERATE_AND_PLAY(escrow_balance);

    GENERATE_AND_PLAY(escrow_altchain_meta_test<0>);
    GENERATE_AND_PLAY(escrow_altchain_meta_test<1>);
    GENERATE_AND_PLAY(escrow_altchain_meta_test<2>);
    GENERATE_AND_PLAY(escrow_altchain_meta_test<3>);
    GENERATE_AND_PLAY(escrow_altchain_meta_test<4>);
    GENERATE_AND_PLAY(escrow_altchain_meta_test<5>);
    GENERATE_AND_PLAY(escrow_altchain_meta_test<6>);
    GENERATE_AND_PLAY(escrow_altchain_meta_test<7>);
    GENERATE_AND_PLAY(escrow_altchain_meta_test<8>);
    static_assert(escrow_altchain_meta_test_data<9>::empty_marker, ""); // make sure there are no sub-tests left

    GENERATE_AND_PLAY(offers_expiration_test);
    GENERATE_AND_PLAY(offers_tests);
    GENERATE_AND_PLAY(offers_filtering_1);
    //GENERATE_AND_PLAY(offers_handling_on_chain_switching);
    GENERATE_AND_PLAY(offer_removing_and_selected_output);
    GENERATE_AND_PLAY(offers_multiple_update);
    GENERATE_AND_PLAY(offer_sig_validity_in_update_and_cancel);
    GENERATE_AND_PLAY(offer_lifecycle_via_tx_pool);
    GENERATE_AND_PLAY(offers_updating_hack);
    GENERATE_AND_PLAY(offer_cancellation_with_zero_fee);

    GENERATE_AND_PLAY(gen_crypted_attachments);
    GENERATE_AND_PLAY(gen_checkpoints_attachments_basic);
    GENERATE_AND_PLAY(gen_checkpoints_invalid_keyimage);
    GENERATE_AND_PLAY(gen_checkpoints_altblock_before_and_after_cp);
    GENERATE_AND_PLAY(gen_checkpoints_block_in_future);
    GENERATE_AND_PLAY(gen_checkpoints_altchain_far_before_cp);
    GENERATE_AND_PLAY(gen_checkpoints_block_in_future_after_cp);
    GENERATE_AND_PLAY(gen_checkpoints_prun_txs_after_blockchain_load);
    GENERATE_AND_PLAY(gen_checkpoints_reorganize);
    GENERATE_AND_PLAY(gen_checkpoints_pos_validation_on_altchain);
    GENERATE_AND_PLAY(gen_checkpoints_and_invalid_tx_to_pool);
    GENERATE_AND_PLAY(gen_checkpoints_set_after_switching_to_altchain);
    GENERATE_AND_PLAY_HF(gen_no_attchments_in_coinbase, "3");
    GENERATE_AND_PLAY(gen_no_attchments_in_coinbase_gentime);

    GENERATE_AND_PLAY_HF(gen_alias_tests, "3-*");
    GENERATE_AND_PLAY_HF(gen_alias_strange_data, "3-*");
    GENERATE_AND_PLAY_HF(gen_alias_concurrency_with_switch, "3-*");
    GENERATE_AND_PLAY_HF(gen_alias_same_alias_in_tx_pool, "3-*");   
    GENERATE_AND_PLAY_HF(gen_alias_switch_and_tx_pool, "3-*");
    GENERATE_AND_PLAY_HF(gen_alias_update_after_addr_changed, "3-*");
    GENERATE_AND_PLAY_HF(gen_alias_blocking_reg_by_invalid_tx, "3-7"); // HF8+: such a tx is rejected by the tx pool
    GENERATE_AND_PLAY_HF(gen_alias_blocking_update_by_invalid_tx, "3-*");
    GENERATE_AND_PLAY_HF(gen_alias_reg_with_locked_money, "*");
    GENERATE_AND_PLAY_HF(gen_alias_too_small_reward, "3-*");
    GENERATE_AND_PLAY_HF(gen_alias_too_much_reward, "3-*");
    GENERATE_AND_PLAY_HF(gen_alias_tx_no_outs, "*");
    GENERATE_AND_PLAY_HF(gen_alias_switch_and_check_block_template, "3-*");
    GENERATE_AND_PLAY_HF(gen_alias_too_many_regs_in_block_template, "3"); // disabled in HF4 due to tx outputs count limitation
    GENERATE_AND_PLAY_HF(gen_alias_update_for_free, "3-*");
    GENERATE_AND_PLAY_HF(gen_alias_in_coinbase, "3-*");
    GENERATE_AND_PLAY_HF(gen_alias_default_alias, "3-*");
    GENERATE_AND_PLAY_HF(gen_alias_default_alias_last_alias_reorg, "3-*");
    GENERATE_AND_PLAY_HF(gen_alias_default_alias_info_update, "3-*");
    GENERATE_AND_PLAY_HF(gen_alias_update_replay, "8-*");
    GENERATE_AND_PLAY_HF(gen_alias_invalid_operation_proof, "8-*");
    GENERATE_AND_PLAY(gen_alias_hf8_signature_switch);
    GENERATE_AND_PLAY_HF(gen_alias_hf8_entry_restrictions, "8-*");
    GENERATE_AND_PLAY_HF(gen_alias_and_checkpoints, "7-*");

    GENERATE_AND_PLAY(gen_wallet_basic_transfer);
    GENERATE_AND_PLAY(gen_wallet_refreshing_on_chain_switch);
    GENERATE_AND_PLAY(gen_wallet_refreshing_on_chain_switch_2);
    GENERATE_AND_PLAY(gen_wallet_unconfirmed_tx_from_tx_pool);
    GENERATE_AND_PLAY(gen_wallet_unconfirmed_dup_on_pool_reorg);
    GENERATE_AND_PLAY_HF(gen_wallet_save_load_and_balance, "*");
    GENERATE_AND_PLAY_HF(wallet_compact_sync, "3-*");
    GENERATE_AND_PLAY(wallet_compact_sync_escrow);
    GENERATE_AND_PLAY_HF(gen_wallet_mine_pos_block, "3-*");
    GENERATE_AND_PLAY_HF(gbt_pool_invalid_txs_asset_overemit, "4-*");
    GENERATE_AND_PLAY(gen_wallet_unconfirmed_outdated_tx);
    GENERATE_AND_PLAY(gen_wallet_unlock_by_block_and_by_time);
    GENERATE_AND_PLAY(wallet_unlock_time_tx_spend_detection);
    GENERATE_AND_PLAY(gen_wallet_payment_id);
    GENERATE_AND_PLAY(gen_wallet_payment_id_mempool);
    GENERATE_AND_PLAY(gen_wallet_oversized_payment_id);
    GENERATE_AND_PLAY(gen_wallet_transfers_and_outdated_unconfirmed_txs);
    GENERATE_AND_PLAY(gen_wallet_transfers_and_chain_switch);
    GENERATE_AND_PLAY(gen_wallet_decrypted_payload_items);
    GENERATE_AND_PLAY_HF(gen_wallet_alias_and_unconfirmed_txs, "3-*");
    GENERATE_AND_PLAY_HF(gen_wallet_alias_via_special_wallet_funcs, "3-*");
    GENERATE_AND_PLAY(gen_wallet_fake_outputs_randomness);
    GENERATE_AND_PLAY(gen_wallet_fake_outputs_not_enough);
    GENERATE_AND_PLAY(gen_wallet_offers_basic);
    GENERATE_AND_PLAY(gen_wallet_offers_size_limit); // pre-HF6 only (default hardfork heights), don't run it on HF6+: its biggest tx is over the tx pool limit there, see get_tx_pool_max_tx_blob_size()
    GENERATE_AND_PLAY(gen_wallet_dust_to_account);
    GENERATE_AND_PLAY(gen_wallet_selecting_pos_entries);
    GENERATE_AND_PLAY(gen_wallet_spending_coinstake_after_minting);
    GENERATE_AND_PLAY(gen_wallet_fake_outs_while_having_too_little_own_outs);
    // GENERATE_AND_PLAY(premine_wallet_test);  // tests premine wallets; wallet files nedded; by demand only
    GENERATE_AND_PLAY(mined_balance_wallet_test);
    GENERATE_AND_PLAY(wallet_outputs_with_same_key_image);
    GENERATE_AND_PLAY(wallet_unconfirmed_tx_expiration);
    GENERATE_AND_PLAY(wallet_unconfimed_tx_balance);
    GENERATE_AND_PLAY_HF(packing_outputs_on_pos_minting_wallet, "3");
    GENERATE_AND_PLAY_HF(wallet_watch_only_and_chain_switch, "3");
    GENERATE_AND_PLAY_HF(wallet_and_sweep_below, "3-*");

    GENERATE_AND_PLAY(wallet_rpc_integrated_address);
    GENERATE_AND_PLAY(wallet_rpc_integrated_address_transfer);
    GENERATE_AND_PLAY(wallet_rpc_transfer);
    GENERATE_AND_PLAY(wallet_rpc_alias_tests);
    GENERATE_AND_PLAY_HF(wallet_rpc_exchange_suite, "3-*");
    //GENERATE_AND_PLAY_HF(wallet_true_rpc_pos_mining, "4-*"); //test were created when faced problem with --rpc-ignore-offline, now probably not needed as it duplicating existing code
    GENERATE_AND_PLAY_HF(wallet_rpc_cold_signing, "3,5-*");
    // GENERATE_AND_PLAY_HF(wallet_rpc_multiple_receivers, "5-*"); work in progress -- sowle
    GENERATE_AND_PLAY_HF(wallet_chain_switch_with_spending_the_same_ki, "3");
    GENERATE_AND_PLAY(wallet_sending_to_integrated_address);
    GENERATE_AND_PLAY_HF(block_template_blacklist_test, "4-*");
    GENERATE_AND_PLAY_HF(wallet_rpc_hardfork_verification, "5");
    GENERATE_AND_PLAY_HF(wallet_rpc_gateway_address, "6,8-*");
    GENERATE_AND_PLAY_HF(wallet_rpc_gateway_signatures, "6,8-*");
    GENERATE_AND_PLAY_HF(wallet_rpc_gateway_illegal_asset_id, "6,8-*");
    GENERATE_AND_PLAY_HF(wallet_rpc_gateway_overspend, "6,8-*");
    GENERATE_AND_PLAY_HF(wallet_rpc_gateway_service_entries, "6,8-*");
    GENERATE_AND_PLAY_HF(wallet_rpc_gateway_history_after_outgoing, "6,8-*");
    GENERATE_AND_PLAY_HF(wallet_rpc_gateway_reorg_spend, "6,8-*");
    GENERATE_AND_PLAY_HF(wallet_rpc_gateway_reorg_receive, "6,8-*");
    GENERATE_AND_PLAY_HF(wallet_rpc_gateway_owner_change_altchain, "6,8-*");
    GENERATE_AND_PLAY_HF(wallet_rpc_gateway_limits, "6,8-*");
    GENERATE_AND_PLAY_HF(wallet_rpc_gateway_decrypt_op, "6,8-*");
    GENERATE_AND_PLAY_HF(wallet_rpc_gateway_multisig, "6,8-*");
    GENERATE_AND_PLAY_HF(wallet_rpc_and_tx_unlock_time, "5-*");
    GENERATE_AND_PLAY(wallet_rpc_zc_transfer_decoy_policy);
    GENERATE_AND_PLAY_HF(wallet_rpc_sweep_below, "4-*");
    GENERATE_AND_PLAY_HF(wallet_rpc_sweep_below_decoy_limits, "8");
    GENERATE_AND_PLAY_HF(wallet_rpc_sweep_below_wo_native, "4-*");
    GENERATE_AND_PLAY_HF(wallet_rpc_sweep_below_wo_reservation, "4-*");
    GENERATE_AND_PLAY_HF(wallet_rpc_sweep_below_double_sweep, "4-*");
    GENERATE_AND_PLAY_HF(wallet_rpc_sweep_below_wo_multi_asset, "4-*");
    GENERATE_AND_PLAY_HF(wallet_rpc_get_outputs_and_utxo_stats, "4-*");
    GENERATE_AND_PLAY(wallet_rpc_sign_message_with_alias);

    // GENERATE_AND_PLAY(emission_test); // simulate 1 year of blockchain, too long run (1 y ~= 1 hr), by demand only
    // LOG_ERROR2("print_reward_change_first_blocks.log", currency::print_reward_change_first_blocks(525601).str()); // outputs first 1 year of blocks' rewards (simplier)

    // pos tests
    GENERATE_AND_PLAY_INTERMITTED_BY_BLOCKCHAIN_SAVELOAD(gen_pos_basic_tests);
    // GENERATE_AND_PLAY(gen_pos_basic_tests); -- commented as this test is run intermittedly by previous line; uncomment if necessary (ex. for debugging)
    GENERATE_AND_PLAY(gen_pos_coinstake_already_spent);
    GENERATE_AND_PLAY(gen_pos_incorrect_timestamp);
    GENERATE_AND_PLAY(gen_pos_too_early_pos_block);
    GENERATE_AND_PLAY_HF(gen_pos_extra_nonce, "3-*");
    GENERATE_AND_PLAY(gen_pos_min_allowed_height);
    GENERATE_AND_PLAY(gen_pos_invalid_coinbase);
    // GENERATE_AND_PLAY(pos_wallet_minting_same_amount_diff_outs); // Long test! Takes ~10 hours to simulate 6000 blocks on 2015 middle-end computer
    //GENERATE_AND_PLAY(pos_emission_test); // Long test! by demand only
    //GENERATE_AND_PLAY(pos_wallet_big_block_test); // disabled: tx fees are burned now, so the block template never goes over the penalty-free block size (hard cap), and a block bigger than the median can't be built from the pool anymore
    //GENERATE_AND_PLAY(block_template_against_txs_size); // Long test! by demand only
    GENERATE_AND_PLAY_HF(block_size_penalty_zone, "6-*");
    GENERATE_AND_PLAY_HF(pos_altblocks_validation, "3-*");
    GENERATE_AND_PLAY_HF(pos_mining_with_decoys, "3");
    GENERATE_AND_PLAY_HF(pos_and_no_pow_blocks_between_output_and_stake, "4-*");

    // alternative blocks and generic chain-switching tests
    GENERATE_AND_PLAY(gen_chain_switch_pow_pos);
    GENERATE_AND_PLAY(pow_pos_reorganize_specific_case);
    GENERATE_AND_PLAY(gen_chain_switch_1);
    GENERATE_AND_PLAY(bad_chain_switching_with_rollback);
    GENERATE_AND_PLAY(chain_switching_and_tx_with_attachment_blobsize);
    GENERATE_AND_PLAY_HF(chain_switching_when_gindex_spent_in_both_chains, "3-*");
    GENERATE_AND_PLAY(alt_chain_coins_pow_mined_then_spent);
    GENERATE_AND_PLAY(gen_simple_chain_split_1);
    GENERATE_AND_PLAY_HF(alt_blocks_validation_and_same_new_amount_in_two_txs, "3-*");
    GENERATE_AND_PLAY_HF(alt_blocks_with_the_same_txs, "3-*");
    GENERATE_AND_PLAY_HF(alt_blocks_pruning, "3-*");
    GENERATE_AND_PLAY_HF(chain_switching_when_out_spent_in_alt_chain_mixin, "3-*");
    GENERATE_AND_PLAY_HF(chain_switching_when_out_spent_in_alt_chain_ref_id, "3-4");
    GENERATE_AND_PLAY_HF(alt_chain_and_block_tx_fee_median, "3-*");
    GENERATE_AND_PLAY_HF(chain_switch_with_txs_absent_in_pool, "7-*");

    // miscellaneous tests
    GENERATE_AND_PLAY(test_blockchain_vs_spent_keyimges);
    GENERATE_AND_PLAY(test_blockchain_vs_spent_multisig_outs);
    GENERATE_AND_PLAY(block_template_vs_invalid_txs_from_pool);
    GENERATE_AND_PLAY(cumulative_difficulty_adjustment_test);
    GENERATE_AND_PLAY(cumulative_difficulty_adjustment_test_alt);
    GENERATE_AND_PLAY(prun_ring_signatures);
    GENERATE_AND_PLAY(gen_simple_chain_001);
    GENERATE_AND_PLAY(one_block);
    GENERATE_AND_PLAY(gen_ring_signature_1);
    GENERATE_AND_PLAY(gen_ring_signature_2);
    GENERATE_AND_PLAY(fill_tx_rpc_inputs);
    //GENERATE_AND_PLAY(gen_ring_signature_big); // Takes up to XXX hours (if CURRENCY_MINED_MONEY_UNLOCK_WINDOW == 10)

    // tests for outputs mixing in
    GENERATE_AND_PLAY(get_random_outs_test);
    GENERATE_AND_PLAY(wallet_decoy_pool_selection);
    GENERATE_AND_PLAY(mix_attr_tests);
    GENERATE_AND_PLAY(mix_in_spent_outs);
    GENERATE_AND_PLAY(random_outs_and_burnt_coins);
    GENERATE_AND_PLAY(decoy_set_oob_on_multisig_out);
    GENERATE_AND_PLAY(decoy_set_on_zero_output_tx);

    // Block verification tests
    GENERATE_AND_PLAY_HF(gen_block_big_major_version, "0,3");
    GENERATE_AND_PLAY_HF(gen_block_big_minor_version, "0,3");
    GENERATE_AND_PLAY_HF(gen_block_ts_not_checked, "0,3");
    GENERATE_AND_PLAY_HF(gen_block_ts_in_past, "0,3");
    GENERATE_AND_PLAY_HF(gen_block_ts_in_future, "0,3");
    //GENERATE_AND_PLAY(gen_block_invalid_prev_id); disabled because impossible to generate text chain with wrong prev_id - pow hash not works without chaining
    GENERATE_AND_PLAY_HF(gen_block_invalid_nonce, "0,3");
    GENERATE_AND_PLAY_HF(gen_block_no_miner_tx, "0,3");
    GENERATE_AND_PLAY_HF(gen_block_unlock_time_is_low, "0,3");
    GENERATE_AND_PLAY_HF(gen_block_unlock_time_is_high, "0,3");
    GENERATE_AND_PLAY_HF(gen_block_unlock_time_is_timestamp_in_past, "0,3");
    GENERATE_AND_PLAY_HF(gen_block_unlock_time_is_timestamp_in_future, "0,3");
    GENERATE_AND_PLAY_HF(gen_block_height_is_low, "0,3");
    GENERATE_AND_PLAY_HF(gen_block_height_is_high, "0,3");
    GENERATE_AND_PLAY_HF(block_with_correct_prev_id_on_wrong_height, "3-*");
    GENERATE_AND_PLAY_HF(block_reward_in_main_chain_basic, "3-*");
    GENERATE_AND_PLAY_HF(block_reward_in_alt_chain_basic, "3-*");
    GENERATE_AND_PLAY_HF(gen_block_miner_tx_has_2_tx_gen_in, "0,3");
    GENERATE_AND_PLAY_HF(gen_block_miner_tx_has_2_in, "0,3");
    GENERATE_AND_PLAY_HF(gen_block_miner_tx_with_txin_to_key, "0,3");
    GENERATE_AND_PLAY_HF(gen_block_miner_tx_out_is_small, "0,3");
    GENERATE_AND_PLAY_HF(gen_block_miner_tx_out_is_big, "0,3");
    GENERATE_AND_PLAY_HF(gen_block_miner_tx_has_no_out, "0,3");
    GENERATE_AND_PLAY_HF(gen_block_miner_tx_has_out_to_initiator, "0,3");
    GENERATE_AND_PLAY_HF(gen_block_has_invalid_tx, "0,3");
    GENERATE_AND_PLAY_HF(gen_block_is_too_big, "0,3");
    GENERATE_AND_PLAY_HF(gen_block_wrong_version_agains_hardfork, "0,3");
    GENERATE_AND_PLAY_HF(block_choice_rule_bigger_fee, "4-*"); 
    //GENERATE_AND_PLAY(gen_block_invalid_binary_format); // Takes up to 3 hours, if CURRENCY_MINED_MONEY_UNLOCK_WINDOW == 500, up to 30 minutes, if CURRENCY_MINED_MONEY_UNLOCK_WINDOW == 10


    
    // Transaction verification tests
    GENERATE_AND_PLAY(gen_broken_attachments);
    GENERATE_AND_PLAY(gen_tx_big_version);
    GENERATE_AND_PLAY(gen_tx_unlock_time);
    GENERATE_AND_PLAY(gen_tx_input_is_not_txin_to_key);
    GENERATE_AND_PLAY(gen_tx_no_inputs_no_outputs);
    GENERATE_AND_PLAY(gen_tx_no_inputs_has_outputs);
    GENERATE_AND_PLAY(gen_tx_has_inputs_no_outputs);
    GENERATE_AND_PLAY(gen_tx_invalid_input_amount);
    GENERATE_AND_PLAY(gen_tx_input_wo_key_offsets);
    GENERATE_AND_PLAY(offers_decompression_test);
    GENERATE_AND_PLAY(gen_tx_sender_key_offest_not_exist);
    GENERATE_AND_PLAY(gen_tx_key_offest_points_to_foreign_key);
    GENERATE_AND_PLAY(gen_tx_mixed_key_offest_not_exist);
    GENERATE_AND_PLAY(gen_tx_key_image_not_derive_from_tx_key);
    GENERATE_AND_PLAY(gen_tx_key_image_is_invalid);
    GENERATE_AND_PLAY(gen_tx_check_input_unlock_time);
    GENERATE_AND_PLAY(gen_tx_txout_to_key_has_invalid_key);
    GENERATE_AND_PLAY(gen_tx_output_with_zero_amount);
    GENERATE_AND_PLAY(gen_tx_output_is_not_txout_to_key);
    GENERATE_AND_PLAY(gen_tx_signatures_are_invalid);
    GENERATE_AND_PLAY(gen_tx_extra_double_entry);
    GENERATE_AND_PLAY(gen_tx_double_key_image);
    GENERATE_AND_PLAY(tx_expiration_time);
    GENERATE_AND_PLAY(tx_expiration_time_and_block_template);
    GENERATE_AND_PLAY(tx_expiration_time_and_chain_switching);
    GENERATE_AND_PLAY(tx_key_image_pool_conflict);
    //GENERATE_AND_PLAY_HF(tx_version_against_hardfork, "4-*");
    /* To execute the check of bare balance (function "check_tx_bare_balance") we need to run the test "tx_pool_semantic_validation" on the HF 3. By default behaviour bare outputs are disallowed on
    the heights >= 10. */
    GENERATE_AND_PLAY_HF(tx_pool_semantic_validation, "3");
    GENERATE_AND_PLAY(input_refers_to_incompatible_by_type_output);
    GENERATE_AND_PLAY_HF(tx_pool_validation_and_chain_switch, "4-5");
    GENERATE_AND_PLAY_HF(tx_coinbase_separate_sig_flag, "4-*");
    GENERATE_AND_PLAY_HF(tx_coinbase_outs_with_invalid_points, "4-*");
    GENERATE_AND_PLAY(tx_input_mixins);

    // Double spend
    GENERATE_AND_PLAY(gen_double_spend_in_tx<false>);
    GENERATE_AND_PLAY(gen_double_spend_in_tx<true>);
    GENERATE_AND_PLAY(gen_double_spend_in_the_same_block<false>);
    GENERATE_AND_PLAY(gen_double_spend_in_the_same_block<true>);
    GENERATE_AND_PLAY(gen_double_spend_in_different_blocks<false>);
    GENERATE_AND_PLAY(gen_double_spend_in_different_blocks<true>);
    GENERATE_AND_PLAY(gen_double_spend_in_different_chains);
    GENERATE_AND_PLAY(gen_double_spend_in_alt_chain_in_the_same_block<false>);
    GENERATE_AND_PLAY(gen_double_spend_in_alt_chain_in_the_same_block<true>);
    GENERATE_AND_PLAY(gen_double_spend_in_alt_chain_in_different_blocks<false>);
    GENERATE_AND_PLAY(gen_double_spend_in_alt_chain_in_different_blocks<true>);

    GENERATE_AND_PLAY(gen_uint_overflow_1);
    GENERATE_AND_PLAY(gen_uint_overflow_2);


    // Hardfok 1 tests
    GENERATE_AND_PLAY(before_hard_fork_1_cumulative_difficulty);
    GENERATE_AND_PLAY(inthe_middle_hard_fork_1_cumulative_difficulty);
    GENERATE_AND_PLAY(after_hard_fork_1_cumulative_difficulty);
    // disabled because we skip non coinbase unlick_time tx in wallet
    //GENERATE_AND_PLAY(hard_fork_1_locked_mining_test);
    GENERATE_AND_PLAY(hard_fork_1_bad_pos_source);
    GENERATE_AND_PLAY(hard_fork_1_unlock_time_2_in_normal_tx);
    GENERATE_AND_PLAY(hard_fork_1_unlock_time_2_in_coinbase);
    GENERATE_AND_PLAY(hard_fork_1_chain_switch_pow_only);
    GENERATE_AND_PLAY(hard_fork_1_checkpoint_basic_test);
    GENERATE_AND_PLAY(hard_fork_1_pos_locked_height_vs_time);
    GENERATE_AND_PLAY(hard_fork_1_pos_and_locked_coins);

    // Hardfork 2 tests
    //GENERATE_AND_PLAY(hard_fork_2_tx_payer_in_wallet);
    //GENERATE_AND_PLAY(hard_fork_2_tx_receiver_in_wallet);
    GENERATE_AND_PLAY(hard_fork_2_tx_extra_alias_entry_in_wallet);
    GENERATE_AND_PLAY_HF(hard_fork_2_auditable_addresses_basics, "2-*");
    GENERATE_AND_PLAY(hard_fork_2_no_new_structures_before_hf);
    GENERATE_AND_PLAY(hard_fork_2_awo_wallets_basic_test<true>);
    GENERATE_AND_PLAY(hard_fork_2_awo_wallets_basic_test<false>);
    GENERATE_AND_PLAY(hard_fork_2_alias_update_using_old_tx<true>);
    GENERATE_AND_PLAY(hard_fork_2_alias_update_using_old_tx<false>);
    GENERATE_AND_PLAY(hard_fork_2_incorrect_alias_update<true>);
    GENERATE_AND_PLAY(hard_fork_2_incorrect_alias_update<false>);

    // HF4
    GENERATE_AND_PLAY_HF(hard_fork_4_consolidated_txs, "3-*");
    GENERATE_AND_PLAY_HF(hardfork_4_wallet_transfer_with_mandatory_mixins, "3-*");
    GENERATE_AND_PLAY(hardfork_4_wallet_sweep_bare_outs);
    GENERATE_AND_PLAY(hardfork_4_bare_decoy_indices);
    GENERATE_AND_PLAY(hardfork_4_bare_decoy_forced_mix);
    GENERATE_AND_PLAY(hardfork_4_bare_decoy_before_hf4);
    GENERATE_AND_PLAY_HF(hardfork_4_pop_tx_from_global_index, "4-*");
    GENERATE_AND_PLAY(hardfork_4_pos_decoy_transition);

    // HF5
    GENERATE_AND_PLAY_HF(hard_fork_5_tx_version, "5-*");

    // HF6
    GENERATE_AND_PLAY(hard_fork_6_intrinsic_payment_id_basic_test);
    GENERATE_AND_PLAY(hard_fork_6_intrinsic_payment_id_rpc_test);
    GENERATE_AND_PLAY(hard_fork_6_full_gw_tx_test);
    GENERATE_AND_PLAY_HF(hard_fork_6_and_alt_chain, "6-*");
    GENERATE_AND_PLAY_HF(hard_fork_6_and_self_directed_tx_with_payment_id, "6-*");
    GENERATE_AND_PLAY(hard_fork_6_coinbase_size_rules);
    GENERATE_AND_PLAY_HF(hard_fork_6_gw_incompatible_with_mode_separate, "6,8-*");
    GENERATE_AND_PLAY(hard_fork_6_asset_descriptor_limits);
    GENERATE_AND_PLAY_HF(hard_fork_6_gw_bad_outs, "6,8-*");
    GENERATE_AND_PLAY_HF(hard_fork_6_gw_bad_ins, "6,8-*");
    GENERATE_AND_PLAY_HF(hard_fork_6_gw_reorg_refund_overflow, "6,8-*");
    GENERATE_AND_PLAY_HF(hard_fork_8_gw_input_composition, "6,8-*");
    GENERATE_AND_PLAY_HF(hard_fork_6_gw_to_gw_transfer, "6,8-*");
    GENERATE_AND_PLAY_HF(hard_fork_6_gw_multisig, "6,8-*");
    GENERATE_AND_PLAY_HF(hard_fork_6_gw_mixed_tx_multisig, "6");
    // GENERATE_AND_PLAY_HF(hard_fork_8_gw_multisig_size_limits, "8"); // long data-gathering test, on-demand only

    GENERATE_AND_PLAY(hf_booster_hf8_activation_basic);
    GENERATE_AND_PLAY(hf_booster_gentime_basic);
    GENERATE_AND_PLAY(hf_booster_reorg_before_activation);
    GENERATE_AND_PLAY(hf_booster_reorg_after_activation);
    GENERATE_AND_PLAY(hf_booster_rollback_on_invalid_block);
    GENERATE_AND_PLAY(hf_booster_invalid_boosters_rejected);
    GENERATE_AND_PLAY(hf_booster_unsupported_hf_halts);
    GENERATE_AND_PLAY(hf_booster_unknown_hf_halts);
    GENERATE_AND_PLAY_INTERMITTED_BY_BLOCKCHAIN_SAVELOAD(hf_booster_unknown_hf_halts);

    // GW address alt-chain tests
    GENERATE_AND_PLAY(gw_addr_altchain_spend_in_both_chains);
    GENERATE_AND_PLAY(gw_addr_altchain_created_in_fork);
    GENERATE_AND_PLAY(gw_addr_altchain_no_cross_chain_usage);
    GENERATE_AND_PLAY(gw_addr_altchain_owner_change);
    GENERATE_AND_PLAY(gw_addr_register_output_rollback);

    // GW address nonce tests
    GENERATE_AND_PLAY_HF(gw_nonce_strict_order, "6,8-*");
    GENERATE_AND_PLAY_HF(gw_nonce_per_tx_and_per_address, "6,8-*");
    GENERATE_AND_PLAY_HF(gw_nonce_chain_switch, "6,8-*");
    // GW address nonce: tx pool rules, block template and pool cleanup (played in callbacks)
    GENERATE_AND_PLAY_HF(gw_nonce_pool_rules, "8-*");
    GENERATE_AND_PLAY_HF(gw_nonce_block_template, "8-*");
    GENERATE_AND_PLAY_HF(gw_nonce_template_size_caps, "8-*");
    GENERATE_AND_PLAY_HF(gw_nonce_reorg_and_pool, "8-*");

    // tx proofs witness (HF8): tx pool, blocks, chain switch, coinbase, activation (played in callbacks)
    GENERATE_AND_PLAY_HF(tx_proofs_witness_pool_and_blocks, "8-*");
    GENERATE_AND_PLAY_HF(tx_proofs_witness_coinbase, "8-*");
    GENERATE_AND_PLAY(tx_proofs_witness_hf8_activation);

    GENERATE_AND_PLAY_HF(isolate_auditable_and_proof, "2-*");
    
    GENERATE_AND_PLAY(zarcanum_basic_test);

    GENERATE_AND_PLAY_HF(multiassets_basic_test, "4-*");
    GENERATE_AND_PLAY_HF(asset_registration_and_bad_amount_commitment, "5-*");
    GENERATE_AND_PLAY_HF(ionic_swap_basic_test, "4-*");
    GENERATE_AND_PLAY_HF(ionic_swap_exact_amounts_test, "4-*");
    GENERATE_AND_PLAY_HF(ionic_swap_overflow_check_test, "4-*");
    GENERATE_AND_PLAY(zarcanum_test_n_inputs_validation);
    GENERATE_AND_PLAY(zarcanum_gen_time_balance);
    GENERATE_AND_PLAY(zarcanum_txs_with_big_shuffled_decoy_set_shuffled);
    GENERATE_AND_PLAY(zarcanum_pos_block_math);
    GENERATE_AND_PLAY(zarcanum_in_alt_chain);
    GENERATE_AND_PLAY_HF(zarcanum_in_alt_chain_2, "4-*");
    GENERATE_AND_PLAY_HF(alt_chain_ring_members_age, "4-*");
    GENERATE_AND_PLAY_HF(pos_block_stake_input_ref_by_id, "4-*");
    GENERATE_AND_PLAY(assets_and_explicit_native_coins_in_outs);
    GENERATE_AND_PLAY(zarcanum_block_with_txs);
    GENERATE_AND_PLAY_HF(block_template_and_invalid_tx_proofs, "5-*");
    GENERATE_AND_PLAY(asset_depoyment_and_few_zc_utxos);
    GENERATE_AND_PLAY_HF(assets_and_pos_mining, "4-*");
    GENERATE_AND_PLAY_HF(asset_emission_and_unconfirmed_balance, "4-*");
    GENERATE_AND_PLAY_HF(asset_operation_in_consolidated_tx, "4-*");
    GENERATE_AND_PLAY_HF(asset_operation_and_hardfork_checks, "4-*");
    GENERATE_AND_PLAY_HF(eth_signed_asset_basics, "5-*");  // TODO: make HF4 version
    GENERATE_AND_PLAY_HF(eth_signed_asset_via_rpc, "5-*"); // TODO: make HF4 version
    //GENERATE_AND_PLAY_HF(asset_current_and_total_supplies_comparative_constraints, "4-*"); <-- temporary disabled, waiting for Stepan's fix -- sowle
    GENERATE_AND_PLAY_HF(several_asset_emit_burn_txs_in_pool, "5-*");
    GENERATE_AND_PLAY_HF(assets_transfer_with_smallest_amount, "4-*");
    GENERATE_AND_PLAY_HF(asset_operations_and_chain_switching, "4-*");

    GENERATE_AND_PLAY_HF(pos_fuse_test, "4-*");
    GENERATE_AND_PLAY_HF(wallet_reorganize_and_trim_test, "4-*");
    GENERATE_AND_PLAY_HF(wallet_rpc_thirdparty_custody, "5-*");

    // plain_wallet interface (mobile wallets), no network involved: the library talks to the RPC server of the test core in-process
    GENERATE_AND_PLAY_HF(plain_wallet_lifecycle, TESTS_CURRENT_MAINNET_HARDFORKS);
    GENERATE_AND_PLAY_HF(plain_wallet_files, TESTS_CURRENT_MAINNET_HARDFORKS);
    GENERATE_AND_PLAY_HF(plain_wallet_restore_and_sync, TESTS_CURRENT_MAINNET_HARDFORKS);
    GENERATE_AND_PLAY_HF(plain_wallet_transfer, TESTS_CURRENT_MAINNET_HARDFORKS);
    GENERATE_AND_PLAY_HF(plain_wallet_status_loop, TESTS_CURRENT_MAINNET_HARDFORKS);
    GENERATE_AND_PLAY_HF(plain_wallet_history_paging, TESTS_CURRENT_MAINNET_HARDFORKS);
    GENERATE_AND_PLAY_HF(plain_wallet_assets, TESTS_CURRENT_MAINNET_HARDFORKS);
    GENERATE_AND_PLAY_HF(plain_wallet_aliases, TESTS_CURRENT_MAINNET_HARDFORKS);
    GENERATE_AND_PLAY_HF(plain_wallet_ionic_swap, TESTS_CURRENT_MAINNET_HARDFORKS);
    GENERATE_AND_PLAY_HF(plain_wallet_node_connection, TESTS_CURRENT_MAINNET_HARDFORKS);
#if ZANO_LAST_SUPPORTED_HARDFORK_ID + 1 < ZANO_HARDFORKS_TOTAL
    // needs a hardfork that is known to the build and is not supported by it yet
    GENERATE_AND_PLAY_HF(plain_wallet_unsupported_hardfork, TESTS_CURRENT_MAINNET_HARDFORKS);
#endif
    GENERATE_AND_PLAY_HF(plain_wallet_concurrency, TESTS_CURRENT_MAINNET_HARDFORKS);

    GENERATE_AND_PLAY_HF(attachment_isolation_test, "4-*");

    // GENERATE_AND_PLAY(gen_block_reward);
    // END OF TESTS  */
}

void fill_postponed_tests_set(std::set<std::string>& postponed_tests)
{
  postponed_tests.clear();

#define MARK_TEST_AS_POSTPONED(genclass) postponed_tests.insert(#genclass)
  MARK_TEST_AS_POSTPONED(gen_checkpoints_reorganize);
  MARK_TEST_AS_POSTPONED(gen_alias_update_after_addr_changed);
  MARK_TEST_AS_POSTPONED(gen_alias_blocking_reg_by_invalid_tx);
  MARK_TEST_AS_POSTPONED(gen_alias_blocking_update_by_invalid_tx);
  MARK_TEST_AS_POSTPONED(gen_wallet_fake_outputs_randomness);
  MARK_TEST_AS_POSTPONED(gen_wallet_fake_outputs_not_enough);
  MARK_TEST_AS_POSTPONED(gen_wallet_spending_coinstake_after_minting);
  MARK_TEST_AS_POSTPONED(gen_wallet_fake_outs_while_having_too_little_own_outs);
  MARK_TEST_AS_POSTPONED(gen_uint_overflow_1);

  MARK_TEST_AS_POSTPONED(after_hard_fork_1_cumulative_difficulty);
  MARK_TEST_AS_POSTPONED(before_hard_fork_1_cumulative_difficulty);
  MARK_TEST_AS_POSTPONED(inthe_middle_hard_fork_1_cumulative_difficulty);
#undef MARK_TEST_AS_POSTPONED
}
//--------------------------------------------------------------------------
static void init_shared_fail_report_if_needed()
{
  const std::string shm_name = command_line::get_arg(g_vm, chaingen_args::arg_shm_name);
  if (shm_name.empty())
    return;

  namespace bip = boost::interprocess;
  try
  {
    bip::shared_memory_object shm(bip::open_only, shm_name.c_str(), bip::read_write);
    g_shm_region.reset(new bip::mapped_region(shm, bip::read_write));
    g_shm_state = static_cast<coretests_shm::shared_state*>(g_shm_region->get_address());
  }
  catch (...)
  {
    g_shm_state = nullptr;
    g_shm_region.reset();
  }
}
//--------------------------------------------------------------------------
int main(int argc, char* argv[])
{
  TRY_ENTRY();
  string_tools::set_module_name_and_folder(argv[0]);

  //set up logging options
  log_space::get_set_log_detalisation_level(true, LOG_LEVEL_2);
  log_space::log_singletone::add_logger(LOGGER_CONSOLE, NULL, NULL, LOG_LEVEL_4);
  
  log_space::log_singletone::add_logger(LOGGER_FILE, 
    log_space::log_singletone::get_default_log_file().c_str(), 
    log_space::log_singletone::get_default_log_folder().c_str());

  log_space::log_singletone::enable_channels("core,currency_protocol,tx_pool,p2p,wallet", false);

  tools::signal_handler::install_fatal([](int sig_number, void* address) {
    LOG_ERROR("\n\nFATAL ERROR\nsig: " << sig_number << ", address: " << address);
    std::fflush(nullptr); // all open output streams are flushed
  });

  // setup custom callstack retrieving function
  epee::misc_utils::get_callstack(tools::get_empty_callstack);

  po::options_description desc_options("Allowed options");
  command_line::add_arg(desc_options, command_line::arg_help);
  command_line::add_arg(desc_options, command_line::arg_log_level);
  command_line::add_arg(desc_options, arg_test_data_path);
  command_line::add_arg(desc_options, arg_generate_test_data);
  command_line::add_arg(desc_options, arg_play_test_data);
  command_line::add_arg(desc_options, arg_generate_and_play_test_data);
  command_line::add_arg(desc_options, arg_test_transactions);
  command_line::add_arg(desc_options, arg_run_single_test);
  command_line::add_arg(desc_options, arg_run_multiple_tests);
  command_line::add_arg(desc_options, arg_enable_debug_asserts);
  command_line::add_arg(desc_options, arg_stop_on_fail);
  command_line::add_arg(desc_options, arg_report_block_stats);
  command_line::add_arg(desc_options, command_line::arg_data_dir, std::string("."));
  command_line::add_arg(desc_options, command_line::arg_stop_after_height);
  command_line::add_arg(desc_options, command_line::arg_disable_ntp);
  command_line::add_arg(desc_options, arg_processes);
  command_line::add_arg(desc_options, arg_worker_id);
  command_line::add_arg(desc_options, arg_run_root);
  command_line::add_arg(desc_options, arg_shm_name);
  command_line::add_arg(desc_options, arg_beep);

  currency::core::init_options(desc_options);
  tools::db::db_backend_selector::init_options(desc_options);
  bool stop_on_first_fail = false;
  bool r = command_line::handle_error_helper(desc_options, [&]()
  {
    po::store(po::parse_command_line(argc, argv, desc_options), g_vm);
    po::notify(g_vm);
    return true;
  });
  if (!r)
    return 1;

  if (command_line::get_arg(g_vm, command_line::arg_help))
  {
    std::cout << desc_options << std::endl;
    return 0;
  }

  if (command_line::has_arg(g_vm, command_line::arg_log_level))
  {
    int new_log_level = command_line::get_arg(g_vm, command_line::arg_log_level);
    if (new_log_level >= LOG_LEVEL_MIN && new_log_level <= LOG_LEVEL_MAX && log_space::get_set_log_detalisation_level(false) != new_log_level)
    {
      log_space::get_set_log_detalisation_level(true, new_log_level);
      LOG_PRINT_L0("LOG_LEVEL set to " << new_log_level);
    }
  }

  if (command_line::has_arg(g_vm, arg_stop_on_fail))
  {
    stop_on_first_fail = command_line::get_arg(g_vm, arg_stop_on_fail);
  }

  g_report_block_stats = command_line::has_arg(g_vm, arg_report_block_stats) && command_line::get_arg(g_vm, arg_report_block_stats);

  const int32_t worker_id = command_line::get_arg(g_vm, arg_worker_id);
  const bool is_worker = (worker_id >= 0);

  const uint32_t processes = command_line::get_arg(g_vm, arg_processes);
  const bool multiprocess_enabled =
    is_worker || (command_line::has_arg(g_vm, arg_processes) && processes > 1);

  if (multiprocess_enabled)
    g_runner = std::make_unique<parallel_test_runner>(g_vm);
  else
    g_runner.reset();

  if (is_worker)
  {
    init_shared_fail_report_if_needed();
    CHECK_AND_ASSERT_MES(g_shm_state != nullptr, 1, "Worker could not attach to multiprocess shared memory");
  }

  bool skip_all_till_the_end = false;
  size_t tests_count = 0;
  size_t unique_tests_count = 0;
  size_t serious_failures_count = 0;
  std::set<std::string> failed_tests;

  typedef std::vector<std::pair<std::string, uint64_t>> tests_running_time_t;
  tests_running_time_t tests_running_time;
  if (command_line::get_arg(g_vm, arg_generate_test_data))
  {
    GENERATE("chain001.dat", gen_simple_chain_001);
  }
  else if (command_line::get_arg(g_vm, arg_play_test_data))
  {
    PLAY("chain001.dat", gen_simple_chain_001);
  }
  else if (command_line::get_arg(g_vm, arg_test_transactions))
  {
    CALL_TEST("TRANSACTIONS TESTS", test_transactions);
  }
  else
  {
    epee::debug::get_set_enable_assert(true, command_line::get_arg(g_vm, arg_enable_debug_asserts)); // don't comment out this: many tests have normal-negative checks (i.e. tx with invalid amount shouldn't be created), so be ready for MANY assertion breaks

    std::unordered_multimap<std::string, size_t> specific_tests_to_run; // test_name -> hf; if empty, all tests should be run
    CHECK_AND_ASSERT_MES(parse_cmd_specific_tests_to_run(specific_tests_to_run), 1, "Error while parsing specific tests to run");

    std::set<std::string> postponed_tests;

    auto is_hf_test_eligible_to_run = [&](const std::string& genclass_str, size_t hardfork) -> bool {
      if (skip_all_till_the_end)
        return false;
      if (specific_tests_to_run.empty())
      {
        if (postponed_tests.count(genclass_str) != 0)
          return false;
      }
      else
      {
        auto it_pair = specific_tests_to_run.equal_range(genclass_str);
        if (it_pair.first == it_pair.second)
          return false;
        bool match = false;
        for(auto it = it_pair.first; it != it_pair.second; ++it)
          if (it->second == SIZE_MAX || hardfork == SIZE_MAX || it->second == hardfork)
            match = true;
        if (!match)
          return false;
      }
      LOG_PRINT_L0("good: " << genclass_str);
      return true;
    };

    auto is_test_eligible_to_run = [&](const std::string& genclass_str) -> bool { return is_hf_test_eligible_to_run(genclass_str, SIZE_MAX); };

    if (specific_tests_to_run.empty())
    {
      CALL_TEST("Random text test", get_random_text_test);
      CALL_TEST("Random state manipulation test", random_state_manupulation_test);
      CALL_TEST("Random evenness test", random_evenness_test);
      CALL_TEST("TRANSACTIONS TESTS", test_transactions);
      CALL_TEST("check_allowed_types_in_variant_container() test", check_allowed_types_in_variant_container_test);
      CALL_TEST("check_u8_str_case_funcs", check_u8_str_case_funcs);
      CALL_TEST("chec_u8_str_matching", chec_u8_str_matching);
      CALL_TEST("test_parse_hardfork_str_mask", test_parse_hardfork_str_mask);
    }

    // Postponed tests list.
    fill_postponed_tests_set(postponed_tests);

    register_all_tests(
      stop_on_first_fail,
      skip_all_till_the_end,
      tests_count,
      unique_tests_count,
      failed_tests,
      tests_running_time,
      is_test_eligible_to_run,
      is_hf_test_eligible_to_run);

    if (multiprocess_enabled)
    {
      const int parent_rc = g_runner->run_parent_if_needed(argc, argv, g_test_jobs);
      if (parent_rc != parallel_test_runner::k_not_parent)
        return parent_rc;
    }

    // run
    run_registered_tests(
      stop_on_first_fail,
      skip_all_till_the_end,
      tests_count,
      unique_tests_count,
      failed_tests,
      tests_running_time,
      is_test_eligible_to_run,
      is_hf_test_eligible_to_run);

    size_t failed_postponed_tests_count = 0;
    uint64_t total_time = 0;
    if (!tests_running_time.empty())
    {
      uint64_t max_time = std::max_element(tests_running_time.begin(), tests_running_time.end(), [](tests_running_time_t::value_type& lhs, tests_running_time_t::value_type& rhs)->bool { return lhs.second < rhs.second; })->second;
      uint64_t max_test_name_len = std::max_element(tests_running_time.begin(), tests_running_time.end(), [](tests_running_time_t::value_type& lhs, tests_running_time_t::value_type& rhs)->bool { return lhs.first.size() < rhs.first.size(); })->first.size();
      size_t bar_width = 70;

      if (!is_worker)
      {
        for (auto& i : tests_running_time)
        {
          bool failed = failed_tests.count(i.first) != 0;
          bool postponed = postponed_tests.count(i.first) != 0;
          if (failed && postponed)
            ++failed_postponed_tests_count;
          std::string bar(bar_width * i.second / max_time, '#');
          std::cout << (failed ? (postponed ? concolor::yellow : concolor::magenta) : concolor::green) << std::left << std::setw(max_test_name_len + 1) << i.first << "\t" << std::setw(10) << i.second << " ms \t" << bar << std::endl;
          total_time += i.second;
        }
      }
      else
      {
        for (const auto& i : tests_running_time)
          total_time += i.second;

        for (const auto& name : failed_tests)
          if (postponed_tests.count(name) != 0)
            ++failed_postponed_tests_count;
      }
    }

    if (skip_all_till_the_end && !is_worker)
      std::cout << ENDL << concolor::yellow << "(execution interrupted at the first failure; not all tests were run)" << ENDL; 

    serious_failures_count = failed_tests.size() - failed_postponed_tests_count;

    if (is_worker)
    {
      parallel_test_runner::worker_report rep;
      rep.worker_id = static_cast<uint32_t>(worker_id);
      rep.processes = command_line::get_arg(g_vm, chaingen_args::arg_processes);
      rep.tests_count = tests_count;
      rep.unique_tests_count = unique_tests_count;
      rep.total_time_ms = total_time;
      rep.tests_running_time = tests_running_time;
      rep.failed_tests = failed_tests;
      rep.skip_all_till_the_end = skip_all_till_the_end;
      if (g_report_block_stats)
        rep.block_stats = g_test_block_stats;
      rep.exit_code = (serious_failures_count == 0 ? 0 : 1);

      if (g_runner)
        (void)g_runner->write_worker_report(rep);
    }

    if (!is_worker)
    {
      if (!postponed_tests.empty())
      {
        std::cout << concolor::yellow << std::endl << postponed_tests.size() << " POSTPONED TESTS:" << std::endl;
        for (const auto& el : postponed_tests)
          std::cout << "  " << el << std::endl;
      }

      std::cout << (serious_failures_count == 0 ? concolor::green : concolor::magenta);
      std::cout << "\nREPORT:\n";
      std::cout << "  Unique tests run: " << unique_tests_count << std::endl;
      std::cout << "  Total tests run:  " << tests_count << std::endl;

      std::cout << "  Failures:         " << serious_failures_count << " (postponed failures: " << failed_postponed_tests_count << ")" << std::endl;
      std::cout << "  Postponed:        " << postponed_tests.size() << std::endl;
      std::cout << "  Total time:       " << total_time / 1000 << " s. (" << (tests_count > 0 ? total_time / tests_count : 0) << " ms per test in average)" << std::endl;

      if (!failed_tests.empty())
      {
        std::cout << "FAILED/POSTPONED TESTS:\n";
        for (auto& test_name : failed_tests)
        {
          bool postponed = postponed_tests.count(test_name) != 0;
          std::cout << "  " << (postponed ? "POSTPONED: " : "FAILED:    ") << test_name << '\n';
        }
      }

      std::cout << concolor::normal << std::endl;

      if (g_report_block_stats)
      {
        LOG_PRINT2(BLOCK_STATS_LOG_FILENAME, "===== FINAL BLOCK STATS REPORT (" << g_test_block_stats.size() << " tests) =====", LOG_LEVEL_0);
        for (const auto& p : g_test_block_stats)
        {
          LOG_PRINT2(BLOCK_STATS_LOG_FILENAME,
            p.first
            << "  chain_size=" << p.second.blockchain_size
            << "  top_height=" << p.second.top_block_height
            << "  alt_blocks=" << p.second.alt_blocks_count
            << "  pool_txs="   << p.second.pool_tx_count,
            LOG_LEVEL_0);
        }
        print_block_stats_table(g_test_block_stats);
      }
    }
  }

  /*{
    std::cout << concolor::magenta << "Wrong arguments" << concolor::normal << std::endl;
    std::cout << desc_options << std::endl;
    return 2;
  }*/
#ifdef _WIN32
  if(command_line::has_arg(g_vm, arg_beep))
  {
    ::Beep(1050, 1000);
  }
#endif

  return serious_failures_count == 0 ? 0 : 1;

  CATCH_ENTRY_L0("main", 1);
}

// Global scope debug helper functions. Can be called from VS Immediate window, for instance.
const char* hash2str(const crypto::hash& h)
{
  static std::string s;
  s = epee::string_tools::pod_to_hex(h);
  return s.c_str();
}

void hash2log(const crypto::hash& h)
{
  LOG_PRINT("!dbg hash: " << h, LOG_LEVEL_0);
}

void tx2log(const currency::transaction& tx)
{
  currency::transaction ltx = tx;
  LOG_PRINT("!dbg transaction: " << currency::get_transaction_hash(ltx) << ENDL << currency::obj_to_json_str(ltx), LOG_LEVEL_0);
}

const char* amount2log(const uint64_t amount)
{
  static std::string s;
  s = currency::print_money_brief(amount);
  LOG_PRINT("!dbg amount: " << s, LOG_LEVEL_0);
  return s.c_str();
}
