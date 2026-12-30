#pragma once
#include <string>
#include <vector>
#include <cstdint>
#include <boost/system/error_code.hpp>
#include <boost/asio/ip/address.hpp>

namespace tools {
namespace socks5 {
struct socks5_proxy_params
{
  std::string proxy_host = "127.0.0.1";
  uint16_t    proxy_port = 9150;
  bool        use_remote_dns = false;

  unsigned int connect_timeout_ms = 15000;
  unsigned int recv_timeout_ms = 15000;
};

struct socks5_endpoint_config
{
  socks5_proxy_params proxy{};
  std::string target_url{};
};

struct socks5_proxy_settings
{
  std::optional<socks5_endpoint_config> transactions;
  std::optional<socks5_endpoint_config> blocks;
};

template<bool is_ssl, class base_transport = epee::net_utils::blocked_mode_client_t<is_ssl>>
class socks5_proxy_transport : public base_transport
{
public:
  socks5_proxy_transport() = default;

  void set_socks_proxy(const std::string& host, uint16_t port)
  {
    m_proxy_host = host;
    m_proxy_port = port;
  }

  void set_use_remote_dns(bool v) { m_use_remote_dns = v; }

  bool connect(const std::string& dest_host, const std::string& dest_port, unsigned int connect_timeout_ms, unsigned int recv_timeout_ms,
    const std::string& bind_ip = "0.0.0.0")
  {
    // https over socks5
    if constexpr (is_ssl)
    {
      this->set_delay_handshake(true);
    }

    // 1) TCP connect to SOCKS5 proxy through BASE transport
    if (!base_transport::connect(m_proxy_host, std::to_string(m_proxy_port), connect_timeout_ms, recv_timeout_ms, bind_ip))
      return false;

    // 2) SOCKS5 greeting: [0x05, 0x01, 0x00] -> [0x05, 0x00]
    {
      const unsigned char greet[] = {0x05, 0x01, 0x00};
      if (!base_transport::send(greet, sizeof(greet)))
        return false;

      std::string resp;
      if (!base_transport::recv_n(resp, 2))
        return false;
      if (resp.size() != 2)
        return false;

      const unsigned char ver = static_cast<unsigned char>(resp[0]);
      const unsigned char mth = static_cast<unsigned char>(resp[1]);
      if (!(ver == 0x05 && mth == 0x00)) // 0x00 - "no authentication"
        return false; // unsupported auth
    }

    // 3) SOCKS5 CONNECT to the target host:port through the proxy
    {
      std::vector<unsigned char> req;
      req.reserve(4 + 1 + dest_host.size() + 2);

      req.push_back(0x05); // VER
      req.push_back(0x01); // CMD = CONNECT
      req.push_back(0x00); // RSV

      // ATYP + DST.ADDR
      boost::system::error_code ec;
      auto ip_parsed = boost::asio::ip::make_address(dest_host, ec);
      const bool addr_is_ip = (!m_use_remote_dns && !ec);

      if (addr_is_ip && ip_parsed.is_v4())
      {
        req.push_back(0x01); // ATYP = IPv4
        const auto bytes = ip_parsed.to_v4().to_bytes();
        req.insert(req.end(), bytes.begin(), bytes.end());
      }
      else if (addr_is_ip && ip_parsed.is_v6())
      {
        req.push_back(0x04); // ATYP = IPv6
        const auto bytes = ip_parsed.to_v6().to_bytes();
        req.insert(req.end(), bytes.begin(), bytes.end());
      }
      else
      {
        req.push_back(0x03); // ATYP = DOMAIN
        if (dest_host.size() > 255)
          return false;
        req.push_back(static_cast<unsigned char>(dest_host.size()));
        req.insert(req.end(), dest_host.begin(), dest_host.end());
      }

      // DST.PORT (network byte order)
      int port;
      try { port = std::stoi(dest_port); }
      catch (...) { return false; }

      const uint16_t p = static_cast<uint16_t>(port);
      req.push_back(static_cast<unsigned char>((p >> 8) & 0xFF));
      req.push_back(static_cast<unsigned char>( p       & 0xFF));

      if (!base_transport::send(req.data(), req.size()))
        return false;

      // resp: VER REP RSV ATYP [BND.ADDR] [BND.PORT]
      std::string head;
      if (!base_transport::recv_n(head, 4))
        return false;
      if (head.size() != 4)
        return false;

      const unsigned char r_ver  = static_cast<unsigned char>(head[0]);
      const unsigned char r_rep  = static_cast<unsigned char>(head[1]);
      const unsigned char r_atyp = static_cast<unsigned char>(head[3]);

      if (r_ver != 0x05)
        return false;
      if (r_rep != 0x00)
        return false; // success

      size_t addr_len = 0;
      if (r_atyp == 0x01)
        addr_len = 4;
      else if (r_atyp == 0x04)
        addr_len = 16;
      else if (r_atyp == 0x03)
      {
        std::string len_buf;
        if (!base_transport::recv_n(len_buf, 1))
          return false;
        if (len_buf.size() != 1)
          return false;
        addr_len = static_cast<unsigned char>(len_buf[0]);
      }
      else
      {
        return false;
      }
      
      // continue read BND.ADDR + BND.PORT (2 bytes)
      std::string drain;
      if (!base_transport::recv_n(drain, static_cast<int64_t>(addr_len + 2)))
        return false;
      if (drain.size() != addr_len + 2)
        return false;
    }

    // here we have established a tunnel to dest_host:dest_port
    if constexpr (is_ssl)
    {
      try 
      {
        this->set_domain(dest_host);
        this->do_handshake();
      }
      catch (const std::exception& e) 
      {
        LOG_ERROR("SOCKS5 TLS handshake failed: " << e.what());
        this->disconnect();
        return false;
      }
      catch (...)
      {
        LOG_ERROR("SOCKS5 TLS handshake failed.");
        this->disconnect();
        return false;
      }

    }
    return true;
  }

