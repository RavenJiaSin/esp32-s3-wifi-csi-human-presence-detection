/* Replay parsed CSI packets through walk_core and print each finished window.
 *
 * Usage: walk_replay THRESHOLD_DB CSI_THRESHOLD MODE < packets
 * Input, one packet per line: id timestamp rssi channel secondary_channel sig_mode bandwidth len,
 * then the first min(len, WALK_CSI_VALUES) CSI values
 * Output, one window per line: start_us filled_bins complete score_db csi_score walking csi_steady
 */
#include <stdio.h>
#include <stdlib.h>

#include "walk_core.h"

static void print_window(void *ctx, const walk_window_t *window)
{
    (void)ctx;
    if (!walk_window_aligned(window)) {
        return;  /* the Python detector has no overlapping windows */
    }
    printf("%lld %d %d %.17g %.17g %d %.9g\n", (long long)window->start_us, window->filled_bins,
           window->complete, window->score_db, window->csi_score, window->walking,
           window->csi_steady);
}

int main(int argc, char **argv)
{
    walk_rule_t rule;
    if (argc != 4 || !walk_mode_parse(argv[3], &rule.mode)) {
        fprintf(stderr, "usage: walk_replay THRESHOLD_DB CSI_THRESHOLD MODE < packets\n");
        return 2;
    }
    rule.threshold_db = strtod(argv[1], NULL);
    rule.csi_threshold = strtod(argv[2], NULL);
    static walk_detector_t detector;
    walk_detector_init(&detector, rule);
    long id;
    unsigned long timestamp;
    walk_packet_t packet;
    while (scanf("%ld %lu %d %d %d %d %d %d", &id, &timestamp, &packet.rssi,
                 &packet.format.channel, &packet.format.secondary_channel, &packet.format.sig_mode,
                 &packet.format.bandwidth, &packet.format.len) == 8) {
        for (int i = 0; i < packet.format.len && i < WALK_CSI_VALUES; i++) {
            int value;
            if (scanf("%d", &value) != 1) {
                fprintf(stderr, "packet %ld: missing CSI values\n", id);
                return 1;
            }
            packet.csi[i] = (int8_t)value;
        }
        packet.id = (int32_t)id;
        packet.timestamp = (uint32_t)timestamp;
        walk_detector_push(&detector, &packet, print_window, NULL);
    }
    return 0;
}
