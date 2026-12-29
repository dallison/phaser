#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "phaser/idl/parser.h"
#include "phaser/idl/wire.h"

extern char** environ;

namespace phaser::idl {
namespace {

namespace fs = std::filesystem;
using Error = std::runtime_error;

[[noreturn]] void Fail(const std::string& operation, int code = errno) {
  throw Error(operation + ": " + std::strerror(code));
}

std::string ReadFile(const fs::path& path) {
  std::ifstream input(path, std::ios::binary);
  if (!input) Fail(path.string());
  std::string data;
  char buffer[16384];
  while (input.read(buffer, sizeof(buffer)))
    data.append(buffer, sizeof(buffer));
  if (!input.eof() || input.bad()) throw Error(path.string() + ": read failed");
  data.append(buffer, static_cast<size_t>(input.gcount()));
  return data;
}

// Virtual import names and plugin output names are portable relative paths,
// not disk paths. Reject aliases instead of normalizing untrusted components.
void CheckName(const std::string& name) {
  if (name.empty() || name.find('\0') != std::string::npos ||
      name.find_first_of("\\:") != std::string::npos ||
      name.find("//") != std::string::npos || name.front() == '/') {
    throw Error("invalid relative path: " + name);
  }
  for (const auto& part : fs::path(name)) {
    if (part.empty() || part == "." || part == "..") {
      throw Error("invalid relative path: " + name);
    }
  }
}

class Imports {
 public:
  void Add(const std::string& paths) {
    size_t start = 0;
    for (;;) {
      const auto end = paths.find(':', start);
      std::string dir = paths.substr(start, end - start);
      std::string prefix;
      const auto eq = dir.find('=');
      if (eq != std::string::npos && !fs::is_directory(dir)) {
        prefix = dir.substr(0, eq);
        dir.erase(0, eq + 1);
        if (!prefix.empty() && prefix.back() == '/') prefix.pop_back();
        if (!prefix.empty()) {
          CheckName(prefix);
          prefix += '/';
        }
      }
      if (dir.empty()) throw Error("empty directory in --proto_path");
      roots_.push_back({prefix, fs::absolute(dir).lexically_normal()});
      if (end == std::string::npos) break;
      start = end + 1;
    }
  }

  // Keep the spelling of Bazel's symlinked inputs under _virtual_imports.
  // Resolving symlinks before stripping the root would change descriptor names.
  std::string Input(const std::string& input) {
    if (fs::exists(input)) {
      const auto disk = fs::absolute(input).lexically_normal();
      for (const auto& root : roots_) {
        auto relative = disk.lexically_relative(root.dir);
        if (relative.empty() || *relative.begin() == "..") continue;
        auto name = root.prefix + relative.string();
        auto resolved = Resolve(name);
        if (!fs::equivalent(resolved, input)) {
          throw Error(input + ": shadowed by " + resolved.string() +
                      "; check --proto_path order");
        }
        return RegisterInput(name, resolved);
      }
      throw Error(input + ": not within any --proto_path");
    }
    // A command-line argument may itself be an import name.
    auto name = fs::path(input).lexically_normal().string();
    return RegisterInput(name, Resolve(name));
  }

  fs::path Resolve(const std::string& name) const {
    CheckName(name);
    for (const auto& root : roots_) {
      if (name.compare(0, root.prefix.size(), root.prefix) != 0) continue;
      auto path = root.dir / name.substr(root.prefix.size());
      if (fs::is_regular_file(path)) return path;
    }
    // A package can itself be an include directory (e.g. -I. in my_pkg).
    // Only expose its msg/ subtree under the inferred package prefix.
    if (fs::path(name).extension() == ".msg") {
      auto it = packages_.find(fs::path(name).parent_path().string());
      if (it != packages_.end()) {
        auto path = it->second / fs::path(name).filename();
        if (fs::is_regular_file(path)) return path;
      }
    }
    throw Error(name + ": file not found in --proto_path");
  }

