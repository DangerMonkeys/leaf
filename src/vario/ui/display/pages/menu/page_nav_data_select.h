#pragma once

#include <Arduino.h>

#include "ui/display/menu_page.h"
#include "ui/input/buttons.h"

enum class NavDataSelectMode : uint8_t {
  Destination,
};

class PageNavDataSelect : public MenuPage {
 public:
  PageNavDataSelect();

  void show(NavDataSelectMode mode = NavDataSelectMode::Destination);
  bool button_event(Button button, ButtonEvent state, uint8_t count) override;
  void draw() override;
  void resetCursor() override { selection_ = CURSOR_BACK; }

 private:
  static constexpr uint8_t VISIBLE_ROWS = 10;
  static constexpr uint8_t TEXT_MAX_WIDTH = 92;

  uint8_t itemCount() const;
  const char* itemName(uint8_t index) const;
  bool itemIsRoute(uint8_t index) const;
  void moveCursorDown();
  void moveCursorUp();
  void pageCursorDown();
  void pageCursorUp();
  void ensureCursorVisible();
  void close();
  void selectCurrent();
  void drawItemRow(uint8_t y, uint8_t index);
  void drawBackRow();
  void drawStatus();
  void drawFittedText(uint8_t x, uint8_t y, const char* text, uint8_t maxWidth);
  bool cursorOnBack() const;

  NavDataSelectMode mode_ = NavDataSelectMode::Destination;
  // The combined destination list can exceed the base menu's signed 8-bit cursor.
  int16_t selection_ = CURSOR_BACK;
  uint8_t firstVisible_ = 0;
};
