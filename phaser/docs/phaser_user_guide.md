# Phaser User Guide

Phaser is a Google Protobuf compiler plugin that provides zero-copy protobuf messages
without the need for serialization.  This means that you can create and access protobuf
IDL messages directly in a memory buffer instead of creating objects from the heap
or from an arena.  Once created, messages may be transferred to another computer,
or sent over an IPC system without any further processing.

Protobuf's version compatibility is fully supported allowing you to use different
versions of messages interchangeably.  This allows you to store the binary messages
and later retrieve them with newer software, or to communicate with computers running
different software versions.

The native Phaser wire format is not the same as serialized protobuf or ROS1,
but Phaser supports both wire formats when interoperability is needed. Generated
backends can convert protobuf wire bytes directly to ROS1 and ROS1 directly to
protobuf without constructing an intermediate user-facing message.

Other features include:

1. Target IDL is proto3, but proto2 is also supported
2. Protobuf, ROS, and C frontends, plus Python and Rust clients
3. Native Phaser, protobuf, and ROS1 wire input/output
4. Direct protobuf-to-ROS and ROS-to-protobuf conversion
5. Fixed, caller-owned, and dynamically growing buffers
6. Allocation-free typed receive and fixed-buffer transcoding
7. Full zero-copy support for `google.protobuf.Any`
8. ROS fixed arrays, variant-like oneofs, and ROS1 intrinsic types
9. Hybrid field metadata, reflection, enums, and presence masks
10. Generated conversion to and from Arrow, and from Phaser or protobuf wire format to Avro and Parquet
11. Bazel integration and modern C++17 with Google Abseil

## How Phaser works
Phaser uses the standard Protocol Buffers compiler plugin protocol. By default,
`phaser-protoc` parses `.proto` files and sends descriptors to the Phaser plugin
to generate code. You can also use upstream `protoc` with the same plugin.
The C++ classes are the implementation. Python, C, and Rust are generated views
of the protobuf-style accessors. The ROS public-field frontend stays C++ only.

The default generated frontend looks like the regular C++ protobuf backend,
with a few enhancements and minor incompatibilities. The optional ROS frontend
instead exposes public field proxies while retaining the same native payload
and wire-conversion APIs.

However, while protobuf creates a tree of allocated objects holding the message data, Phaser's
message classes do not store the actual field values directly, but rather the values are
stored in a separate buffer, directly in the wire-format.  The `source` messages (the C++
classes that the programmer sees) merely store information about where the actual data
is stored in the `binary` message held in the buffer.

So, when you set a field using the `set_` function, the data is placed in the `binary`
buffer using information held in the `source` class.  This makes the source classes very
lightweight, containing just metadata about the binary message.

When you read a field from a source class, the data is read from the binary message. However,
this is not done directly since the binary message may be a different version from that
doing the reading (fields may have been added or changed). Reading therefore uses `field
metadata` stored inside the binary message. Dense field-number ranges use a direct-indexed
table, while fields outside that range use a sorted sparse table and binary search. This
allows the software to use newer or older versions of messages, one of the mainstays of
protobuf's popularity.

## What's wrong with serialization?
It all depends on what you doing with the messages and what the messages look like.  For small
workloads it is perfectly fine to use the protobuf serialization method as the time taken
to perform the conversion to and from wire-format is negligible.  However, in some performance
critical applications (like robots or AVs), messages tend to contain large sensor data streams
and the serialization time can dominate the CPU, sometimes using up to 60% of the time.  A few years
ago, Google reckoned that serialization took 30% of the CPU time in their data centers.

If you can avoid serialization, at least for the messages that matter (sensor data or other large
messages) you can save all that CPU and get much better usage out of your embedded system running
your robot.

Also, most of the time, inside a robot, you are not using different versions of software
and therefore, the version compatibility provided by serialization is not needed.  This is
especially true when you use shared memory for Interprocess Communication (IPC) where processes
can access the same physical memory directly.  Serializing it into shared memory, just to deserialize
it again in all the subscribers is just a waste of valuable compute cycles.

Another problem with serialization, or more accurately, deserialization is that unless you
are going to process all the messages you receive, you will be spending CPU cycles on
unnecessary work.  Many robotics applications don't process all of the messages they
receive over IPC and only take the most recent.  Any messages that are deserialized
and thrown away is wasted time.

## Zero-copy FTW
All programs that use protobuf operate in the same way: you create your messages in objects
allocated from the heap (or from an arena if you need it to go slightly faster), then you
serialize them into a buffer and send that buffer onward.  Creating your messages involves
calling setter functions to set the values.  Adding values to repeated fields involved pushing
them into a vector.  Creating message-valued fields involves allocating a new object and
setting its values.

This is all good, and serializing small messages is no biggie, but what if your message
contains a large repeated field of floating point numbers (think of a LIDAR scan) or a large
buffer (bytes field in protobuf parlance) containing an RGB camera image?  Your program will
spend a long time copying the values into place, then it will copy them again during your
serialization step.

With zero-copy, you have a facility that allows you to directly access the final location
for the data.  If you change your algorithm to take advantage of this direct access, you
can speed up the message creation by up to an order of magnitude.  So instead of
looping over a set of floating point values, adding each to a vector, you can get a pointer
to the start of the vector's memory and write directly to it.

Another common message pattern is a repeated field of messages.  In this case you create
a new object for each element, add it to the vector and fill it in.  With zero-copy
you can add a bunch of messages at once, performing only one allocation and then
fill all of them in.  A huge saving.

And, if your robotics nodes are processing only the most recent messages, or storing
messages in a history buffer, there is no time wasted in deserializing messages that
you won't use.

## Building a Phaser library
Phaser was designed to be used with Google's `bazel` build system.  It also uses the
`Abseil` library and, of course, `protobuf`.

The system is integrated into `bazel` by defining a `Starlark` extension file that
defines a rule to build a Phaser library.  The file `phaser_library.bzl` contains the
build rules.

To build a Phaser library, you first need a `proto_libary` target that lists the
source files and dependencies for the protobuf compiler.  You then define a
`phaser_library` that has a dependency on the proto library.  This is similar to how
you would build a regular `cc_proto_library` in Bazel.

For example, here's how you would build a `phaser_library` for a proto library
containing `Foo.proto`:

```
load("@phaser//phaser:phaser_library.bzl", "phaser_library")

proto_library(
    name = "foo_proto",
    srcs = [
        "Foo.proto",
    ],
)

phaser_library(
    name = "foo_phaser",
    add_namespace = "phaser",
    frontend = "protobuf",  # Default. "ros" and "c" select the other frontends.
    enable_active_message = False,
    deps = [":foo_proto"],
)
```

You can get the Phaser code from github by adding this to your WORKSPACE file, changing the
version numbers and hash as appropriate.

```
http_archive(
  name = "phaser",
  urls = ["https://github.com/dallison/phaser/archive/refs/tags/1.0.0.tar.gz"],
  strip_prefix = "phaser-1.0.0",
  sha256 = "086601a2915e4fdfce8d9ff1a6f765c460f582d739cb954c9a2f5bf4c0fa17f3"
)

```

The result will be a couple of files: `Foo.phaser.h` and `Foo.phaser.cc`.  The names of the message
classes will have the namespace `phaser` added to them to distinguish them from regular protobuf
messages (this is optional).  If `Foo.proto` is in the package `foo.bar`, the class names will be in the
namespace `::foo::bar::phaser`.

To run the plugin outside the build rules, use this command format:

```
$ phaser-protoc --plugin=protoc-gen-phaser=DIR/phaser \
    --phaser_out=frontend=protobuf,add_namespace=NS,package_name=PACKAGE,target_name=TARGET:OUTPUT_DIR \
    -I IPATH \
    FILE ...
```
You need to specify:

1. DIR: the directory containing the `phaser` plugin binary
2. NS: optionally the namespace to add
3. PACKAGE: the name of the package you want to build.  This is the root of the output directory
4. TARGET: the name of the target being built.
5. OUTPUT_DIR: the root of the output directory
6. IPATH: import path (use one -I for each)

