/*
 * M5Stack QuickJS OS — minimal mDNS responder (see js_mdns.h)
 *
 * Wire format handled (RFC 1035, query side + minimal response side):
 *   query:  header(12) + QNAME(labels) + QTYPE(2) + QCLASS(2)
 *   answer: question copied back + NAME=0xC00C (compression ptr to the
 *           question name at offset 12) TYPE=A CLASS=0x8001 TTL=120 RDATA=IP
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
#define MDNS_HOSTNAME   "m5fire"          /* -> m5fire.local */
#define MDNS_QNAME      MDNS_HOSTNAME ".local"

static char s_ip[16] = {0};               /* current STA IPv4 ("." strings) */
static TaskHandle_t s_task = NULL;

/* Parse the QNAME of a query starting at `p` (after the 12-byte header).
 * Returns bytes consumed, or -1 on malformed input. Matches case-
 * insensitively against MDNS_QNAME (with optional trailing dot). */
static int parse_qname(const uint8_t *p, int left, char *out, int outsz)
{
    int o = 0, i = 0;
    while (i < left) {
        uint8_t len = p[i];
        if (len == 0) { i++; break; }
        if (len & 0xC0) return -1;            /* compression in queries: skip */
        if (i + 1 + len > left) return -1;
        if (o + len >= outsz) return -1;
        memcpy(out + o, p + i + 1, len);
        o += len;
        out[o++] = '.';
        i += 1 + len;
    }
    if (o > 0 && out[o - 1] == '.') out[o - 1] = 0;  /* trim trailing dot */
    else out[o] = 0;
    return i;
}

static bool name_matches(const char *qname)
{
    /* accept "m5fire.local" and "m5fire" (root stripped) */
    if (!strcasecmp(qname, MDNS_QNAME)) return true;
    if (!strcasecmp(qname, MDNS_HOSTNAME)) return true;
    return false;
}

/* Build + send a response for a query. `to` = destination (querier or multicast). */
static void send_answer(int sock, const uint8_t *q, int qlen,
                        const struct sockaddr_in *to)
{
    uint8_t resp[128];
    if (qlen > (int)sizeof(resp) - 32) return;
    memset(resp, 0, sizeof(resp));

    /* --- header --- */
    resp[0] = q[0]; resp[1] = q[1];                 /* id */
    resp[2] = 0x84; resp[3] = 0x00;                 /* flags: QR, AA, unicast resp */
    resp[4] = 0;   resp[5] = 1;                     /* QDCOUNT = 1 */
    resp[6] = 0;   resp[7] = 1;                     /* ANCOUNT = 1 */
    resp[8] = 0;   resp[9] = 0;                     /* NSCOUNT = 0 */
    resp[10] = 0;  resp[11] = 0;                    /* ARCOUNT = 0 */

    int off = 12;
    int qname_len = 0;
    /* find end of QNAME to copy it verbatim — walk length bytes and SKIP
     * label data (i += 1 + len); never inspect character bytes as lengths */
    int i = 12;
    for (; i < qlen; ) {
        uint8_t len = q[i];
        if (len == 0) { i++; break; }
        if ((len & 0xC0) == 0xC0) { i += 2; break; }  /* 2-byte compression ptr */
        i += 1 + len;
    }
    qname_len = i - 12;
    if (qname_len <= 0) return;
    memcpy(resp + off, q + 12, (size_t)qname_len);
    off += qname_len;
    resp[off++] = q[qname_len + 12];                /* QTYPE hi */
    resp[off++] = q[qname_len + 13];                /* QTYPE lo */
    resp[off++] = q[qname_len + 14];                /* QCLASS hi */
    resp[off++] = q[qname_len + 15];                /* QCLASS lo */

    /* --- answer RR --- */
    resp[off++] = 0xC0; resp[off++] = 0x0C;         /* NAME -> question @12 */
    resp[off++] = 0x00; resp[off++] = 0x01;         /* TYPE = A */
    resp[off++] = 0x80; resp[off++] = 0x01;         /* CLASS = IN + cache-flush */
    resp[off++] = 0x00; resp[off++] = 0x00;
    resp[off++] = 0x00; resp[off++] = MDNS_TTL;     /* TTL = 120 s */
    resp[off++] = 0x00; resp[off++] = 0x04;         /* RDLENGTH = 4 */
    /* inet_addr() already returns NETWORK byte order — copy the 4 bytes
     * verbatim (shifting them would reverse the address on little-endian) */
    uint32_t ip = inet_addr(s_ip);
    memcpy(resp + off, &ip, 4);
    off += 4;

    sendto(sock, resp, (size_t)off, 0, (const struct sockaddr *)to, sizeof(*to));
}

