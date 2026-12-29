#include "hm/coordinator.hpp"
#include "hm_bridge.h"

#include "hm/clipboard.hpp"
#include "hm/disk_tracker.hpp"
#include "hm/file_shelf.hpp"
#include "hm/monitoring.hpp"
#include "hm/sampler.hpp"
#include <cstdlib>
#include <cstring>

#include <condition_variable>
#include <exception>
#include <limits>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

struct hm_sampler {
  std::mutex mutex;
  std::condition_variable_any wake;
  double interval;
  bool changed = false;
  hm::ProcessMonitor processes;
  std::jthread worker;
  hm_sampler(hm_sample_callback callback, void *context, double seconds)
      : interval(seconds),
        worker([this, callback, context](const std::stop_token &stop) {
          while (!stop.stop_requested()) {
            hm_sample out{};
            out.cpu_percent = out.memory_percent = out.disk_percent =
                out.gpu_percent = out.fan_percent =
                    std::numeric_limits<double>::quiet_NaN();
            std::string snapshot;
            try {
              hm::ensure_coordinator();
              auto result = hm::coordinator_request(
                  {{"tool", "get_capacity"},
                   {"arguments", {{"include_history", true}}}});
              snapshot = result.dump();
              auto &s = result.at("system");
              auto percent = [&](const char *key) {
                return s.contains(key) && s[key].is_number()
                           ? s[key].get<double>()
                           : std::numeric_limits<double>::quiet_NaN();
              };
              out.cpu_percent = percent("cpu_percent");
              out.memory_percent = percent("memory_percent");
              out.disk_percent = percent("disk_percent");
              out.gpu_percent = percent("gpu_percent");
              out.fan_percent = percent("fan_percent");
              out.fan_count = s.value("fan_count", size_t{0});
              out.core_count = s.value("core_count", size_t{0});
              out.gpu_core_count = s.value("gpu_core_count", size_t{0});
              out.memory_used = s.value("memory_used", uint64_t{0});
              out.memory_total = s.value("memory_total", uint64_t{0});
              out.disk_free = s.value("disk_free", uint64_t{0});
              // A service started from an older build does not report swap.
              out.swap_known = s.contains("swap_used") ? 1 : 0;
              out.swap_used = s.value("swap_used", uint64_t{0});
              out.swap_total = s.value("swap_total", uint64_t{0});
            } catch (const std::exception &) {
              snapshot =
                  R"({"error":"Resource service unavailable","jobs":[]})";
            }
            std::string process_json;
            try {
              auto patterns = hm::monitoring_settings().patterns();
              auto selected = patterns.empty()
                                  ? std::vector<hm::ProcessSample>{}
                                  : hm::collect_processes();
              process_json =
                  hm::Json(
                      {{"processes",
                        processes.sample(selected, patterns,
                                         std::chrono::steady_clock::now())}})
                      .dump();
            } catch (const std::exception &e) {
              process_json = hm::Json({{"processes", hm::Json::array()},
                                       {"error", e.what()}})
                                 .dump();
            }
            out.processes_json = process_json.c_str();
            out.coordination_json = snapshot.c_str();
            callback(&out, context);
            std::unique_lock lock(mutex);
            wake.wait_for(lock, stop, std::chrono::duration<double>(interval),
                          [this] { return changed; });
            changed = false;
          }
        })
  {
  }
};
struct hm_clipboard {
  hm::ClipboardWatcher watcher;
};

struct hm_disk_tracker {
  hm::DiskTracker tracker;
};

struct hm_disk_report {
  hm::DiskReport report;
};

namespace {
// Cuts a UTF-8 preview of at most clipboard_preview_bytes bytes, never
// splitting a character.
std::string preview(const std::string &text)
{
  if (text.size() <= hm::clipboard_preview_bytes)
    return text;
  std::size_t end = hm::clipboard_preview_bytes;
  // A continuation byte is 10xxxxxx; back up to the start of the character.
  while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0U) == 0x80U)
    --end;
  return text.substr(0, end);
}

