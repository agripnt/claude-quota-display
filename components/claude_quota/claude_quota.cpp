#include "claude_quota.h"

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/components/network/ip_address.h"
#include "esphome/components/wifi/wifi_component.h"
#ifdef USE_TIME_TIMEZONE
#include "esphome/components/time/posix_tz.h"
#endif

#include "tz.h"

#include <ArduinoJson.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <esp_crt_bundle.h>
#include <esp_http_client.h>
#include <esp_random.h>
#include <nvs.h>

#include <algorithm>
#include <cstring>
#include <ctime>

namespace esphome::claude_quota {

static const char *const TAG = "claude_quota";
static const char *const NVS_NS = "claude_quota";
static const char *const SLOT_KEYS[2] = {"tok_a", "tok_b"};

static constexpr uint32_t PAIRING_WINDOW_MS = 15 * 60 * 1000;
static constexpr uint32_t SESSION_MAX_AGE_MS = 30 * 60 * 1000;
static constexpr int64_t TIME_VALID_AFTER = 1700000000;  // 2023-11
static constexpr size_t MAX_BODY = 32 * 1024;
static constexpr uint32_t OFFLINE_RETRY_MS = 60 * 1000;
static constexpr uint32_t OFFLINE_RETRY_MAX_MS = 15 * 60 * 1000;
static constexpr uint32_t RATE_LIMIT_MAX_MS = 60 * 60 * 1000;
static constexpr uint32_t AUTH_RETRY_MS = 30 * 60 * 1000;

class BusyGuard {
 public:
  explicit BusyGuard(std::atomic<bool> &b) : b_(b) { b_.store(true); }
  ~BusyGuard() { b_.store(false); }

 private:
  std::atomic<bool> &b_;
};

class Lock {
 public:
  explicit Lock(SemaphoreHandle_t m) : m_(m) { xSemaphoreTake(m_, portMAX_DELAY); }
  ~Lock() { xSemaphoreGive(m_); }
  Lock(const Lock &) = delete;
  Lock &operator=(const Lock &) = delete;

 private:
  SemaphoreHandle_t m_;
};

static bool after(uint32_t now, uint32_t deadline) { return (int32_t) (now - deadline) >= 0; }

static void wipe(std::string &s) {
  if (!s.empty())
    std::fill(s.begin(), s.end(), '\0');
  s.clear();
}

static std::string html_escape(const std::string &s) {
  std::string o;
  o.reserve(s.size() + 16);
  for (char c : s) {
    switch (c) {
      case '&': o += "&amp;"; break;
      case '<': o += "&lt;"; break;
      case '>': o += "&gt;"; break;
      case '"': o += "&quot;"; break;
      case '\'': o += "&#39;"; break;
      default: o += c;
    }
  }
  return o;
}

static std::string random_b64url(size_t bytes) {
  std::vector<uint8_t> b(bytes);
  esp_fill_random(b.data(), b.size());  // hardware RNG; true random while the radio is on
  std::string s = cqcore::b64url(b.data(), b.size());
  std::fill(b.begin(), b.end(), 0);
  return s;
}

// =================================================================== setup ==

void ClaudeQuota::setup() {
  this->mu_ = xSemaphoreCreateMutex();
  this->nvs_mu_ = xSemaphoreCreateMutex();
  if (this->mu_ == nullptr || this->nvs_mu_ == nullptr) {
    this->mark_failed();
    return;
  }
  this->load_tokens_();
  this->have_tokens_ = this->tokens_.valid();
  this->load_timezone_();

  if (this->base_ != nullptr) {
    this->base_->init();  // our own reference: the listener stays up after the captive portal ends
    this->base_->add_handler(this);  // with the origin guard: cross-site form posts get a 403
  }

  // HTTPS runs here, not in loop(): a TLS handshake blocks for seconds.
  // Same priority as the ESPHome loop task, so the two time-slice.
  if (xTaskCreate(&ClaudeQuota::worker_entry_, "claude_quota", 12 * 1024, this, 1, &this->worker_) != pdPASS) {
    ESP_LOGE(TAG, "Could not start worker task");
    this->mark_failed();
  }
}

void ClaudeQuota::dump_config() {
  ESP_LOGCONFIG(TAG,
                "Claude quota:\n"
                "  User-Agent: %s\n"
                "  Scopes: %s\n"
                "  Poll every: %" PRIu32 " s\n"
                "  Signed in: %s\n"
                "  Timezone: %s",
                this->user_agent_, this->scopes_, this->update_interval_ms_ / 1000, YESNO(this->have_tokens_),
                cqcore::TIMEZONES[this->tz_index_].id);
}

// ============================================================ persistence ==

void ClaudeQuota::load_tokens_() {
  nvs_handle_t h;
  if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK)
    return;  // first boot: namespace does not exist yet
  cqcore::TokenSet slots[2];
  bool ok[2] = {false, false};
  for (int i = 0; i < 2; i++) {
    size_t len = 0;
    if (nvs_get_blob(h, SLOT_KEYS[i], nullptr, &len) != ESP_OK || len == 0 || len > 8192)
      continue;
    std::vector<uint8_t> buf(len);
    if (nvs_get_blob(h, SLOT_KEYS[i], buf.data(), &len) == ESP_OK)
      ok[i] = cqcore::deserialize_tokens(buf.data(), len, slots[i]);
    std::fill(buf.begin(), buf.end(), 0);
    if (!ok[i])
      ESP_LOGW(TAG, "Token slot %s unreadable (torn write?), ignoring it", SLOT_KEYS[i]);
  }
  nvs_close(h);
  int pick = cqcore::pick_newest(ok[0], slots[0], ok[1], slots[1]);
  if (pick != 0) {
    this->tokens_ = slots[pick - 1];
    this->active_slot_ = pick;
    ESP_LOGI(TAG, "Loaded sign-in from slot %s (seq %" PRIu32 ")", SLOT_KEYS[pick - 1], this->tokens_.seq);
  }
  for (auto &s : slots) {
    wipe(s.access_token);
    wipe(s.refresh_token);
  }
}