static void mdns_task(void *arg)
{
    int sock = -1;
    char joined_ip[16] = {0};

    while (1) {
        /* (Re)open the socket whenever we have an IP and it changed. */
        if (s_ip[0] && strcmp(s_ip, joined_ip) != 0) {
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
            struct ip_mreq mreq;
            memset(&mreq, 0, sizeof(mreq));
            mreq.imr_multiaddr.s_addr = inet_addr("224.0.0.251");
            mreq.imr_interface.s_addr = inet_addr(s_ip);
            if (setsockopt(sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq)) != 0) {
                ESP_LOGW(TAG, "multicast join failed (responses still work)");
            }
            snprintf(joined_ip, sizeof(joined_ip), "%s", s_ip);
            ESP_LOGI(TAG, "mDNS active: %s.local -> %s", MDNS_HOSTNAME, s_ip);

            /* Gratuitous announcement so caches pick us up immediately. */
            uint8_t ann[64];
            memset(ann, 0, sizeof(ann));
            ann[2] = 0x84;                          /* QR|AA */
            ann[4] = 0; ann[5] = 1;                 /* one question */
            const char *qn = MDNS_QNAME;
            int off = 12;
            /* copy as labels */
            const char *start = qn;
            for (;;) {
                const char *dot = strchr(start, '.');
                int len = dot ? (int)(dot - start) : (int)strlen(start);
                if (len > 63) break;
                ann[off++] = (uint8_t)len;
                memcpy(ann + off, start, (size_t)len);
                off += len;
                if (!dot) break;
                start = dot + 1;
            }
            ann[off++] = 0;
            ann[off++] = 0; ann[off++] = 1;         /* QTYPE A */
            ann[off++] = 0; ann[off++] = 1;         /* QCLASS IN */
            struct sockaddr_in mcast = {0};
            mcast.sin_family = AF_INET;
            mcast.sin_port = htons(MDNS_PORT);
            mcast.sin_addr.s_addr = inet_addr("224.0.0.251");
            sendto(sock, ann, (size_t)off, 0, (const struct sockaddr *)&mcast, sizeof(mcast));
        }

        if (sock < 0) { vTaskDelay(pdMS_TO_TICKS(500)); continue; }

        uint8_t buf[256];
        struct sockaddr_in from;
        socklen_t fl = sizeof(from);
        ssize_t n = recvfrom(sock, buf, sizeof(buf), 0,
                             (struct sockaddr *)&from, &fl);
        if (n < 13) { if (n < 0) vTaskDelay(pdMS_TO_TICKS(100)); continue; }

        uint16_t qd = (uint16_t)((buf[4] << 8) | buf[5]);
        if (qd == 0) continue;                      /* response/announce — ignore */

        char qname[64];
        int consumed = parse_qname(buf + 12, (int)n - 12, qname, sizeof(qname));
        if (consumed < 0) continue;
        int qend = 12 + consumed;
        if (qend + 4 > (int)n) continue;
        uint16_t qtype = (uint16_t)((buf[qend] << 8) | buf[qend + 1]);

        if (!name_matches(qname)) continue;
        if (qtype != 1 && qtype != 255) continue;   /* A or ANY only */
        if (!s_ip[0]) continue;                     /* offline: no answers */

        send_answer(sock, buf, (int)n, &from);
    }
}

void js_mdns_update_ip(const char *ip)
{
    if (ip) snprintf(s_ip, sizeof(s_ip), "%s", ip);
    else    s_ip[0] = 0;
}

void js_mdns_init(void)
{
    if (s_task) return;
    xTaskCreate(mdns_task, "js-mdns", 4096, NULL, 4, &s_task);
}
