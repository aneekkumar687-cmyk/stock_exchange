# MiniX: a small stock exchange in C++20

```
 trader_terminal / liquidity_bot ──TCP──▶ GATEWAY thread ══SPSC══▶ ENGINE thread ══SPSC══▶ GATEWAY thread ──TCP──▶ clients
                                          (parse, validate,        (journal, match,        (route events,
                                           stamp logical time)      pure + deterministic)   market data fan-out)
                                                                         │
                                                                         └──▶ journal.bin ──▶ replay (same checksum)
```

Build:  `cmake -B build && cmake --build build -j`
Test:   `./build/test_order_book`
Bench:  `./build/bench`
Run:    `./build/exchange 9000`, then `./build/liquidity_bot AAPL 150`, then `./build/trader_terminal AAPL`
Proof:  Ctrl-C the exchange (prints a checksum), then `./build/replay journal.bin` prints the same one.
