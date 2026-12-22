# Krexo menu benchmark

Run `make benchmark` from the repository root with a native C compiler and a POSIX clock. The benchmark renders the stock `krexo.conf` and `assets/background.bmp` into a 1024×768 BGRX framebuffer in RAM. A changed theme, font or background can cause a checksum mismatch. Each workload must match the pre-optimization framebuffer checksum before the program reports a score.

An untimed regression test compares buffered Up-arrow navigation with full redraws at 1024×768 (32-bit) and 1280×1024 (24-bit BIOS), including wraparound and countdown cancellation.

Each run warms up the renderer and takes the median of 11 batches per workload. A batch contains five forced redraws or 100 alternating updates. The session adds one BMP redraw, two selection changes and four countdown updates. The solid menu is measured separately. File loading, firmware, physical framebuffer latency and the five-second timeout are excluded.

The score is 100 × 3.6840 ms divided by the session time. Higher is faster. The initial run on the reference host sets 100 points. Compare builds on the same machine with the same compiler flags.

## Results

Medians of five alternating runs per build on an AMD Ryzen 5 7600 with GCC 16.2.1 and `-O2 -ffreestanding`. The baseline uses the renderer from `edf787b`. Each row is aggregated independently.

| Workload | Baseline (ms) | Optimized (ms) | Speedup |
| --- | ---: | ---: | ---: |
| BMP menu | 3.0040 | 0.6757 | 4.45× |
| Selection | 0.2282 | 0.0696 | 3.28× |
| Countdown | 0.0564 | 0.0170 | 3.32× |
| Solid menu | 1.4597 | 0.2379 | 6.14× |
| Session | 3.6844 | 0.8879 | 4.15× |

Median score rose from 100.0 to 414.9. The four checksums matched in every run. QEMU menu screenshots matched byte for byte for BIOS and UEFI. The original UEFI handoff faulted during the sample kernel's HHDM test in both benchmark builds. After the paging fix, BIOS and UEFI both passed that test in QEMU.

For a sanitizer check, run `make benchmark CFLAGS="-fsanitize=address,undefined -fno-sanitize-recover=all"`. Instrumentation affects timings.
