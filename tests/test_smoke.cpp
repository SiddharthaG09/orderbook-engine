#include <gtest/gtest.h>

#include <lob/version.hpp>

TEST(Smoke, ToolchainAndHarnessWork) {
  EXPECT_EQ(lob::kVersionMajor, 0);
  EXPECT_GE(lob::kVersionMinor, 1);
}
