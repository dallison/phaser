// Copyright 2024-2026 David Allison
// All Rights Reserved
// See LICENSE file for licensing information.

#include "phaser/compiler/gen.h"

#include <filesystem>
#include <functional>
#include <set>
#include <sstream>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "absl/strings/str_format.h"
#include "absl/strings/str_split.h"
#include "phaser/compiler/generator_plugin.h"
#include "phaser/generator_features.h"

namespace phaser {

// Generated messages hold the messages they use by value, so each top-level
// message must be defined after the ones its fields (and its nested messages'
// fields) use.  Otherwise the file order is kept.  Messages that use each other
// cannot both be held by value; in such a cycle the message reached first is
// defined last.
static std::vector<const schema::Descriptor*> MessagesInDependencyOrder(
    const schema::FileDescriptor* file) {
  std::unordered_set<const schema::Descriptor*> visited;
  std::vector<const schema::Descriptor*> order;

  std::function<void(const schema::Descriptor*)> visit =
      [&](const schema::Descriptor* message) {
        if (!visited.insert(message).second) {
          return;
        }
        std::vector<const schema::Descriptor*> pending = {message};
        while (!pending.empty()) {
          const schema::Descriptor* d = pending.back();
          pending.pop_back();
          for (int i = 0; i < d->field_count(); i++) {
            const schema::Descriptor* used = d->field(i)->message_type();
            if (used == nullptr || used->file() != file) {
              continue;
            }
            while (used->containing_type() != nullptr) {
              used = used->containing_type();
            }
            if (used != message) {
              visit(used);
            }
          }
          for (int i = 0; i < d->nested_type_count(); i++) {
            pending.push_back(d->nested_type(i));
          }
        }
        order.push_back(message);
      };

  for (int i = 0; i < file->message_type_count(); i++) {
    visit(file->message_type(i));
  }
  return order;
}

static FrontendStyle EffectiveFrontendStyle(const schema::FileDescriptor* file,
                                            FrontendStyle requested) {
  if (requested == FrontendStyle::kRos &&
      file->package().rfind("google.protobuf", 0) == 0) {
    // Well-known protobuf imports keep the protobuf-style layout so dependency
    // graphs (notably descriptor.proto) remain compilable in ROS targets.
    return FrontendStyle::kProtobuf;
  }
  return requested;
}

static bool UsesRos1Intrinsic(const schema::Descriptor* message) {
  for (int i = 0; i < message->field_count(); ++i) {
    const auto* field = message->field(i);
    if (field->type() != schema::FieldDescriptor::TYPE_MESSAGE) {
      continue;
    }
    const auto name = field->message_type()->full_name();
    if (name == "google.protobuf.Timestamp" ||
        name == "google.protobuf.Duration" || name == "std_msgs.Header") {
      return true;
    }
  }
  for (int i = 0; i < message->nested_type_count(); ++i) {
    if (UsesRos1Intrinsic(message->nested_type(i))) {
      return true;
    }
  }
  return false;
}

static bool UsesRos1Intrinsic(const schema::FileDescriptor* file) {
  for (int i = 0; i < file->message_type_count(); ++i) {
    if (UsesRos1Intrinsic(file->message_type(i))) {
      return true;
    }
  }
  return false;
}

static std::string GeneratedFilename(const std::filesystem::path& package_name,
                                     const std::filesystem::path& target_name,
                                     std::string filename) {
  if (filename.rfind("../", 0) == 0) {
    // Bazel represents external sources as ../<repo>/<path>. Keep only the
    // repository-relative path so it cannot escape target_name.
    const size_t repository_end = filename.find('/', 3);
    filename = filename.substr(repository_end + 1);
  } else if (filename.rfind("external/", 0) == 0) {
    // protoc can instead preserve the execroot-relative external/<repo>/ form.
    const size_t repository_end = filename.find('/', sizeof("external/") - 1);
    filename = filename.substr(repository_end + 1);
  }
  size_t virtual_imports = filename.find("_virtual_imports/");
  if (virtual_imports != std::string::npos) {
    // This is something like:
    // bazel-out/darwin_arm64-dbg/bin/external/com_google_protobuf/_virtual_imports/any_proto/google/protobuf/any.proto
    filename = filename.substr(virtual_imports + sizeof("_virtual_imports/"));
    // Remove the first directory.
    filename = filename.substr(filename.find('/') + 1);
  }
  return package_name / target_name / filename;
}

std::string GeneratedIncludeFilename(const std::filesystem::path& package_name,
                                     const std::filesystem::path& target_name,
                                     const std::string& filename) {
  std::string result = GeneratedFilename(package_name, target_name, filename);
  if (result.rfind("external/", 0) == 0) {
    const size_t repository_end = result.find('/', sizeof("external/") - 1);
    result = result.substr(repository_end + 1);
  }
  return result;
}

namespace {

bool OptionEnabled(const std::string& value) {
  return value.empty() || value == "true" || value == "1";
}

bool RequireFeature(bool requested, bool compiled_in, const char* option,
                    const char* macro_suffix, std::string* error) {
  if (!requested || compiled_in) {
    return true;
  }
  *error = absl::StrFormat(
      "%s=true requested, but protoc-gen-phaser was built without "
      "PHASER_ENABLE_%s (pass --//phaser:enable_%s=true)",
      option, macro_suffix, option);
  return false;
}

class CodeGenerator {
 public:
  bool Configure(const std::string& parameter, std::string* error);
  void GenerateFile(const schema::DescriptorSet& descriptors,
                    const schema::FileDescriptor* file,
                    idl::Response& response) const;

