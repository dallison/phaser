"""Black-box tests. Run with python3 driver_test.py PATH_TO_PHASER_PROTOC."""

import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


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
