#pragma once

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "core/clock.h"
#include "core/spsc_queue.h"
#include "gateway/protocol.h"
#include "matching/events.h"
#include "matching/request.h"

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

namespace exchange::gateway {

inline constexpr std::size_t INBOUND_QUEUE_CAPACITY = 1U << 14;
inline constexpr std::size_t OUTBOUND_QUEUE_CAPACITY = 1U << 16;
inline constexpr std::size_t MAX_PENDING_SEND_BYTES = 1U << 20; // slow-client cutoff

using InboundQueue = core::SPSCQueue<matching::InboundOrder, INBOUND_QUEUE_CAPACITY>;
using OutboundQueue = core::SPSCQueue<matching::Event, OUTBOUND_QUEUE_CAPACITY>;

class Gateway {
public:
  Gateway(InboundQueue &inbound, OutboundQueue &outbound)
      : inbound_(inbound), outbound_(outbound) {}
  ~Gateway() { shutdown(); }
  Gateway(const Gateway &) = delete;
  Gateway &operator=(const Gateway &) = delete;

  [[nodiscard]] bool start(std::uint16_t port, const char *bind_address = "127.0.0.1") {
    ::signal(SIGPIPE, SIG_IGN);
    listen_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd_ < 0) return false;
    int on = 1;
    ::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (::inet_pton(AF_INET, bind_address, &addr.sin_addr) != 1 ||
        ::bind(listen_fd_, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0 ||
        ::listen(listen_fd_, 128) != 0 || !set_non_blocking(listen_fd_)) {
      shutdown();
      return false;
    }
    return true;
  }

  void run(const std::atomic<bool> &stop) {
    std::vector<pollfd> fds;
    while (!stop.load(std::memory_order_acquire)) {
      drain_outbound();
      flush_all();

      fds.clear();
      fds.push_back({listen_fd_, POLLIN, 0});
      for (const auto &[fd, s] : sessions_)
        fds.push_back({fd, static_cast<short>(POLLIN | (s.pending() ? POLLOUT : 0)), 0});

      const int ready = ::poll(fds.data(), fds.size(), 1 /*ms*/);
      if (ready < 0 && errno != EINTR) break;
      if (ready > 0) {
        if (fds[0].revents & POLLIN) accept_all();
        for (std::size_t i = 1; i < fds.size(); ++i) {
          const auto it = sessions_.find(fds[i].fd);
          if (it == sessions_.end()) continue;
          Session &s = it->second;
          const short ev = fds[i].revents;
          if (ev & POLLIN) read_from(s);
          if (ev & POLLOUT) flush(s);
          if ((ev & (POLLERR | POLLNVAL)) || ((ev & POLLHUP) && !(ev & POLLIN))) s.dead = true;
        }
      }
      reap_dead();
    }
  }

  [[nodiscard]] std::uint16_t port() const {
    sockaddr_in addr{}; socklen_t len = sizeof(addr);
    if (::getsockname(listen_fd_, reinterpret_cast<sockaddr *>(&addr), &len) != 0) return 0;
    return ntohs(addr.sin_port);
  }
  [[nodiscard]] std::size_t session_count() const { return sessions_.size(); }

private:
  struct Session {
    int fd{-1};
    core::ParticipantId participant{0};
    std::vector<std::uint8_t> in, out;
    std::size_t out_offset{0};
    bool dead{false};
    [[nodiscard]] bool pending() const { return out.size() > out_offset; }
  };

  // ------------------------------------------------------------ sockets --
  static bool set_non_blocking(int fd) {
    const int flags = ::fcntl(fd, F_GETFL, 0);
    return flags != -1 && ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
  }

  void accept_all() {
    for (;;) {
      const int fd = ::accept(listen_fd_, nullptr, nullptr);
      if (fd < 0) return; // EAGAIN: no more pending connections
      int on = 1;
      ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
#ifdef SO_NOSIGPIPE
      ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
      if (!set_non_blocking(fd)) { ::close(fd); continue; }
      Session s;
      s.fd = fd;
      s.participant = next_participant_++;
      by_participant_[s.participant] = fd;
      sessions_.emplace(fd, std::move(s));
    }
  }

  void read_from(Session &s) {
    std::uint8_t buffer[16384];
    const ssize_t n = ::recv(s.fd, buffer, sizeof(buffer), 0);
    if (n > 0) on_bytes(s, buffer, static_cast<std::size_t>(n));
    else if (n == 0) s.dead = true;
    else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) s.dead = true;
  }

