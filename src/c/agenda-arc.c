#include <pebble.h>
#include "agenda_arc.h"
#include "math_utils.h"

#define MAX_BANDS 16

static Window *s_window;
static Layer *s_canvas_layer;

static AgendaSettings s_settings = {
  .n_hours = DEFAULT_N_HOURS,
  .show_all_day = false,
  .show_hr = true,
  .accel_tap = true,
  .hourly_beep = false,
  .quiet_start_hour = 22,
  .quiet_end_hour = 8,
  .beep_volume = 80,
  .beep_pitch_hz = 2000,
  .beep_count = 1,
  .beep_duration_ms = 150,
  .sub_beep_interval = 0,
  .sub_pattern = {
    .volume = 60,
    .pitch_hz = 1500,
    .count = 1,
    .duration_ms = 60,
  },
};

static AgendaEvent s_events[MAX_EVENTS];
static int s_event_count = 0;

// Manual selection state (resets after 60 seconds like Garmin watch_face.mc)
static int s_selected_event_idx = -1;
static time_t s_selected_updated_at = 0;

static int s_heart_rate = 0;
static int s_last_beep_slot = -1;
static AppTimer *s_beep_timer = NULL;
static int s_beeps_remaining = 0;
static BeepPattern s_active_beep;
static time_t s_last_tap_sec = 0;
static uint16_t s_last_tap_ms = 0;

// --- Persistence ---

static void prv_load_persisted_data(void) {
  if (persist_exists(PERSIST_KEY_SETTINGS) &&
      persist_get_size(PERSIST_KEY_SETTINGS) == sizeof(s_settings)) {
    persist_read_data(PERSIST_KEY_SETTINGS, &s_settings, sizeof(s_settings));
    if (s_settings.n_hours < 4 || s_settings.n_hours > 24) {
      s_settings.n_hours = DEFAULT_N_HOURS;
    }
    if (s_settings.quiet_start_hour > 23) s_settings.quiet_start_hour = 22;
    if (s_settings.quiet_end_hour > 23) s_settings.quiet_end_hour = 8;
    if (s_settings.beep_volume > 100) s_settings.beep_volume = 80;
    if (s_settings.beep_pitch_hz < 200 || s_settings.beep_pitch_hz > 5000) {
      s_settings.beep_pitch_hz = 2000;
    }
    if (s_settings.beep_count < 1 || s_settings.beep_count > 5) {
      s_settings.beep_count = 1;
    }
    if (s_settings.beep_duration_ms < 10 || s_settings.beep_duration_ms > 1000) {
      s_settings.beep_duration_ms = 150;
    }
    if (s_settings.sub_beep_interval != 0 &&
        s_settings.sub_beep_interval != 15 &&
        s_settings.sub_beep_interval != 30) {
      s_settings.sub_beep_interval = 0;
    }
    if (s_settings.sub_pattern.volume > 100) s_settings.sub_pattern.volume = 60;
    if (s_settings.sub_pattern.pitch_hz < 200 || s_settings.sub_pattern.pitch_hz > 5000) {
      s_settings.sub_pattern.pitch_hz = 1500;
    }
    if (s_settings.sub_pattern.count < 1 || s_settings.sub_pattern.count > 5) {
      s_settings.sub_pattern.count = 1;
    }
    if (s_settings.sub_pattern.duration_ms < 10 || s_settings.sub_pattern.duration_ms > 1000) {
      s_settings.sub_pattern.duration_ms = 60;
    }
  }
  if (persist_exists(PERSIST_KEY_EVENT_COUNT)) {
    int count = persist_read_int(PERSIST_KEY_EVENT_COUNT);
    if (count < 0) count = 0;
    if (count > MAX_EVENTS) count = MAX_EVENTS;
    s_event_count = 0;
    for (int i = 0; i < count; i++) {
      if (persist_exists(PERSIST_KEY_EVENTS_BASE + i)) {
        persist_read_data(PERSIST_KEY_EVENTS_BASE + i, &s_events[s_event_count], sizeof(AgendaEvent));
        s_event_count++;
      }
    }
  }
}

static void prv_save_settings(void) {
  persist_write_data(PERSIST_KEY_SETTINGS, &s_settings, sizeof(s_settings));
}

