#pragma once

#include <stdint.h>

#include "etl/string.h"
#include "etl/string_stream.h"

// Sentence formatting shared by the BLE serial output. Kept free of radio and sensor dependencies
// so that it can be tested on the host.
namespace nmea_format {

  /**
   * Adds the checksum and postfix characters to an NMEA string, replacing any existing checksum.
   * The string must start with the prefix character $. It is left unchanged when the capacity is
   * not enough.
   * @param nmea example '$PFEC,GPint,RMC05'
   * @return             '$PFEC,GPint,RMC05*2D\r\n'
   */
  inline void addChecksum(etl::istring& nmea) {
    const char hexChars[] = "0123456789ABCDEF";
    uint16_t chk = 0, i = 1;
    while (nmea[i] && nmea[i] != '*') {
      chk ^= nmea[i];
      i++;
    }

    if (i > (nmea.capacity() - 5)) {
      return;
    }
    nmea.resize(i);

    char checksumSuffix[] = {
        '*', hexChars[(chk >> 4) & 0x0F], hexChars[chk & 0x0F], '\r', '\n',
    };

    nmea.append(checksumSuffix, 5);
  }

  /**
   * Writes a complete $LK8EX1 sentence, including the checksum.
   * @param altitudeM pressure altitude relative to 1013.25 hPa. This is negative whenever the
   *                  pressure is above 1013.25 hPa, which is common near sea level.
   * @param temperature degrees Celsius as text, or "99" when unavailable
   */
  inline void formatLk8ex1(etl::istring& nmea, int32_t pressurePa, float altitudeM,
                           int32_t climbRateCms, const char* temperature, int batteryPercent) {
    etl::string_stream stream(nmea);
    // The comma before the checksum is required for compatibility with some clients.
    stream << "$LK8EX1," << pressurePa << "," << static_cast<int32_t>(altitudeM) << ","
           << climbRateCms << "," << temperature << "," << (1000 + batteryPercent) << ",";
    addChecksum(nmea);
  }

}  // namespace nmea_format