// Writes the new token set into the slot that does NOT hold the newest copy,
// then commits. If power fails mid-write, that slot fails its CRC on the next
// boot and the previous slot is used; NVS itself also keeps single-entry writes
// atomic. Rotated refresh tokens make the old copy stale, so this runs the
// moment a token response arrives, before anything else uses it.
bool ClaudeQuota::save_tokens_(cqcore::TokenSet &t, uint32_t signout_gen, bool erase_other) {
  Lock l(this->nvs_mu_);
  if (signout_gen != this->signout_gen_.load()) {
    ESP_LOGW(TAG, "Signed out during the request; not saving the new tokens");
    return false;
  }
  t.seq = this->tokens_.seq + 1;
  int target = this->active_slot_ == 1 ? 2 : 1;
  std::vector<uint8_t> blob = cqcore::serialize_tokens(t);
  nvs_handle_t h;
  esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
  if (err == ESP_OK) {
    err = nvs_set_blob(h, SLOT_KEYS[target - 1], blob.data(), blob.size());
    if (err == ESP_OK)
      err = nvs_commit(h);
    // After a new sign-in the other slot may hold a different account's
    // still-valid token: remove it once the new record is safely committed.
    if (err == ESP_OK && erase_other) {
      nvs_erase_key(h, SLOT_KEYS[2 - target]);
      nvs_commit(h);
    }
    nvs_close(h);
  }
  std::fill(blob.begin(), blob.end(), 0);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Saving tokens failed: %s (kept in RAM only)", esp_err_to_name(err));
    return false;
  }
  this->active_slot_ = target;
  ESP_LOGI(TAG, "Saved sign-in to slot %s (seq %" PRIu32 ")", SLOT_KEYS[target - 1], t.seq);
  return true;
}

void ClaudeQuota::erase_tokens_() {
  Lock l(this->nvs_mu_);
  this->signout_gen_.fetch_add(1);
  nvs_handle_t h;
  if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
    nvs_erase_key(h, SLOT_KEYS[0]);
    nvs_erase_key(h, SLOT_KEYS[1]);
    nvs_commit(h);
    nvs_close(h);
  }
  ESP_LOGI(TAG, "Sign-in erased");
}

void ClaudeQuota::load_timezone_() {
  int idx = cqcore::find_timezone(this->default_tz_);
  nvs_handle_t h;
  if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
    char buf[48];
    size_t len = sizeof(buf);
    if (nvs_get_str(h, "tz", buf, &len) == ESP_OK) {
      int found = cqcore::find_timezone(buf);
      if (found >= 0)
        idx = found;
    }
    nvs_close(h);
  }
  this->apply_timezone_(idx < 0 ? 1 : idx, false);
}

void ClaudeQuota::apply_timezone_(int index, bool save) {
  if (index < 0 || (size_t) index >= cqcore::TIMEZONE_COUNT)
    return;
  if (save) {
    Lock l(this->mu_);
    if (index == this->tz_index_)
      return;  // unchanged: no flash write
  }
  const auto &z = cqcore::TIMEZONES[index];
#ifdef USE_TIME_TIMEZONE
  time::ParsedTimezone tz{};
  tz.std_offset_seconds = z.std_offset;
  tz.dst_offset_seconds = z.dst_offset;
  if (z.start.month != 0) {
    tz.dst_start.type = time::DSTRuleType::MONTH_WEEK_DAY;
    tz.dst_start.month = z.start.month;
    tz.dst_start.week = z.start.week;
    tz.dst_start.day_of_week = z.start.dow;
    tz.dst_start.time_seconds = z.start.time_s;
    tz.dst_end.type = time::DSTRuleType::MONTH_WEEK_DAY;
    tz.dst_end.month = z.end.month;
    tz.dst_end.week = z.end.week;
    tz.dst_end.day_of_week = z.end.dow;
    tz.dst_end.time_seconds = z.end.time_s;
  } else {
    tz.dst_start.type = time::DSTRuleType::NONE;
    tz.dst_end.type = time::DSTRuleType::NONE;
  }
  time::set_global_tz(tz);
#endif
  {
    Lock l(this->mu_);
    this->tz_index_ = index;
    this->version_++;
  }
  if (save) {
    Lock l(this->nvs_mu_);
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
      nvs_set_str(h, "tz", z.id);
      nvs_commit(h);
      nvs_close(h);
    }
    ESP_LOGI(TAG, "Timezone set to %s", z.id);
  }
}

// ================================================================= actions ==

void ClaudeQuota::start_pairing() {
  {
    Lock l(this->mu_);
    this->pairing_requested_ = true;
    this->pairing_until_ms_ = millis() + PAIRING_WINDOW_MS;
    this->session_valid_ = false;  // fresh PKCE pair for a fresh attempt
    this->pair_message_.clear();
    this->version_++;
  }
  ESP_LOGI(TAG, "Pairing pages open for 15 minutes");
}

void ClaudeQuota::sign_out() {
  this->erase_tokens_();
  Lock l(this->mu_);
  this->have_tokens_ = false;
  this->auth_expired_ = false;
  this->session_valid_ = false;
  this->status_ = Status::NOT_PAIRED;
  this->usage_ = cqcore::Usage{};
  this->usage_time_ = 0;
  this->version_++;
}

void ClaudeQuota::pause_for(uint32_t ms) {
  this->pause_until_ms_.store(millis() + ms);
  this->pause_active_.store(true);
}

void ClaudeQuota::request_update() {
  this->poll_now_.store(true);
  if (this->worker_ != nullptr)
    xTaskNotifyGive(this->worker_);
}

void ClaudeQuota::next_model() {
  if (!this->usage_view_.models.empty())
    this->model_cursor_ = (this->model_cursor_ + 1) % this->usage_view_.models.size();
}

void ClaudeQuota::set_status_(Status s) {
  Lock l(this->mu_);
  if (this->status_ != s) {
    this->status_ = s;
    this->version_++;
  }
}

void ClaudeQuota::publish_usage_(const cqcore::Usage &u, int64_t when) {
  Lock l(this->mu_);
  this->usage_ = u;
  this->usage_time_ = when;
  this->version_++;
}

