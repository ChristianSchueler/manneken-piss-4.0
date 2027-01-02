// (c) 2027, Christian Schüler, hello@christianschueler.at

// captive portal to change drink size, donation, minimum cup weight and dispensing timeout
// - opens a WPA2 WLAN. random password, generated once, kept in NVS and printed on startup
// - settings are stored in NVS as one uint64, 16 bits each: drink size in ml, donation in cents, cup weight in 0.1 g, timeout in s
// - dns_server.c/.h: unchanged copy from the ESP-IDF example "captive_portal"
// - on any error the application continues without the portal

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <math.h>
#include "esp_attr.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_wifi.h"
#include "bootloader_random.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "dns_server.h"
#include "log-buffer.h"
#include "settings-portal.h"

#define SETTINGS_NAMESPACE "settings"
#define WLAN_SSID "Manneken Piss 4.0"
#define WLAN_MAX_CONNECTIONS 4
#define WLAN_TX_POWER 34                    // unit: 0.25 dBm -> 8.5 dBm. low, to reduce current peaks
#define PASSWORD_LENGTH 10
#define PORTAL_URL "http://192.168.4.1/"    // default address of the ESP32 access point

#define DRINK_SIZE_MIN_ML 10
#define DRINK_SIZE_MAX_ML 500
#define DONATION_MIN_CENTS 10
#define DONATION_MAX_CENTS 2000
#define DONATION_STEP_CENTS 10              // smallest coin
#define CUP_MIN_DECIGRAMS 5                 // unit: 0.1 g -> 0.5 g
#define CUP_MAX_DECIGRAMS 1000              // 100 g
#define TIMEOUT_MIN_S 10
#define TIMEOUT_MAX_S 600

#define STARTING_MARKER 0x50155ED0

typedef struct {
    int drink_size_ml;
    int donation_cents;
    int cup_decigrams;      // minimum cup weight in 0.1 g
    int timeout_s;
} settings_t;

static nvs_handle_t settings_handle;
static int *settings_drink_size_ml;
static int *settings_donation_cents;
static float *settings_min_cup_weight_grams;
static int *settings_timeout_ms;

// survives a crash, but not a power loss. still set on startup = last portal start crashed
static RTC_NOINIT_ATTR uint32_t settings_starting;

static const char PAGE[] =
    "<!DOCTYPE html><html lang='de'><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'><title>Manneken Piss 4.0</title>"
    "<style>body{font:18px sans-serif;max-width:20em;margin:2em auto;padding:0 1em}"
    "label,input,button{display:block;width:100%%;box-sizing:border-box;font-size:18px}"
    "input,button{padding:.6em;margin:.3em 0 1.2em}"
    "pre{font-size:12px;height:24em;overflow:auto;white-space:pre-wrap;border:1px solid;padding:.5em}</style></head><body>"
    "<h1>Manneken Piss 4.0</h1><p><b>%s</b></p><form method='post' action='/save'>"
    "<label for='d'>Drinkgröße (ml)</label>"
    "<input id='d' name='drink' type='number' min='%d' max='%d' step='1' value='%d' required>"
    "<label for='e'>Spende (EUR)</label>"
    "<input id='e' name='donation' type='number' inputmode='decimal' min='%d.%02d' max='%d.%02d' step='0.10' value='%d.%02d' required>"
    "<label for='c'>Becher-Mindestgewicht (g)</label>"
    "<input id='c' name='cup' type='number' inputmode='decimal' min='%d.%d' max='%d.%d' step='0.1' value='%d.%d' required>"
    "<label for='t'>Timeout Ausgabe (Sekunden)</label>"
    "<input id='t' name='timeout' type='number' min='%d' max='%d' step='1' value='%d' required>"
    "<button>Speichern</button></form><h2>Log</h2><pre id='l'></pre>"
    // refresh the log every 2 s; scroll along unless the user has scrolled up
    "<script>const l=document.getElementById('l');async function u(){try{const r=await fetch('/log');"
    "if(r.ok){const t=await r.text(),b=l.scrollTop+l.clientHeight>=l.scrollHeight-5;"
    "if(t!==l.textContent){l.textContent=t;if(b)l.scrollTop=l.scrollHeight}}}catch(e){}setTimeout(u,2000)}u()</script>"
    "</body></html>";

