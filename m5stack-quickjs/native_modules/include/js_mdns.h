/*
 * M5Stack QuickJS OS — minimal mDNS responder (js_mdns)
 *
 * This IDF build has no mdns component, so we answer the one query that
 * matters: A records for "m5fire.local" -> current STA IP. The web file
 * manager is then always at http://m5fire.local (no IP hunting).
 *
 * Design: one task owns a UDP socket on 5353, joined to the multicast
 * group on the STA interface. js_mdns_update_ip() (called from the Wi-Fi
 * event handler) re-joins on address change and fires a gratuitous
 * announcement so caches refresh immediately.
 */
#ifndef JS_MDNS_H
#define JS_MDNS_H

void js_mdns_init(void);                 /* start the responder task */
void js_mdns_update_ip(const char *ip);  /* "" = offline; NULL = pull from wifi */

#endif /* JS_MDNS_H */