// ==================================================================== loop ==

void ClaudeQuota::loop() {
  static uint32_t last = 0;
  uint32_t now = millis();
  if (now - last < 200)
    return;
  last = now;

  auto *w = wifi::global_wifi_component;
  bool conn = w != nullptr && w->is_connected();
  bool setup = w != nullptr && !w->has_sta();
  bool ap = w != nullptr && w->is_ap_active();
  std::string ip;
  if (conn) {
    for (auto &a : w->get_ip_addresses()) {
      if (a.is_set() && a.is_ip4()) {
        char buf[network::IP_ADDRESS_BUFFER_SIZE];
        ip = a.str_to(buf);
        break;
      }
    }
  }
  if (ap && this->ap_ssid_view_.empty()) {
    auto cfg = w->get_ap();
    std::string ssid(cfg.get_ssid().c_str(), cfg.get_ssid().size());
    this->ap_ssid_view_ = ssid.empty() ? App.get_name() : ssid;
  }

  bool wake_worker = false;
  uint32_t v;
  Status s;
  bool pairing, authx;
  {
    Lock l(this->mu_);
    if (this->pairing_requested_ && after(now, this->pairing_until_ms_)) {
      this->pairing_requested_ = false;
      this->session_valid_ = false;
      this->version_++;
      ESP_LOGI(TAG, "Pairing window closed");
    }
    wake_worker = conn && !this->wifi_connected_;
    this->wifi_connected_ = conn;
    this->wifi_up_.store(conn);
    this->ip_ = ip;
    v = this->version_;
    s = this->status_;
    pairing = this->pairing_requested_;
    authx = this->auth_expired_;
    if (v != this->seen_version_) {
      this->usage_view_ = this->usage_;
      this->usage_time_view_ = this->usage_time_;
    }
  }
  if (wake_worker && this->worker_ != nullptr) {
    this->poll_now_.store(true);  // poll as soon as Wi-Fi is back
    xTaskNotifyGive(this->worker_);
  }

  Status sv = conn ? s : (setup ? Status::WIFI_SETUP : Status::NO_WIFI);
  bool changed = v != this->seen_version_ || sv != this->status_view_ || pairing != this->pairing_view_ ||
                 authx != this->auth_expired_view_ || ap != this->ap_active_view_ || ip != this->ip_view_;
  if (!changed)
    return;
  this->seen_version_ = v;
  this->status_view_ = sv;
  this->pairing_view_ = pairing;
  this->auth_expired_view_ = authx;
  this->ap_active_view_ = ap;
  this->ip_view_ = ip;
  if (this->model_cursor_ >= this->usage_view_.models.size())
    this->model_cursor_ = 0;
  for (auto &cb : this->callbacks_)
    cb();
}

// ================================================================== worker ==

void ClaudeQuota::worker_entry_(void *arg) {
  static_cast<ClaudeQuota *>(arg)->worker_loop_();
  vTaskDelete(nullptr);
}

void ClaudeQuota::worker_loop_() {
  uint32_t tokens_gen = this->signout_gen_.load();
  for (;;) {
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));

    // A sign-out from the BOOT key invalidates what this task holds.
    if (tokens_gen != this->signout_gen_.load()) {
      tokens_gen = this->signout_gen_.load();
      wipe(this->tokens_.access_token);
      wipe(this->tokens_.refresh_token);
      this->tokens_.expires_at = 0;
    }

    if (!this->wifi_up_.load())
      continue;
    uint32_t now_ms = millis();
    // busy_ is raised before the pause check and held for the whole job, so a
    // caller that sets a pause and then waits for !busy() never overlaps a
    // request from here (one TLS session at a time: no PSRAM).
    BusyGuard busy(this->busy_);
    if (this->pause_active_.load() && after(now_ms, this->pause_until_ms_.load()))
      this->pause_active_.store(false);
    if (this->paused_.load() || this->pause_active_.load())
      continue;
    if (::time(nullptr) < TIME_VALID_AFTER) {
      this->set_status_(Status::WAITING_TIME);
      continue;
    }

    std::string code, state, verifier;
    bool exchange = false, have = false, authx = false;
    {
      Lock l(this->mu_);
      if (this->exchange_pending_) {
        exchange = true;
        this->exchange_pending_ = false;
        code.swap(this->exchange_code_);
        state = this->session_state_;
        verifier = this->session_verifier_;
      }
      have = this->have_tokens_;
      authx = this->auth_expired_;
    }
    if (exchange) {
      this->do_exchange_(code, state, verifier);
      wipe(code);
      wipe(verifier);
      tokens_gen = this->signout_gen_.load();
      continue;
    }
    if (!have) {
      this->set_status_(authx ? Status::AUTH_EXPIRED : Status::NOT_PAIRED);
      continue;
    }
    if (this->poll_now_.exchange(false) || now_ms - this->sched_at_ms_ >= this->sched_delay_ms_)
      this->do_poll_();
  }
}

