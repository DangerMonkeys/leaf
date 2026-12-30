// Records flights while the card misbehaves: writes that hang or fail, a card that is pulled out,
// and stopping or shutting down with writes still waiting.
#include <Arduino.h>
#include <SD_MMC.h>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>

#include "dispatch/message_bus.h"
#include "dispatch/message_injector.h"
#include "instruments/baro.h"
#include "logbook/igc.h"
#include "logging/log.h"
#include "power.h"
#include "runtime.h"
#include "sim/clock.h"
#include "storage/sd_card.h"
#include "ui/display/pages/dialogs/page_flight_summary.h"
#include "ui/settings/settings.h"

extern MessageBus<11> bus;
extern Igc igcFlight;

#define CHECK(condition)                                              \
  do {                                                                \
    if (!(condition)) {                                               \
      fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      release();                                                      \
      fflush(stdout);                                                 \
      std::_Exit(1);                                                  \
    }                                                                 \
  } while (0)

namespace {
  using HostClock = std::chrono::steady_clock;

  MessageInjector injector;
  PageFlightSummary modalController;  // Any page gives access to the shared page stack
  const char* validator;

  // ------------------------------------------------------------------ the card
  std::atomic<bool> hang{false};     // IGC writes wait until this clears
  std::atomic<bool> hanging{false};  // One is waiting now
  std::atomic<bool> fail{false};     // IGC writes are refused

