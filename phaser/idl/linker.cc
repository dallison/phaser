#include <algorithm>
#include <cctype>
#include <memory>

#include "phaser/idl/model.h"
#include "phaser/idl/parser.h"

namespace phaser::idl {
namespace {

std::string JsonName(const std::string& name) {
  std::string result;
  bool upper = false;
  for (char c : name) {
    if (c != '_') result += upper ? static_cast<char>(std::toupper(c)) : c;
    upper = c == '_';
  }
  return result;
}

std::string Packed(const Path& values) {
  std::string bytes;
  for (int value : values) bytes += RawVarint(static_cast<uint64_t>(value));
  return bytes;
}

std::string SourceInfo(const File& file, bool source) {
  std::string info;
  for (const auto& loc : file.locations) {
    if (!source && loc.source_only) continue;
    const auto& first = *loc.begin;
    const auto& last = *loc.end;
    Path span{first.line, first.column};
    if (last.end_line != first.line) span.push_back(last.end_line);
    span.push_back(last.end_column);
    std::string data;
    if (!loc.path.empty()) data += Bytes(1, Packed(loc.path));
    data += Bytes(2, Packed(span));
    if (loc.comments) {
      const auto& trailing =
          loc.trailing ? loc.trailing->trailing : last.trailing;
      if (!first.leading.empty()) data += Bytes(3, first.leading);
      if (!trailing.empty()) data += Bytes(4, trailing);
      for (const auto& comment : first.detached) data += Bytes(6, comment);
    }
    info += Bytes(1, data);
  }
  return info;
}

template <typename F>
void Visit(Node& root, const F& visit) {
  visit(root);
  for (auto& group : root.children)
    for (auto& item : group.second) Visit(item, visit);
}

void Declare(Node& node, Symbols& symbols,
             const std::set<std::string>& packages) {
  if (!node.parent) {
    if (!node.file->package.empty()) node.full_name = "." + node.file->package;
    return;
  }
  if (node.name.empty()) return;
  // Enum values are siblings of the enum, not children, for name lookup.
  auto* scope = node.kind == Decl::Value ? node.parent->parent : node.parent;
  node.full_name = scope->full_name + "." + node.name;
  if (packages.count(node.full_name) ||
      !symbols.emplace(node.full_name, &node).second)
    Fail(node, "duplicate symbol " + node.full_name);
  node.Put(1, node.name);
}

Node* MessageType(const Symbols& symbols, Node& node, const std::string& type) {
  Node* target = Resolve(symbols, node, type, true);
  if (!target || target->kind != Decl::Message || target->synthetic)
    Fail(node, "expected a message type: " + type);
  return target;
}

bool InRange(int n, const Node& range) {
  return n >= range.number && n <= range.end;
}

void CheckRanges(Node& scope) {
  const bool enumeration = scope.kind == Decl::Enum;
  const int tag = enumeration ? 4 : 9;
  std::set<std::string> reserved;
  for (const auto& name : scope.encoded[tag + 1]) {
    if (!reserved.insert(name).second) Fail(scope, "duplicate reserved name");
  }
  std::map<int, int> ranges;
  auto add = [&](Node& range) {
    const int maximum =
        range.kind == Decl::ExtensionRange &&
                scope.HasOption("message_set_wire_format", "true")
            ? INT32_MAX - 1
            : 536870911;
    if (range.number > range.end ||
        (!enumeration && (range.number < 1 || range.end > maximum)))
      Fail(range, "invalid field or enum range");
    const auto next = ranges.lower_bound(range.number);
    if ((next != ranges.end() && next->first <= range.end) ||
        (next != ranges.begin() && std::prev(next)->second >= range.number))
      Fail(range, "overlapping reserved or extension ranges");
    ranges.emplace(range.number, range.end);
    range.Put(1, range.number);
    range.Put(2, enumeration ? range.end : range.end + 1);
  };
  for (auto& range : scope.children[tag]) add(range);
  if (!enumeration) {
    for (auto& range : scope.children[5]) add(range);
  }
  const bool aliases = enumeration && scope.HasOption("allow_alias", "true");
  std::set<int> numbers;
  bool duplicate = false;
  for (auto& member : scope.children[2]) {
    if (reserved.count(Bytes(tag + 1, member.name)))
      Fail(member, "reserved name: " + member.name);
    const auto after = ranges.upper_bound(member.number);
    if (after != ranges.begin() && std::prev(after)->second >= member.number)
      Fail(member, "number is in reserved or extension range");
    if (!numbers.insert(member.number).second) {
      duplicate = true;
      if (!aliases)
        Fail(member, "duplicate number " + std::to_string(member.number));
    }
  }
  if (enumeration) {
    if (scope.children[2].empty()) Fail(scope, "empty enum");
    if (scope.file->proto3 && scope.children[2].front().number != 0)
      Fail(scope, "first proto3 enum value must be zero");
    if (aliases && !duplicate)
      Fail(scope, "allow_alias requires duplicate values");
  }
}

class Linker {
 public:
  explicit Linker(const std::function<std::string(const std::string&)>& reader)
      : reader_(reader) {}