ClaudeQuota::HttpResp ClaudeQuota::https_(bool post, const char *url, const char *content_type,
                                          const std::string &body, const std::string &bearer) {
  HttpResp r;
  esp_http_client_config_t cfg = {};
  cfg.url = url;
  cfg.method = post ? HTTP_METHOD_POST : HTTP_METHOD_GET;
  cfg.timeout_ms = 15000;
  cfg.crt_bundle_attach = esp_crt_bundle_attach;  // verify the server against the root CA bundle
  cfg.buffer_size = 2048;
  cfg.buffer_size_tx = 2048;
  cfg.disable_auto_redirect = true;  // never follow a redirect with a bearer token or a code
  cfg.keep_alive_enable = false;
  cfg.user_data = &r;
  cfg.event_handler = [](esp_http_client_event_t *e) -> esp_err_t {
    if (e->event_id == HTTP_EVENT_ON_HEADER && e->header_key != nullptr && e->header_value != nullptr &&
        strcasecmp(e->header_key, "retry-after") == 0)
      static_cast<HttpResp *>(e->user_data)->retry_after = std::max(0, std::min(3600, atoi(e->header_value)));
    return ESP_OK;
  };

  esp_http_client_handle_t c = esp_http_client_init(&cfg);
  if (c == nullptr)
    return r;
  esp_http_client_set_header(c, "User-Agent", this->user_agent_);
  esp_http_client_set_header(c, "Accept", "application/json");
  if (content_type != nullptr)
    esp_http_client_set_header(c, "Content-Type", content_type);
  std::string auth;
  if (!bearer.empty()) {
    auth = "Bearer " + bearer;
    esp_http_client_set_header(c, "Authorization", auth.c_str());
    esp_http_client_set_header(c, "anthropic-beta", cqcore::OAUTH_BETA);
  }
  esp_err_t err = esp_http_client_open(c, body.size());
  if (err == ESP_OK) {
    if (!body.empty() && esp_http_client_write(c, body.data(), body.size()) != (int) body.size())
      err = ESP_FAIL;
    if (err == ESP_OK && esp_http_client_fetch_headers(c) >= 0) {
      r.status = esp_http_client_get_status_code(c);
      char buf[512];
      int n;
      while ((n = esp_http_client_read(c, buf, sizeof(buf))) > 0) {
        if (r.body.size() + n > MAX_BODY) {
          r.truncated = true;
          break;
        }
        r.body.append(buf, n);
      }
      std::memset(buf, 0, sizeof(buf));
      // A body cut off mid-read is a transport error, not a changed endpoint.
      if (!r.truncated && (n < 0 || !esp_http_client_is_complete_data_received(c))) {
        ESP_LOGW(TAG, "HTTPS %s: response incomplete (HTTP %d)", url, r.status);
        wipe(r.body);
        r.status = 0;
      }
    }
  }
  if (err != ESP_OK)
    ESP_LOGW(TAG, "HTTPS %s failed: %s", url, esp_err_to_name(err));
  esp_http_client_close(c);
  esp_http_client_cleanup(c);
  wipe(auth);
  return r;
}

cqcore::TokenOutcome ClaudeQuota::token_request_(const std::string &form, const std::string &json,
                                                 const std::string &old_refresh, cqcore::TokenSet &out, int &status,
                                                 std::string &summary, int &retry_after) {
  // Form-encoded first, JSON once as a fallback: as ha-claude-usage does.
  HttpResp r = this->https_(true, cqcore::OAUTH_TOKEN_URL, "application/x-www-form-urlencoded", form, "");
  auto o = cqcore::parse_token_response(r.status, r.truncated ? std::string() : r.body, ::time(nullptr), old_refresh,
                                        out, true);
  if (o == cqcore::TokenOutcome::RETRY_AS_JSON) {
    ESP_LOGI(TAG, "Token endpoint: %s, retrying as JSON", cqcore::token_error_summary(r.status, r.body).c_str());
    wipe(r.body);
    r = this->https_(true, cqcore::OAUTH_TOKEN_URL, "application/json", json, "");
    o = cqcore::parse_token_response(r.status, r.truncated ? std::string() : r.body, ::time(nullptr), old_refresh,
                                     out, false);
    if (o == cqcore::TokenOutcome::RETRY_AS_JSON)
      o = cqcore::TokenOutcome::REJECTED;
  }
  status = r.status;
  summary = cqcore::token_error_summary(r.status, r.body);
  retry_after = r.retry_after;
  wipe(r.body);  // a 200 body holds the tokens
  ESP_LOGI(TAG, "Token endpoint: %s", summary.c_str());
  return o;
}

static std::string json_body(std::initializer_list<std::pair<const char *, const std::string *>> kv) {
  JsonDocument doc;
  for (auto &p : kv)
    doc[p.first] = *p.second;
  std::string s;
  serializeJson(doc, s);
  return s;
}

void ClaudeQuota::do_exchange_(const std::string &code, const std::string &state, const std::string &verifier) {
  this->set_status_(Status::SIGNING_IN);
  using cqcore::url_encode;
  const std::string grant = "authorization_code", client = cqcore::OAUTH_CLIENT_ID,
                    redirect = cqcore::OAUTH_REDIRECT_URI;
  std::string form = "grant_type=authorization_code&code=" + url_encode(code) + "&state=" + url_encode(state) +
                     "&client_id=" + url_encode(client) + "&redirect_uri=" + url_encode(redirect) +
                     "&code_verifier=" + url_encode(verifier);
  std::string json = json_body({{"grant_type", &grant},
                                {"code", &code},
                                {"state", &state},
                                {"client_id", &client},
                                {"redirect_uri", &redirect},
                                {"code_verifier", &verifier}});
  uint32_t gen = this->signout_gen_.load();
  cqcore::TokenSet t;
  int status = 0, retry_after = 0;
  std::string summary;
  auto o = this->token_request_(form, json, "", t, status, summary, retry_after);
  wipe(form);
  wipe(json);

  bool saved = false;
  if (o == cqcore::TokenOutcome::OK && gen != this->signout_gen_.load()) {
    // Signed out (BOOT key) while the exchange was in flight: drop the result.
    o = cqcore::TokenOutcome::REJECTED;
    summary = "signed out meanwhile";
  }
  if (o == cqcore::TokenOutcome::OK) {
    saved = this->save_tokens_(t, gen, true);
    wipe(this->tokens_.access_token);
    wipe(this->tokens_.refresh_token);
    this->tokens_ = t;
    this->schedule_(0);
    this->backoff_ms_ = 0;
  }
  wipe(t.access_token);
  wipe(t.refresh_token);

  Lock l(this->mu_);
  using O = cqcore::TokenOutcome;
  this->pair_message_error_ = o != O::OK;
  switch (o) {
    case O::OK:
      this->have_tokens_ = true;
      this->auth_expired_ = false;
      // Possibly another account: drop the previous one's numbers.
      this->usage_ = cqcore::Usage{};
      this->usage_time_ = 0;
      this->pairing_requested_ = false;
      this->session_valid_ = false;
      this->pair_message_ = saved ? "Signed in. The display will show your usage in a few seconds."
                                  : "Signed in, but saving to the display's memory failed, so a power cut "
                                    "will need a new sign-in.";
      this->status_ = Status::STARTING;
      this->poll_now_.store(true);
      break;
    case O::INVALID_GRANT:
      this->session_valid_ = false;
      this->pair_message_ = "Claude did not accept that code. It may have expired or been used already. "
                            "Tap \"Sign in with Claude\" again for a fresh one.";
      break;
    case O::RATE_LIMITED:
      this->pair_message_ = "Claude is limiting sign-in attempts right now. Wait a few minutes, then paste the "
                            "code again (or get a fresh one).";
      break;
    case O::TRANSIENT:
      this->pair_message_ = "Could not reach Claude to finish signing in. Check the display's Wi-Fi, then paste "
                            "the code again.";
      break;
    default:
      this->session_valid_ = false;
      this->pair_message_ = "Sign-in failed (" + summary + "). Tap \"Sign in with Claude\" again for a fresh code.";
      break;
  }
  if (o != O::OK) {
    if (this->have_tokens_) {
      // The current sign-in still works: poll now so the screen shows its real
      // state instead of "Loading..." until the next scheduled poll.
      this->status_ = Status::STARTING;
      this->poll_now_.store(true);
    } else {
      this->status_ = this->auth_expired_ ? Status::AUTH_EXPIRED : Status::NOT_PAIRED;
    }
  }
  this->version_++;
}

