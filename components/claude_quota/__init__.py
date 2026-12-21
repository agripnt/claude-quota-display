"""Claude quota: OAuth (PKCE, manual code paste) + usage polling, standalone.

Talks to claude.ai / platform.claude.com / api.anthropic.com directly from the
device. See README.md for the risks of the approach.
"""

from esphome import automation
import esphome.codegen as cg
from esphome.components import esp32, web_server_base
from esphome.components.web_server_base import CONF_WEB_SERVER_BASE_ID
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_TRIGGER_ID, CONF_UPDATE_INTERVAL

CODEOWNERS = []
DEPENDENCIES = ["wifi", "time", "esp32"]
AUTO_LOAD = ["json", "web_server_base", "network"]

CONF_USER_AGENT = "user_agent"
CONF_SCOPES = "scopes"
CONF_DEFAULT_TIMEZONE = "default_timezone"
CONF_ON_CHANGE = "on_change"
CONF_REFRESH_MARGIN = "refresh_margin"

# Keep in sync with tz.h
TIMEZONES = [
    "America/New_York",
    "America/Chicago",
    "America/Denver",
    "America/Phoenix",
    "America/Los_Angeles",
    "America/Anchorage",
    "Pacific/Honolulu",
    "UTC",
    "Europe/London",
    "Europe/Berlin",
    "Asia/Kolkata",
    "Asia/Tokyo",
    "Australia/Sydney",
]

claude_quota_ns = cg.esphome_ns.namespace("claude_quota")
ClaudeQuota = claude_quota_ns.class_("ClaudeQuota", cg.Component)
ChangeTrigger = claude_quota_ns.class_("ChangeTrigger", automation.Trigger.template())


def _user_agent(value):
    value = cv.string_strict(value)
    if value.lower().startswith("claude-code"):
        # Anthropic rate limits claude-code/* agents from non-CLI clients; be honest.
        raise cv.Invalid("Use this firmware's own name, not a claude-code User-Agent")
    return value


CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(ClaudeQuota),
        cv.GenerateID(CONF_WEB_SERVER_BASE_ID): cv.use_id(
            web_server_base.WebServerBase
        ),
        cv.Required(CONF_USER_AGENT): _user_agent,
        cv.Optional(CONF_SCOPES, default="user:profile user:inference"): cv.string_strict,
        cv.Optional(CONF_UPDATE_INTERVAL, default="5min"): cv.All(
            cv.positive_time_period_milliseconds,
            cv.Range(min=cv.TimePeriod(seconds=60)),
        ),
        cv.Optional(CONF_REFRESH_MARGIN, default="5min"): cv.All(
            cv.positive_time_period_seconds, cv.Range(min=cv.TimePeriod(seconds=60))
        ),
        cv.Optional(CONF_DEFAULT_TIMEZONE, default="America/Chicago"): cv.one_of(
            *TIMEZONES
        ),
        cv.Optional(CONF_ON_CHANGE): automation.validate_automation(
            {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(ChangeTrigger)}
        ),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    # esp_http_client + TLS with the root CA bundle (ESPHome strips these unless asked).
    esp32.include_builtin_idf_component("esp_http_client")
    esp32.request_tls()
    esp32.require_certificate_bundle()
    # captive_portal auto-loads ota.web_server. Turn its upload off outside the
    # captive portal; ClaudeQuota::canHandle also claims POST /update first, which
    # covers the hotspot, where ESPHome allows uploads even with this define.
    cg.add_define("USE_WEBSERVER_OTA_DISABLED")

    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    base = await cg.get_variable(config[CONF_WEB_SERVER_BASE_ID])
    cg.add(var.set_base(base))
    cg.add(var.set_user_agent(config[CONF_USER_AGENT]))
    cg.add(var.set_scopes(config[CONF_SCOPES]))
    cg.add(var.set_update_interval(config[CONF_UPDATE_INTERVAL]))
    cg.add(var.set_refresh_margin(config[CONF_REFRESH_MARGIN]))
    cg.add(var.set_default_timezone(config[CONF_DEFAULT_TIMEZONE]))
    for conf in config.get(CONF_ON_CHANGE, []):
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
        await automation.build_automation(trigger, [], conf)
