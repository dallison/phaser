#include <charconv>
#include <cmath>
#include <cstring>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <type_traits>
#include <utility>

#include "phaser/idl/model.h"

namespace phaser::idl {
namespace {

// FieldDescriptorProto.Type. The same conversion rules apply to defaults,
// options and fields inside a text-format aggregate.
enum Type {
  kDouble = 1,
  kFloat,
  kInt64,
  kUint64,
  kInt32,
  kFixed64,
  kFixed32,
  kBool,
  kString,
  kGroup,
  kMessage,
  kBytes,
  kUint32,
  kEnum,
  kSfixed32,
  kSfixed64,
  kSint32,
  kSint64
};

struct OptionType {
  const char* name;
  const char* target;
};

OptionType OptionsFor(const Node& node) {
  switch (node.kind) {
    case Decl::File:
      return {".google.protobuf.FileOptions", "TARGET_TYPE_FILE"};
    case Decl::Message:
      return {".google.protobuf.MessageOptions", "TARGET_TYPE_MESSAGE"};
    case Decl::Field:
      return {".google.protobuf.FieldOptions", "TARGET_TYPE_FIELD"};
    case Decl::Oneof:
      return {".google.protobuf.OneofOptions", "TARGET_TYPE_ONEOF"};
    case Decl::Enum:
      return {".google.protobuf.EnumOptions", "TARGET_TYPE_ENUM"};
    case Decl::Value:
      return {".google.protobuf.EnumValueOptions", "TARGET_TYPE_ENUM_ENTRY"};
    case Decl::Service:
      return {".google.protobuf.ServiceOptions", "TARGET_TYPE_SERVICE"};
    case Decl::Method:
      return {".google.protobuf.MethodOptions", "TARGET_TYPE_METHOD"};
    case Decl::ExtensionRange:
      return {".google.protobuf.ExtensionRangeOptions",
              "TARGET_TYPE_EXTENSION_RANGE"};
    case Decl::ReservedRange:
      Fail(node, "reserved ranges cannot have options");
  }
}

struct Field {
  int number, type;
  std::string_view schema = {};
  bool repeated = false, source_only = false;
  const Node* declaration = nullptr;
  const Node* target = nullptr;

