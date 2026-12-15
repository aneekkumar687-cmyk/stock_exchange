# stock_exchange

A low-latency, deterministic **Limit Order Book & Matching Engine** built from scratch in **C++20** with zero-allocation hot paths, fixed-point integer pricing, and no exceptions (`-fno-exceptions`).

## Architecture & Roadmap
- **Core Types (`src/core/types.hpp`)**: Fixed-point `int64_t` prices (no floating-point non-determinism), fixed-size `Symbol` (no heap-allocated `std::string`), trivially copyable order/event structs, and cache-friendly layout.
- **Zero-Allocation Infrastructure**: Custom intrusive memory pool, cache-aware SPSC ring buffer, and `std::pmr::monotonic_buffer_resource`.
- **Limit Order Book & Matching Engine**: Price-time priority (FIFO queues per price level) supporting Limit, Market, IOC, FOK, Stop, Stop-Limit, Iceberg, and Post-Only orders, plus partial fills, cancels, and modifications.
- **Symbol Router**: Multi-symbol routing across independent order books.

## Build & Run
```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/stock_exchange
```
