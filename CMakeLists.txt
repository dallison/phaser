# CMakeLists.txt for the phaser project
#
# Builds the phaser runtime library, phaser-protoc and protoc-gen-phaser, and
# provides phaser_add_library() for .proto and numbered ROS .msg files.
#
# A parent project that already provides Abseil (absl::*), cpp_toolbelt
# (toolbelt) and protobuf (protobuf::libprotobuf) targets is
# used as is.  Missing dependencies are fetched with FetchContent.
#
# When cross-compiling, pass the host tools in PHASER_PROTOC_EXECUTABLE and
# PHASER_PLUGIN_EXECUTABLE.

cmake_minimum_required(VERSION 3.15)
project(phaser LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(CMAKE_CROSSCOMPILING)
    set(PHASER_BUILD_COMPILER_DEFAULT OFF)
else()
    set(PHASER_BUILD_COMPILER_DEFAULT ON)
endif()
option(PHASER_BUILD_COMPILER "Build phaser-protoc and protoc-gen-phaser"
       ${PHASER_BUILD_COMPILER_DEFAULT})
set(PHASER_DESCRIPTOR_BACKEND "standalone" CACHE STRING
    "Descriptor implementation in protoc-gen-phaser")
set_property(CACHE PHASER_DESCRIPTOR_BACKEND PROPERTY STRINGS standalone google)
set(PHASER_PROTOC_EXECUTABLE "" CACHE FILEPATH "Host plugin driver")
set(PHASER_PLUGIN_EXECUTABLE "" CACHE FILEPATH
    "Host protoc-gen-phaser used when the plugin is not built here")
option(PHASER_TRUST_SERIALIZED_SIZE
       "Serialize messages without checking for room, trusting the caller"
       OFF)

include(FetchContent)

if(NOT TARGET absl::base)
    set(ABSL_PROPAGATE_CXX_STD ON)
    # protobuf's install rules export targets that link Abseil.
    set(ABSL_ENABLE_INSTALL ON)
    FetchContent_Declare(
        abseil
        GIT_REPOSITORY https://github.com/abseil/abseil-cpp.git
        GIT_TAG 20250814.1
    )
    FetchContent_MakeAvailable(abseil)
endif()

if(NOT TARGET toolbelt)
    # Matches the cpp_toolbelt git_override in MODULE.bazel.
    FetchContent_Declare(
        cpp_toolbelt
        GIT_REPOSITORY https://github.com/dallison/cpp_toolbelt.git
        GIT_TAG 86b45cdd3da46a97a4476be2f2a61909677284a2
    )
    FetchContent_MakeAvailable(cpp_toolbelt)
endif()

function(phaser_require_protobuf)
    if(TARGET protobuf::libprotobuf)
        return()
    endif()
    set(protobuf_BUILD_TESTS OFF)
    set(protobuf_BUILD_PROTOC_BINARIES OFF)
    set(protobuf_BUILD_LIBPROTOC OFF)
    set(protobuf_BUILD_LIBUPB OFF)
    set(protobuf_INSTALL OFF)
    FetchContent_Declare(
        protobuf
        GIT_REPOSITORY https://github.com/protocolbuffers/protobuf.git
        GIT_TAG v34.1
    )
    FetchContent_MakeAvailable(protobuf)
endfunction()

# --- Runtime library ---
add_library(phaser_runtime STATIC
    phaser/runtime/payload_buffer.cc
    phaser/runtime/message_property.cc
    phaser/runtime/md5.cc
    phaser/runtime/message.cc
    phaser/runtime/phaser_bank.cc
)
add_library(phaser::runtime ALIAS phaser_runtime)
target_include_directories(phaser_runtime PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(phaser_runtime PUBLIC
    absl::flat_hash_map
    absl::status
    absl::statusor
    absl::strings
    absl::str_format
    absl::span
    toolbelt
)
if(PHASER_TRUST_SERIALIZED_SIZE)
    target_compile_definitions(phaser_runtime PUBLIC
        PHASER_TRUST_SERIALIZED_SIZE)
endif()

# --- Host tools ---
if(PHASER_BUILD_COMPILER)
    add_library(phaser_idl_wire STATIC phaser/idl/wire.cc)
    target_include_directories(phaser_idl_wire PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(phaser_idl_wire PRIVATE
        absl::status absl::statusor absl::str_format absl::span)
    add_executable(phaser-protoc
        phaser/idl/driver.cc
        phaser/idl/lexer.cc
        phaser/idl/linker.cc
        phaser/idl/options.cc
        phaser/idl/parser.cc
        phaser/idl/ros_parser.cc
    )
    target_link_libraries(phaser-protoc PRIVATE phaser_idl_wire)

    add_executable(protoc-gen-phaser
        phaser/compiler/descriptors.cc
        phaser/compiler/enum_gen.cc
        phaser/compiler/gen.cc
        phaser/compiler/generator_plugin.cc
        phaser/compiler/main.cc
        phaser/compiler/message_gen.cc
        phaser/compiler/message_gen_c.cc
        phaser/compiler/message_gen_python.cc
        phaser/compiler/options.cc
        phaser/plugins/protobuf/gen/codegen.cc
        phaser/plugins/protobuf/gen/protobuf_wire_codegen.cc
        phaser/plugins/ros/gen/codegen.cc
        phaser/plugins/ros/gen/ros_codegen_helpers.cc
        phaser/plugins/ros/gen/ros_wire_codegen.cc
    )
    target_link_libraries(protoc-gen-phaser PRIVATE
        absl::flat_hash_map
        absl::flat_hash_set
        absl::status
        absl::statusor
        absl::strings
        absl::str_format
        phaser_idl_wire
    )
    if(PHASER_DESCRIPTOR_BACKEND STREQUAL "google")
        phaser_require_protobuf()
        target_compile_definitions(protoc-gen-phaser PRIVATE PHASER_USE_GOOGLE_DESCRIPTORS=1)
        target_link_libraries(protoc-gen-phaser PRIVATE protobuf::libprotobuf)
    elseif(NOT PHASER_DESCRIPTOR_BACKEND STREQUAL "standalone")
        message(FATAL_ERROR "PHASER_DESCRIPTOR_BACKEND must be standalone or google")
    endif()
endif()

# phaser_add_library(<name>
#     PROTOS <proto>...
#     IMPORT_DIRS <dir>...
#     [IMPORTS <proto>...]
#     [PACKAGE <package>]
#     [ADD_NAMESPACE <namespace>]
#     [FRONTEND protobuf|ros]
#     [PROTOC <protoc>]
#     [PLUGIN <protoc-gen-phaser>]
#     [COMPILE_OPTIONS <option>...])
#
# Generates phaser C++ code for PROTOS and builds it into the static library
# <name>.  .proto and numbered .msg files are named by import path and found in
# IMPORT_DIRS.  IMPORTS lists the imported files that need phaser code
# too, such as google/protobuf/any.proto.  descriptor.proto and
# phaser/options.proto need none.
#
# As with the Bazel phaser_library rule, the generated files live in
# <package>/<name>/<proto path>.phaser.{h,cc} and each file in PROTOS also gets
# a short header, so "proto/foo.proto" is included as "proto/foo.phaser.h".
# PACKAGE defaults to the directory of the first file in PROTOS.
#
# PROTOC defaults to PHASER_PROTOC_EXECUTABLE or phaser-protoc. PLUGIN defaults to the
# protoc-gen-phaser target, or PHASER_PLUGIN_EXECUTABLE when that is set.
function(phaser_add_library name)
    cmake_parse_arguments(ARG ""
        "PACKAGE;ADD_NAMESPACE;FRONTEND;PROTOC;PLUGIN"
        "PROTOS;IMPORTS;IMPORT_DIRS;COMPILE_OPTIONS"
        ${ARGN})
    if(NOT ARG_PROTOS)
        message(FATAL_ERROR "phaser_add_library(${name}) needs PROTOS")
    endif()

    if(NOT DEFINED ARG_PACKAGE)
        list(GET ARG_PROTOS 0 first_proto)
        get_filename_component(ARG_PACKAGE "${first_proto}" DIRECTORY)
    endif()
    if(NOT ARG_FRONTEND)
        set(ARG_FRONTEND protobuf)
    endif()

    set(tool_depends)
    if(NOT ARG_PROTOC)
        if(PHASER_PROTOC_EXECUTABLE)
            set(ARG_PROTOC "${PHASER_PROTOC_EXECUTABLE}")
        elseif(TARGET phaser-protoc)
            set(ARG_PROTOC $<TARGET_FILE:phaser-protoc>)
            list(APPEND tool_depends phaser-protoc)
        elseif(TARGET protobuf::protoc)
            set(ARG_PROTOC $<TARGET_FILE:protobuf::protoc>)
            list(APPEND tool_depends protobuf::protoc)
        else()
            message(FATAL_ERROR "phaser_add_library(${name}) needs PROTOC")
        endif()
    endif()
    if(NOT ARG_PLUGIN)
        if(PHASER_PLUGIN_EXECUTABLE)
            set(ARG_PLUGIN "${PHASER_PLUGIN_EXECUTABLE}")
        elseif(TARGET protoc-gen-phaser)
            set(ARG_PLUGIN $<TARGET_FILE:protoc-gen-phaser>)
            list(APPEND tool_depends protoc-gen-phaser)
        else()
            message(FATAL_ERROR
                "phaser_add_library(${name}) needs a host protoc-gen-phaser: "
                "pass PLUGIN or set PHASER_PLUGIN_EXECUTABLE")
        endif()
    endif()

    set(out_dir "${CMAKE_CURRENT_BINARY_DIR}/${name}_phaser")
    file(MAKE_DIRECTORY "${out_dir}")
    if(ARG_PACKAGE)
        set(gen_dir "${out_dir}/${ARG_PACKAGE}/${name}")
        set(gen_include "${ARG_PACKAGE}/${name}")
    else()
        set(gen_dir "${out_dir}/${name}")
        set(gen_include "${name}")
    endif()

    set(inputs)
    if("${ARG_PROTOS};${ARG_IMPORTS}" MATCHES "\\.msg(;|$)")
        # Numbered messages implicitly import Phaser's ROS options. Prefer
        # explicitly supplied roots, then the checked-out schema sources.
        get_target_property(phaser_dir phaser_runtime SOURCE_DIR)
        phaser_require_protobuf()
        get_target_property(protobuf_dir protobuf::libprotobuf SOURCE_DIR)
        list(APPEND ARG_IMPORT_DIRS "${phaser_dir}")
        if(EXISTS "${protobuf_dir}/src/google/protobuf/descriptor.proto")
            list(APPEND ARG_IMPORT_DIRS "${protobuf_dir}/src")
        endif()
        foreach(schema phaser/options.proto google/protobuf/descriptor.proto)
            foreach(dir IN LISTS ARG_IMPORT_DIRS)
                if(EXISTS "${dir}/${schema}")
                    list(APPEND inputs "${dir}/${schema}")
                    break()
                endif()
            endforeach()
        endforeach()
    endif()
    set(proto_paths)
    foreach(dir ${ARG_IMPORT_DIRS})
        list(APPEND proto_paths "--proto_path=${dir}")
    endforeach()

    set(options "package_name=${ARG_PACKAGE},target_name=${name},frontend=${ARG_FRONTEND}")
    if(ARG_ADD_NAMESPACE)
        set(options "add_namespace=${ARG_ADD_NAMESPACE},${options}")
    endif()

    set(outputs)
    set(short_headers)
    foreach(proto ${ARG_PROTOS} ${ARG_IMPORTS})
        set(found)
        foreach(dir ${ARG_IMPORT_DIRS})
            if(NOT found AND EXISTS "${dir}/${proto}")
                set(found "${dir}/${proto}")
            endif()
        endforeach()
        if(NOT found)
            message(FATAL_ERROR
                "phaser_add_library(${name}): ${proto} is not in IMPORT_DIRS")
        endif()
        list(APPEND inputs "${found}")

        string(REGEX REPLACE "\\.(proto|msg)$" "" base "${proto}")
        set(short_base "${base}")
        if(proto MATCHES "\\.msg$")
            # phaser-protoc canonicalizes both msg/Foo.msg and paths below
            # a workspace to the single descriptor name pkg/msg/Foo.msg.
            get_filename_component(msg_dir "${found}" DIRECTORY)
            get_filename_component(pkg_dir "${msg_dir}" DIRECTORY)
            get_filename_component(pkg "${pkg_dir}" NAME)
            get_filename_component(stem "${base}" NAME)
            set(base "${pkg}/msg/${stem}")
        endif()
        list(APPEND outputs "${gen_dir}/${base}.phaser.cc" "${gen_dir}/${base}.phaser.h")
        if(proto IN_LIST ARG_PROTOS)
            set(short_header "${out_dir}/${short_base}.phaser.h")
            file(GENERATE OUTPUT "${short_header}"
                CONTENT "#pragma once\n#include \"${gen_include}/${base}.phaser.h\"\n")
            list(APPEND short_headers "${short_header}")
        endif()
    endforeach()

    # The protos are named by import path.  An absolute path could map to a
    # second name when one import directory contains another.
    add_custom_command(
        OUTPUT ${outputs}
        COMMAND ${ARG_PROTOC}
        ARGS --plugin=protoc-gen-phaser=${ARG_PLUGIN}
             --phaser_out=${options}:${out_dir}
             ${proto_paths}
             ${ARG_PROTOS} ${ARG_IMPORTS}
        DEPENDS ${inputs} ${tool_depends}
        WORKING_DIRECTORY "${out_dir}"
        COMMENT "Generating phaser code for ${name}"
        VERBATIM
    )

    # Runtime reflection, unlike standalone host generation, uses libprotobuf.
    if(NOT TARGET phaser_bank_protobuf)
        phaser_require_protobuf()
        get_target_property(phaser_dir phaser_runtime SOURCE_DIR)
        add_library(phaser_bank_protobuf STATIC
            "${phaser_dir}/phaser/runtime/phaser_bank_protobuf.cc")
        target_link_libraries(phaser_bank_protobuf PUBLIC phaser_runtime protobuf::libprotobuf)
    endif()
    add_library(${name} STATIC ${outputs} ${short_headers})
    target_include_directories(${name} PUBLIC "${out_dir}")
    target_link_libraries(${name} PUBLIC phaser_bank_protobuf)
    if(ARG_COMPILE_OPTIONS)
        target_compile_options(${name} PRIVATE ${ARG_COMPILE_OPTIONS})
    endif()
endfunction()
