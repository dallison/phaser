#pragma once

#include <deque>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "phaser/idl/lexer.h"
#include "phaser/idl/wire.h"

namespace phaser::idl {

struct File;
struct Node;
using Path = std::vector<int>;

struct Location {
  Path path;
  const Token *begin, *end, *trailing;
  bool comments;
  bool source_only = false;
};

struct Option {
  // Parenthesized extensions retain their parentheses as a single component.
  std::vector<std::string> name;
  std::vector<Token> value;
  Location* location = nullptr;
};

enum class Decl {
  File,
  Message,
  Field,
  Enum,
  Value,
  Service,
  Method,
  Oneof,
  ExtensionRange,
  ReservedRange
};

// The tree follows descriptor field numbers. Child addresses are stable:
// references, option annotations and locations survive forward resolution.
struct Node {
  Decl kind;
  File* file;
  Node* parent;
  const Token* start;
  Path path;
  std::string name, full_name;
  std::map<int, std::deque<Node>> children;
  std::vector<Option> options;
  std::map<int, std::vector<std::string>> encoded;
  std::string option_bytes, source_option_bytes;
  int number = 0, end = 0;
  int label = 1, type = 0;  // FieldDescriptorProto.Label and Type
  int oneof = -1;
  std::string type_name, extendee, input, output;
  Node *target = nullptr, *extended = nullptr;
  bool map = false, synthetic = false, proto3_optional = false, to_max = false;

  Node(Decl k, File* f, Node* p, const Token* token, Path location)
      : kind(k), file(f), parent(p), start(token), path(std::move(location)) {}
  Node& Add(int tag, Decl k, const Token* token) {
    auto& entries = children[tag];
    Path sub = path;
    sub.push_back(tag);
    sub.push_back(static_cast<int>(entries.size()));
    return entries.emplace_back(k, file, this, token, std::move(sub));
  }
  void Put(int tag, const std::string& text) {
    encoded[tag].push_back(Bytes(tag, text));
  }
  void Put(int tag, int n) {
    encoded[tag].push_back(Integer(tag, static_cast<uint64_t>(n)));
  }
  bool HasOption(const std::string& key, const std::string& value) const {
    for (const auto& opt : options) {
      if (opt.name.size() == 1 && opt.name[0] == key && opt.value.size() == 1 &&
          opt.value[0].text == value)
        return true;
    }
    return false;
  }
  int OptionsTag() const;
  std::string Serialize(bool source) const;
};

struct Import {
  std::string name;
  const Token* token;
  bool is_public;
};

struct File {
  std::string name, package;
  bool proto3 = false, ready = false;
  std::vector<Token> tokens;
  std::deque<Location> locations;
  std::vector<Import> imports;
  std::set<File*> visible, exported;
  Node root;

  explicit File(const std::string& path)
      : name(path), root(Decl::File, this, nullptr, nullptr, {}) {}
};

[[noreturn]] inline void Fail(const File& file, const Token& token,
                              const std::string& reason) {
  throw std::runtime_error(file.name + ":" + std::to_string(token.line + 1) +
                           ":" + std::to_string(token.column + 1) + ": " +
                           reason);
}
[[noreturn]] inline void Fail(const Node& node, const std::string& reason) {
  Fail(*node.file, *node.start, reason);
}

using Symbols = std::map<std::string, Node*>;
// Fully qualified names (including keys in Symbols) have a leading dot.
Node* Resolve(const Symbols& symbols, const Node& context,
              const std::string& name, bool types_only = false);
int Scalar(const std::string& type);
void Parse(File& file, std::string_view text);
void ParseRos(File& file, std::string_view text);
void EncodeOptions(Node& node, const Symbols& symbols);

}  // namespace phaser::idl
