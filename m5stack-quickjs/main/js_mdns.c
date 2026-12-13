/*
 * M5Stack QuickJS OS — minimal mDNS responder (see js_mdns.h)
 *
 * Implements RFC 6762 mDNS responses for <MDNS_HOSTNAME>.local:
 *   - Standard mDNS queries (src port 5353): QDCOUNT=0, ANCOUNT=1, full RR
 *     name (<len>label...), TTL=120, sent to 224.0.0.251:5353 (or unicast to
 *     sender if the QU bit 0x8000 is set in QCLASS).
 *   - Legacy unicast queries (src port != 5353): echoes the question with
 *     query ID, TTL=10, sent unicast to sender.
 */

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "esp_log.h"
#include "lwip/sockets.h"
#include "lwip/inet.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "js_mdns.h"

static const char *TAG = "js-mdns";

#define MDNS_PORT       5353
#define MDNS_TTL        120
#define MDNS_LEGACY_TTL 10
#define MDNS_HOSTNAME   "m5fire"          /* -> m5fire.local */
#define MDNS_QNAME      MDNS_HOSTNAME ".local"
#define MDNS_MCAST_ADDR "224.0.0.251"

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static char s_ip[16] = {0};               /* current STA IPv4 */
static uint32_t s_gen = 0;                /* incremented on every ip update */
static TaskHandle_t s_task = NULL;

/* Decode a DNS QNAME starting at `offset` (handling RFC 1035 label
 * compression). Writes dot-separated name into `out` and sets `*next_off`
 * to the first byte after the QNAME in the packet. */
static int parse_qname(const uint8_t *pkt, int pktlen, int offset,
                       char *out, int outsz, int *next_off)
{
    int pos = offset;
    int o = 0;
    int jumped = 0;
    int jumps = 0;
    int end_off = -1;

    while (pos < pktlen) {
        uint8_t len = pkt[pos];
        if (len == 0) {
            if (!jumped) end_off = pos + 1;
            break;
        }
        if ((len & 0xC0) == 0xC0) {
            if (pos + 1 >= pktlen) return -1;
            if (!jumped) end_off = pos + 2;
            int ptr = ((len & 0x3F) << 8) | pkt[pos + 1];
            if (ptr >= pktlen || ++jumps > 8) return -1;
            pos = ptr;
            jumped = 1;
            continue;
        }
        if (len & 0xC0) return -1;
        if (pos + 1 + len > pktlen) return -1;
        if (o + len + 1 >= outsz) return -1;
        if (o > 0) out[o++] = '.';
        memcpy(out + o, pkt + pos + 1, len);
        o += len;
        pos += 1 + len;
    }
    if (end_off < 0) return -1;
    out[o] = 0;
    if (next_off) *next_off = end_off;
    return 0;
}

static bool name_matches(const char *qname)
{
    return !strcasecmp(qname, MDNS_QNAME) || !strcasecmp(qname, MDNS_HOSTNAME);
}

static int write_qname(uint8_t *dst, const char *name)
{
    int off = 0;
    const char *start = name;
    for (;;) {
        const char *dot = strchr(start, '.');
        int len = dot ? (int)(dot - start) : (int)strlen(start);
        if (len <= 0 || len > 63) break;
        dst[off++] = (uint8_t)len;
        memcpy(dst + off, start, (size_t)len);
        off += len;
        if (!dot) break;
        start = dot + 1;
    }
    dst[off++] = 0;
    return off;
}

