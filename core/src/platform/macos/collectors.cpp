#include "hm/collectors.hpp"

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <mach/mach.h>
#include <mach/processor_info.h>
#include <sys/sysctl.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>

namespace hm {
namespace {

struct CfRelease {
  void operator()(CFTypeRef object) const
  {
    CFRelease(object);
  }
};
using CfOwned = std::unique_ptr<const void, CfRelease>;

std::optional<std::int64_t> capacity(CFURLRef url, CFStringRef key)
{
  CFTypeRef raw = nullptr;
  if (!CFURLCopyResourcePropertyForKey(url, key, static_cast<void *>(&raw),
                                       nullptr) ||
      raw == nullptr)
    return std::nullopt;
  const CfOwned value(raw);
  std::int64_t bytes = 0;
  if (CFGetTypeID(raw) != CFNumberGetTypeID() ||
      !CFNumberGetValue(static_cast<CFNumberRef>(raw), kCFNumberSInt64Type,
                        &bytes))
    return std::nullopt;
  return bytes;
}

// Empty when the value is missing, not finite, or negative.
std::optional<double> number(CFTypeRef value)
{
  double result = 0;
  if (!value || CFGetTypeID(value) != CFNumberGetTypeID() ||
      !CFNumberGetValue(static_cast<CFNumberRef>(value), kCFNumberDoubleType,
                        &result) ||
      !std::isfinite(result) || result < 0)
    return std::nullopt;
  return result;
}

struct GpuService {
  io_service_t service;
  std::optional<std::size_t> core_count;
};

// The accelerators and their core counts, found once; only the statistics
// change between reads.
const std::vector<GpuService> &gpu_services()
{
  static const auto services = [] {
    std::vector<GpuService> result;
    io_iterator_t iterator = IO_OBJECT_NULL;
    if (IOServiceGetMatchingServices(kIOMainPortDefault,
                                     IOServiceMatching("IOAccelerator"),
                                     &iterator) != KERN_SUCCESS)
      return result;
    while (const io_service_t service = IOIteratorNext(iterator)) {
      GpuService gpu{service, std::nullopt}; // keeps the iterator's reference
      const CfOwned cores(IORegistryEntryCreateCFProperty(
          service, CFSTR("gpu-core-count"), kCFAllocatorDefault, 0));
      if (const auto count = number(cores.get()); count && *count > 0)
        gpu.core_count = static_cast<std::size_t>(*count);
      result.push_back(gpu);
    }
    IOObjectRelease(iterator);
    return result;
  }();
  return services;
}

// The System Management Controller holds the fan readings. Its user client
// takes one fixed 80-byte structure per call, laid out as below.
namespace smc {

constexpr std::uint32_t code(std::string_view text)
{
  std::uint32_t result = 0;
  for (const char c : text)
    result = (result << 8U) |
             static_cast<std::uint32_t>(static_cast<unsigned char>(c));
  return result;
}

struct Request {
  std::uint32_t key;
  struct {
    char major, minor, build, reserved;
    std::uint16_t release;
  } version;
  struct {
    std::uint16_t version, length;
    std::uint32_t cpu_limit, gpu_limit, memory_limit;
  } limits;
  struct {
    std::uint32_t size, type;
    std::uint8_t attributes;
  } info;
  std::uint8_t result, status, command;
  std::uint32_t data32;
  std::array<std::uint8_t, 32> bytes;
};
static_assert(sizeof(Request) == 80, "AppleSMC expects 80-byte requests");

constexpr std::uint32_t call_selector = 2;
constexpr std::uint8_t read_bytes = 5, read_info = 9;

struct Value {
  std::uint32_t key;
  std::uint32_t type;
  std::uint32_t size;
  std::array<std::uint8_t, 32> bytes;
};

class Connection {
public:
  Connection()
  {
    const io_service_t service = IOServiceGetMatchingService(
        kIOMainPortDefault, IOServiceMatching("AppleSMC"));
    if (service == IO_OBJECT_NULL)
      return;
    if (IOServiceOpen(service, mach_task_self(), 0, &connection_) !=
        KERN_SUCCESS)
      connection_ = IO_OBJECT_NULL;
    IOObjectRelease(service);
  }
  ~Connection()
  {
    if (connection_ != IO_OBJECT_NULL)
      IOServiceClose(connection_);
  }
  Connection(const Connection &) = delete;
  Connection &operator=(const Connection &) = delete;

  [[nodiscard]] bool open() const
  {
    return connection_ != IO_OBJECT_NULL;
  }

  // A key's type and size, which stay the same while the machine runs, so
  // callers can look them up once and skip that call on later reads.
  [[nodiscard]] std::optional<Value> describe(std::string_view key) const
  {
    Request request{};
    request.key = code(key);
    request.command = read_info;
    Request reply{};
    if (!call(request, reply) || reply.result != 0 || reply.info.size == 0 ||
        reply.info.size > reply.bytes.size())
      return std::nullopt;
    return Value{request.key, reply.info.type, reply.info.size, {}};
  }

