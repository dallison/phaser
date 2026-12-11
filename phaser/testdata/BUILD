load("@com_google_protobuf//bazel:cc_proto_library.bzl", "cc_proto_library")
load("@com_google_protobuf//bazel:proto_library.bzl", "proto_library")
load("@rules_cc//cc:defs.bzl", "cc_binary", "cc_library", "cc_test")
load("@rules_python//python:defs.bzl", "py_test")
load("@rules_rust//rust:defs.bzl", "rust_test")
load("@rules_shell//shell:sh_test.bzl", "sh_test")
load("//phaser:phaser_library.bzl", "phaser_library")

package(default_visibility = ["//visibility:public"])

# Set by build:asan in .bazelrc. rust_test's platform transition ignores
# --test_tag_filters, so the Rust test uses this to stay out of ASan builds.
config_setting(
    name = "asan",
    define_values = {"asan": "1"},
)

# libFuzzer regression inputs from CreateReadonly ASan crashes.
exports_files([
    "fuzz_crash_union_int64.bin",
    "fuzz_crash_bounded_string.bin",
])

filegroup(
    name = "fuzz_crash_union_int64",
    srcs = ["fuzz_crash_union_int64.bin"],
)

filegroup(
    name = "fuzz_crash_bounded_string",
    srcs = ["fuzz_crash_bounded_string.bin"],
)

proto_library(
    name = "foo_proto",
    srcs = [
        "Foo.proto",
    ],
)

proto_library(
    name = "test_proto",
    srcs = [
        "Test.proto",
    ],
    deps = [
        ":foo_proto",
        "@com_google_protobuf//:any_proto",
    ],
)

cc_proto_library(
    name = "test_cc_proto",
    deps = [":test_proto"],
)

proto_library(
    name = "test_message_proto",
    srcs = [
        "TestMessage.proto",
    ],
    deps = [
        "@com_google_protobuf//:any_proto",
    ],
)

cc_proto_library(
    name = "test_message_cc_proto",
    deps = [":test_message_proto"],
)

phaser_library(
    name = "test_message_phaser",
    add_namespace = "phaser",
    arrow = True,
    avro = True,
    parquet = True,
    python = True,
    runtime = "//phaser/runtime:phaser_runtime",
    deps = [":test_message_proto"],
)

py_test(
    name = "phaser_python_test",
    srcs = ["python_test.py"],
    main = "python_test.py",
    # See test:asan in .bazelrc. Valgrind's --suppressions path is relative to
    # the test runfiles directory, so the file has to be a data dependency.
    tags = [
        "manual",
        "no-asan",
    ],
    data = [
        ":test_message_phaser_py",
        "//phaser:valgrind.supp",
    ],
    deps = ["@rules_python//python/runfiles"],
)

phaser_library(
    name = "test_message_c_phaser",
    add_namespace = "c_api",
    # test_message_phaser owns the short TestMessage.phaser.h symlink.
    direct_header_symlinks = False,
    rust = True,
    runtime = "//phaser/runtime:phaser_runtime",
    deps = [":test_message_proto"],
)

cc_test(
    name = "phaser_c_api_test",
    srcs = ["c_api_test.c"],
    # Valgrind looks up phaser/valgrind.supp from the test runfiles.
    data = ["//phaser:valgrind.supp"],
    deps = [":test_message_c_phaser"],
)

rust_test(
    name = "phaser_rust_test",
    srcs = ["rust_test.rs"],
    crate_name = "phaser_rust_test",
    data = ["//phaser:valgrind.supp"],
    edition = "2021",
    # rustc links libc before the C++ archives. On Linux, protobuf's port.o
    # references atexit, so libc has to be named again at the end.
    # rustc also does not link the ASan runtime for sanitized C++ objects, and
    # the rust_test platform transition ignores --test_tag_filters, so this
    # target is incompatible under --config=asan. The C API test still runs.
    rustc_flags = select({
        "@platforms//os:linux": ["-Clink-arg=-lc"],
        "//conditions:default": [],
    }),
    tags = [
        "manual",
        "no-asan",
    ],
    target_compatible_with = select({
        ":asan": ["@platforms//:incompatible"],
        "//conditions:default": [],
    }),
    deps = [":test_message_c_phaser_rs"],
)

phaser_library(
    name = "test_phaser",
    add_namespace = "phaser",
    runtime = "//phaser/runtime:phaser_runtime",
    deps = [":test_proto"],
)

# Same as foo_proto but with the optional `std::any active_message` field
# enabled, used to exercise phaser_library(enable_active_message = True).
phaser_library(
    name = "foo_active_message_phaser",
    add_namespace = "phaser",
    enable_active_message = True,
    runtime = "//phaser/runtime:phaser_runtime",
    deps = [":foo_proto"],
)

proto_library(
    name = "ros_compile_proto",
    srcs = ["RosCompile.proto"],
    deps = ["//phaser:options_proto"],
)

