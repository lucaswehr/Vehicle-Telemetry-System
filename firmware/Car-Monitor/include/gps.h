#pragma once
#include "nmea.h"
#include "gps_status.h"

void gpsInit();
bool gpsPoll(GpsFix& fix);
GpsStatus gpsGetStatus();
uint32_t gpsSentenceCount();
constexpr uint32_t GPS_RX_BUFFER_BYTES = 1024;   // size of the GPS serial receive buffer
uint32_t gpsRxPeakTake();    // most bytes seen waiting in that buffer since the last call; resets the window
uint32_t gpsFixCount();      // increments once per RMC sentence (one per position update)