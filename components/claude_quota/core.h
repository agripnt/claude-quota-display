// Platform-independent pieces of the Claude quota display: PKCE helpers, paste
// parsing, token-set serialization, usage parsing and display text. Nothing in
// here touches ESPHome, ESP-IDF or the network, so tests/host_test.cpp can run
// it on a computer.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace cqcore {

// ------------------------------------------------------------------ OAuth --

// Same public client and endpoints as Claude Code and stevengoossensB/ha-claude-usage.
inline constexpr const char *OAUTH_CLIENT_ID = "9d1c250a-e61b-44d9-88ed-5944d1962f5e";
inline constexpr const char *OAUTH_AUTHORIZE_URL = "https://claude.ai/oauth/authorize";
inline constexpr const char *OAUTH_TOKEN_URL = "https://platform.claude.com/v1/oauth/token";
inline constexpr const char *OAUTH_REDIRECT_URI = "https://platform.claude.com/oauth/code/callback";
inline constexpr const char *USAGE_URL = "https://api.anthropic.com/api/oauth/usage";
inline constexpr const char *OAUTH_BETA = "oauth-2025-04-20";

/// SHA-256 (FIPS 180-4). Small and portable so PKCE is testable off-device.
void sha256(const uint8_t *data, size_t len, uint8_t out[32]);

/// PKCE S256 challenge for a verifier: b64url(sha256(verifier)).
std::string pkce_challenge(const std::string &verifier);

/// base64url without padding (RFC 4648 section 5), as PKCE wants.
std::string b64url(const uint8_t *data, size_t len);

/// application/x-www-form-urlencoded / query component encoding.
std::string url_encode(const std::string &s);

/// Authorize URL for the manual code-paste flow (the callback page shows `code#state`).
std::string build_authorize_url(const std::string &challenge, const std::string &state, const std::string &scopes);

/// Accepts `code#state`, a full callback URL with ?code=&state=, or a bare code.
/// Surrounding whitespace is ignored. Returns false if no code is found.
bool parse_pasted_code(const std::string &pasted, std::string &code, std::string &state);

/// Constant-time string compare (for the OAuth state).
bool safe_equals(const std::string &a, const std::string &b);

// --------------------------------------------------------------- tokens --

struct TokenSet {
  std::string access_token;
  std::string refresh_token;
  int64_t expires_at{0};  // UTC epoch seconds
  uint32_t seq{0};        // monotonically increasing write counter (A/B slots)
  bool valid() const { return !this->refresh_token.empty(); }
};

/// Stored record: magic "CQT1", version, seq, expires_at, two length-prefixed
/// strings, then a CRC-32 of everything before it. Little-endian.
std::vector<uint8_t> serialize_tokens(const TokenSet &t);
bool deserialize_tokens(const uint8_t *data, size_t len, TokenSet &out);
/// Pick the newest valid record of two A/B slots. Returns 0 (none), 1 (a) or 2 (b).
int pick_newest(bool a_ok, const TokenSet &a, bool b_ok, const TokenSet &b);

uint32_t crc32(const uint8_t *data, size_t len);

enum class TokenOutcome : uint8_t {
  OK,             // tokens parsed
  INVALID_GRANT,  // code or refresh token rejected: sign in again
  RETRY_AS_JSON,  // 400 that is not invalid_grant, or 415: try the JSON body once
  RATE_LIMITED,   // 429
  TRANSIENT,      // 5xx, network, unparseable 200
  REJECTED,       // other 4xx: treat as auth failure
};

/// Classify a token-endpoint response and, on 200, fill `out` (keeping
/// `old_refresh` if the response carries no new refresh token). `now` is the
/// current UTC epoch used for expires_at.
TokenOutcome parse_token_response(int status, const std::string &body, int64_t now, const std::string &old_refresh,
                                  TokenSet &out, bool first_attempt_form);

/// Short reason for logs and the web page; never contains the body's tokens.
std::string token_error_summary(int status, const std::string &body);

// ---------------------------------------------------------------- usage --

struct Window {
  std::string key;    // "five_hour", "seven_day", "seven_day_sonnet", "weekly_fable", ...
  std::string label;  // "Session (5h)", "Weekly (all)", "Weekly Fable", ...
  float pct{-1};      // 0..100, or < 0 if unknown
  int64_t resets_at{0};
};

struct Usage {
  bool has_session{false};
  bool has_weekly{false};
  Window session;
  Window weekly;
  std::vector<Window> models;  // model-scoped weekly limits, in response order
};

enum class UsageParse : uint8_t { OK, BAD_JSON, NO_WINDOWS };

/// Tolerant parser for GET /api/oauth/usage. Top-level objects with a
/// `utilization` field are windows (five_hour, seven_day, seven_day_<model>);
/// newer payloads also carry model limits in `limits[]` with kind
/// "weekly_scoped". Same rules as ha-claude-usage's parse_subscription_usage.
UsageParse parse_usage(const std::string &json, Usage &out);

// ------------------------------------------------------------- display --

/// ISO-8601 ("2026-11-13T22:00:00+00:00", "...Z", fractional seconds ok) to UTC epoch; 0 if not a timestamp.
int64_t parse_iso_utc(const char *s);

/// "resets in 2h 14m" / "resets in 3d 4h" / "resetting" / "--".
std::string reset_text(int64_t reset_ts, int64_t now);

/// "16%" or "--%".
std::string pct_text(float pct);

/// Green / amber / red as 0xRRGGBB; grey when unknown.
uint32_t pct_color(float pct, float warn, float crit);

/// "9:05 PM".
std::string clock_text(int hour, int minute);

/// WIFI: QR payload for an open network (escapes \ ; , : ").
std::string wifi_qr_open(const std::string &ssid);

}  // namespace cqcore
