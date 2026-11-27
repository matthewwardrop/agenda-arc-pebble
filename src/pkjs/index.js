var configPage = require('./config');

var STORAGE_KEY = 'agenda_arc_config_v2';
var MAX_EVENTS = 24;

var CALENDAR_PALETTE = [
  0x039BE5, // Light Blue
  0x33B679, // Sage Green
  0xD50000, // Tomato Red
  0xF6BF26, // Banana Yellow
  0x8E24AA, // Grape Purple
  0xE67C73, // Flamingo
  0x0B8043, // Basil Green
  0xF4511E  // Tangerine
];

var subscription = null;
var latestInstances = [];
var lastValidUntilMs = 0;
var syncGeneration = 0;

function loadConfig() {
  try {
    var raw = localStorage.getItem(STORAGE_KEY);
    if (raw) {
      return JSON.parse(raw);
    }
  } catch (e) {
    console.log('Failed to load config: ' + e);
  }
  return {
    nHours: 8,
    showAllDay: false,
    showHr: true,
    accelTap: true,
    hourlyBeep: false,
    quietStartHour: 22,
    quietEndHour: 8,
    beepVolume: 80,
    beepPitchHz: 2000,
    beepCount: 1,
    beepDurationMs: 150,
    subBeepInterval: 0,
    subBeepVolume: 60,
    subBeepPitchHz: 1500,
    subBeepCount: 1,
    subBeepDurationMs: 60
  };
}

function saveConfig(cfg) {
  try {
    localStorage.setItem(STORAGE_KEY, JSON.stringify(cfg));
  } catch (e) {
    console.log('Failed to save config: ' + e);
  }
}

function colorForCalendar(name) {
  if (!name) return CALENDAR_PALETTE[0];
  var hash = 0;
  for (var i = 0; i < name.length; i++) {
    hash = ((hash << 5) - hash + name.charCodeAt(i)) | 0;
  }
  var idx = Math.abs(hash) % CALENDAR_PALETTE.length;
  return CALENDAR_PALETTE[idx];
}

function textProp(prop) {
  if (!prop) return '';
  if (prop.shortText && prop.shortText.text) return prop.shortText.text;
  if (prop.longText && prop.longText.text) return prop.longText.text;
  return '';
}

function buildSettingsFields(cfg, msg) {
  msg.N_HOURS = cfg.nHours || 8;
  msg.SHOW_ALL_DAY = cfg.showAllDay ? 1 : 0;
  msg.SHOW_HR = cfg.showHr !== false ? 1 : 0;
  msg.ACCEL_TAP = cfg.accelTap !== false ? 1 : 0;
  msg.HOURLY_BEEP = cfg.hourlyBeep ? 1 : 0;
  msg.QUIET_START_HOUR = (typeof cfg.quietStartHour === 'number') ? cfg.quietStartHour : 22;
  msg.QUIET_END_HOUR = (typeof cfg.quietEndHour === 'number') ? cfg.quietEndHour : 8;
  msg.BEEP_VOLUME = (typeof cfg.beepVolume === 'number') ? cfg.beepVolume : 80;
  msg.BEEP_PITCH_HZ = (typeof cfg.beepPitchHz === 'number') ? cfg.beepPitchHz : 2000;
  msg.BEEP_COUNT = (typeof cfg.beepCount === 'number') ? cfg.beepCount : 1;
  msg.BEEP_DURATION_MS = (typeof cfg.beepDurationMs === 'number') ? cfg.beepDurationMs : 150;
  msg.SUB_BEEP_INTERVAL = (typeof cfg.subBeepInterval === 'number') ? cfg.subBeepInterval : 0;
  msg.SUB_BEEP_VOLUME = (typeof cfg.subBeepVolume === 'number') ? cfg.subBeepVolume : 60;
  msg.SUB_BEEP_PITCH_HZ = (typeof cfg.subBeepPitchHz === 'number') ? cfg.subBeepPitchHz : 1500;
  msg.SUB_BEEP_COUNT = (typeof cfg.subBeepCount === 'number') ? cfg.subBeepCount : 1;
  msg.SUB_BEEP_DURATION_MS = (typeof cfg.subBeepDurationMs === 'number') ? cfg.subBeepDurationMs : 60;
  return msg;
}

function sendSettings(cfg, previewBeep, callback) {
  var msg = buildSettingsFields(cfg, { PREVIEW_BEEP: previewBeep || 0 });
  Pebble.sendAppMessage(msg, function() {
    if (callback) callback();
  }, function(e) {
    console.log('Failed to send settings: ' + JSON.stringify(e));
    if (callback) callback();
  });
}

function sendEventsToWatch(events, cfg) {
  var gen = ++syncGeneration;
  var total = Math.min(events.length, MAX_EVENTS);
  if (total === 0) {
    Pebble.sendAppMessage(buildSettingsFields(cfg, { EVENT_COUNT: 0 }));
    return;
  }

  function sendNext(idx, retriesLeft) {
    if (gen !== syncGeneration || idx >= total) return;
    var ev = events[idx];
    var msg = {
      EVENT_COUNT: total,
      EVENT_INDEX: idx,
      EVENT_START: ev.start,
      EVENT_END: ev.end,
      EVENT_COLOR: ev.color,
      EVENT_ALL_DAY: ev.allDay ? 1 : 0,
      EVENT_TITLE: (ev.title || '').slice(0, 63),
      EVENT_LOCATION: (ev.location || '').slice(0, 47)
    };
    if (idx === 0) {
      buildSettingsFields(cfg, msg);
    }
    Pebble.sendAppMessage(msg, function() {
      sendNext(idx + 1, 2);
    }, function(e) {
      console.log('Failed to send event ' + idx + ': ' + JSON.stringify(e));
      if (retriesLeft > 0) {
        setTimeout(function() { sendNext(idx, retriesLeft - 1); }, 100);
      }
    });
  }

  sendNext(0, 2);
}

