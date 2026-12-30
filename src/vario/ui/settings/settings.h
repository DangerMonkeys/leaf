#ifndef settings_h
#define settings_h

#include <Arduino.h>
#include <functional>

#include "comms/fanet_radio_types.h"
#include "ui/audio/dynamic_effects.h"
#include "ui/input/buttons.h"
#include "ui/settings/setting.h"

// Setting bounds and definitions
// Vario

// Lifty Air Thermal Sniffer
#define LIFTY_AIR_MAX -8  // 0.1 m/s - sinking less than this will trigger
// Climb settings
#define CLIMB_START_MAX 20  // cm/s when climb note begins

// System
// Display Contrast
#define CONTRAST_MAX 20
#define CONTRAST_MIN 1
// Volume (max for both vario and system volume settings)
#define VOLUME_MAX 3
// Time Zone Offsets from UTC
#define TIME_ZONE_MIN -720  // max minutes -UTC time zone
#define TIME_ZONE_MAX 840   // max minutes +UTC time zone

// Default Settings
// Default Vario Settings
#define DEF_SINK_ALARM -2.5f    // m/s sink
#define DEF_SINK_ALARM_UNITS 0  // 0 = m/s, 1 = fpm
#define DEF_VARIO_SENSE 3       // 3 = avg of 6 samples (6/20 of a second)
#define DEF_CLIMB_DISPLAY_AVERAGE 0
#define DEF_GLIDE_AVERAGE 10
#define DEF_CLIMB_START 5      // cm/s when climb note begins
#define DEF_VOLUME_VARIO 2     // 0=off, 1=low, 2=med, 3=high
#define DEF_QUIET_MODE 0       // 0 = off, 1 = on (ON means no beeping until flight recording)
#define DEF_VOLUME_SHORTCUT 0  // 0 = disabled, 1 = enabled
// 0 == linear pitch interpolation; 1 == major C-scale for climb, minor scale for descent
#define DEF_VARIO_TONES 0
// In units of 10 cm/s (a sink rate of only 30cm/s means the air itself is going up).  '0' is off.
// (lift air will apply from the lifty_air setting up to the climb_start value)
#define DEF_LIFTY_AIR -4  // default -0.4m/s sink will trigger lifty air

#define DEF_ALT_SETTING 1013.25  // altimeter setting (hPa)
#define DEF_ALT_SYNC_GPS 1  // lock altimeter to GPS alt (to avoid local pressure setting issues)

// Default GPS & Track Log Settings
#define DEF_DISTANCE_FLOWN 0  // 0 = xc distance, 1 = path distance
#define DEF_GPS_SETTING 1     // 0 = GPS off, 1 = GPS on, 2 = power save every N sec, etc
#define DEF_TRACK_SAVE 1      // save track log?
#define DEF_AUTO_START 1      // 1 = ENABLE, 0 = DISABLE
#define DEF_AUTO_STOP 1       // 1 = ENABLE, 0 = DISABLE

// Default System Settings

// Time Zone offset in minutes. UTC -8 (PST) would therefore be -8*60, or 480
// This allows us to cover all time zones, including the :30 minute and :15 minute ones
#define DEF_TIME_ZONE -420    // -420 min = UTC -7 hrs (PDT)
#define DEF_VOLUME_SYSTEM 2   // 0=off, 1=low, 2=med, 3=high
#define DEF_AUTO_OFF 15       // 0 = DISABLE, or 1, 5, 10, 15, 30, 45, 60 minutes
#define AUTO_OFF_MAX 60       // max auto-off time in minutes (1 hour)
#define DEF_WIFI_ON 0         // default wifi off
#define DEF_BLUETOOTH_ON 0    // default bluetooth off
#define DEF_SHOW_WARNING 1    // default show warning on startup
#define DEF_PRODUCTIONTEST 0  // default that we have not yet run the production self test
#define DEF_COMMISSIONING_PENDING 1
#define DEF_COMMISSIONING_COMPLETE 0

// Developer Settings
#define DEF_DEV_MODE 0                // default hide developer-mode features
#define DEF_DEV_UDP_INJECTION 0       // explicitly opt in to replayed sensor input
#define DEF_DEV_START_LOG_AT_BOOT 0   // default do not start log at boot
#define DEF_DEV_START_DISCONNECTED 0  // default do not disconnect hardware at boot
#define DEF_DEV_FANET_FWD 0           //  DO rebroadcast Fanet packets (turn off for range testing)
#define DEF_DEV_LOG_FANET 0           // Record neighbor observations while the flight timer runs
#define DEF_DIAG_SYSTEM_EVENTS 0
#define DEF_DIAG_NETWORK_EVENTS 0
#define DEF_DIAG_WEB_REQUESTS 0
#define DEF_DIAG_CPU_UTILIZATION 0
#define DEF_ECO_MODE 0  // default off to allow reprogramming easier