  static Field From(const Node& field) {
    std::string_view schema;
    if (field.target) schema = field.target->full_name;
    return {field.number,
            field.type,
            schema,
            field.label == 3,
            field.HasOption("retention", "RETENTION_SOURCE"),
            &field,
            field.target};
  }
  bool Message() const { return type == kMessage || type == kGroup; }
};

// A file can use standard options without importing descriptor.proto. Only
// that case needs a local schema; an actual linked definition takes priority.
const Field* Builtin(std::string_view owner, std::string_view name) {
  static const std::map<std::string_view, std::map<std::string_view, Field>>
      fields = {
          {".google.protobuf.FileOptions",
           {
               {"java_package", {1, kString}},
               {"java_outer_classname", {8, kString}},
               {"optimize_for", {9, kEnum, "OptimizeMode"}},
               {"java_multiple_files", {10, kBool}},
               {"go_package", {11, kString}},
               {"cc_generic_services", {16, kBool}},
               {"java_generic_services", {17, kBool}},
               {"py_generic_services", {18, kBool}},
               {"java_generate_equals_and_hash", {20, kBool}},
               {"deprecated", {23, kBool}},
               {"java_string_check_utf8", {27, kBool}},
               {"cc_enable_arenas", {31, kBool}},
               {"objc_class_prefix", {36, kString}},
               {"csharp_namespace", {37, kString}},
               {"swift_prefix", {39, kString}},
               {"php_class_prefix", {40, kString}},
               {"php_namespace", {41, kString}},
               {"php_metadata_namespace", {44, kString}},
               {"ruby_package", {45, kString}},
           }},
          {".google.protobuf.MessageOptions",
           {
               {"message_set_wire_format", {1, kBool}},
               {"no_standard_descriptor_accessor", {2, kBool}},
               {"deprecated", {3, kBool}},
               {"map_entry", {7, kBool}},
               {"deprecated_legacy_json_field_conflicts", {11, kBool}},
           }},
          {".google.protobuf.FieldOptions",
           {
               {"ctype", {1, kEnum, "CType"}},
               {"packed", {2, kBool}},
               {"deprecated", {3, kBool}},
               {"lazy", {5, kBool}},
               {"jstype", {6, kEnum, "JSType"}},
               {"weak", {10, kBool}},
               {"unverified_lazy", {15, kBool}},
               {"debug_redact", {16, kBool}},
               {"retention", {17, kEnum, "OptionRetention"}},
               {"targets", {19, kEnum, "OptionTargetType", true}},
               {"edition_defaults", {20, kMessage, "EditionDefault", true}},
               {"feature_support", {22, kMessage, "FeatureSupport"}},
           }},
          {".google.protobuf.EnumOptions",
           {
               {"allow_alias", {2, kBool}},
               {"deprecated", {3, kBool}},
               {"deprecated_legacy_json_field_conflicts", {6, kBool}},
           }},
          {".google.protobuf.EnumValueOptions",
           {
               {"deprecated", {1, kBool}},
               {"debug_redact", {3, kBool}},
               {"feature_support", {4, kMessage, "FeatureSupport"}},
           }},
          {".google.protobuf.ServiceOptions", {{"deprecated", {33, kBool}}}},
          {".google.protobuf.MethodOptions",
           {
               {"deprecated", {33, kBool}},
               {"idempotency_level", {34, kEnum, "IdempotencyLevel"}},
           }},
          {".google.protobuf.ExtensionRangeOptions",
           {
               {"declaration", {2, kMessage, "Declaration", true, true}},
               {"verification", {3, kEnum, "VerificationState", false, true}},
           }},
          {"Declaration",
           {
               {"number", {1, kInt32}},
               {"full_name", {2, kString}},
               {"type", {3, kString}},
               {"reserved", {5, kBool}},
               {"repeated", {6, kBool}},
           }},
          {"EditionDefault",
           {{"edition", {3, kEnum, "Edition"}}, {"value", {2, kString}}}},
          {"FeatureSupport",
           {
               {"edition_introduced", {1, kEnum, "Edition"}},
               {"edition_deprecated", {2, kEnum, "Edition"}},
               {"deprecation_warning", {3, kString}},
               {"edition_removed", {4, kEnum, "Edition"}},
               {"removal_error", {5, kString}},
           }},
      };
  auto message = fields.find(owner);
  if (message == fields.end()) return nullptr;
  auto field = message->second.find(name);
  return field == message->second.end() ? nullptr : &field->second;
}

using EnumValues = std::map<std::string_view, int>;

const EnumValues& BuiltinEnum(std::string_view name) {
  static const std::map<std::string_view, EnumValues> enums = {
      {"OptimizeMode", {{"SPEED", 1}, {"CODE_SIZE", 2}, {"LITE_RUNTIME", 3}}},
      {"CType", {{"STRING", 0}, {"CORD", 1}, {"STRING_PIECE", 2}}},
      {"JSType", {{"JS_NORMAL", 0}, {"JS_STRING", 1}, {"JS_NUMBER", 2}}},
      {"OptionRetention",
       {{"RETENTION_UNKNOWN", 0},
        {"RETENTION_RUNTIME", 1},
        {"RETENTION_SOURCE", 2}}},
      {"OptionTargetType",
       {{"TARGET_TYPE_UNKNOWN", 0},
        {"TARGET_TYPE_FILE", 1},
        {"TARGET_TYPE_EXTENSION_RANGE", 2},
        {"TARGET_TYPE_MESSAGE", 3},
        {"TARGET_TYPE_FIELD", 4},
        {"TARGET_TYPE_ONEOF", 5},
        {"TARGET_TYPE_ENUM", 6},
        {"TARGET_TYPE_ENUM_ENTRY", 7},
        {"TARGET_TYPE_SERVICE", 8},
        {"TARGET_TYPE_METHOD", 9}}},
      {"IdempotencyLevel",
       {{"IDEMPOTENCY_UNKNOWN", 0}, {"NO_SIDE_EFFECTS", 1}, {"IDEMPOTENT", 2}}},
      {"VerificationState", {{"DECLARATION", 0}, {"UNVERIFIED", 1}}},
      {"Edition",
       {{"EDITION_UNKNOWN", 0},
        {"EDITION_LEGACY", 900},
        {"EDITION_PROTO2", 998},
        {"EDITION_PROTO3", 999},
        {"EDITION_2023", 1000},
        {"EDITION_2024", 1001},
        {"EDITION_1_TEST_ONLY", 1},
        {"EDITION_2_TEST_ONLY", 2},
        {"EDITION_99997_TEST_ONLY", 99997},
        {"EDITION_99998_TEST_ONLY", 99998},
        {"EDITION_99999_TEST_ONLY", 99999},
        {"EDITION_UNSTABLE", 9999},
        {"EDITION_MAX", INT32_MAX}}},
  };
  return enums.at(name);
}

std::string EscapeBytes(std::string_view input) {
  std::string out;
  for (char ch : input) {
    auto byte = static_cast<unsigned char>(ch);
    switch (ch) {
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      case '\\':
      case '\'':
      case '"':
        out += '\\';
        out += ch;
        break;
      default:
        if (byte >= 32 && byte < 127) {
          out += ch;
        } else {
          out += '\\';
          for (int shift : {6, 3, 0})
            out += static_cast<char>('0' + ((byte >> shift) & 7));
        }
    }
  }
  return out;
}

std::string LittleEndian(uint64_t bits, int width) {
  std::string out;
  for (int i = 0; i < width; ++i) {
    out += static_cast<char>(bits & 255);
    bits >>= 8;
  }
  return out;
}

template <typename T>
std::string Floating(T value, bool as_default) {
  if (!as_default) {
    std::conditional_t<sizeof(T) == 4, uint32_t, uint64_t> bits;
    std::memcpy(&bits, &value, sizeof(bits));
    return LittleEndian(bits, sizeof(bits));
  }
  if (std::isnan(value)) return "nan";
  if (std::isinf(value)) return value < 0 ? "-inf" : "inf";
  // Use the shorter precision when it round-trips at the declared width.
  std::stringstream text;
  text.imbue(std::locale::classic());
  text << std::setprecision(std::numeric_limits<T>::digits10) << value;
  T check;
  if (text >> check && check == value) return text.str();
  text.clear();
  text.str({});
  text << std::setprecision(std::numeric_limits<T>::max_digits10) << value;
  return text.str();
}

int WireType(int type) {
  switch (type) {
    case kDouble:
    case kFixed64:
    case kSfixed64:
      return 1;
    case kString:
    case kBytes:
    case kMessage:
      return 2;
    case kGroup:
      return 3;
    case kFloat:
    case kFixed32:
    case kSfixed32:
      return 5;
    default:
      return 0;
  }
}

// Keep a typed tree until every dotted assignment has been merged. A field's
// scalar payloads omit tags and lengths, so packing and source filtering can
// both be done at serialization without reparsing an aggregate.
struct Message {
  struct Entry {
    Field field;
    std::vector<std::string> values;
    std::vector<Message> messages;
  };
  std::map<int, Entry> fields;