// Returns a malloc'd copy, or nullptr when out of memory; the caller checks.
char *duplicate(const char *bytes, std::size_t count)
{
  auto *copy = static_cast<char *>(std::malloc(count));
  if (copy != nullptr)
    std::memcpy(copy, bytes, count);
  return copy;
}

std::vector<std::string> to_strings(const char *const *strings,
                                    std::size_t count)
{
  return {strings, strings + count};
}

const std::vector<std::string> &default_roots()
{
  static const auto roots = hm::default_disk_roots();
  return roots;
}
} // namespace

extern "C" {
int hm_admissions_set_paused(int paused)
{
  try {
    hm::coordinator_request({{"tool", "set_admissions_paused"},
                             {"arguments", {{"paused", paused != 0}}}});
    return 1;
  } catch (...) {
    return 0;
  }
}
int hm_limits_set_enabled(int enabled)
{
  try {
    hm::coordinator_request({{"tool", "set_limits_enabled"},
                             {"arguments", {{"enabled", enabled != 0}}}});
    return 1;
  } catch (...) {
    return 0;
  }
}
int hm_job_move(const char *job_id, const char *before_job_id)
{
  if (!job_id)
    return 0;
  try {
    hm::coordinator_request(
        {{"tool", "move_job"},
         {"arguments",
          {{"job_id", job_id},
           {"before_job_id", before_job_id ? before_job_id : ""}}}});
    return 1;
  } catch (...) {
    return 0;
  }
}
int hm_job_release_stuck(const char *job_id)
{
  if (!job_id)
    return 0;
  try {
    hm::coordinator_request(
        {{"tool", "release_stuck_job"}, {"arguments", {{"job_id", job_id}}}});
    return 1;
  } catch (...) {
    return 0;
  }
}
int hm_job_history_clear(void)
{
  try {
    hm::coordinator_request(
        {{"tool", "clear_job_history"}, {"arguments", hm::Json::object()}});
    return 1;
  } catch (...) {
    return 0;
  }
}
hm_sampler *hm_sampler_start(hm_sample_callback callback, void *context,
                             double interval_seconds)
{
  if (!callback)
    return nullptr;
  try {
    return new hm_sampler(callback, context,
                          hm::clamp_sample_interval(
                              std::chrono::duration<double>(interval_seconds))
                              .count());
  } catch (...) {
    return nullptr;
  }
}
void hm_sampler_set_interval(hm_sampler *sampler, double interval_seconds)
{
  if (!sampler)
    return;
  {
    const std::scoped_lock guard(sampler->mutex);
    sampler->interval = hm::clamp_sample_interval(
                            std::chrono::duration<double>(interval_seconds))
                            .count();
    sampler->changed = true;
  }
  sampler->wake.notify_all();
}
void hm_sampler_stop(hm_sampler *sampler)
{
  delete sampler;
}
hm_clipboard *hm_clipboard_start(hm_clipboard_callback callback, void *context,
                                 size_t capacity, const char *history_file)
{
  try {
    return new hm_clipboard{hm::ClipboardWatcher(
        [callback, context] { callback(context); }, capacity, {},
        hm::clipboard_poll_interval,
        history_file != nullptr ? std::filesystem::path(history_file)
                                : std::filesystem::path())};
  } catch (const std::exception &) {
    return nullptr;
  }
}

bool hm_clipboard_set_history_file(hm_clipboard *clipboard,
                                   const char *history_file)
{
  if (clipboard == nullptr)
    return false;
  try {
    clipboard->watcher.set_history_file(
        history_file != nullptr ? std::filesystem::path(history_file)
                                : std::filesystem::path());
    return true;
  } catch (const std::exception &) {
    return false;
  }
}

hm_clipboard_persistence
hm_clipboard_persistence_state(const hm_clipboard *clipboard)
{
  if (clipboard == nullptr)
    return {};
  const auto status = clipboard->watcher.persistence_status();
  return {.save_failed = status.save_failed,
          .delete_failed = status.delete_failed,
          .retry_scheduled = status.retry_scheduled,
          .generation = status.generation};
}

void hm_clipboard_retry_persistence(hm_clipboard *clipboard)
{
  if (clipboard)
    clipboard->watcher.request_persistence_retry();
}

void hm_clipboard_stop(hm_clipboard *clipboard)
{
  delete clipboard;
}

void hm_clipboard_set_capacity(hm_clipboard *clipboard, size_t capacity)
{
  if (clipboard)
    clipboard->watcher.set_capacity(capacity);
}

hm_clipboard_entry *hm_clipboard_snapshot(hm_clipboard *clipboard,
                                          size_t *count)
{
  if (count == nullptr)
    return nullptr;
  *count = 0;
  if (clipboard == nullptr)
    return nullptr;
  try {
    const auto entries = clipboard->watcher.snapshot();
    if (entries.empty())
      return nullptr;
    auto *out = static_cast<hm_clipboard_entry *>(
        std::calloc(entries.size(), sizeof(hm_clipboard_entry)));
    if (out == nullptr)
      return nullptr;
    for (std::size_t i = 0; i < entries.size(); ++i) {
      const auto &entry = entries[i];
      const auto seconds =
          std::chrono::duration<double>(entry.captured_at.time_since_epoch());
      out[i].id = entry.id;
      out[i].kind = entry.content.kind == hm::ClipboardContent::Kind::image
                        ? HM_CLIPBOARD_IMAGE
                        : HM_CLIPBOARD_TEXT;
      out[i].captured_at = seconds.count();
      out[i].size = entry.content.size();
      if (entry.content.kind == hm::ClipboardContent::Kind::text) {
        const auto text = preview(entry.content.text);
        // One byte extra for the terminator; failure leaves the field NULL.
        out[i].text = duplicate(text.c_str(), text.size() + 1);
      } else {
        out[i].image_size = entry.content.bytes.size();
        out[i].image = reinterpret_cast<const std::uint8_t *>(duplicate(
            reinterpret_cast<const char *>(entry.content.bytes.data()),
            entry.content.bytes.size()));
      }
    }
    *count = entries.size();
    return out;
  } catch (const std::exception &) {
    return nullptr;
  }
}

void hm_clipboard_free_snapshot(hm_clipboard_entry *entries, size_t count)
{
  if (entries == nullptr)
    return;
  for (std::size_t i = 0; i < count; ++i) {
    std::free(const_cast<char *>(entries[i].text));
    std::free(const_cast<std::uint8_t *>(entries[i].image));
  }
  std::free(entries);
}

bool hm_clipboard_restore(hm_clipboard *clipboard, uint64_t id)
{
  return clipboard != nullptr && clipboard->watcher.restore(id);
}

size_t hm_clipboard_stack_position(const hm_clipboard *clipboard)
{
  return clipboard != nullptr ? clipboard->watcher.stack_position() : 0;
}

size_t hm_clipboard_stack_move(hm_clipboard *clipboard, hm_clipboard_step step)
{
  return clipboard != nullptr ? clipboard->watcher.stack_move(
                                    static_cast<hm::ClipboardStep>(step))
                              : 0;
}

size_t hm_clipboard_stack_jump(hm_clipboard *clipboard, size_t position)
{
  return clipboard != nullptr ? clipboard->watcher.stack_jump(position) : 0;
}

bool hm_clipboard_stack_restore(hm_clipboard *clipboard)
{
  return clipboard != nullptr && clipboard->watcher.stack_restore();
}

void hm_clipboard_stack_remove(hm_clipboard *clipboard)
{
  if (clipboard)
    clipboard->watcher.stack_remove();
}

void hm_clipboard_clear(hm_clipboard *clipboard)
{
  if (clipboard)
    clipboard->watcher.clear();
}
}

