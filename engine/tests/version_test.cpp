#include <gtest/gtest.h>
#include "condor/version.h"

TEST(VersionTest, ReturnsVersion) {
    EXPECT_EQ(condor::version(), "0.1.0");
}