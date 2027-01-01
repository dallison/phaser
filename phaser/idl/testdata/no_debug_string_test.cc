// Copyright 2024-2026 David Allison
// All Rights Reserved
// See LICENSE file for licensing information.

// bank=true with debug_string=false: the generated bank entry must compile
// (no StreamTo referencing the omitted operator<<) and the bank's
// debug-string entry points must report an error rather than dereference
// a null stream_to.

#include <sstream>

#include "gtest/gtest.h"
#include "phaser/idl/testdata/reading.phaser.h"
#include "phaser/runtime/phaser_bank.h"

using Reading = idltest::legacy::generated::Reading;

TEST(NoDebugStringBank, DebugStringReportsMissingSupport) {
  Reading reading;
  std::ostringstream os;
  absl::Status status =
      ::phaser::PhaserStreamTo("idltest.legacy.Reading", reading, os, 0);
  EXPECT_TRUE(status.ok() == false);
  EXPECT_EQ(status.code(), absl::StatusCode::kInvalidArgument);

  absl::StatusOr<std::string> text =
      ::phaser::PhaserBankDebugString("idltest.legacy.Reading", reading);
  ASSERT_FALSE(text.ok());
  EXPECT_EQ(text.status().code(), absl::StatusCode::kInvalidArgument);
}