 private:
  std::string RegisterInput(const std::string& name, const fs::path& disk) {
    const fs::path path(name);
    if (path.extension() != ".msg") return name;
    const auto msg = path.parent_path();
    if (msg.filename() != "msg") {
      throw Error(name + ": expected package/msg/Message.msg");
    }
    // A virtual prefix (-Imy_pkg=dir) takes precedence over the disk name.
    auto package = msg.parent_path().filename();
    if (package.empty()) package = disk.parent_path().parent_path().filename();
    const auto prefix = (package / "msg").string();
    auto [it, inserted] = packages_.emplace(prefix, disk.parent_path());
    if (!inserted && !fs::equivalent(it->second, disk.parent_path())) {
      throw Error(name + ": conflicting ROS package roots for " +
                  package.string());
    }
    const auto canonical = prefix + "/" + path.filename().string();
    if (!fs::equivalent(Resolve(canonical), disk)) {
      throw Error(name + ": shadowed ROS input " + canonical);
    }
    return canonical;
  }

  struct Root {
    std::string prefix;
    fs::path dir;
  };
  std::vector<Root> roots_;
  std::map<std::string, fs::path> packages_;
};

struct Output {
  std::string name, parameter;
  fs::path dir;
};

struct Options {
  Imports imports;
  std::vector<std::string> inputs;
  std::vector<Output> outputs;
  std::map<std::string, std::string> plugins;
};

std::vector<std::string> ExpandArguments(int argc, char** argv) {
  std::vector<std::string> args;
  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    if (arg.empty() || arg.front() != '@') {
      args.push_back(arg);
      continue;
    }
    // Like protoc, take each line literally, including spaces.
    std::istringstream lines(ReadFile(arg.substr(1)));
    while (std::getline(lines, arg)) {
      if (!arg.empty() && arg.back() == '\r') arg.pop_back();
      if (arg.find('\0') != std::string::npos) {
        throw Error("NUL in argument file");
      }
      if (!arg.empty()) args.push_back(arg);
    }
  }
  return args;
}

void AppendOption(std::string& parameter, const std::string& value) {
  if (!parameter.empty() && !value.empty()) parameter += ',';
  parameter += value;
}

bool ParseArguments(const std::vector<std::string>& args, Options& options) {
  bool has_path = false;
  std::map<std::string, std::string> parameters;
  for (size_t i = 0; i < args.size(); ++i) {
    const auto& arg = args[i];
    if (arg == "--help" || arg == "-h") {
      std::cout << R"(Usage: phaser-protoc [OPTIONS] FILES
  FILES                        .proto or package/msg/Name.msg (type name := tag)
  -IPATH, --proto_path=PATH    Search [VIRTUAL=]DIRECTORY for imports
  --plugin=[NAME=]PATH         Specify a plugin executable
  --NAME_out=[OPTIONS:]DIR     Run protoc-gen-NAME (from PATH by default)
  --NAME_opt=OPTIONS           Append comma-separated plugin options
  --experimental_allow_proto3_optional   Accepted for compatibility
  @FILE                        Read one literal argument per line
)";
      return false;
    }
    if (arg == "--version") {
      std::cout << "phaser-protoc 1.0.0\n";
      return false;
    }
    if (arg.empty() || arg[0] != '-') {
      options.inputs.push_back(arg);
      continue;
    }
    const bool short_path = arg.compare(0, 2, "-I") == 0;
    const auto eq = arg.find('=');
    const auto flag = short_path ? "-I" : arg.substr(0, eq);
    if (flag == "--experimental_allow_proto3_optional") continue;
    auto value = [&]() -> std::string {
      if (short_path && arg.size() > 2) return arg.substr(2);
      if (eq != std::string::npos) return arg.substr(eq + 1);
      if (++i == args.size() || args[i].compare(0, 1, "-") == 0) {
        throw Error("missing value for " + flag);
      }
      return args[i];
    };
    if (short_path || flag == "--proto_path") {
      options.imports.Add(value());
      has_path = true;
    } else if (flag == "--plugin") {
      const auto spec = value();
      const auto split = spec.find('=');
      auto name = split == std::string::npos
                      ? fs::path(spec).filename().string()
                      : spec.substr(0, split);
      auto path = split == std::string::npos ? spec : spec.substr(split + 1);
      if (name.empty() || path.empty()) throw Error("invalid --plugin=" + spec);
      options.plugins[name] = path;
    } else {
      if (flag.size() <= 6 || flag.compare(0, 2, "--") != 0 ||
          (flag.substr(flag.size() - 4) != "_out" &&
           flag.substr(flag.size() - 4) != "_opt")) {
        throw Error("unknown flag: " + flag);
      }
      const auto name = flag.substr(2, flag.size() - 6);
      CheckName(name);
      if (name.find('/') != std::string::npos) throw Error("invalid " + flag);
      auto spec = value();
      if (flag.substr(flag.size() - 4) == "_opt") {
        AppendOption(parameters[name], spec);
      } else {
        const auto colon = spec.find(':');
        std::string parameter;
        if (colon != std::string::npos) {
          parameter = spec.substr(0, colon);
          spec.erase(0, colon + 1);
        }
        if (spec.empty()) throw Error("missing output directory for " + flag);
        options.outputs.push_back({name, parameter, spec});
      }
    }
  }
  if (!has_path) options.imports.Add(".");
  if (options.inputs.empty()) throw Error("missing input file");
  if (options.outputs.empty()) throw Error("missing output directive");
  // --NAME_opt applies to *every* invocation, even earlier --NAME_out flags.
  for (const auto& [name, parameter] : parameters) {
    bool used = false;
    for (auto& out : options.outputs) {
      if (out.name != name) continue;
      AppendOption(out.parameter, parameter);
      used = true;
    }
    if (!used) throw Error("--" + name + "_opt without --" + name + "_out");
  }
  return true;
}

