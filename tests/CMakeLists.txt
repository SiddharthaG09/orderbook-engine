add_executable(lob_tests
  test_smoke.cpp
  test_types.cpp
  test_pool.cpp
  test_intrusive_list.cpp
  test_ladder.cpp
  test_book.cpp
  test_engine.cpp
  test_differential.cpp
)
target_link_libraries(lob_tests PRIVATE lob GTest::gtest_main)
target_compile_options(lob_tests PRIVATE ${LOB_WARNINGS})

include(GoogleTest)
gtest_discover_tests(lob_tests)
