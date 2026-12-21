// Host tests for components/claude_quota/core.cpp. Run: tests/run.sh
#include "../components/claude_quota/core.h"

#include <cstdio>
#include <cstring>
#include <string>

using namespace cqcore;

static int failures = 0;
#define CHECK(cond)                                                  \
  do {                                                               \
    if (!(cond)) {                                                   \
      std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);    \
      failures++;                                                    \
    }                                                                \
  } while (0)
#define CHECK_EQ(a, b)                                                                          \
  do {                                                                                          \
    auto _a = (a);                                                                              \
    auto _b = (b);                                                                              \
    if (!(_a == _b)) {                                                                          \
      std::printf("FAIL %s:%d  %s == %s\n", __FILE__, __LINE__, #a, #b);                        \
      failures++;                                                                               \
    }                                                                                           \
  } while (0)

static std::string hex(const uint8_t *d, size_t n) {
  std::string s;
  char b[3];
  for (size_t i = 0; i < n; i++) {
    std::snprintf(b, sizeof b, "%02x", d[i]);
    s += b;
  }
  return s;
}

static void test_sha_pkce() {
  uint8_t d[32];
  sha256((const uint8_t *) "", 0, d);
  CHECK_EQ(hex(d, 32), std::string("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
  sha256((const uint8_t *) "abc", 3, d);
  CHECK_EQ(hex(d, 32), std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
  // 56-byte message: padding spills into a second block
  const char *m = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
  sha256((const uint8_t *) m, strlen(m), d);
  CHECK_EQ(hex(d, 32), std::string("248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));

  // RFC 7636 Appendix B
  const uint8_t octets[32] = {116, 24, 223, 180, 151, 153, 224, 37, 79, 250, 96, 125, 216, 173, 187, 186,
                              22, 212, 37, 77, 105, 214, 191, 240, 91, 88, 5, 88, 83, 132, 141, 121};
  std::string verifier = b64url(octets, 32);
  CHECK_EQ(verifier, std::string("dBjftJeZ4CVP-mB92K27uhbUJU1p1r_wW1gFWFOEjXk"));
  CHECK_EQ(pkce_challenge(verifier), std::string("E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM"));

  CHECK_EQ(b64url((const uint8_t *) "f", 1), std::string("Zg"));
  CHECK_EQ(b64url((const uint8_t *) "fo", 2), std::string("Zm8"));
  CHECK_EQ(b64url((const uint8_t *) "foo", 3), std::string("Zm9v"));
  CHECK_EQ(b64url((const uint8_t *) "\xfb\xff", 2), std::string("-_8"));
}

static void test_authorize_url() {
  std::string u = build_authorize_url("CHAL", "ST", "user:profile user:inference");
  CHECK(u.rfind("https://claude.ai/oauth/authorize?code=true&client_id=9d1c250a-e61b-44d9-88ed-5944d1962f5e", 0) == 0);
  CHECK(u.find("&redirect_uri=https%3A%2F%2Fplatform.claude.com%2Foauth%2Fcode%2Fcallback") != std::string::npos);
  CHECK(u.find("&scope=user%3Aprofile%20user%3Ainference") != std::string::npos);
  CHECK(u.find("&code_challenge=CHAL&code_challenge_method=S256&state=ST") != std::string::npos);
}

static void test_paste() {
  std::string c, s;
  CHECK(parse_pasted_code("  abc123#st_ate-1 \n", c, s));
  CHECK_EQ(c, std::string("abc123"));
  CHECK_EQ(s, std::string("st_ate-1"));
  CHECK(parse_pasted_code("https://platform.claude.com/oauth/code/callback?code=XY%2BZ&state=S1", c, s));
  CHECK_EQ(c, std::string("XY+Z"));
  CHECK_EQ(s, std::string("S1"));
  CHECK(parse_pasted_code("bare", c, s));
  CHECK_EQ(c, std::string("bare"));
  CHECK_EQ(s, std::string(""));
  CHECK(!parse_pasted_code("   ", c, s));
  CHECK(!parse_pasted_code("two words#x", c, s));
  CHECK(safe_equals("abc", "abc"));
  CHECK(!safe_equals("abc", "abd"));
  CHECK(!safe_equals("abc", "ab"));
}

static void test_tokens() {
  TokenSet t;
  t.access_token = "sk-ant-oat01-AAAA";
  t.refresh_token = "sk-ant-ort01-BBBB";
  t.expires_at = 1766300000;
  t.seq = 7;
  auto blob = serialize_tokens(t);
  TokenSet r;
  CHECK(deserialize_tokens(blob.data(), blob.size(), r));
  CHECK_EQ(r.access_token, t.access_token);
  CHECK_EQ(r.refresh_token, t.refresh_token);
  CHECK_EQ(r.expires_at, t.expires_at);
  CHECK_EQ(r.seq, 7u);
  // Any single corrupted byte or truncation is rejected (torn write).
  for (size_t i = 0; i < blob.size(); i++) {
    auto bad = blob;
    bad[i] ^= 0x01;
    CHECK(!deserialize_tokens(bad.data(), bad.size(), r));
  }
  for (size_t n = 0; n < blob.size(); n++)
    CHECK(!deserialize_tokens(blob.data(), n, r));
  CHECK(!deserialize_tokens(nullptr, 0, r));

  TokenSet a, b;
  a.seq = 5;
  b.seq = 6;
  CHECK_EQ(pick_newest(true, a, true, b), 2);
  CHECK_EQ(pick_newest(true, a, false, b), 1);
  CHECK_EQ(pick_newest(false, a, true, b), 2);
  CHECK_EQ(pick_newest(false, a, false, b), 0);
  a.seq = 0;  // wrapped past 0xFFFFFFFF
  b.seq = 0xFFFFFFFFu;
  CHECK_EQ(pick_newest(true, a, true, b), 1);
}

static void test_token_response() {
  TokenSet t;
  auto o = parse_token_response(200, R"({"access_token":"A","refresh_token":"R","expires_in":28800})", 1000, "OLD",
                                t, true);
  CHECK(o == TokenOutcome::OK);
  CHECK_EQ(t.access_token, std::string("A"));
  CHECK_EQ(t.refresh_token, std::string("R"));
  CHECK_EQ(t.expires_at, (int64_t) 29800);
  o = parse_token_response(200, R"({"access_token":"A2"})", 1000, "OLD", t, true);
  CHECK(o == TokenOutcome::OK);
  CHECK_EQ(t.refresh_token, std::string("OLD"));
  CHECK_EQ(t.expires_at, (int64_t) 4600);
  CHECK(parse_token_response(200, R"({"access_token":"A","refresh_token":"R","expires_in":0})", 1000, "", t, true) ==
        TokenOutcome::OK);
  CHECK_EQ(t.expires_at, (int64_t) 1600);  // floored at 600 s
  CHECK(parse_token_response(200, "{}", 0, "", t, true) == TokenOutcome::REJECTED);
  CHECK(parse_token_response(200, "not json", 0, "", t, true) == TokenOutcome::TRANSIENT);
  CHECK(parse_token_response(400, R"({"error":"invalid_grant"})", 0, "", t, true) == TokenOutcome::INVALID_GRANT);
  CHECK(parse_token_response(400, R"({"error":"invalid_request"})", 0, "", t, true) == TokenOutcome::RETRY_AS_JSON);
  CHECK(parse_token_response(400, R"({"error":"invalid_request"})", 0, "", t, false) == TokenOutcome::REJECTED);
  CHECK(parse_token_response(415, "", 0, "", t, true) == TokenOutcome::RETRY_AS_JSON);
  CHECK(parse_token_response(429, "", 0, "", t, true) == TokenOutcome::RATE_LIMITED);
  CHECK(parse_token_response(503, "", 0, "", t, true) == TokenOutcome::TRANSIENT);
  CHECK(parse_token_response(0, "", 0, "", t, true) == TokenOutcome::TRANSIENT);
  CHECK(parse_token_response(401, "nope", 0, "", t, true) == TokenOutcome::REJECTED);

  CHECK_EQ(token_error_summary(400, R"({"error":"invalid_grant","error_description":"x"})"),
           std::string("HTTP 400 invalid_grant"));
  CHECK_EQ(token_error_summary(400, R"({"error":{"type":"bad thing"}})"), std::string("HTTP 400 bad_thing"));
  // A 200 body is never echoed.
  CHECK_EQ(token_error_summary(200, R"({"error":"sk-ant-secret"})"), std::string("HTTP 200"));
}

static void test_usage() {
  // Shape as parsed by ha-claude-usage (top-level windows plus limits[]).
  const char *j = R"({
    "five_hour": {"utilization": 16.0, "resets_at": "2026-11-14T04:10:00.123456+00:00"},
    "seven_day": {"utilization": 45, "resets_at": "2026-11-14T06:00:00+00:00"},
    "seven_day_oauth_apps": null,
    "seven_day_opus": null,
    "seven_day_sonnet": {"utilization": 12.5, "resets_at": null},
    "extra_usage": {"is_enabled": false},
    "limits": [
      {"kind": "session", "percent": 16, "severity": "ok", "is_active": true},
      {"kind": "weekly_scoped", "percent": 69, "resets_at": "2026-11-14T06:00:00Z",
       "scope": {"model": {"id": "claude-fable", "display_name": "Fable"}}},
      {"kind": "weekly_scoped", "percent": 12.5,
       "scope": {"model": {"display_name": "Sonnet"}}}
    ]})";
  Usage u;
  CHECK(parse_usage(j, u) == UsageParse::OK);
  CHECK(u.has_session);
  CHECK(u.has_weekly);
  CHECK_EQ(u.session.pct, 16.0f);
  CHECK_EQ(u.session.resets_at, parse_iso_utc("2026-11-14T04:10:00Z"));
  CHECK_EQ(u.weekly.pct, 45.0f);
  CHECK_EQ(u.models.size(), (size_t) 2);  // Sonnet (key) + Fable (limits); limits Sonnet is a duplicate
  if (u.models.size() == 2) {
    CHECK_EQ(u.models[0].label, std::string("Weekly Sonnet"));
    CHECK_EQ(u.models[0].resets_at, (int64_t) 0);
    CHECK_EQ(u.models[1].label, std::string("Weekly Fable"));
    CHECK_EQ(u.models[1].pct, 69.0f);
  }

  // Only limits[] (schema drift): still usable.
  CHECK(parse_usage(R"({"limits":[{"kind":"session","percent":3},{"kind":"weekly_all","percent":4}]})", u) ==
        UsageParse::OK);
  CHECK(u.has_session && u.has_weekly && u.session.pct == 3.0f && u.weekly.pct == 4.0f);

  // numeric reset times: epoch seconds, or milliseconds scaled down
  CHECK(parse_usage(R"({"five_hour":{"utilization":5,"resets_at":1794629400},"seven_day":{"utilization":6,"resets_at":1794629400000}})", u) == UsageParse::OK);
  CHECK_EQ(u.session.resets_at, (int64_t) 1794629400);
  CHECK_EQ(u.weekly.resets_at, (int64_t) 1794629400);
  CHECK(parse_usage("<html>", u) == UsageParse::BAD_JSON);
  CHECK(parse_usage("[]", u) == UsageParse::BAD_JSON);
  CHECK(parse_usage(R"({"error":{"type":"not_found"}})", u) == UsageParse::NO_WINDOWS);
  CHECK(parse_usage(R"({"five_hour":null,"seven_day":null})", u) == UsageParse::NO_WINDOWS);
}

static void test_display() {
  CHECK_EQ(parse_iso_utc("1970-01-01T00:00:00Z"), (int64_t) 0);
  CHECK_EQ(parse_iso_utc("2026-11-14T04:10:00+00:00"), (int64_t) 1794629400);
  CHECK_EQ(parse_iso_utc("2026-11-13T22:10:00-06:00"), (int64_t) 1794629400);
  CHECK_EQ(parse_iso_utc("2026-11-14T09:40:00+0530"), (int64_t) 1794629400);
  CHECK_EQ(parse_iso_utc("unknown"), (int64_t) 0);
  CHECK_EQ(parse_iso_utc(nullptr), (int64_t) 0);
  // out-of-range fields are rejected instead of overflowing
  CHECK_EQ(parse_iso_utc("-2147483648-01-01T00:00:00Z"), (int64_t) 0);
  CHECK_EQ(parse_iso_utc("99999-01-01T00:00:00Z"), (int64_t) 0);
  CHECK_EQ(parse_iso_utc("2026-11-14T-1:10:00Z"), (int64_t) 0);
  CHECK_EQ(parse_iso_utc("2026-11-14T04:10:00+99:00"), (int64_t) 0);

  int64_t now = 1794629400;
  CHECK_EQ(reset_text(0, now), std::string("--"));
  CHECK_EQ(reset_text(now + 10, 0), std::string("--"));
  CHECK_EQ(reset_text(now - 1, now), std::string("resetting"));
  CHECK_EQ(reset_text(now + 30, now), std::string("resets in 1m"));
  CHECK_EQ(reset_text(now + 2 * 3600 + 14 * 60, now), std::string("resets in 2h 14m"));
  CHECK_EQ(reset_text(now + 3 * 86400 + 4 * 3600, now), std::string("resets in 3d 4h"));
  CHECK_EQ(reset_text(now * 1000, now), std::string("resets in 400d 0h"));  // clamped, no int overflow

  CHECK_EQ(pct_text(-1), std::string("--%"));
  CHECK_EQ(pct_text(16.4f), std::string("16%"));
  CHECK_EQ(pct_color(10, 60, 85), 0x4CAF50u);
  CHECK_EQ(pct_color(60, 60, 85), 0xF5A623u);
  CHECK_EQ(pct_color(90, 60, 85), 0xF44336u);
  CHECK_EQ(pct_color(-1, 60, 85), 0x6B7580u);
  CHECK_EQ(clock_text(0, 5), std::string("12:05 AM"));
  CHECK_EQ(clock_text(13, 0), std::string("1:00 PM"));
  CHECK_EQ(clock_text(12, 30), std::string("12:30 PM"));
  CHECK_EQ(wifi_qr_open("claude-quota-a1b2c3"), std::string("WIFI:T:nopass;S:claude-quota-a1b2c3;;"));
  CHECK_EQ(wifi_qr_open("a;b:c"), std::string("WIFI:T:nopass;S:a\\;b\\:c;;"));
}

int main() {
  test_sha_pkce();
  test_authorize_url();
  test_paste();
  test_tokens();
  test_token_response();
  test_usage();
  test_display();
  if (failures) {
    std::printf("%d check(s) failed\n", failures);
    return 1;
  }
  std::printf("all host tests passed\n");
  return 0;
}