function pushCurrentEvents() {
  var cfg = loadConfig();
  var now = Math.floor(Date.now() / 1000);
  var nHours = cfg.nHours || 8;
  var windowStart = now - 2 * 3600;
  var windowEnd = now + nHours * 3600;

  var events = [];
  for (var i = 0; i < latestInstances.length; i++) {
    var inst = latestInstances[i];
    var props = inst.properties || {};
    var title = textProp(props.name);
    var allDay = !!(props.all_day && props.all_day.boolean && props.all_day.boolean.value);
    if (!cfg.showAllDay && allDay) {
      console.log('Skip allDay: ' + title);
      continue;
    }

    var startTs = props.starts_at && props.starts_at.timestamp ? props.starts_at.timestamp.value : null;
    if (startTs === null) {
      console.log('Skip no starts_at: ' + title);
      continue;
    }
    var endTs = props.ends_at && props.ends_at.timestamp ? props.ends_at.timestamp.value : (startTs + 3600);

    if (endTs < windowStart || startTs > windowEnd) {
      console.log('Skip window: ' + title + ' (' + startTs + '..' + endTs + ')');
      continue;
    }

    events.push({
      title: title,
      location: textProp(props.location),
      start: startTs,
      end: endTs,
      allDay: allDay,
      color: colorForCalendar(textProp(props.calendar))
    });
  }

  events.sort(function(a, b) {
    return a.start - b.start;
  });

  // Deduplicate identical events (e.g., if plugin emits duplicates)
  var deduped = [];
  var seen = {};
  for (var d = 0; d < events.length; d++) {
    var key = events[d].start + '|' + events[d].end + '|' + events[d].title;
    if (!seen[key]) {
      seen[key] = true;
      deduped.push(events[d]);
    }
  }

  console.log('Calendar sync: ' + latestInstances.length + ' raw -> ' + deduped.length + ' sending');
  sendEventsToWatch(deduped, cfg);
}

function subscribeCalendar() {
  if (subscription) {
    subscription.unsubscribe();
    subscription = null;
  }

  if (typeof Pebble.subscribeToSource !== 'function') {
    console.log('Pebble.subscribeToSource is not available in this runtime.');
    return;
  }

  subscription = Pebble.subscribeToSource({
    category: 'calendar',
    item: 'event',
    properties: ['name', 'location', 'starts_at', 'ends_at', 'all_day', 'calendar'],
    onData: function(envelope) {
      latestInstances = (envelope && envelope.instances) ? envelope.instances : [];
      lastValidUntilMs = (envelope && envelope.validUntilMs) ? envelope.validUntilMs : 0;
      pushCurrentEvents();
    },
    onError: function(err) {
      console.log('Calendar plugin error: ' + (err && err.code));
      var now = Math.floor(Date.now() / 1000);
      if (err && err.code === 'PERMISSION_DENIED') {
        sendEventsToWatch([{
          title: 'Calendar permission needed',
          location: 'Grant access in Pebble App',
          start: now,
          end: now + 3600,
          allDay: false,
          color: 0xD50000
        }]);
      } else {
        latestInstances = [];
        pushCurrentEvents();
      }
    }
  });
}

Pebble.addEventListener('ready', function() {
  subscribeCalendar();
  setInterval(function() {
    if (lastValidUntilMs && Date.now() >= lastValidUntilMs) {
      subscribeCalendar();
    } else if (latestInstances.length > 0) {
      pushCurrentEvents();
    }
  }, 15 * 60 * 1000);
});

Pebble.addEventListener('showConfiguration', function() {
  var cfg = loadConfig();
  Pebble.openURL(configPage.buildConfigUrl(cfg));
});

Pebble.addEventListener('webviewclosed', function(e) {
  if (!e || !e.response || e.response === 'CANCELLED') {
    return;
  }
  try {
    var oldCfg = loadConfig();
    var newCfg = JSON.parse(decodeURIComponent(e.response));
    var previewMode = 0;
    if (newCfg.subBeepInterval > 0 && (
      !oldCfg.subBeepInterval ||
      newCfg.subBeepInterval !== oldCfg.subBeepInterval ||
      newCfg.subBeepVolume !== oldCfg.subBeepVolume ||
      newCfg.subBeepPitchHz !== oldCfg.subBeepPitchHz ||
      newCfg.subBeepCount !== oldCfg.subBeepCount ||
      newCfg.subBeepDurationMs !== oldCfg.subBeepDurationMs
    )) {
      previewMode = 2;
    } else if (newCfg.hourlyBeep && (
      !oldCfg.hourlyBeep ||
      newCfg.beepVolume !== oldCfg.beepVolume ||
      newCfg.beepPitchHz !== oldCfg.beepPitchHz ||
      newCfg.beepCount !== oldCfg.beepCount ||
      newCfg.beepDurationMs !== oldCfg.beepDurationMs
    )) {
      previewMode = 1;
    }
    saveConfig(newCfg);
    sendSettings(newCfg, previewMode, function() {
      pushCurrentEvents();
    });
  } catch (err) {
    console.log('Failed to parse config response: ' + err);
  }
});

Pebble.addEventListener('appmessage', function(e) {
  if (e && e.payload && e.payload.REQUEST_SYNC) {
    pushCurrentEvents();
  }
});