class Fd {
 public:
  explicit Fd(int fd = -1) : fd_(fd) {}
  Fd(const Fd&) = delete;
  Fd& operator=(const Fd&) = delete;
  ~Fd() { Reset(); }
  int Get() const { return fd_; }
  int Reset(int fd = -1) {
    const auto old = std::exchange(fd_, fd);
    return old < 0 ? 0 : close(old);
  }

 private:
  int fd_;
};

struct Pipe {
  Fd reader, writer;
  Pipe() {
    int ends[2];
    if (pipe(ends) < 0) Fail("pipe");
    reader.Reset(ends[0]);
    writer.Reset(ends[1]);
  }
};

pid_t StartPlugin(std::string executable, bool search, Pipe& in, Pipe& out) {
  posix_spawn_file_actions_t actions;
  int error = posix_spawn_file_actions_init(&actions);
  if (error) Fail("posix_spawn_file_actions_init", error);
  // Close parent ends first in case stdin or stdout was initially closed.
  auto close_end = [&](int fd) {
    if (!error) error = posix_spawn_file_actions_addclose(&actions, fd);
  };
  auto redirect = [&](int fd, int target) {
    if (fd == target || error) return;
    error = posix_spawn_file_actions_adddup2(&actions, fd, target);
    close_end(fd);
  };
  close_end(in.writer.Get());
  close_end(out.reader.Get());
  redirect(in.reader.Get(), STDIN_FILENO);
  redirect(out.writer.Get(), STDOUT_FILENO);
  pid_t pid = -1;
  if (!error) {
    char* args[] = {executable.data(), nullptr};
    auto spawn = search ? posix_spawnp : posix_spawn;
    error = spawn(&pid, args[0], &actions, nullptr, args, environ);
  }
  posix_spawn_file_actions_destroy(&actions);
  if (error) Fail("cannot execute " + executable, error);
  in.reader.Reset();
  out.writer.Reset();
  return pid;
}