static void prv_save_events(void) {
  persist_write_int(PERSIST_KEY_EVENT_COUNT, s_event_count);
  for (int i = 0; i < s_event_count; i++) {
    persist_write_data(PERSIST_KEY_EVENTS_BASE + i, &s_events[i], sizeof(AgendaEvent));
  }
}

// --- Event Selection ---

static bool prv_event_visible(const AgendaEvent *ev, time_t now) {
  if (!s_settings.show_all_day && ev->all_day) {
    return false;
  }
  int32_t window_secs = (int32_t)s_settings.n_hours * 3600;
  int32_t min_ts = (int32_t)now - (window_secs * NOW_OFFSET_NUM) / NOW_OFFSET_DEN;
  int32_t max_ts = min_ts + window_secs;
  return !(ev->start > max_ts || ev->end < min_ts);
}

static int prv_get_current_event_index(time_t now) {
  if (s_event_count == 0) {
    return -1;
  }

  if (s_selected_event_idx >= 0 &&
      s_selected_event_idx < s_event_count &&
      prv_event_visible(&s_events[s_selected_event_idx], now) &&
      s_selected_updated_at > now - 60) {
    return s_selected_event_idx;
  }

  int last_visible = -1;
  for (int i = 0; i < s_event_count; i++) {
    if (!prv_event_visible(&s_events[i], now)) {
      continue;
    }
    last_visible = i;
    if (s_events[i].start > now - 5 * 60) {
      return i;
    }
  }
  return last_visible;
}

static void prv_cycle_event(int offset) {
  if (s_event_count == 0) {
    s_selected_event_idx = -1;
    return;
  }
  time_t now = time(NULL);
  int curr = prv_get_current_event_index(now);
  if (curr < 0) {
    s_selected_event_idx = -1;
    return;
  }

  int step = (offset >= 0) ? 1 : -1;
  int idx = curr;
  for (int tries = 0; tries < s_event_count; tries++) {
    idx = (idx + step + s_event_count) % s_event_count;
    if (prv_event_visible(&s_events[idx], now)) {
      s_selected_event_idx = idx;
      s_selected_updated_at = now;
      return;
    }
  }
}

// --- Health (Heart Rate) ---

static bool prv_update_heart_rate(void) {
  int prev_hr = s_heart_rate;
#ifdef PBL_HEALTH
  if (!s_settings.show_hr) {
    s_heart_rate = 0;
    return s_heart_rate != prev_hr;
  }
  time_t now = time(NULL);
  HealthValue val = 0;
  HealthServiceAccessibilityMask hr_avail =
      health_service_metric_accessible(HealthMetricHeartRateBPM, now, now);
  if (hr_avail & HealthServiceAccessibilityMaskAvailable) {
    val = health_service_peek_current_value(HealthMetricHeartRateBPM);
  }
  if (val <= 0) {
    HealthServiceAccessibilityMask raw_avail =
        health_service_metric_accessible(HealthMetricHeartRateRawBPM, now, now);
    if (raw_avail & HealthServiceAccessibilityMaskAvailable) {
      val = health_service_peek_current_value(HealthMetricHeartRateRawBPM);
    }
  }
  s_heart_rate = (val > 0) ? (int)val : 0;
#else
  s_heart_rate = 0;
#endif
  return s_heart_rate != prev_hr;
}

#ifdef PBL_HEALTH
static void prv_health_handler(HealthEventType event, void *context) {
  if (event == HealthEventHeartRateUpdate || event == HealthEventSignificantUpdate) {
    if (prv_update_heart_rate()) {
      layer_mark_dirty(s_canvas_layer);
    }
  }
}
#endif

// --- Drawing ---