  // Fills in the bytes of a described key.
  [[nodiscard]] bool fill(Value &value) const
  {
    Request request{};
    request.key = value.key;
    request.info.size = value.size;
    request.command = read_bytes;
    Request reply{};
    if (!call(request, reply) || reply.result != 0)
      return false;
    value.bytes = reply.bytes;
    return true;
  }

  [[nodiscard]] std::optional<Value> read(std::string_view key) const
  {
    auto value = describe(key);
    if (!value || !fill(*value))
      return std::nullopt;
    return value;
  }

private:
  bool call(const Request &request, Request &reply) const
  {
    std::size_t size = sizeof(reply);
    return IOConnectCallStructMethod(connection_, call_selector, &request,
                                     sizeof(request), &reply,
                                     &size) == KERN_SUCCESS;
  }

  io_connect_t connection_ = IO_OBJECT_NULL;
};

// Intel Macs report speeds as big-endian unsigned 14.2 fixed point, Apple
// silicon as native floats; counts are big-endian unsigned integers.
std::optional<double> decode(const Value &value)
{
  const auto &b = value.bytes;
  const auto big_endian_16 = static_cast<std::uint16_t>(
      (static_cast<unsigned>(b[0]) << 8U) | static_cast<unsigned>(b[1]));
  switch (value.type) {
  case code("flt "):
    if (value.size == sizeof(float)) {
      float result = 0;
      std::memcpy(&result, b.data(), sizeof(result));
      return result;
    }
    break;
  case code("fpe2"):
    if (value.size == 2)
      return static_cast<double>(big_endian_16) / 4;
    break;
  case code("ui8 "):
    if (value.size == 1)
      return b[0];
    break;
  case code("ui16"):
    if (value.size == 2)
      return big_endian_16;
    break;
  default:
    break;
  }
  return std::nullopt;
}

// A speed in RPM, or empty when the value is unreadable, not finite, or
// negative.
std::optional<double> speed(const Value &value)
{
  const auto rpm = decode(value);
  if (!rpm || !std::isfinite(*rpm) || *rpm < 0)
    return std::nullopt;
  return rpm;
}

// The fans, found once. Only the current speed changes between reads; the
// count, key types, and firmware limits are read at startup, which takes a
// read from about 1.5 ms to about 0.4 ms on a MacBook Pro.
class Fans {
public:
  Fans()
  {
    if (!connection_.open())
      return; // no SMC, as in a virtual machine
    const auto count_value = connection_.read("FNum");
    const auto count = count_value ? decode(*count_value) : std::nullopt;
    if (!count)
      return; // fanless Macs have no FNum key
    // Keys are F<n>Ac, F<n>Mn, and F<n>Mx, with a single-digit fan number.
    const auto fan_count = static_cast<int>(std::clamp(*count, 0.0, 10.0));
    for (int i = 0; i < fan_count; ++i) {
      const auto key = [i](std::string_view suffix) {
        return std::string{'F', static_cast<char>('0' + i), suffix[0],
                           suffix[1]};
      };
      auto actual = connection_.describe(key("Ac"));
      const auto minimum = connection_.read(key("Mn"));
      const auto maximum = connection_.read(key("Mx"));
      const auto min_rpm = minimum ? speed(*minimum) : std::nullopt;
      const auto max_rpm = maximum ? speed(*maximum) : std::nullopt;
      if (actual && min_rpm && max_rpm)
        fans_.push_back({*actual, *min_rpm, *max_rpm});
    }
  }

  // Fans whose speed cannot be read this time are left out.
  std::vector<Fan> read()
  {
    const std::scoped_lock lock(mutex_);
    std::vector<Fan> result;
    for (auto &fan : fans_)
      if (connection_.fill(fan.actual))
        if (const auto rpm = speed(fan.actual))
          result.push_back({*rpm, fan.min_rpm, fan.max_rpm});
    return result;
  }

private:
  struct Known {
    Value actual;
    double min_rpm, max_rpm;
  };

