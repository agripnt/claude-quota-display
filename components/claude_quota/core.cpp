#include "core.h"

#include <ArduinoJson.h>

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace cqcore {

// ------------------------------------------------------------------ OAuth --

static inline uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

void sha256(const uint8_t *data, size_t len, uint8_t out[32]) {
  static const uint32_t K[64] = {
      0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
      0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
      0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
      0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
      0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
      0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
      0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
      0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
  uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  std::vector<uint8_t> m(data, data + len);
  uint64_t bits = (uint64_t) len * 8;
  m.push_back(0x80);
  while (m.size() % 64 != 56)
    m.push_back(0);
  for (int i = 7; i >= 0; i--)
    m.push_back((uint8_t) (bits >> (8 * i)));
  for (size_t off = 0; off < m.size(); off += 64) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++)
      w[i] = (uint32_t(m[off + 4 * i]) << 24) | (uint32_t(m[off + 4 * i + 1]) << 16) |
             (uint32_t(m[off + 4 * i + 2]) << 8) | m[off + 4 * i + 3];
    for (int i = 16; i < 64; i++) {
      uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
      uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; i++) {
      uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
      uint32_t ch = (e & f) ^ (~e & g);
      uint32_t t1 = hh + S1 + ch + K[i] + w[i];
      uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
      uint32_t mj = (a & b) ^ (a & c) ^ (b & c);
      uint32_t t2 = S0 + mj;
      hh = g;
      g = f;
      f = e;
      e = d + t1;
      d = c;
      c = b;
      b = a;
      a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
  }
  for (int i = 0; i < 8; i++) {
    out[4 * i] = (uint8_t) (h[i] >> 24);
    out[4 * i + 1] = (uint8_t) (h[i] >> 16);
    out[4 * i + 2] = (uint8_t) (h[i] >> 8);
    out[4 * i + 3] = (uint8_t) h[i];
  }
}

std::string pkce_challenge(const std::string &verifier) {
  uint8_t d[32];
  sha256((const uint8_t *) verifier.data(), verifier.size(), d);
  return b64url(d, sizeof(d));
}

std::string b64url(const uint8_t *data, size_t len) {
  static const char *ALPHABET = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
  std::string out;
  out.reserve((len * 4 + 2) / 3);
  size_t i = 0;
  for (; i + 2 < len; i += 3) {
    uint32_t v = (uint32_t(data[i]) << 16) | (uint32_t(data[i + 1]) << 8) | data[i + 2];
    out += ALPHABET[(v >> 18) & 63];
    out += ALPHABET[(v >> 12) & 63];
    out += ALPHABET[(v >> 6) & 63];
    out += ALPHABET[v & 63];
  }
  if (len - i == 1) {
    uint32_t v = uint32_t(data[i]) << 16;
    out += ALPHABET[(v >> 18) & 63];
    out += ALPHABET[(v >> 12) & 63];
  } else if (len - i == 2) {
    uint32_t v = (uint32_t(data[i]) << 16) | (uint32_t(data[i + 1]) << 8);
    out += ALPHABET[(v >> 18) & 63];
    out += ALPHABET[(v >> 12) & 63];
    out += ALPHABET[(v >> 6) & 63];
  }
  return out;
}

std::string url_encode(const std::string &s) {
  static const char *HEX = "0123456789ABCDEF";
  std::string out;
  out.reserve(s.size() * 3);
  for (unsigned char c : s) {
    if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
      out += char(c);
    } else {
      out += '%';
      out += HEX[c >> 4];
      out += HEX[c & 15];
    }
  }
  return out;
}

std::string build_authorize_url(const std::string &challenge, const std::string &state, const std::string &scopes) {
  // Parameter order and values as in ha-claude-usage build_authorize_url().
  std::string u = OAUTH_AUTHORIZE_URL;
  u += "?code=true";
  u += "&client_id=";
  u += url_encode(OAUTH_CLIENT_ID);
  u += "&response_type=code";
  u += "&redirect_uri=";
  u += url_encode(OAUTH_REDIRECT_URI);
  u += "&scope=";
  u += url_encode(scopes);
  u += "&code_challenge=";
  u += url_encode(challenge);
  u += "&code_challenge_method=S256";
  u += "&state=";
  u += url_encode(state);
  return u;
}

