"""
Generate Phaser messages from proto_library and numbered ROS ros_msg_library targets.
"""

load("@bazel_skylib//lib:paths.bzl", "paths")
load("@com_google_protobuf//bazel/common:proto_info.bzl", "ProtoInfo")
load("@pybind11_bazel//:build_defs.bzl", "pybind_extension")
load("@rules_cc//cc:defs.bzl", "cc_library")
load("@rules_cc//cc/common:cc_common.bzl", "cc_common")
load("@rules_cc//cc/common:cc_info.bzl", "CcInfo")
load("@rules_rust//rust:defs.bzl", "rust_library")

MessageInfo = provider(fields = [
    "direct_sources",
    "transitive_sources",
    "cpp_outputs",
    "symlink_headers",
    "python_registers",
])

PhaserGenInfo = provider(fields = ["rust_files"])

_RosMsgInfo = provider(fields = ["direct_sources", "transitive_sources"])

def _schema_info(target):
    if _RosMsgInfo in target:
        return target[_RosMsgInfo]
    if ProtoInfo in target:
        return target[ProtoInfo]
    return None

def _ros_msg_library_impl(ctx):
    for src in ctx.files.srcs:
        if not src.is_source:
            fail("ros_msg_library requires source files, got " + src.path)
        _ros_msg_base(src)

    # Numbered messages use Phaser field options even if no explicit proto
    # dependencies were requested. Pull in descriptor.proto via options_proto.
    imports = [ctx.attr._options_proto[ProtoInfo].transitive_sources]
    imports.extend([_schema_info(dep).transitive_sources for dep in ctx.attr.deps])
    return [
        DefaultInfo(files = depset(ctx.files.srcs)),
        _RosMsgInfo(
            direct_sources = ctx.files.srcs,
            transitive_sources = depset(direct = ctx.files.srcs, transitive = imports),
        ),
    ]

ros_msg_library = rule(
    doc = "Group numbered <package>/msg/<Type>.msg sources for phaser_library.",
    implementation = _ros_msg_library_impl,
    attrs = {
        "srcs": attr.label_list(allow_files = [".msg"], mandatory = True, allow_empty = False),
        "deps": attr.label_list(
            doc = "Imported ros_msg_library or proto_library targets, including well-known types.",
            providers = [[_RosMsgInfo], [ProtoInfo]],
        ),
        "_options_proto": attr.label(
            default = Label("//phaser:options_proto"),
            providers = [ProtoInfo],
        ),
    },
)

def _python_register_symbol(base):
    # Match PythonRegisterSymbol: only .proto is stripped; .msg becomes _msg.
    stem = base[:-len(".proto")] if base.endswith(".proto") else base
    chars = []
    for i in range(len(stem)):
        c = stem[i]
        chars.append(c if c.isalnum() else "_")
    return "phaser_python_register_" + "".join(chars)

def _sanitize_identifier(name):
    chars = []
    for i in range(len(name)):
        c = name[i]
        if c.isalnum() or c == "_":
            chars.append(c)
        else:
            chars.append("_")
    if not chars or chars[0].isdigit():
        chars.insert(0, "_")
    return "".join(chars)

def _python_module_source(module_name, registers):
    lines = [
        "#include <pybind11/pybind11.h>",
        "namespace py = pybind11;",
        "namespace phaser::python {",
    ]
    for sym in registers:
        lines.append("void {}(py::module_&);".format(sym))
    lines.append("}  // namespace phaser::python")
    lines.append("PYBIND11_MODULE({}, m) {{".format(module_name))
    for sym in registers:
        lines.append("  phaser::python::{}(m);".format(sym))
    lines.append("}")
    lines.append("")
    return "\n".join(lines)

