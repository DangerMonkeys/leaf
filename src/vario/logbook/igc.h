#pragma once
#include "IgcLogger.h"
#include "flight.h"
#include "igc_ambient_log.h"
#include "igc_sensor_log.h"
#include "track_writer.h"

struct Waypoint;

// X for non-registered, LF for Leaf
#define IGC_MANUFACTURER_CODE "XLV"

class Igc : public Flight {
 public:
  bool startFlight() override;
  void end(const FlightStats stats, bool showSummary = true) override;
  bool started() override { return writer_.recording(); }

  const String fileNameSuffix() const override { return "igc"; }

  const String desiredFileName() const override;
  void log(unsigned long durationSec) override;

  void markSavedPoint(const Waypoint& waypoint);
  void markEnd(const char* cause);

  // After end(): the whole signed file is on the card.
  bool fileSaved() const { return fileSaved_; }
  // Lets go of the file so the card can be unmounted. Returns false if it is still open.
  bool releaseFile(uint32_t waitMs, bool cardRemoved);
  // Recording problems since the last call, as TrackWriter::Problem flags.
  uint8_t takeProblems() { return writer_.takeProblems(); }

 private:
  IgcLogger logger;
  TrackWriter writer_;
  bool fileSaved_ = false;
  uint32_t droppedNoted_ = 0;
  IgcSensorLog sensorLog_;
  IgcAmbientLog ambientLog_;
  bool sensorClockValid_ = false;
  uint32_t sensorClockMs_ = 0, sensorClockUtcMs_ = 0;
  void logSensors(bool writeSample);
  void logSensorClock();
  void logDropped();
  void logDiagnostics(bool final = false);
  void setPilotFromProfiles();
  void writeActiveNavigationDeclaration();
};