  void CheckRequired(const Node& context) const {
    for (const auto& item : fields) {
      const auto& entry = item.second;
      const Node* type = entry.field.target;
      if (!type || !entry.field.Message()) continue;
      auto members = type->children.find(2);
      for (const auto& child : entry.messages) {
        if (members != type->children.end()) {
          for (const auto& member : members->second) {
            if (member.label == 2 && !child.fields.count(member.number)) {
              Fail(context,
                   "missing required option field " + member.full_name);
            }
          }
        }
        child.CheckRequired(context);
      }
    }
  }

  std::string Encode(bool source) const {
    std::string out;
    for (const auto& [number, entry] : fields) {
      const Field& field = entry.field;
      if (field.source_only && !source) continue;
      const int wire = WireType(field.type);
      const uint64_t key = static_cast<uint64_t>(number) << 3;
      const Node* decl = field.declaration;
      if (field.Message()) {
        for (const auto& child : entry.messages) {
          auto body = child.Encode(source);
          if (decl && decl->extended &&
              decl->extended->HasOption("message_set_wire_format", "true")) {
            // MessageSet item: group 1 containing type_id and message.
            out += RawVarint(11) + Integer(2, static_cast<uint64_t>(number)) +
                   Bytes(3, body) + RawVarint(12);
          } else if (wire == 3) {
            out += RawVarint(key + 3) + body + RawVarint(key + 4);
          } else {
            out += Bytes(number, body);
          }
        }
      } else if (wire == 2) {
        for (const auto& value : entry.values) out += Bytes(number, value);
      } else if (field.repeated && decl && !entry.values.empty() &&
                 (decl->HasOption("packed", "true") ||
                  (decl->file->proto3 &&
                   !decl->HasOption("packed", "false")))) {
        std::string packed;
        for (const auto& value : entry.values) packed += value;
        out += Bytes(number, packed);
      } else {
        const auto tag = RawVarint(key + static_cast<uint64_t>(wire));
        for (const auto& value : entry.values) out += tag + value;
      }
    }
    return out;
  }
};

class OptionReader {
 public:
  OptionReader(Node& node, const Symbols& symbols, const Option& option)
      : node_(node),
        symbols_(symbols),
        option_(option),
        root_(OptionsFor(node)) {}

