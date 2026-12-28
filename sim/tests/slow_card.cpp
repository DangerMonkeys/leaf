// Flies the same climbs and sinks with IGC writes that stall for 0, 0.5, 1 and 2 seconds.  The
// vario must keep updating, and its tone must follow the air as closely as with no stall.
#include <Arduino.h>
#include <SD_MMC.h>
#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <string>
#include <thread>

#include "dispatch/message_bus.h"
#include "dispatch/message_injector.h"
#include "instruments/baro.h"
#include "instruments/imu.h"
#include "logbook/igc.h"
#include "logging/log.h"
#include "runtime.h"
#include "sim/board.h"
#include "sim/clock.h"
#include "ui/audio/speaker.h"
#include "ui/settings/settings.h"

extern MessageBus<11> bus;
extern Igc igcFlight;

namespace {
  constexpr uint32_t SAMPLE_MS = 50;      // Pressure and motion reach the instruments at 20 Hz
  constexpr uint32_t LEG_MS = 10000;      // Time in each climb or sink
  constexpr uint32_t REVERSAL_MS = 1000;  // Time the air takes to change from one to the other
  constexpr double CLIMB_MPS = 2;
  constexpr int CYCLES = 6;  // Stalls fall at different points in the beep
  constexpr uint32_t TOLERANCE_MS = 100;

  MessageInjector injector;
  const std::thread::id deviceThread = std::this_thread::get_id();

  // ------------------------------------------------------------------ the air
  double altitudeM = 1000, climbMps = 0, targetMps = 0, accelMps2 = 0;
  uint32_t airMs = 0;

  void moveAir() {
    for (; airMs != uint32_t(millis()); ++airMs) {
      const double step = 2 * CLIMB_MPS / REVERSAL_MS;
      const double change = std::clamp(targetMps - climbMps, -step, step);
      accelMps2 = change * 1000;
      climbMps += change;
      altitudeM += climbMps * .001;
    }
  }

  // ------------------------------------------------------------------ measurements
  struct Result {
    uint32_t longestGapMs = 0;    // Between sensor readings
    uint32_t climbToneMs = 0;     // From the air starting to sink until the climb tone ends
    uint32_t silenceMs = 0;       // From the air starting to climb until the climb tone starts
    uint32_t fixes = 0;           // B records written
    uint32_t longestFixGapS = 0;  // Between B records
    bool fileValid = false;       // Checksum matches and fixes are in time order
  } result;

  std::atomic<bool> writeStarted{false};
  double nextTargetMps = 0;
  bool changed = false;  // The air has passed through zero since the last reversal
  uint32_t zeroMs = 0, lastToneMs = 0;
  bool toneSinceZero = false;

  void observe() {
    if (writeStarted.exchange(false)) {
      targetMps = nextTargetMps;
      changed = false;
    }
    moveAir();
    const bool crossed = targetMps > 0 ? climbMps > 0 : climbMps < 0;
    if (targetMps != 0 && crossed && !changed) {
      changed = true;
      zeroMs = millis();
      toneSinceZero = false;
      lastToneMs = zeroMs;
    }
    if (sim::board().currentTone() == 0 || !changed) return;
    if (!toneSinceZero && targetMps > 0)
      result.silenceMs = std::max(result.silenceMs, uint32_t(millis() - zeroMs));
    toneSinceZero = true;
    lastToneMs = millis();
  }

  void finishLeg() {
    if (targetMps < 0)
      result.climbToneMs = std::max(result.climbToneMs, uint32_t(lastToneMs - zeroMs));
    // A climb that never sounds would otherwise go unnoticed.
    if (targetMps > 0 && !toneSinceZero) result.silenceMs = LEG_MS;
  }

  // ------------------------------------------------------------------ the card
  uint32_t stallMs = 0;
  std::atomic<bool> stallNextWrite{false};