struct hm_file_shelf {
  hm::FileShelf value;
};

extern "C" {
hm_file_shelf *hm_file_shelf_create(void)
{
  try {
    return new hm_file_shelf;
  } catch (...) {
    return nullptr;
  }
}
void hm_file_shelf_destroy(hm_file_shelf *shelf)
{
  delete shelf;
}
int hm_file_shelf_add(hm_file_shelf *shelf, const char *path)
{
  try {
    return shelf && path && shelf->value.add(path);
  } catch (...) {
    return 0;
  }
}
void hm_file_shelf_remove(hm_file_shelf *shelf, const char *path)
{
  if (shelf && path)
    shelf->value.remove(path);
}
size_t hm_file_shelf_count(const hm_file_shelf *shelf)
{
  return shelf ? shelf->value.paths().size() : 0;
}
const char *hm_file_shelf_path(const hm_file_shelf *shelf, size_t index)
{
  return shelf && index < shelf->value.paths().size()
             ? shelf->value.paths()[index].c_str()
             : nullptr;
}

size_t hm_disk_default_root_count(void)
{
  return default_roots().size();
}

const char *hm_disk_default_root(size_t index)
{
  return default_roots().at(index).c_str();
}

hm_disk_tracker *hm_disk_tracker_start(hm_disk_status_callback callback,
                                       void *context, const char *const *roots,
                                       size_t root_count)
{
  try {
    hm::DiskTrackerOptions options;
    options.roots = to_strings(roots, root_count);
    return new hm_disk_tracker{hm::DiskTracker(
        [callback, context](const hm::DiskTrackerStatus &status) {
          const hm_disk_status out{
              status.scanning,     status.files_seen,
              status.bytes_seen,   status.last_scan.value_or(0),
              status.scan_count,   status.unreadable_count,
              status.error.c_str()};
          callback(&out, context);
        },
        std::move(options))};
  } catch (const std::exception &) {
    return nullptr;
  }
}

void hm_disk_tracker_set_roots(hm_disk_tracker *tracker,
                               const char *const *roots, size_t root_count)
{
  if (tracker)
    tracker->tracker.set_roots(to_strings(roots, root_count));
}

void hm_disk_tracker_scan(hm_disk_tracker *tracker)
{
  if (tracker)
    tracker->tracker.scan_now();
}

void hm_disk_tracker_stop(hm_disk_tracker *tracker)
{
  delete tracker;
}

hm_disk_report *hm_disk_report_create(hm_disk_tracker *tracker,
                                      int64_t since_seconds)
{
  if (!tracker)
    return nullptr;
  try {
    auto report = tracker->tracker.report(since_seconds);
    return report ? new hm_disk_report{std::move(*report)} : nullptr;
  } catch (const std::exception &) {
    return nullptr;
  }
}

hm_disk_summary hm_disk_report_summary(const hm_disk_report *report)
{
  const auto &r = report->report;
  return {r.before_time.has_value(),
          r.volume_compared,
          r.before_time.value_or(0),
          r.after_time,
          r.free_before,
          r.free_after,
          r.volume_total,
          r.volume_change(),
          r.scanned_change,
          r.unexplained_change()};
}

size_t hm_disk_report_row_count(const hm_disk_report *report)
{
  return report->report.rows.size();
}

hm_disk_row hm_disk_report_row(const hm_disk_report *report, size_t index)
{
  const auto &row = report->report.rows.at(index);
  return {row.path.c_str(), row.before,
          row.after,        row.parent ? static_cast<int64_t>(*row.parent) : -1,
          row.is_file,      row.is_project,
          row.compared};
}

size_t hm_disk_report_hotspot_count(const hm_disk_report *report)
{
  return report->report.hotspots.size();
}

size_t hm_disk_report_hotspot(const hm_disk_report *report, size_t index)
{
  return report->report.hotspots.at(index);
}

size_t hm_disk_report_unreadable_count(const hm_disk_report *report)
{
  return report->report.unreadable.size();
}

const char *hm_disk_report_unreadable(const hm_disk_report *report,
                                      size_t index)
{
  return report->report.unreadable.at(index).c_str();
}

void hm_disk_report_free(hm_disk_report *report)
{
  delete report;
}
}

