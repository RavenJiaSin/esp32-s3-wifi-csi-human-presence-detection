#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Photos in raw flash, and when to take them. Plain C, so it is tested on a computer.
 *
 * The flash area is a ring of equal slots, one photo each. The header is written after the
 * image, so a photo cut off by a power loss is simply absent. When every slot is used, the
 * oldest photo is overwritten. */

#define PHOTO_SECTOR 4096
#define PHOTO_SLOT (4 * PHOTO_SECTOR)
#define PHOTO_DATA_OFFSET 256
#define PHOTO_MAX_BYTES (PHOTO_SLOT - PHOTO_DATA_OFFSET)

typedef enum { PHOTO_MANUAL, PHOTO_WALK } photo_reason_t;

/* What was true when the photo was taken. The enum fields hold walk_core values. */
typedef struct {
    uint32_t seq;       /* set by photo_store_add; starts at 1 and never repeats */
    uint32_t length;    /* set by photo_store_add; JPEG bytes */
    int64_t time;       /* Unix time, 0 when the clock was not set */
    int64_t uptime_ms;
    float score_db;     /* latest complete window; valid when has_window */
    float csi_score;
    float threshold_db;
    float csi_threshold;
    uint16_t width;
    uint16_t height;
    uint16_t packets_per_s;
    int8_t rssi;
    uint8_t reason;     /* photo_reason_t */
    uint8_t state;      /* walk_state_t */
    uint8_t mode;       /* walk_mode_t */
    uint8_t has_window;
    uint8_t walking;    /* that window's verdict */
} photo_info_t;

/* Flash access relative to the start of the photo area; each returns false on failure. */
typedef struct {
    bool (*read)(void *ctx, uint32_t offset, void *data, size_t length);
    bool (*write)(void *ctx, uint32_t offset, const void *data, size_t length);
    bool (*erase)(void *ctx, uint32_t offset, size_t length);
    void *ctx;
} photo_flash_t;

typedef struct {
    photo_flash_t flash;
    uint32_t *seqs;     /* per slot: its photo's seq, or 0 */
    int slots;
    int next;           /* slot of the next photo */
    uint32_t last_seq;
    int count;
} photo_store_t;

/* Scans the flash. seqs must hold slots entries and outlive the store. */
void photo_store_init(photo_store_t *store, photo_flash_t flash, uint32_t *seqs, int slots);
/* Saves a JPEG and fills in info's seq and length. */
bool photo_store_add(photo_store_t *store, photo_info_t *info, const uint8_t *jpeg, size_t length);
bool photo_store_info(const photo_store_t *store, uint32_t seq, photo_info_t *info);
/* Reads length bytes of the JPEG from offset; fails past the end of a slot. */
bool photo_store_read(const photo_store_t *store, uint32_t seq, size_t offset, uint8_t *data, size_t length);
bool photo_store_delete(photo_store_t *store, uint32_t seq);
bool photo_store_clear(photo_store_t *store);
/* The newest photo older than before (0: the newest of all), or 0 when there is none. */
uint32_t photo_store_previous(const photo_store_t *store, uint32_t before);

const char *photo_reason_name(photo_reason_t reason);

/* ---- automatic photos ---- */

#define PHOTO_WALK_LIMIT 5
#define PHOTO_WALK_INTERVAL_US 10000000

typedef struct {
    bool walking;
    int taken;
    int64_t last_us;
} photo_plan_t;

/* True when a photo is due: when walking starts, then every 10 s, at most 5 per walk. */
bool photo_plan_due(photo_plan_t *plan, bool walking, int64_t now_us);

#ifdef __cplusplus
}
#endif
