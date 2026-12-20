#pragma once
// Small TCP client shared by liquidity_bot and trader_terminal.
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "core/types.h"
#include "gateway/protocol.h"

namespace client {
namespace proto = exchange::gateway::protocol;

class Client {
public:
  ~Client() { if (fd_ >= 0) ::close(fd_); }

  bool connect_to(const char *host, std::uint16_t port) {
    ::signal(SIGPIPE, SIG_IGN);
    fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd_ < 0) return false;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (::inet_pton(AF_INET, host, &addr.sin_addr) != 1) return false;
    if (::connect(fd_, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0) return false;
    int on = 1;
    ::setsockopt(fd_, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
    ::fcntl(fd_, F_SETFL, ::fcntl(fd_, F_GETFL, 0) | O_NONBLOCK);
    return true;
  }

  [[nodiscard]] int fd() const { return fd_; }

  // Returns the client_order_id used.
  std::uint32_t new_order(const char *symbol, bool buy, bool market, std::uint8_t tif,
                          exchange::core::Price price, std::uint32_t qty) {
    auto m = proto::make<proto::NewOrderMsg>(proto::MSG_NEW_ORDER);
    m.client_order_id = next_id_++;
    copy_symbol(m.symbol, symbol);
    m.side = buy ? proto::SIDE_BUY : proto::SIDE_SELL;
    m.order_type = market ? proto::TYPE_MARKET : proto::TYPE_LIMIT;
    m.tif = tif; m.price = price; m.quantity = qty;
    send_all(&m, sizeof(m));
    return m.client_order_id;
  }
  void cancel(const char *symbol, std::uint32_t id) {
    auto m = proto::make<proto::CancelOrderMsg>(proto::MSG_CANCEL_ORDER);
    m.client_order_id = id;
    copy_symbol(m.symbol, symbol);
    send_all(&m, sizeof(m));
  }

  // Waits up to timeout_ms for data, then calls on_msg(type, bytes) per frame.
  // Returns false when the server closed the connection.
  template <typename Fn> bool poll_messages(int timeout_ms, Fn &&on_msg) {
    pollfd p{fd_, POLLIN, 0};
    if (::poll(&p, 1, timeout_ms) > 0 && (p.revents & (POLLIN | POLLHUP))) {
      std::uint8_t buf[16384];
      const ssize_t n = ::recv(fd_, buf, sizeof(buf), 0);
      if (n == 0) return false;
      if (n > 0) rx_.insert(rx_.end(), buf, buf + n);
      else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) return false;
    }
    std::size_t off = 0;
    while (rx_.size() - off >= sizeof(proto::Header)) {
      const auto h = proto::decode<proto::Header>(rx_.data() + off);
      if (h.length < sizeof(proto::Header) || rx_.size() - off < h.length) break;
      on_msg(h.type, rx_.data() + off);
      off += h.length;
    }
    rx_.erase(rx_.begin(), rx_.begin() + static_cast<std::ptrdiff_t>(off));
    return true;
  }

private:
  static void copy_symbol(char *dst, const char *src) {
    std::memset(dst, 0, 8);
    std::memcpy(dst, src, std::min<std::size_t>(std::strlen(src), 8));
  }
  void send_all(const void *data, std::size_t n) {
    const auto *p = static_cast<const std::uint8_t *>(data);
    while (n > 0) {
      const ssize_t w = ::send(fd_, p, n, MSG_NOSIGNAL_FLAG);
      if (w > 0) { p += w; n -= static_cast<std::size_t>(w); continue; }
      if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
        pollfd pf{fd_, POLLOUT, 0}; ::poll(&pf, 1, 100); continue;
      }
      if (w < 0 && errno == EINTR) continue;
      return;
    }
  }
#ifdef MSG_NOSIGNAL
  static constexpr int MSG_NOSIGNAL_FLAG = MSG_NOSIGNAL;
#else
  static constexpr int MSG_NOSIGNAL_FLAG = 0;
#endif
  int fd_{-1};
  std::uint32_t next_id_{1};
  std::vector<std::uint8_t> rx_;
};

} // namespace client
