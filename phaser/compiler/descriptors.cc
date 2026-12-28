#include "phaser/compiler/descriptors.h"

#include <cstdint>
#include <stdexcept>
#include <string_view>
#include <utility>

#include "phaser/idl/wire.h"

#if defined(PHASER_USE_GOOGLE_DESCRIPTORS) && PHASER_USE_GOOGLE_DESCRIPTORS
#include "google/protobuf/descriptor.pb.h"
#endif

namespace phaser::schema {

#if defined(PHASER_USE_GOOGLE_DESCRIPTORS) && PHASER_USE_GOOGLE_DESCRIPTORS

bool IsMapEntry(const Descriptor* message) {
  return message->options().map_entry();
}

const FileDescriptor* DescriptorSet::FindFile(const std::string& name) const {
  return pool_.FindFileByName(name);
}

#else

bool IsMapEntry(const Descriptor* message) { return message->is_map_entry(); }

bool FieldDescriptor::is_map() const {
  return repeated_ && message_ && IsMapEntry(message_);
}

const FieldDescriptor* Descriptor::FindFieldByName(
    std::string_view name) const {
  for (const auto& field : fields_) {
    if (field.name() == name) return &field;
  }
  return nullptr;
}

const FileDescriptor* DescriptorSet::FindFile(const std::string& name) const {
  const auto it = files_.find(name);
  return it == files_.end() ? nullptr : &it->second;
}

namespace {

// The descriptor messages consumed here need just varints and byte strings.
// Keep views into the request only while building, never in the final graph.
class Fields {
 public:
  explicit Fields(std::string_view bytes) {
    idl::WireReader reader(bytes);
    while (reader.Next()) {
      if (reader.type == 2) strings_.emplace_back(reader.number, reader.bytes);
      if (reader.type == 0) numbers_.emplace_back(reader.number, reader.value);
    }
  }

  uint64_t Number(int tag, uint64_t fallback = 0) const {
    for (auto it = numbers_.rbegin(); it != numbers_.rend(); ++it) {
      if (it->first == tag) return it->second;
    }
    return fallback;
  }

  std::string String(int tag) const {
    for (auto it = strings_.rbegin(); it != strings_.rend(); ++it) {
      if (it->first == tag) return std::string(it->second);
    }
    return {};
  }

  std::vector<std::string_view> Children(int tag) const {
    std::vector<std::string_view> result;
    for (const auto& [number, bytes] : strings_) {
      if (number == tag) result.push_back(bytes);
    }
    return result;
  }

  std::string Options(int tag) const {
    std::string result;
    for (const auto& [number, bytes] : strings_) {
      if (number == tag) result.append(bytes);
    }
    return result;
  }

 private:
  std::vector<std::pair<int, std::string_view> > strings_;
  std::vector<std::pair<int, uint64_t> > numbers_;
};

std::string CamelCase(std::string_view name) {
  std::string result;
  bool capitalize = false;
  for (char c : name) {
    if (c == '_') {
      capitalize = true;
      continue;
    }
    if (capitalize && c >= 'a' && c <= 'z') {
      c = static_cast<char>(c - 'a' + 'A');
    }
    result += c;
    capitalize = false;
  }
  if (!result.empty() && result[0] >= 'A' && result[0] <= 'Z') {
    result[0] = static_cast<char>(result[0] - 'A' + 'a');
  }
  return result;
}

std::string Qualified(const std::string& scope, const std::string& name) {
  return scope.empty() ? name : scope + "." + name;
}

}  // namespace

// Files arrive dependency-first. Within a file, allocate each list exactly
// once, registering nested types before resolving any references. Back edges
// and forward declarations then resolve to the same stable objects.
class DescriptorBuilder {
 public:
  explicit DescriptorBuilder(const DescriptorSet& descriptors)
      : descriptors_(descriptors) {}

