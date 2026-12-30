#include "ui/settings/settings.h"

#include "esp_mac.h"

#include <Preferences.h>
#include <esp_wifi.h>
#include <nvs_flash.h>

#include "comms/leaf_log_credentials.h"
#include "comms/wifi_coordinator.h"
#include "diagnostics/heap_monitor.h"
#include "instruments/baro.h"
#include "instruments/gps.h"
#include "logging/buslog.h"
#include "logging/log.h"
#include "ui/audio/sound_effects.h"
#include "ui/audio/speaker.h"
#include "ui/display/display.h"

#define RW_MODE false
#define RO_MODE true

namespace {
  constexpr float SINK_ALARM_OPTIONS[][11] = {
      {0, -1.2, -1.4, -1.6, -1.8, -2.0, -2.5, -3.0, -4.0, -5.0, -6.0},   // m/s
      {0, -240, -280, -320, -360, -400, -500, -600, -800, -1000, -1200}  // fpm
  };

  bool validVarioAudioProfile(const VarioAudioProfile& profile) {
    const bool climbValid =
        profile.climbContinuous >= 100 && profile.climbContinuous < profile.climbMax &&
        profile.climbMax <= 2000 && profile.climbNoteStart >= 100 &&
        profile.climbNoteStart < profile.climbNoteMax && profile.climbNoteMax <= 5000 &&
        profile.climbPlaySamplesMax >= 1 && profile.climbPlaySamplesMax <= 50 &&
        profile.climbRestSamplesMax >= 1 && profile.climbRestSamplesMax <= 100;
    const bool sinkValid = profile.sinkMax >= -2000 && profile.sinkMax < profile.sinkContinuous &&
                           profile.sinkContinuous <= -700 && profile.sinkNoteStart >= 100 &&
                           profile.sinkNoteStart <= 2000 && profile.sinkNoteMin >= 30 &&
                           profile.sinkNoteMin < profile.sinkNoteStart &&
                           profile.sinkPlaySamplesMin >= 1 && profile.sinkPlaySamplesMin <= 50 &&
                           profile.sinkRestSamplesMin >= 1 && profile.sinkRestSamplesMin <= 100;
    return climbValid && sinkValid;
  }
}  // namespace

Settings settings;

Preferences leafPrefs;

namespace {
  constexpr auto FACTORY_FLAGS_NAMESPACE = "factoryFlags";
  constexpr auto FORCE_FORMAT_SD_CARD_KEY = "FORCE_FMT_SD";

  bool hasFactoryAssignedLeafFanetAddress(const String& address) {
    if (address.length() != 6) return false;

    uint32_t value = 0;
    for (size_t i = 0; i < address.length(); i++) {
      const char character = address[i];
      uint8_t nibble = 0;
      if (character >= '0' && character <= '9') {
        nibble = character - '0';
      } else if (character >= 'A' && character <= 'F') {
        nibble = character - 'A' + 10;
      } else if (character >= 'a' && character <= 'f') {
        nibble = character - 'a' + 10;
      } else {
        return false;
      }
      value = (value << 4) | nibble;
    }

    return value >= 0x0C0001 && value <= 0x0CFFFF;
  }
}  // namespace

bool Settings::init() {
  vario_sensitivity.onChange([](const int8_t& newValue) {
    size_t nSamples = 3;
    if (newValue == 1) {
      nSamples = 20;
    } else if (newValue == 2) {
      nSamples = 12;
    } else if (newValue == 3) {
      nSamples = 6;
    } else if (newValue == 4) {
      nSamples = 3;
    } else if (newValue == 5) {
      nSamples = 1;
    }
    baro.setFilterSamples(nSamples);
  });
  loadDefaults();  // load defaults regardless, but we'll overwrite
                   // these with saved user settings (if available)

  // Check if settings have been saved before (or not), then save defaults (or grab saved settings)
  leafPrefs.begin("varioPrefs", RO_MODE);  // open (or create if needed) the varioPrefs namespace
                                           // for user settings/preferences
  bool newBootupVario = !leafPrefs.isKey(
      "nvsInitVario");  // check if we've ever initialized the non volatile storage (nvs), or if
                        // this is a new device boot up for the first time
  leafPrefs.end();

  if (newBootupVario) {
    // handle one-time first boot tasks
    macAddress = getMacAddress();  // capture the device MAC address for use as a unique device ID
    productionTest = DEF_PRODUCTIONTEST;  // flag that the production test has yet been run
    commissioningPending = DEF_COMMISSIONING_PENDING;
    commissioningComplete = DEF_COMMISSIONING_COMPLETE;
    save();  // save defaults to NVS0

    // save flag to indicate we have previously initialized NVS storage and have saved
    // settings available
    leafPrefs.begin("varioPrefs", RW_MODE);
    leafPrefs.putBool("nvsInitVario", true);
    leafPrefs.end();

    boot_firstTime = true;
  } else {
    retrieve();
    boot_firstTime = false;
  }
  baro.setClimbDisplayAverageSeconds(vario_climbDisplayAverage);
  gps.setGlideAverageSeconds(glideAverageSeconds);
  return boot_firstTime;
}

String Settings::getMacAddress() {
  uint8_t mac[6];
  esp_read_mac(mac, ESP_MAC_WIFI_STA);
  char macStr[18];
  snprintf(macStr, sizeof(macStr), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3],
           mac[4], mac[5]);
  return String(macStr);
}

String Settings::getBluetoothName() {
  String mac = getMacAddress();
  mac.replace(":", "");
  return String("Leaf") + mac.substring(mac.length() - 4);
}