cc_proto_library(
    name = "ros_compile_cc_proto",
    deps = [":ros_compile_proto"],
)

phaser_library(
    name = "ros_compile_phaser",
    add_namespace = "phaser",
    frontend = "ros",
    runtime = "//phaser/runtime:phaser_runtime",
    deps = [":ros_compile_proto"],
)

proto_library(
    name = "generator_edge_cases_proto",
    srcs = ["GeneratorEdgeCases.proto"],
)

phaser_library(
    name = "generator_edge_cases_phaser",
    add_namespace = "phaser",
    runtime = "//phaser/runtime:phaser_runtime",
    deps = [":generator_edge_cases_proto"],
)

proto_library(
    name = "fixed_buffer_proto",
    srcs = ["FixedBuffer.proto"],
    deps = ["//phaser:options_proto"],
)

cc_proto_library(
    name = "fixed_buffer_cc_proto",
    deps = [":fixed_buffer_proto"],
)

# Generated without exceptions or RTTI to check that Phaser builds that way.
phaser_library(
    name = "fixed_buffer_phaser",
    add_namespace = "phaser",
    copts = [
        "-fno-exceptions",
        "-fno-rtti",
    ],
    runtime = "//phaser/runtime:phaser_runtime",
    deps = [":fixed_buffer_proto"],
)

# The ROS frontend generates fixed size arrays for the array_size fields.
phaser_library(
    name = "fixed_buffer_ros_phaser",
    add_namespace = "phaser_ros",
    copts = [
        "-fno-exceptions",
        "-fno-rtti",
    ],
    direct_header_symlinks = False,
    frontend = "ros",
    runtime = "//phaser/runtime:phaser_runtime",
    deps = [":fixed_buffer_proto"],
)

proto_library(
    name = "service_only_proto",
    srcs = ["ServiceOnly.proto"],
    deps = ["@com_google_protobuf//:empty_proto"],
)

phaser_library(
    name = "service_only_phaser",
    add_namespace = "phaser",
    runtime = "//phaser/runtime:phaser_runtime",
    deps = [":service_only_proto"],
)

proto_library(
    name = "ros_metadata_proto",
    srcs = ["RosMetadata.proto"],
    deps = [
        "//phaser:options_proto",
        "@com_google_protobuf//:timestamp_proto",
    ],
)

phaser_library(
    name = "ros_metadata_protobuf_phaser",
    add_namespace = "protobuf_api",
    direct_header_symlinks = False,
    ros_metadata = True,
    runtime = "//phaser/runtime:phaser_runtime",
    deps = [":ros_metadata_proto"],
)

phaser_library(
    name = "ros_metadata_ros_phaser",
    add_namespace = "ros_api",
    cc_deps = [":ros1_shim"],
    direct_header_symlinks = False,
    frontend = "ros",
    ros_metadata = True,
    runtime = "//phaser/runtime:phaser_runtime",
    deps = [":ros_metadata_proto"],
)

cc_library(
    name = "ros1_shim",
    hdrs = glob(["ros_shim/**/*.h"]),
    strip_include_prefix = "ros_shim",
)

proto_library(
    name = "ros_header_proto",
    srcs = ["RosHeader.proto"],
    deps = ["@com_google_protobuf//:timestamp_proto"],
)

proto_library(
    name = "ros_intrinsics_proto",
    srcs = ["RosIntrinsics.proto"],
    deps = [
        ":ros_header_proto",
        "//phaser:options_proto",
        "@com_google_protobuf//:duration_proto",
        "@com_google_protobuf//:timestamp_proto",
    ],
)

cc_proto_library(
    name = "ros_intrinsics_cc_proto",
    deps = [":ros_intrinsics_proto"],
)

phaser_library(
    name = "ros_intrinsics_phaser",
    add_namespace = "phaser",
    cc_deps = [":ros1_shim"],
    frontend = "ros",
    runtime = "//phaser/runtime:phaser_runtime",
    deps = [":ros_intrinsics_proto"],
)

proto_library(
    name = "ros_intrinsics_protobuf_frontend_proto",
    srcs = ["RosIntrinsicsProtobufFrontend.proto"],
    deps = [
        ":ros_header_proto",
        "//phaser:options_proto",
        "@com_google_protobuf//:duration_proto",
        "@com_google_protobuf//:timestamp_proto",
    ],
)

phaser_library(
    name = "ros_intrinsics_protobuf_phaser",
    add_namespace = "protobuf_phaser",
    frontend = "protobuf",
    runtime = "//phaser/runtime:phaser_runtime",
    deps = [":ros_intrinsics_protobuf_frontend_proto"],
)

cc_binary(
    name = "ros_intrinsics_phaser_wire_tool",
    srcs = ["ros_intrinsics_phaser_wire_tool.cc"],
    deps = [":ros_intrinsics_phaser"],
)

cc_binary(
    name = "ros_intrinsics_protobuf_wire_tool",
    srcs = ["ros_intrinsics_protobuf_wire_tool.cc"],
    deps = [":ros_intrinsics_cc_proto"],
)