  void Build(FileDescriptor& file, const Fields& proto) {
    file.name_ = proto.String(1);
    file.package_ = proto.String(2);
    const auto syntax = proto.String(12);
    if (!syntax.empty() && syntax != "proto2" && syntax != "proto3") {
      throw std::runtime_error(file.name_ + ": unsupported syntax " + syntax);
    }
    file.proto3_ = syntax == "proto3";
    for (const auto name : proto.Children(3)) {
      const auto* dep = descriptors_.FindFile(std::string(name));
      if (!dep || dep == &file) {
        throw std::runtime_error(file.name_ + ": missing or circular import " +
                                 std::string(name));
      }
      file.dependencies_.push_back(dep);
    }
    DeclareTypes(file, nullptr, proto.Children(4), proto.Children(5),
                 file.messages_, file.enums_, 0);
    for (auto& link : pending_) Resolve(link);
    pending_.clear();
  }

 private:
  struct Symbol {
    const Descriptor* message;
    const EnumDescriptor* enumeration;
  };

  struct Reference {
    FieldDescriptor* field;
    std::string name;
    bool infer_type;
  };

  void Init(Declaration& decl, const FileDescriptor& file, const Fields& proto,
            int options_tag) {
    decl.name_ = proto.String(1);
    if (decl.name_.empty()) {
      throw std::runtime_error(file.name() + ": unnamed declaration");
    }
    decl.file_ = &file;
    decl.options_ = proto.Options(options_tag);
  }

  void Register(TypeDeclaration& type, const Descriptor* parent,
                Symbol symbol) {
    type.parent_ = parent;
    type.full_name_ = Qualified(
        parent ? parent->full_name() : type.file()->package(), type.name());
    if (!symbols_.emplace(type.full_name_, symbol).second) {
      throw std::runtime_error("duplicate type " + type.full_name_);
    }
  }

  void DeclareTypes(const FileDescriptor& file, const Descriptor* parent,
                    const std::vector<std::string_view>& messages,
                    const std::vector<std::string_view>& enums,
                    std::vector<Descriptor>& message_types,
                    std::vector<EnumDescriptor>& enum_types, int depth) {
    if (depth > 100) {
      throw std::runtime_error(file.name() + ": message nesting too deep");
    }
    enum_types.resize(enums.size());
    for (size_t i = 0; i < enums.size(); ++i) {
      auto& e = enum_types[i];
      Fields proto(enums[i]);
      Init(e, file, proto, 3);
      Register(e, parent, {nullptr, &e});
      for (auto bytes : proto.Children(2)) {
        Fields value(bytes);
        auto& v = e.values_.emplace_back();
        Init(v, file, value, 3);
        v.number_ = static_cast<int32_t>(value.Number(2));
      }
    }

    message_types.resize(messages.size());
    for (size_t i = 0; i < messages.size(); ++i) {
      auto& message = message_types[i];
      Fields proto(messages[i]);
      Init(message, file, proto, 7);
      Register(message, parent, {&message, nullptr});
      message.map_entry_ = Fields(message.option_bytes()).Number(7) != 0;
      for (auto bytes : proto.Children(8)) {
        Init(message.oneofs_.emplace_back(), file, Fields(bytes), 2);
      }
      const auto fields = proto.Children(2);
      message.fields_.resize(fields.size());
      for (size_t j = 0; j < fields.size(); ++j) {
        DeclareField(message, message.fields_[j], Fields(fields[j]));
      }
      DeclareTypes(file, &message, proto.Children(3), proto.Children(4),
                   message.nested_, message.enums_, depth + 1);
    }
  }

