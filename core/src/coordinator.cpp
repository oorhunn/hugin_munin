#include "hm/coordinator.hpp"
#include <algorithm>
#include <cmath>
#include <random>
#include <stdexcept>

namespace hm {
namespace {
// Finished jobs reported to the UI, newest first.
constexpr std::size_t history_limit = 20;
// Highest CPU use, measured or reserved, at which new work is admitted.
constexpr double cpu_limit_percent = 90;
double seconds(Coordinator::Clock::time_point a,
               Coordinator::Clock::time_point b)
{
  return std::chrono::duration<double>(a - b).count();
}
std::string token()
{
  std::random_device rd;
  constexpr char hex[] = "0123456789abcdef";
  std::string out;
  for (int i = 0; i < 8; ++i) {
    auto n = rd();
    for (int j = 0; j < 8; ++j) {
      out += hex[n & 15U];
      n >>= 4U;
    }
  }
  return out;
}
std::string text(const Json &a, const char *key)
{
  auto s = a.at(key).get<std::string>();
  if (s.empty() || s.size() > 256)
    throw std::runtime_error(std::string(key) + " must contain 1–256 bytes");
  return s;
}
double number(const Json &a, const char *key, double fallback, double maximum)
{
  double v = a.value(key, fallback);
  if (!std::isfinite(v) || v < 0 || v > maximum)
    throw std::runtime_error(std::string("Invalid ") + key);
  return v;
}
// RAM use has no percentage limit; only the OS memory-pressure level counts. A
// memory "warning" is reported but still admits work, one job at a time.
std::string_view classify(const Sample &s)
{
  if (!s.cpu_percent || !s.memory || !s.memory_fresh || !s.memory_pressure ||
      !s.memory->total)
    return "unknown";
  if (*s.cpu_percent >= 95 || s.memory_pressure == MemoryPressure::critical)
    return "critical";
  if (*s.cpu_percent >= cpu_limit_percent)
    return "constrained";
  if (s.memory_pressure == MemoryPressure::warning)
    return "warning";
  return "normal";
}
bool admits(std::string_view level)
{
  return level == "normal" || level == "warning";
}
} // namespace
void Coordinator::Pressure::step(std::string_view next)
{
  if (admits(next) && !admits(level)) {
    if (++recovery >= 5) {
      level = next;
      recovery = 0;
    }
  } else {
    level = next;
    recovery = 0;
  }
}
void Coordinator::observe(const Sample &s, Clock::time_point now)
{
  sample_ = s;
  observed_ = now;
  observed = true;
  pressure_.step(classify(s));
}
void Coordinator::finish(Job &job, const char *state, Clock::time_point now)
{
  job.state = state;
  job.finished = now;
}
Json Coordinator::capacity(Clock::time_point now) const
{
  const bool fresh = observed && seconds(now, observed_) <= 3;
  double cpuReserved = 0;
  double diskReserved = 0;
  double gpuReserved = 0;
  int active = 0;
  for (const auto &j : jobs_)
    if (j.state == "running" || j.state == "unresponsive") {
      cpuReserved += j.cpu;
      diskReserved += j.disk;
      gpuReserved += j.gpu;
      ++active;
    }
  const auto total =
      sample_.memory ? static_cast<double>(sample_.memory->total) : 0;
  // Conservative: unknown attribution means reservations and observed usage
  // both consume budget.
  const auto cores = static_cast<double>(sample_.core_count);
  double cpu = std::min(
      std::max(0.0, cores * cpu_limit_percent / 100 - cpuReserved),
      cores *
          std::max(0.0, cpu_limit_percent - sample_.cpu_percent.value_or(100)) /
          100);
  const auto &pressure = pressure_.level;
  double disk =
      sample_.disk && sample_.disk_fresh
          ? std::max(0.0, static_cast<double>(sample_.disk->total -
                                              sample_.disk->used) -
                              10.0 * 1024 * 1024 * 1024 - diskReserved)
          : 0;
  bool allow = !paused_ && fresh && admits(pressure) && active == 0;
  double gpu = sample_.gpu_percent && *sample_.gpu_percent < 50
                   ? std::max(0.0, 1 - gpuReserved)
                   : 0;
  if (!limits_) {
    // Whole-machine sizes, so that agents reading capacity do not hold back.
    allow = !paused_;
    cpu = cores;
    disk = sample_.disk
               ? static_cast<double>(sample_.disk->total - sample_.disk->used)
               : 0;
    gpu = 1;
  }
  return {
      {"pressure", fresh ? pressure : "unknown"},
      {"sample_age_seconds",
       observed ? Json(seconds(now, observed_)) : Json(nullptr)},
      {"cpu_cores", allow ? cpu : 0},
      // Physical memory, for information: RAM requests are not limited.
      {"memory_bytes", allow ? total : 0},
      {"disk_bytes", allow ? disk : 0},
      {"gpu_slots", allow ? gpu : 0},
      {"paused", paused_},
      {"limits_enabled", limits_},
      {"admission_open", allow},
      {"enforcement", "advisory"},
      {"max_active_jobs", limits_ ? Json(1) : Json(nullptr)},
      {"accounting", "conservative; reservations may overlap measured usage"},
      {"retry_after_seconds", 5}};
}
std::string_view Coordinator::waiting_reason(const Job &job,
                                             Clock::time_point now) const
{
  if (paused_)
    return "new jobs are paused";
  if (!limits_)
    return "starting soon";
  for (const auto &j : jobs_) {
    if (j.state == "running")
      return "another job is running";
    if (j.state == "unresponsive")
      return "an unresponsive job holds the slot";
  }
  const auto current = classify(sample_);
  if (!observed || seconds(now, observed_) > 3 || current == "unknown")
    return "system readings unavailable";
  if (!admits(pressure_.level)) {
    if (admits(current))
      return "system is settling";
    return sample_.memory_pressure == MemoryPressure::critical
               ? "critical memory pressure"
               : "high CPU use";
  }
  const auto first = std::ranges::find(jobs_, "queued", &Job::state);
  if (first != jobs_.end() && first->id != job.id)
    return "earlier jobs go first";
  const auto c = capacity(now);
  if (job.cpu > c["cpu_cores"].get<double>())
    return "not enough free CPU";
  if (job.disk > c["disk_bytes"].get<double>())
    return "not enough free disk";
  if (job.gpu > c["gpu_slots"].get<double>())
    return "GPU is busy";
  return "starting soon";
}
Json Coordinator::job_json(const Job &j, Clock::time_point now) const
{
  bool started = j.state != "queued" && j.state != "cancelled";
  double elapsed = started ? seconds(j.finished.value_or(now), j.started) : 0;
  Json remaining =
      j.estimate ? Json(std::max(0.0, *j.estimate - elapsed)) : Json(nullptr);
  Json out = {{"id", j.id},
              {"agent_name", j.agent_name},
              {"project", j.project},
              {"title", j.title},
              {"state", j.state},
              {"cpu_cores", j.cpu},
              {"memory_bytes", j.memory},
              {"disk_bytes", j.disk},
              {"gpu_slots", j.gpu},
              {"estimated_duration_seconds",
               j.estimate ? Json(*j.estimate) : Json(nullptr)},
              {"remaining_seconds", remaining},
              {"elapsed_seconds", elapsed},
              {"finished_seconds_ago",
               j.finished ? Json(seconds(now, *j.finished)) : Json(nullptr)},
              {"overdue", j.estimate && elapsed > *j.estimate},
              {"lease_seconds_remaining",
               j.state == "running"
                   ? std::max(0.0, 90 - seconds(now, j.heartbeat))
                   : 0},
              {"estimate_source", "application"},
              {"queue_wait_seconds", nullptr}};
  if (j.state == "queued")
    out["waiting_reason"] = waiting_reason(j, now);
  return out;
}
void Coordinator::reconcile(Clock::time_point now)
{
  for (auto &j : jobs_) {
    if (j.state == "running" && seconds(now, j.heartbeat) > 90)
      j.state = "unresponsive";
    if (j.state == "queued" && seconds(now, j.heartbeat) > 90)
      finish(j, "cancelled", now);
    // The owner died without releasing, and its work has ended too.
    if (j.state == "unresponsive" && j.process_group && group_alive_ &&
        !group_alive_(*j.process_group))
      finish(j, "abandoned", now);
  }
  for (auto it = agents_.begin(); it != agents_.end();) {
    bool hasWork = std::ranges::any_of(jobs_, [&](auto &j) {
      return j.agent == it->first &&
             (j.state == "running" || j.state == "queued" ||
              j.state == "unresponsive");
    });
    if (!hasWork && seconds(now, it->second.seen) > 300)
      it = agents_.erase(it);
    else
      ++it;
  }
}
void Coordinator::admit(Job &target, Clock::time_point now)
{
  // Queue order (FIFO until the owner moves a job), whole-vector admission, one
  // active job initially. Unresponsive work keeps its slot until reconcile or
  // the user frees it. Without limits, neither order nor capacity matters.
  auto start = [now](Job &j) {
    j.state = "running";
    j.started = now;
    j.heartbeat = now;
  };
  if (!limits_) {
    if (!paused_ && target.state == "queued")
      start(target);
    return;
  }
  auto c = capacity(now);
  for (auto &j : jobs_)
    if (j.state == "queued") {
      if (j.id != target.id)
        break;
      if (c["admission_open"].get<bool>() &&
          j.cpu <= c["cpu_cores"].get<double>() &&
          j.disk <= c["disk_bytes"].get<double>() &&
          j.gpu <= c["gpu_slots"].get<double>())
        start(j);
      break;
    }
}
void Coordinator::move(const std::string &id, const std::string &before)
{
  auto find = [&](const std::string &wanted) {
    return std::ranges::find(jobs_, wanted, &Job::id);
  };
  auto from = find(id);
  if (from == jobs_.end() || from->state != "queued")
    throw std::runtime_error("Only queued jobs can be moved");
  auto to = jobs_.end();
  if (!before.empty()) {
    to = find(before);
    if (to == jobs_.end())
      throw std::runtime_error("Unknown job to move ahead of");
    // It left the queue after the caller last looked, so take the place behind
    // it. That keeps active jobs ahead of queued ones.
    if (to->state != "queued")
      ++to;
  }
  if (from < to)
    std::rotate(from, from + 1, to);
  else
    std::rotate(to, from, from + 1);
}
void Coordinator::release_stuck(const std::string &id, Clock::time_point now)
{
  auto job = std::ranges::find(jobs_, id, &Job::id);
  if (job == jobs_.end() || job->state != "unresponsive")
    throw std::runtime_error("Only unresponsive jobs can be released");
  finish(*job, "abandoned", now);
}
void Coordinator::clear_history()
{
  for (auto &j : jobs_)
    if (j.finished)
      j.cleared = true;
}
Json Coordinator::history(Clock::time_point now) const
{
  std::vector<const Job *> finished;
  for (const auto &j : jobs_)
    if (j.finished && !j.cleared)
      finished.push_back(&j);
  std::ranges::stable_sort(finished, std::ranges::greater{},
                           [](const Job *j) { return *j->finished; });
  if (finished.size() > history_limit)
    finished.resize(history_limit);
  Json out = Json::array();
  for (const auto *j : finished)
    out.push_back(job_json(*j, now));
  return out;
}
Json Coordinator::snapshot(Clock::time_point now, bool with_history)
{
  reconcile(now);
  Json jobs = Json::array();
  for (auto &j : jobs_)
    if (!j.finished)
      jobs.push_back(job_json(j, now));
  Json system = {
      {"cpu_percent",
       sample_.cpu_percent ? Json(*sample_.cpu_percent) : Json(nullptr)},
      {"gpu_percent",
       sample_.gpu_percent ? Json(*sample_.gpu_percent) : Json(nullptr)},
      {"core_count", sample_.core_count},
      {"gpu_core_count", sample_.gpu_core_count.value_or(0)},
      {"fan_percent",
       sample_.fan_percent ? Json(*sample_.fan_percent) : Json(nullptr)},
      {"fan_count", sample_.fan_count}};
  if (sample_.memory) {
    system["memory_used"] = sample_.memory->used;
    system["memory_total"] = sample_.memory->total;
    system["memory_percent"] =
        used_percent(sample_.memory->used, sample_.memory->total).value_or(0);
    system["swap_used"] = sample_.memory->swap_used;
    system["swap_total"] = sample_.memory->swap_total;
  }
  if (sample_.disk) {
    system["disk_free"] = sample_.disk->total - sample_.disk->used;
    system["disk_percent"] =
        used_percent(sample_.disk->used, sample_.disk->total).value_or(0);
  }
  Json out = {{"system", system},
              {"capacity", capacity(now)},
              {"jobs", jobs},
              {"registered_agents", agents_.size()}};
  if (with_history)
    out["history"] = history(now);
  return out;
}
Json Coordinator::call(const std::string &tool, const Json &a,
                       Clock::time_point now)
{
  if (!a.is_object())
    throw std::runtime_error("Arguments must be an object");
  reconcile(now);
  if (tool == "set_admissions_paused") {
    paused_ = a.at("paused").get<bool>();
    return {{"paused", paused_}};
  }
  if (tool == "set_limits_enabled") {
    limits_ = a.at("enabled").get<bool>();
    return {{"limits_enabled", limits_}};
  }
  if (tool == "move_job") {
    move(text(a, "job_id"), a.value("before_job_id", std::string()));
    return {{"status", "moved"}};
  }
  if (tool == "release_stuck_job") {
    release_stuck(text(a, "job_id"), now);
    return {{"status", "abandoned"}};
  }
  if (tool == "clear_job_history") {
    clear_history();
    return {{"status", "cleared"}};
  }
  if (tool == "get_capacity" || tool == "list_jobs")
    return snapshot(now, a.value("include_history", false));
  if (tool == "register_agent") {
    if (agents_.size() >= 128)
      throw std::runtime_error("Agent limit reached");
    auto name = text(a, "name");
    auto project = text(a, "project");
    auto id = token();
    agents_[id] = {name, project, now};
    return {{"agent_token", id},
            {"heartbeat_interval_seconds", 30},
            {"lease_ttl_seconds", 90},
            {"enforcement", "advisory"}};
  }
  auto id = text(a, "agent_token");
  if (!agents_.contains(id))
    throw std::runtime_error("Unknown agent token; register again");
  agents_.at(id).seen = now;
  if (tool == "request_lease") {
    auto key = text(a, "request_key");
    for (auto &j : jobs_)
      if (j.agent == id && j.key == key) {
        j.heartbeat = now;
        admit(j, now);
        return job_json(j, now);
      }
    if (jobs_.size() >= 512) {
      auto finished = std::ranges::find_if(
          jobs_, [](auto &j) { return j.finished.has_value(); });
      if (finished != jobs_.end())
        jobs_.erase(finished);
    }
    if (jobs_.size() >= 512)
      throw std::runtime_error("Job limit reached; release jobs and reconnect "
                               "after service maintenance");
    Job j{};
    j.id = token();
    j.agent = id;
    j.agent_name = agents_.at(id).name;
    j.project = agents_.at(id).project;
    j.key = key;
    j.title = text(a, "title");
    j.state = "queued";
    j.cpu = number(a, "cpu_cores", 1, 4096);
    j.memory = number(a, "memory_bytes", 0, 1e15);
    j.disk = number(a, "disk_bytes", 0, 1e15);
    j.gpu = number(a, "gpu_slots", 0, 1);
    if (j.cpu <= 0 || j.memory <= 0)
      throw std::runtime_error("CPU and memory budgets must be positive");
    if (a.contains("estimated_duration_seconds"))
      j.estimate = number(a, "estimated_duration_seconds", 0, 604800);
    if (observed && j.cpu > static_cast<double>(sample_.core_count) *
                                cpu_limit_percent / 100)
      throw std::runtime_error(
          "Request exceeds policy maximum; reduce resource demand");
    j.created = now;
    j.heartbeat = now;
    jobs_.push_back(j);
    admit(jobs_.back(), now);
    return job_json(jobs_.back(), now);
  }
  if (tool == "unregister_agent") {
    for (auto &j : jobs_)
      if (j.agent == id) {
        if (j.state == "queued")
          finish(j, "cancelled", now);
        else if (j.state == "running")
          j.state = "unresponsive";
      }
    // Keep identity only while outstanding work needs conservative accounting.
    agents_.at(id).seen = now - std::chrono::minutes(6);
    reconcile(now);
    return {
        {"status", "unregistered"},
        {"note",
         "Outstanding running jobs retain their reservations until released"}};
  }
  auto job = text(a, "job_id");
  auto it = std::ranges::find_if(
      jobs_, [&](auto &j) { return j.id == job && j.agent == id; });
  if (it == jobs_.end())
    throw std::runtime_error("Job not owned by this agent");
  if (tool == "heartbeat" || tool == "get_request") {
    it->heartbeat = now;
    admit(*it, now);
    if (tool == "heartbeat" && it->state == "unresponsive")
      it->state = "running";
    if (a.contains("process_group")) {
      auto group = a["process_group"].get<std::int64_t>();
      // 0 and 1 mean "my own group" and "everything" to kill().
      if (group <= 1)
        throw std::runtime_error("Invalid process_group");
      it->process_group = group;
    }
    if (a.contains("remaining_seconds")) {
      double remaining = number(a, "remaining_seconds", 0, 604800);
      it->estimate =
          remaining + (it->state == "queued" ? 0 : seconds(now, it->started));
    }
    auto out = job_json(*it, now);
    out["action"] = admits(capacity(now)["pressure"].get<std::string>())
                        ? "continue"
                        : "yield_when_safe";
    out["retry_after_seconds"] = 5;
    return out;
  }
  if (tool == "release_lease") {
    if (it->state == "queued")
      finish(*it, "cancelled", now);
    else if (it->state == "running" || it->state == "unresponsive")
      finish(*it, "completed", now);
    reconcile(now);
    return {{"status", it->state}};
  }
  throw std::runtime_error("Unknown tool");
}
Json mcp_tools()
{
  Json tools = Json::array();
  auto add = [&](std::string name, std::string description, Json properties,
                 Json required) {
    tools.push_back({{"name", name},
                     {"description", description},
                     {"inputSchema",
                      {{"type", "object"},
                       {"properties", properties},
                       {"required", required},
                       {"additionalProperties", false}}}});
  };
  Json str = {{"type", "string"}, {"minLength", 1}, {"maxLength", 256}};
  Json num = {{"type", "number"}, {"minimum", 0}};
  add("register_agent",
      "Register before requesting local resources. Keep the returned token "
      "private. Heartbeat "
      "every 30 seconds during work.",
      {{"name", str}, {"project", str}}, {"name", "project"});
  add("get_capacity",
      "Read available budgets, pressure, and jobs. A snapshot grants no "
      "permission to execute.",
      Json::object(), Json::array());
  add("list_jobs",
      "List registered jobs and application-supplied duration estimates.",
      Json::object(), Json::array());
  add("request_lease",
      "Reserve CPU core equivalents, RAM bytes, optional scratch disk bytes "
      "and GPU slot "
      "atomically. Wait until state=running before heavy work. Set build/test "
      "parallelism to the "
      "grant. One active job initially. Do not reuse a parent's budget for "
      "child jobs. Estimates "
      "are supplied by your application.",
      {{"agent_token", str},
       {"request_key", str},
       {"title", str},
       {"cpu_cores", num},
       {"memory_bytes", num},
       {"disk_bytes", num},
       {"gpu_slots", num},
       {"estimated_duration_seconds", num}},
      {"agent_token", "request_key", "title", "cpu_cores", "memory_bytes"});
  for (const auto *name : {"get_request", "heartbeat", "release_lease"}) {
    Json props = {{"agent_token", str}, {"job_id", str}};
    if (std::string(name) == "heartbeat")
      props["remaining_seconds"] = num;
    add(name,
        std::string(name) == "release_lease"
            ? "Release only after work and descendants have stopped. "
              "Idempotent. Cancels "
              "queued work."
            : "Check/renew a job. Heartbeat during long commands; optionally "
              "revise estimated "
              "remaining seconds. Obey yield_when_safe. Missing heartbeat "
              "retains running "
              "reservations conservatively.",
        props, {"agent_token", "job_id"});
  }
  add("unregister_agent",
      "Cancel queued work and unregister. Release running jobs first after "
      "stopping them; "
      "otherwise reservations remain held.",
      {{"agent_token", str}}, {"agent_token"});
  return tools;
}
} // namespace hm