sh_test(
    name = "ros_intrinsics_wire_compatibility_test",
    tags = ["manual"],
    srcs = ["ros_intrinsics_wire_compatibility_test.sh"],
    args = [
        "$(rootpath :ros_intrinsics_phaser_wire_tool)",
        "$(rootpath :ros_intrinsics_protobuf_wire_tool)",
    ],
    data = [
        ":ros_intrinsics_phaser_wire_tool",
        ":ros_intrinsics_protobuf_wire_tool",
        "//phaser:valgrind.supp",
    ],
)

sh_test(
    name = "invalid_array_size_test",
    tags = ["manual"],
    srcs = ["invalid_array_size_test.sh"],
    args = [
        "$(rootpath @com_google_protobuf//:protoc)",
        "$(rootpath //phaser/compiler:phaser)",
        "$(rootpath InvalidArraySize.proto)",
    ],
    data = [
        "InvalidArraySize.proto",
        "//phaser:valgrind.supp",
        "//phaser:options_proto",
        "//phaser/compiler:phaser",
        "@com_google_protobuf//:protoc",
        "@com_google_protobuf//:descriptor_proto_srcs",
        "@com_google_protobuf//:well_known_type_protos",
    ],
)

sh_test(
    name = "invalid_ros_intrinsic_test",
    tags = ["manual"],
    srcs = ["invalid_ros_intrinsic_test.sh"],
    args = [
        "$(rootpath @com_google_protobuf//:protoc)",
        "$(rootpath //phaser/compiler:phaser)",
        "$(rootpath InvalidRosIntrinsic.proto)",
        "$(rootpath InvalidRosIntrinsicOneof.proto)",
    ],
    data = [
        "InvalidRosIntrinsic.proto",
        "InvalidRosIntrinsicOneof.proto",
        "RosHeader.proto",
        "//phaser:valgrind.supp",
        "//phaser/compiler:phaser",
        "@com_google_protobuf//:protoc",
        "@com_google_protobuf//:well_known_type_protos",
    ],
)

proto_library(
    name = "self_named_field_proto",
    srcs = ["SelfNamedField.proto"],
)

phaser_library(
    name = "self_named_field_phaser",
    add_namespace = "phaser",
    runtime = "//phaser/runtime:phaser_runtime",
    deps = [":self_named_field_proto"],
)

phaser_library(
    name = "self_named_field_ros_phaser",
    add_namespace = "phaser_ros",
    cc_deps = [":ros1_shim"],
    direct_header_symlinks = False,
    frontend = "ros",
    runtime = "//phaser/runtime:phaser_runtime",
    deps = [":self_named_field_proto"],
)

proto_library(
    name = "aliased_enum_proto",
    srcs = ["AliasedEnum.proto"],
)

phaser_library(
    name = "aliased_enum_phaser",
    add_namespace = "phaser",
    runtime = "//phaser/runtime:phaser_runtime",
    deps = [":aliased_enum_proto"],
)

proto_library(
    name = "cross_package_enum_proto",
    srcs = ["CrossPackageEnum.proto"],
    deps = ["//phaser:options_proto"],
)

proto_library(
    name = "cross_package_enum_user_proto",
    srcs = ["CrossPackageEnumUser.proto"],
    deps = [
        ":cross_package_enum_proto",
        "//phaser:options_proto",
    ],
)

phaser_library(
    name = "cross_package_enum_phaser",
    add_namespace = "phaser",
    runtime = "//phaser/runtime:phaser_runtime",
    deps = [":cross_package_enum_user_proto"],
)

phaser_library(
    name = "cross_package_enum_ros_phaser",
    add_namespace = "phaser_ros",
    cc_deps = [":ros1_shim"],
    direct_header_symlinks = False,
    frontend = "ros",
    runtime = "//phaser/runtime:phaser_runtime",
    deps = [":cross_package_enum_user_proto"],
)

proto_library(
    name = "coverage_proto",
    srcs = ["coverage.proto"],
    deps = [
        ":foo_proto",
        "@com_google_protobuf//:any_proto",
        "@com_google_protobuf//:empty_proto",
        "@com_google_protobuf//:timestamp_proto",
        "@com_google_protobuf//:wrappers_proto",
    ],
)

cc_proto_library(
    name = "coverage_cc_proto",
    deps = [":coverage_proto"],
)

phaser_library(
    name = "coverage_phaser",
    add_namespace = "phaser",
    runtime = "//phaser/runtime:phaser_runtime",
    deps = [":coverage_proto"],
)

proto_library(
    name = "vision_proto",
    srcs = ["vision.proto"],
)

cc_proto_library(
    name = "vision_cc_proto",
    deps = [":vision_proto"],
)

phaser_library(
    name = "vision_phaser",
    add_namespace = "phaser",
    runtime = "//phaser/runtime:phaser_runtime",
    deps = [":vision_proto"],
)