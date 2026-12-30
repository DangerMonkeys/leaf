#include "heap_monitor.h"
#include "logbook/logbook_io.h"
#include "storage/checked_file.h"

#include <Arduino.h>
#include <SD_MMC.h>
#include <string.h>
#include <atomic>
#include <memory>
#include <mutex>
#include <new>

#include "diagnostics/cpu_utilization.h"
#include "diagnostics/diagnostic_logs.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "ui/settings/settings.h"

namespace heap_monitor {
  namespace {
    constexpr size_t SAMPLE_COUNT = 32;
    constexpr size_t EVENT_LENGTH = 28;
    constexpr size_t TASK_NAME_LENGTH = 12;
    constexpr uint32_t STACK_SAMPLE_INTERVAL_MS = 30000;
    struct Sample {
      uint32_t millis;
      char event[EVENT_LENGTH];
      uint32_t freeHeap;
      uint32_t minFreeHeap;
      uint32_t largestFreeBlock;
      uint32_t maxAllocHeap;
      uint32_t internalFree;
      uint32_t internalLargest;
      uint32_t psramFree;
      uint32_t psramLargest;
      uint32_t stackHighWater;
      uint32_t loopStackHighWater;
      uint32_t bleStackHighWater;
      uint32_t fanetTxStackHighWater;
      uint32_t fanetRxStackHighWater;
      char currentTask[TASK_NAME_LENGTH];
    };

    struct RegisteredTask {
      const char* name;
      TaskHandle_t handle = nullptr;
      uint32_t minimumUnused = UINT32_MAX;
      uint32_t instances = 0;
    };

    std::atomic<bool> historyEnabled{false};
    std::mutex historyMutex;
    std::mutex registeredTasksMutex;
    std::unique_ptr<Sample[]> samples;
    size_t nextSample = 0;
    size_t sampleTotal = 0;
    RegisteredTask registeredTasks[] = {{"loop"}, {"ble"}, {"fanet_tx"}, {"fanet_rx"}, {"igc"}};
    StackMonitorState stackState = StackMonitorState::Idle;
    uint32_t stackStarted = 0;
    uint32_t lastStackSample = 0;
    uint32_t stackElapsed = 0;
    uint32_t stackSequence = 0;
    bool sdLoggingEnabled = false;

    void copyEvent(char* dest, const char* event) {
      if (!event) event = "";
      size_t i = 0;
      for (; i + 1 < EVENT_LENGTH && event[i] != '\0'; i++) {
        dest[i] = event[i];
      }
      dest[i] = '\0';
    }

    void copyTaskName(char* dest, const char* name) {
      if (!name) name = "";
      size_t i = 0;
      for (; i + 1 < TASK_NAME_LENGTH && name[i] != '\0'; i++) {
        dest[i] = name[i];
      }
      dest[i] = '\0';
    }

    uint32_t stackHighWaterFor(const char* name) {
      std::lock_guard<std::mutex> lock(registeredTasksMutex);
      for (const RegisteredTask& task : registeredTasks) {
        if (task.handle && strncmp(task.name, name, TASK_NAME_LENGTH) == 0) {
          return uxTaskGetStackHighWaterMark(task.handle);
        }
      }
      return 0;
    }

    void sampleStack(RegisteredTask& task) {
      if (!task.handle) return;
      const uint32_t unused = uxTaskGetStackHighWaterMark(task.handle);
      if (unused < task.minimumUnused) task.minimumUnused = unused;
    }

    void sampleStacks(uint32_t now) {
      for (RegisteredTask& task : registeredTasks) sampleStack(task);
      lastStackSample = now;
    }

    void freezeStackMonitor(uint32_t now) {
      sampleStacks(now);
      stackElapsed = now - stackStarted;
      stackState = StackMonitorState::Frozen;
    }

    void writeHeaderIfNeeded(File& file, const char* path) {
      if (SD_MMC.exists(path) && file.size() > 0) return;
      file.println(
          "millis,source,event,detail,key,value,free_heap,min_free_heap,largest_free_block,max_"
          "alloc_heap,"
          "internal_free,internal_largest,psram_free,psram_largest,current_task,"
          "stack_high_water,loop_stack_high_water,ble_stack_high_water,"
          "fanet_tx_stack_high_water,fanet_rx_stack_high_water");
    }

