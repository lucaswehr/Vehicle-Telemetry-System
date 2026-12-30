#pragma once
#include "nmea.h"
#include "gps_status.h"

void gpsInit();
bool gpsPoll(GpsFix& fix);
GpsStatus gpsGetStatus();
uint32_t gpsSentenceCount();
// Size of the GPS serial receive buffer. The module talks at 9600 baud (about 960 bytes a second at most), so 1024 bytes
// held about one second of backlog: on Dec 23 a 1.1 s stall (opening a trip file) filled it to 783 bytes. 4096 holds about four.
// Trip files recorded before this change used 1024; read_trip.py needs --gps-buffer 4096 to show the percentage for new ones.
constexpr uint32_t GPS_RX_BUFFER_BYTES = 4096;
uint32_t gpsRxPeakTake();    // most bytes seen waiting in that buffer since the last call; resets the window
uint32_t gpsFixCount();      // increments once per RMC sentence (one per position update)