  bool onWrite(const char* path, size_t) {
    if (!strstr(path, ".igc")) return true;
    while (hang) {
      hanging = true;
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    hanging = false;
    return !fail;
  }
  void release() { hang = fail = false; }

  // ------------------------------------------------------------------ the sensors
  uint32_t lastSampleMs = 0, lastFixMs = 0, clockOriginMs = 0;

  void sendNmea(const char* sentence) {
    uint8_t checksum = 0;
    for (const char* c = sentence; *c; ++c) checksum ^= *c;
    char line[200];
    snprintf(line, sizeof(line), "G%lu,$%s*%02X", (unsigned long)millis(), sentence, checksum);
    CHECK(injector.handleLine(line, strlen(line)));
  }

  uint32_t longestSampleGapMs = 0;

  // Real time also passes, a little at a time, so the writer task gets its turn.
  void runFor(uint32_t ms) {
    const uint32_t start = millis();
    while (uint32_t(millis() - start) < ms) {
      sim::runtime().step();
      const uint32_t now = millis();
      if (now - lastSampleMs >= 50) {
        longestSampleGapMs = std::max(longestSampleGapMs, now - lastSampleMs);
        lastSampleMs = now;
        const double altitudeM = 1000 + 100 * sin(now / 20000.0);
        MotionUpdate motion(now);
        motion.hasAcceleration = true;
        motion.az = 1 - 0.25 * sin(now / 20000.0) / 9.80665;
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
        const uint32_t s = 12 * 3600 + (now - clockOriginMs) / 1000;
        char time[7], sentence[160];
        snprintf(time, sizeof(time), "%02u%02u%02u", s / 3600, s / 60 % 60, s % 60);
        snprintf(sentence, sizeof(sentence),
                 "GNGGA,%s.00,4730.0000,N,01112.0000,E,1,12,0.9,1000.0,M,47.0,M,,", time);
        sendNmea(sentence);
        snprintf(sentence, sizeof(sentence),
                 "GNRMC,%s.00,A,4730.0000,N,01112.0000,E,20.00,0.00,150726,,,A", time);
        sendNmea(sentence);
        sendNmea("GNGSA,A,3,01,02,03,04,05,06,07,08,,,,,1.8,0.9,1.5");
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    }
  }

  // ------------------------------------------------------------------ the file
  struct Track {
    bool valid = false;  // The checksum matches
    unsigned fixes = 0, dropped = 0;
    unsigned longestGapS = 0;
    bool ordered = true, ended = false;
  };

  Track readTrack(const String& path) {
    Track track;
    const std::string onHost = SD_MMC.hostPath(path.c_str());
    track.valid = system((std::string(validator) + " " + onHost + " >/dev/null 2>&1").c_str()) == 0;
    File file = SD_MMC.open((String("/") + path).c_str());
    CHECK(file);
    const String text = file.readString();
    int previous = -1;
    for (int start = 0, end; (end = text.indexOf('\n', start)) >= 0; start = end + 1) {
      const String line = text.substring(start, end);
      CHECK(line.endsWith("\r"));
      if (line.startsWith("LXLVDROP N=")) track.dropped += line.substring(11).toInt();
      if (line.startsWith("LXLVEND ")) track.ended = true;
      if (!line.startsWith("B")) continue;
      CHECK(line.length() == 36 + 18 || line.length() == 36 + 19);  // Never part of a record
      const int s = line.substring(1, 3).toInt() * 3600 + line.substring(3, 5).toInt() * 60 +
                    line.substring(5, 7).toInt();
      if (previous >= 0) {
        track.ordered &= s >= previous;
        track.longestGapS = std::max(track.longestGapS, unsigned(s - previous));
      }
      previous = s;
      ++track.fixes;
    }
    return track;
  }

  void startFlight() {
    release();
    modalController.pop_all_pages();
    flightTimer_start();
    runFor(5000);
    CHECK(igcFlight.started());
    longestSampleGapMs = 0;
  }

  bool messageShown() { return modalController.get_modal_page() != nullptr; }

  // Waits for the writer to reach the hanging write.
  void hangWrites() {
    hang = true;
    while (!hanging) runFor(100);
  }

  double secondsFor(void (*action)()) {
    const auto start = HostClock::now();
    action();
    return std::chrono::duration<double>(HostClock::now() - start).count();
  }

  // ------------------------------------------------------------------ the cases
  void fullQueue() {
    startFlight();
    hangWrites();
    runFor(60000);
    CHECK(longestSampleGapMs <= 60);
    CHECK(messageShown());
    release();
    runFor(20000);
    const String path = igcFlight.trackLogPath();
    flightTimer_stop(false);
    const Track track = readTrack(path);
    printf("60 s stall: %u records dropped, longest gap between fixes %u s, checksum %s\n",
           track.dropped, track.longestGapS, track.valid ? "valid" : "INVALID");
    CHECK(track.valid && track.ordered && track.ended);
    CHECK(track.dropped > 0 && track.longestGapS > 20 && track.longestGapS < 50);
    CHECK(igcFlight.fileSaved());
  }

  void failedWrites() {
    startFlight();
    fail = true;
    runFor(3000);
    CHECK(messageShown());
    CHECK(longestSampleGapMs <= 60);
    release();
    runFor(10000);
    const String path = igcFlight.trackLogPath();
    flightTimer_stop(false);
    const Track track = readTrack(path);
    printf("3 s of failed writes: %u records dropped, checksum %s\n", track.dropped,
           track.valid ? "valid" : "INVALID");
    CHECK(track.valid && track.ordered && track.ended && track.dropped == 0);
    CHECK(track.longestGapS <= 2);
  }

  void failedStop() {
    startFlight();
    fail = true;
    runFor(2000);
    modalController.pop_all_pages();
    flightTimer_stop(true);
    CHECK(!igcFlight.fileSaved());
    CHECK(messageShown());
    printf("Writes failing at the stop: reported as incomplete\n");
    release();
    CHECK(log_releaseTrackFile(5000));
  }

  void cardRemoved() {
    startFlight();
    const String first = igcFlight.trackLogPath();
    runFor(60000);
    const float climbMax = logbook.climb_max;
    const auto launchAltitude = logbook.alt_start;
    CHECK(climbMax > 0);
    SD_MMC.simSetPresent(false);
    runFor(5000);
    CHECK(!sdcard.isMounted() && !igcFlight.started());
    CHECK(flightTimer_isRunning() && !flightTimer_isLogging());
    CHECK(messageShown());
    CHECK(longestSampleGapMs <= 60);
    SD_MMC.simSetPresent(true);
    runFor(20000);
    CHECK(sdcard.isMounted() && igcFlight.started());
    CHECK(logbook.climb_max >= climbMax && logbook.alt_start == launchAltitude);
    const String second = igcFlight.trackLogPath();
    CHECK(second != first);
    flightTimer_stop(false);
    const Track track = readTrack(second);
    printf(
        "Card pulled out and put back: recording resumed in a new file with %u fixes, "
        "checksum %s\n",
        track.fixes, track.valid ? "valid" : "INVALID");
    CHECK(track.valid && track.ordered && track.ended && track.fixes > 10);
    CHECK(igcFlight.fileSaved());
  }

  void stopWithWritesWaiting() {
    startFlight();
    hangWrites();
    runFor(3000);
    const String path = igcFlight.trackLogPath();
    std::thread card([] {
      std::this_thread::sleep_for(std::chrono::seconds(1));
      release();
    });
    const double seconds = secondsFor([] { flightTimer_stop(false); });
    card.join();
    const Track track = readTrack(path);
    printf("Stopped with 3 s of records waiting: saved in %.1f s, checksum %s\n", seconds,
           track.valid ? "valid" : "INVALID");
    CHECK(track.valid && track.ordered && track.ended && track.dropped == 0);
    CHECK(track.longestGapS <= 2 && igcFlight.fileSaved());
  }

  void stopWithStuckCard() {
    startFlight();
    hangWrites();
    const String path = igcFlight.trackLogPath();
    const double seconds = secondsFor([] { flightTimer_stop(true); });
    printf("Stopped with a write that never ends: gave up after %.1f s\n", seconds);
    CHECK(seconds < 3.5 && !igcFlight.fileSaved() && messageShown());
    // The card stays with the writer, and a new flight waits for it.
    CHECK(!log_releaseTrackFile(0));
    sdcard.unmount();
    CHECK(sdcard.isMounted());
    flightTimer_start();
    runFor(3000);
    CHECK(flightTimer_isRunning() && !igcFlight.started());
    release();
    runFor(3000);
    CHECK(igcFlight.started() && igcFlight.trackLogPath() != path);
    flightTimer_stop(false);
    const Track track = readTrack(path);
    CHECK(track.valid && track.ordered && track.ended);
    printf("The late file was finished once the card responded, checksum valid\n");
  }

  void handOverToUsb() {
    startFlight();
    hangWrites();
    runFor(2000);
    const String path = igcFlight.trackLogPath();
    std::thread card([] {
      std::this_thread::sleep_for(std::chrono::milliseconds(500));
      release();
    });
    CHECK(log_releaseTrackFile(3000));  // What SDCard does before unmounting or handing over
    card.join();
    CHECK(!igcFlight.started() && igcFlight.fileSaved());
    const Track track = readTrack(path);
    printf("Released for USB: %u fixes, checksum %s\n", track.fixes,
           track.valid ? "valid" : "INVALID");
    CHECK(track.valid && track.ordered);
    flightTimer_stop(false);
  }

  void shutDownWithWritesWaiting() {
    startFlight();
    hangWrites();
    runFor(3000);
    const String path = igcFlight.trackLogPath();
    std::thread card([] {
      std::this_thread::sleep_for(std::chrono::seconds(2));
      release();
    });
    power.shutdown();
    CHECK(power.serviceShutdown());
    card.join();
    CHECK(!flightTimer_isRunning() && log_releaseTrackFile(0));
    const Track track = readTrack(path);
    printf("Shut down with writes held for 2 s: checksum %s\n", track.valid ? "valid" : "INVALID");
    CHECK(track.valid && track.ordered && track.ended && track.dropped == 0);
  }
}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) return 2;
  validator = argv[1];
  std::filesystem::remove_all("sim/build-tests/track-writer");
  sim::Runtime::Options options;
  options.httpPort = 0;
  options.speed = 0;
  options.acceptWarning = true;
  options.exitOnFatalError = true;
  options.statePath = "sim/build-tests/track-writer/state";
  options.cardRoot = "sim/build-tests/track-writer/card";
  sim::runtime().configure(options);
  sim::runtime().boot();
  settings.loadDefaults();
  settings.log_autoStart = settings.log_autoStop = false;
  settings.log_saveTrack = true;
  settings.system_autoOff = 0;
  settings.system_showWarning = false;
  injector.setBus(&bus);
  lastSampleMs = lastFixMs = clockOriginMs = millis();
  fs::simSetWriteHook(onWrite);
  runFor(10000);

  fullQueue();
  failedWrites();
  failedStop();
  cardRemoved();
  stopWithWritesWaiting();
  stopWithStuckCard();
  handOverToUsb();
  shutDownWithWritesWaiting();
  puts("The track writer coped with every card fault");
  return 0;
}