static void prv_canvas_update_proc(Layer *layer, GContext *ctx) {
  GRect bounds = layer_get_unobstructed_bounds(layer);
  int w = bounds.size.w;
  int h = bounds.size.h;
  bool is_round = PBL_IF_ROUND_ELSE(true, false);
  bool is_small = (h < 180);

  // Fill background black
  graphics_context_set_fill_color(ctx, GColorBlack);
  graphics_fill_rect(ctx, bounds, 0, GCornerNone);

  time_t now = time(NULL);
  struct tm *t = localtime(&now);

  // Fonts scaled per screen size
  GFont date_font = fonts_get_system_font(is_small ? FONT_KEY_GOTHIC_14 : FONT_KEY_GOTHIC_18);
  GFont time_font = fonts_get_system_font(is_small ? FONT_KEY_LECO_32_BOLD_NUMBERS : FONT_KEY_LECO_38_BOLD_NUMBERS);
  GFont hr_font = fonts_get_system_font(is_small ? FONT_KEY_GOTHIC_14 : FONT_KEY_GOTHIC_18);
  GFont tick_font = fonts_get_system_font(is_small ? FONT_KEY_GOTHIC_14 : FONT_KEY_GOTHIC_18);
  GFont title_font = fonts_get_system_font(is_small ? FONT_KEY_GOTHIC_14_BOLD : FONT_KEY_GOTHIC_24_BOLD);
  GFont loc_font = fonts_get_system_font(is_small ? FONT_KEY_GOTHIC_14 : FONT_KEY_GOTHIC_18);

  // Format date ("Sun, May 5")
  char date_buf[24];
  strftime(date_buf, sizeof(date_buf), "%a, %b %e", t);

  // Format time ("20:51" or "8:51")
  char time_buf[12];
  if (clock_is_24h_style()) {
    strftime(time_buf, sizeof(time_buf), "%H:%M", t);
  } else {
    int hour12 = t->tm_hour % 12;
    if (hour12 == 0) hour12 = 12;
    snprintf(time_buf, sizeof(time_buf), "%d:%02d", hour12, t->tm_min);
  }

  // Round display top displacement
  GSize date_sz = graphics_text_layout_get_content_size(
      date_buf, date_font, GRect(0, 0, w, 40), GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter);
  int top_disp = is_round ? arc_min_displacement(h / 2, date_sz.w + 16) : 0;

  // Draw Date
  int date_y = bounds.origin.y + top_disp + (is_small ? 4 : 8);
  graphics_context_set_text_color(ctx, GColorWhite);
  graphics_draw_text(ctx, date_buf, date_font,
                     GRect(bounds.origin.x, date_y, w, 24),
                     GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);

  // Quiet Time indicator (crescent moon) in top-left when Pebble Quiet Time is active
  if (quiet_time_is_active()) {
    int qx = is_round ? (bounds.origin.x + w / 2 - date_sz.w / 2 - 14) : (bounds.origin.x + 10);
    int qy = date_y + 7;
    graphics_context_set_fill_color(ctx, PBL_IF_COLOR_ELSE(GColorLightGray, GColorWhite));
    graphics_fill_circle(ctx, GPoint(qx, qy), 5);
    graphics_context_set_fill_color(ctx, GColorBlack);
    graphics_fill_circle(ctx, GPoint(qx + 3, qy - 2), 4);
  }

  // Draw Time
  int time_y = date_y + (is_small ? 14 : 18);
  graphics_draw_text(ctx, time_buf, time_font,
                     GRect(bounds.origin.x, time_y, w, is_small ? 36 : 44),
                     GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);

  // Draw Heart Rate
  if (s_settings.show_hr && s_heart_rate > 0) {
    char hr_buf[16];
    snprintf(hr_buf, sizeof(hr_buf), "HR %d", s_heart_rate);
    int hr_y = time_y + (is_small ? 34 : 42);
    graphics_context_set_text_color(ctx, PBL_IF_COLOR_ELSE(GColorLightGray, GColorWhite));
    graphics_draw_text(ctx, hr_buf, hr_font,
                       GRect(bounds.origin.x, hr_y, w, 22),
                       GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);
  }

  // --- Arc Geometry ---
  // eventArcRadiusMultiplier = 3.0
  int arc_radius = (h * 3) / 2;
  int cx = bounds.origin.x + w / 2;
  int arc_top_y = bounds.origin.y + (h * (is_small ? 50 : 53)) / 100;
  int cy = arc_top_y + arc_radius;

  int32_t half_angle = arc_half_angle_trig(is_round);
  int32_t angle_left = -half_angle;
  int32_t angle_right = half_angle;
  int32_t angle_span = angle_right - angle_left;  // positive (2 * half_angle)

  // Baseline white arc
  graphics_context_set_antialiased(ctx, true);
  graphics_context_set_stroke_color(ctx, GColorWhite);
  graphics_context_set_stroke_width(ctx, is_small ? 2 : 3);
  GRect base_rect = GRect(cx - arc_radius, cy - arc_radius, 2 * arc_radius, 2 * arc_radius);
  graphics_draw_arc(ctx, base_rect, GOvalScaleModeFitCircle, angle_left, angle_right);

  // Time window
  int n_hours = s_settings.n_hours;
  int32_t window_secs = (int32_t)n_hours * 3600;
  int32_t pre_secs = (window_secs * NOW_OFFSET_NUM) / NOW_OFFSET_DEN;
  int32_t min_ts = (int32_t)now - pre_secs;
  int32_t max_ts = min_ts + window_secs;

  int current_idx = prv_get_current_event_index(now);

  // Event arcs stacked in concentric bands above baseline arc
  bool band_used[MAX_BANDS] = { false };
  int32_t band_end[MAX_BANDS] = { 0 };

  int band_step = is_small ? 5 : 7;
  int sel_width = is_small ? 4 : 6;
  int norm_width = is_small ? 2 : 3;

  for (int i = 0; i < s_event_count; i++) {
    const AgendaEvent *ev = &s_events[i];
    if (!prv_event_visible(ev, now)) {
      continue;
    }

    int32_t clamped_start = ev->start < min_ts ? min_ts : ev->start;
    int32_t clamped_end = ev->end > max_ts ? max_ts : ev->end;

    int32_t a_start = angle_left + (int32_t)(((int64_t)(clamped_start - min_ts) * angle_span) / window_secs);
    int32_t a_end = angle_left + (int32_t)(((int64_t)(clamped_end - min_ts) * angle_span) / window_secs);

    // Ensure at least 1 pixel-ish visibility for very short events
    if (a_end <= a_start) {
      a_end = a_start + (TRIG_MAX_ANGLE / 360);
    }

    // Find first free band (5-minute buffer)
    int band = 0;
    while (band < MAX_BANDS - 1 && band_used[band] && band_end[band] > ev->start - 5 * 60) {
      band++;
    }
    band_used[band] = true;
    band_end[band] = ev->end;

    int ev_r = arc_radius + (band + 1) * band_step;
    GRect ev_rect = GRect(cx - ev_r, cy - ev_r, 2 * ev_r, 2 * ev_r);

#if PBL_COLOR
    GColor ev_color = (ev->color_hex != 0) ? GColorFromHEX(ev->color_hex) : GColorPictonBlue;
    graphics_context_set_stroke_color(ctx, ev_color);
#else
    graphics_context_set_stroke_color(ctx, GColorWhite);
#endif
    graphics_context_set_stroke_width(ctx, (i == current_idx) ? sel_width : norm_width);
    graphics_draw_arc(ctx, ev_rect, GOvalScaleModeFitCircle, a_start, a_end);
  }

  // Hour tick marks and labels along the baseline arc
  graphics_context_set_stroke_color(ctx, GColorWhite);
  graphics_context_set_stroke_width(ctx, 1);
  graphics_context_set_text_color(ctx, GColorWhite);

  int hour_step = (n_hours > 12) ? 2 : 1;
  // First whole hour at or after min_ts
  int32_t secs_into_hour = t->tm_min * 60 + t->tm_sec;
  int32_t first_hour_ts = (int32_t)now - secs_into_hour;
  int hour_val = t->tm_hour;
  while (first_hour_ts < min_ts) {
    first_hour_ts += 3600;
    hour_val = (hour_val + 1) % 24;
  }

  int tick_len = is_small ? 5 : 8;
  for (int32_t ts = first_hour_ts; ts <= max_ts; ts += hour_step * 3600) {
    int32_t theta = angle_left + (int32_t)(((int64_t)(ts - min_ts) * angle_span) / window_secs);
    GPoint p1 = arc_point(cx, cy, arc_radius, theta);
    GPoint p2 = arc_point(cx, cy, arc_radius - tick_len, theta);
    graphics_draw_line(ctx, p1, p2);

    int disp_hour = hour_val;
    if (!clock_is_24h_style()) {
      disp_hour = disp_hour % 12;
      if (disp_hour == 0) disp_hour = 12;
    }
    char h_buf[4];
    snprintf(h_buf, sizeof(h_buf), "%d", disp_hour);
    int label_x = p2.x - 14;
    bool draw_label = true;
    if (is_round) {
      int chord_w = arc_max_width(w / 2, h - (p2.y - bounds.origin.y) - 16);
      int min_lx = cx - chord_w / 2;
      int max_lx = cx + chord_w / 2 - 28;
      if (label_x < min_lx || label_x > max_lx) {
        draw_label = false;
      }
    }
    if (draw_label) {
      graphics_draw_text(ctx, h_buf, tick_font,
                         GRect(label_x, p2.y, 28, 20),
                         GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);
    }

    hour_val = (hour_val + hour_step) % 24;
  }

  // "Now" marker line at nowOffset (10% from left) extending upward
  int32_t now_theta = angle_left + (angle_span * NOW_OFFSET_NUM) / NOW_OFFSET_DEN;
  GPoint now_p1 = arc_point(cx, cy, arc_radius, now_theta);
  GPoint now_p2 = arc_point(cx, cy, arc_radius + (is_small ? 22 : 34), now_theta);
  graphics_context_set_stroke_color(ctx, GColorWhite);
  graphics_context_set_stroke_width(ctx, 1);
  graphics_draw_line(ctx, now_p1, now_p2);

  // --- Bottom Event Info ---
  int info_top = arc_top_y + tick_len + (is_small ? 18 : 22);
  int info_bottom = bounds.origin.y + h - (is_round ? top_disp + 22 : 4);
  int info_h = info_bottom - info_top;

  if (current_idx >= 0 && info_h > 16) {
    const AgendaEvent *ev = &s_events[current_idx];
    bool has_loc = (ev->location[0] != '\0');
    int loc_h = has_loc ? (is_small ? 16 : 22) : 0;
    int title_h = info_h - loc_h - (has_loc ? 2 : 0);

    int avail_w = is_round ? arc_max_width(w / 2, h - (info_bottom - bounds.origin.y)) : (w - 12);
    if (avail_w < w / 2) avail_w = w / 2;
    if (avail_w > w - 8) avail_w = w - 8;
    int info_x = bounds.origin.x + (w - avail_w) / 2;

    if (ev->title[0] != '\0' && title_h > 0) {
      graphics_context_set_text_color(ctx, GColorWhite);
      graphics_draw_text(ctx, ev->title, title_font,
                         GRect(info_x, info_top, avail_w, title_h),
                         GTextOverflowModeWordWrap, GTextAlignmentCenter, NULL);
    }

    if (has_loc) {
      graphics_context_set_text_color(ctx, PBL_IF_COLOR_ELSE(GColorDarkGray, GColorWhite));
      graphics_draw_text(ctx, ev->location, loc_font,
                         GRect(info_x, info_bottom - loc_h, avail_w, loc_h),
                         GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);
    }
  } else if (s_event_count == 0 && info_h > 16) {
    graphics_context_set_text_color(ctx, PBL_IF_COLOR_ELSE(GColorLightGray, GColorWhite));
    graphics_draw_text(ctx, "No upcoming events", loc_font,
                       GRect(bounds.origin.x + 12, info_top + 6, w - 24, 24),
                       GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);
  }
}