void Nonblocking(int fd) {
  const int flags = fcntl(fd, F_GETFL);
  if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) Fail("fcntl");
}

// A plugin may fill stdout before consuming all of stdin. Drain both pipes
// concurrently, and keep reading errors even if the plugin closes stdin early.
bool Exchange(Fd& in, Fd& out, std::string_view request,
              std::string& response) {
  Nonblocking(in.Get());
  Nonblocking(out.Get());
  if (request.empty()) in.Reset();
  while (in.Get() >= 0 || out.Get() >= 0) {
    pollfd fds[] = {{in.Get(), POLLOUT, 0}, {out.Get(), POLLIN, 0}};
    if (poll(fds, 2, -1) < 0) {
      if (errno == EINTR) continue;
      Fail("poll");
    }
    if (fds[0].revents) {
      auto n = write(in.Get(), request.data(), request.size());
      if (n > 0) {
        request.remove_prefix(static_cast<size_t>(n));
        if (request.empty()) in.Reset();
      } else if (n == 0 || errno == EPIPE) {
        in.Reset();
      } else if (errno != EINTR && errno != EAGAIN) {
        Fail("writing plugin request");
      }
    }
    if (fds[1].revents) {
      char buffer[16384];
      auto n = read(out.Get(), buffer, sizeof(buffer));
      if (n > 0) {
        response.append(buffer, static_cast<size_t>(n));
      } else if (n == 0) {
        out.Reset();
      } else if (errno != EINTR && errno != EAGAIN) {
        Fail("reading plugin response");
      }
    }
  }
  return request.empty();
}

Response RunPlugin(const std::string& name, const Options& options,
                   const std::string& request) {
  const auto plugin = "protoc-gen-" + name;
  auto it = options.plugins.find(plugin);
  const bool search = it == options.plugins.end();
  Pipe in, out;
  const pid_t pid = StartPlugin(search ? plugin : it->second, search, in, out);
  std::string bytes;
  bool sent;
  int status;
  // Ignore SIGPIPE only in this single-threaded driver, not in the plugins.
  auto previous = signal(SIGPIPE, SIG_IGN);
  try {
    if (previous == SIG_ERR) Fail("signal");
    sent = Exchange(in.writer, out.reader, request, bytes);
  } catch (...) {
    if (previous != SIG_ERR) signal(SIGPIPE, previous);
    kill(pid, SIGKILL);
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    throw;
  }
  signal(SIGPIPE, previous);
  while (waitpid(pid, &status, 0) < 0) {
    if (errno != EINTR) Fail("waitpid");
  }
  if (WIFSIGNALED(status)) {
    throw Error(plugin + " killed by signal " +
                std::to_string(WTERMSIG(status)));
  }
  if (!WIFEXITED(status)) throw Error(plugin + " terminated abnormally");
  if (WEXITSTATUS(status) != 0) {
    throw Error(plugin + " exited with status " +
                std::to_string(WEXITSTATUS(status)));
  }
  Response response;
  try {
    response = DecodeResponse(bytes);
  } catch (const Error& e) {
    throw Error(plugin + ": invalid response: " + e.what());
  }
  if (!response.error.empty()) throw Error(response.error);
  if (!sent) throw Error(plugin + " closed stdin before reading the request");
  return response;
}

void Insert(std::string& target, const OutputFile& file) {
  const auto marker =
      target.find("@@protoc_insertion_point(" + file.insertion_point + ")");
  if (marker == std::string::npos) {
    throw Error(file.name +
                ": insertion point not found: " + file.insertion_point);
  }
  if (file.content.empty()) return;
  const bool inline_marker =
      marker >= 3 && target.compare(marker - 3, 3, "/* ") == 0;
  const auto line = inline_marker ? marker - 3 : target.rfind('\n', marker) + 1;
  const auto indent =
      target.substr(line, target.find_first_not_of(" \t", line) - line);
  std::istringstream lines(file.content);
  std::string text, part;
  while (std::getline(lines, part)) text += indent + part + '\n';
  target.insert(line, text);
}

