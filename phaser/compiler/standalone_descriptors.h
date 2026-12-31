#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace phaser::schema {

class FileDescriptor;
class Descriptor;
class DescriptorBuilder;

// Only the subset of the descriptor model used by the generator. Declarations
// that don't need a C++ representation are retained in the embedded wire data.
class Declaration {
 public:
  const std::string& name() const { return name_; }
  const FileDescriptor* file() const { return file_; }
  std::string_view option_bytes() const { return options_; }

 private:
  friend class DescriptorBuilder;
  std::string name_;
  const FileDescriptor* file_ = nullptr;
  std::string options_;
};

class TypeDeclaration : public Declaration {
 public:
  const std::string& full_name() const { return full_name_; }
  const Descriptor* containing_type() const { return parent_; }

 private:
  friend class DescriptorBuilder;
  std::string full_name_;
  const Descriptor* parent_ = nullptr;
};

class EnumValueDescriptor : public Declaration {
 public:
  int number() const { return number_; }

 private:
  friend class DescriptorBuilder;
  int number_ = 0;
};

class EnumDescriptor : public TypeDeclaration {
 public:
  int value_count() const { return static_cast<int>(values_.size()); }
  const EnumValueDescriptor* value(int i) const {
    return &values_[static_cast<size_t>(i)];
  }

 private:
  friend class DescriptorBuilder;
  std::vector<EnumValueDescriptor> values_;
};

class OneofDescriptor : public Declaration {
 public:
  bool is_synthetic() const { return synthetic_; }

 private:
  friend class DescriptorBuilder;
  bool has_field_ = false;
  bool synthetic_ = false;
};

class FieldDescriptor : public Declaration {
 public:
  // Standard FieldDescriptorProto.Type wire values.
  enum Type {
    TYPE_DOUBLE = 1,
    TYPE_FLOAT = 2,
    TYPE_INT64 = 3,
    TYPE_UINT64 = 4,
    TYPE_INT32 = 5,
    TYPE_FIXED64 = 6,
    TYPE_FIXED32 = 7,
    TYPE_BOOL = 8,
    TYPE_STRING = 9,
    TYPE_GROUP = 10,
    TYPE_MESSAGE = 11,
    TYPE_BYTES = 12,
    TYPE_UINT32 = 13,
    TYPE_ENUM = 14,
    TYPE_SFIXED32 = 15,
    TYPE_SFIXED64 = 16,
    TYPE_SINT32 = 17,
    TYPE_SINT64 = 18,
  };

  Type type() const { return type_; }
  int number() const { return number_; }
  const std::string& camelcase_name() const { return camelcase_; }
  const Descriptor* containing_type() const { return owner_; }
  const EnumDescriptor* enum_type() const { return enum_; }
  const Descriptor* message_type() const { return message_; }
  const OneofDescriptor* containing_oneof() const { return oneof_; }
  const OneofDescriptor* real_containing_oneof() const {
    return oneof_ && !oneof_->is_synthetic() ? oneof_ : nullptr;
  }
  bool is_repeated() const { return repeated_; }
  bool is_packable() const {
    return repeated_ && type_ != TYPE_STRING && type_ != TYPE_BYTES &&
           type_ != TYPE_MESSAGE && type_ != TYPE_GROUP;
  }
  bool is_packed() const { return is_packable() && packed_; }
  bool is_map() const;

 private:
  friend class DescriptorBuilder;
  Type type_ = TYPE_DOUBLE;
  int number_ = 0;
  std::string camelcase_;
  const Descriptor* owner_ = nullptr;
  const EnumDescriptor* enum_ = nullptr;
  const Descriptor* message_ = nullptr;
  const OneofDescriptor* oneof_ = nullptr;
  bool repeated_ = false;
  bool packed_ = false;
};

class Descriptor : public TypeDeclaration {
 public:
  int field_count() const { return static_cast<int>(fields_.size()); }
  const FieldDescriptor* field(int i) const {
    return &fields_[static_cast<size_t>(i)];
  }
  const FieldDescriptor* FindFieldByName(std::string_view name) const;
  int nested_type_count() const { return static_cast<int>(nested_.size()); }
  const Descriptor* nested_type(int i) const {
    return &nested_[static_cast<size_t>(i)];
  }
  int enum_type_count() const { return static_cast<int>(enums_.size()); }
  const EnumDescriptor* enum_type(int i) const {
    return &enums_[static_cast<size_t>(i)];
  }
  bool is_map_entry() const { return map_entry_; }

 private:
  friend class DescriptorBuilder;
  std::vector<FieldDescriptor> fields_;
  std::vector<Descriptor> nested_;
  std::vector<EnumDescriptor> enums_;
  std::vector<OneofDescriptor> oneofs_;
  bool map_entry_ = false;
};

class FileDescriptor {
 public:
  const std::string& name() const { return name_; }
  const std::string& package() const { return package_; }
  int dependency_count() const {
    return static_cast<int>(dependencies_.size());
  }
  const FileDescriptor* dependency(int i) const {
    return dependencies_[static_cast<size_t>(i)];
  }
  int message_type_count() const { return static_cast<int>(messages_.size()); }
  const Descriptor* message_type(int i) const {
    return &messages_[static_cast<size_t>(i)];
  }
  int enum_type_count() const { return static_cast<int>(enums_.size()); }
  const EnumDescriptor* enum_type(int i) const {
    return &enums_[static_cast<size_t>(i)];
  }

 private:
  friend class DescriptorBuilder;
  std::string name_;
  std::string package_;
  bool proto3_ = false;
  std::vector<const FileDescriptor*> dependencies_;
  std::vector<Descriptor> messages_;
  std::vector<EnumDescriptor> enums_;
};

}  // namespace phaser::schema