// --- Services & AppMessage ---

static bool prv_is_in_quiet_hours(int hour) {
  uint8_t start = s_settings.quiet_start_hour;
  uint8_t end = s_settings.quiet_end_hour;
  if (start == end) {
    return false;
  }
  if (start < end) {
    return hour >= start && hour < end;
  }
  return hour >= start || hour < end;
}

static void prv_beep_timer_cb(void *context) {
  s_beep_timer = NULL;
  if (s_beeps_remaining <= 0 || speaker_is_muted()) {
    s_beeps_remaining = 0;
    return;
  }
  speaker_set_volume(s_active_beep.volume);
  speaker_play_tone(s_active_beep.pitch_hz, s_active_beep.duration_ms,
                    s_active_beep.volume, SpeakerWaveformSquare);
  s_beeps_remaining--;
  if (s_beeps_remaining > 0) {
    s_beep_timer = app_timer_register(s_active_beep.duration_ms + 120, prv_beep_timer_cb, NULL);
  }
}

static void prv_play_beeps(const BeepPattern *pattern) {
  if (s_beep_timer) {
    app_timer_cancel(s_beep_timer);
    s_beep_timer = NULL;
  }
  if (speaker_is_muted()) {
    s_beeps_remaining = 0;
    return;
  }
  s_active_beep = *pattern;
  s_beeps_remaining = s_active_beep.count;
  prv_beep_timer_cb(NULL);
}

