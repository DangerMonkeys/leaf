#include <SD_MMC.h>
#include <cassert>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include "navigation/gpx.h"
#include "runtime.h"
#include "ui/display/pages/menu/page_nav_data_select.h"

namespace {
  void writeGpx(const char* path, const std::vector<unsigned>& routeSizes,
                unsigned standalonePoints = 0, bool shared = false) {
    SD_MMC.remove(path);
    auto file = SD_MMC.open(path, FILE_WRITE);
    assert(file);
    file.print("<gpx>");
    for (unsigned i = 0; i < standalonePoints; ++i)
      file.printf("<wpt lat=\"%.6f\" lon=\"11.18\"><name>P%u</name></wpt>", 47.51 + (i + 1) * .001,
                  i);
    unsigned ordinal = 0;
    for (unsigned r = 0; r < routeSizes.size(); ++r) {
      file.printf("<rte><name>Route%u</name>", r + 1);
      for (unsigned p = 0; p < routeSizes[r]; ++p) {
        const unsigned id = shared ? p : ordinal++;
        file.printf("<rtept lat=\"%.6f\" lon=\"11.18\"><name>P%u</name></rtept>",
                    47.51 + (id + 1) * .001, id);
      }
      file.print("</rte>");
    }
    file.print("</gpx>");
    file.close();
  }

  void writeCup(const char* path, const std::vector<unsigned>& routeSizes) {
    SD_MMC.remove(path);
    auto file = SD_MMC.open(path, FILE_WRITE);
    assert(file);
    file.println("name,code,country,lat,lon,elev,style,rwdir,rwlen,freq,desc");
    for (unsigned i = 0; i < 21; ++i) file.printf("P%u,,,4730.600N,01110.800E,800m,1,,,,\n", i);
    file.println("-----Related Tasks-----");
    for (unsigned r = 0; r < routeSizes.size(); ++r) {
      file.printf("Route%u", r + 1);
      for (unsigned p = 0; p < routeSizes[r]; ++p) file.printf(",P%u", p);
      file.println();
    }
    file.close();
  }
}  // namespace

int main() {
  auto& runtime = sim::runtime();
  sim::Runtime::Options options;
  options.httpPort = 0;
  options.speed = 0;
  options.acceptWarning = true;
  options.exitOnFatalError = true;
  options.statePath = "sim/build-tests/nav-file-capacity/state";
  options.cardRoot = "sim/build-tests/nav-file-capacity/card";
  runtime.configure(options);
  runtime.boot();

  NavLoadError error;
  writeGpx("/multi.gpx", {12, 12}, 0, true);
  assert(nav_readFile(SD_MMC, "/multi.gpx", &error));
  assert(error == NavLoadError::None);
  assert(navigator.totalRoutes == 2 && navigator.totalRoutePointRefs == 24);
  assert(navigator.totalWaypoints == 12);  // References share the waypoint pool.
  assert(navigator.routePointMeta(RouteID(1), RouteIndex(5)).waypointIndex ==
         navigator.routePointMeta(RouteID(2), RouteIndex(5)).waypointIndex);
  for (unsigned route : {1u, 2u, 1u}) {
    assert(navigator.activateRoute(RouteID(route), RouteIndex(5), false));
    assert(navigator.activeRouteIndex == route && navigator.activeRoutePointIndex == 5);
    assert(navigator.activeWaypointIndex == WaypointID::None);
    assert(navigator.totalRoutePointRefs == 24);
  }
  assert(navigator.activateRoute(RouteID(2), RouteIndex(7), false));
  assert(navigator.savePersistedState());
  navigator.clear();
  assert(navigator.loadPersistedState());
  assert(navigator.activeRouteIndex == 2 && navigator.activeRoutePointIndex == 7);
  assert(navigator.totalRoutePointRefs == 24 && navigator.totalWaypoints == 12);

  writeGpx("/eighty.gpx", {20, 20, 20, 20});
  assert(nav_readFile(SD_MMC, "/eighty.gpx", &error));
  assert(navigator.totalRoutePointRefs == 80 && navigator.totalWaypoints == 80);
  assert(navigator.activateRoute(RouteID(4), RouteIndex(20), false));
  assert(std::strcmp(navigator.activePoint.name, "P79") == 0);

  writeGpx("/eighty-one.gpx", {20, 20, 20, 20, 1});
  assert(!nav_readFile(SD_MMC, "/eighty-one.gpx", &error));
  assert(error == NavLoadError::RoutePointPoolLimit);
  assert(navigator.totalRoutes == 0 && navigator.totalRoutePointRefs == 0);

  writeGpx("/long-route.gpx", {21});
  assert(!nav_readFile(SD_MMC, "/long-route.gpx", &error));
  assert(error == NavLoadError::RoutePointLimit);
  assert(navigator.totalRoutes == 0 && navigator.totalWaypoints == 0);

  // Ten routes and 120 unique waypoints produce 130 selectable destinations.
  writeGpx("/full-list.gpx", std::vector<unsigned>(10, 8), 120);
  assert(nav_readFile(SD_MMC, "/full-list.gpx", &error));
  assert(navigator.totalRoutes == 10 && navigator.totalRoutePointRefs == 80);
  assert(navigator.totalWaypoints == 120);
  for (bool paged : {false, true}) {
    PageNavDataSelect picker;
    picker.show();
    if (paged) {
      for (unsigned i = 0; i < 13; ++i)
        picker.button_event(Button::DOWN, ButtonEvent::INCREMENTED, 1);
    } else {
      for (unsigned i = 0; i < 129; ++i) picker.button_event(Button::DOWN, ButtonEvent::CLICKED, 1);
    }
    picker.draw();
    picker.button_event(Button::CENTER, ButtonEvent::CLICKED, 1);
    assert(navigator.activeWaypointIndex == 120);
  }
  PageNavDataSelect picker;
  picker.show();
  picker.button_event(Button::UP, ButtonEvent::CLICKED, 1);  // Back
  picker.button_event(Button::UP, ButtonEvent::CLICKED, 1);  // Final waypoint
  picker.button_event(Button::CENTER, ButtonEvent::CLICKED, 1);
  assert(navigator.activeWaypointIndex == 120);

  writeGpx("/eleven.gpx", std::vector<unsigned>(11, 1));
  assert(nav_readFile(SD_MMC, "/eleven.gpx", &error));
  assert(navigator.totalRoutes == 10 && navigator.totalRoutePointRefs == 10);

  for (const char* path : {"/multi.cup", "/long.cup", "/overflow.cup"}) {
    const bool multi = std::string(path) == "/multi.cup";
    const bool longRoute = std::string(path) == "/long.cup";
    writeCup(path, multi       ? std::vector<unsigned>{12, 12}
                   : longRoute ? std::vector<unsigned>{21}
                               : std::vector<unsigned>{20, 20, 20, 20, 1});
    assert(nav_readFile(SD_MMC, path, &error) == multi);
    if (multi) assert(navigator.totalRoutes == 2 && navigator.totalRoutePointRefs == 24);
    assert(error == (multi       ? NavLoadError::None
                     : longRoute ? NavLoadError::RoutePointLimit
                                 : NavLoadError::RoutePointPoolLimit));
  }

  std::cout << "GPX/CUP per-route and combined limits, shared waypoints, route switching, "
               "restoration and 130-destination picker passed\n";
}
