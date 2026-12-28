#pragma once

#include <Arduino.h>
#include <FS.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

#include <atomic>

#include "logbook/igc_record_output.h"

// Writes an IGC file from a low-priority task, so a slow card cannot hold up the main loop.
//
// The main loop is the only producer. It adds text to a bounded queue, and each record becomes
// visible to the task when its line feed arrives. If a record does not fit, the whole record is
// dropped and counted. The task owns the file until it closes it, and signs what it wrote.
class TrackWriter : public Print {
 public:
  // Flights record about 80 bytes a second, and at most about 750 in a second with a diagnostic
  // report, so this covers a stall of well over 10 seconds.
  static constexpr uint32_t QUEUE_BYTES = 2048;

  enum Problem : uint8_t {
    WRITE_FAILED = 1,  // The card refused data. The task keeps trying.
    QUEUE_FULL = 2,    // At least one record was dropped
    NO_MEMORY = 4,     // The queue or the task could not be created
  };

  // Allocates the queue. Returns false if the last file is still being closed or memory is short.
  bool prepare();
  // Frees the queue if no file was opened after prepare().
  void cancel();
  // Takes over an open file.
  bool begin(File file, const String& path);

  bool recording() const { return recording_; }
  // Lets writes and finish() wait for the card, for this long in total. Zero never waits, which is
  // the state after begin().
  void allowWaiting(uint32_t ms);
  bool mayWait() const { return waitTicks_ != 0; }
  bool hasSpace(uint32_t bytes) const {
    return QUEUE_BYTES - (staged_ - tail_.load(std::memory_order_acquire)) >= bytes;
  }

  using Print::write;
  size_t write(uint8_t byte) override { return write(&byte, 1); }
  size_t write(const uint8_t* data, size_t size) override;

  // Writes what is queued, signs and closes the file. Returns true once all of it is on the card.
  // If the allowed time runs out, the task carries on by itself.
  bool finish();
  // Closes the file without writing the rest, for a card that is no longer there.
  void abandon();
  // Waits for the task to close its file. Returns true if no file is open.
  bool waitUntilClosed(uint32_t waitMs);

  uint32_t droppedRecords() const { return dropped_; }
  // Problems since the last call, as Problem flags.
  uint8_t takeProblems() { return problems_.exchange(0); }

 private:
  enum class Closing : uint8_t { No, Finish, Abandon };

  static void task(void* writer);
  void run();
  bool writeQueued();
  void append(const uint8_t* data, size_t size);
  void commit();
  bool waitForSpace(size_t size);
  bool waitForProgress();
  void requestClose(Closing how);

  // Positions count every byte since begin(). Unsigned wrap-around is harmless.
  uint8_t* queue_ = nullptr;
  std::atomic<uint32_t> head_{0};     // End of the last complete record; written by the main loop
  std::atomic<uint32_t> tail_{0};     // First byte not yet written; written by the task
  QueueHandle_t wake_ = nullptr;      // Tells the task about records or a close request
  QueueHandle_t progress_ = nullptr;  // Tells the main loop about space or a closed file

  // Main loop only
  uint32_t staged_ = 0;  // End of the record being added
  uint32_t dropped_ = 0;
  TickType_t waitStarted_ = 0, waitTicks_ = 0;
  bool recordLost_ = false;
  bool recording_ = false;
  String path_;

  // Task only while busy_
  File file_;
  IgcRecordOutput output_{file_};
  uint32_t accepted_ = 0;  // Bytes the filesystem said it took

  std::atomic<Closing> closing_{Closing::No};
  std::atomic<bool> busy_{false};
  std::atomic<bool> signed_{false};  // Everything queued and the signature were accepted
  std::atomic<uint8_t> problems_{0};
};
