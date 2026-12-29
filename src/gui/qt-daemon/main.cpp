// Copyright (c) 2014-2018 Zano Project
// Copyright (c) 2014-2018 The Louisdor Project
// Copyright (c) 2012-2013 The Boolberry developers
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <QApplication>
#include <boost/algorithm/string/predicate.hpp>
#include "application/mainwindow.h"
#include "qdebug.h"
#include <string_view>
#include <thread>
#include <math.h>
//#include "qtlogger.h"
#include "include_base_utils.h"
#include "common/command_line.h"
#include "currency_core/currency_config.h"
#ifdef Q_OS_DARWIN
#include "application/urleventfilter.h"
#endif

static bool has_deeplink_argument(int argc, const char* const argv[])
{
  const std::string full_deeplink_option = std::string("--") + command_line::arg_deeplink.name;
  for (int i = 1; i < argc; ++i)
  {
    const std::string_view arg(argv[i]);
    const auto option_name = arg.substr(0, arg.find('='));
    if (option_name.size() > 2 && boost::starts_with(full_deeplink_option, option_name))
      return true;
  }
  return false;
}

int main(int argc, char *argv[])
{
  if (argc > 2 && has_deeplink_argument(argc, argv))
  {
    std::cerr << "--" << command_line::arg_deeplink.name << " must be the only command-line argument" << std::endl;
    return 1;
  }

//#if defined(ARCH_CPU_X86_64) && _MSC_VER <= 1800
       // VS2013's CRT only checks the existence of FMA3 instructions, not the
       // enabled-ness of them at the OS level (this is fixed in VS2015). We force
       // off usage of FMA3 instructions in the CRT to avoid using that path and
       // hitting illegal instructions when running on CPUs that support FMA3, but
       // OSs that don't. Because we use the static library CRT we have to call
       // this function once in each DLL.
       // See http://crbug.com/436603.
//       _set_FMA3_enable(0);
//#endif  // ARCH_CPU_X86_64 && _MSC_VER <= 1800
  
  if(argc > 1)
    std::cout << argv[1] << std::endl;

#ifdef _MSC_VER 
  #ifdef _WIN64
  _set_FMA3_enable(0);
  #endif
  //mutex to let InnoSetup know about running instance
  ::CreateMutexA(NULL, FALSE, CURRENCY_NAME_BASE "_instance");
  //::CreateMutex(NULL, FALSE, "Global\\" CURRENCY_NAME_BASE "_instance");
#endif


#ifdef WIN32
  WCHAR sz_file_name[MAX_PATH + 1] = L"";
  ::GetModuleFileNameW(NULL, sz_file_name, MAX_PATH + 1);
  std::string path_to_process_utf8 = epee::string_encoding::wstring_to_utf8(sz_file_name);
#else
  std::string path_to_process_utf8 = argv[0];
#endif

  TRY_ENTRY();
  epee::string_tools::set_module_name_and_folder(path_to_process_utf8);

  log_space::get_set_log_detalisation_level(true, LOG_LEVEL_0);
  log_space::get_set_need_thread_id(true, true);
  log_space::log_singletone::enable_channels("core,currency_protocol,tx_pool,p2p,wallet");


  QApplication app(argc, argv);

  MainWindow viewer;
  if (!viewer.init_backend(argc, argv))
  {
    return 1;
  }

#ifdef Q_OS_DARWIN
  URLEventFilter url_event_filter(&viewer);
  app.installEventFilter(&url_event_filter);
#endif

  app.installNativeEventFilter(&viewer);
  viewer.setWindowTitle(CURRENCY_NAME_BASE);
  viewer.show_inital();

  int res = app.exec();
  LOG_PRINT_L0("Process exit with code: " << res);
  return res;
  CATCH_ENTRY2(0);
}
