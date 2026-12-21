// Timezones offered on the setup page. ESPHome parses POSIX TZ strings only at
// build time, so the runtime choice is a fixed table of pre-parsed rules.
// Offsets follow POSIX: seconds WEST of UTC (US Central standard = +21600).
#pragma once

#include <cstddef>
#include <cstdint>

namespace cqcore {

struct TzRule {
  uint8_t month;  // 0 = no DST
  uint8_t week;   // 1..5 (5 = last)
  uint8_t dow;    // 0 = Sunday
  int32_t time_s;
};

struct TzEntry {
  const char *id;     // IANA name, also the NVS value
  const char *label;  // shown on the setup page
  int32_t std_offset;
  int32_t dst_offset;
  TzRule start;
  TzRule end;
};

// US rule: second Sunday of March to first Sunday of November, 02:00 local.
// EU rule: last Sunday of March 01:00 UTC to last Sunday of October 01:00 UTC.
inline constexpr TzEntry TIMEZONES[] = {
    {"America/New_York", "US Eastern", 18000, 14400, {3, 2, 0, 7200}, {11, 1, 0, 7200}},
    {"America/Chicago", "US Central", 21600, 18000, {3, 2, 0, 7200}, {11, 1, 0, 7200}},
    {"America/Denver", "US Mountain", 25200, 21600, {3, 2, 0, 7200}, {11, 1, 0, 7200}},
    {"America/Phoenix", "Arizona (no DST)", 25200, 25200, {0, 0, 0, 0}, {0, 0, 0, 0}},
    {"America/Los_Angeles", "US Pacific", 28800, 25200, {3, 2, 0, 7200}, {11, 1, 0, 7200}},
    {"America/Anchorage", "Alaska", 32400, 28800, {3, 2, 0, 7200}, {11, 1, 0, 7200}},
    {"Pacific/Honolulu", "Hawaii", 36000, 36000, {0, 0, 0, 0}, {0, 0, 0, 0}},
    {"UTC", "UTC", 0, 0, {0, 0, 0, 0}, {0, 0, 0, 0}},
    {"Europe/London", "UK / Ireland", 0, -3600, {3, 5, 0, 3600}, {10, 5, 0, 7200}},
    {"Europe/Berlin", "Central Europe", -3600, -7200, {3, 5, 0, 7200}, {10, 5, 0, 10800}},
    {"Asia/Kolkata", "India", -19800, -19800, {0, 0, 0, 0}, {0, 0, 0, 0}},
    {"Asia/Tokyo", "Japan", -32400, -32400, {0, 0, 0, 0}, {0, 0, 0, 0}},
    {"Australia/Sydney", "Australia East", -36000, -39600, {10, 1, 0, 7200}, {4, 1, 0, 10800}},
};
inline constexpr size_t TIMEZONE_COUNT = sizeof(TIMEZONES) / sizeof(TIMEZONES[0]);

inline int find_timezone(const char *id) {
  for (size_t i = 0; i < TIMEZONE_COUNT; i++) {
    const char *a = TIMEZONES[i].id;
    const char *b = id;
    while (*a && *a == *b) {
      a++;
      b++;
    }
    if (*a == '\0' && *b == '\0')
      return (int) i;
  }
  return -1;
}

}  // namespace cqcore