static std::string trim(const std::string &s) {
  size_t a = 0, b = s.size();
  while (a < b && std::isspace((unsigned char) s[a]))
    a++;
  while (b > a && std::isspace((unsigned char) s[b - 1]))
    b--;
  return s.substr(a, b - a);
}

static int hexval(char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  return -1;
}

static std::string url_decode(const std::string &s) {
  std::string out;
  for (size_t i = 0; i < s.size(); i++) {
    if (s[i] == '%' && i + 2 < s.size() && hexval(s[i + 1]) >= 0 && hexval(s[i + 2]) >= 0) {
      out += char(hexval(s[i + 1]) * 16 + hexval(s[i + 2]));
      i += 2;
    } else if (s[i] == '+') {
      out += ' ';
    } else {
      out += s[i];
    }
  }
  return out;
}

static std::string query_value(const std::string &query, const char *key) {
  std::string k = std::string(key) + "=";
  size_t pos = 0;
  while (pos < query.size()) {
    size_t end = query.find_first_of("&#", pos);
    if (end == std::string::npos)
      end = query.size();
    if (query.compare(pos, k.size(), k) == 0)
      return url_decode(query.substr(pos + k.size(), end - pos - k.size()));
    pos = end + 1;
  }
  return {};
}

bool parse_pasted_code(const std::string &pasted_in, std::string &code, std::string &state) {
  std::string pasted = trim(pasted_in);
  code.clear();
  state.clear();
  if (pasted.empty())
    return false;
  if (pasted.find("code=") != std::string::npos) {
    size_t q = pasted.find('?');
    std::string query = q == std::string::npos ? pasted : pasted.substr(q + 1);
    code = query_value(query, "code");
    state = query_value(query, "state");
  } else {
    size_t h = pasted.find('#');
    if (h != std::string::npos) {
      code = pasted.substr(0, h);
      state = pasted.substr(h + 1);
    } else {
      code = pasted;
    }
  }
  code = trim(code);
  state = trim(state);
  // A code never contains whitespace; refuse obviously wrong pastes.
  for (char c : code)
    if (std::isspace((unsigned char) c))
      return false;
  return !code.empty() && code.size() < 512 && state.size() < 256;
}

bool safe_equals(const std::string &a, const std::string &b) {
  if (a.size() != b.size())
    return false;
  unsigned char diff = 0;
  for (size_t i = 0; i < a.size(); i++)
    diff |= (unsigned char) (a[i] ^ b[i]);
  return diff == 0;
}

// --------------------------------------------------------------- tokens --

uint32_t crc32(const uint8_t *data, size_t len) {
  uint32_t c = 0xFFFFFFFFu;
  for (size_t i = 0; i < len; i++) {
    c ^= data[i];
    for (int k = 0; k < 8; k++)
      c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
  }
  return ~c;
}