/* Send an RFC 6762 standard mDNS A-record response/announcement (QDCOUNT=0). */
static void send_mdns_a(int sock, uint32_t ip_nbo, const struct sockaddr_in *to)
{
    uint8_t resp[64];
    memset(resp, 0, sizeof(resp));

    resp[2] = 0x84; resp[3] = 0x00;         /* QR=1, AA=1 */
    resp[6] = 0;    resp[7] = 1;            /* ANCOUNT = 1 (QDCOUNT MUST be 0) */

    int off = 12;
    off += write_qname(resp + off, MDNS_QNAME);
    resp[off++] = 0x00; resp[off++] = 0x01; /* TYPE = A */
    resp[off++] = 0x80; resp[off++] = 0x01; /* CLASS = IN + cache-flush */
    resp[off++] = 0x00; resp[off++] = 0x00;
    resp[off++] = 0x00; resp[off++] = MDNS_TTL;
    resp[off++] = 0x00; resp[off++] = 0x04; /* RDLENGTH = 4 */
    memcpy(resp + off, &ip_nbo, 4);
    off += 4;

    sendto(sock, resp, (size_t)off, 0, (const struct sockaddr *)to, sizeof(*to));
}

/* Send an RFC 6762 §6.7 legacy unicast response (src port != 5353). */
static void send_legacy_a(int sock, const uint8_t *id, uint32_t ip_nbo,
                          const struct sockaddr_in *to)
{
    uint8_t resp[96];
    memset(resp, 0, sizeof(resp));

    resp[0] = id[0]; resp[1] = id[1];
    resp[2] = 0x84;  resp[3] = 0x00;        /* QR=1, AA=1 */
    resp[4] = 0;     resp[5] = 1;           /* QDCOUNT = 1 */
    resp[6] = 0;     resp[7] = 1;           /* ANCOUNT = 1 */

    int off = 12;
    off += write_qname(resp + off, MDNS_QNAME);
    resp[off++] = 0x00; resp[off++] = 0x01; /* QTYPE = A */
    resp[off++] = 0x00; resp[off++] = 0x01; /* QCLASS = IN */

    resp[off++] = 0xC0; resp[off++] = 0x0C; /* NAME -> question @12 */
    resp[off++] = 0x00; resp[off++] = 0x01; /* TYPE = A */
    resp[off++] = 0x00; resp[off++] = 0x01; /* CLASS = IN (no cache-flush) */
    resp[off++] = 0x00; resp[off++] = 0x00;
    resp[off++] = 0x00; resp[off++] = MDNS_LEGACY_TTL;
    resp[off++] = 0x00; resp[off++] = 0x04;
    memcpy(resp + off, &ip_nbo, 4);
    off += 4;

    sendto(sock, resp, (size_t)off, 0, (const struct sockaddr *)to, sizeof(*to));
}

