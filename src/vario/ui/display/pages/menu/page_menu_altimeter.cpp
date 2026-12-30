#include "ui/display/pages/menu/page_menu_altimeter.h"

#include <Arduino.h>

#include "instruments/baro.h"
#include "instruments/gps.h"
#include "ui/audio/sound_effects.h"
#include "ui/audio/speaker.h"
#include "ui/display/display.h"
#include "ui/display/display_fields.h"
#include "ui/display/fonts.h"
#include "ui/display/pages.h"
#include "ui/input/buttons.h"
#include "ui/settings/settings.h"
#include "units/pressure.h"

// these are for cursor fields only
enum altimeter_menu_items {
  cursor_altimeter_back,
  cursor_altimeter_syncGPSNow,
  cursor_altimeter_syncGPSLogStart,
  cursor_altimeter_adjustSetting,
};
uint8_t menu_items_y[] = {190, 60, 75, 165};

void AltimeterMenuPage::draw() {
  u8g2.firstPage();
  do {
    // Title(s)
    menu_ui::drawTitle("Altimeter", menu_ui::GLYPH_ALTIMETER);

    // First draw all the text for the labels and setting descriptions
    uint8_t label_indent = 3;
    uint8_t value_indent = 8;

    // GPS Altitude
    u8g2.drawRFrame(0, 25, 96, 20, 3);
    u8g2.setDrawColor(0);
    u8g2.drawBox(0, 24, 24, 12);
    u8g2.setDrawColor(1);
    u8g2.setCursor(0, 35);
    u8g2.print("GPS");
    display_alt(40, 41, leaf_6x12, gps.altitude.meters() * 100);
    if (settings.units_alt)
      u8g2.print("ft");
    else
      u8g2.print("m");

    // Sync Arrow pointing down
    uint8_t top_y = 44;
    uint8_t triSize = 6;
    uint8_t tri_y = 84;
    u8g2.drawBox(4, top_y, 4, tri_y - top_y - triSize);

    u8g2.drawTriangle(triSize, tri_y, 0, tri_y - triSize, triSize + triSize, tri_y - triSize);

    // Barometric Altitude
    uint8_t start_y = 100;
    // Title
    u8g2.drawRFrame(0, start_y - 6, 96, 56, 3);
    u8g2.setDrawColor(0);
    u8g2.drawBox(0, start_y - 11, 62, 12);
    u8g2.setDrawColor(1);
    u8g2.setCursor(0, start_y);
    u8g2.print("Barometric");

    // Standard Altitude Value
    u8g2.setCursor(label_indent, start_y += 15);
    u8g2.print("Std:");
    int32_t stdAlt = baro.state() == Barometer::State::Ready ? baro.alt() : -99999;
    display_alt(40, start_y, leaf_6x12, stdAlt);
    if (settings.units_alt)
      u8g2.print("ft");
    else
      u8g2.print("m");

    // Adjusted Altimeter Value
    u8g2.setCursor(label_indent, start_y += 15);
    u8g2.print("Adj:");
    int32_t adjAlt = baro.state() == Barometer::State::Ready ? baro.altAdjusted() : -99999;
    display_alt(40, start_y, leaf_6x12, adjAlt);
    if (settings.units_alt)
      u8g2.print("ft");
    else
      u8g2.print("m");

    // Altimeter Setting
    u8g2.setCursor(label_indent, start_y += 15);
    u8g2.print("Set:");
    u8g2.setCursor(32, start_y);
    if (settings.units_pressure) {
      u8g2.print(baro.altimeterSetting / HPA_PER_INHG, 3);
      u8g2.print("inHg");
    } else {
      u8g2.print(baro.altimeterSetting, 1);
      u8g2.print("hPa");
    }

    uint8_t setting_choice_x = 78;

    for (int i = 0; i <= cursor_max; i++) {
      const bool selected = i == cursor_position;
      menu_ui::beginRow(menu_items_y[i], selected);
      switch (i) {
        case cursor_altimeter_syncGPSNow:
          menu_ui::drawLabel(15, menu_items_y[i], "Sync Now");
          break;
        case cursor_altimeter_syncGPSLogStart:
          menu_ui::drawLabel(15, menu_items_y[i], "@LogStart");
          break;
        case cursor_altimeter_adjustSetting:
          menu_ui::drawLabel(label_indent, menu_items_y[i], "Adjust Alt");
          break;
        case cursor_altimeter_back:
          menu_ui::drawLabel(label_indent, menu_items_y[i], "Back");
          break;
      }
      u8g2.setCursor(setting_choice_x, menu_items_y[i]);
      switch (i) {
        case cursor_altimeter_syncGPSNow:
          menu_ui::drawEnterIcon(setting_choice_x, menu_items_y[i], selected);
          break;
        case cursor_altimeter_syncGPSLogStart:
          if (settings.vario_altSyncToGPS)
            menu_ui::printGlyph(menu_ui::ICON_ON);
          else
            menu_ui::printGlyph(menu_ui::ICON_OFF);
          break;
        case cursor_altimeter_adjustSetting:
          u8g2.print('`');
          break;
        case cursor_altimeter_back:
          menu_ui::drawBackIcon(setting_choice_x, menu_items_y[i]);
          break;
      }
      menu_ui::endRow();
    }
  } while (u8g2.nextPage());
}

void AltimeterMenuPage::setting_change(Button button, ButtonEvent state, uint8_t count) {
  switch (cursor_position) {
    case cursor_altimeter_syncGPSLogStart:
      if ((button == Button::CENTER || button == Button::RIGHT) && state == ButtonEvent::CLICKED)
        settings.toggleBoolNeutral(&settings.vario_altSyncToGPS);
      break;
    case cursor_altimeter_syncGPSNow:
      if (state == ButtonEvent::CLICKED) {
        if (baro.syncToGPSAlt()) {  // successful adjustment of altimeter setting to match GPS
          speaker.playSound(fx::enter);
        } else {  // unsuccessful
          speaker.playSound(fx::cancel);
        }
      }
      break;
    case cursor_altimeter_adjustSetting:
      if (button == Button::CENTER && count == 1 &&
          state == ButtonEvent::INCREMENTED) {  // if center button held for 1 increment
        if (baro.syncToGPSAlt()) {  // successful adjustment of altimeter setting to match GPS
                                    // altitude
          speaker.playSound(fx::enter);
        } else {  // unsuccessful
          speaker.playSound(fx::cancel);
        }
      } else if (button == Button::LEFT || button == Button::RIGHT) {
        if (state == ButtonEvent::CLICKED || state == ButtonEvent::INCREMENTED) {
          if (button == Button::LEFT)
            baro.adjustAltSetting(-1, count);
          else if (button == Button::RIGHT)
            baro.adjustAltSetting(1, count);
          speaker.playSound(fx::neutral);
        }
      }
      break;
    case cursor_altimeter_back:
      if (state == ButtonEvent::CLICKED) {
        speaker.playSound(fx::cancel);
        settings.save();
        settingsMenuPage.backToSettingsMenu();
      } else if (state == ButtonEvent::HELD) {
        speaker.playSound(fx::exit);
        settings.save();
        settingsMenuPage.quitMenu();
      }
      break;
  }
}

bool AltimeterMenuPage::cursorUsesLeftButton() const {
  return cursor_position == cursor_altimeter_adjustSetting;
}