void Settings::setProductionTestForceFormatSdCard(bool forceFormat) {
  leafPrefs.begin(FACTORY_FLAGS_NAMESPACE, RW_MODE);
  leafPrefs.putBool(FORCE_FORMAT_SD_CARD_KEY, forceFormat);
  leafPrefs.end();
}

bool Settings::consumeProductionTestForceFormatSdCard() {
  leafPrefs.begin(FACTORY_FLAGS_NAMESPACE, RW_MODE);
  bool forceFormat = leafPrefs.getBool(FORCE_FORMAT_SD_CARD_KEY, false);
  leafPrefs.remove(FORCE_FORMAT_SD_CARD_KEY);
  leafPrefs.end();
  return forceFormat;
}

void Settings::beginCommissioning() {
  commissioningPending = true;
  commissioningComplete = false;
  save();
}

void Settings::markCommissioningComplete() {
  commissioningPending = false;
  commissioningComplete = true;
  save();
}

bool Settings::commissioningRepairAvailable() const {
  const bool badCommissioningState =
      !productionTest && commissioningPending && !commissioningComplete;
  return badCommissioningState && (hasFactoryAssignedLeafFanetAddress(fanet_address) || dev_mode);
}

bool Settings::repairCommissioningState() {
  // Treat a repeated request after a lost response as a successful no-op.
  if (productionTest && !commissioningPending && commissioningComplete &&
      (hasFactoryAssignedLeafFanetAddress(fanet_address) || dev_mode)) {
    return true;
  }
  if (!commissioningRepairAvailable()) return false;

  productionTest = true;
  commissioningPending = false;
  commissioningComplete = true;
  save();
  Serial.printf("Device maintenance: repaired commissioning state for FANET %s\n",
                fanet_address.c_str());
  return true;
}

bool Settings::diagnosticNetworkScanAllowed() const {
  if (commissioningComplete) return false;
  return commissioningPending || !productionTest || boot_firstTime;
}

// Reset Leaf user settings and info to defaults
void Settings::reset() {
  // Factory identity and commissioning state are intentionally not part of the user settings
  // reset. loadDefaults() leaves those fields unchanged.
  loadDefaults();
  leaf_wifi::clearSavedNetworkCredentials();
  leaf_log_credentials::clear();
  save();
}

// Not currently used; we probably should never have to call this
void Settings::totallyEraseNVS() {
  nvs_flash_erase();  // erase the NVS partition and...
  nvs_flash_init();   // initialize the NVS partition.
}

// Wipe user settings as well as factory supplied info like Fanet Address and production test flag
void Settings::factoryResetVario() {
  // reset user settings
  reset();

  // clear additional settings/flags that aren't user settings
  productionTest = DEF_PRODUCTIONTEST;  // erase any record of a production test
  commissioningPending = true;
  commissioningComplete = false;
  macAddress.clear();     // clear the MAC address string
  fanet_address.clear();  // clear the FANET address string
  save();                 // store these updated values

  // and finally clear the varioPrefs key to ensure Leaf boots as a new device
  leafPrefs.begin("varioPrefs", RW_MODE);
  leafPrefs.remove("nvsInitVario");
  leafPrefs.end();
}

void Settings::loadDefaults() {
  // Vario Settings
  vario_sinkAlarm = DEF_SINK_ALARM;
  vario_sinkAlarm_units = DEF_SINK_ALARM_UNITS;
  vario_sensitivity.loadDefault();
  vario_climbDisplayAverage = DEF_CLIMB_DISPLAY_AVERAGE;
  glideAverageSeconds = DEF_GLIDE_AVERAGE;
  vario_climbStart = DEF_CLIMB_START;
  vario_volume = DEF_VOLUME_VARIO;
  volumeShortcut = DEF_VOLUME_SHORTCUT;
  resetShortcutVolume();
  vario_quietMode = DEF_QUIET_MODE;
  vario_tones = DEF_VARIO_TONES;
  vario_liftyAir = DEF_LIFTY_AIR;
  varioAudio = VarioAudioProfile{};
  vario_altSetting = DEF_ALT_SETTING;
  vario_altSyncToGPS = DEF_ALT_SYNC_GPS;

  // GPS & Track Log Settings
  distanceFlownType = DEF_DISTANCE_FLOWN;
  gpsMode = DEF_GPS_SETTING;
  log_saveTrack = DEF_TRACK_SAVE;
  log_autoStart = DEF_AUTO_START;
  log_autoStop = DEF_AUTO_STOP;

  // System Settings
  system_timeZone = DEF_TIME_ZONE;
  system_volume = DEF_VOLUME_SYSTEM;
  speaker.setVolume(Speaker::SoundChannel::FX, (SpeakerVolume)system_volume);
  system_ecoMode = DEF_ECO_MODE;
  system_autoOff = DEF_AUTO_OFF;
  system_wifiOn = DEF_WIFI_ON;
  system_bluetoothOn = DEF_BLUETOOTH_ON;
  system_showWarning = DEF_SHOW_WARNING;

  // Developer Options
  dev_mode = DEF_DEV_MODE;
  dev_udpInjection = DEF_DEV_UDP_INJECTION;
  dev_startLogAtBoot = DEF_DEV_START_LOG_AT_BOOT;
  dev_startDisconnected = DEF_DEV_START_DISCONNECTED;
  dev_fanetFwd = DEF_DEV_FANET_FWD;
  dev_logFanet = DEF_DEV_LOG_FANET;
  diag_systemEvents = DEF_DIAG_SYSTEM_EVENTS;
  diag_networkEvents = DEF_DIAG_NETWORK_EVENTS;
  diag_webRequests = DEF_DIAG_WEB_REQUESTS;
  diag_cpuUtilization = DEF_DIAG_CPU_UTILIZATION;

  // Leaf Labs
  labs_leafLog = DEF_LABS_LEAF_LOG;

  // Boot Flags
  boot_enterBootloader = DEF_ENTER_BOOTLOAD;
  boot_toOnState = DEF_BOOT_TO_ON;

  // Display Settings
  disp_contrast = DEF_CONTRAST;
  disp_navPageAltType = DEF_NAVPG_ALT_TYP;
  for (uint8_t i = 0; i < 4; ++i) disp_navFields[i] = DEFAULT_NAV_FIELDS[i];
  autoSwitchToThermalCorePage = false;
  disp_userPageAltType = DEF_USERPG_ALT_TYP;
  disp_userPageAlt2Type = DEF_USERPG_ALT2_TYP;
  disp_userPageUser1 = DEF_USERPG_USR1;
  disp_userPageUser2 = DEF_USERPG_USR2;
  disp_showDebugPage = DEF_SHOW_DEBUG;
  disp_showBasicPage = DEF_SHOW_BASIC;
  disp_showUserPage = DEF_SHOW_USER;
  disp_showThermalCorePage = DEF_SHOW_THERMAL_CORE;
  disp_showThermalTrackPage = DEF_SHOW_THERMAL_TRACK;
  disp_showNavPage = DEF_SHOW_NAV;
  startPage = DEF_STARTPAGE;

  // Unit Values
  units_climb = DEF_UNITS_climb;
  units_alt = DEF_UNITS_alt;
  units_temp = DEF_UNITS_temp;
  units_speed = DEF_UNITS_speed;
  units_heading = DEF_UNITS_heading;
  units_distance = DEF_UNITS_distance;
  units_pressure = DEF_UNITS_pressure;
  units_hours = DEF_UNITS_hours;
}

