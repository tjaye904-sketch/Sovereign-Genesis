#include "process_provider.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <memory>

#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <signal.h>
#include <unistd.h>

extern char** environ;

namespace sovereign::platform {

class LinuxProcessProvider final : public ProcessProvider {
public:
    ProcessResult Run(
        const std::vector<std::string>& argv,
        const ProcessOptions& options) const override;
};

ProcessResult LinuxProcessProvider::Run(const std::vector<std::string>& argv,
                         const ProcessOptions& options) const {
  ProcessResult result;
  if (argv.empty() || argv.front().empty()) {
    result.error = "empty_process_argv";
    return result;
  }
  for (const auto& argument : argv) {
    if (argument.find('\0') != std::string::npos) {
      result.error = "process_argument_contains_nul";
      return result;
    }
  }

  std::vector<char*> child_argv;
  child_argv.reserve(argv.size() + 1);
  for (const auto& argument : argv)
    child_argv.push_back(const_cast<char*>(argument.c_str()));
  child_argv.push_back(nullptr);

  std::vector<std::string> environment_storage;
  std::vector<char*> child_environment;
  const bool build_child_environment =
      options.environment_policy == ProcessEnvironmentPolicy::ExplicitOnly ||
      !options.environment.empty();
  if (build_child_environment) {
    for (std::size_t index = 0; index < options.environment.size(); ++index) {
      const auto& override_value = options.environment[index];
      const auto& key = override_value.first;
      const auto& value = override_value.second;
      if (key.empty() || key.find('=') != std::string::npos ||
          key.find('\0') != std::string::npos || value.find('\0') != std::string::npos) {
        result.error = "invalid_process_environment_override";
        return result;
      }
      for (std::size_t prior = 0; prior < index; ++prior) {
        if (options.environment[prior].first == key) {
          result.error = "duplicate_process_environment_override";
          return result;
        }
      }
    }
    if (options.environment_policy == ProcessEnvironmentPolicy::InheritAndOverride) {
      char** inherited_environment = ::environ;
      for (char** entry = inherited_environment; entry != nullptr && *entry != nullptr; ++entry) {
        const std::string existing(*entry);
        const auto equals = existing.find('=');
        if (equals == std::string::npos) continue;
        const auto key = existing.substr(0, equals);
        const bool replaced = std::any_of(options.environment.begin(), options.environment.end(),
            [&](const auto& item) { return item.first == key; });
        if (!replaced) environment_storage.push_back(existing);
      }
    }
    for (const auto& item : options.environment)
      environment_storage.push_back(item.first + "=" + item.second);
    child_environment.reserve(environment_storage.size() + 1);
    for (auto& item : environment_storage) child_environment.push_back(item.data());
    child_environment.push_back(nullptr);
  }

  std::string executable_path = argv.front();
  if (options.environment_policy == ProcessEnvironmentPolicy::ExplicitOnly &&
      executable_path.find('/') == std::string::npos) {
    const auto path_entry = std::find_if(options.environment.begin(), options.environment.end(),
        [](const auto& item) { return item.first == "PATH"; });
    if (path_entry == options.environment.end()) {
      result.error = "process_executable_path_required_for_explicit_environment";
      return result;
    }
    bool found_executable = false;
    std::size_t path_start = 0;
    while (path_start <= path_entry->second.size()) {
      const auto path_end = path_entry->second.find(':', path_start);
      const auto directory = path_entry->second.substr(path_start,
          path_end == std::string::npos ? std::string::npos : path_end - path_start);
      if (!directory.empty()) {
        const auto candidate = directory + "/" + argv.front();
        if (::access(candidate.c_str(), X_OK) == 0) {
          executable_path = candidate;
          found_executable = true;
          break;
        }
      }
      if (path_end == std::string::npos) break;
      path_start = path_end + 1;
    }
    if (!found_executable) {
      result.error = "process_executable_not_found_in_explicit_path";
      return result;
    }
  }

  int output_pipe[2] = {-1, -1};
  if (options.capture_stdout) {
    if (::pipe(output_pipe) != 0) {
      result.error = std::strerror(errno);
      return result;
    }
    for (const int fd : output_pipe) {
      const int descriptor_flags = ::fcntl(fd, F_GETFD);
      if (descriptor_flags < 0 || ::fcntl(fd, F_SETFD, descriptor_flags | FD_CLOEXEC) != 0) {
        result.error = "process_capture_cloexec_failed";
        ::close(output_pipe[0]);
        ::close(output_pipe[1]);
        return result;
      }
    }
  }

  FILE* input_file = nullptr;
  if (!options.stdin_data.empty()) {
    input_file = std::tmpfile();
    if (input_file == nullptr ||
        std::fwrite(options.stdin_data.data(), 1, options.stdin_data.size(), input_file) !=
            options.stdin_data.size() ||
        std::fflush(input_file) != 0 || std::fseek(input_file, 0, SEEK_SET) != 0) {
      result.error = "process_stdin_staging_failed";
      if (input_file) std::fclose(input_file);
      if (output_pipe[0] >= 0) ::close(output_pipe[0]);
      if (output_pipe[1] >= 0) ::close(output_pipe[1]);
      return result;
    }
  }

  if (input_file != nullptr) {
    const int input_fd = ::fileno(input_file);
    const int descriptor_flags = input_fd >= 0 ? ::fcntl(input_fd, F_GETFD) : -1;
    if (input_fd < 0 || descriptor_flags < 0 ||
        (input_fd != STDIN_FILENO &&
         ::fcntl(input_fd, F_SETFD, descriptor_flags | FD_CLOEXEC) != 0)) {
      result.error = "process_stdin_cloexec_failed";
      std::fclose(input_file);
      if (output_pipe[0] >= 0) ::close(output_pipe[0]);
      if (output_pipe[1] >= 0) ::close(output_pipe[1]);
      return result;
    }
  }

  posix_spawn_file_actions_t actions;
  int spawn_error = ::posix_spawn_file_actions_init(&actions);
  if (spawn_error != 0) {
    result.error = std::strerror(spawn_error);
    if (input_file) std::fclose(input_file);
    if (output_pipe[0] >= 0) ::close(output_pipe[0]);
    if (output_pipe[1] >= 0) ::close(output_pipe[1]);
    return result;
  }
  auto add_action = [&](int status) {
    if (spawn_error == 0 && status != 0) spawn_error = status;
  };
  if (input_file != nullptr)
    add_action(::posix_spawn_file_actions_adddup2(&actions, ::fileno(input_file), STDIN_FILENO));
  else if (!options.inherit_stdin)
    add_action(::posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0));