bool ClaudeQuota::do_refresh_() {
  using cqcore::url_encode;
  const std::string grant = "refresh_token", client = cqcore::OAUTH_CLIENT_ID;
  std::string refresh = this->tokens_.refresh_token;
  std::string form = "grant_type=refresh_token&refresh_token=" + url_encode(refresh) + "&client_id=" +
                     url_encode(client);
  std::string json = json_body({{"grant_type", &grant}, {"refresh_token", &refresh}, {"client_id", &client}});
  uint32_t gen = this->signout_gen_.load();
  cqcore::TokenSet t;
  int status = 0, retry_after = 0;
  std::string summary;
  auto o = this->token_request_(form, json, refresh, t, status, summary, retry_after);
  wipe(form);
  wipe(json);
  wipe(refresh);

  using O = cqcore::TokenOutcome;
  if (o == O::OK) {
    if (gen != this->signout_gen_.load()) {
      wipe(t.access_token);
      wipe(t.refresh_token);
      return false;
    }
    if (!this->save_tokens_(t, gen, false))  // first, before the new access token is used
      ESP_LOGW(TAG, "Rotated refresh token is in RAM only; a power cut now needs a new sign-in");
    wipe(this->tokens_.access_token);
    wipe(this->tokens_.refresh_token);
    this->tokens_ = t;
    wipe(t.access_token);
    wipe(t.refresh_token);
    return true;
  }
  wipe(t.access_token);
  wipe(t.refresh_token);
  if (o == O::INVALID_GRANT) {
    // Definitive: the refresh token is dead (revoked, or rotated and lost).
    ESP_LOGW(TAG, "Refresh token rejected (%s); sign in again", summary.c_str());
    this->erase_tokens_();
    Lock l(this->mu_);
    this->have_tokens_ = false;
    this->auth_expired_ = true;
    this->status_ = Status::AUTH_EXPIRED;
    this->version_++;
    return false;
  }
  if (o == O::RATE_LIMITED) {
    this->backoff_ms_ = std::min<uint32_t>(this->backoff_ms_ ? this->backoff_ms_ * 2 : this->update_interval_ms_,
                                           RATE_LIMIT_MAX_MS);
    this->schedule_(std::max<uint32_t>(this->backoff_ms_, retry_after * 1000u));
    this->set_status_(Status::RATE_LIMITED);
    return false;
  }
  if (o == O::TRANSIENT) {
    this->backoff_ms_ = std::min<uint32_t>(this->backoff_ms_ ? this->backoff_ms_ * 2 : OFFLINE_RETRY_MS,
                                           OFFLINE_RETRY_MAX_MS);
    this->schedule_(this->backoff_ms_);
    this->set_status_(Status::OFFLINE);
    return false;
  }
  // Other 4xx (a WAF page, a changed endpoint): keep the tokens, show the
  // sign-in QR, and keep trying slowly in case it clears.
  ESP_LOGW(TAG, "Refresh failed (%s); keeping tokens, retrying in 30 min", summary.c_str());
  this->schedule_(AUTH_RETRY_MS);
  Lock l(this->mu_);
  if (status == 404) {
    this->status_ = Status::ENDPOINT_CHANGED;
  } else {
    this->auth_expired_ = true;
    this->status_ = Status::AUTH_EXPIRED;
  }
  this->version_++;
  return false;
}

