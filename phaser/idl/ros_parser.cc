#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <string_view>

#include "phaser/idl/model.h"

namespace phaser::idl {
namespace {

bool Letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

bool Identifier(std::string_view name) {
  return !name.empty() && Letter(name.front()) &&
         std::all_of(name.begin(), name.end(), [](char c) {
           return Letter(c) || (c >= '0' && c <= '9') || c == '_';
         });
}

constexpr std::string_view kSpace = " \t\r";

std::string_view Trim(std::string_view text) {
  const auto first = text.find_first_not_of(kSpace);
  if (first == text.npos) return {};
  return text.substr(first, text.find_last_not_of(kSpace) - first + 1);
}

int Column(std::string_view prefix) {
  int column = 0;
  for (char c : prefix) column += c == '\t' ? 8 - column % 8 : 1;
  return column;
}

// Each declaration contributes three tokens: type, name, and either a
// decimal field number or the constant's literal spelling. Finish lexing
// before retaining pointers into the token vector for SourceCodeInfo.
std::string ReadLines(File& file, std::string_view input) {
  std::string definition, leading;
  int row = 0;
  while (!input.empty()) {
    const auto newline = input.find('\n');
    auto line = input.substr(0, newline);
    input.remove_prefix(line.size() + (newline != input.npos));
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    auto token = [&](Kind kind, size_t start, std::string_view text) {
      Token t{};
      t.kind = kind;
      t.text = text;
      t.line = t.end_line = row;
      t.column = Column(line.substr(0, start));
      t.end_column = Column(line.substr(0, start + text.size()));
      return t;
    };
    const auto nul = line.find('\0');
    if (nul != line.npos)
      Fail(file, token(Kind::Symbol, nul, {}), "NUL in message");
    const auto first = line.find_first_not_of(kSpace);
    if (first == line.npos || line[first] == '#') {
      if (first != line.npos) {
        leading += line.substr(first + 1);
        leading += '\n';
      } else {
        leading.clear();
      }
      definition += line;
    } else {
      const auto space = line.find_first_of(kSpace, first);
      auto type =
          token(Kind::Identifier, first, line.substr(first, space - first));
      type.leading = std::move(leading);
      leading.clear();
      const auto start = line.find_first_not_of(kSpace, space);
      if (start == line.npos) Fail(file, type, "expected field name");
      const auto end = line.find_first_of(" \t\r:=#", start);
      auto name =
          token(Kind::Identifier, start, line.substr(start, end - start));
      if (!Identifier(name.text)) Fail(file, name, "invalid ROS field name");
      const auto op = line.find_first_not_of(kSpace, end);
      const bool constant = op != line.npos && line[op] == '=';
      if (constant && name.text.find_first_of("abcdefghijklmnopqrstuvwxyz") !=
                          std::string::npos) {
        Fail(file, name, "use ':=' for fields; '=' is for uppercase constants");
      }
      if (op == line.npos || (!constant && line.substr(op, 2) != ":=")) {
        Fail(file, name, "expected ':=' followed by a protobuf field number");
      }
      const auto after = op + (constant ? 1 : 2);
      // ROS string constants consume the whole remainder, including '#'.
      const auto hash =
          constant && type.text == "string" ? line.npos : line.find('#', after);
      const auto text = Trim(line.substr(after, hash - after));
      const auto pos =
          text.empty() ? after : static_cast<size_t>(text.data() - line.data());
      auto value = token(constant ? Kind::String : Kind::Number, pos, text);
      if (hash != line.npos) {
        value.trailing = line.substr(hash + 1);
        value.trailing += '\n';
      }
      // ROS definitions and MD5s must never include the protobuf tag.
      if (constant) {
        definition += line;
      } else {
        definition += line.substr(0, end);
        definition += line.substr(pos + text.size());
      }
      file.tokens.push_back(std::move(type));
      file.tokens.push_back(std::move(name));
      file.tokens.push_back(std::move(value));
    }
    definition += '\n';
    ++row;
  }
  auto& eof = file.tokens.emplace_back();
  eof.kind = Kind::End;
  eof.line = eof.end_line = row;
  return definition;
}

int Decimal(const File& file, const Token& token, std::string_view text,
            const char* reason) {
  int n = 0;
  const auto result =
      std::from_chars(text.data(), text.data() + text.size(), n);
  if (result.ec != std::errc{} || result.ptr != text.data() + text.size() ||
      text.front() == '-')
    Fail(file, token, reason);
  return n;
}

struct Primitive {
  const char* proto;
  int bits = 0;  // Integer constant range, before promotion to protobuf.
};

const std::map<std::string, Primitive> kTypes = {
    {"bool", {"bool"}},       {"string", {"string"}},
    {"float32", {"float"}},   {"float64", {"double"}},
    {"byte", {"int32", 8}},   {"char", {"uint32", 8}},
    {"int8", {"int32", 8}},   {"uint8", {"uint32", 8}},
    {"int16", {"int32", 16}}, {"uint16", {"uint32", 16}},
    {"int32", {"int32", 32}}, {"uint32", {"uint32", 32}},
    {"int64", {"int64", 64}}, {"uint64", {"uint64", 64}},
};

bool ValidConstant(const Primitive& type, const std::string& text) {
  std::string_view proto = type.proto;
  if (proto == "string") return true;
  if (text.empty()) return false;
  if (proto == "bool") {
    return text == "true" || text == "false" || text == "True" ||
           text == "False" || text == "0" || text == "1";
  }
  if (!type.bits) {
    char* end;
    std::strtod(text.c_str(), &end);
    return *end == '\0';
  }
  std::string_view digits = text;
  const bool negative = digits.front() == '-';
  const bool is_signed = proto.front() == 'i';
  if (negative && !is_signed) return false;
  if (negative || digits.front() == '+') digits.remove_prefix(1);
  const bool hex = digits.substr(0, 2) == "0x" || digits.substr(0, 2) == "0X";
  if (hex) digits.remove_prefix(2);
  uint64_t n;
  const auto end = digits.data() + digits.size();
  auto parsed = std::from_chars(digits.data(), end, n, hex ? 16 : 10);
  const uint64_t mask = UINT64_MAX >> (64 - type.bits);
  return parsed.ec == std::errc{} && parsed.ptr == end &&
         n <= (is_signed ? (mask >> 1) + negative : mask);
}

// Use the ordinary option interpreter so the descriptor contains real
// extensions from phaser/options.proto, not private fields or guessed tags.
void SetOption(Node& node, std::vector<std::string> path, std::string value,
               Kind kind = Kind::String) {
  auto& option = node.options.emplace_back();
  option.name = std::move(path);
  auto& token = option.value.emplace_back();
  token.kind = kind;
  token.text = std::move(value);
  token.line = node.start->line;
  token.column = node.start->column;
}

void ImportSchema(File& file, const Token& token, const std::string& path) {
  for (const auto& dep : file.imports)
    if (dep.name == path) return;
  file.imports.push_back({path, &token, false});
  file.root.Put(3, path);
}

void AddField(Node& message, const Token& type, const Token& name,
              const Token& number) {
  auto& file = *message.file;
  auto& field = message.Add(2, Decl::Field, &type);
  field.name = name.text;
  field.number =
      Decimal(file, number, number.text, "expected decimal field number");
  std::string base = type.text;
  const auto bracket = base.find('[');
  if (bracket != base.npos) {
    if (base.back() != ']') Fail(file, type, "invalid ROS array");
    const auto extent = base.substr(bracket + 1, base.size() - bracket - 2);
    if (!extent.empty()) {
      int count = Decimal(file, type, extent, "invalid ROS array extent");
      if (!count) Fail(file, type, "array extent must be positive");
      SetOption(field, {"(.phaser.array_size)"}, std::to_string(count),
                Kind::Number);
    }
    base.resize(bracket);
    field.label = 3;
  }
  const auto primitive = kTypes.find(base);
  if (primitive != kTypes.end()) {
    field.type_name = primitive->second.proto;
    field.type = Scalar(field.type_name);
  } else if (base == "time" || base == "duration") {
    field.type_name = base == "time" ? ".google.protobuf.Timestamp"
                                     : ".google.protobuf.Duration";
    ImportSchema(file, type,
                 base == "time" ? "google/protobuf/timestamp.proto"
                                : "google/protobuf/duration.proto");
  } else {
    const auto slash = base.find('/');
    const auto package = slash != base.npos ? base.substr(0, slash)
                         : base == "Header" ? "std_msgs"
                                            : file.package;
    const auto child = slash == base.npos ? base : base.substr(slash + 1);
    if (!Identifier(package) || !Identifier(child))
      Fail(file, type, "invalid ROS type");
    field.type_name = "." + package + "." + child;
    ImportSchema(file, type, package + "/msg/" + child + ".msg");
  }
  SetOption(field, {"(.phaser.ros_field)", "type"}, base);
  file.locations.push_back({field.path, &type, &number, nullptr, true});
  auto locate = [&](int tag, const Token& token) {
    auto path = field.path;
    path.push_back(tag);
    file.locations.push_back({std::move(path), &token, &token, nullptr, false});
  };
  locate(field.type ? 5 : 6, type);
  locate(1, name);
  locate(3, number);
}

}  // namespace

void ParseRos(File& file, std::string_view text) {
  const auto sep = file.name.find("/msg/");
  if (sep == file.name.npos || !Identifier(file.name.substr(0, sep)) ||
      !Identifier(file.name.substr(sep + 5, file.name.size() - sep - 9))) {
    Fail(file, Token{}, "expected package/msg/Message.msg");
  }
  file.package = file.name.substr(0, sep);
  file.proto3 = true;
  auto definition = ReadLines(file, text);
  auto& root = file.root;
  root.start = &file.tokens.front();
  root.Put(1, file.name);
  root.Put(2, file.package);
  root.Put(12, "proto3");
  auto& message = root.Add(4, Decl::Message, root.start);
  message.name = file.name.substr(sep + 5, file.name.size() - sep - 9);
  file.locations.push_back(
      {{}, root.start, &file.tokens.back(), nullptr, false});
  file.locations.push_back(
      {message.path, root.start, &file.tokens.back(), nullptr, false});
  SetOption(message, {"(.phaser.ros_message)", "data_type"},
            file.package + "/" + message.name);
  SetOption(message, {"(.phaser.ros_message)", "source_definition"},
            std::move(definition));
  std::set<std::string> names;
  for (size_t i = 0; i + 2 < file.tokens.size(); i += 3) {
    const auto& type = file.tokens[i];
    const auto& name = file.tokens[i + 1];
    const auto& value = file.tokens[i + 2];
    if (!names.insert(name.text).second)
      Fail(file, name, "duplicate ROS name " + name.text);
    if (value.kind == Kind::Number) {
      AddField(message, type, name, value);
    } else {
      const auto primitive = kTypes.find(type.text);
      if (primitive == kTypes.end() ||
          !ValidConstant(primitive->second, value.text))
        Fail(file, value, "invalid ROS constant of type " + type.text);
      SetOption(message, {"(.phaser.ros_message)", "constants"},
                type.text + " " + name.text + "=" + value.text);
    }
  }
  ImportSchema(file, *root.start, "phaser/options.proto");
}

}  // namespace phaser::idl