  void flush(Session &s) {
    while (s.out_offset < s.out.size()) {
      const ssize_t n = ::send(s.fd, s.out.data() + s.out_offset, s.out.size() - s.out_offset, MSG_NOSIGNAL);
      if (n > 0) { s.out_offset += static_cast<std::size_t>(n); continue; }
      if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
      if (n < 0 && errno == EINTR) continue;
      s.dead = true;
      return;
    }
    s.out.clear();
    s.out_offset = 0;
  }

  void flush_all() { for (auto &[fd, s] : sessions_) if (s.pending() && !s.dead) flush(s); }

  void reap_dead() {
    for (auto it = sessions_.begin(); it != sessions_.end();) {
      if (!it->second.dead) { ++it; continue; }
      by_participant_.erase(it->second.participant);
      ::close(it->first);
      it = sessions_.erase(it);
    }
  }

  void shutdown() {
    for (auto &[fd, s] : sessions_) ::close(fd);
    sessions_.clear();
    by_participant_.clear();
    if (listen_fd_ >= 0) { ::close(listen_fd_); listen_fd_ = -1; }
  }

  // ------------------------------------------------- bytes -> InboundOrder --
  void on_bytes(Session &s, const std::uint8_t *data, std::size_t n) {
    s.in.insert(s.in.end(), data, data + n);
    std::size_t offset = 0;
    while (s.in.size() - offset >= sizeof(protocol::Header)) {
      const auto header = protocol::decode<protocol::Header>(s.in.data() + offset);
      const std::uint16_t expected = protocol::expected_length(header.type);
      // Unknown type, wrong length or garbage framing: drop the connection.
      if (expected == 0 || header.length != expected || header.type >= protocol::MSG_EXEC_REPORT) {
        s.dead = true;
        return;
      }
      if (s.in.size() - offset < header.length) break; // wait for the rest
      dispatch(s, s.in.data() + offset, header.type);
      offset += header.length;
    }
    s.in.erase(s.in.begin(), s.in.begin() + static_cast<std::ptrdiff_t>(offset));
  }

  void dispatch(Session &s, const std::uint8_t *msg, std::uint8_t type) {
    matching::InboundOrder order{};
    order.participant_id = s.participant;
    order.timestamp = clock_.next();

    if (type == protocol::MSG_NEW_ORDER) {
      const auto m = protocol::decode<protocol::NewOrderMsg>(msg);
      fill_common(order, m.symbol, m.client_order_id);
      order.action = matching::RequestAction::ADD;
      order.price = m.price;
      order.qty = m.quantity;
      if (m.side == protocol::SIDE_BUY) order.side = core::Side::BUY;
      else if (m.side == protocol::SIDE_SELL) order.side = core::Side::SELL;
      else return reject_now(s, order, matching::ReasonCode::INVALID_SIDE);

      if (m.order_type == protocol::TYPE_LIMIT) order.type = core::OrderType::LIMIT;
      else if (m.order_type == protocol::TYPE_MARKET) order.type = core::OrderType::MARKET;
      else return reject_now(s, order, matching::ReasonCode::INVALID_ORDER_TYPE);

      switch (m.tif) {
      case protocol::TIF_GTC: order.tif = core::TimeInForce::GTC; break;
      case protocol::TIF_IOC: order.tif = core::TimeInForce::IOC; break;
      case protocol::TIF_FOK: order.tif = core::TimeInForce::FOK; break;
      case protocol::TIF_POST_ONLY: order.tif = core::TimeInForce::POST_ONLY; break;
      default: return reject_now(s, order, matching::ReasonCode::INVALID_TIF);
      }
    } else if (type == protocol::MSG_CANCEL_ORDER) {
      const auto m = protocol::decode<protocol::CancelOrderMsg>(msg);
      fill_common(order, m.symbol, m.client_order_id);
      order.action = matching::RequestAction::CANCEL;
    } else { // MSG_MODIFY_ORDER
      const auto m = protocol::decode<protocol::ModifyOrderMsg>(msg);
      fill_common(order, m.symbol, m.client_order_id);
      order.action = matching::RequestAction::MODIFY;
      order.price = m.new_price;
      order.qty = m.new_quantity;
    }

    if (!inbound_.push(order)) reject_now(s, order, matching::ReasonCode::QUEUE_FULL);
  }

  void fill_common(matching::InboundOrder &order, const char *symbol, std::uint32_t client_id) const {
    std::memcpy(order.symbol.data(), symbol, order.symbol.size());
    order.order_id = core::make_order_id(order.participant_id, client_id);
  }

