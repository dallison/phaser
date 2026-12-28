#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "phaser/compiler/descriptors.h"

namespace phaser::schema {

// Custom options from phaser/options.proto. Preserve presence separately:
// an empty ros_message enables ROS metadata, and array_size=0 is invalid.
struct MessageMetadata {
  bool present = false;
  std::string data_type;
  std::vector<std::string> constants;
  std::string source_definition;
};

struct FieldMetadata {
  std::string type;
  std::string name;
  std::string nested_md5_text;
  std::string nested_data_type;
  std::string nested_source_definition;
};

struct EnumMetadata {
  bool present = false;
  std::string type;
};

struct EnumValueMetadata {
  bool ignore = false;
  std::string name;
  std::string value;
};

std::optional<uint32_t> ArraySize(const FieldDescriptor* field);
MessageMetadata RosMetadata(const Descriptor* message);
FieldMetadata RosMetadata(const FieldDescriptor* field);
EnumMetadata RosMetadata(const EnumDescriptor* enumeration);
EnumValueMetadata RosMetadata(const EnumValueDescriptor* value);

}  // namespace phaser::schema
