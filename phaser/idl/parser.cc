#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdlib>

#include "phaser/idl/model.h"

namespace phaser::idl {

int Scalar(const std::string& type) {
  static const std::map<std::string, int> types = {
      {"double", 1},    {"float", 2},   {"int64", 3},   {"uint64", 4},
      {"int32", 5},     {"fixed64", 6}, {"fixed32", 7}, {"bool", 8},
      {"string", 9},    {"bytes", 12},  {"uint32", 13}, {"sfixed32", 15},
      {"sfixed64", 16}, {"sint32", 17}, {"sint64", 18}};
  auto it = types.find(type);
  return it == types.end() ? 0 : it->second;
}

namespace {

std::string EntryName(const std::string& field) {
  std::string result;
  bool capitalize = true;
  for (char c : field) {
    if (c != '_') result += capitalize ? static_cast<char>(std::toupper(c)) : c;
    capitalize = c == '_';
  }
  return result + "Entry";
}

class Parser {
 public:
  explicit Parser(File& file) : file_(file), token_(file.tokens.data()) {}

  void Run() {
    auto& root = file_.root;
    auto& span = Start(root);
    root.Put(1, file_.name);
    if (At("syntax")) {
      auto& loc = Start(root, 12, true);
      ++token_;
      Expect("=");
      auto syntax = String();
      if (syntax == "proto3") {
        file_.proto3 = true;
        root.Put(12, syntax);
      } else if (syntax != "proto2") {
        Error("expected proto2 or proto3 syntax");
      }
      Expect(";");
      Finish(loc);
    }
    while (token_->kind != Kind::End) {
      if (Take(";")) continue;
      if (At("package")) {
        auto& loc = Start(root, 2, true);
        if (!file_.package.empty()) Error("duplicate package");
        ++token_;
        file_.package = Name(false);
        root.Put(2, file_.package);
        Expect(";");
        Finish(loc);
      } else if (At("import")) {
        ImportFile(root);
      } else if (At("service")) {
        Service(root);
      } else if (!Declaration(root)) {
        Error("expected a top-level declaration");
      }
    }
    if (token_ != span.begin) Finish(span);
  }

 private:
  [[noreturn]] void Error(const std::string& reason) const {
    Fail(file_, *token_, reason);
  }
  bool At(const char* text) const {
    return token_->kind != Kind::String && token_->text == text;
  }
  bool Take(const char* text) {
    if (!At(text)) return false;
    ++token_;
    return true;
  }
  void Expect(const char* text) {
    if (!Take(text)) Error(std::string("expected '") + text + "'");
  }
  std::string Identifier() {
    if (token_->kind != Kind::Identifier) Error("expected identifier");
    return (token_++)->text;
  }
  std::string String() {
    if (token_->kind != Kind::String) Error("expected string literal");
    std::string result;
    while (token_->kind == Kind::String) result += (token_++)->text;
    return result;
  }
  std::string Name(bool absolute = true) {
    std::string name = absolute && Take(".") ? "." : "";
    name += Identifier();
    while (Take(".")) name += "." + Identifier();
    return name;
  }
  int Number(bool negative = false) {
    const bool minus = negative && Take("-");
    if (token_->kind != Kind::Number) Error("expected integer");
    char* end = nullptr;
    errno = 0;
    const auto n = std::strtoll(token_->text.c_str(), &end, 0);
    if (*end || errno || n > (minus ? -int64_t(INT32_MIN) : INT32_MAX))
      Error("invalid or out-of-range integer");
    ++token_;
    return static_cast<int>(minus ? -n : n);
  }