  void Read(Message& options) {
    if (option_.name.empty()) Error("missing option name");
    const auto& name = option_.name.front();
    if (node_.kind == Decl::Field && option_.name.size() == 1 &&
        (name == "default" || name == "json_name")) {
      const bool json = name == "json_name";
      const int tag = json ? 10 : 7;
      if (node_.encoded.count(tag)) Error("duplicate " + name);
      if (json && node_.extended)
        Error("json_name is not allowed on extensions");
      auto text =
          Scalar(json ? Field{tag, kString} : Field::From(node_), false, true);
      if (json && text.find('\0') != std::string::npos)
        Error("json_name contains a null byte");
      node_.Put(tag, text);
      Record(tag, false);
    } else {
      if (name == "uninterpreted_option") Error("reserved option name " + name);
      Record(node_.OptionsTag(), false);
      auto it = symbols_.find(root_.name);
      const Node* owner = it == symbols_.end() ? nullptr : it->second;
      std::string_view schema = root_.name;
      Message* message = &options;
      for (size_t i = 0; i < option_.name.size(); ++i) {
        const auto& part = option_.name[i];
        Field field = Lookup(owner, schema, part);
        Record(field.number, field.source_only);
        const bool descend = i + 1 < option_.name.size();
        auto& entry = Insert(*message, field, part, descend);
        if (!descend) {
          if (field.repeated) {
            Record(
                static_cast<int>(entry.values.size() + entry.messages.size()),
                false);
          }
          Value(entry, false, i);
          break;
        }
        if (!field.Message() || field.repeated) {
          Error("option " + part +
                " must be a singular message to select a subfield");
        }
        if (i >= 100) Error("option nesting limit exceeded");
        if (entry.messages.empty()) entry.messages.emplace_back();
        message = &entry.messages.front();
        owner = field.target;
        schema = field.schema;
      }
    }
    if (pos_ != option_.value.size())
      Error("unexpected token after option value");
  }

 private:
  [[noreturn]] void Error(const std::string& reason) const {
    if (pos_ < option_.value.size())
      Fail(*node_.file, option_.value[pos_], reason);
    if (!option_.value.empty()) Fail(*node_.file, option_.value.back(), reason);
    Fail(node_, reason);
  }
  void Record(int tag, bool source_only) const {
    if (auto* loc = option_.location) {
      loc->path.push_back(tag);
      if (source_only) loc->source_only = true;
    }
  }
  bool At(Kind kind) const {
    return pos_ < option_.value.size() && option_.value[pos_].kind == kind;
  }
  bool Take(std::string_view symbol) {
    if (!At(Kind::Symbol) || option_.value[pos_].text != symbol) return false;
    ++pos_;
    return true;
  }
  void Expect(const char* symbol) {
    if (!Take(symbol))
      Error(std::string("expected '") + symbol + "' in option");
  }
  const Token& Next() {
    if (pos_ == option_.value.size()) Error("unexpected end of option value");
    return option_.value[pos_++];
  }
  std::string Identifier() {
    if (!At(Kind::Identifier)) Error("expected field name in option");
    return Next().text;
  }
  std::string QualifiedName() {
    std::string name = Identifier();
    while (Take(".")) name += "." + Identifier();
    return name;
  }