def _phaser_action(
        ctx,
        direct_sources,
        transitive_sources,
        out_dir,
        package_name,
        outputs,
        add_namespace,
        target_name,
        frontend,
        enable_active_message,
        ros_metadata,
        protobuf,
        ros,
        bank,
        debug_string,
        rust,
        python,
        arrow,
        avro,
        parquet):
    # The protobuf compiler allow plugins to get arguments specified in the --plugin_out
    # argument.  The args are passed as a comma separated list of key=value pairs followed
    # by a colon and the output directory.
    options = []
    if add_namespace != "":
        options.append("add_namespace={}".format(add_namespace))
    options.append("package_name={}".format(package_name))
    options.append("target_name={}".format(target_name))
    options.append("frontend={}".format(frontend))
    if enable_active_message:
        options.append("active_message=true")
    if ros_metadata:
        options.append("ros_metadata=true")
    if not protobuf:
        options.append("protobuf=false")
    if not ros:
        options.append("ros=false")
    if not bank:
        options.append("bank=false")
    if not debug_string:
        options.append("debug_string=false")
    if rust:
        options.append("rust=true")
    if python:
        options.append("python=true")
    if arrow:
        options.append("arrow=true")
    if avro:
        options.append("avro=true")
    if parquet:
        options.append("parquet=true")
    options_and_out_dir = "--phaser_out={}:{}".format(",".join(options), out_dir)

    inputs = depset(direct = direct_sources, transitive = transitive_sources)

    import_paths = {}
    for s in transitive_sources:
        for f in s.to_list():
            if f.is_source and f.short_path.startswith("../"):
                # External repository sources have short paths of the form
                # ../<canonical_repo_name>/<proto_import_path>. Add that
                # repository's execroot directory so imports retain their
                # canonical proto paths.
                repository = f.short_path.split("/", 2)[1]
                import_paths["-Iexternal/" + repository] = None
            if not f.is_source:
                index = f.path.find("_virtual_imports")
                if index != -1:
                    # Go to first slash after _virtual_imports/
                    slash = f.path.find("/", index + 17)
                    import_paths["-I" + f.path[:slash]] = None

    plugin, _, plugin_manifests = ctx.resolve_command(tools = [ctx.attr.phaser_plugin])
    plugin_arg = "--plugin=protoc-gen-phaser={}".format(ctx.executable.phaser_plugin.path)

    args = ctx.actions.args()
    args.add(plugin_arg)
    args.add(options_and_out_dir)
    args.add_all(inputs)
    args.add_all(import_paths.keys())
    args.add("-I.")

    ctx.actions.run(
        inputs = inputs,
        tools = plugin,
        input_manifests = plugin_manifests,
        executable = ctx.executable.protoc,
        outputs = outputs,
        arguments = [args],
        progress_message = "Generating phaser message files %s" % ctx.label,
        mnemonic = "Phaser",
    )

def _to_list(value):
    if type(value) == "list":
        return value
    return value.to_list()

def _repository_path(source_file):
    file_path = source_file.short_path
    if file_path.startswith("../"):
        # Strip Bazel's ../<repo>/ prefix for external-repository sources.
        # Otherwise it escapes target_name and collides across frontends.
        file_path = file_path.split("/", 2)[2]
    return file_path

def _ros_msg_base(source_file):
    # Match the driver's import name regardless of where the BUILD file sits.
    parts = _repository_path(source_file).split("/")
    if len(parts) < 3 or parts[-2] != "msg" or source_file.extension != "msg":
        fail("expected <package>/msg/<Type>.msg, got " + source_file.short_path)
    return "/".join(parts[-3:])

def _message_output_base(source_file):
    if source_file.extension == "msg":
        return _ros_msg_base(source_file)
    file_path = _repository_path(source_file)
    if "_virtual_imports" in file_path:
        # For a file that is not in this package, we need to generate the
        # output in our package.
        # The path looks like:
        # ../com_google_protobuf/_virtual_imports/any_proto/google/protobuf/any.proto
        # We want to declare the file as:
        # google/protobuf/any.phaser.cc
        v = file_path.split("_virtual_imports/")

        # Remove the first directory of v[1] to get the path relative to the package.
        file_path = v[1].split("/", 1)[1]
    return file_path

def _skip_phaser_generation(base):
    if base.endswith("google/protobuf/descriptor.proto"):
        return True
    if base.endswith("phaser/options.proto"):
        return True
    return False

