#pragma once

#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/components/web_server_base/web_server_base.h"

#include "core.h"

#include <atomic>
#include <functional>
#include <string>
#include <vector>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

namespace esphome::claude_quota {

/// What the screen should say. Ordered roughly by how the device gets there.
enum class Status : uint8_t {
  STARTING,          // boot, nothing known yet
  WIFI_SETUP,        // no saved Wi-Fi: hotspot + captive portal
  NO_WIFI,           // Wi-Fi saved but not connected
  WAITING_TIME,      // connected, SNTP not synced yet
  NOT_PAIRED,        // no tokens: show the pairing QR
  SIGNING_IN,        // exchanging a pasted code
  OK,                // usage is fresh
  AUTH_EXPIRED,      // refresh token rejected: pair again
  ENDPOINT_CHANGED,  // usage endpoint 404 / unparseable
  RATE_LIMITED,      // 429 from usage or token endpoint
  OFFLINE,           // Claude unreachable (DNS, TLS, 5xx); last numbers kept
};

class ClaudeQuota : public Component, public AsyncWebHandler {
 public:
  // ---- config (from __init__.py) ----
  void set_user_agent(const char *ua) { this->user_agent_ = ua; }
  void set_scopes(const char *s) { this->scopes_ = s; }
  void set_update_interval(uint32_t ms) { this->update_interval_ms_ = ms; }
  void set_refresh_margin(uint32_t s) { this->refresh_margin_s_ = s; }
  void set_default_timezone(const char *id) { this->default_tz_ = id; }
  void set_base(web_server_base::WebServerBase *base) { this->base_ = base; }
  void add_on_change_callback(std::function<void()> &&cb) { this->callbacks_.push_back(std::move(cb)); }

  // ---- Component ----
  void setup() override;
  void loop() override;
  void dump_config() override;
  // Just ahead of ESPHome's WebServerOTAComponent (AFTER_WIFI), so this handler
  // is registered first and answers POST /update before it can (see canHandle).
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI + 1.0f; }

  // ---- AsyncWebHandler (pairing / status pages) ----
  bool canHandle(AsyncWebServerRequest *request) const override;
  void handleRequest(AsyncWebServerRequest *request) override;
  bool isRequestHandlerTrivial() const override { return false; }
  /// Firmware uploads to POST /update are swallowed here and refused in handleRequest.
  void handleUpload(AsyncWebServerRequest *request, const std::string &filename, size_t index, uint8_t *data,
                    size_t len, bool final) override {}

  // ---- actions (BOOT key, OTA hooks) ----
  /// Open the pairing pages for 15 minutes; the current sign-in keeps working until a new one succeeds.
  void start_pairing();
  /// Forget the tokens (NVS) now. Used before a factory reset.
  void sign_out();
  /// Hold off new HTTPS requests for `ms` (keeps TLS memory free for an OTA check).
  void pause_for(uint32_t ms);
  /// Hold off until set_paused(false) (OTA in progress).
  void set_paused(bool p) { this->paused_.store(p); }
  /// An HTTPS request is in flight.
  bool busy() const { return this->busy_.load(); }
  /// Advance the third row to the next model-scoped limit.
  void next_model();
  /// Ask for a usage poll now.
  void request_update();

  // ---- state for the screen (main loop only) ----
  Status status() const { return this->status_view_; }
  bool show_qr() const;
  std::string qr_text() const;
  std::string qr_title() const;
  std::string qr_body() const;
  /// Short header text when something is wrong ("Offline"), empty when all is well.
  std::string problem_text() const;
  uint32_t status_color() const;
  std::string status_icon() const;
  /// Rows: 0 = session, 1 = weekly (all), 2 = current model-scoped weekly limit.
  bool has_row(int row) const;
  float row_pct(int row) const;
  std::string row_label(int row) const;
  std::string row_reset(int row) const;
  int64_t last_update() const { return this->usage_time_view_; }
  /// Seconds since the last good poll, or -1.
  int64_t data_age() const;

