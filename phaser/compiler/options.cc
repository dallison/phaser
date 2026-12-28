#include "phaser/compiler/options.h"

#include <unordered_set>

#include "phaser/idl/wire.h"

#if defined(PHASER_USE_GOOGLE_DESCRIPTORS) && PHASER_USE_GOOGLE_DESCRIPTORS
#include "google/protobuf/descriptor.pb.h"
#endif

namespace phaser::schema {
namespace {

template <class T>
auto OptionBytes(const T* declaration) {
#if defined(PHASER_USE_GOOGLE_DESCRIPTORS) && PHASER_USE_GOOGLE_DESCRIPTORS
  // Without generated extension bindings these are unknown fields. Re-encode
  // the options, not the whole descriptor, for the same decoder as standalone.
  return declaration->options().SerializeAsString();
#else
  return declaration->option_bytes();
#endif
}

// Other projects may reuse the same extension numbers for unrelated options.
bool ImportsOptions(const FileDescriptor* file) {
  std::vector<const FileDescriptor*> pending = {file};
  std::unordered_set<const FileDescriptor*> seen;
  while (!pending.empty()) {
    const auto* current = pending.back();
    pending.pop_back();
    if (!seen.insert(current).second) continue;
    if (current->name() == "phaser/options.proto") return true;
    for (int i = 0; i < current->dependency_count(); ++i) {
      pending.push_back(current->dependency(i));
    }
  }
  return false;
}

// Multiple occurrences of a singular message option merge in wire order.
template <class T, class Visit>
bool ReadMetadata(const T* declaration, int tag, Visit visit) {
  const auto bytes = OptionBytes(declaration);
  idl::WireReader options(bytes);
  bool present = false;
  while (options.Next()) {
    if (options.number != tag || options.type != 2) continue;
    if (!present && !ImportsOptions(declaration->file())) return false;
    present = true;
    idl::WireReader metadata(options.bytes);
    while (metadata.Next()) visit(metadata);
  }
  return present;
}

}  // namespace

std::optional<uint32_t> ArraySize(const FieldDescriptor* field) {
  const auto bytes = OptionBytes(field);
  idl::WireReader options(bytes);
  std::optional<uint32_t> size;
  while (options.Next()) {
    if (options.number == 50001 && options.type == 0) {
      size = static_cast<uint32_t>(options.value);
    }
  }
  if (size && !ImportsOptions(field->file())) size.reset();
  return size;
}

MessageMetadata RosMetadata(const Descriptor* message) {
  MessageMetadata result;
  result.present = ReadMetadata(message, 50001, [&](const idl::WireReader& r) {
    if (r.type != 2) return;
    if (r.number == 1) result.data_type = r.bytes;
    if (r.number == 2) result.constants.emplace_back(r.bytes);
    if (r.number == 3) result.source_definition = r.bytes;
  });
  return result;
}

FieldMetadata RosMetadata(const FieldDescriptor* field) {
  FieldMetadata result;
  ReadMetadata(field, 50002, [&](const idl::WireReader& r) {
    if (r.type != 2) return;
    if (r.number == 1) result.type = r.bytes;
    if (r.number == 2) result.name = r.bytes;
    if (r.number == 3) result.nested_md5_text = r.bytes;
    if (r.number == 4) result.nested_data_type = r.bytes;
    if (r.number == 5) result.nested_source_definition = r.bytes;
  });
  return result;
}

EnumMetadata RosMetadata(const EnumDescriptor* enumeration) {
  EnumMetadata result;
  result.present =
      ReadMetadata(enumeration, 50001, [&](const idl::WireReader& r) {
        if (r.type == 2 && r.number == 1) result.type = r.bytes;
      });
  return result;
}

EnumValueMetadata RosMetadata(const EnumValueDescriptor* value) {
  EnumValueMetadata result;
  ReadMetadata(value, 50001, [&](const idl::WireReader& r) {
    if (r.type == 0 && r.number == 1) result.ignore = r.value != 0;
    if (r.type == 2 && r.number == 2) result.name = r.bytes;
    if (r.type == 2 && r.number == 3) result.value = r.bytes;
  });
  return result;
}

}  // namespace phaser::schema
