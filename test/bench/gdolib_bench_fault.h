// BENCH ONLY: declares the fault switch added by gdolib-bench-faults.patch, so an ESPHome
// lambda can set it. Add to a bench config with `esphome: includes: [test/bench/gdolib_bench_fault.h]`.
#pragma once
extern "C" volatile int gdo_bench_fault;