void Settings::retrieve() {
  leafPrefs.begin("varioPrefs", RO_MODE);

  // Vario Settings
  vario_sinkAlarm = leafPrefs.getFloat("SINK_ALARM_VAL", DEF_SINK_ALARM);
  vario_sinkAlarm_units = leafPrefs.getBool("SINK_ALARM_UNIT", DEF_SINK_ALARM_UNITS);
  vario_sensitivity.readFrom(leafPrefs);
  vario_climbDisplayAverage = leafPrefs.getChar("climbDispAvg", DEF_CLIMB_DISPLAY_AVERAGE);
  if (vario_climbDisplayAverage < 0 ||
      vario_climbDisplayAverage > CLIMB_DISPLAY_AVERAGE_MAX_SECONDS)
    vario_climbDisplayAverage = DEF_CLIMB_DISPLAY_AVERAGE;
  glideAverageSeconds = leafPrefs.getChar("glideAvgSec", DEF_GLIDE_AVERAGE);
  if (glideAverageSeconds < 0 || glideAverageSeconds > 20) glideAverageSeconds = DEF_GLIDE_AVERAGE;
  glideAverageSeconds -= glideAverageSeconds % 2;
  vario_climbStart = leafPrefs.getChar("CLIMB_START");
  vario_volume = leafPrefs.getChar("VOLUME_VARIO");
  volumeShortcut = leafPrefs.getBool("VOL_SHORTCUT", DEF_VOLUME_SHORTCUT);
  resetShortcutVolume();
  vario_quietMode = leafPrefs.getBool("QUIET_MODE");
  vario_tones = leafPrefs.getBool("VARIO_TONES");
  vario_liftyAir = leafPrefs.getChar("LIFTY_AIR");
  varioAudio.climbContinuous = leafPrefs.getInt("clMax", CLIMB_CONTINUOUS);
  varioAudio.climbMax = leafPrefs.getInt("clRateCap", CLIMB_MAX);
  varioAudio.climbNoteStart = leafPrefs.getUShort("clHzStart", CLIMB_NOTE_START);
  varioAudio.climbNoteMax = leafPrefs.getUShort("clHzCap", CLIMB_NOTE_MAX);
  varioAudio.climbPlaySamplesMax = leafPrefs.getUShort("clOnStart", CLIMB_PLAY_SAMPLES_MAX);
  varioAudio.climbRestSamplesMax = leafPrefs.getUShort("clOffStart", CLIMB_REST_SAMPLES_MAX);
  varioAudio.sinkContinuous = leafPrefs.getInt("skMax", SINK_CONTINUOUS);
  varioAudio.sinkMax = leafPrefs.getInt("skRateFloor", SINK_MAX);
  varioAudio.sinkNoteStart = leafPrefs.getUShort("skHzStart", SINK_NOTE_START);
  varioAudio.sinkNoteMin = leafPrefs.getUShort("skHzFloor", SINK_NOTE_MIN);
  varioAudio.sinkPlaySamplesMin = leafPrefs.getUShort("skOnStart", SINK_PLAY_SAMPLES_MIN);
  varioAudio.sinkRestSamplesMin = leafPrefs.getUShort("skOffStart", SINK_REST_SAMPLES_MIN);
  if (!validVarioAudioProfile(varioAudio)) varioAudio = VarioAudioProfile{};
  vario_altSetting = leafPrefs.getFloat("ALT_SETTING");
  // Older firmware saved this in inHg (28 to 32)
  if (vario_altSetting < 100) vario_altSetting *= HPA_PER_INHG;
  vario_altSyncToGPS = leafPrefs.getBool("ALT_SYNC_GPS");

  // GPS & Track Log Settings
  distanceFlownType = leafPrefs.getBool("DISTANCE_FLOWN");
  gpsMode = leafPrefs.getChar("GPS_SETTING");
  log_saveTrack = leafPrefs.getBool("TRACK_SAVE");
  log_autoStart = leafPrefs.getBool("AUTO_START");
  log_autoStop = leafPrefs.getBool("AUTO_STOP");

  // System Settings
  system_timeZone = leafPrefs.getShort("TIME_ZONE");
  system_volume = leafPrefs.getChar("VOLUME_SYSTEM");
  speaker.setVolume(Speaker::SoundChannel::FX, (SpeakerVolume)system_volume);
  system_ecoMode = leafPrefs.getBool("ECO_MODE");
  system_autoOff = leafPrefs.getChar("AUTO_OFF");
  system_wifiOn = leafPrefs.getBool("WIFI_ON");
  system_bluetoothOn = leafPrefs.getBool("BLUETOOTH_ON");
  system_showWarning = leafPrefs.getBool("SHOW_WARNING");
  macAddress = leafPrefs.getString("MAC_ADDRESS", getMacAddress());
  productionTest = leafPrefs.getBool("PRODUCTION_TEST", DEF_PRODUCTIONTEST);
  commissioningComplete = leafPrefs.getBool("COMM_COMPLETE", productionTest);
  commissioningPending =
      leafPrefs.getBool("COMM_PENDING", !commissioningComplete && !productionTest);

  // Developer Options
  dev_mode = leafPrefs.getBool("DEV_MODE", leafPrefs.getBool("DEVELOPER_MENU", DEF_DEV_MODE));
  dev_udpInjection = dev_mode && leafPrefs.getBool("DEV_UDP_INJECT", DEF_DEV_UDP_INJECTION);
  dev_startLogAtBoot = leafPrefs.getBool("DEV_STARTLOG");
  dev_startDisconnected = leafPrefs.getBool("DEV_STARTDISCON");
  dev_fanetFwd = leafPrefs.getBool("DEV_FANET_FWD", DEF_DEV_FANET_FWD);
  dev_logFanet = leafPrefs.getBool("DEV_LOG_FANET", DEF_DEV_LOG_FANET);
  diag_systemEvents = leafPrefs.getBool("DIAG_SYSTEM", DEF_DIAG_SYSTEM_EVENTS);
  diag_networkEvents = leafPrefs.getBool("DIAG_NETWORK", DEF_DIAG_NETWORK_EVENTS);
  diag_webRequests = leafPrefs.getBool("DIAG_WEB_REQ", DEF_DIAG_WEB_REQUESTS);
  diag_cpuUtilization = leafPrefs.getBool("DIAG_CPU_UTIL", DEF_DIAG_CPU_UTILIZATION);

  // Leaf Labs
  labs_leafLog = leafPrefs.getBool("LAB_LEAF_LOG", DEF_LABS_LEAF_LOG);

  // Boot Flags
  boot_enterBootloader = leafPrefs.getBool("ENTER_BOOTLOAD");
  boot_toOnState = leafPrefs.getBool("BOOT_TO_ON");
  boot_firstTime = leafPrefs.getBool("FIRST_BOOT", false);

  // Display Settings
  disp_contrast = leafPrefs.getUChar("CONTRAST");
  if (disp_contrast < CONTRAST_MIN || disp_contrast > CONTRAST_MAX) disp_contrast = DEF_CONTRAST;
  disp_navPageAltType = leafPrefs.getUChar("NAVPG_ALT_TYP");
  // Retain the legacy storage keys so Basic/User page preferences survive the code rename.
  disp_userPageAltType = leafPrefs.getUChar("THMPG_ALT_TYP");
  disp_userPageAlt2Type = leafPrefs.getUChar("THMPG_ALT2_TYP");
  const char* navKeys[] = {"NAVPG_USR1", "NAVPG_USR2", "NAVPG_USR3", "NAVPG_USR4"};
  for (uint8_t i = 0; i < 4; ++i) {
    const uint8_t value =
        leafPrefs.getUChar(navKeys[i], static_cast<uint8_t>(DEFAULT_NAV_FIELDS[i]));
    disp_navFields[i] = value < static_cast<uint8_t>(NavField::Count) ? static_cast<NavField>(value)
                                                                      : DEFAULT_NAV_FIELDS[i];
  }
  disp_userPageUser1 = leafPrefs.getUChar("THMPG_USR1");
  disp_userPageUser2 = leafPrefs.getUChar("THMPG_USR2");
  disp_showDebugPage = leafPrefs.getBool("SHOW_DEBUG");
  disp_showBasicPage =
      leafPrefs.getBool("SHOW_BASIC", leafPrefs.getBool("SHOW_SIMPLE", DEF_SHOW_BASIC));
  disp_showUserPage = leafPrefs.getBool("SHOW_USER", leafPrefs.getBool("SHOW_THRM", DEF_SHOW_USER));
  const bool thermalDisplayMigrated = leafPrefs.getBool("THERM_DISPLAY", false);
  disp_showThermalCorePage =
      leafPrefs.getBool("SHOW_THERM_CORE", thermalDisplayMigrated ? DEF_SHOW_THERMAL_CORE : true);
  disp_showThermalTrackPage = leafPrefs.getBool(
      "SHOW_THERM_TRK", leafPrefs.getBool("SHOW_THERM_NAV", DEF_SHOW_THERMAL_TRACK));
  // Preserve the effective visibility of the former Labs/display toggle pair on upgrade.
  if (!thermalDisplayMigrated) {
    disp_showThermalCorePage =
        leafPrefs.getBool("LAB_THERM_CORE", false) && disp_showThermalCorePage;
    disp_showThermalTrackPage =
        leafPrefs.getBool("LAB_THERM_TRACK", false) && disp_showThermalTrackPage;
  }
  autoSwitchToThermalCorePage =
      disp_showThermalCorePage && leafPrefs.getBool("AUTO_THERM_CORE", false);
  disp_showNavPage = leafPrefs.getBool("SHOW_NAV");
  startPage = leafPrefs.getUChar("START_PAGE", DEF_STARTPAGE);
  if (startPage > (uint8_t)MainPage::Navigate) startPage = DEF_STARTPAGE;

  // Fanet settings
  fanet_region = (FanetRadioRegion)leafPrefs.getUInt("FANET_REGION");
  fanet_address = leafPrefs.getString("FANET_ADDRESS");

  // Unit Values
  units_climb = leafPrefs.getBool("UNITS_climb");
  units_alt = leafPrefs.getBool("UNITS_alt");
  units_temp = leafPrefs.getBool("UNITS_temp");
  units_speed = leafPrefs.getBool("UNITS_speed");
  units_heading = leafPrefs.getBool("UNITS_heading");
  units_distance = leafPrefs.getBool("UNITS_distance");
  // Not present in settings saved by older firmware
  units_pressure = leafPrefs.getBool("UNITS_pressure", DEF_UNITS_pressure);
  units_hours = leafPrefs.getBool("UNITS_hours");

  leafPrefs.end();
}