def _phaser_aspect_impl(target, ctx):
    direct_sources = []
    transitive_sources = depset()
    cpp_outputs = []
    symlink_headers = {}
    python_registers = []

    def add_output(base, source, direct):
        # Optional language outputs (.pybind.cc, .phaser.c.h, .rs) are declared
        # by _phaser_impl when the matching phaser_library attrs are set.
        cpp_outputs.append(paths.replace_extension(base, ".phaser.cc"))
        header = paths.replace_extension(base, ".phaser.h")
        cpp_outputs.append(header)
        if direct:
            # Short includes follow the source tree, even though a .msg's
            # generated path only retains the last three components.
            alias = _repository_path(source) if source.extension == "msg" else base
            symlink_headers[header] = paths.replace_extension(alias, ".phaser.h")

    info = _schema_info(target)
    if info:
        transitive_sources = info.transitive_sources
        direct_paths = {s.path: True for s in _to_list(info.direct_sources)}
        source_bases = []
        for s in _to_list(transitive_sources):
            base = _message_output_base(s)
            if _skip_phaser_generation(base):
                continue
            direct_sources.append(s)
            source_bases.append(base)
            add_output(base, s, s.path in direct_paths)

        # Dependency protos first, then anything else this target imports, then
        # this target's own files. Each register function binds its classes
        # before its methods, so a later file can return an earlier type.
        seen = {}

        def add_symbol(sym):
            if sym in seen:
                return
            seen[sym] = True
            python_registers.append(sym)

        if hasattr(ctx.rule.attr, "deps"):
            for dep in ctx.rule.attr.deps:
                if MessageInfo in dep:
                    for sym in dep[MessageInfo].python_registers:
                        add_symbol(sym)
        direct_syms = []
        for s in _to_list(info.direct_sources):
            base = _message_output_base(s)
            if _skip_phaser_generation(base):
                continue
            direct_syms.append(_python_register_symbol(base))
        for base in source_bases:
            sym = _python_register_symbol(base)
            if sym not in direct_syms:
                add_symbol(sym)
        for sym in direct_syms:
            add_symbol(sym)

    return [MessageInfo(
        direct_sources = direct_sources,
        transitive_sources = transitive_sources,
        cpp_outputs = cpp_outputs,
        symlink_headers = symlink_headers,
        python_registers = python_registers,
    )]

phaser_aspect = aspect(
    attr_aspects = ["deps"],
    provides = [MessageInfo],
    implementation = _phaser_aspect_impl,
)

