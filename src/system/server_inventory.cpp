#include "ztas/system/server_inventory.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdio>
#include <cstdint>
#include <fstream>
#include <filesystem>
#include <iomanip>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <utility>

#ifdef __APPLE__
#include <sys/sysctl.h>
#endif
#if defined(__APPLE__) || defined(__linux__)
#include <sys/utsname.h>
#endif
#ifdef __linux__
#include <unistd.h>
#endif

namespace {
using json = nlohmann::json;

#if defined(_WIN32) || defined(__APPLE__) || defined(__linux__)
std::string command_output(const char* command) {
#ifdef _WIN32
    auto* pipe = _popen(command, "r");
#else
    auto* pipe = popen(command, "r");
#endif
    if (!pipe) return {};

    std::string output;
    char buffer[4096];
    while (std::fgets(buffer, sizeof(buffer), pipe)) {
        output += buffer;
    }
#ifdef _WIN32
    const int status = _pclose(pipe);
#else
    const int status = pclose(pipe);
#endif

    return status == 0 ? output : std::string{};
}
#endif

#if defined(_WIN32) || defined(__APPLE__)
json command_json(const char* command) {
    auto result = json::parse(command_output(command), nullptr, false);
    return result.is_object() ? std::move(result) : json(nullptr);
}
#endif

#ifdef __APPLE__
std::string sysctl_string(const char* key) {
    std::size_t size = 0;
    if (sysctlbyname(key, nullptr, &size, nullptr, 0) != 0 || size == 0) return {};
    std::string value(size, '\0');
    if (sysctlbyname(key, value.data(), &size, nullptr, 0) != 0 || size == 0) return {};
    value.resize(size - 1);
    return value;
}

template <class T>
T sysctl_number(const char* key) {
    T value = 0;
    std::size_t size = sizeof(value);
    if (sysctlbyname(key, &value, &size, nullptr, 0) != 0 ||
        size != sizeof(value)) return 0;
    return value;
}
#endif

#ifdef __linux__
json linux_inventory() {
    struct utsname host {};
    uname(&host);
    json os = {{"name", "Linux"}, {"version", ""}, {"build", host.release},
               {"architecture", host.machine}};
    std::ifstream release("/etc/os-release");
    std::string line;
    while (std::getline(release, line)) {
        const auto separator = line.find('=');
        if (separator == std::string::npos) continue;
        const auto key = line.substr(0, separator);
        if (key != "NAME" && key != "VERSION_ID") continue;
        std::istringstream value(line.substr(separator + 1));
        std::string field;
        if (std::getline(value, field) && !field.empty() && field.front() == '"') {
            std::istringstream quoted(field);
            quoted >> std::quoted(field);
        }
        os[key == "NAME" ? "name" : "version"] = field;
    }

    std::set<std::string> models;
    std::ifstream cpuinfo("/proc/cpuinfo");
    while (std::getline(cpuinfo, line)) {
        const auto separator = line.find(':');
        if (separator == std::string::npos) continue;
        const auto key = line.substr(0, separator);
        if (key.compare(0, 10, "model name") != 0 && key.compare(0, 8, "Hardware") != 0) continue;
        const auto start = line.find_first_not_of(" \t", separator + 1);
        if (start != std::string::npos) models.insert(line.substr(start));
    }

    std::set<std::string> physical_cores;
    std::error_code error;
    namespace fs = std::filesystem;
    fs::directory_iterator cpu_dir("/sys/devices/system/cpu", error), end;
    for (; !error && cpu_dir != end; cpu_dir.increment(error)) {
        std::ifstream siblings(cpu_dir->path() / "topology/thread_siblings_list");
        if (std::getline(siblings, line) && !line.empty()) physical_cores.insert(line);
    }

    json memory = {{"total_bytes", 0}};
    std::ifstream meminfo("/proc/meminfo");
    while (std::getline(meminfo, line)) {
        std::istringstream row(line);
        std::string key;
        std::uint64_t kib = 0;
        if (!(row >> key >> kib)) continue;
        if (key == "MemTotal:") memory["total_bytes"] = kib * 1024;
        if (key == "MemAvailable:") memory["available_bytes"] = kib * 1024;
    }

    auto gpus = json::array();
    std::istringstream pci(command_output("LC_ALL=C /usr/bin/lspci -mm 2>/dev/null"));
    while (std::getline(pci, line)) {
        std::istringstream row(line);
        std::string slot, type, vendor, model;
        if (!(row >> slot >> std::quoted(type) >> std::quoted(vendor) >> std::quoted(model))) continue;
        if (type == "VGA compatible controller" || type == "3D controller" ||
            type == "Display controller") gpus.push_back(vendor + " " + model);
    }

    const auto online = sysconf(_SC_NPROCESSORS_ONLN);
    return {
        {"hostname", host.nodename},
        {"os", std::move(os)},
        {"cpu", {{"models", models}, {"physical_cores", physical_cores.size()},
                 {"logical_processors", online > 0 ? online : 0}}},
        {"memory", std::move(memory)},
        {"gpus", std::move(gpus)}
    };
}
#endif

json collect_inventory() {
#ifdef _WIN32
    // Every command and property is fixed by the application.
    return command_json(
        R"ps(%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe -NoProfile -NonInteractive -Command)ps"
        R"ps( "[Console]::OutputEncoding = [System.Text.UTF8Encoding]::new($false);)ps"
        R"ps( $os = Get-CimInstance -ClassName Win32_OperatingSystem -OperationTimeoutSec 5 -ErrorAction SilentlyContinue;)ps"
        R"ps( $cpus = @(Get-CimInstance -ClassName Win32_Processor -OperationTimeoutSec 5 -ErrorAction SilentlyContinue);)ps"
        R"ps( $gpus = @(Get-CimInstance -ClassName Win32_VideoController -OperationTimeoutSec 5 -ErrorAction SilentlyContinue);)ps"
        R"ps( $architecture = @{0='x86'; 5='ARM'; 9='x86_64'; 12='ARM64'};)ps"
        R"ps( $arch = if ($cpus.Count -gt 0 -and $null -ne $cpus[0].Architecture) { $architecture[[int]$cpus[0].Architecture] };)ps"
        R"ps( @{hostname=[Environment]::MachineName; os=@{name=$os.Caption; version=$os.Version; build=$os.BuildNumber; architecture=$arch};)ps"
        R"ps( cpu=@{models=@($cpus | ForEach-Object { if ($_.Name) { $_.Name.Trim() } } | Select-Object -Unique);)ps"
        R"ps( physical_cores=($cpus | Measure-Object -Property NumberOfCores -Sum).Sum;)ps"
        R"ps( logical_processors=($cpus | Measure-Object -Property NumberOfLogicalProcessors -Sum).Sum};)ps"
        R"ps( memory=@{total_bytes=([uint64]$os.TotalVisibleMemorySize * 1024); available_bytes=([uint64]$os.FreePhysicalMemory * 1024)};)ps"
        R"ps( gpus=@($gpus | ForEach-Object { if ($_.Name) { $_.Name.Trim() } } | Select-Object -Unique)} | ConvertTo-Json -Depth 4 -Compress")ps"
    );