void ClaudeQuota::do_poll_() {
  int64_t now = ::time(nullptr);
  bool refreshed = false;
  if (this->tokens_.access_token.empty() || this->tokens_.expires_at - now < (int64_t) this->refresh_margin_s_) {
    if (!this->do_refresh_())
      return;
    refreshed = true;
  }
  for (int attempt = 0; attempt < 2; attempt++) {
    HttpResp r = this->https_(false, cqcore::USAGE_URL, nullptr, "", this->tokens_.access_token);
    if (r.status == 200 && !r.truncated) {
      // The usage body holds no secrets; log it at DEBUG to check the schema on new hardware.
      for (size_t i = 0; i < r.body.size(); i += 200)
        ESP_LOGD(TAG, "usage %u: %.*s", (unsigned) i, (int) std::min<size_t>(200, r.body.size() - i),
                 r.body.c_str() + i);
      cqcore::Usage u;
      auto p = cqcore::parse_usage(r.body, u);
      this->schedule_(this->update_interval_ms_);
      this->backoff_ms_ = 0;
      if (p == cqcore::UsageParse::OK) {
        this->publish_usage_(u, ::time(nullptr));
        Lock l(this->mu_);
        this->auth_expired_ = false;
        if (this->status_ != Status::OK) {
          this->status_ = Status::OK;
          this->version_++;
        }
        ESP_LOGI(TAG, "Usage: session %.0f%%, weekly %.0f%%, %u model limit(s)", u.session.pct, u.weekly.pct,
                 (unsigned) u.models.size());
      } else {
        ESP_LOGW(TAG, "Usage response not recognised (%s, %u bytes)",
                 p == cqcore::UsageParse::BAD_JSON ? "not JSON" : "no known windows", (unsigned) r.body.size());
        this->set_status_(Status::ENDPOINT_CHANGED);
      }
      return;
    }
    ESP_LOGW(TAG, "Usage request: HTTP %d", r.status);
    if ((r.status == 401 || r.status == 403) && !refreshed) {
      if (!this->do_refresh_())
        return;
      refreshed = true;
      continue;
    }
    if (r.status == 401 || r.status == 403) {
      this->schedule_(AUTH_RETRY_MS);
      Lock l(this->mu_);
      this->auth_expired_ = true;
      this->status_ = Status::AUTH_EXPIRED;
      this->version_++;
      return;
    }
    if (r.status == 404 || r.status == 410 || (r.status == 200 && r.truncated)) {
      this->schedule_(this->update_interval_ms_);
      this->set_status_(Status::ENDPOINT_CHANGED);
      return;
    }
    if (r.status == 429) {
      this->backoff_ms_ = std::min<uint32_t>(this->backoff_ms_ ? this->backoff_ms_ * 2 : this->update_interval_ms_,
                                             RATE_LIMIT_MAX_MS);
      this->schedule_(std::max<uint32_t>(this->backoff_ms_, r.retry_after * 1000u));
      this->set_status_(Status::RATE_LIMITED);
      return;
    }
    this->backoff_ms_ =
        std::min<uint32_t>(this->backoff_ms_ ? this->backoff_ms_ * 2 : OFFLINE_RETRY_MS, OFFLINE_RETRY_MAX_MS);
    this->schedule_(this->backoff_ms_);
    this->set_status_(Status::OFFLINE);
    return;
  }
}

// ================================================================= web UI ==

bool ClaudeQuota::pairing_open_() const {
  return !this->have_tokens_ || this->auth_expired_ ||
         (this->pairing_requested_ && !after(millis(), this->pairing_until_ms_));
}

void ClaudeQuota::ensure_session_() {
  uint32_t now = millis();
  if (this->session_valid_ && now - this->session_created_ms_ < SESSION_MAX_AGE_MS)
    return;
  wipe(this->session_verifier_);
  this->session_verifier_ = random_b64url(32);  // 43 chars, as in RFC 7636
  this->session_state_ = random_b64url(24);
  this->session_url_ = cqcore::build_authorize_url(cqcore::pkce_challenge(this->session_verifier_),
                                                   this->session_state_, this->scopes_);
  this->session_created_ms_ = now;
  this->session_valid_ = true;
}

// Accept only Host headers that name the device directly (an IPv4 literal,
// optionally with a port, or an mDNS name), so a DNS-rebinding page under some
// other hostname cannot pass the same-origin check.
static bool is_ipv4_literal(const std::string &h) {
  unsigned a, b, c, d;
  char tail;
  return sscanf(h.c_str(), "%3u.%3u.%3u.%3u%c", &a, &b, &c, &d, &tail) == 4 && a < 256 && b < 256 && c < 256 &&
         d < 256 && h.find_first_not_of("0123456789.") == std::string::npos;
}

static bool host_ok(AsyncWebServerRequest *request) {
  auto host = request->get_header("Host");
  if (!host.has_value() || host->empty() || host->size() > 64)
    return false;
  std::string h = *host;
  size_t colon = h.find(':');
  if (colon != std::string::npos)
    h.resize(colon);
  if (is_ipv4_literal(h))
    return true;
  // Only this device's own mDNS name, not any *.local (some networks run a
  // real DNS zone under .local).
  std::string own = App.get_name() + ".local";
  return h.size() == own.size() && std::equal(h.begin(), h.end(), own.begin(), [](char x, char y) {
           return tolower((unsigned char) x) == tolower((unsigned char) y);
         });
}

bool ClaudeQuota::canHandle(AsyncWebServerRequest *request) const {
  char buf[AsyncWebServerRequest::URL_BUF_SIZE];
  StringRef url = request->url_to(buf);
  // captive_portal compiles in ESPHome's web firmware upload (POST /update),
  // which takes unauthenticated firmware on the hotspot and, because this
  // component keeps port 80 open, on the home network too. New firmware could
  // read the token from flash. The first handler that accepts a request gets
  // it, and this one is registered before the upload handler, so claim every
  // POST /update here, on any network and under any Host, and refuse it.
  if (request->method() == HTTP_POST && url == "/update")
    return true;
  // Everything else only on the home network; the captive portal owns the hotspot.
  if (!this->wifi_up_.load() || !host_ok(request))
    return false;
  if (request->method() == HTTP_GET)
    return url == "/";
  if (request->method() == HTTP_POST)
    return url == "/pair" || url == "/tz";
  return false;
}

static const char PAGE_HEAD[] =
    "<!doctype html><html lang=en><head><meta charset=utf-8>"
    "<meta name=viewport content='width=device-width,initial-scale=1'>"
    "<title>Claude quota display</title><style>"
    "body{font:16px/1.45 system-ui,sans-serif;max-width:34em;margin:0 auto;padding:1em;background:#101418;color:#e0e0e0}"
    "h1{font-size:1.3em;color:#d97757}h2{font-size:1.05em;margin-top:1.6em}"
    "a.btn,button{display:inline-block;background:#d97757;color:#fff;border:0;border-radius:8px;padding:.7em 1.1em;"
    "font-size:1em;text-decoration:none;cursor:pointer}"
    "textarea,select{width:100%;box-sizing:border-box;font:1em monospace;padding:.6em;border-radius:6px;border:1px "
    "solid #444;background:#1c2228;color:#e0e0e0;margin-bottom:.6em}select{font-family:inherit}"
    ".msg{padding:.7em;border-radius:6px;background:#1f3324}.err{background:#3a1f1f}.small{color:#9aa4ae;font-size:.9em}"
    "</style>";