 private:
  std::string added_namespace_;
  std::string package_name_;
  std::string target_name_;
  bool generate_active_message_ = false;
  bool generate_ros_metadata_ = false;
  GeneratorFeatures features_;
  FrontendStyle frontend_style_ = FrontendStyle::kProtobuf;
};

bool CodeGenerator::Configure(const std::string& parameter,
                              std::string* error) {
  // The driver has already removed the output directory. Split on just
  // the first '=' so values may themselves contain '='.
  for (const auto item : absl::StrSplit(parameter, ',', absl::SkipEmpty())) {
    const auto pos = item.find('=');
    const auto key = item.substr(0, pos);
    const std::string value(pos == item.npos ? "" : item.substr(pos + 1));
    if (key == "add_namespace") {
      added_namespace_ = value;
    } else if (key == "package_name") {
      package_name_ = value;
    } else if (key == "target_name") {
      target_name_ = value;
    } else if (key == "active_message") {
      generate_active_message_ = OptionEnabled(value);
    } else if (key == "ros_metadata") {
      generate_ros_metadata_ = OptionEnabled(value);
    } else if (key == "protobuf") {
      features_.protobuf = OptionEnabled(value);
    } else if (key == "ros") {
      features_.ros = OptionEnabled(value);
    } else if (key == "bank") {
      features_.bank = OptionEnabled(value);
    } else if (key == "debug_string") {
      features_.debug_string = OptionEnabled(value);
    } else if (key == "rust") {
      features_.rust = OptionEnabled(value);
    } else if (key == "python") {
      features_.python = OptionEnabled(value);
    } else if (key == "arrow") {
      features_.arrow = OptionEnabled(value);
    } else if (key == "avro") {
      features_.avro = OptionEnabled(value);
    } else if (key == "parquet") {
      features_.parquet = OptionEnabled(value);
    } else if (key == "frontend") {
      if (value == "protobuf" || value.empty()) {
        frontend_style_ = FrontendStyle::kProtobuf;
      } else if (value == "ros") {
        frontend_style_ = FrontendStyle::kRos;
      } else if (value == "c") {
        frontend_style_ = FrontendStyle::kC;
      } else {
        *error = absl::StrFormat(
            "Unknown frontend value: %s (expected protobuf, ros, or c)", value);
        return false;
      }
    }
  }
  // Avro and Parquet codegen sit on top of Arrow batch emission.
  if (features_.avro || features_.parquet) {
    features_.arrow = true;
  }
  features_.c = frontend_style_ == FrontendStyle::kC;
  if (features_.rust && !features_.c) {
    *error = "rust=true requires frontend=c";
    return false;
  }
  if (features_.c && !PHASER_ENABLE_C) {
    *error =
        "frontend=c requested, but protoc-gen-phaser was built without "
        "PHASER_ENABLE_C (pass --//phaser:enable_c=true)";
    return false;
  }
  if (!RequireFeature(features_.rust, PHASER_ENABLE_RUST, "rust", "RUST",
                      error) ||
      !RequireFeature(features_.python, PHASER_ENABLE_PYTHON, "python",
                      "PYTHON", error) ||
      !RequireFeature(features_.arrow, PHASER_ENABLE_ARROW, "arrow", "ARROW",
                      error) ||
      !RequireFeature(features_.avro, PHASER_ENABLE_AVRO, "avro", "AVRO",
                      error) ||
      !RequireFeature(features_.parquet, PHASER_ENABLE_PARQUET, "parquet",
                      "PARQUET", error)) {
    return false;
  }
  return true;
}

void CodeGenerator::GenerateFile(const schema::DescriptorSet& descriptors,
                                 const schema::FileDescriptor* file,
                                 idl::Response& response) const {
  const GeneratorFeatureScope feature_scope(features_);
  const auto filename =
      GeneratedFilename(package_name_, target_name_, std::string(file->name()));
  auto emit = [&](const char* extension, std::string contents) {
    std::filesystem::path path(filename);
    path.replace_extension(extension);
    response.files.push_back({path.generic_string(), std::move(contents), {}});
  };

  const FrontendStyle effective_frontend =
      EffectiveFrontendStyle(file, frontend_style_);
  const bool effective_ros_metadata =
      generate_ros_metadata_ &&
      file->package().rfind("google.protobuf", 0) != 0;

  // Custom option schemas, service-only files, and descriptor.proto need no
  // generated declarations. Still create their declared outputs so build rules
  // can safely include them in larger transitive proto graphs.
  const bool skip_bindings =
      file->name() == "google/protobuf/descriptor.proto" ||
      file->name() == "phaser/options.proto";
  if (skip_bindings ||
      (file->message_type_count() == 0 && file->enum_type_count() == 0)) {
    emit(".phaser.h", "// No Phaser declarations in this schema.\n");
    emit(".phaser.cc", "// No Phaser definitions in this schema.\n");
    if (skip_bindings) return;
    if (features_.c) {
      emit(".phaser.c.h", "// No Phaser C API in this schema.\n");
    }
    if (features_.rust) {
      emit(".rs", "// No Phaser Rust API in this schema.\n");
    }
    if (features_.python) {
      std::stringstream python_stream;
      WriteEmptyPythonRegistration(
          python_stream, PythonRegisterSymbol(std::string(file->name())));
      emit(".pybind.cc", python_stream.str());
    }
    return;
  }

  Generator gen(descriptors, file, added_namespace_, package_name_,
                target_name_, generate_active_message_, effective_frontend,
                effective_ros_metadata);

  std::stringstream header_stream;
  gen.GenerateHeaders(header_stream, &response.error);
  if (!response.error.empty()) return;
  emit(".phaser.h", header_stream.str());
  std::stringstream source_stream;
  gen.GenerateSources(source_stream);

  std::stringstream c_header;
  std::stringstream rust_stream;
  if (features_.c) {
    gen.GenerateBindings(c_header, source_stream,
                         features_.rust ? &rust_stream : nullptr);
  }
  emit(".phaser.cc", source_stream.str());
  if (features_.c) emit(".phaser.c.h", c_header.str());
  if (features_.rust) emit(".rs", rust_stream.str());

  if (features_.python) {
    std::stringstream python_stream;
    gen.GeneratePython(python_stream);
    emit(".pybind.cc", python_stream.str());
  }
}

}  // namespace

idl::Response Generate(const idl::Request& request) {
  idl::Response response;
  response.supported_features = 1;  // FEATURE_PROTO3_OPTIONAL
  CodeGenerator generator;
  if (!generator.Configure(request.parameter, &response.error)) return response;
  const schema::DescriptorSet descriptors(request.proto_files);
  for (const auto& name : request.files_to_generate) {
    const auto* file = descriptors.FindFile(name);
    if (!file) {
      response.error = "missing descriptor for " + name;
    } else {
      generator.GenerateFile(descriptors, file, response);
    }
    if (!response.error.empty()) {
      response.files.clear();
      break;
    }
  }
  return response;
}

void Generator::OpenNamespace(std::ostream& os) {
  std::vector<std::string> parts = absl::StrSplit(file_->package(), '.');
  for (const auto& part : parts) {
    os << "namespace " << part << " {\n";
  }
  if (!added_namespace_.empty()) {
    os << "namespace " << added_namespace_ << " {\n";
  }
}

void Generator::CloseNamespace(std::ostream& os) {
  if (!added_namespace_.empty()) {
    os << "} // namespace " << added_namespace_ << "\n";
  }
  std::vector<std::string> parts = absl::StrSplit(file_->package(), '.');
  for (const auto& part : parts) {
    os << "} // namespace " << part << "\n";
  }
}

Generator::Generator(const schema::DescriptorSet& descriptors,
                     const schema::FileDescriptor* file, const std::string& ns,
                     const std::string& pn, const std::string& tn,
                     bool generate_active_message, FrontendStyle frontend_style,
                     bool generate_ros_metadata)
    : descriptors_(descriptors),
      file_(file),
      added_namespace_(ns),
      package_name_(pn),
      target_name_(tn),
      generate_active_message_(generate_active_message),
      generate_ros_metadata_(generate_ros_metadata),
      frontend_style_(frontend_style) {
  for (const schema::Descriptor* message : MessagesInDependencyOrder(file)) {
    message_gens_.push_back(std::make_unique<MessageGenerator>(
        message, added_namespace_, std::string(file->package()),
        generate_active_message_, frontend_style_, generate_ros_metadata_));
  }
  // Enums
  for (int i = 0; i < file->enum_type_count(); i++) {
    enum_gens_.push_back(std::make_unique<EnumGenerator>(file->enum_type(i)));
  }
}

void Generator::GenerateHeaders(std::ostream& os, std::string* error) {
  os << "#pragma once\n";
  os << "#include \"phaser/runtime/runtime.h\"\n";
  EmitGeneratorPluginFileHeaderIncludes(os);
  os << "#include <new>\n";
  if (frontend_style_ == FrontendStyle::kRos && UsesRos1Intrinsic(file_)) {
    os << "#include \"phaser/runtime/ros.h\"\n";
  }
  if (generate_active_message_) {
    os << "#include \"phaser/runtime/active_message.h\"\n";
  }
  for (int i = 0; i < file_->dependency_count(); i++) {
    const schema::FileDescriptor* dep = file_->dependency(i);
    if (dep->message_type_count() == 0 && dep->enum_type_count() == 0) {
      continue;
    }
    if (dep->name() == std::string("google/protobuf/descriptor.proto") ||
        dep->name() == std::string("phaser/options.proto")) {
      continue;
    }
    std::string base = GeneratedIncludeFilename(package_name_, target_name_,
                                                std::string(dep->name()));
    std::filesystem::path p(base);
    p.replace_extension(".phaser.h");
    os << "#include \"" << p.string() << "\"\n";
  }

  OpenNamespace(os);

  // Enums
  for (auto& enum_gen : enum_gens_) {
    enum_gen->GenerateHeader(os);
  }

  for (auto& msg_gen : message_gens_) {
    msg_gen->GenerateEnums(os);
  }

  for (auto& msg_gen : message_gens_) {
    msg_gen->GenerateForwardDeclarations(os);
  }

  std::unordered_set<const schema::Descriptor*> defined_messages;
  for (auto& msg_gen : message_gens_) {
    if (absl::Status status = msg_gen->GenerateHeader(os, &defined_messages);
        !status.ok()) {
      if (error != nullptr) {
        *error = std::string(status.message());
      }
      return;
    }
  }

  for (auto& msg_gen : message_gens_) {
    msg_gen->GenerateDeferredHeader(os);
  }

  CloseNamespace(os);
}

namespace {

bool PhaserSkipsDescriptorRegistration(const schema::FileDescriptor* file) {
  const std::string name(file->name());
  // These files have no generated Phaser source. descriptor.proto is already
  // in libprotobuf. options.proto is embedded by each file that imports it.
  return name == "google/protobuf/descriptor.proto" ||
         name == "phaser/options.proto";
}

void AppendSerializedFileDescriptor(std::ostream& os, const std::string& bytes,
                                    int index) {
  os << "static constexpr unsigned char kPhaserProtobufFileDescriptor" << index
     << "[] = {";
  for (size_t i = 0; i < bytes.size(); ++i) {
    if (i % 12 == 0) {
      os << "\n    ";
    }
    os << absl::StrFormat("0x%02x", static_cast<unsigned char>(bytes[i]));
    if (i + 1 != bytes.size()) {
      os << ",";
      if (i % 12 != 11) {
        os << " ";
      }
    }
  }
  os << "\n};\n\n";
}

void CollectOptionsDescriptors(
    const schema::FileDescriptor* file, std::set<std::string>* seen,
    std::vector<const schema::FileDescriptor*>* files) {
  if (file == nullptr || !seen->insert(std::string(file->name())).second) {
    return;
  }
  if (std::string(file->name()) == "phaser/options.proto") {
    files->push_back(file);
  }
  for (int i = 0; i < file->dependency_count(); ++i) {
    CollectOptionsDescriptors(file->dependency(i), seen, files);
  }
}

}  // namespace

void Generator::GenerateProtobufDescriptorRegistrations(std::ostream& os) {
  if (!GeneratorFeatureEnabled("bank")) {
    return;
  }
  os << "#include \"phaser/runtime/phaser_bank_protobuf.h\"\n\n";
  std::vector<const schema::FileDescriptor*> files;
  if (!PhaserSkipsDescriptorRegistration(file_)) {
    files.push_back(file_);
  }
  std::set<std::string> seen;
  seen.insert(std::string(file_->name()));
  std::vector<const schema::FileDescriptor*> options;
  for (int i = 0; i < file_->dependency_count(); ++i) {
    CollectOptionsDescriptors(file_->dependency(i), &seen, &options);
  }
  files.insert(files.end(), options.begin(), options.end());
  int index = 0;
  for (const auto* file : files) {
    AppendSerializedFileDescriptor(os, descriptors_.EmbeddedBytes(file),
                                   index++);
  }
  if (index == 0) {
    return;
  }
  os << "static void RegisterEmbeddedProtobufDescriptors() {\n";
  for (int i = 0; i < index; ++i) {
    os << "  ::phaser::RegisterProtobufFileDescriptor(std::string_view(\n";
    os << "      reinterpret_cast<const char*>(kPhaserProtobufFileDescriptor"
       << i << "),\n";
    os << "      sizeof(kPhaserProtobufFileDescriptor" << i << ")));\n";
  }
  os << "}\n";
  // Clang drops an unreferenced static object. Messages call this from their
  // bank initializer; files with no messages use the anchor below.
  os << "__attribute__((used)) static const int "
        "kRegisterEmbeddedProtobufDescriptors =\n";
  os << "    (RegisterEmbeddedProtobufDescriptors(), 0);\n\n";
}

void Generator::GenerateSources(std::ostream& os) {
  std::filesystem::path p(GeneratedIncludeFilename(package_name_, target_name_,
                                                   std::string(file_->name())));
  p.replace_extension(".phaser.h");
  os << "#include \"" << p.string() << "\"\n";
  EmitGeneratorPluginFileSourceIncludes(os);
  if (frontend_style_ == FrontendStyle::kRos && UsesRos1Intrinsic(file_)) {
    os << "#include \"phaser/runtime/ros.h\"\n";
  }
  GenerateProtobufDescriptorRegistrations(os);

  OpenNamespace(os);

  for (auto& msg_gen : message_gens_) {
    msg_gen->GenerateSource(os);
  }

  CloseNamespace(os);
}
}  // namespace phaser
