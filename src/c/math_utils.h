#pragma once

#include <pebble.h>

// Integer square root (floor)
int32_t isqrt32(int64_t n);

// Compute point on circle of radius r centered at (cx, cy) for Pebble angle
// (0 = 12 o'clock, increasing clockwise, TRIG_MAX_ANGLE = 360 deg).
GPoint arc_point(int cx, int cy, int r, int32_t angle);

// Circular geometry helpers ported from Garmin math.mc
int arc_min_displacement(int radius, int width);
int arc_max_width(int radius, int displacement);

// Arc half-angle in Pebble TRIG_MAX_ANGLE units for eventArcRadiusMultiplier = 3.0
int32_t arc_half_angle_trig(bool is_round);
