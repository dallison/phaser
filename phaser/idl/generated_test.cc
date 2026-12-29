#include <string>

#include "gtest/gtest.h"
#include "phaser/idl/testdata/batch.phaser.h"
#include "phaser/runtime/phaser_bank_protobuf.h"
#include "phaser/runtime/wireformat.h"

namespace {

using idltest::generated::Batch;
using idltest::legacy::generated::Reading;

// Compare against hand-encoded bytes, not just a round trip through the
// same generator. A wrong packing default could otherwise pass both ways.
TEST(GeneratedIdl, Proto2UnpackedByDefaultAndExplicitPackedZigzag) {
  Reading reading;
  reading.set_sensor_id(150);
  reading.add_samples(1);
  reading.add_samples(2);
  reading.add_changes(-1);
  reading.add_changes(2);
  const std::string wire =
      "\x08\x96\x01"
      "\x10\x01\x10\x02"
      "\x1a\x02\x01\x04";
  phaser::ProtoBuffer buffer;
  ASSERT_TRUE(reading.Serialize(buffer).ok());
  EXPECT_EQ(std::string(buffer.data(), buffer.size()), wire);
  EXPECT_EQ(reading.SerializedSize(), wire.size());
  EXPECT_EQ(reading.SerializeAsString(), wire);

  Reading parsed;
  ASSERT_TRUE(parsed.ParseFromString(wire));
  EXPECT_EQ(parsed.sensor_id(), 150u);
  ASSERT_EQ(parsed.samples_size(), 2u);
  EXPECT_EQ(parsed.samples(1), 2u);
  ASSERT_EQ(parsed.changes_size(), 2u);
  EXPECT_EQ(parsed.changes(0), -1);
  EXPECT_EQ(parsed.changes(1), 2);
}

TEST(GeneratedIdl, Proto3PackedByDefaultAndExplicitUnpacked) {
  Batch batch;
  batch.add_samples(3);
  batch.add_samples(4);
  batch.add_offsets(5);
  batch.add_offsets(6);
  const std::string wire =
      "\x2a\x02\x03\x04"
      "\x30\x05\x30\x06";
  phaser::ProtoBuffer buffer;
  ASSERT_TRUE(batch.Serialize(buffer).ok());
  EXPECT_EQ(std::string(buffer.data(), buffer.size()), wire);
  EXPECT_EQ(batch.SerializedSize(), wire.size());
  EXPECT_EQ(batch.SerializeAsString(), wire);

  Batch parsed;
  ASSERT_TRUE(parsed.ParseFromString(wire));
  ASSERT_EQ(parsed.samples_size(), 2u);
  EXPECT_EQ(parsed.samples(1), 4u);
  ASSERT_EQ(parsed.offsets_size(), 2u);
  EXPECT_EQ(parsed.offsets(1), 6u);
}

TEST(GeneratedIdl, UnpackedFixedAndEnumVectorsCountOnlyTheirOwnTags) {
  Batch batch;
  auto* calibration = batch.mutable_calibration();
  calibration->add_coefficients(0x12345678);
  calibration->add_quality(Reading::GOOD);
  calibration->add_quality(Reading::UNKNOWN);
  const std::string wire =
      "\x0d\x78\x56\x34\x12"
      "\x10\x01\x10\xac\x02";
  EXPECT_EQ(calibration->SerializedSize(), wire.size());
  EXPECT_EQ(calibration->SerializeAsString(), wire);
  // The parent must encode the exact length of the nested message.
  EXPECT_EQ(batch.SerializeAsString(), "\x42\x0a" + wire);
}

TEST(GeneratedIdl, OptionalPresenceSurvivesOneofSwitchAndRoundTrip) {
  Batch batch;
  EXPECT_FALSE(batch.has_sequence());
  batch.set_sequence(0);
  batch.set_error_text("retry");
  ASSERT_TRUE(batch.has_error_text());
  batch.mutable_reading()->set_sensor_id(9);
  EXPECT_FALSE(batch.has_error_text());
  EXPECT_TRUE(batch.has_sequence());
  batch.mutable_origin()->set_site("west");
  auto entry = batch.add_dimensions();
  entry->set_key("height");
  entry->set_value(42);

  Batch parsed;
  ASSERT_TRUE(parsed.ParseFromString(batch.SerializeAsString()));
  EXPECT_TRUE(parsed.has_sequence());
  EXPECT_EQ(parsed.sequence(), 0u);
  ASSERT_TRUE(parsed.has_reading());
  EXPECT_EQ(parsed.reading().sensor_id(), 9u);
  EXPECT_EQ(parsed.origin().site(), "west");
  ASSERT_EQ(parsed.dimensions_size(), 1u);
  EXPECT_EQ(parsed.dimensions(0).key(), "height");
  EXPECT_EQ(parsed.dimensions(0).value(), 42);
  parsed.clear_sequence();
  EXPECT_FALSE(parsed.has_sequence());
  EXPECT_TRUE(parsed.has_reading());
}

TEST(GeneratedIdl, EmbeddedDescriptorsRetainNonAccessorDeclarations) {
  auto batch = phaser::PhaserBankProtobufDescriptor(Batch::FullName());
  ASSERT_TRUE(batch.ok()) << batch.status();
  auto reading = phaser::PhaserBankProtobufDescriptor(Reading::FullName());
  ASSERT_TRUE(reading.ok()) << reading.status();

  const auto* sequence = (*batch)->FindFieldByName("sequence");
  ASSERT_NE(sequence, nullptr);
  EXPECT_EQ(sequence->json_name(), "seq");
  ASSERT_NE(sequence->containing_oneof(), nullptr);
  EXPECT_EQ(sequence->real_containing_oneof(), nullptr);
  EXPECT_EQ((*batch)->real_oneof_decl_count(), 1);
  const auto* dimensions = (*batch)->FindFieldByName("dimensions");
  ASSERT_NE(dimensions, nullptr);
  EXPECT_TRUE(dimensions->is_map());

  const auto* scale = (*reading)->FindFieldByName("scale");
  ASSERT_NE(scale, nullptr);
  EXPECT_EQ(scale->default_value_int32(), -16);
  EXPECT_TRUE((*reading)->IsReservedName("old_value"));
  EXPECT_TRUE((*reading)->IsReservedNumber(8));
  EXPECT_FALSE((*reading)->IsReservedNumber(9));
  EXPECT_TRUE((*reading)->IsExtensionNumber(199));
  EXPECT_FALSE((*reading)->IsExtensionNumber(200));
  const auto* units = (*reading)->file()->FindExtensionByName("units");
  ASSERT_NE(units, nullptr);
  EXPECT_EQ(units->number(), 100);
  EXPECT_EQ(units->containing_type(), *reading);

  const auto* service = (*batch)->file()->FindServiceByName("Collector");
  ASSERT_NE(service, nullptr);
  const auto* rpc = service->FindMethodByName("Upload");
  ASSERT_NE(rpc, nullptr);
  EXPECT_TRUE(rpc->client_streaming());
  EXPECT_FALSE(rpc->server_streaming());
  EXPECT_EQ(rpc->input_type(), *batch);
  EXPECT_EQ(rpc->output_type(), *reading);
}

}  // namespace