  Field Lookup(const Node* owner, std::string_view schema,
               const std::string& name) const {
    const Node* field = nullptr;
    if (!name.empty() && name.front() == '(') {
      field = Resolve(symbols_, node_, name.substr(1, name.size() - 2));
      if (!field || field->kind != Decl::Field || !field->extended) {
        Error("unknown option extension " + name);
      }
      if (field->extended->full_name != schema) {
        Error("option " + name + " does not extend " + std::string(schema));
      }
    } else if (owner) {
      auto fields = owner->children.find(2);
      if (fields != owner->children.end()) {
        for (const auto& member : fields->second) {
          if (member.name == name || (member.type == kGroup && member.target &&
                                      member.target->name == name)) {
            field = &member;
            break;
          }
        }
      }
    }
    if (!field) {
      if (const Field* builtin = Builtin(schema, name)) return *builtin;
      Error("unknown option field " + name + " in " + std::string(schema));
    }

    // Inspect declarations, not serialized options: a definition can occur
    // after its use, and its own options need not have been encoded yet.
    bool restricted = false, allowed = false;
    for (const auto& opt : field->options) {
      if (opt.name.size() != 1 || opt.name.front() != "targets") continue;
      restricted = true;
      for (const auto& token : opt.value) {
        if (token.kind == Kind::Identifier && token.text == root_.target)
          allowed = true;
      }
    }
    if (restricted && !allowed)
      Error("option " + name + " cannot be set on " + root_.name);
    return Field::From(*field);
  }

  Message::Entry& Insert(Message& message, const Field& field,
                         const std::string& name, bool descend) const {
    const auto* decl = field.declaration;
    if (decl && decl->oneof >= 0) {
      for (const auto& item : message.fields) {
        const auto* other = item.second.field.declaration;
        if (other && other != decl && other->oneof == decl->oneof) {
          Error("option fields " + name + " and " + other->name +
                " belong to the same oneof");
        }
      }
    }
    auto result =
        message.fields.try_emplace(field.number, Message::Entry{field, {}, {}});
    if (!result.second && !field.repeated && !descend)
      Error("option " + name + " already set");
    return result.first->second;
  }

  void Aggregate(Message& child, const Field& field, size_t depth) {
    if (depth >= 100) Error("option nesting limit exceeded");
    const bool angle = Take("<");
    if (!angle) Expect("{");
    while (!Take(angle ? ">" : "}")) {
      std::string name;
      if (Take("[")) {
        const bool absolute = Take(".");
        name = QualifiedName();
        if (field.schema == ".google.protobuf.Any" && !absolute && Take("/")) {
          // Text format's [type.googleapis.com/pkg.Type] { ... } shorthand.
          const auto type = QualifiedName();
          Expect("]");
          Take(":");
          const Node* target = Resolve(symbols_, node_, "." + type);
          if (!target || target->kind != Decl::Message || target->synthetic ||
              (name != "type.googleapis.com" &&
               name != "type.googleprod.com")) {
            Error("unknown Any type " + name + "/" + type);
          }
          auto& url = Insert(child, {1, kString}, "type_url", false);
          url.values.push_back(name + "/" + type);
          Field payload{2,       kMessage, target->full_name, false, false,
                        nullptr, target};
          Value(Insert(child, payload, "value", false), true, depth + 1);
          if (!Take(",")) Take(";");
          continue;
        }
        Expect("]");
        name = (absolute ? "(." : "(") + name + ")";
      } else {
        name = Identifier();
      }
      Field member = Lookup(field.target, field.schema, name);
      if (!Take(":") && !member.Message()) Error("expected ':' after " + name);
      Value(Insert(child, member, name, false), true, depth + 1);
      if (!Take(",")) Take(";");
    }
  }