    void captureSample(Sample& sample, const char* event) {
      sample.millis = millis();
      copyEvent(sample.event, event);
      sample.freeHeap = esp_get_free_heap_size();
      sample.minFreeHeap = esp_get_minimum_free_heap_size();
      sample.largestFreeBlock = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
      sample.maxAllocHeap = ESP.getMaxAllocHeap();
      sample.internalFree = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
      sample.internalLargest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
      sample.psramFree = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
      sample.psramLargest = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
      sample.stackHighWater = uxTaskGetStackHighWaterMark(NULL);
      sample.loopStackHighWater = stackHighWaterFor("loop");
      sample.bleStackHighWater = stackHighWaterFor("ble");
      sample.fanetTxStackHighWater = stackHighWaterFor("fanet_tx");
      sample.fanetRxStackHighWater = stackHighWaterFor("fanet_rx");
      copyTaskName(sample.currentTask, pcTaskGetName(NULL));
    }

    void writeSample(File& file, const char* source, const Sample& sample) {
      file.printf("%lu,%s,%s,,,,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%s,%lu,%lu,%lu,%lu,%lu\n",
                  static_cast<unsigned long>(sample.millis), source ? source : "heap", sample.event,
                  static_cast<unsigned long>(sample.freeHeap),
                  static_cast<unsigned long>(sample.minFreeHeap),
                  static_cast<unsigned long>(sample.largestFreeBlock),
                  static_cast<unsigned long>(sample.maxAllocHeap),
                  static_cast<unsigned long>(sample.internalFree),
                  static_cast<unsigned long>(sample.internalLargest),
                  static_cast<unsigned long>(sample.psramFree),
                  static_cast<unsigned long>(sample.psramLargest), sample.currentTask,
                  static_cast<unsigned long>(sample.stackHighWater),
                  static_cast<unsigned long>(sample.loopStackHighWater),
                  static_cast<unsigned long>(sample.bleStackHighWater),
                  static_cast<unsigned long>(sample.fanetTxStackHighWater),
                  static_cast<unsigned long>(sample.fanetRxStackHighWater));
    }

    bool rememberSample(const char* event, Sample& sample) {
      if (!historyEnabled.load()) return false;
      std::lock_guard<std::mutex> lock(historyMutex);
      if (!samples) return false;
      captureSample(sample, event);
      samples[nextSample] = sample;
      nextSample = (nextSample + 1) % SAMPLE_COUNT;
      if (sampleTotal < SAMPLE_COUNT) sampleTotal++;
      return true;
    }

  }  // namespace

  void setHistoryEnabled(bool enabled) {
    if (enabled == historyEnabled.load()) return;
    bool failed = false;
    {
      std::lock_guard<std::mutex> lock(historyMutex);
      if (enabled == bool(samples)) return;
      if (enabled) samples.reset(new (std::nothrow) Sample[SAMPLE_COUNT]);
      historyEnabled.store(enabled && bool(samples));
      if (!enabled) samples.reset();
      nextSample = sampleTotal = 0;
      failed = enabled && !samples;
    }
    if (failed) Serial.println("Unable to allocate System Events heap history");
  }

  void record(const char* event) {
    Sample sample;
    rememberSample(event, sample);
  }

  void checkpoint(const char* event) {
    Sample sample;
    if (!rememberSample(event, sample)) return;

    // Retain the bounded RAM history during timing capture; exporting is explicit.
    if (cpu_utilization::capturing() || !sdLoggingEnabled || !diagnostic_logs::ensureDirectory())
      return;

    const bool existed = SD_MMC.exists(diagnostic_logs::SYSTEM_EVENTS_PATH);
    File file = SD_MMC.open(diagnostic_logs::SYSTEM_EVENTS_PATH, "a", true);
    if (!file) return;
    if (!existed || file.size() == 0)
      writeHeaderIfNeeded(file, diagnostic_logs::SYSTEM_EVENTS_PATH);
    writeSample(file, "heap", sample);
    file.close();
  }

  void registerTask(const char* name, TaskHandle_t handle) {
    if (!name) return;
    std::lock_guard<std::mutex> lock(registeredTasksMutex);

    for (RegisteredTask& task : registeredTasks) {
      if (strcmp(task.name, name) != 0) continue;
      if (task.handle == handle) return;
      if (stackState == StackMonitorState::Running) {
        sampleStack(task);
        if (handle) ++task.instances;
      }
      task.handle = handle;
      return;
    }
  }

  StackMonitorState stackMonitorState() {
    std::lock_guard<std::mutex> lock(registeredTasksMutex);
    return stackState;
  }