# Run the Phaser driver once for the combined schema graph.
def _phaser_impl(ctx):
    frontend = ctx.attr.frontend
    if frontend not in ("protobuf", "ros", "c"):
        fail("phaser_library frontend must be 'protobuf', 'ros', or 'c', got: {}".format(frontend))
    if ctx.attr.rust and frontend != "c":
        fail("phaser_library rust=True requires frontend = \"c\"")
    arrow = ctx.attr.arrow or ctx.attr.avro or ctx.attr.parquet

    direct_sources = []
    transitive_sources = []
    output_names = {}
    symlink_headers = {}
    python_registers = {}

    # Merge before declaring outputs. A shared import can also be a direct
    # dependency, in which case it still needs its short header alias.
    for dep in ctx.attr.deps:
        info = dep[MessageInfo]
        direct_sources += info.direct_sources
        transitive_sources.append(info.transitive_sources)
        symlink_headers.update(info.symlink_headers)
        for out in info.cpp_outputs:
            output_names[out] = None
        for sym in info.python_registers:
            python_registers[sym] = None

    outputs = []
    cpp_outputs = []
    rust_files = []
    package_prefix = ctx.label.package + "/" if ctx.label.package else ""

    def declare_output(name, alias = None):
        file = ctx.actions.declare_file(ctx.attr.target_name + "/" + name)
        cpp_outputs.append(file)
        outputs.append(file)
        if ctx.attr.direct_header_symlinks and alias and alias.startswith(package_prefix):
            symlink = ctx.actions.declare_file(alias[len(package_prefix):])
            ctx.actions.symlink(output = symlink, target_file = file)
            outputs.append(symlink)
        return file

    for out in output_names:
        alias = symlink_headers.get(out)
        declare_output(out, alias)
        if not out.endswith(".phaser.h"):
            continue
        stem = out[:-len(".phaser.h")]
        if frontend == "c":
            c_alias = paths.replace_extension(alias, ".c.h") if alias else None
            declare_output(stem + ".phaser.c.h", c_alias)
        if ctx.attr.rust:
            rust_files.append(declare_output(stem + ".rs"))
        if ctx.attr.python:
            declare_output(stem + ".pybind.cc")

    _phaser_action(
        ctx,
        direct_sources,
        transitive_sources,
        ctx.bin_dir.path,
        ctx.attr.package_name,
        cpp_outputs,
        ctx.attr.add_namespace,
        ctx.attr.target_name,
        frontend,
        ctx.attr.enable_active_message,
        ctx.attr.ros_metadata,
        ctx.attr.protobuf,
        ctx.attr.ros,
        ctx.attr.bank,
        ctx.attr.debug_string,
        ctx.attr.rust,
        ctx.attr.python,
        arrow,
        ctx.attr.avro,
        ctx.attr.parquet,
    )

    if ctx.attr.python:
        if frontend != "protobuf":
            fail("phaser_library python bindings require frontend=protobuf")
        module_name = _sanitize_identifier(ctx.attr.target_name + "_py")
        umbrella = ctx.actions.declare_file(module_name + "_module.pybind.cc")
        ctx.actions.write(
            output = umbrella,
            content = _python_module_source(module_name, python_registers),
        )
        outputs.append(umbrella)

    # Keep supporting C++ libraries passed via deps, without guessing which
    # targets are schemas from a label suffix such as "_proto" or "_msg".
    cc_infos = [dep[CcInfo] for dep in ctx.attr.deps if CcInfo in dep and not _schema_info(dep)]
    return [
        DefaultInfo(files = depset(outputs)),
        PhaserGenInfo(rust_files = rust_files),
        cc_common.merge_cc_infos(direct_cc_infos = cc_infos),
    ]

_phaser_gen = rule(
    attrs = {
        "protoc": attr.label(
            executable = True,
            default = Label("//phaser/idl:phaser-protoc"),
            cfg = "exec",
        ),
        "phaser_plugin": attr.label(
            executable = True,
            default = Label("//phaser/compiler:phaser"),
            cfg = "exec",
        ),
        "deps": attr.label_list(
            aspects = [phaser_aspect],
        ),
        "add_namespace": attr.string(),
        "direct_header_symlinks": attr.bool(default = True),
        "package_name": attr.string(),
        "target_name": attr.string(),
        "frontend": attr.string(default = "protobuf"),
        "enable_active_message": attr.bool(default = False),
        "ros_metadata": attr.bool(default = False),
        "protobuf": attr.bool(default = True),
        "ros": attr.bool(default = True),
        "bank": attr.bool(default = True),
        "debug_string": attr.bool(default = True),
        "rust": attr.bool(default = False),
        "python": attr.bool(default = False),
        "arrow": attr.bool(default = False),
        "avro": attr.bool(default = False),
        "parquet": attr.bool(default = False),
    },
    implementation = _phaser_impl,
)

def _phaser_rust_crate_impl(ctx):
    out = ctx.actions.declare_file(ctx.label.name + ".rs")
    parts = [ctx.file.support] + ctx.attr.generated[PhaserGenInfo].rust_files
    quoted = []
    for part in parts:
        quoted.append("\"%s\"" % part.path)
    ctx.actions.run_shell(
        inputs = parts,
        outputs = [out],
        command = "cat %s > \"%s\"" % (" ".join(quoted), out.path),
        mnemonic = "PhaserRustCrate",
        progress_message = "Assembling Rust crate %s" % ctx.label,
    )
    return [DefaultInfo(files = depset([out]))]

