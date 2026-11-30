#ifdef PIO_BUILD_SYSTEM
// This object supplies the dispatcher before the linker searches libarduino_tinyusb.
// The SDK archive still supplies the hardware, control, CDC and MSC objects.
#define CFG_TUSB_MCU OPT_MCU_ESP32S3
#define CFG_TUSB_DEBUG 0
#define CFG_TUSB_CONFIG_FILE "system/leaf_tinyusb_config.h"
// Upstream src/device/usbd.c at TinyUSB 7c7b30f0ae66a856ada3526cb947bd3a255567f8.
// Keep this in sync with the TinyUSB revision recorded by the pinned Arduino SDK.
#include "third_party/tinyusb/usbd.inc"
#endif