static bool settings_valid(const settings_t *s) {
    return s->drink_size_ml >= DRINK_SIZE_MIN_ML && s->drink_size_ml <= DRINK_SIZE_MAX_ML &&
           s->donation_cents >= DONATION_MIN_CENTS && s->donation_cents <= DONATION_MAX_CENTS &&
           s->donation_cents % DONATION_STEP_CENTS == 0 &&
           s->cup_decigrams >= CUP_MIN_DECIGRAMS && s->cup_decigrams <= CUP_MAX_DECIGRAMS &&
           s->timeout_s >= TIMEOUT_MIN_S && s->timeout_s <= TIMEOUT_MAX_S;
}

// currently active settings
static settings_t settings_get() {
    return (settings_t) {
        .drink_size_ml = *settings_drink_size_ml,
        .donation_cents = *settings_donation_cents,
        .cup_decigrams = lroundf(*settings_min_cup_weight_grams * 10),
        .timeout_s = *settings_timeout_ms / 1000
    };
}

static void settings_apply(const settings_t *s) {
    *settings_drink_size_ml = s->drink_size_ml;
    *settings_donation_cents = s->donation_cents;
    *settings_min_cup_weight_grams = s->cup_decigrams / 10.f;
    *settings_timeout_ms = s->timeout_s * 1000;
}

// parse one number of the form data and multiply it, e.g. "2.50" with factor 100 -> 250
static bool settings_parse_number(const char *body, const char *key, int factor, int *result) {
    char text[16], *end;
    if (httpd_query_key_value(body, key, text, sizeof(text)) != ESP_OK) return false;

    float number = strtof(text, &end);
    if (end == text || *end != 0 || !(number >= 0 && number <= 10000)) return false;    // also catches nan
    *result = lroundf(number * factor);
    return true;
}

// parse form data, e.g. "drink=100&donation=2.00&cup=2.5&timeout=90"
static bool settings_parse(const char *body, settings_t *s) {
    return settings_parse_number(body, "drink", 1, &s->drink_size_ml) &&
           settings_parse_number(body, "donation", 100, &s->donation_cents) &&
           settings_parse_number(body, "cup", 10, &s->cup_decigrams) &&
           settings_parse_number(body, "timeout", 1, &s->timeout_s) &&
           settings_valid(s);
}

static uint64_t settings_pack(const settings_t *s) {
    return ((uint64_t)s->drink_size_ml << 48) | ((uint64_t)s->donation_cents << 32) | ((uint64_t)s->cup_decigrams << 16) | (uint64_t)s->timeout_s;
}

static settings_t settings_unpack(uint64_t value) {
    return (settings_t) {
        .drink_size_ml = value >> 48,
        .donation_cents = (value >> 32) & 0xFFFF,
        .cup_decigrams = (value >> 16) & 0xFFFF,
        .timeout_s = value & 0xFFFF
    };
}

static void settings_load() {
    settings_t s = settings_get();      // defaults
    uint64_t value;
    esp_err_t err = nvs_get_u64(settings_handle, "settings", &value);
    if (err == ESP_OK) s = settings_unpack(value);
    else if (err == ESP_ERR_NVS_NOT_FOUND) {
        // saved by an older version: drink size and donation only
        uint32_t old_value;
        err = nvs_get_u32(settings_handle, "values", &old_value);
        if (err == ESP_OK) {
            s.drink_size_ml = old_value >> 16;
            s.donation_cents = old_value & 0xFFFF;
        }
    }

    if (err == ESP_OK && settings_valid(&s)) settings_apply(&s);
    else if (err != ESP_ERR_NVS_NOT_FOUND) printf("settings portal: ERROR loading settings, using defaults: %s\n", esp_err_to_name(err));
}

static esp_err_t settings_store(const settings_t *s) {
    esp_err_t err = nvs_set_u64(settings_handle, "settings", settings_pack(s));
    if (err == ESP_OK) err = nvs_commit(settings_handle);
    return err;
}

static void settings_print() {
    settings_t s = settings_get();
    printf("settings portal: drink size: %d ml, donation: %d,%02d EUR, minimum cup weight: %d,%d g, timeout: %d s\n",
           s.drink_size_ml, s.donation_cents / 100, s.donation_cents % 100, s.cup_decigrams / 10, s.cup_decigrams % 10, s.timeout_s);
}