void ClaudeQuota::send_page_(AsyncWebServerRequest *request, int code, const std::string &body, bool refresh) {
  std::string page = PAGE_HEAD;
  if (refresh)
    page += "<meta http-equiv=refresh content=2>";
  page += "</head><body><h1>Claude quota display</h1>";
  page += body;
  page += "<p class=small>Firmware ";
#ifdef ESPHOME_PROJECT_VERSION
  page += ESPHOME_PROJECT_VERSION;
#else
  page += ESPHOME_VERSION;
#endif
  page += ". This page never shows or sends your Claude password or tokens.</p></body></html>";
  auto *res = request->beginResponse(code, "text/html; charset=utf-8", page);
  // ESPHome adds "Access-Control-Allow-Origin: *" to every response; narrow it
  // to this device so other sites cannot read the page.
  std::string origin = "http://";
  auto host = request->get_header("Host");
  origin += host.has_value() ? host.value() : std::string("invalid");
  res->addHeader("Access-Control-Allow-Origin", origin.c_str());
  res->addHeader("Cache-Control", "no-store");
  // Not "no-referrer": with it, browsers send "Origin: null" on form posts
  // (Fetch spec), and ESPHome's origin guard then refuses /pair and /tz with a
  // 403. "same-origin" still sends no referrer to other sites.
  res->addHeader("Referrer-Policy", "same-origin");
  res->addHeader("X-Frame-Options", "DENY");
  res->addHeader("Content-Security-Policy",
                 "default-src 'none'; style-src 'unsafe-inline'; form-action 'self'; frame-ancestors 'none'");
  request->send(res);
}

std::string ClaudeQuota::render_home_() {
  // mu_ held
  std::string b;
  if (this->pairing_open_()) {
    if (this->exchange_pending_ || this->status_ == Status::SIGNING_IN)
      return "<p class=msg>Signing in&hellip;</p>";
    this->ensure_session_();
    if (!this->pair_message_.empty())
      b += std::string("<p class='msg") + (this->pair_message_error_ ? " err" : "") + "'>" +
           html_escape(this->pair_message_) + "</p>";
    if (this->have_tokens_ && !this->auth_expired_)
      b += "<p class=small>The current sign-in keeps working until you finish this one.</p>";
    b += "<h2>1. Sign in</h2><p><a class=btn target=_blank rel='noopener noreferrer' href=\"";
    b += html_escape(this->session_url_);
    b += "\">Sign in with Claude</a></p><p class=small>Opens claude.ai in a new tab. Approve access, then copy the "
         "code Claude shows you and come back to this tab. If the Claude app opens instead, long-press the button "
         "and open it in the browser.</p>"
         "<h2>2. Paste the code</h2><form method=post action=/pair>"
         "<textarea name=code rows=3 maxlength=800 required autocomplete=off autocapitalize=off autocorrect=off spellcheck=false "
         "placeholder='Paste the code here'></textarea><button>Finish sign-in</button></form>";
  } else {
    if (!this->pair_message_.empty() && !this->pair_message_error_)
      b += "<p class=msg>" + html_escape(this->pair_message_) + "</p>";
    b += "<p>This display is signed in";
    if (this->usage_time_ > 0) {
      int64_t age = ::time(nullptr) - this->usage_time_;
      char t[64];
      snprintf(t, sizeof(t), "; usage last updated %d min ago", (int) std::max<int64_t>(0, age / 60));
      b += t;
    }
    b += ".</p><p class=small>To sign in again, for example with another account, hold the BOOT button for 3 "
         "seconds and let go, then scan the new QR code.</p>";
  }
  b += "<h2>Clock</h2><form method=post action=/tz><select name=tz>";
  for (size_t i = 0; i < cqcore::TIMEZONE_COUNT; i++) {
    b += "<option value='";
    b += cqcore::TIMEZONES[i].id;
    b += (int) i == this->tz_index_ ? "' selected>" : "'>";
    b += cqcore::TIMEZONES[i].label;
    b += "</option>";
  }
  b += "</select><button>Save timezone</button></form>";
  return b;
}

void ClaudeQuota::handleRequest(AsyncWebServerRequest *request) {
  char buf[AsyncWebServerRequest::URL_BUF_SIZE];
  StringRef url = request->url_to(buf);

  if (url == "/update") {
    ESP_LOGW(TAG, "Refused a network firmware upload");
    auto *res = request->beginResponse(403, "text/plain", "Network firmware upload is disabled.");
    res->addHeader("Connection", "close");
    request->send(res);
    return;
  }

  if (request->method() == HTTP_GET) {
    std::string body;
    bool refresh;
    {
      Lock l(this->mu_);
      body = this->render_home_();
      refresh = this->exchange_pending_ || this->status_ == Status::SIGNING_IN;
    }
    this->send_page_(request, 200, body, refresh);
    return;
  }

  if (url == "/tz") {
    int idx = cqcore::find_timezone(request->arg("tz").c_str());
    if (idx >= 0)
      this->defer([this, idx]() { this->apply_timezone_(idx, true); });
    request->redirect("/");
    return;
  }

  // POST /pair
  std::string pasted = request->arg("code");
  std::string code, state;
  bool notify = false, closed = false;
  {
    Lock l(this->mu_);
    closed = !this->pairing_open_();
    if (!closed)
      this->pair_message_error_ = true;
    if (closed) {
      // answered below, after the lock is released
    } else if (this->exchange_pending_ || this->status_ == Status::SIGNING_IN) {
      // already working on one
    } else if (!cqcore::parse_pasted_code(pasted, code, state)) {
      this->pair_message_ = "That does not look like a sign-in code. Copy the whole code Claude shows you and "
                            "paste it again.";
    } else if (!this->session_valid_) {
      this->pair_message_ = "That sign-in link has expired. Tap \"Sign in with Claude\" again and use the new code.";
    } else if (!state.empty() && !cqcore::safe_equals(state, this->session_state_)) {
      // A bare code (no #state) is accepted: PKCE still binds it to this
      // device's verifier, and the token request carries our own state.
      this->pair_message_ = "That code is from a different sign-in attempt (maybe an older tab). Tap \"Sign in "
                            "with Claude\" again and paste the new code.";
    } else {
      this->exchange_code_ = code;
      this->exchange_pending_ = true;
      this->status_ = Status::SIGNING_IN;
      this->pair_message_.clear();
      this->pair_message_error_ = false;
      this->version_++;
      notify = true;
    }
  }
  wipe(pasted);
  wipe(code);
  if (closed) {
    this->send_page_(request, 403,
                     "<p class='msg err'>Sign-in is closed because this display is already signed in. Hold the "
                     "BOOT button for 3 seconds to open it again.</p>",
                     false);
    return;
  }
  if (notify && this->worker_ != nullptr)
    xTaskNotifyGive(this->worker_);
  request->redirect("/");
}