void Settings::save() {
  // Save settings before shutdown (or other times as needed)
  if (!dev_mode) dev_udpInjection = false;
  heap_monitor::setHistoryEnabled(dev_mode && diag_systemEvents);

  leafPrefs.begin("varioPrefs", RW_MODE);

  // Vario Settings
  leafPrefs.putFloat("SINK_ALARM_VAL", vario_sinkAlarm);
  leafPrefs.putBool("SINK_ALARM_UNIT", vario_sinkAlarm_units);
  vario_sensitivity.putInto(leafPrefs);
  leafPrefs.putChar("climbDispAvg", vario_climbDisplayAverage);
  leafPrefs.putChar("glideAvgSec", glideAverageSeconds);
  leafPrefs.putChar("CLIMB_START", vario_climbStart);
  leafPrefs.putChar("VOLUME_VARIO", vario_volume);
  leafPrefs.putBool("VOL_SHORTCUT", volumeShortcut);
  leafPrefs.putBool("QUIET_MODE", vario_quietMode);
  leafPrefs.putBool("VARIO_TONES", vario_tones);
  leafPrefs.putChar("LIFTY_AIR", vario_liftyAir);
  leafPrefs.putInt("clMax", varioAudio.climbContinuous);
  leafPrefs.putInt("clRateCap", varioAudio.climbMax);
  leafPrefs.putUShort("clHzStart", varioAudio.climbNoteStart);
  leafPrefs.putUShort("clHzCap", varioAudio.climbNoteMax);
  leafPrefs.putUShort("clOnStart", varioAudio.climbPlaySamplesMax);
  leafPrefs.putUShort("clOffStart", varioAudio.climbRestSamplesMax);
  leafPrefs.putInt("skMax", varioAudio.sinkContinuous);
  leafPrefs.putInt("skRateFloor", varioAudio.sinkMax);
  leafPrefs.putUShort("skHzStart", varioAudio.sinkNoteStart);
  leafPrefs.putUShort("skHzFloor", varioAudio.sinkNoteMin);
  leafPrefs.putUShort("skOnStart", varioAudio.sinkPlaySamplesMin);
  leafPrefs.putUShort("skOffStart", varioAudio.sinkRestSamplesMin);
  leafPrefs.putFloat("ALT_SETTING", vario_altSetting);
  leafPrefs.putBool("ALT_SYNC_GPS", vario_altSyncToGPS);
  // GPS & Track Log Settings
  leafPrefs.putBool("DISTANCE_FLOWN", distanceFlownType);
  leafPrefs.putChar("GPS_SETTING", gpsMode);
  leafPrefs.putBool("TRACK_SAVE", log_saveTrack);
  leafPrefs.putBool("AUTO_START", log_autoStart);
  leafPrefs.putBool("AUTO_STOP", log_autoStop);
  // System Settings
  leafPrefs.putShort("TIME_ZONE", system_timeZone);
  leafPrefs.putChar("VOLUME_SYSTEM", system_volume);
  leafPrefs.putBool("ECO_MODE", system_ecoMode);
  leafPrefs.putChar("AUTO_OFF", system_autoOff);
  leafPrefs.putBool("WIFI_ON", system_wifiOn);
  leafPrefs.putBool("BLUETOOTH_ON", system_bluetoothOn);
  leafPrefs.putBool("SHOW_WARNING", system_showWarning);
  leafPrefs.putBool("PRODUCTION_TEST", productionTest);
  leafPrefs.putBool("COMM_PENDING", commissioningPending);
  leafPrefs.putBool("COMM_COMPLETE", commissioningComplete);
  leafPrefs.putString("MAC_ADDRESS", macAddress);
  // Developer Options
  leafPrefs.putBool("DEV_MODE", dev_mode);
  leafPrefs.putBool("DEV_UDP_INJECT", dev_udpInjection);
  leafPrefs.putBool("DEV_STARTLOG", dev_startLogAtBoot);
  leafPrefs.putBool("DEV_STARTDISCON", dev_startDisconnected);
  leafPrefs.putBool("DEV_FANET_FWD", dev_fanetFwd);
  leafPrefs.putBool("DEV_LOG_FANET", dev_logFanet);
  leafPrefs.putBool("DIAG_SYSTEM", diag_systemEvents);
  leafPrefs.putBool("DIAG_NETWORK", diag_networkEvents);
  leafPrefs.putBool("DIAG_WEB_REQ", diag_webRequests);
  leafPrefs.putBool("DIAG_CPU_UTIL", diag_cpuUtilization);
  // Leaf Labs
  leafPrefs.putBool("LAB_LEAF_LOG", labs_leafLog);
  // Boot Flags
  leafPrefs.putBool("ENTER_BOOTLOAD", boot_enterBootloader);
  leafPrefs.putBool("BOOT_TO_ON", boot_toOnState);
  leafPrefs.putBool("FIRST_BOOT", boot_firstTime);
  // Display Settings
  leafPrefs.putUChar("CONTRAST", disp_contrast);
  leafPrefs.putUChar("NAVPG_ALT_TYP", disp_navPageAltType);
  leafPrefs.putUChar("THMPG_ALT_TYP", disp_userPageAltType);
  leafPrefs.putUChar("THMPG_ALT2_TYP", disp_userPageAlt2Type);
  const char* navKeys[] = {"NAVPG_USR1", "NAVPG_USR2", "NAVPG_USR3", "NAVPG_USR4"};
  for (uint8_t i = 0; i < 4; ++i)
    leafPrefs.putUChar(navKeys[i], static_cast<uint8_t>(disp_navFields[i]));
  if (!disp_showThermalCorePage) autoSwitchToThermalCorePage = false;
  leafPrefs.putBool("AUTO_THERM_CORE", autoSwitchToThermalCorePage);
  leafPrefs.putBool("THERM_DISPLAY", true);
  leafPrefs.putUChar("THMPG_USR1", disp_userPageUser1);
  leafPrefs.putUChar("THMPG_USR2", disp_userPageUser2);
  leafPrefs.putBool("SHOW_DEBUG", disp_showDebugPage);
  leafPrefs.putBool("SHOW_BASIC", disp_showBasicPage);
  leafPrefs.putBool("SHOW_USER", disp_showUserPage);
  leafPrefs.putBool("SHOW_THERM_CORE", disp_showThermalCorePage);
  leafPrefs.putBool("SHOW_THERM_TRK", disp_showThermalTrackPage);
  leafPrefs.putBool("SHOW_NAV", disp_showNavPage);
  leafPrefs.putUChar("START_PAGE", startPage);
  // Fanet Settings
  leafPrefs.putUInt("FANET_REGION", (uint32_t)fanet_region);
  leafPrefs.putString("FANET_ADDRESS", fanet_address);
  // Unit Values
  leafPrefs.putBool("UNITS_climb", units_climb);
  leafPrefs.putBool("UNITS_alt", units_alt);
  leafPrefs.putBool("UNITS_temp", units_temp);
  leafPrefs.putBool("UNITS_speed", units_speed);
  leafPrefs.putBool("UNITS_heading", units_heading);
  leafPrefs.putBool("UNITS_distance", units_distance);
  leafPrefs.putBool("UNITS_pressure", units_pressure);
  leafPrefs.putBool("UNITS_hours", units_hours);

  leafPrefs.end();
}