static void prv_tick_handler(struct tm *tick_time, TimeUnits units_changed) {
  int slot = tick_time->tm_hour * 60 + tick_time->tm_min;
  if (slot != s_last_beep_slot) {
    bool is_hourly = s_settings.hourly_beep && (tick_time->tm_min == 0);
    bool is_sub = (s_settings.sub_beep_interval > 0) &&
                  (tick_time->tm_min != 0) &&
                  (tick_time->tm_min % s_settings.sub_beep_interval == 0);
    if (is_hourly || is_sub) {
      s_last_beep_slot = slot;
      if (!prv_is_in_quiet_hours(tick_time->tm_hour) && !quiet_time_is_active()) {
        if (is_hourly) {
          BeepPattern hourly = {
            .volume = s_settings.beep_volume,
            .pitch_hz = s_settings.beep_pitch_hz,
            .count = s_settings.beep_count,
            .duration_ms = s_settings.beep_duration_ms,
          };
          prv_play_beeps(&hourly);
        } else {
          prv_play_beeps(&s_settings.sub_pattern);
        }
      }
    }
  }
  prv_update_heart_rate();
  layer_mark_dirty(s_canvas_layer);
}

static void prv_set_active_hr_mode(bool active) {
#ifdef PBL_HEALTH
  if (s_settings.show_hr) {
    health_service_set_heart_rate_sample_period(active ? 1 : 0);
  } else {
    health_service_set_heart_rate_sample_period(0);
  }
#endif
}

