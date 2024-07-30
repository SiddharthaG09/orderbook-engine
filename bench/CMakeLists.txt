add_executable(lob_bench
  bench_book.cpp
)
target_link_libraries(lob_bench PRIVATE lob benchmark::benchmark_main)
target_compile_options(lob_bench PRIVATE ${LOB_WARNINGS})

add_executable(lob_latency
  latency_harness.cpp
)
target_link_libraries(lob_latency PRIVATE lob)
target_compile_options(lob_latency PRIVATE ${LOB_WARNINGS})