/////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
/////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Adjust individual settings

// Contrast Adjustment
void Settings::adjustContrast(Button dir) {
  sound_t sound = fx::neutral;
  if (dir == Button::RIGHT)
    sound = fx::increase;
  else if (dir == Button::LEFT)
    sound = fx::decrease;
  else if (dir == Button::CENTER) {  // reset to default
    speaker.playSound(fx::confirm);
    disp_contrast = DEF_CONTRAST;
    display.setContrast(disp_contrast);
    return;
  }

  disp_contrast += dir == Button::RIGHT ? 1 : -1;

  if (disp_contrast > CONTRAST_MAX) {
    disp_contrast = CONTRAST_MAX;
    sound = fx::doubleClick;
  } else if (disp_contrast < CONTRAST_MIN) {
    disp_contrast = CONTRAST_MIN;
    sound = fx::doubleClick;
  }
  display.setContrast(disp_contrast);
  speaker.playSound(sound);
}

void Settings::adjustSinkAlarm(Button dir) {
  uint8_t opt = vario_sinkAlarm_units ? 1 : 0;  // determine m/s or fpm options
  sound_t sound = fx::neutral;

  // get the size of the sinkAlarm options list
  size_t n = sizeof(SINK_ALARM_OPTIONS[opt]) /
             sizeof(SINK_ALARM_OPTIONS[opt][0]);  // get size of options list

  // then find index of the best-matching setting in the valid options array
  uint8_t index = 0;
  float min_err = 1e9f;
  for (uint8_t i = 0; i < n; i++) {
    float err = abs(vario_sinkAlarm - SINK_ALARM_OPTIONS[opt][i]);
    if (err < min_err) {
      index = i;
      min_err = err;
    }
  }

  // then increase or decrease index based on button direction
  if (dir == Button::RIGHT) {
    sound = fx::increase;
    if (++index >= n) {
      index = 0;
      sound = fx::cancel;
    }
  } else {
    sound = fx::decrease;
    if (index == 0) {
      index = n - 1;
    } else if (--index == 0) {
      sound = fx::cancel;
    }
  }

  // now set the new sink alarm value
  vario_sinkAlarm = SINK_ALARM_OPTIONS[opt][index];

  speaker.playSound(sound);
  // TODO: really needed? speaker_updateClimbToneParameters();	// call to adjust sinkRateSpread
  // according to new  vario_sinkAlarm value
}