#elif defined(__APPLE__)
    struct utsname host {};
    uname(&host);
    const auto model = sysctl_string("machdep.cpu.brand_string");
    auto gpus = json::array();
    const auto displays = command_json(
        "/usr/sbin/system_profiler -json -timeout 5 SPDisplaysDataType"
    );
    if (displays.is_object() && displays.contains("SPDisplaysDataType")) {
        for (const auto& adapter : displays.at("SPDisplaysDataType")) {
            if (!adapter.is_object()) continue;
            const auto name = adapter.find("sppci_model");
            if (name != adapter.end() && name->is_string()) gpus.push_back(*name);
        }
    }
    return {
        {"hostname", host.nodename},
        {"os", {
            {"name", "macOS"},
            {"version", sysctl_string("kern.osproductversion")},
            {"build", sysctl_string("kern.osversion")},
            {"architecture", sysctl_number<int>("hw.optional.arm64") == 1 ? "arm64" : host.machine}
        }},
        {"cpu", {
            {"models", model.empty() ? json::array() : json::array({model})},
            {"physical_cores", sysctl_number<int>("hw.physicalcpu")},
            {"logical_processors", sysctl_number<int>("hw.logicalcpu")}
        }},
        {"memory", {{"total_bytes", sysctl_number<std::uint64_t>("hw.memsize")}}},
        {"gpus", std::move(gpus)}
    };
#elif defined(__linux__)
    return linux_inventory();
#else
    return nullptr;
#endif
}
} // namespace

nlohmann::json server_inventory() {
    using Clock = std::chrono::steady_clock;
    static std::mutex mutex;
    static Clock::time_point collected_at;
    static json inventory;

    const std::lock_guard<std::mutex> lock(mutex);
    if (collected_at == Clock::time_point{} ||
        Clock::now() - collected_at >= std::chrono::seconds(30)) {
        inventory = collect_inventory();
        collected_at = Clock::now();
    }
    return inventory;
}
