#include "provisioning.h"

#include <string.h>
#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "nvs.h"
#include "esp_http_server.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

static const char *TAG = "prov";

#define NVS_NS  "omi"
#define NVS_KEY "phrase"

/* portal.html embedded via EMBED_TXTFILES. */
extern const char portal_html_start[] asm("_binary_portal_html_start");
extern const char portal_html_end[] asm("_binary_portal_html_end");

/* ------------------------------------------------------------------ NVS ---- */

bool omi_prov_is_configured(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    size_t len = 0;
    esp_err_t err = nvs_get_str(h, NVS_KEY, NULL, &len);
    nvs_close(h);
    return err == ESP_OK && len > 1;  /* len counts the NUL */
}

int omi_prov_load_phrase(char *buf, size_t buf_cap)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return -1;
    }
    size_t len = buf_cap;
    esp_err_t err = nvs_get_str(h, NVS_KEY, buf, &len);
    nvs_close(h);
    if (err != ESP_OK) {
        return -1;
    }
    return (int)strnlen(buf, buf_cap);
}

static esp_err_t save_phrase(const char *phrase)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_str(h, NVS_KEY, phrase);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

/* -------------------------------------------------------------- HTTP -------- */

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* URL-decode form field value (%XX and '+'). */
static void url_decode(char *dst, const char *src, size_t dst_cap)
{
    size_t di = 0;
    for (size_t i = 0; src[i] != '\0' && di + 1 < dst_cap; i++) {
        if (src[i] == '%' && src[i + 1] && src[i + 2]) {
            int hi = hexval(src[i + 1]);
            int lo = hexval(src[i + 2]);
            if (hi >= 0 && lo >= 0) {
                dst[di++] = (char)(hi * 16 + lo);
                i += 2;
                continue;
            }
            dst[di++] = src[i];
        } else if (src[i] == '+') {
            dst[di++] = ' ';
        } else {
            dst[di++] = src[i];
        }
    }
    dst[di] = '\0';
}

static esp_err_t root_get(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html");
    httpd_resp_send(req, portal_html_start, portal_html_end - portal_html_start);
    return ESP_OK;
}

static esp_err_t save_post(httpd_req_t *req)
{
    char body[256];
    int want = req->content_len < (int)sizeof(body) - 1 ? req->content_len : (int)sizeof(body) - 1;
    int n = httpd_req_recv(req, body, want);
    if (n <= 0) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }
    body[n] = '\0';

    char *p = strstr(body, "phrase=");
    if (p == NULL) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing phrase");
        return ESP_FAIL;
    }
    p += strlen("phrase=");
    char *amp = strchr(p, '&');
    if (amp != NULL) {
        *amp = '\0';
    }

    char phrase[160];
    url_decode(phrase, p, sizeof(phrase));
    if (phrase[0] == '\0') {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "empty phrase");
        return ESP_FAIL;
    }
    if (save_phrase(phrase) != ESP_OK) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }

    httpd_resp_set_type(req, "text/html");
    httpd_resp_sendstr(req,
        "<!doctype html><meta name=viewport content='width=device-width,initial-scale=1'>"
        "<body style='font-family:system-ui;max-width:30rem;margin:2rem auto;padding:0 1rem'>"
        "<h1>Saved</h1><p>Binding phrase stored. The node will reboot and join the group.</p></body>");

    ESP_LOGI(TAG, "phrase saved (%d chars); rebooting", (int)strlen(phrase));
    vTaskDelay(pdMS_TO_TICKS(1500));
    esp_restart();
    return ESP_OK;
}

/* ------------------------------------------------------ captive DNS -------- */

/* Answer every A query with 192.168.4.1 so the phone's captive check opens the portal. */
static void dns_task(void *arg)
{
    (void)arg;
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        vTaskDelete(NULL);
        return;
    }
    struct sockaddr_in sa = { 0 };
    sa.sin_family = AF_INET;
    sa.sin_port = htons(53);
    sa.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(sock, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        close(sock);
        vTaskDelete(NULL);
        return;
    }

    uint8_t buf[512];
    for (;;) {
        struct sockaddr_in from;
        socklen_t fl = sizeof(from);
        int n = recvfrom(sock, buf, sizeof(buf), 0, (struct sockaddr *)&from, &fl);
        if (n < 12) {
            continue;
        }
        buf[2] |= 0x80;             /* QR = response */
        buf[6] = 0; buf[7] = 1;     /* ANCOUNT = 1 */

        int q = 12;                 /* walk the question name */
        while (q < n && buf[q] != 0) {
            q += buf[q] + 1;
        }
        q += 1 + 4;                 /* NUL label + QTYPE + QCLASS */
        if (q + 16 > (int)sizeof(buf)) {
            continue;
        }
        int a = q;
        buf[a++] = 0xC0; buf[a++] = 0x0C;               /* name -> offset 12 */
        buf[a++] = 0x00; buf[a++] = 0x01;               /* type A */
        buf[a++] = 0x00; buf[a++] = 0x01;               /* class IN */
        buf[a++] = 0x00; buf[a++] = 0x00; buf[a++] = 0x00; buf[a++] = 0x3C; /* TTL 60 */
        buf[a++] = 0x00; buf[a++] = 0x04;               /* RDLENGTH 4 */
        buf[a++] = 192; buf[a++] = 168; buf[a++] = 4; buf[a++] = 1;
        sendto(sock, buf, a, 0, (struct sockaddr *)&from, fl);
    }
}

/* ------------------------------------------------------- SoftAP ------------ */

static void softap_start(void)
{
    esp_netif_create_default_wifi_ap();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);

    wifi_config_t wc = { 0 };
    int sl = snprintf((char *)wc.ap.ssid, sizeof(wc.ap.ssid),
                      "OpenMeshIntercom-%02X%02X", mac[4], mac[5]);
    wc.ap.ssid_len = (uint8_t)sl;
    wc.ap.channel = 1;
    wc.ap.max_connection = 4;
    wc.ap.authmode = WIFI_AUTH_OPEN;  /* §3: open AP, procedural mitigation (no shared password) */

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &wc));
    ESP_ERROR_CHECK(esp_wifi_start());
#ifdef LOW_TX_POWER
    esp_wifi_set_max_tx_power(20);   /* 5 dBm: shrink the radio current spike for a weak board (bench-only) */
#endif

    ESP_LOGI(TAG, "SoftAP '%s' up — portal at http://192.168.4.1", (char *)wc.ap.ssid);
}

void omi_prov_start(void)
{
    softap_start();

    httpd_handle_t server = NULL;
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.uri_match_fn = httpd_uri_match_wildcard;
    config.lru_purge_enable = true;
    if (httpd_start(&server, &config) == ESP_OK) {
        httpd_uri_t save = { .uri = "/save", .method = HTTP_POST, .handler = save_post };
        httpd_register_uri_handler(server, &save);
        httpd_uri_t root = { .uri = "/*", .method = HTTP_GET, .handler = root_get };
        httpd_register_uri_handler(server, &root);
    }

    xTaskCreate(dns_task, "captive_dns", 4096, NULL, 5, NULL);

    ESP_LOGI(TAG, "provisioning portal running; waiting for a phrase");
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));  /* runs until save_post reboots */
    }
}