  // Insert parent locations before their children; close their spans on
  // return. Braced declarations take trailing comments from the opening brace.
  Location& Start(const Node& node, int tag = 0, bool comments = false) {
    auto& loc = file_.locations.emplace_back(
        Location{node.path, token_, token_, nullptr, comments});
    if (tag) loc.path.push_back(tag);
    return loc;
  }
  void Finish(Location& loc) const { loc.end = token_ - 1; }
  void Open(Location& loc) {
    loc.trailing = token_;
    Expect("{");
    if (++depth_ > 100) Error("nesting limit exceeded");
  }
  void Close(Location& loc) {
    Expect("}");
    --depth_;
    Finish(loc);
  }
  void ReadName(Node& node) {
    Start(node, 1);
    node.name = Identifier();
  }
  void ImportFile(Node& root) {
    const int index = static_cast<int>(file_.imports.size());
    auto& loc = Start(root, 3, true);
    loc.path.push_back(index);
    ++token_;
    bool pub = At("public");
    if (pub || At("weak")) {
      const int tag = pub ? 10 : 11;
      Start(root, tag).path.push_back(
          static_cast<int>(root.encoded[tag].size()));
      root.Put(tag, index);
      ++token_;
    }
    const auto* path = token_;
    auto name = String();
    for (const auto& dep : file_.imports) {
      if (dep.name == name) Fail(file_, *path, "duplicate import: " + name);
    }
    file_.imports.push_back({name, path, pub});
    root.Put(3, name);
    Expect(";");
    Finish(loc);
  }

  // Leave typed interpretation until extension declarations and their
  // referenced message and enum types are linked.
  void ReadOption(Node& node, bool statement) {
    auto& opt = node.options.emplace_back();
    auto& loc = Start(node, 0, statement);
    opt.location = &loc;
    if (statement) Expect("option");
    do {
      if (Take("(")) {
        opt.name.push_back("(" + Name() + ")");
        Expect(")");
      } else {
        opt.name.push_back(Identifier());
      }
    } while (Take("."));
    Expect("=");
    const auto* value = token_;
    if (At("{") || At("<") || At("[")) {
      std::vector<char> stack;
      do {
        if (token_->kind == Kind::End) Error("unterminated option value");
        if (At("{") || At("<") || At("[")) {
          if (stack.size() >= 100) Error("option nesting limit exceeded");
          stack.push_back(At("{") ? '}' : At("<") ? '>' : ']');
        } else if (At("}") || At(">") || At("]")) {
          if (token_->text.front() != stack.back())
            Error("mismatched option delimiter");
          stack.pop_back();
        }
        ++token_;
      } while (!stack.empty());
    } else if (token_->kind == Kind::String) {
      String();
    } else {
      Take("-");
      if (token_->kind != Kind::Number && token_->kind != Kind::Identifier)
        Error("expected option value");
      ++token_;
    }
    opt.value.assign(value, token_);
    if (opt.name.front() == "default") loc.begin = value;
    if (opt.name.front() == "json_name") {
      auto& text = Start(node, 10);
      text.begin = value;
      Finish(text);
    }
    if (statement) Expect(";");
    Finish(loc);
  }
  void OptionStatement(Node& node) {
    auto& span = Start(node, node.OptionsTag());
    ReadOption(node, true);
    Finish(span);
  }
  void Brackets(Node& node) {
    if (!At("[")) return;
    auto& span = Start(node, node.OptionsTag());
    ++token_;
    do {
      ReadOption(node, false);
    } while (Take(","));
    Expect("]");
    Finish(span);
  }