void Settings::adjustSinkAlarmUnits(bool units) {
  if (units == vario_sinkAlarm_units)
    return;  // no change
  else {
    uint8_t opt = vario_sinkAlarm_units ? 1 : 0;  // determine m/s or fpm options

    // get the size of the sinkAlarm options list
    size_t n = sizeof(SINK_ALARM_OPTIONS[opt]) /
               sizeof(SINK_ALARM_OPTIONS[opt][0]);  // get size of options list

    // then find index of the best-matching setting in the valid options array
    uint8_t index = 0;
    float min_err = 1e9f;
    for (uint8_t i = 0; i < n; i++) {
      float err = abs(vario_sinkAlarm - SINK_ALARM_OPTIONS[opt][i]);
      if (err < min_err) {
        index = i;
        min_err = err;
      }
    }
    // then switch units
    if (units) {  // switching to fpm
      vario_sinkAlarm = SINK_ALARM_OPTIONS[1][index];
      vario_sinkAlarm_units = true;
    } else {  // switching to m/s
      vario_sinkAlarm = SINK_ALARM_OPTIONS[0][index];
      vario_sinkAlarm_units = false;
    }
  }
}

void Settings::adjustVarioAverage(Button dir) {
  sound_t sound = fx::neutral;

  if (dir == Button::RIGHT) {
    sound = fx::increase;
    if (vario_sensitivity == ++vario_sensitivity) {
      sound = fx::doubleClick;
    }
  } else {
    sound = fx::decrease;
    if (vario_sensitivity == --vario_sensitivity) {
      sound = fx::doubleClick;
    }
  }
  speaker.playSound(sound);
}

