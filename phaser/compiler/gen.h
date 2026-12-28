// Copyright 2024-2026 David Allison
// All Rights Reserved
// See LICENSE file for licensing information.

#pragma once

#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "phaser/compiler/descriptors.h"
#include "phaser/compiler/enum_gen.h"
#include "phaser/compiler/message_gen.h"
#include "phaser/idl/wire.h"

namespace phaser {

idl::Response Generate(const idl::Request& request);

std::string GeneratedIncludeFilename(const std::filesystem::path& package_name,
                                     const std::filesystem::path& target_name,
                                     const std::string& filename);

class Generator {
 public:
  Generator(const schema::DescriptorSet& descriptors,
            const schema::FileDescriptor* file, const std::string& ns,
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

  const schema::DescriptorSet& descriptors_;
  const schema::FileDescriptor* file_;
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