char *hm_disk_volumes_json(hm_disk_tracker *tracker)
{
  if (!tracker)
    return nullptr;
  try {
    auto list = hm::Json::array();
    for (const auto &item : tracker->tracker.volumes()) {
      const auto &s = item.status;
      list.push_back({{"id", item.volume.id},
                      {"name", item.volume.name},
                      {"mountPath", item.volume.mount_path},
                      {"tracked", item.tracked},
                      {"available", item.available},
                      {"roots", item.roots},
                      {"scanning", s.scanning},
                      {"filesSeen", s.files_seen},
                      {"bytesSeen", s.bytes_seen},
                      {"lastScan", s.last_scan.value_or(0)},
                      {"scanCount", s.scan_count},
                      {"unreadableCount", s.unreadable_count},
                      {"error", s.error}});
    }
    const auto text = list.dump();
    return duplicate(text.c_str(), text.size() + 1);
  } catch (const std::exception &) {
    return nullptr;
  }
}

namespace {
char *disk_action_result(const hm::Collected<std::string> &result)
{
  const auto text =
      (result ? hm::Json{{"id", *result}} : hm::Json{{"error", result.error()}})
          .dump();
  return duplicate(text.c_str(), text.size() + 1);
}
} // namespace
char *hm_disk_add_root(hm_disk_tracker *tracker, const char *path)
{
  try {
    return tracker && path ? disk_action_result(tracker->tracker.add_root(path))
                           : nullptr;
  } catch (const std::exception &) {
    return nullptr;
  }
}
char *hm_disk_set_volume_roots(hm_disk_tracker *tracker, const char *volume_id,
                               const char *const *roots, size_t count)
{
  if (!tracker || !volume_id)
    return nullptr;
  try {
    const auto result =
        tracker->tracker.set_volume_roots(volume_id, to_strings(roots, count));
    return disk_action_result(result ? hm::Collected<std::string>(volume_id)
                                     : std::unexpected(result.error()));
  } catch (const std::exception &) {
    return nullptr;
  }
}
char *hm_disk_forget_volume(hm_disk_tracker *tracker, const char *volume_id)
{
  if (!tracker || !volume_id)
    return nullptr;
  try {
    const auto result = tracker->tracker.forget_volume(volume_id);
    return disk_action_result(result ? hm::Collected<std::string>(volume_id)
                                     : std::unexpected(result.error()));
  } catch (const std::exception &) {
    return nullptr;
  }
}
void hm_disk_string_free(char *text)
{
  std::free(text);
}
void hm_disk_scan_volume(hm_disk_tracker *tracker, const char *volume_id)
{
  if (tracker && volume_id)
    tracker->tracker.scan_now(volume_id);
}
hm_disk_report *hm_disk_volume_report_create(hm_disk_tracker *tracker,
                                             const char *volume_id,
                                             int64_t since_seconds)
{
  if (!tracker || !volume_id)
    return nullptr;
  try {
    auto report = tracker->tracker.report(since_seconds, {}, volume_id);
    return report ? new hm_disk_report{std::move(*report)} : nullptr;
  } catch (const std::exception &) {
    return nullptr;
  }
}

namespace {
template <typename Operation> char *monitoring_result(Operation operation)
{
  std::string text;
  try {
    operation();
    text = hm::monitoring_settings().snapshot().dump();
  } catch (const std::exception &e) {
    text = hm::Json({{"error", e.what()}}).dump();
  }
  auto *result = static_cast<char *>(std::malloc(text.size() + 1));
  if (result)
    std::memcpy(result, text.c_str(), text.size() + 1);
  return result;
}
} // namespace
char *hm_monitoring_settings(void)
{
  return monitoring_result([] {});
}
char *hm_monitoring_set_agent(const char *id, bool enabled)
{
  return monitoring_result([&] {
    if (!id)
      throw std::runtime_error("Missing agent app");
    hm::monitoring_settings().set_agent(id, enabled);
  });
}
char *hm_monitoring_set_patterns(const char *json_array)
{
  return monitoring_result([&] {
    if (!json_array)
      throw std::runtime_error("Missing process filters");
    hm::monitoring_settings().set_patterns(
        hm::Json::parse(json_array).get<std::vector<std::string>>());
  });
}
void hm_monitoring_free(char *json)
{
  std::free(json);
}