  void Value(Message::Entry& entry, bool aggregate, size_t depth) {
    const Field& field = entry.field;
    const bool list = Take("[");
    if (list && !field.repeated) Error("list requires a repeated option field");
    if (list && Take("]")) return;
    do {
      if (field.Message()) {
        Aggregate(entry.messages.emplace_back(), field, depth);
      } else {
        entry.values.push_back(Scalar(field, aggregate, false));
      }
    } while (list && Take(","));
    if (list) Expect("]");
  }

  uint64_t Magnitude(const Token& token) const {
    if (token.kind != Kind::Number) Error("expected integer option value");
    std::string_view digits = token.text;
    int base = 10;
    if (digits.size() > 1 && digits.front() == '0') {
      if (digits[1] == 'x' || digits[1] == 'X') {
        digits.remove_prefix(2);
        base = 16;
      } else {
        base = 8;
      }
    }
    uint64_t value;
    const auto end = digits.data() + digits.size();
    auto parsed = std::from_chars(digits.data(), end, value, base);
    if (parsed.ec != std::errc{} || parsed.ptr != end) {
      Error("invalid or out-of-range integer " + token.text);
    }
    return value;
  }

  double Real(const Token& token) const {
    if (token.kind == Kind::Identifier) {
      if (token.text == "inf") return std::numeric_limits<double>::infinity();
      if (token.text == "nan") return std::numeric_limits<double>::quiet_NaN();
    }
    if (token.kind != Kind::Number)
      Error("expected floating-point option value");
    if (token.text.find_first_of(".eE") == std::string::npos ||
        token.text.find_first_of("xX") != std::string::npos) {
      return static_cast<double>(Magnitude(token));
    }
    std::istringstream input(token.text);
    input.imbue(std::locale::classic());
    double value;
    if (!(input >> value)) {
      if (value == std::numeric_limits<double>::max())
        return std::numeric_limits<double>::infinity();
      Error("invalid floating-point option value");
    }
    return value;
  }

  int EnumValue(const Field& field, const Token& token, bool negative,
                bool aggregate) const {
    const bool numeric = aggregate && token.kind == Kind::Number;
    int number = 0;
    if (numeric) {
      auto magnitude = Magnitude(token);
      if (magnitude > static_cast<uint64_t>(INT32_MAX) + negative)
        Error("enum value out of range");
      number = static_cast<int>(negative ? -static_cast<int64_t>(magnitude)
                                         : static_cast<int64_t>(magnitude));
    } else if (negative || token.kind != Kind::Identifier) {
      Error("expected enum value name");
    }
    if (const auto* type = field.target) {
      if (numeric && type->file->proto3) return number;
      auto it = type->children.find(2);
      if (it != type->children.end()) {
        for (const auto& value : it->second) {
          if (numeric ? value.number == number : value.name == token.text)
            return value.number;
        }
      }
    } else if (!field.declaration) {
      for (const auto& [name, value] : BuiltinEnum(field.schema)) {
        if (numeric ? value == number : name == token.text) return value;
      }
    }
    Error("unknown enum value " + token.text + " for " +
          std::string(field.schema));
  }