// read the WLAN password; only if there is none yet, generate a new one
static esp_err_t password_load(char *password, size_t size) {
    esp_err_t err = nvs_get_str(settings_handle, "password", password, &size);
    if (err != ESP_ERR_NVS_NOT_FOUND) return err;

    static const char chars[] = "abcdefghjkmnpqrstuvwxyz23456789";      // without i, l, o, 0, 1: easy to confuse
    bootloader_random_enable();     // true random numbers even though WLAN is still off
    for (int i = 0; i < PASSWORD_LENGTH; i++) password[i] = chars[esp_random() % (sizeof(chars) - 1)];
    bootloader_random_disable();
    password[PASSWORD_LENGTH] = 0;

    err = nvs_set_str(settings_handle, "password", password);
    if (err == ESP_OK) err = nvs_commit(settings_handle);
    return err;
}

static esp_err_t page_send(httpd_req_t *req, const char *message) {
    static char page[2560];     // static is ok: all handlers run in the same task
    settings_t s = settings_get();
    snprintf(page, sizeof(page), PAGE, message, DRINK_SIZE_MIN_ML, DRINK_SIZE_MAX_ML, s.drink_size_ml,
             DONATION_MIN_CENTS / 100, DONATION_MIN_CENTS % 100, DONATION_MAX_CENTS / 100, DONATION_MAX_CENTS % 100, s.donation_cents / 100, s.donation_cents % 100,
             CUP_MIN_DECIGRAMS / 10, CUP_MIN_DECIGRAMS % 10, CUP_MAX_DECIGRAMS / 10, CUP_MAX_DECIGRAMS % 10, s.cup_decigrams / 10, s.cup_decigrams % 10,
             TIMEOUT_MIN_S, TIMEOUT_MAX_S, s.timeout_s);
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, page);
}

static esp_err_t root_handler(httpd_req_t *req) {
    return page_send(req, "");
}

static esp_err_t log_handler(httpd_req_t *req) {
    static char text[LOG_BUFFER_SIZE + 1];      // static is ok: all handlers run in the same task
    size_t length = log_buffer_read(text);
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, text, length);
}

static esp_err_t save_handler(httpd_req_t *req) {
    char body[128];
    if (req->content_len >= sizeof(body)) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, NULL);

    size_t received = 0;
    while (received < req->content_len) {
        int length = httpd_req_recv(req, body + received, req->content_len - received);
        if (length <= 0) return ESP_FAIL;       // closes the connection
        received += length;
    }
    body[received] = 0;

    settings_t s;
    if (!settings_parse(body, &s)) return page_send(req, "Ungültige Werte, nichts geändert.");

    esp_err_t err = settings_store(&s);
    if (err != ESP_OK) {
        printf("settings portal: ERROR saving: %s\n", esp_err_to_name(err));
        return page_send(req, "Fehler beim Speichern, nichts geändert.");
    }

    settings_apply(&s);
    settings_print();
    return page_send(req, "Gespeichert.");
}

// redirect everything unknown to the settings page; this makes phones open the portal
static esp_err_t redirect_handler(httpd_req_t *req, httpd_err_code_t error) {
    httpd_resp_set_status(req, "303 See Other");
    httpd_resp_set_hdr(req, "Location", PORTAL_URL);
    return httpd_resp_sendstr(req, "Redirect to the captive portal");      // iOS requires some content
}

static void client_connected(void *arg, esp_event_base_t base, int32_t id, void *data) {
    const ip_event_assigned_ip_to_client_t *event = data;
    printf("settings portal: client connected, IP: " IPSTR "\n", IP2STR(&event->ip));
}

static esp_err_t wlan_start(const char *password) {
    esp_err_t err = esp_netif_init();
    if (err == ESP_OK) err = esp_event_loop_create_default();
    if (err != ESP_OK) return err;
    if (esp_netif_create_default_wifi_ap() == NULL) return ESP_FAIL;
    err = esp_event_handler_register(IP_EVENT, IP_EVENT_ASSIGNED_IP_TO_CLIENT, client_connected, NULL);
    if (err != ESP_OK) return err;

    wifi_init_config_t init_config = WIFI_INIT_CONFIG_DEFAULT();
    init_config.nvs_enable = false;     // we store the password on our own
    wifi_config_t config = {
        .ap = {
            .ssid = WLAN_SSID,
            .ssid_len = strlen(WLAN_SSID),
            .max_connection = WLAN_MAX_CONNECTIONS,
            .authmode = WIFI_AUTH_WPA2_PSK
        }
    };
    strlcpy((char *)config.ap.password, password, sizeof(config.ap.password));

    err = esp_wifi_init(&init_config);
    if (err == ESP_OK) err = esp_wifi_set_mode(WIFI_MODE_AP);
    if (err == ESP_OK) err = esp_wifi_set_config(WIFI_IF_AP, &config);
    if (err == ESP_OK) err = esp_wifi_start();
    if (err == ESP_OK) err = esp_wifi_set_max_tx_power(WLAN_TX_POWER);
    return err;
}