void Settings::adjustClimbDisplayAverage(Button dir) {
  sound_t sound = fx::neutral;

  if (dir == Button::RIGHT) {
    sound = fx::increase;
    if (vario_climbDisplayAverage < CLIMB_DISPLAY_AVERAGE_MAX_SECONDS)
      vario_climbDisplayAverage++;
    else
      sound = fx::doubleClick;
  } else {
    sound = fx::decrease;
    if (vario_climbDisplayAverage > 0)
      vario_climbDisplayAverage--;
    else
      sound = fx::doubleClick;
  }
  baro.setClimbDisplayAverageSeconds(vario_climbDisplayAverage);
  speaker.playSound(sound);
}

void Settings::adjustGlideAverage(Button dir) {
  const int8_t before = glideAverageSeconds;
  int8_t after = before;
  sound_t sound = fx::neutral;

  if (dir == Button::RIGHT) {
    sound = fx::increase;
    after = before + 2;
    if (after > 20) after = 20;
  } else {
    sound = fx::decrease;
    after = before - 2;
    if (after < 0) after = 0;
  }

  glideAverageSeconds = after;
  if (before == glideAverageSeconds) sound = fx::doubleClick;
  gps.setGlideAverageSeconds(glideAverageSeconds);
  speaker.playSound(sound);
}

void Settings::adjustClimbStart(Button dir) {
  sound_t sound = fx::neutral;
  uint8_t inc_size = 5;

  if (dir == Button::RIGHT) {
    sound = fx::increase;
    if ((vario_climbStart += inc_size) >= CLIMB_START_MAX) {
      vario_climbStart = CLIMB_START_MAX;
      sound = fx::doubleClick;
    }
  } else {
    sound = fx::decrease;
    if ((vario_climbStart -= inc_size) <= 0) {
      vario_climbStart = 0;
      sound = fx::doubleClick;
    }
  }
  speaker.playSound(sound);
}

void Settings::adjustLiftyAir(Button dir) {
  sound_t sound = fx::neutral;

  // adjust the setting based on button direction
  if (dir == Button::RIGHT) {
    vario_liftyAir += 1;
    sound = fx::increase;
  } else {
    vario_liftyAir += -1;
    sound = fx::decrease;
  }

  // now scrub the result to ensure we're within bounds
  // if we were at 0 and now are at positive 1, go back to max sink setting
  if (vario_liftyAir > 0) {
    vario_liftyAir = LIFTY_AIR_MAX;
    sound = fx::increase;
  } else if (vario_liftyAir == 0) {  // setting to 0 turns the feature off
    sound = fx::cancel;
  } else if (vario_liftyAir < LIFTY_AIR_MAX) {  // wrap from max back to 0
    sound = fx::cancel;
    vario_liftyAir = 0;
  }
  speaker.playSound(sound);
}

void Settings::adjustVolumeVario(Button dir) {
  sound_t sound = fx::neutral;

  if (dir == Button::RIGHT) {
    sound = fx::increase;
    vario_volume++;
    if (vario_volume > VOLUME_MAX) {
      vario_volume = VOLUME_MAX;
      sound = fx::doubleClick;
    } else {
      speaker.setVolume(Speaker::SoundChannel::Vario, (SpeakerVolume)vario_volume);
    }
  } else {
    sound = fx::decrease;
    vario_volume--;
    if (vario_volume <= 0) {
      vario_volume = 0;
      sound = fx::cancel;  // even if vario volume is set to 0, the system volume may still be
                           // turned on, so we have a sound for turning vario off
    }
    speaker.setVolume(Speaker::SoundChannel::Vario, (SpeakerVolume)vario_volume);
  }
  speaker.playSound(sound);
  resetShortcutVolume();
}

bool Settings::adjustShortcutVolume(Button dir) {
  sound_t sound = fx::neutral;

  if (dir == Button::UP) {
    if (shortcutVolumeLevel >= VOLUME_MAX) return false;
    shortcutVolumeLevel++;
    sound = fx::increase;
  } else if (dir == Button::DOWN) {
    if (shortcutVolumeLevel <= 0) return false;
    shortcutVolumeLevel--;
    sound = shortcutVolumeLevel == 0 ? fx::cancel : fx::decrease;
  } else {
    return false;
  }

  speaker.setVolume(Speaker::SoundChannel::Vario, (SpeakerVolume)shortcutVolumeLevel);
  speaker.playSound(sound);
  return true;
}

void Settings::resetShortcutVolume() {
  shortcutVolumeLevel = vario_volume;
  speaker.setVolume(Speaker::SoundChannel::Vario, (SpeakerVolume)shortcutVolumeLevel);
}

