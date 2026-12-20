#pragma once


#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace exchange::gateway::protocol {

enum MsgType : std::uint8_t {
  MSG_NEW_ORDER = 0x10,
  MSG_CANCEL_ORDER = 0x11,
  MSG_MODIFY_ORDER = 0x12,
  MSG_EXEC_REPORT = 0x20, 
  MSG_MD_TRADE = 0x30,    
  MSG_MD_LEVEL = 0x31,    
};

enum ExecType : std::uint8_t {
  EXEC_ACK = 1, EXEC_REJECT, EXEC_CANCELED, EXEC_REDUCED, EXEC_FILL,
};

inline constexpr std::uint8_t SIDE_BUY = 1, SIDE_SELL = 2;
inline constexpr std::uint8_t TYPE_LIMIT = 1, TYPE_MARKET = 2;
inline constexpr std::uint8_t TIF_GTC = 1, TIF_IOC = 2, TIF_FOK = 3, TIF_POST_ONLY = 4;

#define WIRE __attribute__((packed))

struct WIRE Header { std::uint16_t length; std::uint8_t type; };

struct WIRE NewOrderMsg {
  Header header; std::uint32_t client_order_id; char symbol[8];
  std::uint8_t side; std::uint8_t order_type; std::uint8_t tif;
  std::int64_t price; std::uint32_t quantity;
};
struct WIRE CancelOrderMsg { Header header; std::uint32_t client_order_id; char symbol[8]; };
struct WIRE ModifyOrderMsg {
  Header header; std::uint32_t client_order_id; char symbol[8];
  std::int64_t new_price; std::uint32_t new_quantity;
};
struct WIRE ExecReportMsg {
  Header header; std::uint8_t exec_type; std::uint32_t client_order_id; char symbol[8];
  std::uint8_t side; std::int64_t price; std::uint32_t quantity; std::uint32_t remaining;
  std::uint16_t reason; std::uint8_t is_maker;
};
struct WIRE MdTradeMsg {
  Header header; char symbol[8]; std::int64_t price; std::uint32_t quantity; std::uint8_t taker_side;
};
struct WIRE MdLevelMsg {
  Header header; char symbol[8]; std::uint8_t side; std::int64_t price; std::uint32_t quantity;
};
#undef WIRE

static_assert(sizeof(Header) == 3);
static_assert(sizeof(NewOrderMsg) == 30);
static_assert(sizeof(CancelOrderMsg) == 15);
static_assert(sizeof(ModifyOrderMsg) == 27);
static_assert(sizeof(ExecReportMsg) == 36);
static_assert(sizeof(MdTradeMsg) == 24);
static_assert(sizeof(MdLevelMsg) == 24);

inline constexpr std::size_t MAX_MESSAGE_BYTES = 64;

[[nodiscard]] constexpr std::uint16_t expected_length(std::uint8_t type) noexcept {
  switch (type) {
  case MSG_NEW_ORDER: return sizeof(NewOrderMsg);
  case MSG_CANCEL_ORDER: return sizeof(CancelOrderMsg);
  case MSG_MODIFY_ORDER: return sizeof(ModifyOrderMsg);
  case MSG_EXEC_REPORT: return sizeof(ExecReportMsg);
  case MSG_MD_TRADE: return sizeof(MdTradeMsg);
  case MSG_MD_LEVEL: return sizeof(MdLevelMsg);
  default: return 0;
  }
}

template <typename Msg> [[nodiscard]] inline Msg make(std::uint8_t type) noexcept {
  Msg msg{};
  msg.header.length = sizeof(Msg);
  msg.header.type = type;
  return msg;
}


template <typename Msg> [[nodiscard]] inline Msg decode(const std::uint8_t *buffer) noexcept {
  static_assert(std::is_trivially_copyable_v<Msg>);
  Msg msg{};
  std::memcpy(&msg, buffer, sizeof(Msg));
  return msg;
}

} // namespace exchange::gateway::protocol