static esp_err_t webserver_start() {
    static const httpd_uri_t root = { .uri = "/", .method = HTTP_GET, .handler = root_handler };
    static const httpd_uri_t save = { .uri = "/save", .method = HTTP_POST, .handler = save_handler };
    static const httpd_uri_t log = { .uri = "/log", .method = HTTP_GET, .handler = log_handler };

    httpd_handle_t server = NULL;
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.max_open_sockets = 4;        // 10 sockets overall: web server needs 3 more, DNS server 1
    config.lru_purge_enable = true;     // drop the oldest connection when running out of sockets

    esp_err_t err = httpd_start(&server, &config);
    if (err == ESP_OK) err = httpd_register_uri_handler(server, &root);
    if (err == ESP_OK) err = httpd_register_uri_handler(server, &save);
    if (err == ESP_OK) err = httpd_register_uri_handler(server, &log);
    if (err == ESP_OK) err = httpd_register_err_handler(server, HTTPD_404_NOT_FOUND, redirect_handler);
    if (err != ESP_OK) return err;

    dns_server_config_t dns_config = DNS_SERVER_CONFIG_SINGLE("*", "WIFI_AP_DEF");
    return start_dns_server(&dns_config) != NULL ? ESP_OK : ESP_FAIL;
}

void settings_portal_init(int *drink_size_ml, int *donation_cents, float *min_cup_weight_grams, int *timeout_ms) {
    printf("settings portal: initializing...\n");
    settings_drink_size_ml = drink_size_ml;
    settings_donation_cents = donation_cents;
    settings_min_cup_weight_grams = min_cup_weight_grams;
    settings_timeout_ms = timeout_ms;

    esp_err_t err = nvs_flash_init();       // does nothing when already initialized
    if (err == ESP_OK) err = nvs_open(SETTINGS_NAMESPACE, NVS_READWRITE, &settings_handle);
    if (err != ESP_OK) {
        printf("settings portal: ERROR opening storage, continuing without portal: %s\n", esp_err_to_name(err));
        return;
    }

    settings_load();
    settings_print();

    // starting WLAN crashed last time (e.g. weak power supply)? -> skip it once, to not end up in an endless reboot loop
    if (settings_starting == STARTING_MARKER) {
        settings_starting = 0;
        printf("settings portal: ERROR last start crashed, continuing without portal until next start\n");
        return;
    }
    settings_starting = STARTING_MARKER;

    // WLAN, web server and DNS server cause lots of irrelevant messages -> only show errors of ESP-IDF, nothing at all for the servers
    esp_log_level_set("*", ESP_LOG_ERROR);
    esp_log_level_set("httpd", ESP_LOG_NONE);
    esp_log_level_set("httpd_uri", ESP_LOG_NONE);
    esp_log_level_set("httpd_txrx", ESP_LOG_NONE);
    esp_log_level_set("httpd_parse", ESP_LOG_NONE);
    esp_log_level_set("httpd_sess", ESP_LOG_NONE);
    esp_log_level_set("example_dns_redirect_server", ESP_LOG_NONE);

    char password[PASSWORD_LENGTH + 1];
    err = password_load(password, sizeof(password));
    if (err == ESP_OK) err = wlan_start(password);
    if (err == ESP_OK) err = webserver_start();

    settings_starting = 0;
    if (err != ESP_OK) {
        printf("settings portal: ERROR starting, continuing without portal: %s\n", esp_err_to_name(err));
        return;
    }

    printf("settings portal: WLAN \"%s\", password: %s, address: %s\n", WLAN_SSID, password, PORTAL_URL);
    printf("settings portal: initialized.\n");
}
