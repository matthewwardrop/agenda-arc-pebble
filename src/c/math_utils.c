#include "math_utils.h"

int32_t isqrt32(int64_t n) {
  if (n <= 0) {
    return 0;
  }
  int64_t x = n;
  int64_t y = (x + 1) / 2;
  while (y < x) {
    x = y;
    y = (x + n / x) / 2;
  }
  return (int32_t)x;
}

GPoint arc_point(int cx, int cy, int r, int32_t angle) {
  int32_t sin_val = sin_lookup(angle);
  int32_t cos_val = cos_lookup(angle);
  int x = cx + (int)(((int64_t)r * sin_val) / TRIG_MAX_RATIO);
  int y = cy - (int)(((int64_t)r * cos_val) / TRIG_MAX_RATIO);
  return GPoint(x, y);
}

int arc_min_displacement(int radius, int width) {
  if (radius <= 0 || width <= 0) {
    return 0;
  }
  int half_w = width / 2;
  if (half_w >= radius) {
    return radius;
  }
  int64_t r2 = (int64_t)radius * radius;
  int64_t hw2 = (int64_t)half_w * half_w;
  int32_t vertical = isqrt32(r2 - hw2);
  int disp = radius - vertical;
  return disp > 0 ? disp : 0;
}

int arc_max_width(int radius, int displacement) {
  if (radius <= 0 || displacement <= 0) {
    return 0;
  }
  if (displacement >= radius) {
    return 2 * radius;
  }
  int32_t d = radius - displacement;
  int64_t r2 = (int64_t)radius * radius;
  int64_t d2 = (int64_t)d * d;
  int32_t half_w = isqrt32(r2 - d2);
  return 2 * half_w;
}

int32_t arc_half_angle_trig(bool is_round) {
  // Matches Garmin watch_face.mc with eventArcRadiusMultiplier = 3.0:
  // Round: acos(1.0 - 0.5 / 9.0) = acos(17 / 18) -> ~19.188 deg
  // Rect:  asin(1.0 / 3.0)                        -> ~19.471 deg
  if (is_round) {
    // cos(theta) = 17/18 => sin(theta) = sqrt(18^2 - 17^2)/18 = sqrt(35)/18
    // Scale by 1000 for atan2_lookup precision
    int32_t cos_scaled = 17000;
    int32_t sin_scaled = isqrt32(18000LL * 18000LL - 17000LL * 17000LL);
    return atan2_lookup(sin_scaled, cos_scaled);
  } else {
    // sin(theta) = 1/3 => cos(theta) = sqrt(8)/3
    int32_t sin_scaled = 10000;
    int32_t cos_scaled = isqrt32(30000LL * 30000LL - 10000LL * 10000LL);
    return atan2_lookup(sin_scaled, cos_scaled);
  }
}