  if (options.capture_stdout) {
    add_action(::posix_spawn_file_actions_adddup2(&actions, output_pipe[1], STDOUT_FILENO));
    add_action(::posix_spawn_file_actions_addclose(&actions, output_pipe[0]));
    add_action(::posix_spawn_file_actions_addclose(&actions, output_pipe[1]));
  } else if (!options.inherit_output) {
    add_action(::posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0));
  }
  if (!options.inherit_output)
    add_action(::posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0));

  posix_spawnattr_t attributes;
  bool attributes_initialized = false;
  if (spawn_error == 0) {
    spawn_error = ::posix_spawnattr_init(&attributes);
    attributes_initialized = spawn_error == 0;
  }
  if (spawn_error == 0) {
    spawn_error = ::posix_spawnattr_setpgroup(&attributes, 0);
    if (spawn_error == 0)
      spawn_error = ::posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
  }

  pid_t child = -1;
  if (spawn_error == 0) {
    char** child_environment_pointer =
        build_child_environment ? child_environment.data() : environ;
    if (options.environment_policy == ProcessEnvironmentPolicy::ExplicitOnly) {
      spawn_error = ::posix_spawn(&child, executable_path.c_str(), &actions,
          &attributes, child_argv.data(), child_environment_pointer);
    } else {
      spawn_error = ::posix_spawnp(&child, argv.front().c_str(), &actions,
          &attributes, child_argv.data(), child_environment_pointer);
    }
  }

  if (attributes_initialized) ::posix_spawnattr_destroy(&attributes);
  ::posix_spawn_file_actions_destroy(&actions);
  if (input_file) std::fclose(input_file);
  if (output_pipe[1] >= 0) ::close(output_pipe[1]);
  if (spawn_error != 0) {
    result.error = std::strerror(spawn_error);
    if (output_pipe[0] >= 0) ::close(output_pipe[0]);
    return result;
  }
  result.started = true;

  if (output_pipe[0] >= 0) {
    const int flags = ::fcntl(output_pipe[0], F_GETFL, 0);
    if (flags < 0 || ::fcntl(output_pipe[0], F_SETFL, flags | O_NONBLOCK) != 0) {
      result.error = "process_capture_nonblocking_failed";
      (void)::kill(-child, SIGKILL);
      int status = 0;
      while (::waitpid(child, &status, 0) < 0 && errno == EINTR) {}
      ::close(output_pipe[0]);
      return result;
    }
  }

  const auto deadline = std::chrono::steady_clock::now() + options.timeout;
  const bool has_timeout = options.timeout.count() > 0;
  bool child_finished = false;
  bool output_finished = !options.capture_stdout;
  int child_status = 0;
  bool killed = false;

  while (!child_finished || !output_finished) {
    if (options.capture_stdout && !output_finished) {
      pollfd descriptor{output_pipe[0], POLLIN | POLLHUP, 0};
      (void)::poll(&descriptor, 1, 25);
      if (descriptor.revents != 0) {
        for (;;) {
          char buffer[8192];
          const auto count = ::read(output_pipe[0], buffer, sizeof(buffer));
          if (count > 0) {
            const auto bytes = static_cast<std::size_t>(count);
            if (bytes > options.max_stdout_bytes -
                    std::min(options.max_stdout_bytes, result.stdout_data.size())) {
              result.output_limit_exceeded = true;
              if (!killed) {
                (void)::kill(-child, SIGKILL);
                killed = true;
              }
            } else if (!result.output_limit_exceeded) {
              result.stdout_data.append(buffer, bytes);
            }
            continue;
          }
          if (count == 0) output_finished = true;
          else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
            output_finished = true;
          if (count < 0 && errno == EINTR) continue;
          break;
        }
      }
    } else if (!child_finished) {
      (void)::poll(nullptr, 0, 25);
    }

    if (!child_finished) {
      const auto waited = ::waitpid(child, &child_status, WNOHANG);
      if (waited == child) child_finished = true;
      else if (waited < 0 && errno != EINTR) {
        result.error = std::strerror(errno);
        child_finished = true;
      }
    }

    if ((!child_finished || !output_finished) && has_timeout &&
        std::chrono::steady_clock::now() >= deadline) {
      result.timed_out = true;
      if (!killed) (void)::kill(-child, SIGKILL);
      killed = true;
      while (::waitpid(child, &child_status, 0) < 0 && errno == EINTR) {}
      child_finished = true;
    }

    if (result.output_limit_exceeded && !killed) {
      (void)::kill(-child, SIGKILL);
      killed = true;
      if (!child_finished) {
        while (::waitpid(child, &child_status, 0) < 0 && errno == EINTR) {}
        child_finished = true;
      }
    }

    if (child_finished && options.capture_stdout && !output_finished) {
      // Drain bytes already written by the child before observing EOF.
      pollfd descriptor{output_pipe[0], POLLIN | POLLHUP, 0};
      (void)::poll(&descriptor, 1, 25);
      if (descriptor.revents == 0 && killed) output_finished = true;
    }
  }

  if (output_pipe[0] >= 0) ::close(output_pipe[0]);
  if (result.timed_out) result.exit_code = 124;
  else if (result.output_limit_exceeded) result.exit_code = 125;
  else if (WIFEXITED(child_status)) result.exit_code = WEXITSTATUS(child_status);
  else if (WIFSIGNALED(child_status)) result.exit_code = 128 + WTERMSIG(child_status);
  return result;
}

std::shared_ptr<const ProcessProvider> CreateNativeProcessProvider() {
    return std::make_shared<LinuxProcessProvider>();
}

} // namespace sovereign::platform
