#include "hm/monitoring.hpp"
#include <array>
#include <cstdlib>
#include <libproc.h>
#include <mach-o/dyld.h>
#include <pwd.h>
#include <stdexcept>
#include <unistd.h>

namespace hm {
std::vector<ProcessSample> collect_processes()
{
  // Extra space accommodates processes spawned between the sizing and read
  // calls.
  int bytes = proc_listpids(PROC_UID_ONLY, getuid(), nullptr, 0);
  if (bytes <= 0)
    throw std::runtime_error("Cannot list user processes");
  std::vector<pid_t> pids(static_cast<size_t>(bytes) / sizeof(pid_t) + 256);
  bytes = proc_listpids(PROC_UID_ONLY, getuid(), pids.data(),
                        static_cast<int>(pids.size() * sizeof(pid_t)));
  if (bytes <= 0)
    throw std::runtime_error("Cannot read user processes");
  pids.resize(static_cast<size_t>(bytes) / sizeof(pid_t));
  std::vector<ProcessSample> result;
  for (auto pid : pids) {
    if (pid <= 0)
      continue;
    struct proc_taskallinfo info{};
    if (proc_pidinfo(pid, PROC_PIDTASKALLINFO, 0, &info, sizeof(info)) !=
        sizeof(info))
      continue; // Exited or inaccessible processes are expected during
                // enumeration.
    if (info.pbsd.pbi_uid != getuid())
      continue;
    std::array<char, PROC_PIDPATHINFO_MAXSIZE> path{};
    if (proc_pidpath(pid, path.data(), static_cast<uint32_t>(path.size())) <= 0)
      continue;
    auto name = std::filesystem::path(path.data()).filename().string();
    auto identity = std::to_string(pid) + ":" +
                    std::to_string(info.pbsd.pbi_start_tvsec) + ":" +
                    std::to_string(info.pbsd.pbi_start_tvusec);
    result.push_back({pid, identity, name,
                      info.ptinfo.pti_total_user + info.ptinfo.pti_total_system,
                      info.ptinfo.pti_resident_size});
  }
  return result;
}
MonitoringSettings &monitoring_settings()
{
  static MonitoringSettings settings = [] {
    passwd entry{};
    passwd *found = nullptr;
    std::array<char, 16384> strings{};
    if (getpwuid_r(getuid(), &entry, strings.data(), strings.size(), &found) !=
            0 ||
        !found)
      throw std::runtime_error("Cannot locate user home");
    auto home = std::filesystem::path(found->pw_dir);
    std::array<char, 4096> executable{};
    uint32_t size = executable.size();
    if (_NSGetExecutablePath(executable.data(), &size))
      throw std::runtime_error("Cannot locate hm-run");
    auto runner =
        std::filesystem::weakly_canonical(executable.data()).parent_path() /
        "hm-run";
    // These are the client-documented configuration root overrides.
    // The app and its tests never mutate their environment; hm-run's setenv
    // calls execute in a separate process. These reads cannot race a writer.
    // NOLINTBEGIN(concurrency-mt-unsafe)
    const char *codex = std::getenv("CODEX_HOME");
    const char *xdg = std::getenv("XDG_CONFIG_HOME");
    // NOLINTEND(concurrency-mt-unsafe)
    return MonitoringSettings(
        home, home / "Library/Application Support/HuginMunin", runner,
        codex && *codex ? std::filesystem::path(codex) : home / ".codex",
        xdg && *xdg ? std::filesystem::path(xdg) / "opencode"
                    : home / ".config/opencode");
  }();
  return settings;
}
} // namespace hm