 protected:
  // ---- worker task (all HTTPS and token NVS writes happen here) ----
  static void worker_entry_(void *arg);
  void worker_loop_();
  void do_exchange_(const std::string &code, const std::string &state, const std::string &verifier);
  void do_poll_();
  /// Returns true with fresh tokens in tokens_, false if the caller should stop (status already set).
  bool do_refresh_();
  cqcore::TokenOutcome token_request_(const std::string &form, const std::string &json, const std::string &old_refresh,
                                      cqcore::TokenSet &out, int &status, std::string &summary, int &retry_after);

  struct HttpResp {
    int status{0};
    std::string body;
    int retry_after{0};
    bool truncated{false};
  };
  HttpResp https_(bool post, const char *url, const char *content_type, const std::string &body,
                  const std::string &bearer);

  // ---- persistence ----
  void load_tokens_();
  bool save_tokens_(cqcore::TokenSet &t, uint32_t signout_gen, bool erase_other);
  void erase_tokens_();
  void load_timezone_();
  void apply_timezone_(int index, bool save);

  // ---- pairing ----
  bool pairing_open_() const;  // mu_ held
  void ensure_session_();      // mu_ held
  void send_page_(AsyncWebServerRequest *request, int code, const std::string &body, bool refresh);
  std::string render_home_();

  // ---- shared state (worker <-> loop <-> httpd), guarded by mu_ ----
  void set_status_(Status s);  // takes mu_
  void publish_usage_(const cqcore::Usage &u, int64_t when);

  SemaphoreHandle_t mu_{nullptr};
  SemaphoreHandle_t nvs_mu_{nullptr};
  TaskHandle_t worker_{nullptr};

  // config
  web_server_base::WebServerBase *base_{nullptr};
  const char *user_agent_{""};
  const char *scopes_{"user:profile user:inference"};
  const char *default_tz_{"America/Chicago"};
  uint32_t update_interval_ms_{300000};
  uint32_t refresh_margin_s_{300};
  std::vector<std::function<void()>> callbacks_;

  // guarded by mu_
  Status status_{Status::STARTING};
  cqcore::Usage usage_;
  int64_t usage_time_{0};
  uint32_t version_{0};
  bool have_tokens_{false};
  bool auth_expired_{false};
  bool pairing_requested_{false};
  uint32_t pairing_until_ms_{0};
  bool session_valid_{false};
  std::string session_verifier_;
  std::string session_state_;
  std::string session_url_;
  uint32_t session_created_ms_{0};
  bool exchange_pending_{false};
  std::string exchange_code_;
  std::string pair_message_;
  bool pair_message_error_{false};
  std::string ip_;
  bool wifi_connected_{false};
  int tz_index_{1};

  // worker-owned
  cqcore::TokenSet tokens_;
  int active_slot_{0};  // 0 none, 1 = tok_a newest, 2 = tok_b newest
  uint32_t sched_at_ms_{0};     // wrap-safe: due when millis() - sched_at_ms_ >= sched_delay_ms_
  uint32_t sched_delay_ms_{0};
  void schedule_(uint32_t delay_ms) {
    this->sched_at_ms_ = millis();
    this->sched_delay_ms_ = delay_ms;
  }
  uint32_t backoff_ms_{0};

  std::atomic<bool> wifi_up_{false};
  std::atomic<bool> busy_{false};
  std::atomic<bool> paused_{false};
  std::atomic<uint32_t> pause_until_ms_{0};
  std::atomic<bool> pause_active_{false};
  std::atomic<bool> poll_now_{false};
  std::atomic<uint32_t> signout_gen_{0};

  // loop-owned copies for the screen
  Status status_view_{Status::STARTING};
  cqcore::Usage usage_view_;
  int64_t usage_time_view_{0};
  uint32_t seen_version_{0xFFFFFFFF};
  size_t model_cursor_{0};
  bool wifi_setup_view_{false};
  bool ap_active_view_{false};
  std::string ap_ssid_view_;
  std::string ip_view_;
  bool pairing_view_{false};
  bool auth_expired_view_{false};
};

class ChangeTrigger : public Trigger<> {
 public:
  explicit ChangeTrigger(ClaudeQuota *parent) {
    parent->add_on_change_callback([this]() { this->trigger(); });
  }
};

}  // namespace esphome::claude_quota
