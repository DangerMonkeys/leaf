#include "logbook/track_writer.h"

#include <SD_MMC.h>

#include <algorithm>
#include <cstring>
#include <new>

#include "diagnostics/heap_monitor.h"

namespace {
  constexpr uint32_t STACK_BYTES = 4096;
  constexpr UBaseType_t PRIORITY = 5;    // Below the main loop (10) and Bluetooth (9)
  constexpr uint32_t CHUNK_BYTES = 512;  // Frees queue space steadily during a long catch-up
  constexpr uint32_t RETRY_MS = 100;
  constexpr unsigned FINAL_RETRIES = 20;

  void signal(QueueHandle_t queue) {
    const uint8_t event = 0;
    xQueueSend(queue, &event, 0);  // A full queue already holds a signal
  }

  bool waitForSignal(QueueHandle_t queue, TickType_t ticks) {
    uint8_t event;
    return xQueueReceive(queue, &event, ticks) == pdTRUE;
  }
}  // namespace

// ------------------------------------------------------------------ main loop

bool TrackWriter::prepare() {
  if (busy_.load(std::memory_order_acquire)) return false;
  // The two signals stay allocated, because an ending task may still be using them.
  if (!wake_) wake_ = xQueueCreate(1, sizeof(uint8_t));
  if (!progress_) progress_ = xQueueCreate(1, sizeof(uint8_t));
  if (!queue_) queue_ = new (std::nothrow) uint8_t[QUEUE_BYTES];
  if (wake_ && progress_ && queue_) return true;
  cancel();
  problems_ |= NO_MEMORY;
  return false;
}

void TrackWriter::cancel() {
  if (busy_.load(std::memory_order_acquire)) return;
  delete[] queue_;
  queue_ = nullptr;
}

bool TrackWriter::begin(File file, const String& path) {
  if (!queue_ || busy_.load(std::memory_order_acquire)) return false;
  waitForSignal(wake_, 0);
  waitForSignal(progress_, 0);
  head_ = tail_ = 0;
  staged_ = dropped_ = 0;
  recordLost_ = false;
  waitTicks_ = 0;
  accepted_ = 0;
  closing_ = Closing::No;
  signed_ = false;
  problems_ = 0;
  file_ = file;
  path_ = path;
  output_.reset();
  busy_.store(true, std::memory_order_release);
  if (xTaskCreate(task, "IgcWriter", STACK_BYTES, this, PRIORITY, nullptr) != pdPASS) {
    file_ = File();
    busy_ = false;
    cancel();
    problems_ |= NO_MEMORY;
    return false;
  }
  recording_ = true;
  return true;
}

size_t TrackWriter::write(const uint8_t* data, size_t size) {
  if (!recording_) return 0;
  for (size_t done = 0; done < size;) {
    const auto* lineFeed = static_cast<const uint8_t*>(memchr(data + done, '\n', size - done));
    const size_t part = lineFeed ? lineFeed - (data + done) + 1 : size - done;
    append(data + done, part);
    if (lineFeed) commit();
    done += part;
  }
  return size;
}

void TrackWriter::append(const uint8_t* data, size_t size) {
  if (recordLost_) return;
  if (!waitForSpace(size)) {
    recordLost_ = true;
    return;
  }
  const uint32_t offset = staged_ % QUEUE_BYTES;
  const size_t first = std::min<size_t>(size, QUEUE_BYTES - offset);
  memcpy(queue_ + offset, data, first);
  memcpy(queue_, data + first, size - first);
  staged_ += size;
}

void TrackWriter::commit() {
  if (recordLost_) {
    // Take back the part that did fit, so the file only ever holds whole records.
    staged_ = head_.load(std::memory_order_relaxed);
    recordLost_ = false;
    ++dropped_;
    problems_ |= QUEUE_FULL;
    return;
  }
  head_.store(staged_, std::memory_order_release);
  signal(wake_);
}

bool TrackWriter::waitForSpace(size_t size) {
  while (!hasSpace(size)) {
    if (!waitForProgress()) return hasSpace(size);
  }
  return true;
}

void TrackWriter::allowWaiting(uint32_t ms) {
  waitStarted_ = xTaskGetTickCount();
  waitTicks_ = pdMS_TO_TICKS(ms);
}

// Waits for the task to free space or close the file. Returns false once the time is used up.
bool TrackWriter::waitForProgress() {
  const TickType_t elapsed = xTaskGetTickCount() - waitStarted_;
  if (elapsed < waitTicks_ && waitForSignal(progress_, waitTicks_ - elapsed)) return true;
  waitTicks_ = 0;
  return false;
}

void TrackWriter::requestClose(Closing how) {
  recording_ = false;
  closing_.store(how, std::memory_order_release);
  signal(wake_);
}

bool TrackWriter::finish() {
  if (recording_) requestClose(Closing::Finish);
  while (busy_.load(std::memory_order_acquire) && waitForProgress()) {
  }
  if (busy_.load(std::memory_order_acquire) || !signed_) return false;
  // Closing reports no errors, so compare the size the card now holds.
  File saved = SD_MMC.open(path_);
  return saved && saved.size() == accepted_;
}

void TrackWriter::abandon() {
  if (busy_.load(std::memory_order_acquire)) requestClose(Closing::Abandon);
}

bool TrackWriter::waitUntilClosed(uint32_t waitMs) {
  allowWaiting(waitMs);
  while (busy_.load(std::memory_order_acquire) && waitForProgress()) {
  }
  return !busy_.load(std::memory_order_acquire);
}

// ------------------------------------------------------------------ writer task

void TrackWriter::task(void* writer) {
  heap_monitor::registerTask("igc", xTaskGetCurrentTaskHandle());
  static_cast<TrackWriter*>(writer)->run();
  vTaskDelete(nullptr);
}

void TrackWriter::run() {
  signed_ = writeQueued();
  file_.close();
  file_ = File();
  delete[] queue_;
  queue_ = nullptr;
  heap_monitor::registerTask("igc", nullptr);
  busy_.store(false, std::memory_order_release);  // The main loop may start another task from here
  signal(progress_);
}

// Returns true if everything queued was accepted and the file is signed.
bool TrackWriter::writeQueued() {
  unsigned finalFailures = 0;
  for (;;) {
    // Read the request first: nothing is queued after it, so the head read next is final.
    const Closing closing = closing_.load(std::memory_order_acquire);
    if (closing == Closing::Abandon) return false;
    const uint32_t tail = tail_.load(std::memory_order_relaxed);
    const uint32_t ready = head_.load(std::memory_order_acquire) - tail;
    if (!ready) {
      if (closing == Closing::Finish) {
        accepted_ += IgcRecordOutput::G_RECORD_BYTES;
        return output_.writeGRecord();
      }
      waitForSignal(wake_, portMAX_DELAY);
      continue;
    }
    const uint32_t offset = tail % QUEUE_BYTES;
    const size_t size = std::min({ready, QUEUE_BYTES - offset, CHUNK_BYTES});
    const size_t written = output_.write(queue_ + offset, size);
    accepted_ += written;
    tail_.store(tail + written, std::memory_order_release);
    signal(progress_);
    if (written == size) continue;
    // Keep the rest queued and try again. The queue bounds how long this can go on in flight.
    problems_ |= WRITE_FAILED;
    if (closing == Closing::Finish && ++finalFailures > FINAL_RETRIES) return false;
    waitForSignal(wake_, pdMS_TO_TICKS(RETRY_MS));
  }
}
