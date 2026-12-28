#include "phaser/compiler/descriptors.h"

#include <cstdint>
#include <string>
#include <string_view>

#include "gtest/gtest.h"
#include "phaser/compiler/gen.h"
#include "phaser/compiler/options.h"
#include "phaser/idl/wire.h"

namespace phaser::schema {
namespace {

using idl::Bytes;
using idl::Integer;

// Construct the request directly so the same tests run against both
// backends without building protoc or any generated message classes.
std::string Field(std::string_view name, uint64_t number,
                  FieldDescriptor::Type type, uint64_t label = 1,
                  const std::string& extra = {}) {
  return Bytes(2, Bytes(1, name) + Integer(3, number) + Integer(4, label) +
                      Integer(5, static_cast<uint64_t>(type)) + extra);
}

TEST(Descriptors, LinksReferencesAndPreservesEmbedding) {
  const auto dep = Bytes(1, "base.proto") + Bytes(2, "base") +
                   Bytes(4, Bytes(1, "Imported")) + Bytes(12, "proto3");
  const auto entry =
      Bytes(1, "ItemsEntry") + Field("key", 1, FieldDescriptor::TYPE_STRING) +
      Field("value", 2, FieldDescriptor::TYPE_INT32) + Bytes(7, Integer(7, 1));
  const auto message =
      Bytes(1, "Outer") +
      Field("inner", 1, FieldDescriptor::TYPE_MESSAGE, 1,
            Bytes(6, ".pkg.Outer.Inner")) +
      Field("other", 2, FieldDescriptor::TYPE_MESSAGE, 1,
            Bytes(6, ".base.Imported")) +
      Field("items", 3, FieldDescriptor::TYPE_MESSAGE, 3,
            Bytes(6, ".pkg.Outer.ItemsEntry")) +
      Bytes(3,
            Bytes(1, "Inner") + Field("back", 1, FieldDescriptor::TYPE_MESSAGE,
                                      1, Bytes(6, ".pkg.Outer"))) +
      Bytes(3, entry);
  const auto file = Bytes(1, "outer.proto") + Bytes(2, "pkg") +
                    Bytes(3, "base.proto") + Bytes(4, message) +
                    Bytes(12, "proto3") + Bytes(500, "opaque");
  const DescriptorSet set({dep, file + Bytes(9, Bytes(1, ""))});
  const auto* outer_file = set.FindFile("outer.proto");
  ASSERT_NE(outer_file, nullptr);
  EXPECT_EQ(set.EmbeddedBytes(outer_file), file);
  EXPECT_EQ(outer_file->dependency(0), set.FindFile("base.proto"));
  const auto* outer = outer_file->message_type(0);
  const auto* inner = outer->nested_type(0);
  EXPECT_EQ(inner->containing_type(), outer);
  EXPECT_EQ(inner->field(0)->message_type(), outer);
  EXPECT_EQ(outer->FindFieldByName("inner")->message_type(), inner);
  EXPECT_EQ(outer->field(1)->message_type(),
            outer_file->dependency(0)->message_type(0));
  EXPECT_TRUE(outer->field(2)->is_map());
  EXPECT_TRUE(IsMapEntry(outer->field(2)->message_type()));
  EXPECT_FALSE(outer->field(2)->is_packable());
}

TEST(Descriptors, EffectivePackingAndOneofPresence) {
  const auto repeated = Field("plain", 1, FieldDescriptor::TYPE_INT32, 3) +
                        Field("packed", 2, FieldDescriptor::TYPE_INT32, 3,
                              Bytes(8, Integer(2, 1))) +
                        Field("unpacked", 3, FieldDescriptor::TYPE_INT32, 3,
                              Bytes(8, Integer(2, 0)));
  const auto oneofs =
      Field("real", 4, FieldDescriptor::TYPE_STRING, 1, Integer(9, 0)) +
      Field("optional_num", 5, FieldDescriptor::TYPE_INT32, 1,
            Integer(9, 1) + Integer(17, 1)) +
      Bytes(8, Bytes(1, "choice")) + Bytes(8, Bytes(1, "_optional_num"));
  const auto proto2 =
      Bytes(1, "old.proto") + Bytes(4, Bytes(1, "Old") + repeated);
  const auto proto3 = Bytes(1, "new.proto") + Bytes(12, "proto3") +
                      Bytes(4, Bytes(1, "New") + repeated + oneofs);
  const DescriptorSet set({proto2, proto3});
  const auto* old = set.FindFile("old.proto")->message_type(0);
  const auto* current = set.FindFile("new.proto")->message_type(0);
  EXPECT_FALSE(old->field(0)->is_packed());
  EXPECT_TRUE(current->field(0)->is_packed());
  for (const auto* type : {old, current}) {
    EXPECT_TRUE(type->field(1)->is_packed());
    EXPECT_FALSE(type->field(2)->is_packed());
  }
  EXPECT_NE(current->field(3)->real_containing_oneof(), nullptr);
  EXPECT_NE(current->field(4)->containing_oneof(), nullptr);
  EXPECT_EQ(current->field(4)->real_containing_oneof(), nullptr);
  EXPECT_EQ(current->field(4)->camelcase_name(), "optionalNum");
}

TEST(Descriptors, DecodesOptionsWithoutRegisteredExtensions) {
  const auto options = Bytes(1, "phaser/options.proto") + Bytes(12, "proto3");
  const auto message =
      Bytes(1, "Sample") +
      Field("values", 1, FieldDescriptor::TYPE_INT32, 3,
            Bytes(8, Integer(50001, 0) + Bytes(50002, Bytes(1, "int8")))) +
      Bytes(7, Bytes(50001, Bytes(1, "demo/Sample") + Bytes(2, "int8 A=1")) +
                   Bytes(50001, Bytes(2, "int8 B=2")));
  const auto file = Bytes(1, "test.proto") + Bytes(12, "proto3") +
                    Bytes(3, "phaser/options.proto") + Bytes(4, message);
  const DescriptorSet set({options, file});
  const auto* sample = set.FindFile("test.proto")->message_type(0);
  const auto metadata = RosMetadata(sample);
  EXPECT_TRUE(metadata.present);
  EXPECT_EQ(metadata.data_type, "demo/Sample");
  ASSERT_EQ(metadata.constants.size(), 2u);
  EXPECT_EQ(metadata.constants[1], "int8 B=2");
  EXPECT_EQ(RosMetadata(sample->field(0)).type, "int8");
  EXPECT_EQ(ArraySize(sample->field(0)), 0u);
}

TEST(Generator, EmitsOnlyRequestedFilesAndDiscardsPartialErrors) {
  idl::Request request;
  request.proto_files = {Bytes(1, "a.proto"), Bytes(1, "b.proto")};
  request.files_to_generate = {"b.proto"};
  request.parameter = "package_name=dir,target_name=part=2";
  const auto result = Generate(request);
  EXPECT_TRUE(result.error.empty());
  EXPECT_EQ(result.supported_features, 1u);
  ASSERT_EQ(result.files.size(), 2u);
  EXPECT_EQ(result.files[0].name, "dir/part=2/b.phaser.h");
  EXPECT_EQ(result.files[1].name, "dir/part=2/b.phaser.cc");
  request.files_to_generate.emplace_back("missing.proto");
  const auto error = Generate(request);
  EXPECT_FALSE(error.error.empty());
  EXPECT_TRUE(error.files.empty());
}

}  // namespace
}  // namespace phaser::schema
