#include "check.hpp"
#include "hm/monitoring.hpp"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <unistd.h>

namespace {
std::string read(const std::filesystem::path &path)
{
  std::ifstream input(path);
  return {std::istreambuf_iterator<char>(input), {}};
}
template <typename Operation> bool fails(Operation operation)
{
  try {
    operation();
  } catch (const std::exception &) {
    return true;
  }
  return false;
}
} // namespace
int main()
{
  namespace fs = std::filesystem;
  auto root =
      fs::temp_directory_path() /
      ("hm-monitoring-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  fs::create_directories(root / ".codex");
  auto runner = root / "app with 'quote/hm-run";
  fs::create_directories(runner.parent_path());
  std::ofstream(runner) << "test runner";
  auto instructions = root / ".codex/AGENTS.md";
  std::ofstream(instructions) << "Keep these instructions.\n";
  hm::MonitoringSettings settings(root, root / "state", runner);
  require(settings.snapshot()["agents"][0]["enabled"] == false,
          "No agent setup or process selection is enabled by default");
  require(!fs::exists(root / ".claude"),
          "Inspecting settings never installs agent instructions");
  settings.set_agent("codex", true);
  auto installed = read(instructions);
  require(installed.starts_with("Keep these instructions.\n"),
          "Installation preserves existing instructions");
  require(installed.find("'\\''") != std::string::npos,
          "Runner shell paths escape quotes");
  require(read(instructions.string() + ".hugin-munin-backup") ==
              "Keep these instructions.\n",
          "The original file is backed up");
  settings.set_agent("codex", true);
  require(read(instructions) == installed,
          "Repeated installation is idempotent");
  std::ofstream(instructions, std::ios::app) << "Later user edit.\n";
  settings.set_agent("codex", false);
  require(
      read(instructions).find("Later user edit.") != std::string::npos &&
          read(instructions).find("hugin-munin:start") == std::string::npos,
      "Disabling removes only the managed block, preserving later user edits");
  std::ofstream(instructions) << "<!-- hugin-munin:start -->\nUnfinished block";
  auto malformed = read(instructions);
  require(fails([&] { settings.set_agent("codex", true); }) &&
              read(instructions) == malformed,
          "Malformed markers fail without changing user instructions");
  fs::remove(instructions);
  fs::create_symlink(runner, instructions);
  require(fails([&] { settings.set_agent("codex", true); }),
          "Instruction symlinks are not replaced");
  fs::remove(instructions);
  std::ofstream(root / ".codex/AGENTS.override.md") << "Global override\n";
  hm::MonitoringSettings override_settings(root, root / "state", runner);
  override_settings.set_agent("codex", true);
  require(
      !fs::exists(instructions) &&
          read(root / ".codex/AGENTS.override.md").find("hugin-munin:start") !=
              std::string::npos,
      "Codex's active global override receives instructions");
  settings.set_agent("claude", true);
  require(
      read(root / ".claude/CLAUDE.md").find("Other agent apps must ignore") !=
          std::string::npos,
      "Claude instructions do not opt OpenCode in through its fallback");
  settings.set_agent("opencode", true);
  require(fs::exists(root / ".config/opencode/AGENTS.md"),
          "OpenCode gets global instructions");
  settings.set_patterns({" Python ", "NODE", "python", ""});
  require(settings.patterns() == std::vector<std::string>({"python", "node"}),
          "Process selection is normalized, deduplicated and persisted");
  require(hm::matches_process("Python3.14", settings.patterns()) &&
              !hm::matches_process("zsh", settings.patterns()),
          "Only selected executable names match");
  require(fails([&] { settings.set_patterns({"/bin/python"}); }) &&
              settings.patterns().size() == 2,
          "Invalid selection preserves saved filters");
  hm::MonitoringSettings reloaded(root, root / "state", runner);
  require(reloaded.patterns() == settings.patterns(),
          "Selection survives settings recreation");
  hm::ProcessMonitor monitor;
  auto now = std::chrono::steady_clock::now();
  std::vector<hm::ProcessSample> processes{
      {42, "42:start1", "Python", 1000000000, 2048},
      {43, "43:start1", "zsh", 0, 100}};
  auto first = monitor.sample(processes, {"python"}, now);
  require(first.size() == 1 && first[0]["cpu_percent"].is_null(),
          "First CPU sample is unknown, with no unmatched processes");
  processes[0].cpu_nanoseconds += 2000000000;
  auto second =
      monitor.sample(processes, {"python"}, now + std::chrono::seconds(1));
  require(std::abs(second[0]["cpu_percent"].get<double>() - 200) < 0.001 &&
              second[0]["memory_bytes"] == 2048,
          "CPU can exceed one core and resident memory is reported");
  processes[0].identity = "42:start2";
  require(monitor
              .sample(processes, {"python"},
                      now + std::chrono::seconds(2))[0]["cpu_percent"]
              .is_null(),
          "Reused PIDs do not inherit another process's CPU history");
  require(monitor.sample({}, {"python"}, now).empty(),
          "Exited processes disappear");
  require(monitor.sample(processes, {}, now).empty(),
          "Empty selection disables monitoring");
  fs::remove(runner);
  require(fails([&] { settings.set_agent("claude", true); }),
          "Missing runner cannot be installed");
  auto live = hm::collect_processes();
  require(std::ranges::any_of(live,
                              [](const auto &process) {
                                return process.pid == getpid() &&
                                       process.name == "monitoring_test" &&
                                       process.memory_bytes > 0;
                              }),
          "macOS collector finds this user-owned executable and its resident "
          "memory");
  fs::remove_all(root);
}