static void prv_backlight_handler(bool on) {
  prv_set_active_hr_mode(on);
  if (on && prv_update_heart_rate()) {
    layer_mark_dirty(s_canvas_layer);
  }
}

static void prv_accel_tap_handler(AccelAxisType axis, int32_t direction) {
  if (!s_settings.accel_tap) {
    return;
  }
  time_t sec = 0;
  uint16_t ms = 0;
  time_ms(&sec, &ms);
  int64_t now_ms = (int64_t)sec * 1000 + ms;
  int64_t prev_ms = (int64_t)s_last_tap_sec * 1000 + s_last_tap_ms;
  if (now_ms - prev_ms < 400) {
    return;
  }
  s_last_tap_sec = sec;
  s_last_tap_ms = ms;

  prv_cycle_event(direction >= 0 ? 1 : -1);
  layer_mark_dirty(s_canvas_layer);
}

static void prv_unobstructed_change(AnimationProgress progress, void *context) {
  layer_mark_dirty(s_canvas_layer);
}

static void prv_inbox_received_handler(DictionaryIterator *iter, void *context) {
  bool settings_changed = false;

  Tuple *n_hours_t = dict_find(iter, MESSAGE_KEY_N_HOURS);
  if (n_hours_t) {
    int val = n_hours_t->value->int32;
    if (val >= 4 && val <= 24) {
      s_settings.n_hours = (uint8_t)val;
      settings_changed = true;
    }
  }

  Tuple *all_day_t = dict_find(iter, MESSAGE_KEY_SHOW_ALL_DAY);
  if (all_day_t) {
    s_settings.show_all_day = (all_day_t->value->int32 != 0);
    settings_changed = true;
  }

  Tuple *show_hr_t = dict_find(iter, MESSAGE_KEY_SHOW_HR);
  if (show_hr_t) {
    s_settings.show_hr = (show_hr_t->value->int32 != 0);
    prv_update_heart_rate();
    settings_changed = true;
  }

  Tuple *accel_tap_t = dict_find(iter, MESSAGE_KEY_ACCEL_TAP);
  if (accel_tap_t) {
    s_settings.accel_tap = (accel_tap_t->value->int32 != 0);
    settings_changed = true;
  }

  Tuple *hourly_beep_t = dict_find(iter, MESSAGE_KEY_HOURLY_BEEP);
  if (hourly_beep_t) {
    s_settings.hourly_beep = (hourly_beep_t->value->int32 != 0);
    settings_changed = true;
  }

  Tuple *quiet_start_t = dict_find(iter, MESSAGE_KEY_QUIET_START_HOUR);
  if (quiet_start_t) {
    int val = quiet_start_t->value->int32;
    if (val >= 0 && val <= 23) {
      s_settings.quiet_start_hour = (uint8_t)val;
      settings_changed = true;
    }
  }

  Tuple *quiet_end_t = dict_find(iter, MESSAGE_KEY_QUIET_END_HOUR);
  if (quiet_end_t) {
    int val = quiet_end_t->value->int32;
    if (val >= 0 && val <= 23) {
      s_settings.quiet_end_hour = (uint8_t)val;
      settings_changed = true;
    }
  }

  Tuple *beep_vol_t = dict_find(iter, MESSAGE_KEY_BEEP_VOLUME);
  if (beep_vol_t) {
    int val = beep_vol_t->value->int32;
    if (val >= 0 && val <= 100) {
      s_settings.beep_volume = (uint8_t)val;
      settings_changed = true;
    }
  }

  Tuple *beep_pitch_t = dict_find(iter, MESSAGE_KEY_BEEP_PITCH_HZ);
  if (beep_pitch_t) {
    int val = beep_pitch_t->value->int32;
    if (val >= 200 && val <= 5000) {
      s_settings.beep_pitch_hz = (uint16_t)val;
      settings_changed = true;
    }
  }

  Tuple *beep_count_t = dict_find(iter, MESSAGE_KEY_BEEP_COUNT);
  if (beep_count_t) {
    int val = beep_count_t->value->int32;
    if (val >= 1 && val <= 5) {
      s_settings.beep_count = (uint8_t)val;
      settings_changed = true;
    }
  }

  Tuple *beep_dur_t = dict_find(iter, MESSAGE_KEY_BEEP_DURATION_MS);
  if (beep_dur_t) {
    int val = beep_dur_t->value->int32;
    if (val >= 10 && val <= 1000) {
      s_settings.beep_duration_ms = (uint16_t)val;
      settings_changed = true;
    }
  }

  Tuple *sub_int_t = dict_find(iter, MESSAGE_KEY_SUB_BEEP_INTERVAL);
  if (sub_int_t) {
    int val = sub_int_t->value->int32;
    if (val == 0 || val == 15 || val == 30) {
      s_settings.sub_beep_interval = (uint8_t)val;
      settings_changed = true;
    }
  }

  Tuple *sub_vol_t = dict_find(iter, MESSAGE_KEY_SUB_BEEP_VOLUME);
  if (sub_vol_t) {
    int val = sub_vol_t->value->int32;
    if (val >= 0 && val <= 100) {
      s_settings.sub_pattern.volume = (uint8_t)val;
      settings_changed = true;
    }
  }

  Tuple *sub_pitch_t = dict_find(iter, MESSAGE_KEY_SUB_BEEP_PITCH_HZ);
  if (sub_pitch_t) {
    int val = sub_pitch_t->value->int32;
    if (val >= 200 && val <= 5000) {
      s_settings.sub_pattern.pitch_hz = (uint16_t)val;
      settings_changed = true;
    }
  }

  Tuple *sub_count_t = dict_find(iter, MESSAGE_KEY_SUB_BEEP_COUNT);
  if (sub_count_t) {
    int val = sub_count_t->value->int32;
    if (val >= 1 && val <= 5) {
      s_settings.sub_pattern.count = (uint8_t)val;
      settings_changed = true;
    }
  }

  Tuple *sub_dur_t = dict_find(iter, MESSAGE_KEY_SUB_BEEP_DURATION_MS);
  if (sub_dur_t) {
    int val = sub_dur_t->value->int32;
    if (val >= 10 && val <= 1000) {
      s_settings.sub_pattern.duration_ms = (uint16_t)val;
      settings_changed = true;
    }
  }

  Tuple *preview_t = dict_find(iter, MESSAGE_KEY_PREVIEW_BEEP);
  if (preview_t) {
    if (preview_t->value->int32 == 1) {
      BeepPattern hourly = {
        .volume = s_settings.beep_volume,
        .pitch_hz = s_settings.beep_pitch_hz,
        .count = s_settings.beep_count,
        .duration_ms = s_settings.beep_duration_ms,
      };
      prv_play_beeps(&hourly);
    } else if (preview_t->value->int32 == 2) {
      prv_play_beeps(&s_settings.sub_pattern);
    }
  }

  if (settings_changed) {
    prv_save_settings();
  }

  // Event sync payload
  Tuple *ev_count_t = dict_find(iter, MESSAGE_KEY_EVENT_COUNT);
  if (ev_count_t) {
    int total = ev_count_t->value->int32;
    if (total <= 0) {
      s_event_count = 0;
      s_selected_event_idx = -1;
      prv_save_events();
      layer_mark_dirty(s_canvas_layer);
      return;
    }
    if (total > MAX_EVENTS) {
      total = MAX_EVENTS;
    }

    Tuple *ev_idx_t = dict_find(iter, MESSAGE_KEY_EVENT_INDEX);
    if (ev_idx_t) {
      int idx = ev_idx_t->value->int32;
      if (idx >= 0 && idx < total) {
        AgendaEvent *ev = &s_events[idx];
        memset(ev, 0, sizeof(AgendaEvent));

        Tuple *start_t = dict_find(iter, MESSAGE_KEY_EVENT_START);
        Tuple *end_t = dict_find(iter, MESSAGE_KEY_EVENT_END);
        Tuple *color_t = dict_find(iter, MESSAGE_KEY_EVENT_COLOR);
        Tuple *allday_t = dict_find(iter, MESSAGE_KEY_EVENT_ALL_DAY);
        Tuple *title_t = dict_find(iter, MESSAGE_KEY_EVENT_TITLE);
        Tuple *loc_t = dict_find(iter, MESSAGE_KEY_EVENT_LOCATION);

        if (start_t) ev->start = start_t->value->int32;
        if (end_t) ev->end = end_t->value->int32;
        if (color_t) ev->color_hex = (uint32_t)color_t->value->int32;
        if (allday_t) ev->all_day = (allday_t->value->int32 != 0);
        if (title_t) {
          snprintf(ev->title, sizeof(ev->title), "%s", title_t->value->cstring);
        }
        if (loc_t) {
          snprintf(ev->location, sizeof(ev->location), "%s", loc_t->value->cstring);
        }

        s_event_count = idx + 1;
        s_selected_event_idx = -1;
        layer_mark_dirty(s_canvas_layer);

        if (idx + 1 >= total) {
          prv_save_events();
        }
      }
    }
  } else if (settings_changed) {
    layer_mark_dirty(s_canvas_layer);
  }
}

