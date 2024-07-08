add_executable(lob_bench
  bench_smoke.cpp
)
target_link_libraries(lob_bench PRIVATE lob benchmark::benchmark_main)
target_compile_options(lob_bench PRIVATE ${LOB_WARNINGS})