_phaser_rust_crate = rule(
    attrs = {
        "generated": attr.label(mandatory = True, providers = [PhaserGenInfo]),
        "support": attr.label(
            default = Label("//phaser/runtime:rust_support.rs"),
            allow_single_file = True,
        ),
    },
    implementation = _phaser_rust_crate_impl,
)

def _rust_crate_name(name):
    ident = ""
    for i in range(len(name)):
        c = name[i]
        if c.isalnum() or c == "_":
            ident += c
        else:
            ident += "_"
    if not ident or ident[0].isdigit():
        ident = "_" + ident
    return ident

def _split_files_impl(ctx):
    files = []
    for file in ctx.files.deps:
        if file.extension != ctx.attr.ext:
            continue
        if ctx.attr.exclude_suffix and file.basename.endswith(ctx.attr.exclude_suffix):
            continue
        if ctx.attr.include_suffix and not file.basename.endswith(ctx.attr.include_suffix):
            continue
        files.append(file)

    return [DefaultInfo(files = depset(files))]

_split_files = rule(
    attrs = {
        "deps": attr.label_list(mandatory = True),
        "ext": attr.string(mandatory = True),
        "exclude_suffix": attr.string(default = ""),
        "include_suffix": attr.string(default = ""),
    },
    implementation = _split_files_impl,
)

