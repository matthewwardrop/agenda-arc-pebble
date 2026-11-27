#pragma once

#include <pebble.h>

#define MAX_EVENTS 24
#define EVENT_TITLE_MAX 64
#define EVENT_LOCATION_MAX 48

#define DEFAULT_N_HOURS 8
#define NOW_OFFSET_NUM 1
#define NOW_OFFSET_DEN 10  // 0.1 = 10% from left edge

#define PERSIST_KEY_SETTINGS 1
#define PERSIST_KEY_EVENT_COUNT 2
#define PERSIST_KEY_EVENTS_BASE 100

typedef struct {
  int32_t start;
  int32_t end;
  uint32_t color_hex;
  bool all_day;
  char title[EVENT_TITLE_MAX];
  char location[EVENT_LOCATION_MAX];
} AgendaEvent;

typedef struct {
  uint8_t volume;
  uint16_t pitch_hz;
  uint8_t count;
  uint16_t duration_ms;
} BeepPattern;

typedef struct {
  uint8_t n_hours;
  bool show_all_day;
  bool show_hr;
  bool accel_tap;
  bool hourly_beep;
  uint8_t quiet_start_hour;
  uint8_t quiet_end_hour;
  uint8_t beep_volume;
  uint16_t beep_pitch_hz;
  uint8_t beep_count;
  uint16_t beep_duration_ms;
  uint8_t sub_beep_interval;
  BeepPattern sub_pattern;
} AgendaSettings;
