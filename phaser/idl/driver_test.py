"""Black-box tests. Set PHASER_TEST_DESCRIPTOR to descriptor.proto outside Bazel."""

import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


# ROS spelling -> expected protobuf field type. Include aliases that resolve
# to the same descriptor but must retain different ROS field metadata.
ROS_TYPES = {
    "byte": "int32", "char": "uint32", "int8": "int32", "uint8": "uint32",
    "int16": "int32", "uint16": "uint32", "int32": "int32", "uint32": "uint32",
    "int64": "int64", "uint64": "uint64", "bool": "bool", "string": "string",
    "float32": "float", "float64": "double",
    "time": "google.protobuf.Timestamp", "duration": "google.protobuf.Duration",
    "Point": "robot.Point", "robot/Point": "robot.Point",
    "other/Point": "other.Point", "Header": "std_msgs.Header",
    "std_msgs/Header": "std_msgs.Header",
}

ROS_INTEGER_RANGES = {
    "byte": (-128, 127), "char": (0, 255),
    "int8": (-128, 127), "uint8": (0, 255),
    "int16": (-32768, 32767), "uint16": (0, 65535),
    "int32": (-2147483648, 2147483647), "uint32": (0, 4294967295),
    "int64": (-9223372036854775808, 9223372036854775807),
    "uint64": (0, 18446744073709551615),
}


# Minimal wire fixtures, independent of protobuf and of the driver's codecs.
def varint(value):
    if value < 128:
        return bytes([value])
    return bytes([128 | (value & 127)]) + varint(value >> 7)


def field(number, data):
    return varint(number * 8 + 2) + varint(len(data)) + data


def output(name, data, point=b""):
    return field(15, field(1, name) + field(2, point) + field(15, data))


def fields(data, number):
    offset = 0

    def read_int():
        nonlocal offset
        b = data[offset]
        offset += 1
        return b if b < 128 else (b & 127) | (read_int() << 7)

    result = []
    while offset < len(data):
        tag = read_int()
        if tag & 7 == 2:
            size = read_int()
            value = data[offset:offset + size]
            offset += size
        elif tag & 7 == 0:
            value = read_int()
        else:
            raise AssertionError(f"unexpected wire tag {tag}")
        if tag >> 3 == number:
            result.append(value)
    return result


PLUGIN = """#!/usr/bin/env python3
import os
from pathlib import Path
import signal
import sys

mode = os.environ['PLUGIN_MODE']
if mode == 'exit':
    print('diagnostic from plugin', file=sys.stderr)
    sys.exit(23)
if mode == 'signal':
    os.kill(os.getpid(), signal.SIGTERM)
index = len(list(Path('.').glob('request.*')))
response = Path(f'response.{index}').read_bytes()
if mode in ('duplex', 'early'):
    sys.stdout.buffer.write(response)
    sys.stdout.buffer.flush()
    if mode == 'early':
        sys.exit(0)
Path(f'request.{index}').write_bytes(sys.stdin.buffer.read())
if mode != 'duplex':
    sys.stdout.buffer.write(response)
"""


class DriverTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()
        self.out = self.root / "output"
        self.out.mkdir()
        self.plugin = self.root / "tools with spaces" / "protoc-gen-stub"
        self.plugin.parent.mkdir()
        self.plugin.write_text(PLUGIN)
        self.plugin.chmod(0o755)
        (self.root / "a.proto").write_text('syntax = "proto3"; message A {}')

    def invoke(self, *args, responses=(b"",), mode="", error=None):
        for path in self.root.glob("request.*"):
            path.unlink()
        for i, data in enumerate(responses):
            (self.root / f"response.{i}").write_bytes(data)
        env = dict(os.environ, PLUGIN_MODE=mode,
                   PATH=str(self.plugin.parent) + os.pathsep + os.environ["PATH"])
        result = subprocess.run([DRIVER, *args], capture_output=True,
                                cwd=self.root, env=env, timeout=20)
        stderr = result.stderr.decode(errors="replace")
        if error is None:
            self.assertEqual(result.returncode, 0, stderr)
        else:
            self.assertGreater(result.returncode, 0, stderr)
            self.assertIn(error, stderr)
        return stderr

    def test_arguments_and_request(self):
        # A symlink like Bazel's _virtual_imports, plus a virtual prefix.
        src = self.root / "src dir"
        src.mkdir()
        (src / "dep.proto").symlink_to(self.root / "a.proto")
        (src / "b.proto").write_text(
            'syntax = "proto3"; import "pkg/dep.proto"; message B { A a = 1; }')
        args = ["--proto_path=pkg=src dir", "-I", ".",
                "--stub_opt=alpha=a b", "--stub_out=first:output",
                "--stub_out", "second:output", "--stub_opt", "beta",
                "--experimental_allow_proto3_optional", str(src / "b.proto")]
        (self.root / "args").write_bytes("\r\n".join(args).encode())
        self.invoke("@args", responses=(b"", b""))
        for i, prefix in enumerate([b"first", b"second"]):
            request = (self.root / f"request.{i}").read_bytes()
            self.assertEqual(fields(request, 1), [b"pkg/b.proto"])
            self.assertEqual(fields(request, 2), [prefix + b",alpha=a b,beta"])
            self.assertTrue(fields(request, 3), "missing compiler version")
            descriptors = fields(request, 15)
            self.assertEqual([fields(d, 1)[0] for d in descriptors],
                             [b"pkg/dep.proto", b"pkg/b.proto"])
            self.assertTrue(fields(descriptors[1], 9), "missing source info")
            self.assertEqual([fields(d, 1)[0] for d in fields(request, 17)],
                             [b"pkg/b.proto"])

    def test_paths_and_explicit_targets(self):
        src = self.root / "src"
        src.mkdir()
        (src / "b.proto").write_text('syntax = "proto2"; message B {}')
        self.invoke("-Isrc:.", "./a.proto", "b.proto",
                    "--plugin", str(self.plugin), "--stub_out=output")
        request = (self.root / "request.0").read_bytes()
        self.assertEqual(fields(request, 1), [b"a.proto", b"b.proto"])
        (src / "a.proto").write_text('syntax = "proto3"; message Other {}')
        self.invoke("-Isrc", "-I.", "a.proto", "--stub_out=output",
                    error="shadowed")
        self.invoke("-Isrc", str(self.root / "a.proto"), "--stub_out=output",
                    error="--proto_path")
        self.assertFalse((self.root / "request.0").exists())

    def test_invalid_import_never_runs_plugin(self):
        src = self.root / "src"
        src.mkdir()
        for path in ["missing.proto", "../a.proto", str(self.root / "a.proto")]:
            with self.subTest(path=path):
                (src / "b.proto").write_text(
                    f'syntax = "proto3";\nimport "{path}";\n')
                stderr = self.invoke("-Isrc", "b.proto", "--stub_out=output",
                                     error="b.proto:2:")
                self.assertIn(path, stderr)
                self.assertFalse((self.root / "request.0").exists())

    def ros_sources(self):
        # Use the same option schemas as the plugin, without generated bindings.
        descriptor = Path(os.environ["PHASER_TEST_DESCRIPTOR"]).resolve()
        for name, source in [
            ("phaser/options.proto", Path(__file__).absolute().parents[1] / "options.proto"),
            ("google/protobuf/descriptor.proto", descriptor),
        ]:
            target = self.root / name
            target.parent.mkdir(parents=True)
            target.symlink_to(source)
        msg = self.root / "robot/msg"
        msg.mkdir(parents=True)
        return msg

    def test_ros_scalars_fixed_arrays_and_vectors_match_protobuf(self):
        msg = self.ros_sources()
        # Only the type names matter for linking here. The generated C++
        # tests separately exercise the full well-known schemas.
        imports = {
            "google/protobuf/timestamp.proto":
                'syntax="proto3"; package google.protobuf; message Timestamp {}',
            "google/protobuf/duration.proto":
                'syntax="proto3"; package google.protobuf; message Duration {}',
            "robot/msg/Point.msg": "float32 x := 1",
            "other/msg/Point.msg": "int16 y := 2",
            "std_msgs/msg/Header.msg": "uint32 seq := 1\ntime stamp := 2\nstring frame_id := 3",
        }
        for path, source in imports.items():
            (self.root / path).parent.mkdir(parents=True, exist_ok=True)
            (self.root / path).write_text(source)

        shapes = [
            ("", "", ""),
            ("[1]", "repeated ", "(phaser.array_size) = 1, "),
            ("[257]", "repeated ", "(phaser.array_size) = 257, "),
            ("[]", "repeated ", ""),
        ]
        ros, proto, definition = [], [], []
        for original, mapped in ROS_TYPES.items():
            for suffix, label, extent in shapes:
                # Declaration order must not follow tags.
                tag = len(ROS_TYPES) * len(shapes) - len(ros)
                name = f"field_{tag}"
                definition.append(f"{original}{suffix} {name}")
                ros.append(f"{definition[-1]} := {tag}")
                proto.append(f'{label}{mapped} {name} = {tag} '
                             f'[{extent}(phaser.ros_field).type = "{original}"];')
        (msg / "Matrix.msg").write_text("\n".join(ros))
        dependencies = [*imports, "phaser/options.proto"]
        (self.root / "expected.proto").write_text(
            'syntax="proto3";\n' + "".join(f'import "{p}";\n' for p in dependencies)
            + "message Expected {\n" + "\n".join(proto) + "\n}")
        self.invoke("robot/msg/Matrix.msg", "expected.proto", "--stub_out=output")
        request = (self.root / "request.0").read_bytes()
        actual, expected = fields(request, 17)
        # None of the ROS options are source-only: the plugin must see them
        # in proto_file as well as in source_file_descriptors.
        self.assertIn(actual, fields(request, 15))
        self.assertEqual(fields(actual, 12), [b"proto3"])
        self.assertCountEqual(fields(actual, 3), [p.encode() for p in dependencies])
        message = fields(actual, 4)[0]
        actual_fields = fields(message, 2)
        expected_fields = fields(fields(expected, 4)[0], 2)
        self.assertEqual(len(actual_fields), len(ros))
        self.assertEqual(len(expected_fields), len(ros))
        for declaration, got, want in zip(ros, actual_fields, expected_fields):
            with self.subTest(declaration=declaration):
                self.assertEqual(got, want)
        metadata = fields(fields(message, 7)[0], 50001)[0]
        self.assertEqual(fields(metadata, 3), [("\n".join(definition) + "\n").encode()])

    def test_ros_constants_preserve_literal_spelling_without_creating_fields(self):
        msg = self.ros_sources()
        constants = []
        for kind, (low, high) in ROS_INTEGER_RANGES.items():
            constants.extend([f"{kind} MIN_{kind.upper()}={low}",
                              f"{kind} MAX_{kind.upper()}={high}"])
        constants.extend([
            "byte SIGNED_HEX=-0x80", "char HEX=0Xff", "int32 POSITIVE=+17",
            "uint64 MASK=0xffffffffffffffff", "float32 GAIN=-.25",
            "float64 LIMIT=+1.25e-123", "float32 INVALID=nan", "float64 INF=-inf",
            "string EMPTY=", "string TEXT=val := 8 # part of the string = yes",
        ])
        constants.extend(f"bool FLAG_{i}={value}" for i, value in
                         enumerate(["true", "false", "True", "False", "0", "1"]))
        (msg / "Constants.msg").write_text("\n".join(constants))
        self.invoke("robot/msg/Constants.msg", "--stub_out=output")
        file = fields((self.root / "request.0").read_bytes(), 15)[-1]
        message = fields(file, 4)[0]
        self.assertEqual(fields(message, 2), [])
        metadata = fields(fields(message, 7)[0], 50001)[0]
        self.assertEqual(fields(metadata, 2), [line.encode() for line in constants])
        self.assertEqual(fields(metadata, 3), [("\n".join(constants) + "\n").encode()])

    def test_ros_interleaved_constants_and_tag_boundaries(self):
        msg = self.ros_sources()
        (msg / "Limits.msg").write_text(
            "uint8[] raw:=536870911\nint32 MAX = 1 # no tag consumed\n"
            "string[2] pair := 18999\nstring SEP==\nbool enabled := 20000\n"
            "int32 count := 1")
        self.invoke("robot/msg/Limits.msg", "--stub_out=output")
        file = fields((self.root / "request.0").read_bytes(), 15)[-1]
        message = fields(file, 4)[0]
        self.assertEqual([fields(f, 3)[0] for f in fields(message, 2)],
                         [536870911, 18999, 20000, 1])
        metadata = fields(fields(message, 7)[0], 50001)[0]
        self.assertEqual(fields(metadata, 2), [b"int32 MAX=1", b"string SEP=="])
        self.assertEqual(fields(metadata, 3), [
            b"uint8[] raw\nint32 MAX = 1 # no tag consumed\nstring[2] pair\n"
            b"string SEP==\nbool enabled\nint32 count\n"])

    def test_ros_comments_constants_and_source_locations(self):
        msg = self.ros_sources()
        (msg / "State.msg").write_bytes(
            b"int8 MIN = -128\r\nstring LABEL=left # right\r\n\r\n"
            b"# current value\r\n\tint8 value:=4 # sample\r\nuint8 MAX=255")
        self.invoke("robot/msg/State.msg", "--stub_out=output")
        file = fields((self.root / "request.0").read_bytes(), 15)[-1]
        message = fields(file, 4)[0]
        self.assertEqual(fields(message, 1), [b"State"])
        self.assertEqual(len(fields(message, 2)), 1)
        metadata = fields(fields(message, 7)[0], 50001)[0]
        self.assertEqual(fields(metadata, 1), [b"robot/State"])
        self.assertEqual(fields(metadata, 2), [
            b"int8 MIN=-128", b"string LABEL=left # right", b"uint8 MAX=255"])
        self.assertEqual(fields(metadata, 3), [
            b"int8 MIN = -128\nstring LABEL=left # right\n\n"
            b"# current value\n\tint8 value # sample\nuint8 MAX=255\n"])
        locations = {fields(loc, 1)[0]: loc for loc in fields(fields(file, 9)[0], 1)
                     if fields(loc, 1)}
        field_loc = locations[b"\x04\x00\x02\x00"]
        self.assertEqual(fields(field_loc, 2), [bytes([4, 8, 21])])
        self.assertEqual(fields(field_loc, 3), [b" current value\n"])
        self.assertEqual(fields(field_loc, 4), [b" sample\n"])

    def test_ros_package_paths_and_mixed_imports(self):
        msg = self.ros_sources()
        (msg / "Empty.msg").write_text("")
        (msg / "Pair.msg").write_text("Empty a := 2\nEmpty[] b := 1")
        for root, package in [("robot", b"robot"), ("alias=robot", b"alias")]:
            with self.subTest(root=root):
                self.invoke("-I" + root, "-I.", "robot/msg/Pair.msg",
                            "robot/msg/Empty.msg", "--stub_out=output")
                request = (self.root / "request.0").read_bytes()
                pair, empty = [package + b"/msg/" + n for n in (b"Pair.msg", b"Empty.msg")]
                self.assertEqual(fields(request, 1), [pair, empty])
                files = fields(request, 15)
                self.assertEqual([fields(f, 1)[0] for f in files[-2:]], [empty, pair])
                self.assertEqual(fields(files[-1], 2), [package])
                self.assertEqual(fields(files[-1], 3).count(empty), 1)
                for member in fields(fields(files[-1], 4)[0], 2):
                    self.assertEqual(fields(member, 6), [b"." + package + b".Empty"])
        (self.root / "a.proto").write_text(
            'syntax="proto3"; import "robot/msg/Pair.msg"; message A { robot.Pair p=1; }')
        self.invoke("a.proto", "--stub_out=output")
        request = (self.root / "request.0").read_bytes()
        self.assertEqual(fields(request, 1), [b"a.proto"])
        self.assertEqual(fields(fields(request, 15)[-2], 1), [b"robot/msg/Pair.msg"])

    def reject_ros(self, source, reason):
        with self.subTest(source=source):
            (self.root / "robot/msg/Bad.msg").write_text("# comment\n" + source)
            stderr = self.invoke("a.proto", "robot/msg/Bad.msg",
                                 "--stub_out=output", error=reason)
            self.assertRegex(stderr, r"robot/msg/Bad\.msg:[23]:[1-9][0-9]*:")
            self.assertFalse((self.root / "request.0").exists())

    def test_ros_constant_bounds_and_malformed_literals(self):
        self.ros_sources()
        for kind, (low, high) in ROS_INTEGER_RANGES.items():
            for value in (low - 1, high + 1):
                self.reject_ros(f"{kind} BAD={value}", "invalid ROS constant")
        for kind, values in {
            "int8": ["-0x81", "+0x80", "1.0", "1e2", "-", "--1"],
            "uint64": ["0x", "0x10000000000000000", "12u", "12 34"],
            "bool": ["", "2", "-1", "yes", "true false"],
            "float32": ["", "1e", "1.2.3", "12f"],
            "float64": [".", "1e+", "inf!", "nanx"],
        }.items():
            for value in values:
                self.reject_ros(f"{kind} BAD={value}", "invalid ROS constant")

    def test_ros_rejects_collection_and_message_constants(self):
        self.ros_sources()
        for kind, mapped in ROS_TYPES.items():
            # Supply valid scalar literals so rejection cannot be attributed
            # to a bad value instead of the array or message type.
            for suffix in ("[]", "[2]"):
                self.reject_ros(f"{kind}{suffix} BAD=1", "invalid ROS constant")
            if "." in mapped:
                self.reject_ros(f"{kind} BAD=1", "invalid ROS constant")

    def test_ros_malformed_arrays_and_vectors(self):
        self.ros_sources()
        for suffix in ("[", "[3", "[2]x", "[]]", "[+1]", "[-2]", "[1.5]",
                       "[0x2]", "[N]", "[2147483648]", "[][]", "[][2]",
                       "[2][]", "[2][3]", "[1,2]", "[<=5]"):
            self.reject_ros(f"int16{suffix} values := 1", "invalid ROS array")
        for kind in ROS_TYPES:
            self.reject_ros(f"{kind}[0] values := 1", "array extent must be positive")
        for source, reason in [
            ("[] values := 1", "invalid ROS type"),
            ("int8] values := 1", "invalid ROS type"),
            ("uint8 values[] := 1", "invalid ROS field name"),
            ("float64 [2] values := 1", "invalid ROS field name"),
            ("bool[] flags", "expected ':='"),
            ("string[1] names = 1", "use ':='"),
            ("time[] stamps := 1.5", "decimal field number"),
            ("uint8[] bytes := 19999", "invalid field number"),
            ("int32 x := 1\nbool[1] flags := 1", "duplicate number"),
            ("uint16[2] v := 3\nuint16[] v := 4", "duplicate ROS name"),
            ("string KEY=value\nbyte[] KEY := 1", "duplicate ROS name"),
            ("bool[2] FLAGS := 2\nbool FLAGS=true", "duplicate ROS name"),
            ("int8 SAME=1\nuint8 SAME=2", "duplicate ROS name"),
            ("string[] foo_bar := 1\nbool[2] fooBar := 2", "duplicate JSON field name"),
        ]:
            self.reject_ros(source, reason)

    def test_ros_collection_dependencies_must_be_valid_and_numbered(self):
        msg = self.ros_sources()
        (msg / "Unnumbered.msg").write_text("# nested\nint32 x\n")
        (msg / "Loop.msg").write_text("Bad[] again := 2")
        for suffix in ("[]", "[2]"):
            for kind, reason in [
                ("Unnumbered", "robot/msg/Unnumbered.msg:2:7: expected ':='"),
                ("Loop", "recursive import"),
                ("other/Missing", "other/msg/Missing.msg"),
                ("Header", "std_msgs/msg/Header.msg"),
                ("time", "google/protobuf/timestamp.proto"),
                ("duration", "google/protobuf/duration.proto"),
                ("pkg//Type", "invalid ROS type"),
                ("/Point", "invalid ROS type"),
                ("robot/", "invalid ROS type"),
            ]:
                self.reject_ros(f"{kind}{suffix} items := 1", reason)

    def test_invalid_ros_never_runs_plugin(self):
        msg = self.ros_sources()
        (msg / "Unnumbered.msg").write_text("int32 x\n")
        (msg / "Loop.msg").write_text("Bad again := 2")
        for source, reason in [
            ("int32 foo", "expected ':='"),
            ("int32 foo = 4", "use ':='"),
            ("int32 foo : = 4", "expected ':='"),
            ("int32 foo :=", "decimal field number"),
            ("int32 foo := -1", "decimal field number"),
            ("int32 foo := 1;", "decimal field number"),
            ("int32 foo := +1", "decimal field number"),
            ("int32 foo := 0x10", "decimal field number"),
            ("int32 foo := 1 := 2", "decimal field number"),
            ("int32 foo := 99999999999999999999", "decimal field number"),
            ("int32 foo := # missing", "decimal field number"),
            ("int32 foo := 1\x00", "NUL in message"),
            ("int32 foo := 0", "invalid field number"),
            ("int32 foo := 19000", "invalid field number"),
            ("int32 foo := 536870912", "invalid field number"),
            ("int32 foo := 1\nchar bar := 1", "duplicate number"),
            ("int32 foo := 1\nstring foo := 2", "duplicate ROS name"),
            ("byte 2bad := 1", "invalid ROS field name"),
            ("bad/pkg/Type v := 1", "invalid ROS type"),
            ("Missing child := 1", "robot/msg/Missing.msg"),
            ("Unnumbered child := 1", "Unnumbered.msg:1:"),
            ("Loop child := 1", "recursive import"),
        ]:
            self.reject_ros(source, reason)
        (self.root / "Loose.msg").write_text("int8 x := 1")
        self.invoke("Loose.msg", "--stub_out=output", error="package/msg/")
        self.assertFalse((self.root / "request.0").exists())

    def test_invalid_second_target_aborts_before_running_any_plugin(self):
        # Even the valid first target must not reach a plugin if a later
        # target fails lexing, parsing, linking or option interpretation.
        existing = self.out / "a.phaser.h"
        existing.write_bytes(b"previous build")
        for invalid, reason in [
            ('/*', "unterminated block comment"),
            ('message B { string x = ; }', "expected integer"),
            ('message B { Unknown x = 1; }', "unknown type"),
            ('message B { int32 x = 1; int32 y = 1; }', "duplicate number"),
            ('message B { option (not_defined) = 1; }', "unknown option"),
        ]:
            with self.subTest(invalid=invalid):
                (self.root / "b.proto").write_text('syntax = "proto3";\n' + invalid)
                stderr = self.invoke("a.proto", "b.proto", "--stub_out=output",
                                     responses=(output(b"a.phaser.h", b"changed"),),
                                     error="b.proto:2:")
                self.assertIn(reason, stderr)
                self.assertFalse((self.root / "request.0").exists())
                self.assertEqual(existing.read_bytes(), b"previous build")

    def test_chunks_and_insertions(self):
        file = b"sub/code"
        marker = b"  // @@protoc_insertion_point(test)\n"
        inline = b"/* @@protoc_insertion_point(inline) */"
        first = output(file, b"\0prefix\n") + output(b"", marker + b"end " + inline)
        second = (output(file, b"one\nt", b"test") + output(b"", b"wo") +
                  output(file, b"three\n", b"test") + output(file, b"here", b"inline"))
        # Even --cpp_out must call an external plugin.
        self.invoke("a.proto", f"--plugin=protoc-gen-cpp={self.plugin}",
                    "--cpp_out=output", "--stub_out=output/.",
                    responses=(first, second))
        self.assertEqual((self.out / "sub/code").read_bytes(),
                         b"\0prefix\n  one\n  two\n  three\n" + marker +
                         b"end here\n" + inline)

    def test_invalid_responses(self):
        first = output(b"ok", b"data")
        for response, message in [
            (b"\x7a\xff", "invalid response"),
            (field(1, b"rejected by plugin"), "rejected by plugin"),
            (output(b"", b"data"), "chunk"),
            (first, "twice"),
            (output(b"ok", b"data", b"missing"), "insertion point"),
            (output(b"other", b"data", b"missing"), "insert into"),
        ]:
            with self.subTest(message=message):
                stderr = self.invoke("a.proto", "--stub_out=output",
                                     "--stub_out=output", responses=(first, response),
                                     error=message)
                self.assertIn("--stub_out", stderr)
                self.assertFalse((self.out / "ok").exists())

    def test_safe_output_names(self):
        victim = self.root / "victim"
        victim.write_text("keep")
        (self.out / "link").symlink_to(self.root, target_is_directory=True)
        (self.out / "leaf").symlink_to(victim)
        os.link(victim, self.out / "hard")
        for name in [b"../victim", b"dir/../../victim", os.fsencode(victim),
                     b"..\\victim", b"dir//bad", b"bad\0name", b"dir/./bad",
                     b"link/victim", b"leaf", b"hard"]:
            with self.subTest(name=name):
                self.invoke("a.proto", "--stub_out=output",
                            responses=(output(name, b"overwrite"),),
                            error=os.fsdecode(name).split("\0")[0])
                self.assertEqual(victim.read_text(), "keep")

    def test_proto3_optional(self):
        (self.root / "a.proto").write_text(
            'syntax = "proto3"; message A { optional int32 x = 1; }')
        self.invoke("a.proto", "--stub_out=output",
                    "--experimental_allow_proto3_optional",
                    responses=(b"\x10\x02",), error="proto3 optional")
        self.invoke("a.proto", "--stub_out=output",
                    "--experimental_allow_proto3_optional=true",
                    responses=(b"\x10\x03",))

    def test_large_duplex_and_process_failures(self):
        large = b"x" * (1024 * 1024)
        (self.root / "a.proto").write_bytes(
            b'syntax = "proto3";\n// ' + large + b"\nmessage A {}\n")
        args = ["a.proto", "--stub_out=output"]
        self.invoke(*args, responses=(output(b"big", large),), mode="duplex")
        self.assertEqual((self.out / "big").read_bytes(), large)
        self.assertGreater((self.root / "request.0").stat().st_size, len(large))
        self.invoke(*args, mode="early", responses=(field(1, b"early failure"),),
                    error="early failure")
        stderr = self.invoke(*args, mode="exit", error="status 23")
        self.assertIn("diagnostic from plugin", stderr)
        self.invoke(*args, mode="signal", error="signal")
        self.invoke(*args, "--plugin=protoc-gen-stub=./missing",
                    error="cannot execute")

    def test_bad_arguments(self):
        for args, message in [
            (["--stub_out=output"], "input"),
            (["a.proto"], "output"),
            (["--unrelated_opt=value", "a.proto", "--stub_out=output"],
             "--unrelated_opt"),
            (["--stub_out"], "missing value"),
            (["--unknown"], "unknown flag"),
            (["@missing"], "missing"),
        ]:
            with self.subTest(args=args):
                self.invoke(*args, error=message)


if __name__ == "__main__":
    DRIVER = Path(sys.argv.pop(1)).resolve()
    unittest.main()