  void DeclareField(Descriptor& owner, FieldDescriptor& field,
                    const Fields& proto) {
    Init(field, *owner.file(), proto, 8);
    field.owner_ = &owner;
    field.camelcase_ = CamelCase(field.name());
    const auto type = proto.Number(5);
    const auto number = proto.Number(3);
    const auto label = proto.Number(4, 1);
    const auto context = Qualified(owner.full_name(), field.name());
    if (type > FieldDescriptor::TYPE_SINT64 || number == 0 ||
        number > 536870911 || label < 1 || label > 3) {
      throw std::runtime_error("invalid field descriptor " + context);
    }
    field.number_ = static_cast<int>(number);
    if (type != 0) field.type_ = static_cast<FieldDescriptor::Type>(type);
    field.repeated_ = label == 3;
    field.packed_ =
        Fields(field.option_bytes()).Number(2, owner.file()->proto3_) != 0;
    const auto oneof = proto.Number(9, UINT64_MAX);
    const bool optional = proto.Number(17) != 0;
    if (oneof != UINT64_MAX) {
      if (oneof >= owner.oneofs_.size() || label != 1) {
        throw std::runtime_error("invalid oneof for " + context);
      }
      auto& group = owner.oneofs_[static_cast<size_t>(oneof)];
      if (group.synthetic_ ||
          (optional && (!owner.file()->proto3_ || group.has_field_))) {
        throw std::runtime_error("invalid synthetic oneof for " + context);
      }
      group.has_field_ = true;
      group.synthetic_ = optional;
      field.oneof_ = &group;
    } else if (optional) {
      throw std::runtime_error("missing synthetic oneof for " + context);
    }
    if (type == 0 || type == FieldDescriptor::TYPE_ENUM ||
        type == FieldDescriptor::TYPE_MESSAGE ||
        type == FieldDescriptor::TYPE_GROUP) {
      pending_.push_back({&field, proto.String(6), type == 0});
    }
  }

  void Resolve(const Reference& link) const {
    std::string scope = link.field->containing_type()->full_name();
    const bool absolute = !link.name.empty() && link.name.front() == '.';
    for (;;) {
      auto it = symbols_.find(absolute ? link.name.substr(1)
                                       : Qualified(scope, link.name));
      if (it != symbols_.end()) {
        auto& field = *link.field;
        if (link.infer_type) {
          field.type_ = it->second.message ? FieldDescriptor::TYPE_MESSAGE
                                           : FieldDescriptor::TYPE_ENUM;
        }
        if ((field.type_ == FieldDescriptor::TYPE_ENUM) !=
            (it->second.enumeration != nullptr)) {
          break;
        }
        field.message_ = it->second.message;
        field.enum_ = it->second.enumeration;
        return;
      }
      if (absolute || scope.empty()) break;
      auto dot = scope.rfind('.');
      scope.resize(dot == std::string::npos ? 0 : dot);
    }
    throw std::runtime_error(
        Qualified(link.field->containing_type()->full_name(),
                  link.field->name()) +
        ": invalid type " + link.name);
  }

  const DescriptorSet& descriptors_;
  std::unordered_map<std::string, Symbol> symbols_;
  std::vector<Reference> pending_;
};

#endif

DescriptorSet::DescriptorSet(const std::vector<std::string>& proto_files) {
#if !defined(PHASER_USE_GOOGLE_DESCRIPTORS) || !PHASER_USE_GOOGLE_DESCRIPTORS
  DescriptorBuilder builder(*this);
#endif
  for (const auto& bytes : proto_files) {
#if defined(PHASER_USE_GOOGLE_DESCRIPTORS) && PHASER_USE_GOOGLE_DESCRIPTORS
    google::protobuf::FileDescriptorProto proto;
    if (!proto.ParseFromString(bytes) || proto.name().empty()) {
      throw std::runtime_error("invalid FileDescriptorProto");
    }
    const auto* file = pool_.BuildFile(proto);
    if (!file) {
      throw std::runtime_error("failed to build descriptor for " +
                               proto.name());
    }
#else
    Fields proto(bytes);
    const auto name = proto.String(1);
    if (name.empty()) throw std::runtime_error("unnamed FileDescriptorProto");
    auto [it, inserted] = files_.try_emplace(name);
    if (!inserted) throw std::runtime_error("duplicate file " + name);
    auto* file = &it->second;
    builder.Build(*file, proto);
#endif
    auto& embedded = embedded_[file];
    idl::WireReader reader(bytes);
    while (reader.Next()) {
      if (reader.number != 9 || reader.type != 2) embedded.append(reader.raw);
    }
  }
}

}  // namespace phaser::schema
