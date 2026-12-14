#pragma once
#include <windows.h>

// Which display the island sits on: [Island] Monitor = 0 the main display, 1..3 the 1st..3rd
// display counted from the left. A choice whose display is unplugged falls back to the main one.
HMONITOR IslandMonitor(int choice);
