#pragma once
#include "hm/sampler.hpp"
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <utility>

namespace hm {
using Json = nlohmann::json;
// Access serialized by the service. Time is injected for deterministic lease
// tests.
class Coordinator {
public:
  using Clock = std::chrono::steady_clock;
  // Tells whether any process of a group still exists. Without one, every group
  // counts as alive, so no reservation is freed by mistake.
  using GroupAlive = std::function<bool(std::int64_t)>;
  explicit Coordinator(GroupAlive group_alive = {})
      : group_alive_(std::move(group_alive))
  {
  }
  void observe(const Sample &sample, Clock::time_point now);
  Json call(const std::string &tool, const Json &arguments,
            Clock::time_point now);
  // `with_history` adds recently finished jobs. It is opt-in so that agents
  // reading capacity do not receive entries they cannot act on.
  Json snapshot(Clock::time_point now, bool with_history = false);

private:
  struct Agent {
    std::string name, project;
    Clock::time_point seen;
  };
  struct Job {
    std::string id, agent, key, title, state;
    // Copied from the agent, which is forgotten soon after it unregisters.
    std::string agent_name, project;
    double cpu, memory, disk, gpu;
    std::optional<double> estimate;
    Clock::time_point created, started, heartbeat;
    // The processes doing the work, when the owner reports them.
    std::optional<std::int64_t> process_group;
    // Set once the job is completed, cancelled, or abandoned.
    std::optional<Clock::time_point> finished;
    // Hidden from history by the user. The record stays, so that a repeated
    // request or late release from its owner is still recognized.
    bool cleared = false;
  };
  GroupAlive group_alive_;
  std::map<std::string, Agent> agents_;
  std::vector<Job> jobs_;
  Sample sample_;
  Clock::time_point observed_;
  bool observed = false;
  bool paused_ = false;
  // Turned off by the user, every queued job starts when its owner next asks,
  // whatever else runs. Not saved, so a restarted service has limits again.
  bool limits_ = true;
  // Pressure with hysteresis, so brief dips do not reopen admission. Moves
  // between levels that both admit work are immediate.
  struct Pressure {
    std::string level = "unknown";
    unsigned recovery = 0;
    void step(std::string_view next);
  };
  Pressure pressure_;
  static void finish(Job &job, const char *state, Clock::time_point now);
  [[nodiscard]] Json history(Clock::time_point now) const;
  [[nodiscard]] Json capacity(Clock::time_point now) const;
  // Why a queued job has not started, for the UI and waiting agents.
  [[nodiscard]] std::string_view waiting_reason(const Job &job,
                                                Clock::time_point now) const;
  [[nodiscard]] Json job_json(const Job &job, Clock::time_point now) const;
  void admit(Job &target, Clock::time_point now);
  // Moves a queued job ahead of job `before`, or to the end when it is empty.
  // Queue order is admission order.
  void move(const std::string &id, const std::string &before);
  // Frees the slot of an unresponsive job at the user's request.
  void release_stuck(const std::string &id, Clock::time_point now);
  // Hides every finished job from history. Active jobs are untouched.
  void clear_history();
  void reconcile(Clock::time_point now);
};
// One newline-delimited JSON call over private local IPC. Throws on unavailable
// service.
Json coordinator_request(const Json &request);
// Starts a sibling hm-service if no service is reachable. No UI dependency.
void ensure_coordinator();
int run_coordinator_service();
// True while any process of the group exists.
bool process_group_alive(std::int64_t group);
Json mcp_tools();
} // namespace hm