static void put_u16(std::vector<uint8_t> &v, uint16_t x) {
  v.push_back(x & 0xFF);
  v.push_back(x >> 8);
}
static void put_u32(std::vector<uint8_t> &v, uint32_t x) {
  for (int i = 0; i < 4; i++)
    v.push_back((x >> (8 * i)) & 0xFF);
}
static uint32_t get_u32(const uint8_t *p) {
  return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
static uint16_t get_u16(const uint8_t *p) { return uint16_t(p[0] | (p[1] << 8)); }

static constexpr uint8_t TOKEN_MAGIC[4] = {'C', 'Q', 'T', '1'};
static constexpr uint8_t TOKEN_VERSION = 1;
static constexpr size_t TOKEN_MAX = 2048;

std::vector<uint8_t> serialize_tokens(const TokenSet &t) {
  std::vector<uint8_t> v;
  v.reserve(24 + t.access_token.size() + t.refresh_token.size());
  v.insert(v.end(), TOKEN_MAGIC, TOKEN_MAGIC + 4);
  v.push_back(TOKEN_VERSION);
  put_u32(v, t.seq);
  uint64_t e = (uint64_t) t.expires_at;
  put_u32(v, (uint32_t) (e & 0xFFFFFFFFu));
  put_u32(v, (uint32_t) (e >> 32));
  put_u16(v, (uint16_t) t.access_token.size());
  v.insert(v.end(), t.access_token.begin(), t.access_token.end());
  put_u16(v, (uint16_t) t.refresh_token.size());
  v.insert(v.end(), t.refresh_token.begin(), t.refresh_token.end());
  put_u32(v, crc32(v.data(), v.size()));
  return v;
}

bool deserialize_tokens(const uint8_t *d, size_t len, TokenSet &out) {
  // magic(4) ver(1) seq(4) exp(8) la(2) lr(2) crc(4)
  if (d == nullptr || len < 25 || std::memcmp(d, TOKEN_MAGIC, 4) != 0 || d[4] != TOKEN_VERSION)
    return false;
  if (crc32(d, len - 4) != get_u32(d + len - 4))
    return false;
  size_t p = 5;
  TokenSet t;
  t.seq = get_u32(d + p);
  p += 4;
  uint64_t lo = get_u32(d + p), hi = get_u32(d + p + 4);
  t.expires_at = (int64_t) (lo | (hi << 32));
  p += 8;
  uint16_t la = get_u16(d + p);
  p += 2;
  if (la > TOKEN_MAX || p + la + 2 + 4 > len)
    return false;
  t.access_token.assign((const char *) d + p, la);
  p += la;
  uint16_t lr = get_u16(d + p);
  p += 2;
  if (lr > TOKEN_MAX || p + lr + 4 != len)
    return false;
  t.refresh_token.assign((const char *) d + p, lr);
  if (t.refresh_token.empty())
    return false;
  out = t;
  return true;
}

int pick_newest(bool a_ok, const TokenSet &a, bool b_ok, const TokenSet &b) {
  if (a_ok && b_ok)
    return (int32_t) (a.seq - b.seq) >= 0 ? 1 : 2;  // wrap-safe
  if (a_ok)
    return 1;
  if (b_ok)
    return 2;
  return 0;
}

TokenOutcome parse_token_response(int status, const std::string &body, int64_t now, const std::string &old_refresh,
                                  TokenSet &out, bool first_attempt_form) {
  if (status == 200) {
    JsonDocument doc;
    if (deserializeJson(doc, body) != DeserializationError::Ok)
      return TokenOutcome::TRANSIENT;
    const char *access = doc["access_token"] | (const char *) nullptr;
    if (access == nullptr || *access == '\0')
      return TokenOutcome::REJECTED;
    out.access_token = access;
    const char *refresh = doc["refresh_token"] | (const char *) nullptr;
    out.refresh_token = (refresh != nullptr && *refresh) ? std::string(refresh) : old_refresh;
    double expires_in = doc["expires_in"].is<double>() ? doc["expires_in"].as<double>() : 3600.0;
    if (!(expires_in >= 600))  // also catches NaN; a tiny lifetime would refresh (and rotate) every poll
      expires_in = 600;
    out.expires_at = now + (int64_t) expires_in;
    return out.refresh_token.empty() ? TokenOutcome::REJECTED : TokenOutcome::OK;
  }
  if (status == 429)
    return TokenOutcome::RATE_LIMITED;
  if ((status == 400 || status == 401 || status == 403) && body.find("invalid_grant") != std::string::npos)
    return TokenOutcome::INVALID_GRANT;
  if (status == 415 || (status == 400 && first_attempt_form))
    return TokenOutcome::RETRY_AS_JSON;
  if (status == 0 || status >= 500)
    return TokenOutcome::TRANSIENT;
  return TokenOutcome::REJECTED;
}

std::string token_error_summary(int status, const std::string &body) {
  // Report only the OAuth "error" code, never the body: a 200 body holds tokens.
  std::string err;
  if (status != 200) {
    JsonDocument doc;
    if (deserializeJson(doc, body) == DeserializationError::Ok) {
      if (doc["error"].is<const char *>())
        err = doc["error"].as<const char *>();
      else if (doc["error"]["type"].is<const char *>())
        err = doc["error"]["type"].as<const char *>();
    }
  }
  for (char &c : err)
    if (!(std::isalnum((unsigned char) c) || c == '_' || c == '-'))
      c = '_';
  if (err.size() > 40)
    err.resize(40);
  char b[80];
  snprintf(b, sizeof(b), "HTTP %d%s%s", status, err.empty() ? "" : " ", err.c_str());
  return b;
}

// ---------------------------------------------------------------- usage --

static int64_t json_time(JsonVariantConst v) {
  if (v.is<const char *>())
    return parse_iso_utc(v.as<const char *>());
  if (v.is<double>()) {
    double d = v.as<double>();
    if (!(d > 0) || d > 1e15)
      return 0;
    if (d > 1e11)
      d /= 1000;  // epoch milliseconds
    return (int64_t) d;
  }
  return 0;
}

static float json_pct(JsonVariantConst v) {
  if (v.is<double>()) {
    double d = v.as<double>();
    if (std::isfinite(d))
      return (float) d;
  }
  return -1;
}

static std::string lower(std::string s) {
  for (char &c : s)
    c = (char) std::tolower((unsigned char) c);
  return s;
}

static std::string title_from_key(const std::string &rest) {
  std::string out;
  bool up = true;
  for (char c : rest) {
    if (c == '_') {
      out += ' ';
      up = true;
    } else {
      out += up ? (char) std::toupper((unsigned char) c) : c;
      up = false;
    }
  }
  return out;
}

UsageParse parse_usage(const std::string &json, Usage &out) {
  out = Usage{};
  JsonDocument doc;
  if (deserializeJson(doc, json) != DeserializationError::Ok || !doc.is<JsonObjectConst>())
    return UsageParse::BAD_JSON;
  JsonObjectConst root = doc.as<JsonObjectConst>();

  for (JsonPairConst kv : root) {
    std::string key = kv.key().c_str();
    if (key == "extra_usage" || key == "limits")
      continue;
    JsonVariantConst v = kv.value();
    if (!v.is<JsonObjectConst>() || v["utilization"].isNull())
      continue;
    Window w;
    w.key = key;
    w.pct = json_pct(v["utilization"]);
    w.resets_at = json_time(v["resets_at"]);
    if (key == "five_hour") {
      w.label = "Session (5h)";
      out.session = w;
      out.has_session = true;
    } else if (key == "seven_day") {
      w.label = "Weekly (all)";
      out.weekly = w;
      out.has_weekly = true;
    } else if (key.rfind("seven_day_", 0) == 0 && key != "seven_day_oauth_apps" && w.pct >= 0) {
      // seven_day_opus, seven_day_sonnet, ... (seven_day_oauth_apps is not a model)
      w.label = "Weekly " + title_from_key(key.substr(10));
      out.models.push_back(w);
    }
  }

  JsonArrayConst limits = root["limits"].as<JsonArrayConst>();
  for (JsonVariantConst item : limits) {
    if (!item.is<JsonObjectConst>())
      continue;
    std::string kind = item["kind"] | "";
    JsonVariantConst pctv = item["percent"].isNull() ? item["utilization"] : item["percent"];
    float pct = json_pct(pctv);
    int64_t reset = json_time(item["resets_at"]);
    if (kind == "weekly_scoped") {
      JsonVariantConst model = item["scope"]["model"];
      std::string name = model["display_name"] | "";
      if (name.empty())
        name = model["id"] | "";
      if (name.empty() || pct < 0)
        continue;
      std::string label = "Weekly " + name;
      bool dup = false;
      for (auto &m : out.models)
        dup |= lower(m.label) == lower(label);
      if (dup)
        continue;
      Window w;
      w.key = "weekly_" + lower(name);
      w.label = label;
      w.pct = pct;
      w.resets_at = reset;
      out.models.push_back(w);
    } else if (kind == "session" && !out.has_session && pct >= 0) {
      out.session = Window{"five_hour", "Session (5h)", pct, reset};
      out.has_session = true;
    } else if (kind == "weekly_all" && !out.has_weekly && pct >= 0) {
      out.weekly = Window{"seven_day", "Weekly (all)", pct, reset};
      out.has_weekly = true;
    }
  }

  if (!out.has_session && !out.has_weekly && out.models.empty())
    return UsageParse::NO_WINDOWS;
  return UsageParse::OK;
}

// ------------------------------------------------------------- display --

int64_t parse_iso_utc(const char *s) {
  if (s == nullptr)
    return 0;
  int y, mo, d, h, mi, sec = 0;
  if (sscanf(s, "%d-%d-%d%*1[T ]%d:%d:%d", &y, &mo, &d, &h, &mi, &sec) < 5)
    return 0;
  if (y < 1970 || y > 9999 || mo < 1 || mo > 12 || d < 1 || d > 31 || h < 0 || h > 23 || mi < 0 || mi > 59 ||
      sec < 0 || sec > 60)
    return 0;
  // days from civil (Howard Hinnant)
  y -= mo <= 2;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = (unsigned) (y - era * 400);
  const unsigned doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  int64_t t = (era * 146097 + (int64_t) doe - 719468) * 86400 + h * 3600 + mi * 60 + sec;
  // timezone offset, searched after the date part
  size_t n = strlen(s);
  for (size_t p = 11; p < n; p++) {
    if (s[p] == '+' || s[p] == '-') {
      int oh = 0, om = 0;
      if (sscanf(s + p + 1, "%d:%d", &oh, &om) >= 1) {
        if (oh > 99) {
          om = oh % 100;
          oh /= 100;
        }
        if (oh < 0 || oh > 23 || om < 0 || om > 59)
          return 0;
        int off = oh * 3600 + om * 60;
        t += (s[p] == '-') ? off : -off;
      }
      break;
    }
  }
  return t;
}

std::string reset_text(int64_t reset_ts, int64_t now) {
  if (reset_ts == 0 || now < 1600000000)
    return "--";
  int64_t left = reset_ts - now;
  if (left <= 0)
    return "resetting";
  char b[32];
  if (left > 400LL * 86400)
    left = 400LL * 86400;  // no real window is that long; keeps the int below safe
  int m = (int) ((left + 59) / 60);
  if (m >= 48 * 60)
    snprintf(b, sizeof(b), "resets in %dd %dh", m / 1440, (m % 1440) / 60);
  else if (m >= 60)
    snprintf(b, sizeof(b), "resets in %dh %dm", m / 60, m % 60);
  else
    snprintf(b, sizeof(b), "resets in %dm", m);
  return b;
}

std::string pct_text(float x) {
  if (x < 0 || std::isnan(x))
    return "--%";
  char b[12];
  snprintf(b, sizeof(b), "%.0f%%", x);
  return b;
}

uint32_t pct_color(float x, float warn, float crit) {
  if (x < 0 || std::isnan(x))
    return 0x6B7580;
  if (x >= crit)
    return 0xF44336;
  if (x >= warn)
    return 0xF5A623;
  return 0x4CAF50;
}

std::string clock_text(int hour, int minute) {
  char b[12];
  int h = hour % 12;
  if (h == 0)
    h = 12;
  snprintf(b, sizeof(b), "%d:%02d %s", h, minute, hour < 12 ? "AM" : "PM");
  return b;
}

std::string wifi_qr_open(const std::string &ssid) {
  std::string e;
  for (char c : ssid) {
    if (c == '\\' || c == ';' || c == ',' || c == ':' || c == '"')
      e += '\\';
    e += c;
  }
  return "WIFI:T:nopass;S:" + e + ";;";
}

}  // namespace cqcore