  std::string Scalar(const Field& field, bool aggregate, bool as_default) {
    const int type = field.type;
    if (field.Message()) Error("message fields cannot have defaults");
    if (type == kString || type == kBytes) {
      if (!At(Kind::String)) Error("expected quoted string option value");
      std::string value;
      do {
        value += Next().text;
      } while (At(Kind::String));
      return as_default && type == kBytes ? EscapeBytes(value) : value;
    }
    const bool negative = Take("-");
    const Token& token = Next();
    if (type == kBool) {
      bool value;
      if (negative) Error("expected boolean option value");
      if (token.kind == Kind::Identifier &&
          (token.text == "true" || token.text == "false")) {
        value = token.text == "true";
      } else if (aggregate && token.kind == Kind::Number &&
                 (token.text == "1" || token.text == "0")) {
        value = token.text == "1";
      } else if (aggregate && token.kind == Kind::Identifier &&
                 (token.text == "t" || token.text == "f" ||
                  token.text == "True" || token.text == "False")) {
        value = token.text == "t" || token.text == "True";
      } else {
        Error("expected true or false for boolean option");
      }
      return as_default ? token.text : RawVarint(value);
    }
    if (type == kEnum) {
      int number = EnumValue(field, token, negative, aggregate);
      return as_default ? token.text : RawVarint(static_cast<uint64_t>(number));
    }
    if (type == kFloat || type == kDouble) {
      double value = Real(token);
      if (negative) value = -value;
      return type == kFloat ? Floating(static_cast<float>(value), as_default)
                            : Floating(value, as_default);
    }

    const bool narrow = type == kInt32 || type == kUint32 || type == kFixed32 ||
                        type == kSfixed32 || type == kSint32;
    const bool absolute = type == kUint32 || type == kUint64 ||
                          type == kFixed32 || type == kFixed64;
    if (negative && absolute) Error("unsigned option value cannot be negative");
    const uint64_t magnitude = Magnitude(token);
    const uint64_t mask = narrow ? UINT32_MAX : UINT64_MAX;
    if (magnitude > (absolute ? mask : (mask >> 1) + negative))
      Error("integer option value out of range");
    if (as_default)
      return (negative && magnitude ? "-" : "") + std::to_string(magnitude);
    const uint64_t value = negative ? 0 - magnitude : magnitude;
    switch (type) {
      case kFixed32:
      case kSfixed32:
        return LittleEndian(value, 4);
      case kFixed64:
      case kSfixed64:
        return LittleEndian(value, 8);
      case kSint32:
      case kSint64:
        return RawVarint((value << 1) ^ (0 - (value >> 63)));
      default:
        return RawVarint(value);
    }
  }