  void startStackMonitor() {
    std::lock_guard<std::mutex> lock(registeredTasksMutex);
    if (!settings.dev_mode || stackState != StackMonitorState::Idle) return;
    for (RegisteredTask& task : registeredTasks) {
      task.minimumUnused = UINT32_MAX;
      task.instances = task.handle ? 1 : 0;
    }
    stackStarted = millis();
    sampleStacks(stackStarted);
    stackState = StackMonitorState::Running;
  }

  void updateStackMonitor() {
    std::lock_guard<std::mutex> lock(registeredTasksMutex);
    if (stackState != StackMonitorState::Running) return;
    const uint32_t now = millis();
    if (!settings.dev_mode)
      freezeStackMonitor(now);
    else if (now - lastStackSample >= STACK_SAMPLE_INTERVAL_MS)
      sampleStacks(now);
  }

  bool saveStackMonitor() {
    // Only the firmware loop starts, freezes or exports sessions. Task registration
    // can run elsewhere, so freeze the readings under the registry lock before SD I/O.
    {
      std::lock_guard<std::mutex> lock(registeredTasksMutex);
      if (stackState == StackMonitorState::Idle) return false;
      if (stackState == StackMonitorState::Running) freezeStackMonitor(millis());
    }
    if (!diagnostic_logs::ensureDirectory()) return false;

    char path[48];
    do {
      snprintf(path, sizeof(path), "/diagnostics/stack_%lu.csv", (unsigned long)++stackSequence);
    } while (SD_MMC.exists(path));
    logbook_io::Guard transaction;
    if (!transaction) return false;
    checked_file::Writer file(path);
    if (!file) return false;
    constexpr char header[] = "task,elapsed_ms,instances,min_unused_bytes\n";
    bool written = file.write(reinterpret_cast<const uint8_t*>(header), sizeof(header) - 1) ==
                   sizeof(header) - 1;
    for (const RegisteredTask& task : registeredTasks) {
      char minimum[16] = {};
      if (task.minimumUnused != UINT32_MAX)
        snprintf(minimum, sizeof(minimum), "%lu", (unsigned long)task.minimumUnused);
      char row[60];
      const int size =
          snprintf(row, sizeof(row), "%s,%lu,%lu,%s\n", task.name, (unsigned long)stackElapsed,
                   (unsigned long)task.instances, minimum);
      written &= file.write(reinterpret_cast<const uint8_t*>(row), size) == size_t(size);
    }
    const bool complete = file.finish(path);
    if (!written || !complete) {
      SD_MMC.remove(path);
      return false;
    }
    Serial.printf("Stack monitor saved %s\n", path);
    std::lock_guard<std::mutex> lock(registeredTasksMutex);
    stackState = StackMonitorState::Idle;
    return true;
  }

  void snapshot(Snapshot& s) {
    s.internalFree = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    s.internalMin = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    s.internalLargest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    s.loopStack = stackHighWaterFor("loop");
    s.bleStack = stackHighWaterFor("ble");
    s.fanetTxStack = stackHighWaterFor("fanet_tx");
    s.fanetRxStack = stackHighWaterFor("fanet_rx");
  }

  void setSdLoggingEnabled(bool enabled) { sdLoggingEnabled = enabled; }

  bool dumpToSd(const char* path) {
    if (!historyEnabled.load()) return false;
    if (!path || path[0] == '\0') return false;
    if (!sdLoggingEnabled) return false;
    if (!diagnostic_logs::ensureDirectory()) return false;
    std::lock_guard<std::mutex> lock(historyMutex);
    if (!samples) return false;

    const char* outputPath = diagnostic_logs::SYSTEM_EVENTS_PATH;
    const bool existed = SD_MMC.exists(outputPath);
    File file = SD_MMC.open(outputPath, "a", true);
    if (!file) return false;

    if (!existed || file.size() == 0) writeHeaderIfNeeded(file, outputPath);

    const size_t start = sampleTotal < SAMPLE_COUNT ? 0 : nextSample;
    for (size_t i = 0; i < sampleTotal; i++) {
      const Sample& sample = samples[(start + i) % SAMPLE_COUNT];
      writeSample(file, "heap_snapshot", sample);
    }
    file.close();
    return true;
  }

  void clear() {
    if (!historyEnabled.load()) return;
    std::lock_guard<std::mutex> lock(historyMutex);
    nextSample = 0;
    sampleTotal = 0;
  }

}  // namespace heap_monitor