  bool onWrite(const char* path, size_t) {
    if (!strstr(path, ".igc") || !stallNextWrite) return true;
    const uint64_t until = sim::clock().nowUs() + uint64_t(stallMs) * 1000;
    writeStarted = true;  // The air changes now, so a held-up vario misses the whole change
    stallNextWrite = false;
    if (std::this_thread::get_id() == deviceThread) {
      // The main loop is stuck in this write: time passes, but nothing else runs.
      while (sim::clock().nowUs() < until) {
        sim::clock().advanceUs(1000);
        observe();
      }
    } else {
      // Another task is writing, so the main loop moves time on.
      while (sim::clock().nowUs() < until)
        std::this_thread::sleep_for(std::chrono::microseconds(20));
    }
    return true;
  }

  // Gives a writer on another thread time to start the write, so that the air always changes at the
  // same point in the beep.
  void waitForWrite() {
    for (int i = 0; i < 50000 && stallNextWrite; ++i)
      std::this_thread::sleep_for(std::chrono::microseconds(20));
  }

  // ------------------------------------------------------------------ the sensors
  uint32_t lastSampleMs = 0, lastFixMs = 0;
  uint32_t clockOriginMs = 0;

  void sendNmea(const char* sentence) {
    uint8_t checksum = 0;
    for (const char* c = sentence; *c; ++c) checksum ^= *c;
    char line[200];
    snprintf(line, sizeof(line), "G%lu,$%s*%02X", (unsigned long)millis(), sentence, checksum);
    assert(injector.handleLine(line, strlen(line)));
  }

  void sendFix() {
    const uint32_t s = 12 * 3600 + (millis() - clockOriginMs) / 1000;
    char time[7], sentence[160];
    snprintf(time, sizeof(time), "%02u%02u%02u", s / 3600, s / 60 % 60, s % 60);
    snprintf(sentence, sizeof(sentence),
             "GNGGA,%s.00,4730.0000,N,01112.0000,E,1,12,0.9,%.1f,M,47.0,M,,", time, altitudeM);
    sendNmea(sentence);
    snprintf(sentence, sizeof(sentence),
             "GNRMC,%s.00,A,4730.0000,N,01112.0000,E,20.00,0.00,150726,,,A", time);
    sendNmea(sentence);
    sendNmea("GNGSA,A,3,01,02,03,04,05,06,07,08,,,,,1.8,0.9,1.5");
  }

  // Like the sensor drivers, this only runs when the main loop does, and then reads the air as it
  // is now.  Readings missed during a stall are gone.
  void readSensors() {
    const uint32_t now = millis();
    if (now - lastSampleMs >= SAMPLE_MS) {
      if (igcFlight.started())
        result.longestGapMs = std::max(result.longestGapMs, now - lastSampleMs);
      lastSampleMs = now;
      MotionUpdate motion(now);
      motion.hasAcceleration = true;
      motion.az = 1 + accelMps2 / 9.80665;
      motion.gz = 1;
#ifdef USE_LSM6DSV
      motion.hasGravity = true;
#else
      motion.hasOrientation = true;
#endif
      bus.receive(motion);
      bus.receive(PressureUpdate(now, lround(101325 * pow(1 - altitudeM / 44331, 1 / .190264))));
    }
    if (now - lastFixMs >= 1000) {
      lastFixMs = now;
      sendFix();
    }
  }

  void runFor(uint32_t ms) {
    const uint32_t start = millis();
    while (uint32_t(millis() - start) < ms) {
      sim::runtime().step();
      observe();
      readSensors();
    }
  }