  Compilation Run(const std::vector<std::string>& inputs) {
    Compilation result;
    std::set<std::string> targets;
    for (const auto& name : inputs) {
      if (!targets.insert(name).second)
        throw std::runtime_error("duplicate input: " + name);
      Load(name, 0);
    }
    for (File* file : order_) {
      Visit(file->root, [&](Node& n) { Declare(n, symbols_, packages_); });
    }
    for (File* file : order_) {
      Visit(file->root, [&](Node& n) {
        Link(n);
        if (n.proto3_optional && targets.count(file->name))
          result.has_proto3_optional = true;
      });
    }
    result.request.files_to_generate = inputs;
    for (File* file : order_) {
      Visit(file->root, [&](Node& n) { Options(n); });
      Visit(file->root, [](Node& n) {
        if (n.kind != Decl::Message || !n.file->proto3) return;
        std::set<std::string> json_names;
        for (auto& field : n.children[2]) {
          if (!json_names.insert(field.encoded.at(10).front()).second)
            Fail(field, "duplicate JSON field name");
        }
      });
      // Source-retained options are stripped only on direct inputs. Imports
      // remain complete so plugins can inspect their option declarations.
      const bool direct = targets.count(file->name) != 0;
      result.request.proto_files.push_back(file->root.Serialize(!direct));
      if (direct)
        result.request.source_files.push_back(file->root.Serialize(true));
    }
    return result;
  }

 private:
  File& Load(const std::string& name, int depth) {
    if (depth > 256) throw std::runtime_error("import depth exceeded: " + name);
    auto& slot = files_[name];
    if (slot) {
      if (!slot->ready) throw std::runtime_error("recursive import: " + name);
      return *slot;
    }
    slot = std::make_unique<File>(name);
    auto& file = *slot;
    Parse(file, reader_(name));
    std::string package = "." + file.package;
    while (package.size() > 1) {
      packages_.insert(package);
      package.resize(package.rfind('.'));
    }
    file.visible.insert(&file);
    file.exported.insert(&file);
    for (const auto& dep : file.imports) {
      try {
        const auto& imports = Load(dep.name, depth + 1).exported;
        file.visible.insert(imports.begin(), imports.end());
        if (dep.is_public) file.exported.insert(imports.begin(), imports.end());
      } catch (const std::runtime_error& error) {
        Fail(file, *dep.token, "import " + dep.name + ": " + error.what());
      }
    }
    file.ready = true;
    order_.push_back(&file);
    return file;
  }

  void Link(Node& node) {
    switch (node.kind) {
      case Decl::Message:
      case Decl::Enum:
        CheckRanges(node);
        break;
      case Decl::Value:
        node.Put(2, node.number);
        break;
      case Decl::Method:
        node.Put(2, MessageType(symbols_, node, node.input)->full_name);
        node.Put(3, MessageType(symbols_, node, node.output)->full_name);
        break;
      case Decl::Field:
        Field(node);
        break;
      default:
        break;
    }
  }

  void Field(Node& node) {
    if (node.number < 1 || (node.extendee.empty() && node.number > 536870911) ||
        (node.number >= 19000 && node.number <= 19999))
      Fail(node, "invalid field number " + std::to_string(node.number));
    if (!node.extendee.empty()) {
      node.extended = MessageType(symbols_, node, node.extendee);
      const auto& name = node.extended->full_name;
      if (node.file->proto3 &&
          !(name.rfind(".google.protobuf.", 0) == 0 && name.size() >= 7 &&
            name.substr(name.size() - 7) == "Options"))
        Fail(node, "proto3 may only extend descriptor options");
      const auto& ranges = node.extended->children[5];
      if (std::none_of(ranges.begin(), ranges.end(),
                       [&](const Node& r) { return InRange(node.number, r); }))
        Fail(node, "number is not in an extension range of " + name);
      if (!extensions_[name].insert(node.number).second)
        Fail(node, "duplicate extension number for " + name);
      node.Put(2, name);
    }
    if (!node.type || node.type == 10) {
      node.target = Resolve(symbols_, node, node.type_name, true);
      if (!node.target || (node.target->kind != Decl::Message &&
                           node.target->kind != Decl::Enum))
        Fail(node, "unknown type " + node.type_name);
      if (node.target->synthetic && !node.map)
        Fail(node, "cannot reference a map entry directly");
      if (node.target->kind == Decl::Enum) {
        if (node.file->proto3 && !node.target->file->proto3)
          Fail(node, "proto3 fields require open enums");
        node.type = 14;
        if (node.parent->synthetic &&
            (node.target->children[2].empty() ||
             node.target->children[2].front().number != 0))
          Fail(node, "map value enum must start with zero");
      } else if (!node.type) {
        node.type = 11;
      }
      node.Put(6, node.target->full_name);
    }
    node.Put(3, node.number);
    node.Put(4, node.label);
    node.Put(5, node.type);
    if (node.oneof >= 0) node.Put(9, node.oneof);
    if (node.proto3_optional) node.Put(17, 1);
  }