  void reject_now(Session &s, const matching::InboundOrder &order, matching::ReasonCode reason) {
    matching::Event e{};
    e.type = matching::EventType::REJECTED;
    e.order_id = order.order_id; e.participant = s.participant;
    e.symbol = order.symbol; e.reason = reason;
    send_exec(s, protocol::EXEC_REJECT, e, 0, 0, false);
  }

  // ----------------------------------------------------- Event -> bytes --
  void drain_outbound() {
    matching::Event e{};
    for (int budget = 8192; budget > 0 && outbound_.pop(e); --budget) route(e);
  }

  void route(const matching::Event &e) {
    using matching::EventType;
    switch (e.type) {
    case EventType::ACCEPTED:  to_participant(e.participant, protocol::EXEC_ACK, e, e.qty, e.qty, false); break;
    case EventType::REJECTED:  to_participant(e.participant, protocol::EXEC_REJECT, e, 0, 0, false); break;
    case EventType::CANCELED:  to_participant(e.participant, protocol::EXEC_CANCELED, e, e.qty, 0, false); break;
    case EventType::REDUCED:   to_participant(e.participant, protocol::EXEC_REDUCED, e, e.remaining, e.remaining, false); break;
    case EventType::TRADE: {
      to_participant(e.participant, protocol::EXEC_FILL, e, e.qty, e.remaining, false);
      matching::Event maker = e; // same trade, seen from the maker's side
      maker.order_id = e.counter_order_id;
      maker.side = core::opposite(e.side);
      to_participant(e.counter_participant, protocol::EXEC_FILL, maker, e.qty, e.counter_remaining, true);
      auto msg = protocol::make<protocol::MdTradeMsg>(protocol::MSG_MD_TRADE);
      std::memcpy(msg.symbol, e.symbol.data(), sizeof(msg.symbol));
      msg.price = e.price; msg.quantity = e.qty;
      msg.taker_side = e.side == core::Side::BUY ? protocol::SIDE_BUY : protocol::SIDE_SELL;
      broadcast(msg);
      break;
    }
    case EventType::LEVEL_UPDATE: {
      auto msg = protocol::make<protocol::MdLevelMsg>(protocol::MSG_MD_LEVEL);
      std::memcpy(msg.symbol, e.symbol.data(), sizeof(msg.symbol));
      msg.side = e.side == core::Side::BUY ? protocol::SIDE_BUY : protocol::SIDE_SELL;
      msg.price = e.price; msg.quantity = e.qty;
      broadcast(msg);
      break;
    }
    }
  }

  void to_participant(core::ParticipantId who, std::uint8_t exec_type, const matching::Event &e,
                      core::Quantity qty, core::Quantity remaining, bool maker) {
    const auto p = by_participant_.find(who);
    if (p == by_participant_.end()) return;
    const auto s = sessions_.find(p->second);
    if (s != sessions_.end()) send_exec(s->second, exec_type, e, qty, remaining, maker);
  }

  void send_exec(Session &s, std::uint8_t exec_type, const matching::Event &e,
                 core::Quantity qty, core::Quantity remaining, bool maker) {
    auto msg = protocol::make<protocol::ExecReportMsg>(protocol::MSG_EXEC_REPORT);
    msg.exec_type = exec_type;
    msg.client_order_id = core::client_part(e.order_id);
    std::memcpy(msg.symbol, e.symbol.data(), sizeof(msg.symbol));
    msg.side = e.side == core::Side::BUY ? protocol::SIDE_BUY : protocol::SIDE_SELL;
    msg.price = e.price; msg.quantity = qty; msg.remaining = remaining;
    msg.reason = static_cast<std::uint16_t>(e.reason);
    msg.is_maker = maker ? 1 : 0;
    enqueue_bytes(s, &msg, sizeof(msg));
  }

  template <typename Msg> void broadcast(const Msg &msg) {
    for (auto &[fd, s] : sessions_) enqueue_bytes(s, &msg, sizeof(msg));
  }

  void enqueue_bytes(Session &s, const void *data, std::size_t n) {
    if (s.dead) return;
    if (s.out.size() - s.out_offset + n > MAX_PENDING_SEND_BYTES) { s.dead = true; return; }
    const auto *p = static_cast<const std::uint8_t *>(data);
    s.out.insert(s.out.end(), p, p + n);
  }

  InboundQueue &inbound_;
  OutboundQueue &outbound_;
  int listen_fd_{-1};
  core::LogicalClock clock_;
  core::ParticipantId next_participant_{1};
  std::unordered_map<int, Session> sessions_;
  std::unordered_map<core::ParticipantId, int> by_participant_;
};

} // namespace exchange::gateway
