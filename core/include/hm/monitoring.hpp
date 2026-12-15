#pragma once
#include "hm/coordinator.hpp"
#include <filesystem>
#include <mutex>

namespace hm {
// Portable file management. The platform supplies user/config/executable paths.
class MonitoringSettings {
public:
  MonitoringSettings(const std::filesystem::path &home,
                     std::filesystem::path state, std::filesystem::path runner,
                     std::filesystem::path codex = {},
                     std::filesystem::path opencode = {});
  Json snapshot();
  void set_agent(const std::string &id, bool enabled);
  void set_patterns(const std::vector<std::string> &patterns);
  std::vector<std::string> patterns();

private:
  struct Client {
    std::string id, name;
    std::filesystem::path file;
  };
  std::vector<Client> clients_;
  std::filesystem::path state_, runner_;
  std::mutex mutex_;
  [[nodiscard]] std::string block(const Client &client) const;
  [[nodiscard]] std::vector<std::string> read_patterns() const;
};

// Case-insensitive substring matching against executable names, never
// arguments.
bool matches_process(std::string name,
                     const std::vector<std::string> &patterns);

struct ProcessSample {
  int pid;
  std::string identity, name;
  uint64_t cpu_nanoseconds, memory_bytes;
};
// Platform boundary: current user's processes and application paths.
std::vector<ProcessSample> collect_processes();
MonitoringSettings &monitoring_settings();

class ProcessMonitor {
public:
  Json sample(const std::vector<ProcessSample> &processes,
              const std::vector<std::string> &patterns,
              std::chrono::steady_clock::time_point now);

private:
  struct Previous {
    uint64_t cpu;
    std::chrono::steady_clock::time_point time;
  };
  std::map<std::string, Previous> previous_;
};
} // namespace hm