  std::mutex mutex_; // the sampler and tests may both read
  Connection connection_;
  std::vector<Known> fans_;
};

} // namespace smc

} // namespace

Collected<std::vector<CpuCoreTicks>> collect_cpu_cores()
{
  natural_t count = 0;
  processor_info_array_t info = nullptr;
  mach_msg_type_number_t size = 0;
  if (host_processor_info(mach_host_self(), PROCESSOR_CPU_LOAD_INFO, &count,
                          &info, &size) != KERN_SUCCESS)
    return std::unexpected("Cannot read CPU core counters");
  // Release the Mach-allocated array on every exit path.
  struct Buffer {
    processor_info_array_t data;
    mach_msg_type_number_t size;
    ~Buffer()
    {
      vm_deallocate(mach_task_self(), reinterpret_cast<vm_address_t>(data),
                    size * sizeof(integer_t));
    }
  } buffer{info, size};
  if (size / PROCESSOR_CPU_LOAD_INFO_COUNT < count)
    return std::unexpected("Incomplete CPU core counters");
  std::vector<CpuCoreTicks> cores;
  cores.reserve(count);
  for (unsigned int i = 0; i < count; ++i) {
    auto *const ticks =
        reinterpret_cast<processor_cpu_load_info_t>(info)[i].cpu_ticks;
    cores.push_back({i, ticks[CPU_STATE_USER], ticks[CPU_STATE_SYSTEM],
                     ticks[CPU_STATE_NICE], ticks[CPU_STATE_IDLE]});
  }
  return cores;
}

Collected<Memory> collect_memory()
{
  vm_statistics64_data_t vm{};
  mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
  if (host_statistics64(mach_host_self(), HOST_VM_INFO64,
                        reinterpret_cast<host_info64_t>(&vm),
                        &count) != KERN_SUCCESS)
    return std::unexpected("Cannot read virtual memory statistics");
  Memory memory;
  std::size_t size = sizeof(memory.total);
  if (sysctlbyname("hw.memsize", &memory.total, &size, nullptr, 0) != 0)
    return std::unexpected("Cannot read physical memory size");
  const std::uint64_t page = vm_kernel_page_size;
  // Purgeable pages can be reclaimed instantly, so they count as cache rather
  // than app memory.
  memory.app = page * (vm.internal_page_count > vm.purgeable_count
                           ? vm.internal_page_count - vm.purgeable_count
                           : 0);
  memory.wired = page * vm.wire_count;
  memory.compressed = page * vm.compressor_page_count;
  memory.cached = page * (static_cast<std::uint64_t>(vm.external_page_count) +
                          vm.purgeable_count);
  memory.used = memory.app + memory.wired + memory.compressed;
  xsw_usage swap{};
  size = sizeof(swap);
  if (sysctlbyname("vm.swapusage", &swap, &size, nullptr, 0) == 0) {
    memory.swap_used = swap.xsu_used;
    memory.swap_total = swap.xsu_total;
  }
  return memory;
}

Collected<std::vector<Gpu>> collect_gpus()
{
  std::vector<Gpu> gpus;
  for (const auto &service : gpu_services()) {
    Gpu gpu{.utilization = std::nullopt, .core_count = service.core_count};
    const CfOwned statistics(IORegistryEntryCreateCFProperty(
        service.service, CFSTR("PerformanceStatistics"), kCFAllocatorDefault,
        0));
    if (statistics &&
        CFGetTypeID(statistics.get()) == CFDictionaryGetTypeID()) {
      const auto *const dictionary =
          static_cast<CFDictionaryRef>(statistics.get());
      const auto utilization = number(
          CFDictionaryGetValue(dictionary, CFSTR("Device Utilization %")));
      if (utilization && *utilization <= 100)
        gpu.utilization = utilization;
    }
    gpus.push_back(gpu);
  }
  return gpus;
}

Collected<std::vector<Fan>> collect_fans()
{
  // One connection for the life of the program.
  static smc::Fans fans;
  return fans.read();
}

Collected<Disk> collect_disk()
{
  const char root[] = "/";
  const CfOwned owned_url(CFURLCreateFromFileSystemRepresentation(
      kCFAllocatorDefault, reinterpret_cast<const UInt8 *>(root), 1, true));
  if (!owned_url)
    return std::unexpected("Cannot create the startup volume URL");
  const auto *const url = static_cast<CFURLRef>(owned_url.get());
  const auto total = capacity(url, kCFURLVolumeTotalCapacityKey);
  const auto available =
      capacity(url, kCFURLVolumeAvailableCapacityForImportantUsageKey);
  if (!total || !available)
    return std::unexpected("Cannot read startup volume capacity");
  const auto disk = disk_from_capacity(*total, *available);
  if (!disk)
    return std::unexpected("Startup volume reports no capacity");
  return *disk;
}

Collected<MemoryPressure> collect_memory_pressure()
{
  int level = 0;
  size_t size = sizeof(level);
  if (sysctlbyname("kern.memorystatus_vm_pressure_level", &level, &size,
                   nullptr, 0) != 0)
    return std::unexpected("Memory pressure unavailable");
  if (level == 1)
    return MemoryPressure::normal;
  if (level == 2)
    return MemoryPressure::warning;
  if (level == 4)
    return MemoryPressure::critical;
  return std::unexpected("Unknown memory pressure level");
}

} // namespace hm