void Settings::adjustVolumeSystem(Button dir) {
  sound_t sound = fx::neutral;
  if (dir == Button::RIGHT) {
    sound = fx::increase;
    system_volume++;
    if (system_volume > VOLUME_MAX) {
      system_volume = VOLUME_MAX;
      sound = fx::doubleClick;
    } else {
      speaker.setVolume(Speaker::SoundChannel::FX, (SpeakerVolume)system_volume);
    }
  } else {
    sound = fx::decrease;
    system_volume--;
    if (system_volume <= 0) {
      system_volume = 0;
      sound = fx::cancel;  // we have this line of code for completeness, but the speaker will be
                           // turned off for system sounds so you won't hear it
    }
    speaker.setVolume(Speaker::SoundChannel::FX, (SpeakerVolume)system_volume);
  }
  speaker.playSound(sound);
}

uint8_t timeZoneIncrement =
    60;  // in minutes.  This allows us to change and adjust by 15 minutes for some regions that
         // have half-hour and quarter-hour time zones.
void Settings::adjustTimeZone(Button dir) {
  if (dir == Button::CENTER) {  // switch from half-hour to full-hour increments
    if (timeZoneIncrement == 60) {
      timeZoneIncrement = 15;
      speaker.playSound(fx::increase);
    } else if (timeZoneIncrement == 15) {
      timeZoneIncrement = 60;
      speaker.playSound(fx::decrease);
    }
  }
  if (dir == Button::RIGHT)
    if (system_timeZone >= TIME_ZONE_MAX) {
      speaker.playSound(fx::doubleClick);
      system_timeZone = TIME_ZONE_MAX;
    } else {
      system_timeZone += timeZoneIncrement;
      speaker.playSound(fx::neutral);
    }
  else if (dir == Button::LEFT) {
    if (system_timeZone <= TIME_ZONE_MIN) {
      speaker.playSound(fx::doubleClick);
      system_timeZone = TIME_ZONE_MIN;
    } else {
      system_timeZone -= timeZoneIncrement;
      speaker.playSound(fx::neutral);
    }
  }
}

// Change which altitude is shown on the Nav page (Baro Alt, GPS Alt, or Above-Waypoint Alt)
void Settings::adjustDisplayField_navPage_alt(Button dir) {
  if (dir == Button::RIGHT) {
    disp_navPageAltType++;
    if (disp_navPageAltType >= 3) disp_navPageAltType = 0;
  } else {
    if (disp_navPageAltType == 0)
      disp_navPageAltType = 1;
    else
      disp_navPageAltType--;
  }
  speaker.playSound(fx::neutral);
}

// Change which altitude is shown on the User page (Baro Alt or GPS Alt)
void Settings::adjustDisplayField_userPage_alt(Button dir) {
  if (dir == Button::RIGHT) {
    disp_userPageAltType++;
    if (disp_userPageAltType >= 2) disp_userPageAltType = 0;
  } else {
    if (disp_userPageAltType == 0)
      disp_userPageAltType = 1;
    else
      disp_userPageAltType--;
  }
  speaker.playSound(fx::neutral);
}

// swap unit settings and play a neutral sound
void Settings::toggleBoolNeutral(bool* unitSetting) {
  *unitSetting = !*unitSetting;
  speaker.playSound(fx::neutral);
}

void Settings::setDeveloperMode(bool enabled) {
  dev_mode = enabled;
  if (!dev_mode) {
    dev_udpInjection = false;
    busLog.endLog();
  }
  heap_monitor::setHistoryEnabled(dev_mode && diag_systemEvents);
}

void Settings::setUdpInjectionEnabled(bool enabled) { dev_udpInjection = dev_mode && enabled; }

// flip on/off certain settings and play on/off sounds
void Settings::toggleBoolOnOff(bool* switchSetting) {
  if (switchSetting == &dev_mode)
    setDeveloperMode(!dev_mode);
  else
    *switchSetting = !*switchSetting;
  // Clear evidence on either edge, even when off/on happens between logging ticks.
  if (switchSetting == &log_autoStart) flightTimer_resetAutoStart();
  if (*switchSetting)
    speaker.playSound(fx::enter);  // if we turned it on
  else
    speaker.playSound(fx::cancel);  // if we turned it off
}

void Settings::adjustAutoOff(Button dir) {
  uint8_t autoOffOptions[8] = {0, 1, 5, 10, 15, 30, 45, 60};  // in minutes, where 0 = DISABLE
  for (uint8_t i = 0; i < sizeof(autoOffOptions) / sizeof(autoOffOptions[0]); i++) {
    if (system_autoOff <= autoOffOptions[i]) {
      // found the current setting in the options list, now adjust based on button press
      if (dir == Button::RIGHT || dir == Button::CENTER) {
        if (i >= sizeof(autoOffOptions) / sizeof(autoOffOptions[0]) - 1) {
          speaker.playSound(fx::doubleClick);
          system_autoOff = autoOffOptions[sizeof(autoOffOptions) / sizeof(autoOffOptions[0]) - 1];
        } else {
          system_autoOff = autoOffOptions[i + 1];
          speaker.playSound(fx::neutral);
        }
      } else if (dir == Button::LEFT) {
        if (i > 0) {
          system_autoOff = autoOffOptions[i - 1];
          if (system_autoOff != 0) {
            speaker.playSound(fx::neutral);
          } else {
            speaker.playSound(fx::cancel);
          }
        } else {
          speaker.playSound(fx::cancel);
          system_autoOff = autoOffOptions[0];
        }
      }
      break;
    }
    if (i == sizeof(autoOffOptions) / sizeof(autoOffOptions[0]) - 1) {
      // if we don't find the current setting in the options list, then set it to default
      system_autoOff = autoOffOptions[0];
      speaker.playSound(fx::cancel);
      break;
    }
  }
}