  // ------------------------------------------------------------------ the flight
  void checkFile(const String& path, const char* validator) {
    const std::string onHost = SD_MMC.hostPath(path.c_str());
    result.fileValid = system((std::string(validator) + " " + onHost + " >/dev/null").c_str()) == 0;

    File file = SD_MMC.open((String("/") + path).c_str());
    assert(file);
    const String text = file.readString();
    int previous = -1;
    for (int at = text.indexOf("\nB"); at >= 0; at = text.indexOf("\nB", at + 1)) {
      const String time = text.substring(at + 2, at + 8);
      const int s = time.substring(0, 2).toInt() * 3600 + time.substring(2, 4).toInt() * 60 +
                    time.substring(4, 6).toInt();
      if (previous >= 0) {
        result.fileValid &= s >= previous;
        result.longestFixGapS = std::max(result.longestFixGapS, uint32_t(s - previous));
      }
      previous = s;
      ++result.fixes;
    }
  }

  Result fly(uint32_t stall, const char* validator) {
    result = Result();
    stallMs = stall;
    targetMps = climbMps = 0;
    baro.sleep();
    baro.wake();
    imu.wake();
    runFor(30000);
    assert(baro.climbRateFilteredValid());

    flightTimer_start();
    runFor(LEG_MS);
    assert(igcFlight.started());
    for (int i = 0; i < 2 * CYCLES; ++i) {
      nextTargetMps = i % 2 ? -CLIMB_MPS : CLIMB_MPS;
      stallNextWrite = true;
      while (targetMps != nextTargetMps) {
        const auto second = logbook.duration;
        runFor(1);
        if (logbook.duration != second) waitForWrite();
      }
      runFor(LEG_MS);
      finishLeg();
    }
    const String path = igcFlight.trackLogPath();
    flightTimer_stop(false);
    checkFile(path, validator);
    return result;
  }
}  // namespace

int main(int argc, char** argv) {
  assert(argc == 2);
  std::filesystem::remove_all("sim/build-tests/slow-card");
  sim::Runtime::Options options;
  options.httpPort = 0;
  options.speed = 0;
  options.acceptWarning = true;
  options.exitOnFatalError = true;
  options.statePath = "sim/build-tests/slow-card/state";
  options.cardRoot = "sim/build-tests/slow-card/card";
  sim::runtime().configure(options);
  sim::runtime().boot();
  settings.loadDefaults();
  settings.log_autoStart = settings.log_autoStop = false;
  settings.log_saveTrack = true;
  settings.system_autoOff = 0;
  settings.system_showWarning = false;
  settings.vario_quietMode = false;
  settings.vario_sinkAlarm = 0;  // Only the climb tone sounds
  speaker.unMute();
  speaker.setVolume(Speaker::SoundChannel::FX, SpeakerVolume::Off);
  speaker.setVolume(Speaker::SoundChannel::Vario, SpeakerVolume::Low);
  injector.setBus(&bus);
  airMs = lastSampleMs = lastFixMs = clockOriginMs = millis();
  fs::simSetWriteHook(onWrite);

  constexpr uint32_t STALLS_MS[] = {0, 500, 1000, 2000};
  Result results[std::size(STALLS_MS)];
  for (size_t i = 0; i < std::size(STALLS_MS); ++i) results[i] = fly(STALLS_MS[i], argv[1]);

  const Result& reference = results[0];
  bool passed = true;
  puts("Worst case for each length of write stall:");
  for (size_t i = 0; i < std::size(STALLS_MS); ++i) {
    const Result& r = results[i];
    printf(
        "%4u ms: sensor gap %u ms, climb tone in sink %u ms, silence in climb %u ms, "
        "fixes up to %u s apart, checksum %s\n",
        STALLS_MS[i], r.longestGapMs, r.climbToneMs, r.silenceMs, r.longestFixGapS,
        r.fileValid ? "valid" : "INVALID");
    passed &= r.fileValid && r.fixes > 0 && r.longestGapMs <= SAMPLE_MS + TOLERANCE_MS &&
              r.climbToneMs <= reference.climbToneMs + TOLERANCE_MS &&
              r.silenceMs <= reference.silenceMs + TOLERANCE_MS &&
              r.longestFixGapS <= reference.longestFixGapS;
  }
  puts(passed ? "The vario keeps up while the card is slow" : "A slow card holds up the vario");
  return passed ? 0 : 1;
}