// --- Window Lifecycle ---

static void prv_window_load(Window *window) {
  Layer *window_layer = window_get_root_layer(window);
  GRect bounds = layer_get_bounds(window_layer);

  s_canvas_layer = layer_create(bounds);
  layer_set_update_proc(s_canvas_layer, prv_canvas_update_proc);
  layer_add_child(window_layer, s_canvas_layer);

  UnobstructedAreaHandlers handlers = {
    .change = prv_unobstructed_change,
  };
  unobstructed_area_service_subscribe(handlers, NULL);
}

static void prv_window_unload(Window *window) {
  unobstructed_area_service_unsubscribe();
  layer_destroy(s_canvas_layer);
}

static void prv_init(void) {
  prv_load_persisted_data();
  prv_update_heart_rate();

  time_t now = time(NULL);
  struct tm *t = localtime(&now);
  if (t) {
    s_last_beep_slot = t->tm_hour * 60 + t->tm_min;
  }

  s_window = window_create();
  window_set_background_color(s_window, GColorBlack);
  window_set_window_handlers(s_window, (WindowHandlers) {
    .load = prv_window_load,
    .unload = prv_window_unload,
  });
  window_stack_push(s_window, true);

  tick_timer_service_subscribe(MINUTE_UNIT, prv_tick_handler);
  prv_set_active_hr_mode(light_is_on());
  backlight_service_subscribe(prv_backlight_handler);
  accel_tap_service_subscribe(prv_accel_tap_handler);
#ifdef PBL_HEALTH
  health_service_events_subscribe(prv_health_handler, NULL);
#endif

  app_message_register_inbox_received(prv_inbox_received_handler);
  app_message_open(512, 64);
}

static void prv_deinit(void) {
  if (s_beep_timer) {
    app_timer_cancel(s_beep_timer);
    s_beep_timer = NULL;
  }
#ifdef PBL_HEALTH
  health_service_set_heart_rate_sample_period(0);
  health_service_events_unsubscribe();
#endif
  backlight_service_unsubscribe();
  accel_tap_service_unsubscribe();
  tick_timer_service_unsubscribe();
  window_destroy(s_window);
}

int main(void) {
  prv_init();
  app_event_loop();
  prv_deinit();
}
