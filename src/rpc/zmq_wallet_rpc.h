#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include "serialization/keyvalue_serialization.h"

namespace currency
{
  namespace zmq_wallet_rpc
  {
    constexpr char prefix[] = "ZANWRPC1";
    constexpr size_t prefix_size = sizeof(prefix) - 1;
    constexpr size_t max_request_size = 16 * 1024 * 1024;
    constexpr size_t max_response_size = 64 * 1024 * 1024;

    struct request
    {
      std::string uri;
      std::string body;

      BEGIN_KV_SERIALIZE_MAP()
        KV_SERIALIZE(uri)
        KV_SERIALIZE(body)
      END_KV_SERIALIZE_MAP()
    };

    struct response
    {
      uint32_t code = 0;
      std::string body;

      BEGIN_KV_SERIALIZE_MAP()
        KV_SERIALIZE(code)
        KV_SERIALIZE(body)
      END_KV_SERIALIZE_MAP()
    };
  }
}
