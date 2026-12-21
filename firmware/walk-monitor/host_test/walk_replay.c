/* Replay parsed CSI packets through walk_core and print each finished window.
 *
 * Usage: walk_replay THRESHOLD_DB < packets
 * Input, one packet per line: id timestamp rssi channel secondary_channel sig_mode bandwidth len
 * Output, one window per line: start_us filled_bins complete score_db walking
 */
#include <stdio.h>
#include <stdlib.h>

#include "walk_core.h"

static void print_window(void *ctx, const walk_window_t *window)
{
    (void)ctx;
    printf("%lld %d %d %.17g %d\n", (long long)window->start_us, window->filled_bins,
           window->complete, window->score_db, window->walking);
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: walk_replay THRESHOLD_DB < packets\n");
        return 2;
    }
    static walk_detector_t detector;
    walk_detector_init(&detector, strtod(argv[1], NULL));
    long id;
    unsigned long timestamp;
    walk_packet_t packet;
    while (scanf("%ld %lu %d %d %d %d %d %d", &id, &timestamp, &packet.rssi,
                 &packet.format.channel, &packet.format.secondary_channel, &packet.format.sig_mode,
                 &packet.format.bandwidth, &packet.format.len) == 8) {
        packet.id = (int32_t)id;
        packet.timestamp = (uint32_t)timestamp;
        walk_detector_push(&detector, &packet, print_window, NULL);
    }
    return 0;
}