  bool connect(const std::string& dest_host, int dest_port, unsigned int timeout_ms, const std::string& bind_ip = "0.0.0.0")
  {
    return connect(dest_host, std::to_string(dest_port), timeout_ms, timeout_ms, bind_ip);
  }

  bool connect(const std::string& dest_host, int dest_port, unsigned int connect_timeout_ms, unsigned int recv_timeout_ms, const std::string& bind_ip = "0.0.0.0")
  {
    return connect(dest_host, std::to_string(dest_port), connect_timeout_ms, recv_timeout_ms, bind_ip);
  }

  // u_long (BE) overload for compatibility
  bool connect(unsigned long ip_be, int dest_port, unsigned int connect_timeout_ms, unsigned int recv_timeout_ms,
    const std::string& bind_ip = "0.0.0.0")
  {
    unsigned char b0 = static_cast<unsigned char>( ip_be        & 0xFF);
    unsigned char b1 = static_cast<unsigned char>((ip_be >> 8)  & 0xFF);
    unsigned char b2 = static_cast<unsigned char>((ip_be >> 16) & 0xFF);
    unsigned char b3 = static_cast<unsigned char>((ip_be >> 24) & 0xFF);
    const std::string addr = std::to_string(b0) + "." + std::to_string(b1) + "." + std::to_string(b2) + "." + std::to_string(b3);
    return connect(addr, dest_port, connect_timeout_ms, recv_timeout_ms, bind_ip);
  }

  bool connect(unsigned long ip_be, int dest_port, unsigned int timeout_ms, const std::string& bind_ip = "0.0.0.0")
  {
    return connect(ip_be, dest_port, timeout_ms, timeout_ms, bind_ip);
  }

private:
  std::string m_proxy_host = "127.0.0.1";
  int m_proxy_port = 9050;
  bool m_use_remote_dns = true;
};

namespace detail
{
  // SOCKS5 adapter helpers (SFINAE)
  // Apply proxy/DNS/timeout to any transport iff it has:
  //   set_socks_proxy(std::string,uint16_t)
  //   set_use_remote_dns(bool)
  //   set_timeouts(unsigned,unsigned)
  // Otherwise it's a no-op.
  // Usage: apply_socks5_cfg(tr); before connect()/invoke().
  // Config: socks5_proxy_settings. To support a new transport, implement the setters.

  // set_socks_proxy(host, port)
  template<class T>
  inline auto try_set_socks_proxy(T& tr, const std::string& host, uint16_t port, int)
    -> decltype(tr.set_socks_proxy(std::string(), uint16_t()), void())
  {
    tr.set_socks_proxy(host, port);
  }

  template<class T>
  inline void try_set_socks_proxy(T&, const std::string&, uint16_t, long) {}

  // set_use_remote_dns(bool)
  template<class T>
  inline auto try_set_use_remote_dns(T& tr, bool v, int)
    -> decltype(tr.set_use_remote_dns(bool()), void())
  {
    tr.set_use_remote_dns(v);
  }

  template<class T>
  inline void try_set_use_remote_dns(T&, bool, long) {}

  // set_timeouts(connect_ms, recv_ms)
  template<class T>
  inline auto try_set_timeouts(T& tr, unsigned conn_ms, unsigned recv_ms, int)
    -> decltype(tr.set_timeouts(unsigned(), unsigned()), void())
  {
    tr.set_timeouts(conn_ms, recv_ms);
  }

  template<class T>
  inline void try_set_timeouts(T&, unsigned, unsigned, long) {}

  template<typename Transport>
  inline void apply_socks5_cfg(Transport& tr, const socks5_proxy_params& p)
  {
    if (p.proxy_host.empty() || p.proxy_port == 0)
      return;

    detail::try_set_socks_proxy(tr, p.proxy_host, p.proxy_port, 0);
    detail::try_set_use_remote_dns(tr, p.use_remote_dns, 0);
    detail::try_set_timeouts(tr, p.connect_timeout_ms, p.recv_timeout_ms, 0);
  }
} // namespace detail

// public helpers
template<typename Transport>
inline void apply_socks5_cfg(Transport& tr, const socks5_proxy_params& p)
{
  detail::apply_socks5_cfg(tr, p);
}

template<typename Transport>
inline void apply_socks5_cfg(Transport& tr, const socks5_endpoint_config& ep)
{
  detail::apply_socks5_cfg(tr, ep.proxy);
}
} // namespace socks5
} // namespace tools
