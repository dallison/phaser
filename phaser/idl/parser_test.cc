#include "phaser/idl/parser.h"

#include <map>
#include <stdexcept>

#include "gtest/gtest.h"

namespace phaser::idl {
namespace {

using Sources = std::map<std::string, std::string>;

Compilation Read(const Sources& sources) {
  return Compile({"a.proto"},
                 [&](const auto& name) { return sources.at(name); });
}

std::string Get(std::string_view data, int tag, int index = 0) {
  WireReader r(data);
  while (r.Next()) {
    if (r.number == tag && index-- == 0) {
      if (r.type == 2) return std::string(r.bytes);
      return std::to_string(r.value);
    }
  }
  throw std::runtime_error("missing descriptor field " + std::to_string(tag));
}

bool Has(std::string_view data, int tag) {
  WireReader reader(data);
  while (reader.Next()) {
    if (reader.number == tag) return true;
  }
  return false;
}

TEST(Parser, ScalarTypesAndCanonicalProto2Defaults) {
  // FieldDescriptorProto.type numbers and default_value strings on the wire.
  struct Example {
    const char* type;
    int number;
    const char* literal;
    const char* expected;
  };
  const Example examples[] = {
      {"double", 1, "1.25e2", "125"},
      {"float", 2, "-.5", "-0.5"},
      {"int64", 3, "-9223372036854775808", "-9223372036854775808"},
      {"uint64", 4, "0xffffffffffffffff", "18446744073709551615"},
      {"int32", 5, "-0x80000000", "-2147483648"},
      {"fixed64", 6, "010", "8"},
      {"fixed32", 7, "0xffffffff", "4294967295"},
      {"bool", 8, "false", "false"},
      {"string", 9, R"('one' "\n\u03a9" '\U0001F30D')", u8"one\nΩ🌍"},
      {"bytes", 12, R"('\0\xff' "\t")", R"(\000\377\t)"},
      {"uint32", 13, "037777777777", "4294967295"},
      {"sfixed32", 15, "-077", "-63"},
      {"sfixed64", 16, "-0x10", "-16"},
      {"sint32", 17, "-0", "0"},
      {"sint64", 18, "9223372036854775807", "9223372036854775807"},
      {"double", 1, "-inf", "-inf"},
      {"float", 2, "nan", "nan"},
  };
  for (const auto& example : examples) {
    SCOPED_TRACE(example.literal);
    std::string source = std::string("message M { optional ") + example.type +
                         " x = 1 [default = " + example.literal + "]; }";
    auto result = Read({{"a.proto", source}});
    const auto& file = result.request.proto_files.front();
    EXPECT_FALSE(Has(file, 12));  // No explicit syntax means proto2.
    auto field = Get(Get(file, 4), 2);
    EXPECT_EQ(Get(field, 4), "1");
    EXPECT_EQ(Get(field, 5), std::to_string(example.number));
    EXPECT_EQ(Get(field, 7), example.expected);
    EXPECT_FALSE(Has(field, 8));  // default is not a FieldOptions entry.
  }
}

TEST(Parser, LegalTagBoundariesAndDisjointRanges) {
  auto result = Read({{"a.proto", R"(syntax = 'proto2';
    message M {
      optional int32 low = 18999;
      optional int32 high = 20000;
      optional int32 last = 536870911;
      reserved 1, 3 to 7;
      extensions 8 to 12;
    }
    extend M { optional int32 first_ext = 8; optional string last_ext = 12; }
    enum E { MIN = -2147483648; MAX = 2147483647; reserved -3 to -1; })"}});
  const auto& file = result.request.proto_files.front();
  auto m = Get(file, 4);
  EXPECT_EQ(Get(Get(m, 2, 2), 3), "536870911");
  EXPECT_EQ(Get(Get(m, 9), 2), "2");
  EXPECT_EQ(Get(Get(m, 9, 1), 2), "8");
  EXPECT_EQ(Get(Get(m, 5), 2), "13");
  EXPECT_EQ(Get(Get(file, 7, 1), 3), "12");
  // Unlike message ranges, enum ranges include their end. Negative int32
  // values use sign-extended varints (not zigzag).
  auto e = Get(file, 5);
  EXPECT_EQ(Get(Get(e, 4), 2), std::to_string(UINT64_MAX));
  EXPECT_EQ(Get(Get(e, 2), 2), std::to_string(uint64_t{0xffffffff80000000}));
  EXPECT_EQ(Get(Get(e, 2, 1), 2), "2147483647");
}

TEST(Parser, DiamondImportsReadOnceAndExplicitTargetsKeepCommandLineOrder) {
  Sources files = {
      {"base", "package idltest.legacy; message Reading {}"},
      {"left", R"(import public "base";)"},
      {"right",
       R"(import "base"; message Other { optional idltest.legacy.Reading r = 1; })"},
      {"root", R"(syntax = "proto3"; package idltest;
        import "left"; import "right";
        message Packet { legacy.Reading sample = 1; Other other = 2; })"}};
  std::map<std::string, int> reads;
  auto result = Compile({"root", "base"}, [&](const std::string& path) {
    ++reads[path];
    return files.at(path);
  });
  for (const auto& file : files) EXPECT_EQ(reads[file.first], 1) << file.first;
  const auto& request = result.request;
  EXPECT_EQ(request.files_to_generate,
            (std::vector<std::string>{"root", "base"}));
  std::vector<std::string> names;
  for (const auto& file : request.proto_files) names.push_back(Get(file, 1));
  EXPECT_EQ(names, (std::vector<std::string>{"base", "left", "right", "root"}));
  ASSERT_EQ(request.source_files.size(), 2u);
  EXPECT_EQ(Get(request.source_files[0], 1), "base");
  EXPECT_EQ(Get(request.source_files[1], 1), "root");
  auto packet = Get(request.proto_files.back(), 4);
  EXPECT_EQ(Get(Get(packet, 2), 6), ".idltest.legacy.Reading");
  EXPECT_EQ(Get(Get(packet, 2, 1), 6), ".Other");
}

TEST(Parser, ForwardReferencesNestedShadowingAndEnums) {
  auto result = Read({{"a.proto", R"(syntax="proto2"; package p;
    message Outer {
      optional Item local = 1;
      optional .p.Item global = 2;
      optional State state = 3 [default = ALSO_READY];
      message Item { optional Outer owner = 1; }
      enum State { option allow_alias = true; READY = 1; ALSO_READY = 1; }
    }
    message Item {})"}});
  auto outer = Get(result.request.proto_files.front(), 4);
  EXPECT_EQ(Get(Get(outer, 2), 6), ".p.Outer.Item");
  EXPECT_EQ(Get(Get(outer, 2, 1), 6), ".p.Item");
  EXPECT_EQ(Get(Get(Get(outer, 3), 2), 6), ".p.Outer");
  auto state = Get(outer, 2, 2);
  EXPECT_EQ(Get(state, 5), "14");
  EXPECT_EQ(Get(state, 6), ".p.Outer.State");
  EXPECT_EQ(Get(state, 7), "ALSO_READY");
  EXPECT_EQ(Get(Get(Get(outer, 4), 3), 2), "1");
}

TEST(Parser, SourceLocationsIncludeDetachedLeadingAndTrailingComments) {
  auto result = Read({{"a.proto",
                       "syntax = 'proto3';\r\n\r\n"
                       "// detached\r\n\r\n"
                       "// declaration\r\n"
                       "message M { // body\r\n"
                       "\tstring name = 1; // field\r\n"
                       "}\r\n"}});
  auto info = Get(result.request.proto_files.front(), 9);
  auto message = Get(info, 1, 2);
  EXPECT_EQ(Get(message, 1), std::string("\x04\x00", 2));
  EXPECT_EQ(Get(message, 2), std::string("\x05\x00\x07\x01", 4));
  EXPECT_EQ(Get(message, 6), " detached\r\n");
  EXPECT_EQ(Get(message, 3), " declaration\r\n");
  EXPECT_EQ(Get(message, 4), " body\r\n");
  auto field = Get(info, 1, 4);
  EXPECT_EQ(Get(field, 1), std::string("\x04\x00\x02\x00", 4));
  EXPECT_EQ(Get(field, 2), std::string("\x06\x08\x18", 3));
  EXPECT_EQ(Get(field, 4), " field\r\n");
}

TEST(Parser, OptionalFeatureDependsOnlyOnRequestedFiles) {
  Sources files = {
      {"child", R"(syntax="proto3"; message Child { optional int32 id = 1; })"},
      {"a.proto",
       R"(syntax="proto3"; import "child"; message Parent { Child c = 1; })"}};
  EXPECT_FALSE(Read(files).has_proto3_optional);
  EXPECT_TRUE(Compile({"a.proto", "child"}, [&](const auto& path) {
                return files.at(path);
              }).has_proto3_optional);
}

TEST(Parser, BuiltinOptionsAndAllStreamingModes) {
  auto result = Read({{"a.proto", R"(syntax="proto3";
    option optimize_for = LITE_RUNTIME;
    option java_package = 'io.' "example";
    message M { string display_name = 1 [json_name = "display", deprecated = true]; }
    service S {
      option deprecated = true;
      rpc Unary(M) returns (M) { option idempotency_level = IDEMPOTENT; }
      rpc Push(stream M) returns (M);
      rpc Pull(M) returns (stream M);
      rpc Duplex(stream M) returns (stream M);
    })"}});
  const auto& file = result.request.proto_files.front();
  EXPECT_EQ(Get(Get(file, 8), 9), "3");
  EXPECT_EQ(Get(Get(file, 8), 1), "io.example");
  auto field = Get(Get(file, 4), 2);
  EXPECT_EQ(Get(field, 10), "display");
  EXPECT_EQ(Get(Get(field, 8), 3), "1");
  auto service = Get(file, 6);
  EXPECT_EQ(Get(Get(service, 3), 33), "1");
  EXPECT_EQ(Get(Get(Get(service, 2), 4), 34), "2");
  for (int i = 0; i < 4; ++i) {
    auto rpc = Get(service, 2, i);
    EXPECT_EQ(Has(rpc, 5), (i & 1) != 0);
    EXPECT_EQ(Has(rpc, 6), (i & 2) != 0);
  }
}

TEST(Parser, ImportVisibilityAndTypeResolution) {
  Sources files = {{"a.proto", R"(syntax="proto3"; package a; import "b";
        message M { message N { M m = 1; } N n = 1; .c.N other = 2; })"},
                   {"b", R"(import public "c";)"},
                   {"c", "package c; message N {}"}};
  auto result = Read(files);
  ASSERT_EQ(result.request.proto_files.size(), 3u);
  ASSERT_EQ(result.request.source_files.size(), 1u);
  EXPECT_EQ(Get(result.request.proto_files[0], 1), "c");
  EXPECT_EQ(Get(result.request.proto_files[1], 10), "0");
  auto m = Get(result.request.proto_files[2], 4);
  EXPECT_EQ(Get(Get(m, 2), 6), ".a.M.N");
  EXPECT_EQ(Get(Get(m, 2, 1), 6), ".c.N");
  EXPECT_EQ(Get(Get(Get(m, 3), 2), 6), ".a.M");
  files["b"] = R"(import "c";)";
  EXPECT_THROW(Read(files), std::runtime_error);
  files["b"] = R"(import "a.proto";)";
  EXPECT_THROW(Read(files), std::runtime_error);
}

TEST(Parser, MapsOneofsAndComments) {
  auto result = Read({{"a.proto", R"(syntax = "proto3";
    // Leading comment
    message M {
      optional int32 x = 1;
      oneof _x { string y = 2; }
      map<string, M> by_id = 3;
    })"}});
  EXPECT_TRUE(result.has_proto3_optional);
  const auto& file = result.request.proto_files.front();
  auto m = Get(file, 4);
  EXPECT_EQ(Get(Get(m, 8), 1), "_x");
  EXPECT_EQ(Get(Get(m, 8, 1), 1), "X_x");
  EXPECT_EQ(Get(Get(m, 2), 9), "1");
  EXPECT_EQ(Get(Get(m, 2), 17), "1");
  EXPECT_EQ(Get(Get(m, 2, 2), 6), ".M.ByIdEntry");
  EXPECT_EQ(Get(Get(m, 2, 2), 10), "byId");
  EXPECT_EQ(Get(Get(Get(m, 3), 7), 7), "1");
  EXPECT_EQ(Get(Get(Get(file, 9), 1, 2), 3), " Leading comment\n");
}

TEST(Parser, LegacyAndStreaming) {
  auto result = Read({{"a.proto", R"(
    message A {
      required int32 x = 1 [default = -0x10];
      optional group FooBar = 2 { optional bytes b = 1; }
      extensions 100 to max;
    }
    extend A { optional string ext = 100; }
    service S { rpc Both(stream A) returns (stream A); })"}});
  const auto& file = result.request.proto_files.front();
  EXPECT_EQ(Get(Get(Get(file, 4), 2), 7), "-16");
  EXPECT_EQ(Get(Get(Get(file, 4), 2, 1), 1), "foobar");
  EXPECT_EQ(Get(Get(Get(file, 4), 2, 1), 5), "10");
  EXPECT_EQ(Get(Get(file, 7), 2), ".A");
  auto method = Get(Get(file, 6), 2);
  EXPECT_EQ(Get(method, 5), "1");
  EXPECT_EQ(Get(method, 6), "1");
  EXPECT_EQ(Get(method, 3), ".A");
}

TEST(Parser, TypeAndFieldNamespacesAndMessageSetLimits) {
  auto result = Read({{"a.proto", R"(
    message Item {}
    message Container {
      optional Item Item = 1;
      map<int32, Item> id2item = 2;
    }
    message Set {
      extensions 4 to max;
      option message_set_wire_format = true;
    }
    extend Set { optional Item entry = 700; })"}});
  const auto& file = result.request.proto_files.front();
  auto container = Get(file, 4, 1);
  EXPECT_EQ(Get(Get(container, 2), 6), ".Item");
  EXPECT_EQ(Get(Get(container, 3), 1), "Id2itemEntry");
  EXPECT_EQ(Get(Get(Get(file, 4, 2), 5), 2), "2147483647");
}

TEST(Parser, CustomOptionsAndRetention) {
  auto result = Read({{"options", R"(package google.protobuf;
        message MessageOptions { extensions 1000 to max; }
        message Info { repeated string labels = 1;
                       optional int32 hidden = 2 [retention = RETENTION_SOURCE]; }
        extend MessageOptions { optional Info info = 50001; })"},
                      {"a.proto", R"(import "options";
        message M { option (google.protobuf.info) = {
          labels: ["one", "two"] hidden: 123
        }; })"}});
  auto get_info = [](const auto& f) { return Get(Get(Get(f, 4), 7), 50001); };
  auto info = get_info(result.request.proto_files.back());
  EXPECT_EQ(Get(info, 1, 1), "two");
  EXPECT_THROW(Get(info, 2), std::runtime_error);
  EXPECT_EQ(Get(get_info(result.request.source_files.front()), 2), "123");
}

TEST(Parser, CustomOptionsMergeDottedFieldsAndEncodePackedValues) {
  auto result = Read({{"a.proto", R"(package google.protobuf;
    message MethodOptions { extensions 1000 to max; }
    message Rules {
      required bool enabled = 1;
      repeated sint32 costs = 2 [packed = true];
      optional string owner = 3;
    }
    extend MethodOptions { optional Rules rules = 51000; }
    message Request {}
    service Api {
      rpc First(Request) returns (Request) {
        option (rules).owner = "one";
        option (rules).enabled = false;
      }
      rpc Second(Request) returns (Request) {
        option (rules) = { enabled: true costs: [-1,0,1] owner: 'two' };
      }
    })"}});
  auto service = Get(result.request.proto_files.front(), 6);
  auto first = Get(Get(Get(service, 2), 4), 51000);
  EXPECT_EQ(Get(first, 1), "0");
  EXPECT_EQ(Get(first, 3), "one");
  auto second = Get(Get(Get(service, 2, 1), 4), 51000);
  EXPECT_EQ(Get(second, 1), "1");
  EXPECT_EQ(Get(second, 2), std::string("\x01\x00\x02", 3));
  EXPECT_EQ(Get(second, 3), "two");
}

TEST(Wire, PreservesBinaryPayloadsAndRejectsMalformedFields) {
  Response response{"", 1, {{"out", std::string("a\0b", 3), "point"}}};
  auto copy = DecodeResponse(EncodeResponse(response));
  ASSERT_EQ(copy.files.size(), 1u);
  EXPECT_EQ(copy.files[0].content, response.files[0].content);
  EXPECT_EQ(copy.files[0].insertion_point, "point");
  EXPECT_THROW(DecodeRequest(std::string(11, '\xff')), std::runtime_error);
  EXPECT_THROW(DecodeRequest("\x0a\x01"), std::runtime_error);
  EXPECT_THROW(DecodeResponse("\x0b\x14"), std::runtime_error);
  EXPECT_THROW(DecodeResponse("\x0c"), std::runtime_error);
}

}  // namespace
}  // namespace phaser::idl
