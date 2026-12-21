#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Called once each time the station gets an IP address. */
typedef void (*wifi_got_ip_cb)(void);

/* Joins the configured network and keeps reconnecting for as long as the board runs. */
void wifi_start(wifi_got_ip_cb on_got_ip);
bool wifi_connected(void);
void wifi_ip(char *buffer, size_t size);
void wifi_gateway(uint32_t *address);
/* BSSID of the joined access point; CSI from other senders is ignored. */
const uint8_t *wifi_bssid(void);
