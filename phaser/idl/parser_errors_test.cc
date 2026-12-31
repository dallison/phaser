#include <map>
#include <stdexcept>
#include <string>

#include "gtest/gtest.h"
#include "phaser/idl/parser.h"

namespace phaser::idl {
namespace {

// Check the reason as well as rejection: an unrelated syntax or import error
// must not turn a negative semantic test green.
void Reject(const std::string& source, const std::string& reason,
            const std::string& location = "test.proto:1:",
            const std::map<std::string, std::string>& imports = {}) {
  SCOPED_TRACE(source);
  try {
    Compile({"test.proto"}, [&](const std::string& name) {
      return name == "test.proto" ? source : imports.at(name);
    });
    FAIL() << "accepted invalid input; expected " << reason;
  } catch (const std::runtime_error& error) {
    const std::string diagnostic = error.what();
    EXPECT_EQ(diagnostic.find(location), 0u) << diagnostic;
    EXPECT_NE(diagnostic.find(reason), std::string::npos) << diagnostic;
  }
}

TEST(ParserErrors, LexicalAndSyntax) {
  Reject("/* unfinished", "unterminated block comment");
  Reject("/* /* nested */ */", "nested block comment");
  Reject("syntax = 'proto3;", "unterminated string");
  Reject(R"(option java_package = "\q";)", "invalid escape");
  Reject(R"(option java_package = "\x";)", "hexadecimal digit");
  Reject(R"(option java_package = "\U00110000";)", "Unicode escape");
  Reject("enum E { A = 08; }", "octal");
  Reject("enum E { A = 0x; }", "hexadecimal");
  Reject("enum E { A = 1e+; }", "exponent");
  Reject("enum E { A = 1foo; }", "space after number");
  Reject("syntax='proto4';", "expected proto2 or proto3");
  Reject("edition='2023';", "top-level declaration");
  Reject("package a; package b;", "duplicate package");
  Reject("package a..b;", "expected identifier");
  Reject("message M { optional int32 x = 1 }", "expected ';'");
  Reject("message M { optional string x = ; }", "expected integer");
  Reject("service S { rpc Call(M) (M); }", "expected 'returns'");
  Reject("option (o) = { names: ['x' };", "mismatched option delimiter");
  Reject("option (o) = {", "unterminated option value");
}

TEST(ParserErrors, LabelsGroupsAndOneofs) {
  Reject("message M { int32 x = 1; }",
         "expected required, optional or repeated");
  Reject("syntax='proto3'; message M { required int32 x = 1; }", "required");
  Reject("syntax='proto3'; message M { group G = 1 {} }",
         "groups require proto2");
  Reject("message M { optional group lower = 1 {} }", "uppercase");
  Reject("message M { oneof empty {} }", "empty oneof");
  Reject("message M { oneof o { repeated int32 x = 1; } }",
         "cannot have labels");
  Reject("message M { oneof o { int32 x = 1 [default = 2]; } }",
         "default is not allowed");
  Reject("message M { oneof o { int32 x = 1; } optional string x = 2; }",
         "duplicate symbol .M.x");
  Reject("message M { oneof a { int32 x = 1; } oneof b { bool y = 1; } }",
         "duplicate number 1");
}

TEST(ParserErrors, NumbersRangesAndReservedNames) {
  for (const auto* number : {"0", "19000", "19999", "536870912"}) {
    Reject(std::string("message M { optional int32 x = ") + number + "; }",
           "invalid field number");
  }
  Reject("message M { optional string x = 1; reserved 1; }",
         "reserved or extension range");
  Reject("message M { reserved 'name'; optional bytes name = 1; }",
         "reserved name: name");
  Reject("message M { reserved 'name', 'name'; }", "duplicate reserved name");
  Reject("message M { reserved 9 to 5; }", "invalid field or enum range");
  Reject("message M { reserved 1 to 10, 10 to 15; }", "overlapping");
  Reject("message M { extensions 10 to 50; reserved 20; }", "overlapping");
  Reject("message M { extensions 20 to max; optional uint32 f = 20; }",
         "reserved or extension range");
  Reject("message M { optional string x = 1; optional int32 y = 1; }",
         "duplicate number 1");
  Reject("syntax='proto3'; message M { int32 foo_bar = 1; int32 fooBar = 2; }",
         "duplicate JSON field name");
}

TEST(ParserErrors, MapsAndSyntheticEntries) {
  for (const auto* key : {"double", "float", "bytes", "Message"}) {
    Reject(std::string("message M { map<") + key + ", int32> bad = 1; }",
           "invalid map key");
  }
  Reject("message M { repeated map<string,int32> f = 1; }",
         "invalid map declaration");
  Reject("message M { oneof o { map<int32, bool> f = 1; } }",
         "invalid map declaration");
  Reject("message M { option map_entry = true; }", "map_entry is implicit");
  Reject("message M { map<string,int32> v = 1; message VEntry {} }",
         "duplicate symbol .M.VEntry");
  Reject("message M { map<string,int32> v = 1; optional VEntry f = 2; }",
         "cannot reference a map entry");
  Reject("enum E { A = 1; } message M { map<string,E> values = 1; }",
         "map value enum must start with zero");
}

TEST(ParserErrors, EnumScopesAliasesAndReservedValues) {
  Reject("enum E {}", "empty enum");
  Reject("enum E { A = 1; B = 1; }", "duplicate number");
  Reject("enum E { A = 1; reserved 0 to 1; }", "reserved or extension range");
  Reject("enum E { A = 1; reserved 'A'; }", "reserved name: A");
  Reject("enum E { A = 0; } enum F { A = 1; }", "duplicate symbol .A");
  Reject("enum E { option allow_alias = true; A = 1; }", "requires duplicate");
  Reject("syntax='proto3'; enum E { A = 1; }", "first proto3 enum value");
  Reject("enum E { BIG = 2147483648; }", "out-of-range integer");
  Reject("enum E { SMALL = -2147483649; }", "out-of-range integer");
}

TEST(ParserErrors, FieldOptionTypesAndBounds) {
  auto field = [](const std::string& type, const std::string& opts,
                  const char* reason) {
    Reject("message M { optional " + type + " f = 1 [" + opts + "]; }", reason);
  };
  field("int32", "default = 2147483648", "out of range");
  field("int32", "default = -2147483649", "out of range");
  field("uint32", "default = 4294967296", "out of range");
  field("uint64", "default = -1", "cannot be negative");
  field("uint64", "default = 18446744073709551616", "out-of-range integer");
  field("bool", "default = 1", "expected true or false");
  field("string", "default = false", "expected quoted string");
  field("int32", "default = 1, default = 2", "duplicate default");
  field("M", "default = 1", "default is not allowed");
  field("int32", "packed = true", "packed requires");
  field("int32", "lazy = true", "lazy parsing requires");
  field("string", "json_name = 'a', json_name = 'b'", "duplicate json_name");
  field("string", R"(json_name = 'a\0b')", "null byte");
  field("int64", "deprecated = true, deprecated = false", "already set");
  Reject("message M { repeated string x = 1 [packed = true]; }",
         "packed requires");
  Reject("message M { repeated int32 x = 1 [default = 1]; }",
         "default is not allowed");
  Reject("syntax='proto3'; message M { int32 x = 1 [default = 1]; }",
         "default is not allowed");
  Reject("enum E { A = 0; } message M { optional E f = 1 [default = B]; }",
         "unknown enum value B");
}

TEST(ParserErrors, ExtensionRegistration) {
  const std::string base = "message M { extensions 100 to 110; } ";
  Reject("syntax='proto3'; message M { extensions 1 to max; }",
         "extension ranges");
  Reject(base + "extend M { optional int32 x = 111; }",
         "not in an extension range");
  Reject(base + "extend M { required int32 x = 100; }",
         "required is not allowed");
  Reject(base +
             "extend M { optional int32 x = 100; } extend M { optional bool y "
             "= 100; }",
         "duplicate extension number");
  Reject(base + "extend M { optional int32 x = 100 [json_name='x']; }",
         "json_name is not allowed on extensions");
  Reject(
      "message M { option message_set_wire_format = true; optional int32 x = "
      "1; }",
      "MessageSet requires");
}

TEST(ParserErrors, AggregateOptionValidation) {
  const std::string declarations =
      "package google.protobuf; message MessageOptions { extensions 1000 to "
      "max; } "
      "message Config { required string name = 1; oneof mode { bool on = 2; "
      "int32 delay = 3; } } "
      "extend MessageOptions { optional Config config = 50001; } ";
  for (const auto& [value, reason] : std::map<std::string, std::string>{
           {"{ typo: 1 }", "unknown option field typo"},
           {"{ on: true }", "missing required option field"},
           {"{ name: ['a'] }", "list requires a repeated"},
           {"{ name: 'a' name: 'b' }", "already set"},
           {"{ name: 'a' on: true delay: 1 }", "same oneof"},
           {"{ name 'a' }", "expected ':'"}}) {
    Reject(declarations + "message M { option (config) = " + value + "; }",
           reason);
  }
  Reject(declarations + "option (config) = { name: 'wrong target' };",
         "does not extend .google.protobuf.FileOptions");
  Reject("message M { option (unknown) = true; }", "unknown option extension");
}

TEST(ParserErrors, UnresolvedTypesAndServiceSignatures) {
  Reject("message M { optional Missing f = 1; }", "unknown type Missing");
  Reject("message M {} service S { rpc Call(M) returns (Bad); }",
         "expected a message type: Bad");
  Reject("enum E { A=0; } message M {} service S { rpc Call(E) returns (M); }",
         "expected a message type: E");
  Reject(
      "message M {} service S { rpc F(M) returns (M); rpc F(M) returns (M); }",
      "duplicate symbol .S.F");
  Reject("message M { optional .p.Missing f = 1; }", "unknown type .p.Missing");
}

TEST(ParserErrors, ImportChainsAndExactLocations) {
  Reject("import 'b'; import 'b';", "duplicate import: b", "test.proto:1:20:");
  Reject("\nimport 'b';", "recursive import: test.proto",
         "test.proto:2:8:", {{"b", "import 'test.proto';"}});
  // Parse errors carry the import chain. Linking occurs after the full graph
  // is loaded, so a type error points directly at the offending declaration.
  Reject("import 'b';", "expected identifier",
         "test.proto:1:8: import b: b:1:8: import c: c:2:9:",
         {{"b", "import 'c';"}, {"c", "\nmessage {}"}});
  Reject(
      "import 'b';", "unknown type Bad", "c:3:9:",
      {{"b", "import 'c';"}, {"c", "message M {\n\n\toptional Bad x = 1;\n}"}});
  Reject("import 'b'; message M { optional Hidden h = 1; }",
         "unknown type Hidden",
         "test.proto:1:", {{"b", "import 'c';"}, {"c", "message Hidden {}"}});
  Reject("syntax='proto3'; import 'b'; message M { E e = 1; }",
         "proto3 fields require open enums",
         "test.proto:1:", {{"b", "enum E { A = 0; }"}});
}

TEST(ParserErrors, ExcessiveNestingIsRejected) {
  std::string messages;
  for (int i = 0; i < 101; ++i) messages += "message M { ";
  Reject(messages + std::string(101, '}'), "nesting limit exceeded");
  Reject("option (o) = " + std::string(101, '{') + std::string(101, '}') + ";",
         "option nesting limit exceeded");
}

}  // namespace
}  // namespace phaser::idl