`phaser-protoc --help` lists the plugin driver options. The driver reads
proto2, proto3 and [numbered ROS 1 messages](#numbered-ros-1-messages),
including imported schema sources. It does not bundle the
Google well-known schemas: supply their import root when needed. For example,
`phaser/options.proto` imports `google/protobuf/descriptor.proto`.
`--proto_path=PREFIX=DIR` maps a virtual import prefix to a directory.
`@FILE` reads one argument per line. `--phaser_opt=...` appends parameters to
each `--phaser_out`. Multiple plugins can share an output directory and use
insertion points. Every `--NAME_out` requires an external `protoc-gen-NAME`.

Only the generator descriptor API is selectable. Set Bazel's
`--//phaser:descriptor_backend=google` or CMake's
`-DPHASER_DESCRIPTOR_BACKEND=google` to build the plugin with `libprotobuf`.
The default `standalone` backend and the driver use Phaser's own descriptors.

The output will be placed in the path `OUTPUT_DIR/PACKAGE/TARGET`.

For example, if you build the test `phaser_test` using the following command (on a Mac with Apple Silicon):

```
$ bazel build --config=apple_silicon //phaser:phaser_test -c dbg
```

the `TestMessage` output files will be:

```
bazel-out/darwin_arm64-dbg/bin/phaser/testdata/test_message_phaser/phaser/testdata/TestMessage.phaser.h
bazel-out/darwin_arm64-dbg/bin/phaser/testdata/test_message_phaser/phaser/testdata/TestMessage.phaser.cc
```

There is also a symbolic link to the header file created in:

```
bazel-out/darwin_arm64-dbg/bin/phaser/testdata/TestMessage.phaser.h
```

To allow you to omit the longer path when including the header file.  For example, to include
`TestMessage.phaser.h` you use:

```c++
#include "phaser/testdata/TestMessage.phaser.h"
```

Just like you would in regular protobuf.

## Numbered ROS 1 messages

`phaser-protoc` recognizes ROS 1 `.msg` files by extension. For example,
`robot/msg/Reading.msg` defines the protobuf message `robot.Reading` and
the C++ type `robot::Reading`:

```
uint8 OK=1
int8 delta := 4        # signed byte on the ROS wire
uint16[3] samples := 2
string label := 1
float32[] values := 5
```

Every field, including fields in imported messages, needs a unique decimal
protobuf tag after `:=`. Use tags 1 through 536870911 except 19000–19999.
Keep tags stable when editing a schema. ROS serialization still follows
declaration order, **not** tag order. Uppercase constants use ordinary `=`
and do not consume tags. Comments and constants are retained in the ROS
definition; the `:=` annotations are excluded from the definition and MD5.

The parser produces proto3 descriptors. `byte`, `int8`, and `int16` use
`int32`; `char`, `uint8`, and `uint16` use `uint32`. `float32` and `float64`
become `float` and `double`. Bool, string, and 32- and 64-bit integers map
directly. `[]` and `[N]` both become repeated fields. The original type is
recorded in `phaser.ros_field.type` and a positive fixed extent in
`phaser.array_size`, so ROS wire conversion uses the original widths and
omits the count for fixed arrays.

`Reading` refers to a sibling in the same `msg/` directory. `other_pkg/Foo`
refers to `other_pkg/msg/Foo.msg`. `Header` means `std_msgs/Header`, which
also needs a numbered `.msg` with `uint32 seq`, `time stamp`, and
`string frame_id`. When generating the ROS public-field API for Header,
use `add_namespace` to avoid colliding with `::std_msgs::Header`; repeated
Header fields are not supported by that API. `time` and `duration` are
built-ins backed by `google/protobuf/timestamp.proto` and
`google/protobuf/duration.proto`.

### Command line

Run from the parent of `robot/`. Set `PHASER_ROOT` to the Phaser checkout
and `PROTOBUF_INCLUDE_DIR` to the directory containing `google/protobuf/descriptor.proto`.
These supply the implicit `phaser/options.proto` import and its dependency;
no upstream compiler is required.

```sh
mkdir -p out
phaser-protoc -I. -I"$PHASER_ROOT" -I"$PROTOBUF_INCLUDE_DIR" \
  --plugin=protoc-gen-phaser=/path/to/protoc-gen-phaser \
  --phaser_out=frontend=protobuf:out robot/msg/Reading.msg
```

This writes `out/robot/msg/Reading.phaser.h` and `.cc`. From inside `robot/`
you can instead pass `msg/Reading.msg` with `-I.`. Use `-Irobot=/path/to/pkg`
to explicitly name a package. Imported descriptors are resolved automatically;
list each file needing generated code as an input too, including any Timestamp
or Duration schemas. A `.proto` can import `"robot/msg/Reading.msg"` by its
canonical name when using this driver.

### Bazel and CMake

In `robot/BUILD.bazel`, group message sources with `ros_msg_library` and
pass that target to `phaser_library`. Input format and generated API are
independent. Choose `frontend = "ros"` for public field proxies or
`"protobuf"` for getters and setters. Both support both wire formats.

```starlark
load("@phaser//phaser:phaser_library.bzl", "phaser_library", "ros_msg_library")

ros_msg_library(
    name = "readings",
    srcs = ["msg/Reading.msg"],
)

phaser_library(
    name = "readings_phaser",
    deps = [":readings"],
    frontend = "ros",
)
```

List imported `ros_msg_library` targets in `ros_msg_library.deps`. For
`time` or `duration` add `@com_google_protobuf//:timestamp_proto` or
`@com_google_protobuf//:duration_proto` respectively. The ROS API also
needs ROS 1 headers via `cc_deps` for intrinsic types. Phaser options and
descriptor schemas are supplied automatically.

In CMake, after adding Phaser to the project, list numbered inputs in
`PROTOS` and dependencies needing generation in `IMPORTS`:

```cmake
phaser_add_library(readings_phaser
    PROTOS robot/msg/Reading.msg
    IMPORT_DIRS "${CMAKE_CURRENT_SOURCE_DIR}" "${PROTOBUF_INCLUDE_DIR}"
    FRONTEND ros)
```

CMake adds the Phaser checkout and, when available, the fetched protobuf
source root. With an installed protobuf package, supply its schema root in
`IMPORT_DIRS`. Use the default `phaser-protoc` driver for `.msg` inputs;
upstream `protoc` does not understand this syntax.

## Protobuf, ROS, and C frontends
`phaser_library` supports three generated interfaces over the same Phaser
payload layout:

- `frontend = "protobuf"` (the default) generates protobuf-style getters and
  setters.
- `frontend = "ros"` generates a struct with public field proxies.
- `frontend = "c"` generates a C API of opaque handles. `rust = True` builds a
  Rust crate on that API and selects this frontend when `frontend` is omitted.
- `python = True` builds a pybind11 module over the protobuf frontend.

Python, C, and Rust are described in [Python, C, and Rust](#python-c-and-rust).
The ROS frontend has no Python, C, or Rust API. `rust = True` cannot be
combined with an explicit protobuf or ROS frontend.

```python
phaser_library(
    name = "foo_protobuf_phaser",
    add_namespace = "protobuf_api",
    frontend = "protobuf",
    deps = [":foo_proto"],
)

phaser_library(
    name = "foo_ros_phaser",
    add_namespace = "ros_api",
    frontend = "ros",
    deps = [":foo_proto"],
)
```

When invoking the plugin directly, pass `frontend=ros` or `frontend=c` in
`--phaser_out`. `rust=true` is accepted only with `frontend=c`.
`phaser_library` fills that in when `rust = True` and `frontend` is omitted.
Unknown frontend values are rejected.

The frontend controls source-level syntax, not wire compatibility:

```c++
// frontend = "protobuf"
foo::bar::protobuf_api::Foo protobuf_message;
protobuf_message.set_count(10);
protobuf_message.set_name("camera");
protobuf_message.add_values(1.5);

// frontend = "ros"
foo::bar::ros_api::Foo ros_message;
ros_message.count = 10;
ros_message.name = "camera";
ros_message.values.push_back(1.5);
```

Both types use the same native Phaser payload format, though the ROS frontend
stores nested messages inline (see [Message fields](#message-fields)). A receiver
can attach the other frontend to the same bytes without conversion:

```c++
foo::bar::protobuf_api::Foo source;
source.set_count(10);

const auto* bytes = static_cast<const char*>(source.Data());
auto ros_view = foo::bar::ros_api::Foo::CreateReadonly(bytes, source.Size());
int count = ros_view.count;
```

Both frontends also generate the complete protobuf and ROS1 serialization and
wire-to-wire conversion APIs. You do not need the ROS frontend to produce or
consume ROS1 wire bytes.

## Python, C, and Rust
Python, C, and Rust expose the protobuf getter and setter API. They do not
expose the ROS public-field frontend, and they do not change the native
payload. A library that wants more than one of these clients declares a
separate `phaser_library` for each.

The mapping follows the generated C++ accessors:

- Singular scalars, strings, bytes, and enums: `name()`, `set_name()`,
  `has_name()`, and `clear_name()`. A field named `has_<name>` next to
  `<name>` uses `_phaser_has_<name>` for presence, same as C++.
- Repeated fields: `name(index)`, `set_name(index, value)`, `add_name(value)`,
  `name_size()`, `clear_name()`, `reserve_name()`, and `resize_name()`.
- Singular messages: `name()` and `mutable_name()`. Repeated messages return
  the element from `name(index)`, `mutable_name(index)`, and `add_name()`.
- Oneofs: `name_case()` returns a `<Name>Case` enum with a `k<Field>`
  enumerator per field, valued at the field number, and `<NAME>_NOT_SET`
  valued at `0`, as in protobuf. Setting one arm clears the other.
- Maps are repeated entry messages. A `map<string, int32> values` field is
  `add_values()`, then `set_key()` and `set_value()` on the entry.
- `google.protobuf.Any` fields are the shared `AnyMessage` type, with
  `type_url` and `value`. That is the runtime any, not a separate generated
  class you construct yourself.
- Strings are text. Bytes keep interior zero bytes.
- `ByteSizeLong` (`byte_size_long` in C and Rust) is the native buffer
  capacity, not the protobuf wire size. Do not compare it across messages as
  if it were a serialized length.

### Python
`python = True` builds a pybind11 module named `<name>_py` over the protobuf
frontend. The default frontend is already protobuf, so this is enough:

```python
phaser_library(
    name = "foo_phaser",
    python = True,
    deps = [":foo_proto"],
)
```

A `py_binary` or `py_test` that depends on `:foo_phaser_py` imports that
module. Classes use the generated C++ names (`Foo`, and `Foo_ValuesEntry` for
a nested map entry). Enums are pybind11 enums. The constructor takes
`initial_size` and defaults to 8192.

```python
import foo_phaser_py as phaser

msg = phaser.Foo()
msg.set_count(3)
msg.set_name("sensor")
assert msg.has_count()
msg.add_samples(1.5)

child = msg.mutable_child()
child.set_label("cam")
assert msg.child().label() == "cam"

msg.set_kind(phaser.Kind.CAMERA)
blob = msg.SerializeAsString()  # bytes
copy = phaser.Foo(1024)
assert copy.ParseFromString(blob)
print(copy.DebugString())
copy.Clear()
```

String fields are `str`. Bytes fields and serialized buffers are `bytes`.
Nested message objects keep the parent alive. `AnyMessage` has `type_url()`,
`set_type_url()`, `value()`, and `set_value()`; `value` is `bytes`. Enum
aliases that share a number register only the first declared name.
`python = True` with `frontend = "ros"` fails.

### C
`frontend = "c"` emits `Foo.phaser.c.h` next to the C++ header. Include the C
header. The C++ classes are still in the library; the C functions are the
supported surface.

```python
phaser_library(
    name = "foo_c",
    frontend = "c",
    deps = [":foo_proto"],
)
```

Symbols are `phaser_<package>_<Type>_<method>`. Dots in the package become
underscores. An empty package omits that piece. The added C++ namespace from
`add_namespace` is not part of the C name. For package `foo.bar`, `Foo` is
`phaser_foo_bar_Foo`. Enum constants are `phaser_foo_bar_Kind_CAMERA`. Nested
types use one level of containing name, matching the C++ class:
`phaser_foo_bar_Foo_ValuesEntry`.

```c
#include "foo/bar/Foo.phaser.c.h"

phaser_foo_bar_Foo* msg = phaser_foo_bar_Foo_new(8192);
phaser_foo_bar_Foo_set_count(msg, 3);
phaser_foo_bar_Foo_set_name(msg, (const uint8_t*)"sensor", 6);

PhaserBytes name = phaser_foo_bar_Foo_name(msg);
/* name.data has name.size bytes; free it with phaser_free. */
phaser_free(name.data);

phaser_foo_bar_Child* child = phaser_foo_bar_Foo_mutable_child(msg);
phaser_foo_bar_Child_set_label(child, (const uint8_t*)"cam", 3);
phaser_foo_bar_Child_free(child);

phaser_foo_bar_Foo_free(msg);
```

Each returned pointer owns a small heap handle. `_free` deletes that handle.
Freeing a handle from a field accessor does not free the parent. Free those
handles before the pointer from `_new`. `PhaserBytes` owns its `data`; free it
with `phaser_free`. A null `data` pointer is empty. Bool crosses the ABI as
`uint8_t`. Strings and bytes are a pointer plus a length, so interior zeros
survive. Enum arguments and results are `int32_t`.

`_native_payload` copies the native Phaser buffer (`Data()` and
`ByteSizeLong()`). Free it with `phaser_free`. `_parse_native_payload` copies
that buffer's fields into the message and returns 0, leaving the message
unchanged, when the bytes are not a Phaser payload. `_serialize_as_string` and
`_parse_from_string` are the protobuf transcoding.

`phaser_AnyMessage` is declared in `phaser/runtime/phaser_c.h`. Any fields
return that type. It has no `_new`; take it from `mutable_any` or `any`, then
`phaser_AnyMessage_free` the handle. The generated `google.protobuf.Any`
message, if your library includes that proto, is a separate C type named like
any other message.

### Rust
`rust = True` builds a crate named `<name>_rs` whose crate name is the target
name with non-alphanumeric characters replaced by `_`. When `frontend` is
omitted, this selects the C frontend:

```python
load("@rules_rust//rust:defs.bzl", "rust_binary")

phaser_library(
    name = "foo_phaser",
    rust = True,
    deps = [":foo_proto"],
)

rust_binary(
    name = "demo",
    srcs = ["demo.rs"],
    edition = "2021",
    deps = [":foo_phaser_rs"],
)
```

```rust
use foo_phaser::{Foo, Kind};

let mut msg = Foo::new(8192);
msg.set_count(3);
msg.set_name("sensor");
assert!(msg.has_count());
msg.add_samples(1.5);

{
    let mut child = msg.mutable_child();
    child.set_label("cam");
}
assert_eq!(msg.child().label(), "cam");

msg.set_kind(Kind::CAMERA);
let payload = msg.native_payload();
let mut copy = Foo::new(payload.len());
assert!(copy.parse_native_payload(&payload));
assert_eq!(copy.name(), "sensor");

let blob = msg.serialize_as_string();
assert!(copy.parse_from_string(&blob));
assert!(copy.debug_string().contains("cam"));
copy.clear();
```

`native_payload` is a copy of `Data()` / `ByteSizeLong()`: the native Phaser
buffer, with no protobuf transcoding. Offsets in that image are absolute, so
two messages with the same fields are not byte-identical. `parse_native_payload`
copies the fields into this message and leaves it unchanged when the bytes are
not a Phaser payload. The source buffer does not need to stay alive.
`serialize_as_string` and `parse_from_string` still speak protobuf.
`byte_size_long` is the native payload length.

`new` returns a `'static` message. Accessors that return a message tie that
handle's lifetime to the borrow of the parent, and `Drop` frees the handle.
End the child borrow before using the parent again. Strings are `String` on
the way out and `&str` on the way in. Bytes are `Vec<u8>` and `&[u8]`. Enums
are `struct Kind(pub i32)` with associated constants, so aliases and unknown
values both work. Rust keywords in method names get a trailing `_`.
`AnyMessage` is in the same crate: `set_type_url`, `type_url`, `set_value`,
and `value`.

Phaser's module registers `rules_rust` for this crate. A downstream Bazel
module that depends on Phaser picks that up through the module graph.

Set `enable_active_message = True` on `phaser_library`, or pass
`active_message=true` to the plugin, to add a public `active_message` member to
every generated message. This is application-side transient state; it is not
stored in the native payload or serialized to protobuf or ROS.

The member is a `phaser::ActiveMessage`, which holds a `std::any` on the heap
so that an empty one costs a pointer. It is assigned, tested, and reset like a
`std::any`, and converts to `std::any&` for `std::any_cast`:

```c++
msg.active_message = std::make_shared<Buffer>(bytes);
if (msg.active_message.has_value()) {
  auto& buffer = std::any_cast<std::shared_ptr<Buffer>&>(msg.active_message);
}
msg.active_message.reset();
```

Initializing a `std::any` from it stores the `ActiveMessage` itself; to copy
the value, write `std::any(static_cast<const std::any&>(msg.active_message))`.

### ROS field syntax
Scalar, enum, string, message, and repeated fields provide value-like syntax,
but remain handles into the message's `PayloadBuffer`:

```c++
Foo msg;
msg.count = 10;
int count = msg.count;

msg.name = "camera";
std::string_view name = msg.name;

msg.child->id = 7;              // materializes child when needed
msg.values.push_back(1);
msg.values[0] = 2;
for (int value : msg.values) { /* ... */ }
```

Assigning one field proxy to another copies the field value; it does not rebind
the destination proxy to the source message. Copying an owning generated ROS
message deep-copies its payload, while copying a read-only message handle keeps
a borrowed view of the caller-owned receive buffer. Iterators and string views
into a dynamic message can be invalidated by an operation that grows or compacts
its payload buffer, so reacquire them after mutation.

A string view into a message can still be passed to a string setter, `push_back`
or `insert` of the same message, which finds the string again if the buffer
moves. The exception is assigning it with `=` to a repeated string element
that has never held a string, or to an element of a fixed string array that
has not been changed yet: making the element can move the buffer before the
assignment, so use `Set(index, view)` there instead.

`CreateReadonly` messages support const field access and serialization. A
non-const proxy operation requires a mutable message.

Repeated strings index and iterate as `std::string_view`. Repeated and
fixed-array messages index and iterate as generated message handles returned by
value; `add_*` and `mutable_*` message accessors also return handles by value.
A handle to an element or a nested message borrows the message it came from:
it stays valid when that message's payload buffer grows, but not after the
message is destroyed. The collection `Get()` helpers materialize owning vectors and may allocate.

A repeated message whose fields are all singular scalars also has the bulk
`Add(n, f)` described under [Repeated fields](#repeated-fields):

```c++
msg.points.Add(count, [&](auto point, size_t i) {
  point.set_x(xs[i]);
  point.set_y(ys[i]);
});
```

### ROS1 intrinsic types
The ROS frontend recognizes three singular protobuf message declarations and
presents their fields as the corresponding ROS1 C++ types:

- `google.protobuf.Timestamp` as `ros::Time`
- `google.protobuf.Duration` as `ros::Duration`
- mutable `std_msgs.Header` access as `std_msgs::Header`
- read-only `std_msgs.Header` access as `phaser::RosHeaderView`

`std_msgs.Header` is expected to contain `uint32 seq`, a
`google.protobuf.Timestamp stamp`, and `string frame_id`. Generate it with a
non-empty `add_namespace` so the Phaser backend type does not collide with the
real ROS class.

Mutable proxies support values and mutable references, so existing mutation
functions can be called without adapters:

```c++
void Advance(ros::Time& stamp);
void UpdateHeader(std_msgs::Header& header);

Advance(msg.stamp);
UpdateHeader(msg.header);

const auto& received = msg;
phaser::RosHeaderView header = received.header.Get();
std::string_view frame = header.frame_id;
std_msgs::Header owned = header.ToOwned();  // May allocate.
```

`ros::Time`, `ros::Duration`, and mutable `std_msgs::Header` values are cached
source objects rather than in-buffer overlays. Mutable-reference changes are
automatically copied into the payload before native `Data()`/size access,
protobuf serialization, copying, and recursive parent synchronization. Avoid
accessing `runtime->pb` directly while such a mutable borrow may be dirty.
`RosHeaderView` instead reads the payload directly and does not allocate.

Pass the ROS libraries needed by generated headers through `cc_deps`:

```python
phaser_library(
    name = "messages_phaser",
    add_namespace = "phaser",
    frontend = "ros",
    deps = [":messages_proto"],
    cc_deps = [
        "@ros//:roscpp",
        "@ros//std_msgs",
    ],
)
```

Intrinsic fields are currently required to be singular and outside a `oneof`;
the generator rejects unsupported repeated or union forms rather than silently
emitting a non-ROS-compatible type.

### Fixed arrays
Fixed arrays use a repeated protobuf field plus the `phaser.array_size` option:

```proto
import "phaser/options.proto";

message Scan {
  repeated float ranges = 1 [(phaser.array_size) = 360];
  repeated string frame_names = 2 [(phaser.array_size) = 2];
}
```

The option is used as a fixed-array facade only by the ROS frontend. The field
has `size() == N`, indexing, front/back, and iteration, while its native payload
storage remains the same vector-backed representation as a repeated field.
During protobuf wire parsing, fewer than `N` elements are default-filled and
more than `N` elements are rejected. `array_size` must be positive and may only
annotate a non-map repeated field.

The proto target must depend on Phaser's options proto:

```python
proto_library(
    name = "scan_proto",
    srcs = ["Scan.proto"],
    deps = ["@phaser//phaser:options_proto"],
)
```

### Variant-like oneofs
In the ROS frontend, each `oneof` is a public variant-like proxy. Phaser
generates a named tag for every arm:

```proto
oneof command {
  int32 sequence = 3;
  string frame = 4;
  Child child = 5;
}
```

```c++
using Sequence = Foo::SequenceAlternative;
using Frame = Foo::FrameAlternative;
using ChildArm = Foo::ChildAlternative;

msg.command.emplace<Sequence>(12);
if (msg.command.holds_alternative<Sequence>()) {
  int sequence = msg.command.get<Sequence>();
}

msg.command.emplace<Frame>("map");       // clears the sequence arm
msg.command.emplace<ChildArm>().id = 9;  // returns the mutable child
msg.command.reset();
```

`index()` returns the zero-based arm index or `std::variant_npos`;
`case_number()` returns the active protobuf field number or zero. `get<Tag>()`
throws `std::bad_variant_access` for an inactive arm. Switching arms clears and
releases any string or message storage owned by the previous arm.

### ROS1 wire conversion
Every generated message supports conversion to ROS1 serialization and decoding
from ROS1 bytes into its native Phaser payload, regardless of whether its C++
frontend is protobuf-style or ROS-style:

```c++
size_t ROSSerializedSize() const;
absl::Status SerializeToROS(::phaser::ROSBuffer& output) const;
absl::Status SerializeToROSArray(void* output, size_t capacity) const;
absl::Status SerializeToROSString(std::string* output) const;
absl::Status DeserializeFromROS(::phaser::ROSReader& input);
absl::Status ParseFromROS(absl::Span<const char> input);

static absl::Status ProtobufToROS(
    std::string_view protobuf, ::phaser::ROSBuffer& output);
static absl::Status ProtobufWireToROS(
    std::string_view protobuf, ::phaser::ROSBuffer& output);
static absl::Status ROSReaderToProtobuf(
    ::phaser::ROSReader& ros, ::phaser::ProtoWriter& output);
static absl::Status ROSToProtobuf(
    absl::Span<const char> ros, ::phaser::ProtoBuffer& output);
static bool ROSToProtobufArray(
    absl::Span<const char> ros, void* output, size_t output_size);
static absl::Status PhaserToROS(
    absl::Span<const char> phaser, ::phaser::ROSBuffer& output);
static absl::Status ConvertToROS(
    absl::Span<const char> input, ::phaser::ROSBuffer& output);
```

`SerializeToROS` reads a live message. `ProtobufToROS` scans protobuf wire
fields directly and emits ROS bytes in schema order. `ROSToProtobuf` scans ROS
wire fields in schema order and writes protobuf tags directly; it uses counting
passes to determine nested-message and packed-field lengths without staging
encoded bytes or constructing a native message.
`ProtobufWireToROS` and `ROSReaderToProtobuf` are the lower-level scanners used
recursively by those public wrappers; most callers should use
`ProtobufToROS` and `ROSToProtobuf`.
`PhaserToROS` attaches a read-only message to a valid native Phaser payload for
the duration of the conversion. `ConvertToROS` calls
`InferMessageWireFormat` and selects either input path. Inference reads only
the first byte and, for a Phaser payload, its header. A Phaser payload starts
with a zero byte, which a non-empty protobuf message cannot. Any other input,
including empty input, is reported as `kProtobuf` and is validated when it is
parsed. Input that starts with a zero byte is `kPhaser` if its header is valid
and `kUnknown` otherwise; automatic conversion rejects `kUnknown`.

#### Direct protobuf wire to ROS1

The output buffer can own a growing allocation:

```c++
std::string protobuf_wire = ReceiveProtobuf();
::phaser::ROSBuffer ros_output;

absl::Status status =
    foo::bar::phaser::Foo::ProtobufToROS(protobuf_wire, ros_output);
if (status.ok()) {
  PublishROS(ros_output.data(), ros_output.size());
}
```

No protobuf or Phaser source message is constructed. On failure,
`ProtobufToROS` clears the output buffer.

#### Direct ROS1 wire to protobuf

Wrap caller-provided memory in a `ProtoBuffer` for an allocation-free output
path:

```c++
absl::Span<const char> ros_wire = ReceiveROS();
std::array<char, 64 * 1024> storage;
::phaser::ProtoBuffer protobuf_output(storage.data(), storage.size());

absl::Status status =
    foo::bar::phaser::Foo::ROSToProtobuf(ros_wire, protobuf_output);
if (status.ok()) {
  StoreProtobuf(storage.data(), protobuf_output.Size());
}
```

`ROSToProtobufArray` is a thin boolean wrapper for callers that manage the
output extent separately. It does not report the encoded byte count; use
`ROSToProtobuf` when the size or detailed error status is required.

#### Native Phaser or inferred input to ROS1

```c++
const auto* native_data = static_cast<const char*>(message.Data());
absl::Span<const char> native(native_data, message.Size());

::phaser::ROSBuffer ros_output;
absl::Status status =
    foo::bar::phaser::Foo::PhaserToROS(native, ros_output);

// input may instead be either protobuf wire bytes or a native Phaser payload.
status = foo::bar::phaser::Foo::ConvertToROS(input, ros_output);
```

#### ROS1 wire to a native Phaser payload

```c++
alignas(std::max_align_t) std::array<std::byte, 64 * 1024> payload;
auto message =
    foo::bar::phaser::Foo::CreateMutable(payload.data(), payload.size());

absl::Status status = message.ParseFromROS(ros_wire);
if (status.ok()) {
  Consume(message);
}
```

`ParseFromROS` clears the target message, decodes fields in schema order, and
requires the complete input span to be consumed. A default-constructed target
stores the result in its dynamically allocated native `PayloadBuffer`; a target
created with `CreateMutable` stores it in caller-provided payload memory.
`DeserializeFromROS` accepts an existing `ROSReader` and is used recursively for
inline nested messages. Malformed input returns an `absl::Status` and may leave
the target partially populated, so callers should discard or clear it after an
error.

`ROSBuffer` is declared in `phaser/runtime/ros_wireformat.h`. Its default
constructor owns a dynamically growing allocation; constructing it with a
pointer and size wraps fixed caller-owned output memory. Writes return an
`absl::Status`, including insufficient-capacity and malformed-protobuf errors.
`ROSReader` is a non-owning view over received bytes and bounds-checks every
primitive, string, array, and raw read against the remaining input. It validates
structure and truncation, but intentionally does not reject unknown enum values
or nonzero boolean byte representations.

The generated layout follows ROS1 serialization rules:

- signed/unsigned integer, floating-point, boolean, and enum values are written
  little-endian (`bool` is one byte and enums are `int32`);
- strings and bytes have a `uint32` byte-length prefix;
- variable repeated fields have a `uint32` element count;
- fields annotated with `phaser.array_size` are fixed arrays and omit the
  element count;
- nested messages are written inline in declaration order;
- `Timestamp`, `Duration`, and `Header` use the ROS1 time, duration, and header
  layouts described above.

ROS1 has no standard union encoding. Phaser uses a custom protobuf `oneof`
layout: a little-endian `uint32` containing the active protobuf field number is
written before the arm value, and zero represents an unset `oneof`. Decoding
rejects unknown discriminator values. This replaces the earlier
discriminator-free convention. A populated `google.protobuf.Any` is rejected
in either direction because its dynamic type has no static ROS1 layout.

Both frontends use the same native binary metadata and protobuf wire
serialization. A protobuf-style target and a ROS-style target generated from
the same schema can therefore exchange native Phaser buffers and protobuf wire
bytes.

The direct conversion backends preserve schema order, recursively convert
nested messages, and transform protobuf varints where ROS uses fixed-width
values. Packed fixed-width protobuf arrays whose byte layout already matches
ROS1 are copied in bulk rather than decoded element by element.

## Creating a message
In protobuf, you generally create messages on the local stack frame or from the heap. 
Submessages (fields whose type is a message) are allocated from the heap.

In Phaser, it's almost the same except you have to be aware of where the final
location for the data will reside.  It can be in a fixed size buffer allocated from
the heap or from an IPC system.  It can also be in a variable sized buffer allocated
from the heap.  The data stored in the buffer is referred to as the `binary` message.
The C++ class that represents the message is referred to as the `source` message and
can be on the local stack frame or anywhere you like.

When you build your Phaser messages, you have an option to add a C++ namespace
to the class name to distinguish it from a protobuf class of the same name.  This
allows you to intermix Phaser and protobuf messages.  Generally, this is a good
idea and I tend to choose the name "phaser" as the namespace.

### What exactly is a message?
In Phaser a message is a generated class derived from a C++ class of type `::phaser::Message`.  
This base class contains the following:

```c++
struct Message {
  Message() = default;
  Message(MessageRuntime *rt, ::phaser::BufferOffset start)
      : runtime(rt), absolute_binary_offset(start) {}
  virtual ~Message();

  virtual const MessageInfo *GetMessageInfo() const { return nullptr; }
  virtual std::string GetName() const { return "Message"; }
  virtual std::string GetFullName() const { return "phaser.Message"; }
  virtual void Clear() {}
  virtual void CopyFrom(const Message &src) {}

  MessageRuntime *runtime;
  ::phaser::BufferOffset absolute_binary_offset;
};
```

The derived message classes contain the actual fields of the message along
with accessor functions.  It is designed to be as close to protobuf as possible
to avoid having to learn new classes if you are familiar with protobuf.

The virtual functions are overridden by the derived classes.

The member `absolute_binary_offset` is the offset of the message into 
the `PayloadBuffer` (see below).

The member `runtime` is a pointer to the following struct:

```c++
// Each message points to one of these.  This is used when creating a message
// in the payload buffer so that we know where the metadata for each message is
// stored.  The metadata offset is held in the message header.
struct MessageRuntime {
  MessageRuntime(::phaser::PayloadBuffer *p, bool is_mutable = false);
  MessageRuntime(::phaser::PayloadBuffer *p, size_t size,
                 bool is_mutable = false);
  ::phaser::PayloadBuffer *pb;

  // The number of bytes of a readonly buffer that are trusted, or 0 for a
  // mutable buffer, whose size is the one inside the payload buffer.  We can't
  // rely on the size inside the payload buffer if we are looking at received
  // data (someone could set it to anything and we have no way to check it's
  // valid).
  size_t BufferSize() const;
  bool IsMutable() const;
};

```
The members of this are:

1. `pb`: a pointer to a `PayloadBuffer` object that holds the actual binary for the message data
2. `BufferSize()`: the size of the buffer if it was received.  A received buffer made without a
   size trusts the size inside it.

The `PayloadBuffer` (`phaser/runtime/payload_buffer.h`) is Phaser's own fork of the one
in my [C++ Toolbelt library](https://github.com/dallison/cpp_toolbelt), so that Phaser can
change its allocator and layout without affecting other toolbelt users.  It
provides a relocatable heap (malloc/free/realloc) inside a variable or fixed buffer.  It
holds the binary values for all fields in the message in a relocatable form.  Generally,
you won't have to concern yourself about the `PayloadBuffer`.

This diagram shows the general layout of a message. 

<div>
<img src="Phaser message layout.png">
</div>


The source message is located either on the stack frame or on the heap.  It refers to a MessageRuntime
struct through a pointer, and the runtime contains a pointer to a `PayloadBuffer` (where the actual message
contents are stored).  If the message is **mutable** a `MutableMessageRuntime` is used instead and that also
contains a map that contains information about the location of the message's `metadata` (where the fields
are located).

Only the runtime of a message made with `CreateDynamicMutable` is allocated from the heap.  The handles of
that message own it: a copy of the handle shares it, a move passes it on, and the last handle to go
deletes it and the buffer (`OwnsRuntime()` says whether a handle is one of them).  Any other handle
borrows its runtime, or holds a copy of it when the runtime is not one that can grow the buffer, so a
handle for part of a message, such as a nested message or a vector element, is valid only while the
message's own handle is.

The diagram shows fields that hold where they are, as the fields of a message written by hand do.
In a generated message, a field's offset and presence id in the binary message and its field number
are part of its C++ type (`::phaser::FieldSpec<offset, id, number>`).  Most fields then hold nothing:
they take no space in the source message and are at its start, so they find the message from their own
address.  A field that holds values of its own, such as a singular message field, which holds a handle
for the nested message, holds only its offset in the source message.

### Tuning the memory allocator
The memory for the actual message contents is allocated inside the `PayloadBuffer` using a memory allocator (think malloc and free in a restricted, relocatable area of memory).  There are two modes for this memory allocator:

1. Performance mode
2. Size mode

In performance mode (the default), two types of allocators are used depending on the size of the
block being allocated:

1. A small-block size-class allocator for requests up to 16, 32, 64 and 128 bytes.
2. A free-list allocator for all other block sizes

The small-block allocator is about twice as fast when allocating memory but does use more memory
in the buffer.  This is most appropriate when you want the maximum performance out of the
allocator but are not concerned about the size of the message.  If you are putting your
messages in shared memory or somewhere where the message size isn't a concern, you can gain
performance by using the small-block allocator.

However, if you are sending your messages over a network and want to keep them small,
the size mode might be more appropiate.  It should be noted, though, that if you are concerned
with message size, perhaps regular protobuf might be more suitable than Phaser

To choose which mode to use, you can pass a `::phaser::Tuning` argument to the message
constructor or creator.  The default is `::phaser::Tuning::kPerformance` and the other option
is `::phaser::Tuning::kSize`.

### Creating a message in a dynamic buffer.
The simplest way to create a Phaser message is the same as protobuf:

```c++
void Foo() {
  foo::bar::phaser::TestMessage msg;
  msg.set_x(1234);
  // ...
}
```

The above example creates a Phaser message of the type `TestMessage` on the local stack
frame.  The binary message will be held in a variable sized buffer allocated from the
heap.  The initial size of the buffer can be specified as an argument to the
constructor, but is optional with a default of 8192 bytes (if 8K is big enough, or twice the
required binary size if not) but will expand as necessary.


To get access to the buffer you can use the `Data()` and `ByteSizeLong()` functions, for
example:

```c++
void Foo() {
  foo::bar::phaser::TestMessage msg(4096);
  msg.set_x(1234);
  // ...
  SendMessage(msg.Data(), msg.ByteSizeLong());
}
```

You can also tell it which buffer mode to use using a second parameter.  For example, to tune
for size with a 4K buffer:

```c++
void Foo() {
  foo::bar::phaser::TestMessage msg(4096, ::phaser::Tuning::kSize);
  msg.set_x(1234);
  // ...
}
```

The default constructor starts with an 8K buffer. The equivalent
`CreateDynamicMutable` factory takes an explicit initial buffer size:

```c++
void Foo() {
  auto msg = foo::bar::phaser::TestMessage::CreateDynamicMutable(4096);
  msg.set_x(1234);
  // ...
}
```
Tuning is also provided here too.

### Creating a message in a provided buffer.
If you are using an IPC system that provides shared memory buffers (like [Subspace](https://github.com/dallison/subspace)) you will want to create your message directly in the shared memory.  To do this, use the
static function `CreateMutable`, as follows:

```c++
void Foo(char* buffer, size_t size) {
  auto msg = foo::bar::phaser::TestMessage::CreateMutable(buffer, size);
  msg.set_x(1234);
  // ...
}
```

You can choose the buffer mode by providing a tuning parameter:

```c++
void Foo(char* buffer, size_t size) {
  auto msg = foo::bar::phaser::TestMessage::CreateMutable(buffer, size, ::phaser::Tuning::kSize);
  msg.set_x(1234);
  // ...
}
```

As before, the `Data()` and `ByteSizeLong()` functions are available to get the buffer (although you
probably already know the buffer's address).

If the buffer is fixed size and you attempt to write beyond the end of the buffer, the
program will abort to prevent memory overwrites.

It is also possible to provide a resize function to allow an IPC buffer to be resized
but this is outside of the scope of this discussion at this time as it depends a lot
on the abilities of the IPC system.

### Message received from elsewhere
The whole purpose of sending messages is to receive them in another location.  When you receive
a message you will generally get it in a read-only buffer.  To gain access to the received message
call the function `CreateReadonly`:

```c++
void Receive(const char* buffer, size_t buffer_size) {
  auto msg =
      foo::bar::phaser::TestMessage::CreateReadonly(buffer, buffer_size);
  int x = msg.x();
  // ...
}
```

The runtime access to fields in the message validates that nothing can go outside
of the buffer you pass to `CreateReadonly`.

Caller-buffer `CreateMutable`, typed scalar/string/nested/repeated/oneof
mutation, typed `Any::MutableAny<T>()`, native `CreateReadonly`, typed traversal,
protobuf `SerializeToArray`, and fixed-buffer ROS serialization do not use the
system heap. Runtime control data and exact generated type names are stored in
the `PayloadBuffer`; generated roots reserve capacity for all statically
reachable message types, and typed `Any` growth uses that same allocator.
Successful protobuf and ROS deserialization into a fixed mutable message also
use only the payload allocator. This includes protobuf `Any` values whose type
is registered in the Phaser bank. `ProtobufToROS` is allocation-free when passed
a sufficiently large fixed `ROSBuffer`; generated field scanners read protobuf
wire values directly and emit fields in ROS schema order without constructing an
intermediate protobuf or Phaser message. `ROSToProtobuf` provides the symmetric
guarantee with a caller-provided `ProtoBuffer`. ROS Header deserialization also
writes `frame_id` directly into payload storage from the wire view, avoiding an
owning `std_msgs::Header` string allocation.
Returned handles and `std::string_view` values borrow the receive buffer; the
caller must keep that buffer alive and unchanged. Dynamic message ownership,
reflection, debug output, unknown-type error construction, and APIs returning
`std::string` or other owning containers are not covered by this contract.
Mutable ROS Headers use the payload-backed `header.Mutable()` view; convert with
`ToOwned()` only when an owning `std_msgs::Header` is required.


## Setting and getting fields
Creating a message usually involves setting the values in its fields, and using one
will generally involve reading them.  The C++ class for a message is generated with 
setter and getter functions for each field, just like protobuf. 

## Primitive fields
For primitive fields, like an `int32` field, the following functions are generated:

```c++
  int32_t x() const;
  bool has_x() const;
  void clear_x();
  void set_x(int32_t value);
```

For a field that holds a message, different functions are generated.  For example,
if a field holds a message type `InnerMessage`, the following function exist:

```c++
  void clear_m();
  const InnerMessage& m() const;
  bool has_m() const ;
  InnerMessage* mutable_m();
```

String (and bytes) fields are similar except there is a special `allocate_`
function that allows you to allocate space in the binary message and obtain
its address.  This is to provide a way to get access to the underlying
buffer directly and can be used to speed everything up.  For example,
for a string field called `s` we have the following functions:

```c++
  std::string_view s() const;
  bool has_s() const;
  void clear_s();
  template <typename Str>
  void set_s(Str value);
  absl::Span<char> allocate_s(size_t len);
```

### Repeated fields
Repeated fields are implemented as
contiguous vectors.  In addition to the regular protobuf accessors, additional
functions are generated to take advantage of the fact that you have access to
the final location of the data.  For a repeated int32 field (called `vi32`), we have the
following functions:

```c++
  int32_t vi32(size_t index) const;
  size_t vi32_size() const;
  void clear_vi32();
  void reserve_vi32(size_t num);
  void resize_vi32(size_t num);
  void add_vi32(int32_t value);
  void set_vi32(size_t index, int32_t value);
  absl::Span<int32_t> vi32_as_mutable_span();
  absl::Span<const int32_t> vi32_as_span() const;
  const ::phaser::PrimitiveVectorField<int32_t, false, false, true>& vi32() const;
```

Some of these are the same as protobuf but others, like `resize_vi32`, `reserve_vi32`
and the `as_span` functions are specific to Phaser and allow you to access the
underlying binary buffer.

The `PrimitiveVectorField` class is similar to protobuf's `RepeatedField` class and will
be discussed in a later section.

Repeated string fields are pretty obvious:

```c++
  std::string_view vstr(size_t index) const;
  size_t vstr_size() const;
  void clear_vstr();
  void reserve_vstr(size_t num);
  void resize_vstr(size_t num);
  template <typename Str>
  void add_vstr(Str value);
  template <typename Str>
  void set_vstr(size_t index, Str value);
  const ::phaser::StringVectorField& vstr() const;
```

Repeated message fields are also as expected.  For a repeated `InnerMessage`
field:

```c++
  size_t vm_size() const;
  void clear_vm();
  InnerMessage vm(size_t index) const;
  InnerMessage mutable_vm(size_t index);
  InnerMessage add_vm();
  const ::phaser::MessageVectorField<InnerMessage>& vm() const;
  void reserve_vm(size_t num);
  void resize_vm(size_t num);
  std::vector<InnerMessage> allocate_vm(size_t n);
```

The `resize` and `reserve` functions operate similarly to `std::vector`.  The
`allocate` function allocates `n` messages in a block and returns lightweight
message handles by value. The handles borrow the message, so they remain valid
if the payload buffer relocates but not after the message is destroyed. This is
a performance enhancement
for a common protobuf message-building pattern.

When every field of the element type is a singular scalar (a number, `bool` or
enum, not in a `oneof`), there is also a bulk form of `add`:

```c++
  template <typename F>
  void add_vm(size_t n, F&& f);
```

It appends `n` elements and calls `f(writer, i)` for the `i`th of them.  The
writer is an `InnerMessage::PhaserWriter`, which has a `set_` function for
each field and writes straight into the element at the field's compiled
offset, without a handle:

```c++
points.add_vm(count, [&](auto point, size_t i) {
  point.set_x(xs[i]);
  point.set_y(ys[i]);
});
```

The fields are set and marked present just as their setters would.  The writer
is valid only during the call, and `f` must not change the message: an element
may be built in a local copy and stored when `f` returns, and the vector's size
includes the new elements only once all `n` are added.  This makes building a large vector of small messages about
as fast as filling a `std::vector` of structs.

### Oneof fields
A `oneof` field is a discriminated union that holds only one of a number of
fields at any time (or none of them I guess).  For example, to define
a `oneof` inside a message, you do this:

```pb
message Foo {
  int32 x = 1;
  oneof request {
    InitRequest init = 2;
    TermRequest term = 3;
  }
}
```

This defines a union called `request` that can have either `init` or `term`, both
of which are message types.  Like protobuf, Phaser generates each of the fields
exactly as if they are outside of the `oneof`, and also provides a function to
determine the discriminator:

```c++
  RequestCase request_case() const;
```

The `_case` function returns a `RequestCase` enum: `kInit` and `kTerm` have
the field numbers as values, and `REQUEST_NOT_SET` is 0 when no field is
present, as in protobuf.


### Any fields
The `proto3` Protocol Buffers IDL variant provides a type called `google.protobuf.Any` that
can be used to hold any message type.  This is kind of like a `void*` in C with a string
that tells you what type it is.  Take a gander at [this](https://protobuf.dev/programming-guides/proto3/#any) for
details on how it works.

Phaser supports the `google.protobuf.Any` type slightly differently from the
way regular protobuf does.  Since Phaser is zero-copy, the `value` field of the
`google.protobuf.Any` message doesn't contain a serialized message, but rather contains
an actual binary message.  You don't need to call the `PackFrom` and `UnpackTo` functions
to access it, but instead you have direct access to it.  `PackFrom` and `UnpackTo` are
provided but result in copies of the message being made, rather than serializing and
deserializing the message.

The facilities provided for `Any` support are:

```c++
  template <typename T> bool PackFrom(const T &msg);
  template <typename T> absl::Status PackFromOrStatus(const T &msg);
  template <typename T> bool UnpackTo(T *msg) const;
  template <typename T> absl::Status UnpackToOrStatus(T *msg) const;
  template <typename T> bool Is() const;
  template <typename T> const T As() const;
  template <typename T> T MutableAny();
```

The `...OrStatus` functions are provided to allow you to get more information than
a simple `bool` can provide if things go wrong.  

#### Incompatibilty with protobuf
There is a slight (and annoying) incompatibilty with protobuf in the Phaser's implementation
of Any.  In protobuf, the type of an Any field is `google::protobuf::Any`, that is a regular
protobuf generated message with some extra functions added to it.  In Phaser, there is
a special message type called `::phaser::AnyMessage` that provides the equivalent
functionality.  This is necessary to avoid a runtime dependency on the `google.protobuf.Any`
type.

The outcome of this is that if you explicitly refer to `google::protobuf::Any` in your code
you will get compilation errors.  If you use `auto`, it will all be OK.


#### Packing and unpacking Any
You should use the `Is` template function to check what type is in the `value` field.

`PackFrom` performs a copy of the input message into the `value` field of the `Any` field, and 
sets the `type_url` field to the message type.  The type URL always has the prefix `type.googleapis.com/`.

`UnpackTo` also performs a copy of the message into its argument.

#### Direct access
Since there is no serialization in Phaser, you can get direct access to the message stored
in the `value` field.  The `As` template gives you a const message that can be accessed
directly.  It does not check that the message is of the given type, so make sure to call
`Is` before.

The `MutableAny` function creates a mutable message of type `T` in the `value` field and sets
the `type_url`.  You can then create the message as you would do normally.

For a native read-only message, `Is<T>()`, `As<T>()`, serialized-size
calculation, and caller-buffer protobuf serialization construct the concrete
embedded handle on the stack and do not allocate. `UnpackTo`, mutation,
reflection, and debug helpers remain copying or owning operations.

## Serialization and deserialization
Phaser's native format does not require serialization. To interoperate with
protobuf, generated messages provide these protobuf transcoding functions:

```c++
  size_t SerializedSize() const;
  bool SerializeToArray(char* array, size_t size) const;
  bool ParseFromArray(const char* array, size_t size);
  bool SerializeToString(std::string* str) const;
  std::string SerializeAsString() const;
  bool ParseFromString(const std::string& str);

```
The `ByteSizeLong` and `ByteSize` functions do not return the length of the serialized
data in Phaser but instead return the length of the zero-copy data.  In you want the length
of the serialized data, use `SerializedSize` (this is a badly named function in protobuf as it
doesn't say what it is measuring).

If you familiar with protobuf, you will recognize these and similar to those
provided by the regular protobuf messages.  Protobuf provides others (like
`ZeroCopyStream`) but those aren't provided by Phaser.

## Cloning and copying
Like protobuf, Phaser provides a `CopyFrom` method to copy messages.

Copying or assigning a message of the protobuf frontend copies the handle, not
the contents: afterwards both refer to the same message.  Use `CopyFrom` to copy
the contents into another message.

## Arrow

Every generated message can be copied to and from an [Arrow C Data Interface](https://arrow.apache.org/docs/format/CDataInterface.html)
batch. Phaser does not link libarrow. The result is an `ArrowSchema` and an
`ArrowArray` that an Arrow consumer can import. A whole native payload cannot
be shared with Arrow without copying: Phaser stores one row's fields together,
and Arrow stores one column's values together. The generated code copies the
values.

```c++
std::vector<foo::bar::phaser::TestMessage> batch = {unset, set};
ArrowSchema schema{};
ArrowArray array{};
absl::Status status =
    foo::bar::phaser::TestMessage::ToArrow(batch, &schema, &array);

std::vector<foo::bar::phaser::TestMessage> out;
status = foo::bar::phaser::TestMessage::FromArrow(&schema, &array, &out);

if (schema.release != nullptr) schema.release(&schema);
if (array.release != nullptr) array.release(&array);
```

One message has the same operations as instance and static methods:
`msg.ToArrow(&schema, &array)` writes a one-row batch. You own the top-level
`ArrowSchema` and `ArrowArray` objects. `release` frees the buffers and child
arrays stored inside them, not those two objects.

`ToArrow` walks the batch, builds the schema, then writes one Arrow row per
message. An unset proto3 field becomes an Arrow null. A field set to zero stays
present, so presence survives the round trip. The column layout follows the
`.proto` field order:

| Protobuf field | Arrow column |
| --- | --- |
| Singular number, bool, string, or bytes | Nullable primitive, utf8, or binary |
| Enum | Nullable int32 |
| Singular message | Nullable struct |
| `repeated` field | Non-null list; an absent field is an empty list |
| ROS fixed array (`phaser.array_size`) | Non-null fixed-size list |
| `map` | Non-null map; the key is not nullable |
| `oneof` | Non-null struct of nullable arms |
| `google.protobuf.Any` | Nullable struct of `type_url` and a dense union |

A nested message is the struct produced by that message's own schema. On the
ROS frontend, `google.protobuf.Timestamp` and `google.protobuf.Duration` are
structs of `seconds` (int64) and `nanos` (int32). `std_msgs.Header` is `seq`,
that timestamp struct, and `frame_id`.

### AppendArrowSchema

`ToArrow` builds the schema by calling the generated function:

```c++
static absl::Status AppendArrowSchema(
    ::phaser::arrow::SchemaBuilder& builder,
    std::string_view name,
    bool nullable,
    const ::phaser::arrow::TypeSet& types);
```

`AppendArrowSchema` adds this message as one struct field named `name`. A
message field calls the nested message's `AppendArrowSchema`, so the Arrow tree
matches the protobuf tree. Call it yourself only when you are assembling a
schema that contains the message as a field. `ToArrow` is the call that writes
values.

`types` is the set of concrete message types found inside `Any` fields. `ToArrow`
fills it before building the schema. A message with no `Any` ignores it. The
`Any` value is a dense union: child 0 is a null arm named `none`, and each
following child is one concrete type, in the order that type first appeared in
the batch. The child's name is the protobuf full name. An unknown `type_url` is
an error. Because the union's children depend on the batch, two batches of the
same message can have different `Any` schemas.

A message that contains itself cannot be represented as an Arrow tree.
`AppendArrowSchema` returns an unimplemented error for that type. There is no
conversion from Arrow to ROS or from Arrow to protobuf; convert the Phaser
message with the wire APIs after `FromArrow`.

An `Any` payload whose type is known only by name is handled by the Arrow
plugin. `CallArrowPlugin` looks up the operation by name and runs it for that
message. The built-in names are `"append-schema"`, `"collect-types"`,
`"write"`, and `"read"`. `ToArrow` and `FromArrow` call them. Application code
normally uses those methods. Another plugin can register more operation names
with `RegisterArrowPlugin`. The same column layout is what
[Avro and Parquet](#avro-and-parquet) write.

```cpp
struct ArrowMessageArgs { /* runtime, offset, and the fields that operation uses */ };
absl::Status RegisterArrowPlugin(absl::Span<const ArrowPluginOp> operations);
absl::Status CallArrowPlugin(std::string_view operation,
                             std::string_view full_name,
                             const ArrowMessageArgs& args);
```

## Avro and Parquet

A generated message can be written as an [Avro](https://avro.apache.org/docs/1.11.1/specification/)
object container or an uncompressed [Parquet](https://parquet.apache.org/docs/file-format/)
file. Phaser does not link libavro or libparquet. Both writers copy through the
Arrow batch above, so an unset proto3 field is null and a field set to zero
stays present. There is no conversion back from Avro or Parquet.

### From a Phaser message

`ToAvro` and `ToParquet` write one file. The instance methods write the one
message they are called on. The static methods write every message in the span
as one record each. An empty span writes a header and no records.

```c++
std::string avro;
absl::Status status = message.ToAvro(&avro);
status = foo::bar::phaser::TestMessage::ToAvro(batch, &avro);

std::string parquet;
status = message.ToParquet(&parquet);
status = foo::bar::phaser::TestMessage::ToParquet(batch, &parquet);
```

A null output string is an error, and a failed write clears the string. A
message that contains itself fails with the same unimplemented error as
`ToArrow`.

### From protobuf or a native payload

`ProtobufToAvro` and `ProtobufToParquet` parse protobuf wire bytes, then write
the file. `PhaserToAvro` and `PhaserToParquet` read a native payload, the same
bytes `Data()` and `Size()` describe. Each has a one-message form and a span
form. The span form writes one multi-record file. Parsing stops at the first
input that is not a valid message of this type.

```c++
status = foo::bar::phaser::TestMessage::ProtobufToAvro(protobuf_bytes, &avro);
status = foo::bar::phaser::TestMessage::PhaserToAvro(phaser_bytes, &avro);

std::vector<std::string_view> protobuf_batch = {one, two};
status = foo::bar::phaser::TestMessage::ProtobufToParquet(protobuf_batch, &parquet);

std::vector<absl::Span<const char>> payloads = {first, second};
status = foo::bar::phaser::TestMessage::PhaserToParquet(payloads, &parquet);
```

An empty protobuf message is a valid empty record. An empty native Phaser
payload is an error, including one empty span inside a batch. Pass
`absl::Span<const char>()` when the one-message native overload would otherwise
be ambiguous with the batch overload.

The same four conversions are available through the bank when the caller has
the protobuf full name and not the C++ type. Each bank function takes one
message. `PhaserBankConvert` selects the pair by format name:

```c++
status = ::phaser::PhaserBankConvert(
    "foo.bar.TestMessage", "protobuf", protobuf_bytes, "avro", &avro);
status = ::phaser::PhaserBankConvert(
    "foo.bar.TestMessage", "phaser", phaser_bytes, "parquet", &parquet);
```

`"protobuf"` and `"phaser"` are the inputs. `"avro"` and `"parquet"` are the
outputs. ROS bytes are not an input for either format.

If you already have an Arrow batch, `::phaser::avro::WriteFile` and
`::phaser::parquet::WriteFile` write that schema and array.
`::phaser::avro::WriteMessages` and `::phaser::parquet::WriteMessages` build
the batch from a span of messages and then write it. The generated methods
call `WriteMessages`.

### File layout

Avro output is an object container: the `Obj\x01` magic, metadata containing
`avro.schema` and `avro.codec` set to `null`, a 16-byte sync marker, and one
data block. The schema is a record whose name comes from the protobuf full
name. Nullable fields are a union of `null` and the value, with `null` first
and `null` as the default.

Parquet output starts and ends with `PAR1`. It has one uncompressed row group,
PLAIN values, and data page v1. Definition and repetition levels use the
RLE/bit-pack hybrid. The file metadata's `created_by` is `phaser`. Lists use
the LIST logical type and maps use the MAP logical type.

The Arrow columns map as follows:

| Arrow column | Avro | Parquet |
| --- | --- | --- |
| int32, including enums | int | INT32 |
| uint32 | long | INT32 with UINT_32 |
| int64 | long | INT64 |
| uint64 | 8-byte little-endian fixed | INT64 with UINT_64 |
| float, double, bool | float, double, boolean | FLOAT, DOUBLE, BOOLEAN |
| utf8, binary | string, bytes | BYTE_ARRAY, utf8 marked UTF8 |
| list and fixed-size list | array | LIST |
| map with a string key | map | MAP |
| map with another key | array of key/value records | MAP |
| struct and oneof | record | group of fields |
| `Any` value union | union, null arm first | required `type_id` plus optional arms |

## The Phaser Bank
A significant feature that is missing from protobuf implementations (that I
am aware of anyway) is the ability to do things with messages given only their
message type name.  Most people end up creating a database of type name versus
message descriptor and use reflection to handle this. The bank also converts
protobuf wire bytes, ROS1 bytes, and native Phaser payloads by message name,
and looks up an `Any` payload's generated Arrow functions. It also writes one
protobuf or Phaser payload as Avro or Parquet.

Phaser has a built-in feature called the `Phaser Bank`, which, as its name suggest
is a bank of Phaser messages, indexed by message name.  This allows you to manipulate
Phaser messages if you just know the message name and nothing else.  The ultimate in
type-erasure.

The functions provided by the the `PhaserBank` are all free functions in the `::phaser`
namespace and are:

```c++
absl::StatusOr<BankInfo *> GetPhaserBankInfo(std::string message_type);

void PhaserBankRegisterMessage(const std::string &name, const BankInfo &info);

absl::Status PhaserStreamTo(const std::string &message_type, const Message &msg,
                            std::ostream &os, int indent);
absl::StatusOr<std::string>
PhaserBankDebugString(const std::string &message_type, const Message &msg);

absl::Status PhaserBankSerializeToBuffer(const std::string &message_type,
                                         const Message &msg,
                                         ProtoBuffer &buffer);
absl::Status PhaserBankDeserializeFromBuffer(const std::string &message_type,
                                             Message &msg, ProtoBuffer &buffer);
absl::StatusOr<size_t> PhaserBankSerializedSize(const std::string &message_type,
                                                const Message &msg);

absl::StatusOr<Message *>
PhaserBankAllocateAtOffset(const std::string &message_type,
                           ::phaser::MessageRuntime *runtime,
                           ::phaser::BufferOffset offset);

template <typename T>
absl::StatusOr<std::pair<T *, ::phaser::BufferOffset>>
PhaserBankAllocate(const std::string &message_type,
                   ::phaser::MessageRuntime *runtime);

template <>
absl::StatusOr<std::pair<Message *, ::phaser::BufferOffset>>
PhaserBankAllocate(const std::string &message_type,
                   ::phaser::MessageRuntime *runtime);              

absl::Status PhaserBankClear(const std::string &message_type, Message &msg);

absl::Status PhaserBankCopy(const std::string &message_type, const Message &src,
                            Message &dst);

absl::StatusOr<const Message *>
PhaserBankMakeExisting(const std::string &message_type,
                       ::phaser::MessageRuntime *runtime,
                       const void *data);

absl::StatusOr<size_t> PhaserBankBinarySize(const std::string &message_type);

absl::StatusOr<const MessageInfo *>
PhaserBankMessageInfo(const std::string &message_type);

absl::StatusOr<bool> PhaserBankHasField(const std::string &message_type,
                                        const Message &msg, int number);

template <typename Field>
absl::StatusOr<Field *>
PhaserBankGetFieldByName(const std::string &message_type, Message &msg,
                         const std::string &name);

template <typename Field>
absl::StatusOr<Field *>
PhaserBankGetFieldByNumber(const std::string &message_type, Message &msg,
                           int number);

absl::StatusOr<const google::protobuf::Descriptor *>
    PhaserBankProtobufDescriptor(std::string_view full_name);

enum class BankConversionDirection { kForward, kReverse, kBoth };
absl::Status PhaserBankRegisterConversionPlugin(
    const BankConversionPlugin &plugin);
absl::Status PhaserBankConvert(std::string_view full_name,
                               std::string_view from,
                               absl::Span<const char> bytes, std::string_view to,
                               std::string *out, const void *options = nullptr);
```

All the functions take the message type name and return an Abseil Status or
StatusOr.

For this to work, the Phaser message library for the message must be linked
into the executable as the PhaserBank is built by static initializers.

### Getting the information for a message given its name
The `GetPhaserBankInfo` function looks up the information for a message.  This gives
access to the `BankInfo` object for the message.  The `BankInfo` is like this:

```c++
struct BankInfo {
  void (*stream_to)(const Message &msg, std::ostream &os, int indent);
  absl::Status (*serialize_to_buffer)(const Message &msg, ProtoBuffer &buffer);
  absl::Status (*deserialize_from_buffer)(Message &msg, ProtoBuffer &buffer);
  size_t (*serialized_size)(const Message &msg);
  Message *(*allocate_at_offset)(
      ::phaser::MessageRuntime *runtime,
      ::phaser::BufferOffset offset);
  std::pair<Message *, ::phaser::BufferOffset> (*allocate)(
      ::phaser::MessageRuntime *runtime);
  void (*clear)(Message &msg);
  absl::Status (*copy)(const Message &src, Message &dst);
  const Message *(*make_existing)(
      ::phaser::MessageRuntime *runtime, const void *data);
  size_t (*binary_size)();
  const MessageInfo *(*message_info)();
  bool (*has_field)(const Message &msg, int number);
  void *(*get_field_by_name)(Message &msg, const std::string &name);
  void *(*get_field_by_number)(Message &msg, int number);
  absl::Status (*protobuf_to_ros)(std::string_view bytes, ROSBuffer &output);
  absl::Status (*phaser_to_ros)(absl::Span<const char> bytes,
                                ROSBuffer &output);
  std::string_view (*ros_data_type)();
  std::string (*ros_md5)();
  std::string_view (*ros_definition)();
  absl::Status (*ros_to_protobuf)(absl::Span<const char> bytes,
                                  ProtoBuffer &output);
  absl::Status (*phaser_to_protobuf)(absl::Span<const char> bytes,
                                     ProtoBuffer &output);
  std::string_view (*protobuf_full_name)();
  std::string_view (*protobuf_name)();
};
```

The function pointers are populated for each of the messages generated by Phaser and as
long as the message library is linked in, it will be available.

You can also use the `PhaserBankMessageInfo` function to get reflection data for the message.  I'll
describe this in the section on message reflection.

### Protobuf transcoding
You can serialize and deserialize Phaser messages to and from protobuf wireformat using the 
`PhaserBankSerializeToBuffer`, `PhaserBankDeserializeFromBuffer` and `PhaserBankSerializedSize`
functions.  The serialization and deserialization use a class called `::phaser::ProtoBuffer`
to hold the binary data.  This is defined in the file `phaser/runtime/wireformat.h` and provides
a dynamically (or statically) sized byte buffer.  It's pretty easy to follow.

### Protobuf and ROS conversion
These are the type-erased forms of the generated wire conversions. The message
full name is the bank key, the same string as `Descriptor::full_name()`. A
missing conversion function returns an error rather than crashing.

`PhaserBankConvert` from `"protobuf"` or `"phaser"` to `"ros"` writes ROS1
bytes. Both take the message full name and the input bytes.

`CallMessageProperty` looks up a named property of a message. The built-in
names are `"ros-datatype"`, `"ros-md5"`, `"ros-definition"`,
`"protobuf-full-name"`, and `"protobuf-name"`. The ROS properties are present
when the message was compiled with ROS metadata. Otherwise they return an
error. `"protobuf-full-name"` is the same string as `Descriptor::full_name()`
and the key used to register the message. `"protobuf-name"` is only the
unqualified message name, such as `Inner`. Another plugin can register more
property names with `RegisterMessagePropertyPlugin`.

`PhaserBankConvert` to `"protobuf"` converts ROS1 bytes or a native Phaser
payload into protobuf wire bytes.

`PhaserBankProtobufDescriptor` returns the `google::protobuf::Descriptor`
built from the `FileDescriptorProto` embedded in the generated Phaser library.
Linking the protobuf `.pb.cc` is not required. `descriptor.proto`, and any
file already provided by libprotobuf, are read from the generated descriptor
pool. The function is declared in `phaser/runtime/phaser_bank_protobuf.h`.

### Python (`phaser_bank_py`)
`//phaser/runtime:phaser_bank_py` is a pybind11 module with the same bank
conversions and ROS connection helpers as the C++ API. Add it as a `data`
dependency of your `py_binary` or `py_test`, load the `.so` from runfiles (same
pattern as `<name>_py` message modules), and import it as `phaser_bank_py`.

Format name constants (`FORMAT_PHASER`, `FORMAT_ROS`, and so on) match the C++
wire-format strings. `convert(full_name, from_format, payload, to_format)`
calls `PhaserBankConvert`. Named helpers such as `phaser_to_ros` and
`protobuf_to_avro` are thin wrappers. `registered_formats()`,
`has_conversion(from, to)`, and `conversion_edges()` introspect the conversion
graph. `message_property(name, full_name)` and `message_properties()` wrap
`CallMessageProperty`; property name constants are `PROP_ROS_DATATYPE`, and
similar.

Each runtime plugin can register a submodule on the bank module (for example
`phaser_bank_py.arrow`) by linking a `:pybind` target with `alwayslink = True`
into `phaser_bank_py`. The Arrow submodule exposes operation name constants and
`operations()`. Link the message libraries you need into the same process so
static initializers register types in the bank before you convert or query
metadata.

### Arrow
`ToArrow` and `FromArrow` convert the concrete payload inside an `Any` through
the Arrow plugin, including `"append-schema"`. See the [Arrow](#arrow) section
for the schema, the operation names, and the `ToArrow` / `FromArrow` API.
`PhaserBankConvert` to `"avro"` or `"parquet"` writes one protobuf or Phaser
payload. See [Avro and Parquet](#avro-and-parquet).

`PhaserBankConvert` takes the source and destination format names and calls the
plugin registered for that pair. The result is a `std::string`. A pair with no
plugin, such as ROS to Avro, returns an error.

A plugin declares the format names it accepts and lists one conversion for each
pair, with a `BankConversionDirection`. Registration fails when a conversion
uses a name the plugin did not declare. `kForward` installs `from` to `to`.
`kReverse` installs `to` to `from`. `kBoth` installs both. The protobuf plugin
accepts `"phaser"` and `"protobuf"`. The ROS plugin also accepts `"ros"` and
converts protobuf and ROS in both directions. The Avro and Parquet plugins
accept `"avro"` and `"parquet"` as `kForward` outputs.

A plugin registers by calling `PhaserBankRegisterConversionPlugin` from a
static initializer. The bank does not list plugins. A new format is its own
`cc_library` with that initializer and `alwayslink = True`, so the linker
keeps the object. Each built-in format lives in its own directory under
`phaser/plugins/<name>/` with a `gen/` tree (compiler hooks, linked into the
`phaser` binary) and a `runtime/` tree (libraries and bank conversion
registrars). Shared bank conversion helpers are in `phaser/plugins/common/`.
Bazel still exposes the old `//phaser/plugins:arrow`, `:avro_conversion`, and
similar names as aliases. Columnar runtimes are `//phaser/plugins/<name>:runtime`;
wire bank edges are `:conversion` where applicable.
Generated message libraries link the columnar plugins automatically. Depend on
the conversion plugins you use for `PhaserBankConvert`.

Columnar formats also need **generator plugins** so the `phaser` compiler can
emit message methods and `BankInfo` fields without hard-coding each format in
the core generator. A generator plugin is a `GeneratorPlugin` registered from a
static initializer (same link-time pattern as runtime plugins). The core
generator calls hooks to add file includes, message declarations, method
definitions, and bank function pointers. Built-in generator plugins are the `codegen` targets under
`phaser/plugins/{ros,protobuf,arrow,avro,parquet}/` (also available as
`//phaser/plugins:*_codegen` aliases); they are linked into the `phaser`
compiler binary
with `alwayslink = True`. Wire plugins emit ROS serialization and protobuf
bank edges; columnar plugins emit Arrow/Avro/Parquet methods. A new format
should ship both a generator plugin (depend on
`//phaser/compiler:message_generator` and include `message_codegen_host.h`) and
a runtime plugin. Set `GeneratorPlugin::priority` so `BankInfo` fields emit in
struct order (wire plugins use 0–1, columnar uses 20+). Shared ROS metadata and
wire-type helpers for the core generator and `ros_codegen` live in
`phaser/plugins/ros/ros_codegen_helpers.h` (`phaser::codegen` namespace).

### Streaming and DebugString
You can stream a message to `std::ostream` using the `PhaserStreamTo` function.  If you want this
in a string there's the `PhaserBankDebugString` function to do that for you.

### Allocating messages
To allocate a new mutable message in a previously allocated binary buffer, you can call
`PhaserBankAllocate`.  This takes a message type name and a pointer to the `MessageRuntime`
class that is part of every message.  There is a general template that can be used when
you know the message type, and a specialized template for when you just want a pointer
to the `Message` base class.  The result is a pair containing a pointer to the source
message (allocated using new) and the absolute offset into the buffer of the location
of the binary message.

For example, to set the field `m` of a message to one allocated from PhaserBank:

```c++
  TestMessage msg;
  auto status =
      ::phaser::PhaserBankAllocate<InnerMessage>("foo.bar.InnerMessage", msg.runtime);
  // Check status here.
  auto[inner, offset] = *status;
  msg.set_m(offset);
  inner->set_str("Inner message");
```

There is also a very specialized function `PhaserBankAllocateAtOffset` that is used by the
`google.protobuf.Any` handler to set the message in the Any's `value` field.

If you want to allocate a message from existing data, such as data received over
the network, you can use `PhaserBankMakeExisting`.  This is pretty specialized and
is used by the Any handler.

### Clearing and copying
The functions `PhaserBankClear` and `PhaserBankCopy` allow you to clear the contents of
a message or copy it to another message.

### Reflection
PhaserBank allows you to examine the contents of messages without knowing the message
type.  You can:

1. See if a field is present in the message
2. Look up a field in a message by number or name

The result of looking up a field is a pointer to an instance of an internal field class.  In order
to use these, please see the files `runtime/fields.h`, `runtime/union.h` and `runtime/vectors.h`.
It's beyond the scope of this user guide to explain these, but I will provide further
documentation to cover them.

The field class you ask for must be the type the field is declared with in the generated
message, which includes where the field is (see the message layout above).  The generated
header shows it.

As an example, here's how to access an int32 field called `x` with number 100, declared
as `::phaser::Int32Field<false, false, ::phaser::FieldSpec<8, 0, 100>> x_;`.

```c++
  absl::StatusOr<bool> has_x =
      ::phaser::PhaserBankHasField("foo.bar.TestMessage", msg, 100);

  using XField =
      ::phaser::Int32Field<false, false, ::phaser::FieldSpec<8, 0, 100>>;
  absl::StatusOr<XField *> x = ::phaser::PhaserBankGetFieldByNumber<XField>(
      "foo.bar.TestMessage", msg, 100);
  int x_value = (*x)->Get();
```

The class `phaser::Int32Field` is in `runtime/fields.h`.

To access a repeated field, whose accessor returns the field:

```c++
  using Vi32Field =
      std::remove_cv_t<std::remove_reference_t<decltype(msg.vi32())>>;
  auto vi32 = ::phaser::PhaserBankGetFieldByNumber<Vi32Field>(
      "foo.bar.TestMessage", msg, 104);
```

## Message information
Protobuf provides various types describing the details of a message.  These are known
as `Descriptors`.  Phaser provides similar data structures.  There are both a static
and a virtual function to get the message information from a message:

1. `GetMessageInfo()` - virtual function on `::phaser::Message`
2. `GetMessageInfoStatic` - static function generated by the compiler for the actual message

The result is a const pointer to `::phaser::MessageInfo`.  This is a class that contains
maps for all the fields in the message.  It is defined in `runtime/message.h` as:

```c++
struct MessageInfo {
  std::string full_name;
  absl::flat_hash_map<std::string, std::shared_ptr<FieldInfo>> fields_by_name;
  absl::flat_hash_map<int, std::shared_ptr<FieldInfo>> fields_by_number;
  std::vector<std::shared_ptr<FieldInfo>> fields_in_order;
};
```
The members are:

1. `full_name`: the full name (with package) of the message
2. `fields_by_name`: a map of field name vs field information
3. `fields_by_number`: mapping of field number vs information
4. `fields_in_order`: all the fields in the message in the order declared in the .proto file

The field information is a base class and two derived classes.  The base class is:

```c++
enum class FieldType {
  kFieldInt32,
  kFieldInt64,
  kFieldUInt32,
  kFieldUInt64,
  kFieldString,
  kFieldMessage,
  kFieldBytes,
  kFieldFloat,
  kFieldDouble,
  kFieldBool,
  kFieldEnum,
  kFieldOneof,
};

struct FieldInfo {
  FieldInfo(const std::string &n, FieldType t, int num, off_t off)
      : name(n), type(t), number(num), offset(off) {}
  std::string name;
  FieldType type;
  int number;
  off_t offset; // Offset into source message (not binary).
};

```

A field that holds nothing is at the start of the source message, so its `offset` is 0.

There is a derived class for all primitive fields (non-oneof fields):

```c++
struct PrimitiveFieldInfo : public FieldInfo {
  PrimitiveFieldInfo(const std::string &n, FieldType t, int num, off_t off,
                     bool f = false, bool s = false, bool r = false,
                     bool p = false)
      : FieldInfo(n, t, num, off), is_fixed(f), is_repeated(r), is_packed(p) {}
  PrimitiveFieldInfo(const std::string &n, FieldType t, int num, off_t off,
                     const std::string &m, bool r = false, bool p = false)
      : FieldInfo(n, t, num, off), is_repeated(r), is_packed(p),
        message_or_enum_name(m) {}

  bool is_fixed = false;
  bool is_signed = false;
  bool is_repeated = false;
  bool is_packed = true;
  std::optional<std::string> message_or_enum_name;
};
```

This is used for both singular and repeated fields.

For `oneof` fields, a derived class describes the set of fields within the
discriminated union:

```c++
struct UnionFieldInfo : public PrimitiveFieldInfo {
  UnionFieldInfo(const std::string &n, FieldType t, int num, off_t off, int i,
                 const std::string &m)
      : PrimitiveFieldInfo(n, t, num, off, m), id(i) {}
  UnionFieldInfo(const std::string &n, FieldType t, int num, off_t off, int i,
                 bool f = false, bool s = false)
      : PrimitiveFieldInfo(n, t, num, off, f, s), id(i) {}
  int id; // Field id within union.
};

struct UnionInfo : public FieldInfo {
  UnionInfo(const std::string &n, off_t off)
      : FieldInfo(n, FieldType::kFieldOneof, 0, off) {}
  std::vector<std::shared_ptr<UnionFieldInfo>> fields_in_order;
};

```

The union field (a.k.a. oneof) has a vector of `UnionFieldInfo` objects, each of which
is a primitive field.  Oneofs can't have repeated fields.  The `id` member of
`UnionFieldInfo` is a zero-based number representing the position in the `fields_in_order`
vector and is used to select the index into the `std::tuple` held in the internal
union field in a message (I'll show how to use this in a details document).


## The Payload Buffer
Whereas the source message is what the user's program interacts with, the location
of the actual message field values is stored in a [PayloadBuffer](../runtime/payload_buffer.h).

This is C++ class that provides a heap inside a relocatable buffer.  The buffer's memory
can be either provided by the user or allocated by Phaser.  If it is allocated
by Phaser, it is variable in size.  If it is allocated by the user it is generally
fixed size (in shared memory for example), but a resizer can be provided to change
the size.

The `PayloadBuffer` works by creating a simple malloc/free data structure inside the
memory provided.  It is not a standard heap management system though because 
of the requirement that it can't use any virtual addresses (pointers).

There are two types of allocators in the `PayloadBuffer`, the choice of which
to use being based on the block being allocated.  If the block is small
the small-block size-class allocator is used to speed up the allocation.  There
are four size classes (16, 32, 64 and 128 bytes).  Each class keeps a LIFO free
list of returned blocks in the buffer header; when a list is empty, a block is
carved from the main free list.

The second type of allocator is used for all other block sizes above
128 bytes and is a simple free-list based allocator.  The size-class lists
reduce fragmentation for tiny allocations; the main free-list allocator may
still fragment for larger blocks.

You can switch the small-block allocator off when creating the `PayloadBuffer`
using its constructor.  This parameter is controlled by Phaser's `Tuning`
message construction argument.


### PayloadBuffer header
The start of every PayloadBuffer contains a header, shown in the following diagram:


<div>
<img src="PayloadBuffer header.png"/>
</div>

Each member is 4-bytes long.  The first member is the `magic`, which is the
bytes `00 'P' 'H'` followed by a flags byte:

| Bit | Meaning |
|-----|---------|
| 7 | Always 1 |
| 6 | Allocation failed (`::phaser::kAllocationFailedFlag`). A receiver rejects the buffer; the process that filled it can still read what was stored |
| 2-5 | Format version (`::phaser::kBufferFormatVersion`, currently 1) |
| 1 | Movable buffer (`::phaser::kMovableBufferMagic`) rather than fixed (`::phaser::kFixedBufferMagic`) |
| 0 | Small-block allocator on (`::phaser::kSmallBlockAllocatorFlag`) |

The magic identifies the buffer as a PayloadBuffer of this format version.
Because a non-empty protobuf message cannot start with a zero byte, the first
byte alone tells a PayloadBuffer from protobuf.  Buffers with a different
version are not valid PayloadBuffers.  Movable buffers are only moved when
creating the message, however all buffers are relocatable in memory.

The next member, `message` contains the offset to the root of the message tree
in the buffer - the top level message.

Then we have the `hwm` or high water mark which specifies the current size of the
data allocated in the buffer, and thus the size of the memory that needs to be
sent to a receiver.

This is followed by the current full size of the buffer, which can change if the
buffer is resized.  If you try to allocate too much memory in a fixed size buffer
the program will abort to prevent memory overwrites.

Then we have the offset to the first free block in the buffer.  Each free block consists
of a header followed by some free bytes.  The header is a struct:

```c++
struct FreeBlockHeader {
  uint32_t length;   // Length of the free block, including the header.
  BufferOffset next; // Absolute offset into buffer for next free block.
};
```

The memory in the buffer is organized as an ordered linked list of free blocks, interspersed
by allocated blocks.  An allocated block is always prefixed by a 4-byte length, which does not
include the length field itself.  The allocator does its best to keep the free list as short as 
possible to coalescing adjacent free blocks and expanding into blocks if possible.

Then we have a user-supplied offset to arbitrary `metadata`.  This is not used by
Phaser, but can be provided by the user to make additional data available as necessary.
For example, it could be set to the name of the message, or some other descriptor
that can be used by a receiver.

There are functions available in the `::phaser::Message` class to allocate, free and set the
metadata field as needed.

Finally, `small_block_free_lists[4]` holds the head offset of each size-class
free list (16, 32, 64 and 128 byte classes).  A freed small block stores the
next offset in its first four bytes.

The binary version of a message can be seen in the following diagram:

<div>
<img src="Phaser binary message.png"/>
</div>

The first 4 bytes of a message contain the offset to the message's field metadata.
The generator selects the field-number interval for which a direct table saves
space over individual entries. That interval stores an occupancy bitmap and one
packed offset/id value per field-number slot. Fields outside the interval are
stored as sorted `(number, offset, id)` entries and found by binary search. A
message with dense fields `1..20` and an outlier at `50000`, for example, uses
direct lookup for the first group and one sparse entry for the outlier.

The field id is used as a bit number for the `presence mask`, which is located
immediately after the metadata offset in the message. The presence mask has a
bit position for every primitive field and may not be present if there are no
primitive fields. A message whose metadata matches its compiled type has its
fields at their compiled locations; otherwise each field access looks the field
up in the metadata.

Hybrid metadata changes the native Phaser payload format. This runtime can
still read legacy metadata using its previous all-fields binary-search layout,
but older runtimes cannot read payloads generated with hybrid metadata. This
does not affect protobuf or ROS wire-format compatibility.

The rest of the message consists of the fixed size portion of the message.  This
has space for every field in the message.  Primitive fields (like int32, double, etc.)
occupy space that is sized and aligned appropriately for the type.  Variable sized
fields (strings, bytes, messages and repeated fields) consist of a header that
refers to another location in the PayloadBuffer that contains the actual contents
of the field.

### Strings and bytes
These fields have a 4-byte header containing the offset (relative to the
start of the PayloadBuffer) of the string (or bytes) data.  The data consists
of a 4-byte length followed immediately by the actual string contents.  Strings
are not zero-terminated.  If the header contains the value 0, the string field
is not present.

### Message fields
These have a header that contains the offset (relative to the PayloadBuffer) of another
message, which is in the format described here.  Like strings, a value of 0 means
that the field is not present.

The ROS frontend instead stores a singular message that is not in a `oneof`
inside the message that holds it, after the other fields, unless its type can
reach the holding type through singular fields.  ROS messages have no presence
for nested messages, so these are normally all set, and storing them inline
saves an allocation and an offset per message.  An inline message is not
present while its metadata offset is 0.  Its field metadata entry has the id
`kInlineMessageFieldId`, so a reader whose compiled layout differs, such as a
protobuf frontend type, still finds the message.

### Repeated fields (vectors)
The header for these is 8-bytes long and contains:

1. The number of elements in the repeated field
2. The offset (relative to the PayloadBuffer) of the contiguous memory for the fields

For scalars and strings, the data for the vector is held contiguously in
memory and can be moved if the vector is expanded.  The contents of the memory
depends on the type of the repeated field.  The `capacity` of the vector (the
amount of memory allocated) is held immediately before the data and says how
many bytes are allocated, not elements as in the header (this is because it's
just the size of the block allocated by the allocator).

For messages, the data is a `MessageVectorBlock` holding the element stride,
the number of elements in the first chunk, the element type's metadata and the
offset of a chunk directory.  The first chunk follows the block, and each
element in it is a whole message binary of `stride` bytes.  When a chunk is
full, a new one doubles the capacity and its offset is added to the directory.
Chunks never move, so a handle to an element stays valid as the vector grows.
`reserve(n)` on an empty vector, and parsing a ROS sequence of `n` elements,
make a first chunk of exactly `n`.

### Buffer expansion
The intention of zero-copy systems like Phaser is to allow you to create messages
directly in destination memory (like a Subspace IPC buffer).  This will allow very
high performance messaging.  However, if you just want to use the regular protobuf
algorithms, Phaser provides an expandable PayloadBuffer that grows as necessary 
to accommodate the message.  This is useful if you are creating messages that will
be sent over a network and there is still an advantage of zero-copy since you
eliminate serialization.

If you create a message that uses the default constructor, Phaser will allocate
a PayloadBuffer from the heap and provide an internal resize function that will
reallocate the buffer if you try to allocate more memory than is available.  This
will likely move the PayloadBuffer in the heap (it uses realloc).  Phaser will
take care of any buffer moves internally, but if you are calling `Allocate` to
allocate any memory yourself (for metadata perhaps), you need to be aware that
any pointers you retain from before the allocation might not be valid after
the reallocation if the buffer moves.  It's best to convert them to offsets
as those are always valid.