def phaser_library(
        name,
        deps = [],
        runtime = "@phaser//phaser/runtime:phaser_runtime",
        add_namespace = "",
        enable_active_message = False,
        frontend = None,
        cc_deps = [],
        copts = [],
        direct_header_symlinks = True,
        ros_metadata = False,
        protobuf = True,
        ros = True,
        bank = True,
        debug_string = True,
        rust = False,
        python = False,
        arrow = False,
        avro = False,
        parquet = False,
        protoc = None,
        phaser_plugin = None):
    """
    Generate a cc_library for the schemas specified in deps.

    Args:
        name: name
        deps: proto_library or ros_msg_library targets to generate.
        runtime: label for phaser runtime.
        add_namespace: add given namespace to the message output
        enable_active_message: if True, generated message types get a public
            `phaser::ActiveMessage active_message` field, which holds a
            `std::any` (also enableable via the
            `active_message=true` plugin command-line option).
        frontend: generated API style: "protobuf", "ros", or "c".
            Omitted means "c" when rust is True, and "protobuf" otherwise.
        cc_deps: additional C++ dependencies required by generated headers,
            such as ROS1 message/runtime libraries for intrinsic ROS fields.
        copts: additional C++ compiler options for generated sources.
        direct_header_symlinks: create short direct-source header aliases.
            Disable this when generating multiple frontends from one proto target.
        ros_metadata: generate ROS datatype, definition, and MD5 functions.
        protobuf: generate protobuf-wire methods and BankInfo callbacks.
            Defaults to True. Set to False only when no client uses the
            protobuf wire format for these messages; bank lookups for the
            protobuf callbacks then return an error.
        ros: generate ROS-wire methods. Defaults to True. Set to False only
            when no client converts these messages to or from ROS wire.
        bank: generate PhaserBank registration (BankInfo tables, embedded
            file descriptors) and MessageInfo reflection
            (GetMessageInfoStatic). Defaults to True. Set to False only when
            no client looks messages up by name through the bank;
            GetMessageInfo() then returns the base-class nullptr.
        debug_string: generate DebugString(), operator<< and DebugDump().
            Defaults to True. Set to False only when no client prints these
            messages as text.
        rust: build a Rust crate named "<name>_rs" over the C API. Selects
            frontend "c" when frontend is omitted.
        python: also build a pybind11 module named `<name>_py`. Messages are
            exposed with the protobuf getter and setter API (`x`, `set_x`,
            `has_x`, `clear_x`, and the repeated `add_`/`size` methods). The
            ROS frontend is not supported.
        arrow: emit Arrow columnar methods on generated messages and depend on
            the Arrow plugin runtime. Implied by avro or parquet.
        avro: emit Avro conversion methods (implies arrow).
        parquet: emit Parquet conversion methods (implies arrow).
        protoc: optional host driver label (defaults to phaser-protoc).
        phaser_plugin: optional host plugin label (defaults to //phaser/compiler:phaser).
    """
    if frontend == None:
        frontend = "c" if rust else "protobuf"
    if frontend not in ("protobuf", "ros", "c"):
        fail("phaser_library frontend must be 'protobuf', 'ros', or 'c', got: {}".format(frontend))
    if rust and frontend != "c":
        fail("phaser_library rust=True requires frontend = \"c\"")
    if python and frontend != "protobuf":
        fail("phaser_library python bindings require frontend=protobuf")
    if avro or parquet:
        arrow = True

    output_package_name = native.package_name()
    repository_name = native.repository_name()
    if repository_name.startswith("@@"):
        repository_name = repository_name[2:]
    elif repository_name.startswith("@"):
        repository_name = repository_name[1:]
    if repository_name:
        output_package_name = paths.join("external", repository_name, output_package_name)

    phaser = name + "_phaser"
    _phaser_gen(
        name = phaser,
        protoc = protoc,
        phaser_plugin = phaser_plugin,
        deps = deps,
        add_namespace = add_namespace,
        direct_header_symlinks = direct_header_symlinks,
        package_name = output_package_name,
        target_name = name,
        enable_active_message = enable_active_message,
        frontend = frontend,
        ros_metadata = ros_metadata,
        protobuf = protobuf,
        ros = ros,
        bank = bank,
        debug_string = debug_string,
        rust = rust,
        python = python,
        arrow = arrow,
        avro = avro,
        parquet = parquet,
    )

    srcs = name + "_srcs"
    _split_files(
        name = srcs,
        ext = "cc",
        exclude_suffix = ".pybind.cc",
        deps = [phaser],
    )

    hdrs = name + "_hdrs"
    _split_files(
        name = hdrs,
        ext = "h",
        deps = [phaser],
    )

    libdeps = [phaser]
    if runtime != "":
        libdeps = libdeps + [runtime]
    # Generated sources register embedded FileDescriptorProtos with this
    # library. The descriptor is then available without linking the .pb.cc.
    # Without the bank there are no descriptors to register, and the library
    # does not need libprotobuf.
    if bank:
        libdeps.append(Label("//phaser/runtime:phaser_bank_protobuf"))
    if arrow:
        libdeps.append(Label("//phaser/plugins:arrow"))
    if avro:
        libdeps.append(Label("//phaser/plugins:avro"))
    if parquet:
        libdeps.append(Label("//phaser/plugins:parquet"))
    if frontend == "c":
        libdeps.append(Label("//phaser/runtime:phaser_c"))
    libdeps = libdeps + cc_deps

    # PhaserBank entries are registered by static initializers in the generated
    # sources. alwayslink keeps those objects when a binary depends on the
    # library but only calls the bank by message name.
    cc_library(
        name = name,
        alwayslink = True,
        # Static archives keep bank static initializers linked on armhf (QEMU
        # would not run registrars in un-loaded shared objects).
        linkstatic = True,
        copts = copts,
        srcs = [srcs],
        hdrs = [hdrs],
        deps = libdeps,
    )

    if rust:
        crate = name + "_rust_crate"
        _phaser_rust_crate(
            name = crate,
            generated = phaser,
        )
        rust_library(
            name = name + "_rs",
            srcs = [":" + crate],
            crate_name = _rust_crate_name(name),
            edition = "2021",
            target_compatible_with = select({
                "//platform:linux_arm32_setting": ["@platforms//:incompatible"],
                "//conditions:default": [],
            }),
            deps = [":" + name],
        )

    if python:
        py_name = _sanitize_identifier(name + "_py")
        py_srcs = name + "_py_srcs"
        _split_files(
            name = py_srcs,
            ext = "cc",
            include_suffix = ".pybind.cc",
            deps = [phaser],
        )
        pybind_extension(
            name = py_name,
            srcs = [py_srcs],
            deps = [name],
        )
