#include <string>

#include "absl/types/span.h"
#include "gtest/gtest.h"
#include "phaser/idl/testdata/packet_ros/robot/msg/Collections.phaser.h"
#include "phaser/idl/testdata/packet_ros/robot/msg/Packet.phaser.h"
#include "phaser/idl/testdata/robot/msg/Collections.phaser.h"
#include "phaser/idl/testdata/robot/msg/Packet.phaser.h"
#include "phaser/runtime/ros_wireformat.h"
#include "phaser/runtime/wireformat.h"

namespace {

using namespace std::string_literals;
using robot::generated::Packet;
using RosPacket = robot::ros_api::Packet;

// ROS uses declaration order and a count only for the dynamic array.
const std::string kRosWire =
    "\x07\x00\x00\x00"                    // header.seq
    "\x09\x00\x00\x00\x0a\x00\x00\x00"    // header.stamp
    "\x03\x00\x00\x00map"                 // header.frame_id
    "\xfe"                                // delta = -2
    "\xff\xff\x2c\x01"                    // samples = [-1, 300]
    "\x02\x00\x00\x00\x00\xfe"            // codes = [0, 254]
    "\xfd\x01"                            // reading.bias, status.ready
    "\x02\x00\x00\x00\x14\x00\x00\x00"s;  // timeout

// Both arrays are packed. Negative int32 values sign-extend to ten bytes,
// including the int16 inside the fixed array and the byte inside Reading.
const std::string kProtoWire =
    "\x22\x0d\x08\x07\x12\x04\x08\x09\x10\x0a\x1a\x03map"       // 4
    "\x40\xfe\xff\xff\xff\xff\xff\xff\xff\xff\x01"              // 8
    "\x1a\x0c\xff\xff\xff\xff\xff\xff\xff\xff\xff\x01\xac\x02"  // 3
    "\x0a\x03\x00\xfe\x01"                                      // 1
    "\x2a\x0b\x08\xfd\xff\xff\xff\xff\xff\xff\xff\xff\x01"      // 5
    "\x12\x02\x08\x01"                                          // 2
    "\x8a\x01\x04\x08\x02\x10\x14"s;                            // 17

TEST(GeneratedRosIdl, RosFieldsUseDeclaredWidthsAndExtents) {
  RosPacket packet;
  packet.header->seq = 7;
  packet.header->stamp = ::ros::Time(9, 10);
  packet.header->frame_id = "map";
  packet.delta = -2;
  ASSERT_EQ(packet.samples.size(), 2u);
  packet.samples[0] = -1;
  packet.samples[1] = 300;
  packet.codes.push_back(0);
  packet.codes.push_back(254);
  packet.reading->bias = -3;
  packet.status->ready = true;
  packet.timeout = ::ros::Duration(2, 20);

  std::string ros;
  ASSERT_TRUE(packet.SerializeToROSString(&ros).ok());
  EXPECT_EQ(ros, kRosWire);
  EXPECT_EQ(packet.ROSSerializedSize(), kRosWire.size());
  EXPECT_EQ(packet.SerializeAsString(), kProtoWire);
}

TEST(GeneratedRosIdl, ProtobufAccessorsReadNumberedFields) {
  Packet packet;
  ASSERT_TRUE(packet.ParseFromString(kProtoWire));
  EXPECT_EQ(packet.header().seq(), 7u);
  EXPECT_EQ(packet.header().stamp().seconds(), 9);
  EXPECT_EQ(packet.header().stamp().nanos(), 10);
  EXPECT_EQ(packet.header().frame_id(), "map");
  EXPECT_EQ(packet.delta(), -2);
  ASSERT_EQ(packet.samples_size(), 2u);
  EXPECT_EQ(packet.samples(0), -1);
  EXPECT_EQ(packet.samples(1), 300);
  ASSERT_EQ(packet.codes_size(), 2u);
  EXPECT_EQ(packet.codes(0), 0u);
  EXPECT_EQ(packet.codes(1), 254u);
  EXPECT_EQ(packet.reading().bias(), -3);
  EXPECT_TRUE(packet.status().ready());
  EXPECT_EQ(packet.timeout().seconds(), 2);
  EXPECT_EQ(packet.timeout().nanos(), 20);

  std::string ros;
  ASSERT_TRUE(packet.SerializeToROSString(&ros).ok());
  EXPECT_EQ(ros, kRosWire);
}

TEST(GeneratedRosIdl, DirectConversionsMatchBothWireFormats) {
  phaser::ROSBuffer ros;
  ASSERT_TRUE(Packet::ProtobufToROS(kProtoWire, ros).ok());
  EXPECT_EQ(ros.AsString(), kRosWire);

  phaser::ProtoBuffer proto;
  ASSERT_TRUE(
      RosPacket::ROSToProtobuf(absl::MakeConstSpan(kRosWire), proto).ok());
  EXPECT_EQ(std::string(proto.data(), proto.size()), kProtoWire);
}

TEST(GeneratedRosIdl, MixedCollectionsRetainShapeAcrossBothApis) {
  // Only vectors have count prefixes. Each string has its own byte length,
  // even in a fixed array. Constants interleaved with fields use no bytes.
  const std::string wire =
      "\x01\x00"                              // flags[2]
      "\x02\x00\x00\x00"                      // gains count
      "\x00\x00\xc0\x3f\x00\x00\x00\xc0"      // 1.5, -2
      "\x01\x00\x00\x00x\x01\x00\x00\x00y"    // axes[2]
      "\x02\x00\x00\x00"                      // labels count
      "\x00\x00\x00\x00\x03\x00\x00\x00p\0q"  // "", "p\0q"
      "\x80\x7f"                              // readings[2]
      "\x02\x00\x00\x00\x00\x01"              // states
      "\x07\x00\x00\x00\x08\x00\x00\x00"      // stamps[1]
      "\x01\x00\x00\x00"                      // offsets count
      "\xff\xff\xff\xff\x09\x00\x00\x00"      // -1 sec, 9 nsec
      "\x00\x00\x00\x00"                      // empty ids
      "\x00\x00\x00\x00\x00\x00\xf4\x3f"s;    // limits[1] = 1.25
  robot::ros_api::Collections ros;
  ASSERT_TRUE(ros.ParseFromROS(absl::MakeConstSpan(wire)).ok());
  robot::generated::Collections proto;
  ASSERT_TRUE(proto.ParseFromString(ros.SerializeAsString()));
  ASSERT_EQ(proto.flags_size(), 2);
  EXPECT_TRUE(proto.flags(0));
  EXPECT_FALSE(proto.flags(1));
  ASSERT_EQ(proto.gains_size(), 2);
  EXPECT_EQ(proto.gains(0), 1.5f);
  EXPECT_EQ(proto.gains(1), -2.0f);
  ASSERT_EQ(proto.axes_size(), 2);
  EXPECT_EQ(proto.axes(0), "x");
  EXPECT_EQ(proto.axes(1), "y");
  ASSERT_EQ(proto.labels_size(), 2);
  EXPECT_EQ(proto.labels(0), "");
  EXPECT_EQ(proto.labels(1), "p\0q"s);
  ASSERT_EQ(proto.readings_size(), 2);
  EXPECT_EQ(proto.readings(0).bias(), -128);
  EXPECT_EQ(proto.readings(1).bias(), 127);
  ASSERT_EQ(proto.states_size(), 2);
  EXPECT_FALSE(proto.states(0).ready());
  EXPECT_TRUE(proto.states(1).ready());
  ASSERT_EQ(proto.stamps_size(), 1);
  EXPECT_EQ(proto.stamps(0).seconds(), 7);
  EXPECT_EQ(proto.stamps(0).nanos(), 8);
  ASSERT_EQ(proto.offsets_size(), 1);
  EXPECT_EQ(proto.offsets(0).seconds(), -1);
  EXPECT_EQ(proto.offsets(0).nanos(), 9);
  EXPECT_EQ(proto.ids_size(), 0);
  ASSERT_EQ(proto.limits_size(), 1);
  EXPECT_EQ(proto.limits(0), 1.25);
  std::string result;
  ASSERT_TRUE(proto.SerializeToROSString(&result).ok());
  EXPECT_EQ(result, wire);
}

TEST(GeneratedRosIdl, RosMetadataExcludesFieldNumbers) {
  EXPECT_EQ(Packet::FullName(), "robot.Packet");
  EXPECT_EQ(Packet::RosDataType(), "robot/Packet");
  const std::string separator = "\n" + std::string(80, '=') + "\nMSG: ";
  EXPECT_EQ(Packet::RosDefinition(),
            "int8 NOMINAL=1\nHeader header\nint8 delta\nint16[2] samples\n"
            "char[] codes\nReading reading\nother_msgs/Status status\n"
            "duration timeout\n" +
                separator +
                "std_msgs/Header\nuint32 seq\ntime stamp\n"
                "string frame_id\n" +
                separator + "robot/Reading\nbyte bias\n" + separator +
                "other_msgs/Status\nbool ready\n");
  // ROS 1 substitutes each nested message's MD5 in the parent schema.
  EXPECT_EQ(Packet::RosMd5(), "f0128b448676c7fff5547dff87554145");
  EXPECT_EQ(RosPacket::RosMd5(), Packet::RosMd5());
}

}  // namespace