// Leaf Labs Settings
#define DEF_LABS_LEAF_LOG 0  // default hide experimental Leaf Log linking

// Boot Flags
// Boot-to-ON Flag (when resetting from system updates,
// reboot to "ON" even if not holding power button)
#define DEF_BOOT_TO_ON false;
#define DEF_ENTER_BOOTLOAD false;

// Display Settings
#define DEF_CONTRAST 7  // default contrast setting
// Primary Alt field on Nav page (Baro Alt, GPS Alt, Alt above waypoint, etc)
#define DEF_NAVPG_ALT_TYP 1
#define DEF_USERPG_ALT_TYP 1      // Primary Alt field on User page
#define DEF_USERPG_ALT2_TYP 1     // Secondary Alt field on User page
#define DEF_USERPG_USR1 0         // User field 1 on User page
#define DEF_USERPG_USR2 1         // User field 2 on User page
#define DEF_SHOW_DEBUG 0          // Enable debug page
#define DEF_SHOW_BASIC 1          // Enable basic page
#define DEF_SHOW_USER 1           // Enable user page
#define DEF_SHOW_THERMAL_CORE 0   // Enable thermal core page
#define DEF_SHOW_THERMAL_TRACK 0  // Enable thermal track page
#define DEF_SHOW_NAV 0            // Enable navigate page
#define DEF_STARTPAGE 3           // Start on User page

// Fanet settings
#define DEF_FANET_REGION 0  // OFF by default
// default FANET_ADDRESS is just an empty string; that's cleared in Settings.factoryResetVario()

// Default Unit Values
#define DEF_UNITS_climb 1     // 0 (m per second), 	1 (feet per minute)
#define DEF_UNITS_alt 1       // 0 (meters), 				1 (feet)
#define DEF_UNITS_temp 1      // 0 (celcius), 			1 (fahrenheit)
#define DEF_UNITS_speed 1     // 0 (kph), 				  1 (mph)
#define DEF_UNITS_heading 1   // 0 (342 deg), 		  1 (NNW)
#define DEF_UNITS_distance 1  // 0 (km, or m for <1km),	1 (miles, or ft for < 1000 feet)
#define DEF_UNITS_pressure 1  // 0 (hPa),         1 (inHg)
#define DEF_UNITS_hours 1     // 0 (24-hour time),  1 (12 hour time),

struct VarioAudioProfile {
  int32_t climbContinuous = CLIMB_CONTINUOUS;
  int32_t climbMax = CLIMB_MAX;
  uint16_t climbNoteStart = CLIMB_NOTE_START;
  uint16_t climbNoteMax = CLIMB_NOTE_MAX;
  uint16_t climbPlaySamplesMax = CLIMB_PLAY_SAMPLES_MAX;
  uint16_t climbRestSamplesMax = CLIMB_REST_SAMPLES_MAX;

  int32_t sinkContinuous = SINK_CONTINUOUS;
  int32_t sinkMax = SINK_MAX;
  uint16_t sinkNoteStart = SINK_NOTE_START;
  uint16_t sinkNoteMin = SINK_NOTE_MIN;
  uint16_t sinkPlaySamplesMin = SINK_PLAY_SAMPLES_MIN;
  uint16_t sinkRestSamplesMin = SINK_REST_SAMPLES_MIN;
};

enum class NavField : uint8_t {
  TimeToWaypoint,
  TimeToGoal,
  DistanceToWaypoint,
  DistanceToGoal,
  CurrentGlide,
  GlideToWaypoint,
  GlideToGoal,
  AltitudeAboveWaypoint,
  AltitudeAboveGoal,
  // These IDs are persisted in NVS; append new fields to preserve saved selections.
  TimeToCylinder,
  DistanceToCylinder,
  GlideToCylinder,
  AltitudeAboveCylinder,
  Count
};

constexpr NavField DEFAULT_NAV_FIELDS[4] = {NavField::TimeToWaypoint, NavField::DistanceToWaypoint,
                                            NavField::CurrentGlide, NavField::GlideToWaypoint};

class Settings {
 public:
  // Vario Settings
  float vario_sinkAlarm;
  bool vario_sinkAlarm_units;
  // Additional averaging applied only to the numerical climb display, in seconds.
  int8_t vario_climbDisplayAverage;
  // Common averaging window for the ground-speed and sink components of displayed glide ratio.
  int8_t glideAverageSeconds;
  int8_t vario_climbStart;
  int8_t vario_volume;
  bool volumeShortcut;
  int8_t shortcutVolumeLevel;
  bool vario_quietMode;
  bool vario_tones;
  int8_t vario_liftyAir;
  VarioAudioProfile varioAudio;
  float vario_altSetting;
  bool vario_altSyncToGPS;

