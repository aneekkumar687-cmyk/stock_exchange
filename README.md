# MiniX: a C++20 Limit Order Book & Matching Engine

A small, deterministic single-threaded matching engine with pooled order nodes, fixed-point integer pricing, lock-free SPSC queues, a `poll()`-based TCP gateway, and a CRC-32–protected binary journal for deterministic replay.

```
 trader_terminal / liquidity_bot ──TCP──▶ GATEWAY thread ══SPSC══▶ ENGINE thread ══SPSC══▶ GATEWAY thread ──TCP──▶ clients
                                          (parse, validate,        (journal, match,        (route events,
                                           stamp logical time)      pure + deterministic)   market data fan-out)
                                                                         │
                                                                         └──▶ journal.bin ──▶ replay (same checksum)
```

## Build & Test

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

To build and test with AddressSanitizer + UndefinedBehaviorSanitizer:

```bash
cmake -B build-san -DCMAKE_BUILD_TYPE=Debug -DMINIX_ENABLE_SANITIZERS=ON
cmake --build build-san -j
ctest --test-dir build-san --output-on-failure
```

## Run

```bash
./build/exchange 9000
./build/liquidity_bot AAPL 150
./build/trader_terminal AAPL
```

Press Ctrl-C on `exchange` to print the event-stream FNV-1a checksum, then verify deterministic replay:

```bash
./build/replay journal.bin
```

## Benchmarks

Run `./build/bench` on your machine and paste the actual output here along with CPU model, compiler version, and build flags.

## Design Notes & Known Trade-offs

- **Pooled order nodes, not fully zero-allocation yet:** `Order` structs live in a pre-allocated intrusive free-list `MemoryPool` (eagerly faulted at startup), while price levels use `std::map<Price, Level>` and order ID lookup uses `std::unordered_map<OrderId, Order *>` (reserved to 16,384 entries).
- **CRC-32 journal format:** `journal.bin` starts with a 16-byte header (`MNXJRNL1`, version, `sizeof(InboundOrder)`) followed by `[InboundOrder][crc32]` records. Note: host endianness and ABI layout apply.
- **Not yet implemented:** self-trade prevention (STP), flat/intrusive price-level indexing to remove `std::map`/`std::unordered_map` allocations, and `fsync` durability options.