// ================================================================== screen ==

bool ClaudeQuota::show_qr() const {
  switch (this->status_view_) {
    case Status::WIFI_SETUP:
    case Status::NOT_PAIRED:
    case Status::SIGNING_IN:
    case Status::AUTH_EXPIRED:
      return true;
    case Status::NO_WIFI:
      return this->ap_active_view_;
    case Status::WAITING_TIME:
      // A BOOT press still shows the address, so a network that blocks NTP
      // can be diagnosed from the page.
      return this->pairing_view_;
    default:
      return this->pairing_view_ || this->auth_expired_view_;
  }
}

std::string ClaudeQuota::qr_text() const {
  if (this->status_view_ == Status::WIFI_SETUP || this->status_view_ == Status::NO_WIFI)
    return cqcore::wifi_qr_open(this->ap_ssid_view_);
  return "http://" + this->ip_view_ + "/";
}

std::string ClaudeQuota::qr_title() const {
  switch (this->status_view_) {
    case Status::WIFI_SETUP:
      return "Set up Wi-Fi";
    case Status::NO_WIFI:
      return "No Wi-Fi";
    case Status::SIGNING_IN:
      return "Signing in...";
    case Status::NOT_PAIRED:
      return "Sign in to Claude";
    case Status::WAITING_TIME:
      return "Syncing clock";
    default:
      return "Sign in again";
  }
}

std::string ClaudeQuota::qr_body() const {
  switch (this->status_view_) {
    case Status::WIFI_SETUP:
      return "Scan to join the\nhotspot, then pick\nyour Wi-Fi.\n" + this->ap_ssid_view_;
    case Status::NO_WIFI:
      return "Retrying. To change\nWi-Fi, scan to join\n" + this->ap_ssid_view_;
    case Status::SIGNING_IN:
      return "Almost done.\nCheck your phone.";
    case Status::WAITING_TIME:
      return "No clock yet: is\nNTP blocked? Page:\nhttp://" + this->ip_view_ + "/";
    default:
      return "Scan with your\nphone, or open\nhttp://" + this->ip_view_ + "/";
  }
}

std::string ClaudeQuota::problem_text() const {
  switch (this->status_view_) {
    case Status::STARTING:
      return "Loading...";
    case Status::WAITING_TIME:
      return "Syncing clock";
    case Status::OFFLINE:
      return "Offline";
    case Status::RATE_LIMITED:
      return "Rate limited";
    case Status::ENDPOINT_CHANGED:
      return "Endpoint changed";
    case Status::AUTH_EXPIRED:
      return "Sign in again";
    case Status::NO_WIFI:
    case Status::WIFI_SETUP:
      return "No Wi-Fi";
    case Status::OK: {
      int64_t age = this->data_age();
      if (age > 3 * (int64_t) (this->update_interval_ms_ / 1000))
        return "Stale";
      return "";
    }
    default:
      return "";
  }
}

uint32_t ClaudeQuota::status_color() const {
  switch (this->status_view_) {
    case Status::OK:
      return this->problem_text().empty() ? 0x4CAF50 : 0xF5A623;
    case Status::OFFLINE:
    case Status::RATE_LIMITED:
      return 0xF5A623;
    case Status::STARTING:
    case Status::WAITING_TIME:
    case Status::SIGNING_IN:
      return 0x6B7580;
    default:
      return 0xF44336;
  }
}

std::string ClaudeQuota::status_icon() const {
  switch (this->status_view_) {
    case Status::ENDPOINT_CHANGED:
    case Status::AUTH_EXPIRED:
    case Status::NOT_PAIRED:
      return "\uF071";  // warning
    default:
      return "\uF1EB";  // wifi
  }
}

int64_t ClaudeQuota::data_age() const {
  if (this->usage_time_view_ <= 0)
    return -1;
  return ::time(nullptr) - this->usage_time_view_;
}

bool ClaudeQuota::has_row(int row) const {
  if (row == 0)
    return this->usage_view_.has_session;
  if (row == 1)
    return this->usage_view_.has_weekly;
  return !this->usage_view_.models.empty();
}

float ClaudeQuota::row_pct(int row) const {
  if (!this->has_row(row))
    return -1;
  if (row == 0)
    return this->usage_view_.session.pct;
  if (row == 1)
    return this->usage_view_.weekly.pct;
  return this->usage_view_.models[this->model_cursor_ % this->usage_view_.models.size()].pct;
}

std::string ClaudeQuota::row_label(int row) const {
  if (row == 0)
    return "Session (5h)";
  if (row == 1)
    return "Weekly (all)";
  if (this->usage_view_.models.empty())
    return "Weekly model";
  return this->usage_view_.models[this->model_cursor_ % this->usage_view_.models.size()].label;
}

std::string ClaudeQuota::row_reset(int row) const {
  if (!this->has_row(row))
    return "--";
  int64_t now = ::time(nullptr);
  if (row == 0)
    return cqcore::reset_text(this->usage_view_.session.resets_at, now);
  if (row == 1)
    return cqcore::reset_text(this->usage_view_.weekly.resets_at, now);
  const auto &m = this->usage_view_.models[this->model_cursor_ % this->usage_view_.models.size()];
  if (m.resets_at == 0)
    return "";
  return cqcore::reset_text(m.resets_at, now);
}

}  // namespace esphome::claude_quota