  /* Vario Sensitivity
setting | samples | time avg
    1   |   20    | 20/20 second (1 second moving average)
    2   |   12    | 12/20 second
    3   |   6     |  6/20 second
    4   |   3     |  3/20 second
    5   |   1     |  1/20 second (single sample -- instant)
*/
  CharSetting<1, 3, 5> vario_sensitivity{"vSensitivity"};

  // GPS & Track Log Settings
  bool distanceFlownType;
  int8_t gpsMode;
  bool log_saveTrack;
  bool log_autoStart;
  bool log_autoStop;

  // System Settings
  int16_t system_timeZone;
  int8_t system_volume;
  bool system_ecoMode;
  uint8_t system_autoOff;
  bool system_wifiOn;
  bool system_bluetoothOn;
  bool system_showWarning;

  // Production Info
  String macAddress;
  bool productionTest;  // flag that we've run the initial selfTest during production assembly
  bool commissioningPending;
  bool commissioningComplete;

  // developer options
  bool dev_mode;
  bool dev_udpInjection = DEF_DEV_UDP_INJECTION;
  bool dev_startLogAtBoot;
  bool dev_startDisconnected;
  bool dev_fanetFwd;
  bool dev_logFanet = DEF_DEV_LOG_FANET;
  bool diag_systemEvents;
  bool diag_networkEvents;
  bool diag_webRequests;
  bool diag_cpuUtilization;

  // Leaf Labs options
  bool labs_leafLog;

  // Boot Flags
  bool boot_enterBootloader;
  bool boot_toOnState;
  bool boot_firstTime;  // flag for first-ever boot

  // Display Settings
  uint8_t disp_contrast;
  uint8_t disp_navPageAltType;
  NavField disp_navFields[4];
  uint8_t disp_userPageAltType;
  uint8_t disp_userPageAlt2Type;
  uint8_t disp_userPageUser1;
  uint8_t disp_userPageUser2;
  bool disp_showDebugPage;
  bool disp_showBasicPage;
  bool disp_showUserPage;
  bool disp_showThermalCorePage;
  bool autoSwitchToThermalCorePage;
  bool disp_showThermalTrackPage;
  bool disp_showNavPage;
  uint8_t startPage;

  // Fanet settings
  FanetRadioRegion fanet_region;
  String fanet_address;

  // Unit Values
  bool units_climb;
  bool units_alt;
  bool units_temp;
  bool units_speed;
  bool units_heading;
  bool units_distance;
  bool units_pressure;
  bool units_hours;

  // manage-settings functions
  bool init(void);  // returns true if first-ever boot
  void loadDefaults(void);
  void save(void);
  void retrieve(void);
  void setDeveloperMode(bool enabled);
  void setUdpInjectionEnabled(bool enabled);
  bool udpInjectionEnabled() const { return dev_mode && dev_udpInjection; }
  void reset(void);
  void factoryResetVario(void);
  void totallyEraseNVS(void);
  String getMacAddress(void);
  String getBluetoothName(void);
  void setProductionTestForceFormatSdCard(bool forceFormat);
  bool consumeProductionTestForceFormatSdCard(void);
  void beginCommissioning(void);
  void markCommissioningComplete(void);
  bool commissioningRepairAvailable(void) const;
  bool repairCommissioningState(void);
  bool diagnosticNetworkScanAllowed(void) const;

  // adjust-settings functions
  void adjustContrast(Button dir);
  void adjustSinkAlarm(Button dir);
  void adjustSinkAlarmUnits(bool units);
  void adjustVarioAverage(Button dir);
  void adjustClimbDisplayAverage(Button dir);
  void adjustGlideAverage(Button dir);
  void adjustClimbStart(Button dir);
  void adjustLiftyAir(Button dir);
  void adjustVolumeVario(Button dir);
  bool adjustShortcutVolume(Button dir);
  void resetShortcutVolume(void);
  void adjustVolumeSystem(Button dir);
  void adjustTimeZone(Button dir);
  void adjustAutoOff(Button dir);

  void adjustDisplayField_navPage_alt(Button dir);
  void adjustDisplayField_userPage_alt(Button dir);

  void toggleBoolNeutral(bool* boolSetting);
  void toggleBoolOnOff(bool* switchSetting);
};
extern Settings settings;

#endif
