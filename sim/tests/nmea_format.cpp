#include "comms/nmea_format.h"

#include <stdio.h>
#include <stdlib.h>

#include <string>

namespace {
  void check(bool passed, const char* what, const std::string& actual) {
    if (passed) return;
    fprintf(stderr, "FAILED: %s: %s\n", what, actual.c_str());
    exit(1);
  }

  // Same capacity as NMEAString.
  std::string sentence(int32_t pressurePa, float altitudeM, int32_t climbCms = 0) {
    etl::string<85> nmea;
    nmea_format::formatLk8ex1(nmea, pressurePa, altitudeM, climbCms, "21.5", 87);
    return nmea.c_str();
  }

  // Independent of the firmware's checksum code.
  void checkChecksum(const std::string& text) {
    const size_t star = text.find('*');
    check(star != std::string::npos && star + 5 == text.size(), "checksum position", text);
    unsigned expected = 0;
    for (size_t i = 1; i < star; ++i) expected ^= static_cast<unsigned char>(text[i]);
    char suffix[8];
    snprintf(suffix, sizeof(suffix), "*%02X\r\n", expected);
    check(text.substr(star) == suffix, "checksum value", text);
  }

  void checkAltitude(int32_t pressurePa, float altitudeM, const char* expected) {
    const std::string text = sentence(pressurePa, altitudeM);
    const std::string body =
        "$LK8EX1," + std::to_string(pressurePa) + "," + expected + ",0,21.5,1087,*";
    check(text.compare(0, body.size(), body) == 0, expected, text);
    checkChecksum(text);
  }
}  // namespace

int main() {
  // Pressure above 1013.25 hPa gives a negative pressure altitude.
  checkAltitude(103000, -138.5f, "-138");
  checkAltitude(101337, -1.0f, "-1");
  checkAltitude(101325, 0.0f, "0");
  checkAltitude(101313, 1.0f, "1");
  checkAltitude(89875, 1000.4f, "1000");
  checkAltitude(35650, 8000.0f, "8000");

  const std::string sinking = sentence(103000, -138.5f, -250);
  check(sinking.find(",-138,-250,") != std::string::npos, "negative climb rate", sinking);
  checkChecksum(sinking);

  // Known sentence, and replacement of an existing checksum.
  etl::string<85> known = "$PFEC,GPint,RMC05";
  nmea_format::addChecksum(known);
  check(known == "$PFEC,GPint,RMC05*2D\r\n", "known checksum", known.c_str());
  known = "$PFEC,GPint,RMC05*00\r\n";
  nmea_format::addChecksum(known);
  check(known == "$PFEC,GPint,RMC05*2D\r\n", "replaced checksum", known.c_str());

  puts("LK8EX1 altitude sign and NMEA checksum checks passed");
}
