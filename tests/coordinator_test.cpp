#include "check.hpp"
#include "hm/coordinator.hpp"
using namespace std::chrono_literals;
namespace {
// RAM use and macOS warnings never block work, critical memory pressure does,
// and CPU stops at 90%.
void limits(hm::Coordinator::Clock::time_point t)
{
  hm::Coordinator c;
  hm::Sample s;
  s.memory_pressure = hm::MemoryPressure::normal;
  s.cpu_percent = 0;
  s.core_count = 10;
  s.memory = hm::Memory{.total = 16ULL << 30U, .used = 15ULL << 30U};
  s.memory_fresh = true;
  s.disk_fresh = true;
  s.disk = hm::Disk{.total = 512ULL << 30U, .used = 100ULL << 30U};
  auto settle = [&] {
    for (int i = 0; i < 5; ++i)
      c.observe(s, t);
  };
  auto agent =
      c.call("register_agent", {{"name", "Agent"}, {"project", "tests"}},
             t)["agent_token"];
  int key = 0;
  // Requests a lease, releases it, and returns the state it was given.
  auto state = [&](double cpu, std::uint64_t memory) {
    auto job = c.call("request_lease",
                      {{"agent_token", agent},
                       {"request_key", std::to_string(key++)},
                       {"title", "Build"},
                       {"cpu_cores", cpu},
                       {"memory_bytes", memory}},
                      t);
    c.call("release_lease", {{"agent_token", agent}, {"job_id", job["id"]}}, t);
    return job["state"].get<std::string>();
  };
  settle();
  require(c.snapshot(t)["capacity"]["pressure"] == "normal",
          "94% RAM is not pressure");
  require(state(9, 20ULL << 30U) == "running",
          "90% of cores and any RAM request are admitted");
  bool rejected = false;
  try {
    state(9.5, 1ULL << 30U);
  } catch (const std::runtime_error &) {
    rejected = true;
  }
  require(rejected, "Requests above 90% of cores are rejected");
  s.cpu_percent = 85;
  settle();
  require(state(0.4, 1ULL << 30U) == "running", "85% CPU leaves headroom");
  require(state(1, 1ULL << 30U) == "queued",
          "Measured use plus the request stays within 90%");
  s.cpu_percent = 90;
  settle();
  require(c.snapshot(t)["capacity"]["pressure"] == "constrained",
          "90% CPU constrains new work");
  s.cpu_percent = 0;
  s.memory_pressure = hm::MemoryPressure::warning;
  settle();
  require(c.snapshot(t)["capacity"]["pressure"] == "warning" &&
              state(1, 1ULL << 30U) == "running",
          "A macOS memory-pressure warning is reported but admits work");
  s.memory_pressure = hm::MemoryPressure::critical;
  settle();
  require(c.snapshot(t)["capacity"]["pressure"] == "critical",
          "Critical macOS memory pressure still applies");
  require(state(1, 1ULL << 30U) == "queued", "Critical pressure holds work");
  s.memory_pressure = hm::MemoryPressure::warning;
  c.observe(s, t);
  require(state(1, 1ULL << 30U) == "queued",
          "Leaving critical for a warning still needs five samples");
  settle();
  require(state(1, 1ULL << 30U) == "running", "Work resumes at a warning");
}
// Queued jobs say what they are waiting for, and one job runs at a time even
// under a memory warning.
void waiting(hm::Coordinator::Clock::time_point t)
{
  hm::Coordinator c;
  hm::Sample s;
  s.memory_pressure = hm::MemoryPressure::critical;
  s.cpu_percent = 10;
  s.core_count = 10;
  s.memory = hm::Memory{.total = 16ULL << 30U, .used = 15ULL << 30U};
  s.memory_fresh = true;
  s.disk_fresh = true;
  s.disk = hm::Disk{.total = 512ULL << 30U, .used = 100ULL << 30U};
  auto agent =
      c.call("register_agent", {{"name", "Agent"}, {"project", "tests"}},
             t)["agent_token"];
  auto request = [&](const char *key, double cpu) {
    return c.call("request_lease",
                  {{"agent_token", agent},
                   {"request_key", key},
                   {"title", key},
                   {"cpu_cores", cpu},
                   {"memory_bytes", 1ULL << 30U}},
                  t);
  };
  auto reason = [&](std::size_t job) {
    return c.snapshot(t)["jobs"][job].value("waiting_reason", "");
  };
  request("first", 9);
  request("second", 1);
  require(reason(0) == "system readings unavailable", "No sample yet");
  c.observe(s, t);
  require(reason(0) == "critical memory pressure", "Critical memory reason");
  s.memory_pressure = hm::MemoryPressure::warning;
  s.cpu_percent = 92;
  c.observe(s, t);
  require(reason(0) == "high CPU use", "CPU reason");
  s.cpu_percent = 20;
  c.observe(s, t);
  require(reason(0) == "system is settling", "Recovery reason");
  for (int i = 0; i < 4; ++i)
    c.observe(s, t);
  require(reason(0) == "not enough free CPU", "Budget reason");
  require(reason(1) == "earlier jobs go first", "Queue order reason");
  c.call("set_admissions_paused", {{"paused", true}}, t);
  require(reason(0) == "new jobs are paused", "Paused reason");
  c.call("set_admissions_paused", {{"paused", false}}, t);
  s.cpu_percent = 0;
  c.observe(s, t);
  require(reason(0) == "starting soon", "Nothing left to wait for");
  auto first = request("first", 9);
  require(first["state"] == "running" &&
              request("second", 1)["state"] == "queued",
          "A warning admits one job at a time");
  require(reason(0).empty() && reason(1) == "another job is running",
          "Only queued jobs have a reason");
  const auto second = request("second", 1);
  require(!first.contains("waiting_reason") &&
              second["waiting_reason"] == "another job is running" &&
              c.call("get_request",
                     {{"agent_token", agent}, {"job_id", second["id"]}},
                     t)["waiting_reason"] == "another job is running",
          "The waiting agent is told the reason too");
  require(c.call("heartbeat", {{"agent_token", agent}, {"job_id", first["id"]}},
                 t)["action"] == "continue",
          "A job admitted under a warning is not told to yield");
  c.observe(s, t + 91s);
  c.call("request_lease",
         {{"agent_token", agent},
          {"request_key", "third"},
          {"title", "third"},
          {"cpu_cores", 1},
          {"memory_bytes", 1ULL << 30U}},
         t + 91s);
  require(c.snapshot(t + 91s)["jobs"][1]["waiting_reason"] ==
              "an unresponsive job holds the slot",
          "Orphan reason");
}
// Finished jobs keep their run time and agent after the agent is forgotten.
void history(hm::Coordinator::Clock::time_point t)
{
  hm::Coordinator c;
  hm::Sample s;
  s.memory_pressure = hm::MemoryPressure::normal;
  s.cpu_percent = 10;
  s.core_count = 10;
  s.memory = hm::Memory{.total = 32ULL << 30U, .used = 8ULL << 30U};
  s.memory_fresh = true;
  s.disk_fresh = true;
  s.disk = hm::Disk{.total = 512ULL << 30U, .used = 100ULL << 30U};
  for (int i = 0; i < 5; ++i)
    c.observe(s, t);
  auto agent =
      c.call("register_agent", {{"name", "Agent"}, {"project", "tests"}},
             t)["agent_token"];
  hm::Json req = {{"agent_token", agent},
                  {"request_key", "first"},
                  {"title", "First"},
                  {"cpu_cores", 1},
                  {"memory_bytes", 1ULL << 30U}};
  auto first = c.call("request_lease", req, t);
  req["request_key"] = "second";
  req["title"] = "Second";
  c.call("request_lease", req, t);
  require(c.snapshot(t, true)["history"].empty(),
          "Running and queued jobs are not history");
  const hm::Json release = {{"agent_token", agent}, {"job_id", first["id"]}};
  c.call("release_lease", release, t + 40s);
  c.call("release_lease", release, t + 45s);
  c.call("unregister_agent", {{"agent_token", agent}}, t + 50s);
  auto snap = c.call("get_capacity", {{"include_history", true}}, t + 1000s);
  require(snap["registered_agents"] == 0 && snap["jobs"].empty(),
          "The agent is forgotten and nothing is active");
  auto finished = snap["history"];
  require(finished.size() == 2 && finished[0]["title"] == "Second" &&
              finished[1]["title"] == "First",
          "History lists the most recently finished job first");
  require(finished[0]["state"] == "cancelled" &&
              finished[0]["elapsed_seconds"] == 0,
          "A job cancelled in the queue never ran");
  require(finished[1]["state"] == "completed" &&
              finished[1]["elapsed_seconds"] == 40 &&
              finished[1]["finished_seconds_ago"] == 960,
          "Run time stops at the first release");
  require(finished[1]["agent_name"] == "Agent" &&
              finished[1]["project"] == "tests",
          "History keeps the agent's name and project");
  require(!c.call("list_jobs", hm::Json::object(), t).contains("history"),
          "Agents do not receive history unless they ask");
  agent = c.call("register_agent", {{"name", "Busy"}, {"project", "tests"}},
                 t + 1000s)["agent_token"];
  req["agent_token"] = agent;
  for (int i = 0; i < 25; ++i) {
    req["request_key"] = std::to_string(i);
    auto job = c.call("request_lease", req, t + 1000s);
    c.call("release_lease", {{"agent_token", agent}, {"job_id", job["id"]}},
           t + 1000s);
  }
  require(c.snapshot(t + 1000s, true)["history"].size() == 20,
          "History is limited to the most recent jobs");
}
// Clearing hides finished jobs but keeps what their owners rely on.
void clear_history(hm::Coordinator::Clock::time_point t)
{
  hm::Coordinator c;
  auto agent =
      c.call("register_agent", {{"name", "Agent"}, {"project", "tests"}},
             t)["agent_token"];
  hm::Json req = {{"agent_token", agent},
                  {"request_key", "done"},
                  {"title", "Done"},
                  {"cpu_cores", 1},
                  {"memory_bytes", 1ULL << 30U}};
  auto done = c.call("request_lease", req, t);
  const hm::Json release = {{"agent_token", agent}, {"job_id", done["id"]}};
  c.call("release_lease", release, t);
  req["request_key"] = "active";
  auto active = c.call("request_lease", req, t);
  require(c.snapshot(t, true)["history"].size() == 1, "One job has finished");
  c.call("clear_job_history", hm::Json::object(), t);
  auto snap = c.snapshot(t, true);
  require(snap["history"].empty(), "Clearing empties the history");
  require(snap["jobs"].size() == 1 && snap["jobs"][0]["id"] == active["id"],
          "Clearing keeps active jobs");
  req["request_key"] = "done";
  require(c.call("request_lease", req, t)["id"] == done["id"],
          "A repeated request still finds its cleared job");
  c.call("release_lease", release, t);
  require(c.snapshot(t, true)["history"].empty(),
          "A late release does not bring a cleared job back");
  c.call("release_lease", {{"agent_token", agent}, {"job_id", active["id"]}},
         t);
  snap = c.snapshot(t, true);
  require(snap["history"].size() == 1 &&
              snap["history"][0]["id"] == active["id"],
          "Jobs that finish later are listed again");
}
// Moving a queued job changes which one is admitted next.
void reorder(hm::Coordinator::Clock::time_point t)
{
  hm::Coordinator c;
  hm::Sample s;
  s.memory_pressure = hm::MemoryPressure::normal;
  s.cpu_percent = 10;
  s.core_count = 10;
  s.memory = hm::Memory{.total = 32ULL << 30U, .used = 8ULL << 30U};
  s.memory_fresh = true;
  s.disk_fresh = true;
  s.disk = hm::Disk{.total = 512ULL << 30U, .used = 100ULL << 30U};
  for (int i = 0; i < 5; ++i)
    c.observe(s, t);
  auto agent =
      c.call("register_agent", {{"name", "Agent"}, {"project", "tests"}},
             t)["agent_token"];
  std::map<std::string, std::string> ids;
  for (const std::string name : {"A", "B", "C", "D"})
    ids[name] = c.call("request_lease",
                       {{"agent_token", agent},
                        {"request_key", name},
                        {"title", name},
                        {"cpu_cores", 1},
                        {"memory_bytes", 1ULL << 30U}},
                       t)["id"];
  auto order = [&] {
    std::string out;
    for (const auto &job : c.snapshot(t)["jobs"])
      out += job["title"].get<std::string>();
    return out;
  };
  auto rejects = [&](const hm::Json &arguments) {
    try {
      c.call("move_job", arguments, t);
    } catch (const std::runtime_error &) {
      return true;
    }
    return false;
  };
  c.call("move_job", {{"job_id", ids["D"]}, {"before_job_id", ids["B"]}}, t);
  require(order() == "ADBC", "A job moves up to the front of the queue");
  c.call("move_job", {{"job_id", ids["D"]}, {"before_job_id", ids["C"]}}, t);
  require(order() == "ABDC", "A job moves down");
  c.call("move_job", {{"job_id", ids["B"]}}, t);
  require(order() == "ADCB", "Without a target a job moves to the end");
  c.call("move_job", {{"job_id", ids["C"]}, {"before_job_id", ids["C"]}}, t);
  require(order() == "ADCB", "Moving a job ahead of itself changes nothing");
  c.call("move_job", {{"job_id", ids["C"]}, {"before_job_id", ids["A"]}}, t);
  require(order() == "ACDB", "A queued job stays behind the running one");
  require(rejects({{"job_id", ids["A"]}}), "Running jobs cannot be moved");
  require(rejects({{"job_id", ids["B"]}, {"before_job_id", "gone"}}) &&
              rejects({{"job_id", "gone"}}) && order() == "ACDB",
          "Unknown jobs are rejected without changing the order");
  c.call("release_lease", {{"agent_token", agent}, {"job_id", ids["A"]}}, t);
  auto poll = [&](const char *name) {
    return c.call("get_request",
                  {{"agent_token", agent}, {"job_id", ids[name]}}, t)["state"];
  };
  require(poll("B") == "queued", "The earlier request no longer goes first");
  require(poll("C") == "running", "The job moved to the front runs next");
}
void limits_off(hm::Coordinator::Clock::time_point t)
{
  hm::Coordinator c;
  hm::Sample s;
  s.core_count = 10;
  s.cpu_percent = 99;
  s.memory = hm::Memory{.total = 16ULL << 30U, .used = 15ULL << 30U};
  s.memory_fresh = true;
  s.memory_pressure = hm::MemoryPressure::critical;
  c.observe(s, t);
  const std::string agent = c.call(
      "register_agent", {{"name", "a"}, {"project", "p"}}, t)["agent_token"];
  auto ask = [&](const char *key) {
    return c.call("request_lease",
                  {{"agent_token", agent},
                   {"request_key", key},
                   {"title", key},
                   {"cpu_cores", 8},
                   {"memory_bytes", 1024},
                   {"gpu_slots", 1}},
                  t);
  };
  require(c.snapshot(t)["capacity"]["limits_enabled"] == true,
          "Limits are on by default");
  require(ask("A")["state"] == "queued" && ask("B")["state"] == "queued",
          "A loaded machine queues work");

  c.call("set_limits_enabled", {{"enabled", false}}, t);
  auto capacity = c.snapshot(t)["capacity"];
  require(capacity["limits_enabled"] == false && capacity["admission_open"] &&
              capacity["cpu_cores"] == 10.0 &&
              capacity["max_active_jobs"].is_null(),
          "Capacity is the whole machine without limits");
  require(c.snapshot(t)["jobs"][1]["waiting_reason"] == "starting soon",
          "Nothing holds a job back without limits");
  require(ask("B")["state"] == "running" && ask("A")["state"] == "running",
          "Jobs start together, in any order, under load");

  c.call("set_admissions_paused", {{"paused", true}}, t);
  auto paused = ask("C");
  require(paused["state"] == "queued" &&
              paused["waiting_reason"] == "new jobs are paused",
          "Pausing still holds new jobs");
  c.call("set_admissions_paused", {{"paused", false}}, t);

  c.call("set_limits_enabled", {{"enabled", true}}, t);
  require(ask("C")["waiting_reason"] == "another job is running",
          "New jobs wait again once limits return");
  require(ask("A")["state"] == "running" && ask("B")["state"] == "running",
          "Turning limits on stops nothing");
}
void swap_sizes(hm::Coordinator::Clock::time_point t)
{
  hm::Coordinator c;
  require(!c.snapshot(t)["system"].contains("swap_used"),
          "Swap is missing before the first memory reading");
  hm::Sample s;
  s.memory = hm::Memory{.total = 16ULL << 30U,
                        .used = 8ULL << 30U,
                        .swap_used = 1ULL << 30U,
                        .swap_total = 4ULL << 30U};
  s.memory_fresh = true;
  c.observe(s, t);
  const auto system = c.snapshot(t)["system"];
  require(system["swap_used"] == 1ULL << 30U &&
              system["swap_total"] == 4ULL << 30U,
          "Swap sizes are reported in bytes");
}
// A job whose owner died frees its slot once its processes are gone, or when
// the user releases it.
void stuck(hm::Coordinator::Clock::time_point t)
{
  using Time = hm::Coordinator::Clock::time_point;
  bool alive = true;
  std::int64_t asked = 0;
  hm::Coordinator c([&](std::int64_t group) {
    asked = group;
    return alive;
  });
  hm::Sample s;
  s.memory_pressure = hm::MemoryPressure::normal;
  s.cpu_percent = 10;
  s.core_count = 10;
  s.memory = hm::Memory{.total = 32ULL << 30U, .used = 8ULL << 30U};
  s.memory_fresh = true;
  s.disk_fresh = true;
  s.disk = hm::Disk{.total = 512ULL << 30U, .used = 100ULL << 30U};
  auto settle = [&](Time now) {
    for (int i = 0; i < 5; ++i)
      c.observe(s, now);
  };
  auto agent =
      c.call("register_agent", {{"name", "hm-run"}, {"project", "tests"}},
             t)["agent_token"];
  auto lease = [&](const char *key, Time now) {
    settle(now);
    auto job = c.call("request_lease",
                      {{"agent_token", agent},
                       {"request_key", key},
                       {"title", key},
                       {"cpu_cores", 1},
                       {"memory_bytes", 1ULL << 30U}},
                      now);
    require(job["state"] == "running", "The slot is free");
    return job["id"].get<std::string>();
  };
  auto beat = [&](const std::string &id, std::int64_t group, Time now) {
    c.call("heartbeat",
           {{"agent_token", agent}, {"job_id", id}, {"process_group", group}},
           now);
  };
  auto release = [&](const std::string &id, Time now) {
    try {
      c.call("release_stuck_job", {{"job_id", id}}, now);
      return true;
    } catch (const std::runtime_error &) {
      return false;
    }
  };
  auto killed = lease("killed", t);
  for (std::int64_t group : {-5, 0, 1}) {
    bool rejected = false;
    try {
      beat(killed, group, t);
    } catch (const std::runtime_error &) {
      rejected = true;
    }
    require(rejected, "Groups that kill() treats specially are rejected");
  }
  beat(killed, 4321, t);
  alive = false;
  require(c.snapshot(t + 60s)["jobs"][0]["state"] == "running" && asked == 0,
          "A job with a current heartbeat is left alone");
  alive = true;
  require(!release(killed, t + 60s), "A running job cannot be released");
  require(c.snapshot(t + 100s)["jobs"][0]["state"] == "unresponsive" &&
              asked == 4321,
          "Work that outlives its runner keeps the slot");
  alive = false;
  auto snap = c.snapshot(t + 101s, true);
  require(snap["jobs"].empty() && snap["history"][0]["state"] == "abandoned",
          "The slot is freed once the processes are gone");
  auto unknown = lease("unknown", t + 101s);
  require(c.snapshot(t + 200s)["jobs"][0]["state"] == "unresponsive",
          "Without a process group the slot stays held");
  require(release(unknown, t + 200s), "The user can release it");
  require(!release(unknown, t + 200s), "A finished job cannot be released");
  c.call("heartbeat", {{"agent_token", agent}, {"job_id", unknown}}, t + 201s);
  c.call("release_lease", {{"agent_token", agent}, {"job_id", unknown}},
         t + 201s);
  require(c.snapshot(t + 201s, true)["history"][0]["state"] == "abandoned",
          "A late owner cannot revive a released job");
  lease("next", t + 201s);
}
} // namespace
int main()
{
  hm::Coordinator c;
  auto t = hm::Coordinator::Clock::now();
  hm::Sample s;
  s.memory_pressure = hm::MemoryPressure::normal;
  s.cpu_percent = 10;
  s.core_count = 10;
  s.memory = hm::Memory{.total = 32ULL << 30U, .used = 8ULL << 30U};
  s.memory_fresh = true;
  s.disk_fresh = true;
  s.disk = hm::Disk{.total = 512ULL << 30U, .used = 100ULL << 30U};
  for (int i = 0; i < 5; ++i)
    c.observe(s, t);
  auto a = c.call("register_agent", {{"name", "Agent"}, {"project", "tests"}},
                  t)["agent_token"];
  auto b = c.call("register_agent", {{"name", "Other"}, {"project", "tests"}},
                  t)["agent_token"];
  hm::Json req = {{"agent_token", a},
                  {"request_key", "build"},
                  {"title", "Build"},
                  {"cpu_cores", 2},
                  {"memory_bytes", 1ULL << 30U},
                  {"estimated_duration_seconds", 120}};
  c.call("set_admissions_paused", {{"paused", true}}, t);
  require(!c.snapshot(t)["capacity"]["admission_open"].get<bool>(),
          "Pause blocks admission");
  c.call("set_admissions_paused", {{"paused", false}}, t);
  auto j = c.call("request_lease", req, t);
  require(j["state"] == "running", "First job admitted");
  require(c.call("request_lease", req, t)["id"] == j["id"], "Retry idempotent");
  req["agent_token"] = b;
  auto queued = c.call("request_lease", req, t);
  require(queued["state"] == "queued", "Second client shares capacity");
  bool rejected = false;
  try {
    c.call("release_lease", {{"agent_token", b}, {"job_id", j["id"]}}, t);
  } catch (...) {
    rejected = true;
  }
  require(rejected, "Ownership enforced");
  c.call("release_lease", {{"agent_token", a}, {"job_id", j["id"]}}, t + 1s);
  require(c.snapshot(t + 1s)["jobs"][0]["state"] == "queued",
          "Status read cannot grant abandoned queue entries");
  auto granted = c.call("get_request",
                        {{"agent_token", b}, {"job_id", queued["id"]}}, t + 1s);
  require(granted["state"] == "running", "Owner poll grants queued work");
  c.call("release_lease", {{"agent_token", b}, {"job_id", queued["id"]}},
         t + 1s);
  req["agent_token"] = a;
  req["request_key"] = "again";
  j = c.call("request_lease", req, t + 1s);
  req["agent_token"] = b;
  req["request_key"] = "again";
  queued = c.call("request_lease", req, t + 1s);
  auto update = c.call(
      "heartbeat",
      {{"agent_token", a}, {"job_id", j["id"]}, {"remaining_seconds", 15}},
      t + 10s);
  require(update["remaining_seconds"] == 15, "App revises remaining estimate");
  c.observe(s, t + 101s);
  auto snap = c.snapshot(t + 101s);
  require(snap["jobs"][0]["state"] == "unresponsive",
          "Missing heartbeat retains reservation");
  require(!snap["capacity"]["admission_open"].get<bool>(),
          "Orphan blocks admissions");
  c.call("release_lease", {{"agent_token", a}, {"job_id", j["id"]}}, t + 101s);
  require(c.snapshot(t + 101s)["jobs"].empty(), "Expired queue cancelled");
  req["request_key"] = "next";
  auto next = c.call("request_lease", req, t + 101s);
  require(next["state"] == "running", "Released resources reused");
  require(c.snapshot(t + 106s)["capacity"]["pressure"] == "unknown",
          "Stale samples explicit");
  s.memory_fresh = false;
  c.observe(s, t + 107s);
  require(c.snapshot(t + 107s)["capacity"]["pressure"] == "unknown",
          "Failed retained memory cannot admit");
  s.memory_fresh = true;
  s.cpu_percent = 99;
  c.observe(s, t + 108s);
  require(c.snapshot(t + 108s)["capacity"]["pressure"] == "critical",
          "Critical pressure detected");
  s.cpu_percent = 10;
  c.observe(s, t + 109s);
  require(c.snapshot(t + 109s)["capacity"]["pressure"] == "critical",
          "Recovery hysteresis");
  limits(t);
  waiting(t);
  history(t);
  clear_history(t);
  reorder(t);
  stuck(t);
  swap_sizes(t);
  limits_off(t);
  return 0;
}