  bool Declaration(Node& scope) {
    const bool top = scope.kind == Decl::File;
    if (At("option")) {
      OptionStatement(scope);
    } else if (At("message")) {
      auto& msg = scope.Add(top ? 4 : 3, Decl::Message, token_);
      auto& span = Start(msg, 0, true);
      ++token_;
      ReadName(msg);
      MessageBody(msg, span);
    } else if (At("enum")) {
      Enum(scope.Add(top ? 5 : 4, Decl::Enum, token_));
    } else if (At("extend")) {
      const int tag = top ? 7 : 6;
      auto& span = Start(scope, tag, true);
      ++token_;
      const auto* first = token_;
      const auto target = Name();
      const auto* last = token_ - 1;
      Open(span);
      while (!At("}")) {
        if (Take(";")) continue;
        auto& field = scope.Add(tag, Decl::Field, token_);
        field.extendee = target;
        Field(field, first, last);
      }
      Close(span);
    } else {
      return false;
    }
    return true;
  }
  void MessageBody(Node& msg, Location& span) {
    Open(span);
    while (!At("}")) {
      if (Take(";") || Declaration(msg)) continue;
      if (At("reserved") || At("extensions")) {
        Ranges(msg);
      } else if (At("oneof")) {
        Oneof(msg);
      } else {
        Field(msg.Add(2, Decl::Field, token_));
      }
    }
    Close(span);
    if (msg.HasOption("message_set_wire_format", "true")) {
      for (auto& range : msg.children[5]) {
        if (range.to_max) range.end = INT32_MAX - 1;
      }
    }
    // Synthetic oneofs always follow all user-declared ones.
    std::set<std::string> names;
    for (auto& group : msg.children)
      for (auto& child : group.second) names.insert(child.name);
    for (auto& field : msg.children[2]) {
      if (!field.proto3_optional) continue;
      auto name = field.name.front() == '_' ? field.name : "_" + field.name;
      while (names.count(name)) name = "X" + name;
      names.insert(name);
      field.oneof = static_cast<int>(msg.children[8].size());
      auto& oneof = msg.Add(8, Decl::Oneof, field.start);
      oneof.name = name;
      oneof.synthetic = true;
    }
  }
  void Oneof(Node& msg) {
    const int index = static_cast<int>(msg.children[8].size());
    auto& oneof = msg.Add(8, Decl::Oneof, token_);
    auto& span = Start(oneof, 0, true);
    ++token_;
    ReadName(oneof);
    Open(span);
    const auto count = msg.children[2].size();
    while (!At("}")) {
      if (Take(";")) continue;
      if (At("option")) {
        OptionStatement(oneof);
      } else {
        auto& field = msg.Add(2, Decl::Field, token_);
        field.oneof = index;
        Field(field);
      }
    }
    if (msg.children[2].size() == count) Error("empty oneof");
    Close(span);
  }

  void Field(Node& field, const Token* ext_begin = nullptr,
             const Token* ext_end = nullptr) {
    auto& span = Start(field, 0, true);
    if (ext_begin) {
      auto& ext = Start(field, 2);
      ext.begin = ext_begin;
      ext.end = ext_end;
    }
    const bool labeled = At("required") || At("optional") || At("repeated");
    if (labeled) {
      if (field.oneof >= 0) Error("oneof fields cannot have labels");
      Start(field, 4);
      field.label = At("repeated") ? 3 : At("required") ? 2 : 1;
      if (field.label == 2 && (file_.proto3 || ext_begin))
        Error("required is not allowed here");
      field.proto3_optional = file_.proto3 && At("optional") && !ext_begin;
      ++token_;
    }
    auto& type = Start(field);
    std::string key, value;
    if (At("map") && token_[1].text == "<") {
      if (labeled || field.oneof >= 0 || ext_begin)
        Error("invalid map declaration");
      field.map = true;
      field.label = 3;
      token_ += 2;
      key = Identifier();
      if (Scalar(key) < 3 || key == "bytes") Error("invalid map key type");
      Expect(",");
      value = Name();
      Expect(">");
    } else {
      if (!labeled && !file_.proto3 && field.oneof < 0)
        Error("expected required, optional or repeated");
      if (Take("group")) {
        if (file_.proto3) Error("groups require proto2");
        field.type = 10;
      } else {
        field.type_name = Name();
        field.type = Scalar(field.type_name);
      }
    }
    type.path.push_back(field.type ? 5 : 6);
    Finish(type);
    const auto* name = token_;
    ReadName(field);
    Expect("=");
    Start(field, 3);
    field.number = Number();
    Brackets(field);
    if (field.type == 10) {
      if (!std::isupper(field.name.front()))
        Fail(field, "group name must start with an uppercase letter");
      auto& parent = *field.parent;
      auto& group = parent.Add(parent.kind == Decl::File ? 4 : 3, Decl::Message,
                               field.start);
      group.name = field.type_name = field.name;
      for (char& c : field.name) c = static_cast<char>(std::tolower(c));
      auto& body = Start(group);
      body.begin = field.start;
      auto& n = Start(group, 1);
      n.begin = n.end = name;
      auto& ref = Start(field, 6);
      ref.begin = ref.end = name;
      span.trailing = token_;
      MessageBody(group, body);
    } else {
      Expect(";");
    }
    Finish(span);
    if (field.map) {
      auto& entry = field.parent->Add(3, Decl::Message, field.start);
      entry.synthetic = true;
      entry.name = field.type_name = EntryName(field.name);
      for (int i : {1, 2}) {
        auto& member = entry.Add(2, Decl::Field, field.start);
        member.number = i;
        member.name = i == 1 ? "key" : "value";
        member.type_name = i == 1 ? key : value;
        member.type = Scalar(member.type_name);
      }
    }
  }

