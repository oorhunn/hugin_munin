#include "hm/monitoring.hpp"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace hm {
namespace {
namespace fs = std::filesystem;
constexpr auto begin = "<!-- hugin-munin:start -->";
constexpr auto end = "<!-- hugin-munin:end -->";
std::string read(const fs::path &path)
{
  if (fs::is_symlink(path))
    throw std::runtime_error("Instruction/config symlinks are not supported: " +
                             path.string());
  if (!fs::exists(path))
    return {};
  if (!fs::is_regular_file(path))
    throw std::runtime_error("Expected a regular, non-symlink file: " +
                             path.string());
  std::ifstream input(path, std::ios::binary);
  if (!input)
    throw std::runtime_error("Cannot read " + path.string());
  std::string content{std::istreambuf_iterator<char>(input), {}};
  if (input.bad())
    throw std::runtime_error("Read failed: " + path.string());
  return content;
}
std::pair<size_t, size_t> markers(const std::string &text)
{
  auto first = text.find(begin);
  auto last = text.find(end);
  if (first == std::string::npos && last == std::string::npos)
    return {first, last};
  if (first == std::string::npos || last == std::string::npos || last < first ||
      text.find(begin, first + 1) != std::string::npos ||
      text.find(end, last + 1) != std::string::npos)
    throw std::runtime_error("Malformed Hugin & Munin instruction block; "
                             "repair it before changing this integration");
  return {first, last + std::char_traits<char>::length(end)};
}
void write(const fs::path &path, const std::string &content, bool backup)
{
  fs::create_directories(path.parent_path());
  // Recheck the target before replacing it. Never follow instruction symlinks.
  if (fs::is_symlink(path) || (fs::exists(path) && !fs::is_regular_file(path)))
    throw std::runtime_error("Unsafe target: " + path.string());
  auto temporary = path;
  temporary += ".hugin-munin-tmp";
  if (fs::exists(temporary) || fs::is_symlink(temporary))
    throw std::runtime_error("Temporary file already exists: " +
                             temporary.string());
  try {
    std::ofstream output(temporary, std::ios::binary);
    if (!output)
      throw std::runtime_error("Cannot write " + temporary.string());
    fs::permissions(temporary, fs::perms::owner_read | fs::perms::owner_write);
    output << content;
    output.close();
    if (!output)
      throw std::runtime_error("Write failed: " + temporary.string());
    if (fs::exists(path)) {
      fs::permissions(temporary, fs::status(path).permissions());
      if (backup) {
        auto copy = path;
        copy += ".hugin-munin-backup";
        if (!fs::exists(copy) && !fs::is_symlink(copy))
          fs::copy_file(path, copy);
      }
    }
    fs::rename(temporary, path);
  } catch (...) {
    fs::remove(temporary);
    throw;
  }
}
std::string lower(std::string value)
{
  std::ranges::transform(value, value.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return value;
}
std::string quote(const std::string &value)
{
  std::string result = "'";
  for (char c : value)
    result += c == '\'' ? "'\\''" : std::string(1, c);
  return result + "'";
}
} // namespace
MonitoringSettings::MonitoringSettings(const fs::path &home, fs::path state,
                                       fs::path runner, fs::path codex,
                                       fs::path opencode)
    : state_(std::move(state)), runner_(std::move(runner))
{
  if (codex.empty())
    codex = home / ".codex";
  if (opencode.empty())
    opencode = home / ".config/opencode";
  // Codex uses the first nonempty global override instead of AGENTS.md.
  auto override = codex / "AGENTS.override.md";
  auto codex_file = fs::exists(override) && (!fs::is_regular_file(override) ||
                                             fs::file_size(override) > 0)
                        ? override
                        : codex / "AGENTS.md";
  clients_ = {{"codex", "Codex", codex_file},
              {"claude", "Claude Code", home / ".claude/CLAUDE.md"},
              {"opencode", "OpenCode", opencode / "AGENTS.md"}};
}
std::string MonitoringSettings::block(const Client &client) const
{
  return std::string(begin) +
         "\n## Hugin & Munin task registration (this Mac)\n"
         "This block applies only to " +
         client.name +
         ". Other agent apps must ignore it.\n"
         "Before builds, tests, backtests, data processing, or other "
         "resource-intensive local work, "
         "register every workload through the runner below. This applies in "
         "every repository.\n"
         "```sh\n" +
         quote(runner_.string()) + " --agent " + quote(client.name) +
         " --project \"$(basename \"$PWD\")\" --title 'Describe task' "
         "--cpu CORES --memory-mb PEAK_MB -- COMMAND ARGUMENTS\n```\n"
         "Replace CORES and PEAK_MB with appropriate CPU core equivalents and "
         "peak RAM in MiB. "
         "Set explicit worker flags to fit the request. The runner waits for a "
         "grant, registers "
         "the task, renews its lease, and releases it after all descendants "
         "stop. "
         "Do not detach or daemonize commands. Do not start heavy work "
         "directly if registration "
         "fails; report the error. Do not invent duration estimates. File "
         "reads, edits, and remote "
         "model calls need no reservation. Do not restart existing work merely "
         "to register it.\n" +
         end;
}
Json MonitoringSettings::snapshot()
{
  const std::scoped_lock lock(mutex_);
  Json agents = Json::array();
  for (const auto &client : clients_) {
    Json item = {{"id", client.id},
                 {"name", client.name},
                 {"path", client.file.string()},
                 {"enabled", false},
                 {"needs_update", false}};
    try {
      auto text = read(client.file);
      auto [first, last] = markers(text);
      bool enabled = first != std::string::npos;
      item["enabled"] = enabled;
      item["needs_update"] =
          enabled && text.substr(first, last - first) != block(client);
    } catch (const std::exception &e) {
      item["error"] = e.what();
    }
    agents.push_back(item);
  }
  Json result = {{"agents", agents},
                 {"patterns", Json::array()},
                 {"runner_available", fs::is_regular_file(runner_)}};
  try {
    result["patterns"] = read_patterns();
  } catch (const std::exception &e) {
    result["error"] = e.what();
  }
  return result;
}
void MonitoringSettings::set_agent(const std::string &id, bool enabled)
{
  const std::scoped_lock lock(mutex_);
  auto found = std::ranges::find(clients_, id, &Client::id);
  if (found == clients_.end())
    throw std::runtime_error("Unknown agent app");
  if (enabled && !fs::is_regular_file(runner_))
    throw std::runtime_error(
        "hm-run is missing; reinstall the app before enabling registration");
  auto text = read(found->file);
  auto [first, last] = markers(text);
  if (first != std::string::npos)
    text.replace(first, last - first, enabled ? block(*found) : "");
  else if (enabled)
    text += (text.empty() || text.back() == '\n' ? "" : "\n") + block(*found) +
            "\n";
  else
    return;
  if (text != read(found->file))
    write(found->file, text, true);
}
std::vector<std::string> MonitoringSettings::read_patterns() const
{
  auto content = read(state_ / "process-monitoring.json");
  if (content.empty())
    return {};
  return Json::parse(content).at("patterns").get<std::vector<std::string>>();
}
std::vector<std::string> MonitoringSettings::patterns()
{
  const std::scoped_lock lock(mutex_);
  return read_patterns();
}
void MonitoringSettings::set_patterns(const std::vector<std::string> &patterns)
{
  const std::scoped_lock lock(mutex_);
  if (patterns.size() > 32)
    throw std::runtime_error("Choose at most 32 executable name filters");
  std::vector<std::string> clean;
  for (auto value : patterns) {
    auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos)
      continue;
    value = lower(
        value.substr(first, value.find_last_not_of(" \t\r\n") - first + 1));
    if (value.size() > 128 || value.find_first_of("\r\n/") != std::string::npos)
      throw std::runtime_error(
          "Use executable names of up to 128 characters, without paths");
    if (std::ranges::find(clean, value) == clean.end())
      clean.push_back(value);
  }
  write(state_ / "process-monitoring.json",
        Json({{"patterns", clean}}).dump(2) + "\n", false);
}
bool matches_process(std::string name, const std::vector<std::string> &patterns)
{
  name = lower(std::move(name));
  return std::ranges::any_of(patterns, [&](const auto &pattern) {
    return !pattern.empty() && name.contains(lower(pattern));
  });
}
Json ProcessMonitor::sample(const std::vector<ProcessSample> &processes,
                            const std::vector<std::string> &patterns,
                            std::chrono::steady_clock::time_point now)
{
  Json result = Json::array();
  std::map<std::string, Previous> next;
  for (const auto &process : processes) {
    if (!matches_process(process.name, patterns))
      continue;
    Json cpu = nullptr;
    auto old = previous_.find(process.identity);
    if (old != previous_.end() && now > old->second.time &&
        process.cpu_nanoseconds >= old->second.cpu) {
      auto elapsed =
          std::chrono::duration<double>(now - old->second.time).count();
      cpu = static_cast<double>(process.cpu_nanoseconds - old->second.cpu) /
            1e9 / elapsed * 100;
    }
    result.push_back({{"id", process.identity},
                      {"pid", process.pid},
                      {"name", process.name},
                      {"cpu_percent", cpu},
                      {"memory_bytes", process.memory_bytes}});
    next.emplace(process.identity, Previous{process.cpu_nanoseconds, now});
  }
  previous_ = std::move(next);
  return result;
}
} // namespace hm
