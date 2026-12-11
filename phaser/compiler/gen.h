// Copyright 2024-2026 David Allison
// All Rights Reserved
// See LICENSE file for licensing information.

#pragma once

#include <filesystem>
#include <iostream>
#include <string>
#include <memory>
#include <vector>

#include "absl/status/status.h"
#include "google/protobuf/compiler/code_generator.h"
#include "google/protobuf/compiler/plugin.h"
#include "google/protobuf/descriptor.h"
#include "google/protobuf/io/zero_copy_stream.h"
#include "phaser/compiler/enum_gen.h"
#include "phaser/compiler/message_gen.h"

namespace phaser {

class CodeGenerator : public google::protobuf::compiler::CodeGenerator {
 public:
  CodeGenerator() = default;
  bool Generate(const google::protobuf::FileDescriptor* file,
                const std::string& parameter,
                google::protobuf::compiler::GeneratorContext* generator_context,
                std::string* error) const override;

  uint64_t GetSupportedFeatures() const override {
    return FEATURE_PROTO3_OPTIONAL;
  }
  mutable std::string added_namespace_;
  mutable std::string package_name_;
  mutable std::string target_name_;
  // When true, generated message types get a public
  // `phaser::ActiveMessage active_message` field. Enabled via the
  // `active_message=true` plugin command-line option (set by
  // phaser_library(enable_active_message = True)).
  mutable bool generate_active_message_ = false;
  mutable bool generate_ros_metadata_ = false;
  mutable bool generate_rust_ = false;
  mutable bool generate_python_ = false;
  mutable bool generate_arrow_ = false;
  mutable bool generate_avro_ = false;
  mutable bool generate_parquet_ = false;
  mutable FrontendStyle frontend_style_ = FrontendStyle::kProtobuf;
};

std::string GeneratedIncludeFilename(const std::filesystem::path& package_name,
                                     const std::filesystem::path& target_name,
                                     const std::string& filename);

class Generator {
 public:
  Generator(const google::protobuf::FileDescriptor* file, const std::string& ns,
            const std::string& pn, const std::string& tn,
            bool generate_active_message = false,
            FrontendStyle frontend_style = FrontendStyle::kProtobuf,
            bool generate_ros_metadata = false);

  void GenerateHeaders(std::ostream& os, std::string* error);
  void GenerateSources(std::ostream& os);
  void GeneratePython(std::ostream& os);
  void GenerateProtobufDescriptorRegistrations(std::ostream& os);
  void GenerateBindings(std::ostream& c_header, std::ostream& c_source,
                        std::ostream* rust);
  std::string CppNamespace() const;

 private:
  void OpenNamespace(std::ostream& os);
  void CloseNamespace(std::ostream& os);

  const google::protobuf::FileDescriptor* file_;
  std::vector<std::unique_ptr<MessageGenerator>> message_gens_;
  std::vector<std::unique_ptr<EnumGenerator>> enum_gens_;
  const std::string& added_namespace_;
  const std::string& package_name_;
  const std::string& target_name_;
  bool generate_active_message_;
  bool generate_ros_metadata_;
  FrontendStyle frontend_style_;
};

// Symbol defined by each generated .pybind.cc and called from the module.
// `proto_filename` is the canonical proto path, such as
// `phaser/testdata/TestMessage.proto`. The Bazel rule derives the same symbol
// from that path.
std::string PythonRegisterSymbol(const std::string& proto_filename);
void WriteEmptyPythonRegistration(std::ostream& os, const std::string& symbol);

}  // namespace phaser