  void Ranges(Node& scope) {
    const bool ext = At("extensions");
    if (ext && file_.proto3) Error("extension ranges require proto2");
    const bool enumeration = scope.kind == Decl::Enum;
    const bool names = !ext && token_[1].kind == Kind::String;
    const int tag = ext ? 5 : (enumeration ? 4 : 9) + (names ? 1 : 0);
    auto& span = Start(scope, tag, true);
    ++token_;
    std::vector<Node*> ranges;
    do {
      if (names) {
        auto& loc = Start(scope, tag);
        loc.path.push_back(static_cast<int>(scope.encoded[tag].size()));
        scope.Put(tag, String());
        Finish(loc);
        continue;
      }
      auto& range = scope.Add(
          tag, ext ? Decl::ExtensionRange : Decl::ReservedRange, token_);
      ranges.push_back(&range);
      auto& loc = Start(range);
      auto& start = Start(range, 1);
      range.number = Number(enumeration);
      Finish(start);
      auto& end = Start(range, 2);
      if (Take("to")) {
        end.begin = token_;
        range.to_max = Take("max");
        range.end = range.to_max ? (enumeration ? INT32_MAX : 536870911)
                                 : Number(enumeration);
        Finish(end);
      } else {
        range.end = range.number;
        // The inferred end points at the first token, even for "-1".
        end.begin = end.end = start.begin;
      }
      Finish(loc);
    } while (Take(","));
    if (ext && At("[")) {
      Brackets(*ranges.front());
      for (size_t i = 1; i < ranges.size(); ++i) {
        ranges[i]->options = ranges.front()->options;
        for (auto& opt : ranges[i]->options) {
          auto copy = *opt.location;
          copy.path = ranges[i]->path;
          opt.location = &file_.locations.emplace_back(std::move(copy));
        }
      }
    }
    Expect(";");
    Finish(span);
  }
  void Enum(Node& node) {
    auto& span = Start(node, 0, true);
    ++token_;
    ReadName(node);
    Open(span);
    while (!At("}")) {
      if (Take(";")) continue;
      if (At("option")) {
        OptionStatement(node);
      } else if (At("reserved")) {
        Ranges(node);
      } else {
        auto& value = node.Add(2, Decl::Value, token_);
        auto& loc = Start(value, 0, true);
        ReadName(value);
        Expect("=");
        auto& num = Start(value, 2);
        value.number = Number(true);
        Finish(num);
        Brackets(value);
        Expect(";");
        Finish(loc);
      }
    }
    Close(span);
  }
  std::string RpcType(Node& method, int tag) {
    Expect("(");
    if (At("stream")) {
      Start(method, tag + 3);
      method.Put(tag + 3, 1);
      ++token_;
    }
    auto& span = Start(method, tag);
    auto name = Name();
    Finish(span);
    Expect(")");
    return name;
  }
  void Service(Node& root) {
    auto& service = root.Add(6, Decl::Service, token_);
    auto& span = Start(service, 0, true);
    ++token_;
    ReadName(service);
    Open(span);
    while (!At("}")) {
      if (Take(";")) continue;
      if (At("option")) {
        OptionStatement(service);
        continue;
      }
      auto& method = service.Add(2, Decl::Method, token_);
      auto& loc = Start(method, 0, true);
      Expect("rpc");
      ReadName(method);
      method.input = RpcType(method, 2);
      Expect("returns");
      method.output = RpcType(method, 3);
      if (Take(";")) {
        Finish(loc);
      } else {
        Open(loc);
        while (!At("}")) {
          if (!Take(";")) OptionStatement(method);
        }
        Close(loc);
      }
    }
    Close(span);
  }

  File& file_;
  const Token* token_;
  int depth_ = 0;
};

}  // namespace

void Parse(File& file, std::string_view text) {
  if (file.name.size() >= 4 &&
      file.name.compare(file.name.size() - 4, 4, ".msg") == 0) {
    ParseRos(file, text);
    return;
  }
  file.tokens = Lex(file.name, text);
  file.root.start = &file.tokens.front();
  Parser(file).Run();
}

}  // namespace phaser::idl
