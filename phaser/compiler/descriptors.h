#pragma once

#include <string>
#include <unordered_map>
#include <vector>

#if defined(PHASER_USE_GOOGLE_DESCRIPTORS) && PHASER_USE_GOOGLE_DESCRIPTORS
#include "google/protobuf/descriptor.h"
#else
#include "phaser/compiler/standalone_descriptors.h"
#endif

namespace phaser::schema {

#if defined(PHASER_USE_GOOGLE_DESCRIPTORS) && PHASER_USE_GOOGLE_DESCRIPTORS
using google::protobuf::Descriptor;
using google::protobuf::EnumDescriptor;
using google::protobuf::EnumValueDescriptor;
using google::protobuf::FieldDescriptor;
using google::protobuf::FileDescriptor;
using google::protobuf::OneofDescriptor;
#endif

bool IsMapEntry(const Descriptor* message);

// Owns all descriptor identities for a single plugin request. Neither backend
// needs a global pool or generated definitions of custom options.
class DescriptorSet {
 public:
  explicit DescriptorSet(const std::vector<std::string>& proto_files);
  DescriptorSet(const DescriptorSet&) = delete;
  DescriptorSet& operator=(const DescriptorSet&) = delete;

  const FileDescriptor* FindFile(const std::string& name) const;
  // Original FileDescriptorProto, excluding only SourceCodeInfo. In particular
  // this retains explicit defaults, JSON names, extensions and unknown fields.
  const std::string& EmbeddedBytes(const FileDescriptor* file) const {
    return embedded_.at(file);
  }

 private:
#if defined(PHASER_USE_GOOGLE_DESCRIPTORS) && PHASER_USE_GOOGLE_DESCRIPTORS
  google::protobuf::DescriptorPool pool_;
#else
  std::unordered_map<std::string, FileDescriptor> files_;
#endif
  std::unordered_map<const FileDescriptor*, std::string> embedded_;
};

}  // namespace phaser::schema