  Node& node_;
  const Symbols& symbols_;
  const Option& option_;
  OptionType root_;
  size_t pos_ = 0;
};

void CheckDeclarations(const Node& range, const Message& options,
                       const Symbols& symbols) {
  struct Declaration {
    std::string name, type;
    bool reserved = false, repeated = false;
  };
  const auto it = options.fields.find(2);
  if (it == options.fields.end() &&
      !range.HasOption("verification", "DECLARATION"))
    return;
  if (range.HasOption("verification", "UNVERIFIED")) {
    Fail(range, "an unverified extension range cannot contain declarations");
  }
  std::map<int, Declaration> declarations;
  std::set<std::string> names;
  if (it != options.fields.end()) {
    static const std::set<std::string> scalars = {
        "double", "float",   "int32",   "int64",    "uint32",
        "uint64", "fixed32", "fixed64", "sfixed32", "sfixed64",
        "sint32", "sint64",  "bool",    "string",   "bytes"};
    for (const auto& message : it->second.messages) {
      const auto bytes = message.Encode(true);
      WireReader reader(bytes);
      Declaration decl;
      uint64_t number = 0;
      while (reader.Next()) {
        switch (reader.number) {
          case 1:
            number = reader.value;
            break;
          case 2:
            decl.name = reader.bytes;
            break;
          case 3:
            decl.type = reader.bytes;
            break;
          case 5:
            decl.reserved = reader.value != 0;
            break;
          case 6:
            decl.repeated = reader.value != 0;
            break;
        }
      }
      if (number < static_cast<uint64_t>(range.number) ||
          number > static_cast<uint64_t>(range.end)) {
        Fail(range, "extension declaration number outside its range");
      }
      if (!decl.reserved || !decl.name.empty() || !decl.type.empty()) {
        if (decl.name.size() < 2 || decl.name.front() != '.' ||
            (!scalars.count(decl.type) &&
             (decl.type.size() < 2 || decl.type.front() != '.'))) {
          Fail(range,
               "extension declaration requires a fully qualified full_name and "
               "a type");
        }
        if (!names.insert(decl.name).second)
          Fail(range, "duplicate extension name " + decl.name);
      }
      if (!declarations.emplace(static_cast<int>(number), std::move(decl))
               .second) {
        Fail(range, "duplicate extension declaration number " +
                        std::to_string(number));
      }
    }
  }
  // All fields have already been linked, including extensions in dependents.
  for (const auto& symbol : symbols) {
    const Node& ext = *symbol.second;
    if (ext.extended != range.parent || ext.number < range.number ||
        ext.number > range.end)
      continue;
    auto found = declarations.find(ext.number);
    if (found == declarations.end())
      Fail(ext, "missing extension declaration for " + ext.full_name);
    const auto& decl = found->second;
    if (decl.reserved) Fail(ext, "extension number reserved by declaration");
    if (decl.name != ext.full_name || decl.repeated != (ext.label == 3) ||
        decl.type != (ext.target ? ext.target->full_name : ext.type_name)) {
      Fail(ext, "extension does not match declaration for " + decl.name);
    }
  }
}

void CheckFeatureSupport(const Node& node, const Message& options, int tag) {
  auto it = options.fields.find(tag);
  if (it == options.fields.end() || it->second.messages.empty()) return;
  const auto& support = it->second.messages.front();
  const auto bytes = support.Encode(true);
  WireReader reader(bytes);
  uint64_t introduced = 0, deprecated = 0, removed = 0;
  while (reader.Next()) {
    if (reader.number == 1) introduced = reader.value;
    if (reader.number == 2) deprecated = reader.value;
    if (reader.number == 4) removed = reader.value;
  }
  if ((deprecated && deprecated < introduced) ||
      (removed && removed < introduced) || (removed && deprecated >= removed)) {
    Fail(node, "inconsistent feature_support edition order");
  }
  if (support.fields.count(2) != support.fields.count(3)) {
    Fail(node,
         "edition_deprecated and deprecation_warning must be specified "
         "together");
  }
  if ((support.fields.count(5) && !removed) ||
      (removed > introduced && !support.fields.count(5))) {
    Fail(node, "edition_removed and removal_error must be specified together");
  }
}

void CheckOptions(const Node& node, const Message& options,
                  const Symbols& symbols) {
  options.CheckRequired(node);
  switch (node.kind) {
    case Decl::Field:
      CheckFeatureSupport(node, options, 22);
      if (node.type != kMessage &&
          (node.HasOption("lazy", "true") ||
           node.HasOption("unverified_lazy", "true"))) {
        Fail(node, "lazy parsing requires a message field");
      }
      if (options.fields.count(6) && !node.HasOption("jstype", "JS_NORMAL") &&
          node.type != kInt64 && node.type != kUint64 && node.type != kSint64 &&
          node.type != kFixed64 && node.type != kSfixed64) {
        Fail(node, "jstype requires a 64-bit integer field");
      }
      break;
    case Decl::ExtensionRange:
      CheckDeclarations(node, options, symbols);
      break;
    case Decl::Value:
      CheckFeatureSupport(node, options, 4);
      break;
    case Decl::Enum:
      if (node.HasOption("allow_alias", "false"))
        Fail(node, "allow_alias = false has no effect");
      break;
    case Decl::Message:
      if (node.HasOption("message_set_wire_format", "true")) {
        auto members = node.children.find(2);
        if (node.file->proto3 ||
            (members != node.children.end() && !members->second.empty())) {
          Fail(node,
               "MessageSet requires a proto2 message with no ordinary fields");
        }
        for (const auto& symbol : symbols) {
          const auto& ext = *symbol.second;
          if (ext.extended == &node &&
              (ext.type != kMessage || ext.label != 1)) {
            Fail(ext, "MessageSet extensions must be optional messages");
          }
        }
      }
      break;
    default:
      break;
  }
}

}  // namespace

void EncodeOptions(Node& node, const Symbols& symbols) {
  if (node.options.empty()) return;
  Message options;
  for (const auto& option : node.options)
    OptionReader(node, symbols, option).Read(options);
  CheckOptions(node, options, symbols);
  node.option_bytes = options.Encode(false);
  node.source_option_bytes = options.Encode(true);
}

}  // namespace phaser::idl