  void Options(Node& node) {
    for (const auto& opt : node.options) {
      const auto& key = opt.name.front();
      if (key == "map_entry")
        Fail(node, "map_entry is implicit; use map syntax");
      if (key == "default" &&
          (node.file->proto3 || node.label == 3 || node.oneof >= 0 ||
           node.type == 10 || node.type == 11))
        Fail(node, "default is not allowed for this field");
      if (key == "packed" && node.HasOption("packed", "true") &&
          (node.label != 3 || (node.type >= 9 && node.type <= 12)))
        Fail(node, "packed requires a repeated numeric, bool or enum field");
      if (key == "features") Fail(node, "features require editions");
    }
    if (!node.options.empty()) EncodeOptions(node, symbols_);
    if (node.kind == Decl::Field && !node.encoded.count(10))
      node.Put(10, JsonName(node.name));
    if (node.kind == Decl::Message && node.synthetic)
      node.source_option_bytes = node.option_bytes = Integer(7, 1);
    // An options span also disappears when its last source-only child does.
    if (node.option_bytes.empty() && !node.source_option_bytes.empty()) {
      Path path = node.path;
      path.push_back(node.OptionsTag());
      for (auto& loc : node.file->locations) {
        if (loc.path == path) loc.source_only = true;
      }
    }
  }

  const std::function<std::string(const std::string&)>& reader_;
  std::map<std::string, std::unique_ptr<File>> files_;
  std::vector<File*> order_;
  Symbols symbols_;
  std::set<std::string> packages_;
  std::map<std::string, std::set<int>> extensions_;
};

}  // namespace

Node* Resolve(const Symbols& symbols, const Node& context,
              const std::string& name, bool types_only) {
  if (name.empty()) return nullptr;
  auto lookup = [&](const std::string& key) -> Node* {
    auto it = symbols.find(key);
    if (it == symbols.end() || !context.file->visible.count(it->second->file))
      return nullptr;
    // A field named X does not obscure an enclosing type X in `X X = 1;`.
    if (types_only && it->second->kind != Decl::Message &&
        it->second->kind != Decl::Enum)
      return nullptr;
    return it->second;
  };
  if (name.front() == '.') return lookup(name);
  std::string scope =
      context.parent ? context.parent->full_name : context.full_name;
  const auto dot = name.find('.');
  for (;;) {
    if (Node* match = lookup(scope + "." + name)) return match;
    if (scope.empty()) return nullptr;
    // A qualified name binds its first component in the innermost scope.
    if (dot != std::string::npos) {
      auto* prefix = lookup(scope + "." + name.substr(0, dot));
      if (prefix && prefix->kind == Decl::Message) return nullptr;
    }
    scope.resize(scope.rfind('.'));
  }
}

int Node::OptionsTag() const {
  switch (kind) {
    case Decl::File:
    case Decl::Field:
      return 8;
    case Decl::Message:
      return 7;
    case Decl::Method:
      return 4;
    case Decl::Oneof:
      return 2;
    case Decl::ReservedRange:
      return 0;
    default:
      return 3;
  }
}

std::string Node::Serialize(bool source) const {
  std::string result;
  const auto& opts = source ? source_option_bytes : option_bytes;
  // Descriptor messages use tags 1..17. Retain declaration order within each
  // repeated field, regardless of the order declarations appeared in the IDL.
  for (int tag = 1; tag <= 17; ++tag) {
    auto scalar = encoded.find(tag);
    if (scalar != encoded.end())
      for (const auto& data : scalar->second) result += data;
    auto nested = children.find(tag);
    if (nested != children.end())
      for (const auto& child : nested->second)
        result += Bytes(tag, child.Serialize(source));
    if (tag == OptionsTag() && !opts.empty()) result += Bytes(tag, opts);
    if (kind == Decl::File && tag == 9)
      result += Bytes(9, SourceInfo(*file, source));
  }
  return result;
}

Compilation Compile(
    const std::vector<std::string>& inputs,
    const std::function<std::string(const std::string&)>& read_file) {
  return Linker(read_file).Run(inputs);
}

}  // namespace phaser::idl