using Files = std::map<std::string, std::string>;

void Collect(Files& files, std::vector<OutputFile>& chunks) {
  for (size_t i = 0; i < chunks.size();) {
    auto& file = chunks[i++];
    if (file.name.empty()) throw Error("output chunk without a file name");
    CheckName(file.name);
    while (i < chunks.size() && chunks[i].name.empty()) {
      if (!chunks[i].insertion_point.empty()) {
        throw Error("insertion point without a file name");
      }
      file.content += chunks[i++].content;
    }
    if (!file.insertion_point.empty()) {
      auto it = files.find(file.name);
      if (it == files.end())
        throw Error(file.name + ": no file to insert into");
      Insert(it->second, file);
    } else if (!files.emplace(file.name, std::move(file.content)).second) {
      throw Error(file.name + ": tried to write the same file twice");
    }
  }
}

// Only the user chooses the root. Walk plugin-provided components relative
// to open directories, never following a symlink out of the output tree.
void WriteFile(const fs::path& root, const std::string& name,
               const std::string& data) {
  Fd dir(open(root.c_str(), O_RDONLY | O_DIRECTORY));
  if (dir.Get() < 0) Fail(root.string());
  const fs::path path(name);
  for (const auto& part : path.parent_path()) {
    if (mkdirat(dir.Get(), part.c_str(), 0777) < 0 && errno != EEXIST)
      Fail(name);
    int next =
        openat(dir.Get(), part.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (next < 0) Fail(name);
    dir.Reset(next);
  }
  Fd file(openat(dir.Get(), path.filename().c_str(),
                 O_WRONLY | O_CREAT | O_NOFOLLOW | O_NONBLOCK, 0666));
  if (file.Get() < 0) Fail(name);
  struct stat info{};
  if (fstat(file.Get(), &info) < 0) Fail(name);
  if (!S_ISREG(info.st_mode) || info.st_nlink != 1) {
    throw Error(name + ": refusing to overwrite linked or non-regular file");
  }
  if (ftruncate(file.Get(), 0) != 0) Fail(name);
  size_t pos = 0;
  while (pos < data.size()) {
    auto n = write(file.Get(), data.data() + pos, data.size() - pos);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) Fail(name);
    pos += static_cast<size_t>(n);
  }
  if (file.Reset() < 0) Fail(name);
}

int Run(int argc, char** argv) {
  Options options;
  if (!ParseArguments(ExpandArguments(argc, argv), options)) return 0;
  for (auto& input : options.inputs) input = options.imports.Input(input);
  auto compilation = Compile(options.inputs, [&](const std::string& name) {
    return ReadFile(options.imports.Resolve(name));
  });

  // Share staged files across invocations for insertion points. Don't touch
  // disk until every plugin has completed and all responses are valid.
  std::map<fs::path, Files> outputs;
  for (const auto& out : options.outputs) {
    try {
      if (!fs::is_directory(out.dir)) {
        throw Error(out.dir.string() + ": not an output directory");
      }
      auto& files = outputs[fs::canonical(out.dir)];
      compilation.request.parameter = out.parameter;
      auto response =
          RunPlugin(out.name, options, EncodeRequest(compilation.request));
      if (compilation.has_proto3_optional &&
          !(response.supported_features & 1)) {
        throw Error("protoc-gen-" + out.name +
                    " does not support proto3 optional fields");
      }
      Collect(files, response.files);
    } catch (const Error& e) {
      throw Error("--" + out.name + "_out: " + e.what());
    }
  }
  for (const auto& [root, files] : outputs) {
    for (const auto& [name, data] : files) WriteFile(root, name, data);
  }
  return 0;
}

}  // namespace
}  // namespace phaser::idl

int main(int argc, char** argv) {
  try {
    return phaser::idl::Run(argc, argv);
  } catch (const std::exception& e) {
    std::cerr << "phaser-protoc: " << e.what() << '\n';
    return 1;
  }
}