static void mdns_task(void *arg)
{
    static uint8_t buf[1024];
    int sock = -1;
    char cur_ip[16] = {0};
    char joined_ip[16] = {0};
    uint32_t joined_gen = 0;
    uint32_t cur_gen = 0;

    struct sockaddr_in mcast = {0};
    mcast.sin_family = AF_INET;
    mcast.sin_port = htons(MDNS_PORT);
    mcast.sin_addr.s_addr = inet_addr(MDNS_MCAST_ADDR);

    while (1) {
        taskENTER_CRITICAL(&s_mux);
        snprintf(cur_ip, sizeof(cur_ip), "%s", s_ip);
        cur_gen = s_gen;
        taskEXIT_CRITICAL(&s_mux);

        /* (Re)open the socket whenever STA IP arrives or reconnects. */
        if (cur_ip[0] && (strcmp(cur_ip, joined_ip) != 0 || cur_gen != joined_gen)) {
            if (sock >= 0) { close(sock); sock = -1; }
            sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            if (sock < 0) { ESP_LOGE(TAG, "socket failed"); vTaskDelay(pdMS_TO_TICKS(2000)); continue; }
            int one = 1;
            setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

            struct sockaddr_in bind_sa = {0};
            bind_sa.sin_family = AF_INET;
            bind_sa.sin_addr.s_addr = INADDR_ANY;
            bind_sa.sin_port = htons(MDNS_PORT);
            if (bind(sock, (const struct sockaddr *)&bind_sa, sizeof(bind_sa)) != 0) {
                ESP_LOGE(TAG, "bind 5353 failed");
                close(sock); sock = -1;
                vTaskDelay(pdMS_TO_TICKS(2000));
                continue;
            }
            struct in_addr iface_addr;
            iface_addr.s_addr = inet_addr(cur_ip);
            setsockopt(sock, IPPROTO_IP, IP_MULTICAST_IF, &iface_addr, sizeof(iface_addr));
            uint8_t ttl = 255;
            setsockopt(sock, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));
            struct timeval tv = { .tv_sec = 2, .tv_usec = 0 };
            setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

            struct ip_mreq mreq;
            memset(&mreq, 0, sizeof(mreq));
            mreq.imr_multiaddr.s_addr = inet_addr(MDNS_MCAST_ADDR);
            mreq.imr_interface = iface_addr;
            if (setsockopt(sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq)) != 0) {
                ESP_LOGW(TAG, "multicast join failed (responses still work)");
            }
            snprintf(joined_ip, sizeof(joined_ip), "%s", cur_ip);
            joined_gen = cur_gen;
            ESP_LOGI(TAG, "mDNS active: %s.local -> %s", MDNS_HOSTNAME, cur_ip);

            /* Gratuitous announcement so Avahi/macOS caches pick us up immediately. */
            send_mdns_a(sock, iface_addr.s_addr, &mcast);
        } else if (!cur_ip[0] && sock >= 0) {
            close(sock);
            sock = -1;
            joined_ip[0] = 0;
        }

        if (sock < 0) { vTaskDelay(pdMS_TO_TICKS(500)); continue; }

        struct sockaddr_in from;
        socklen_t fl = sizeof(from);
        ssize_t n = recvfrom(sock, buf, sizeof(buf), 0,
                             (struct sockaddr *)&from, &fl);
        if (n < 12) { if (n < 0) vTaskDelay(pdMS_TO_TICKS(100)); continue; }

        if (buf[2] & 0x80) continue;                /* ignore responses */
        uint16_t qd = (uint16_t)((buf[4] << 8) | buf[5]);
        if (qd == 0) continue;

        bool matched = false;
        bool want_unicast = false;
        int off = 12;
        for (uint16_t qi = 0; qi < qd && off < (int)n; qi++) {
            char qname[64];
            int qend = 0;
            if (parse_qname(buf, (int)n, off, qname, sizeof(qname), &qend) != 0) break;
            if (qend + 4 > (int)n) break;
            uint16_t qtype  = (uint16_t)((buf[qend] << 8) | buf[qend + 1]);
            uint16_t qclass = (uint16_t)((buf[qend + 2] << 8) | buf[qend + 3]);
            off = qend + 4;

            if (name_matches(qname) && (qtype == 1 || qtype == 255)) {
                matched = true;
                if (qclass & 0x8000) want_unicast = true;
            }
        }
        if (!matched) continue;

        taskENTER_CRITICAL(&s_mux);
        snprintf(cur_ip, sizeof(cur_ip), "%s", s_ip);
        taskEXIT_CRITICAL(&s_mux);
        if (!cur_ip[0]) continue;

        uint32_t ip_nbo = inet_addr(cur_ip);
        if (ntohs(from.sin_port) != MDNS_PORT) {
            send_legacy_a(sock, buf, ip_nbo, &from);
        } else {
            send_mdns_a(sock, ip_nbo, want_unicast ? &from : &mcast);
        }
    }
}

void js_mdns_update_ip(const char *ip)
{
    taskENTER_CRITICAL(&s_mux);
    if (ip) snprintf(s_ip, sizeof(s_ip), "%s", ip);
    else    s_ip[0] = 0;
    s_gen++;
    taskEXIT_CRITICAL(&s_mux);
}

void js_mdns_init(void)
{
    if (s_task) return;
    xTaskCreate(mdns_task, "js-mdns", 4096, NULL, 4, &s_task);
}
