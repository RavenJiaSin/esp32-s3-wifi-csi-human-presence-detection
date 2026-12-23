#include "photo_store.h"

#include <stddef.h>
#include <string.h>

#define MAGIC 0x31544850u  /* "PHT1"; change when photo_info_t changes */
#define DELETED_OFFSET (PHOTO_DATA_OFFSET - 4)
#define NOT_DELETED 0xFFFFFFFFu

typedef struct {
    uint32_t magic;
    uint32_t check;
    photo_info_t info;
} header_t;

_Static_assert(sizeof(header_t) <= DELETED_OFFSET, "header overlaps the deleted mark");

static uint32_t checksum(const photo_info_t *info)
{
    const uint8_t *bytes = (const uint8_t *)info;
    uint32_t hash = 2166136261u;  /* FNV-1a */
    for (size_t i = 0; i < sizeof *info; i++) {
        hash = (hash ^ bytes[i]) * 16777619u;
    }
    return hash;
}

static bool read_header(const photo_store_t *store, int slot, header_t *header)
{
    return store->flash.read(store->flash.ctx, (uint32_t)slot * PHOTO_SLOT, header, sizeof *header) &&
           header->magic == MAGIC && header->check == checksum(&header->info) &&
           header->info.seq && header->info.length && header->info.length <= PHOTO_MAX_BYTES;
}

static int find(const photo_store_t *store, uint32_t seq)
{
    for (int i = 0; seq && i < store->slots; i++) {
        if (store->seqs[i] == seq) {
            return i;
        }
    }
    return -1;
}

void photo_store_init(photo_store_t *store, photo_flash_t flash, uint32_t *seqs, int slots)
{
    *store = (photo_store_t){.flash = flash, .seqs = seqs, .slots = slots};
    for (int i = 0; i < slots; i++) {
        header_t header;
        uint32_t deleted;
        seqs[i] = 0;
        if (!read_header(store, i, &header)) {
            continue;
        }
        /* Deleted photos still tell where the ring continues. */
        if (header.info.seq > store->last_seq) {
            store->last_seq = header.info.seq;
            store->next = (i + 1) % slots;
        }
        if (flash.read(flash.ctx, (uint32_t)i * PHOTO_SLOT + DELETED_OFFSET, &deleted, sizeof deleted) &&
            deleted == NOT_DELETED) {
            seqs[i] = header.info.seq;
            store->count++;
        }
    }
}

bool photo_store_add(photo_store_t *store, photo_info_t *info, const uint8_t *jpeg, size_t length)
{
    if (!length || length > PHOTO_MAX_BYTES || !store->slots) {
        return false;
    }
    const photo_flash_t *flash = &store->flash;
    int slot = store->next;
    uint32_t base = (uint32_t)slot * PHOTO_SLOT;
    if (store->seqs[slot]) {
        store->seqs[slot] = 0;
        store->count--;
    }
    header_t header;
    memset(&header, 0, sizeof header);  /* padding is part of the checksum */
    memcpy(&header.info, info, sizeof *info);
    header.magic = MAGIC;
    header.info.seq = store->last_seq + 1;
    header.info.length = (uint32_t)length;
    header.check = checksum(&header.info);
    if (!flash->erase(flash->ctx, base, PHOTO_SLOT) ||
        !flash->write(flash->ctx, base + PHOTO_DATA_OFFSET, jpeg, length) ||
        !flash->write(flash->ctx, base, &header, sizeof header) || !read_header(store, slot, &header)) {
        return false;
    }
    info->seq = store->last_seq = store->seqs[slot] = header.info.seq;
    info->length = header.info.length;
    store->next = (slot + 1) % store->slots;
    store->count++;
    return true;
}

bool photo_store_info(const photo_store_t *store, uint32_t seq, photo_info_t *info)
{
    header_t header;
    int slot = find(store, seq);
    if (slot < 0 || !read_header(store, slot, &header)) {
        return false;
    }
    *info = header.info;
    return true;
}

bool photo_store_read(const photo_store_t *store, uint32_t seq, size_t offset, uint8_t *data, size_t length)
{
    int slot = find(store, seq);
    return slot >= 0 && offset <= PHOTO_MAX_BYTES && length <= PHOTO_MAX_BYTES - offset &&
           store->flash.read(store->flash.ctx, (uint32_t)(slot * PHOTO_SLOT + PHOTO_DATA_OFFSET + offset),
                             data, length);
}

bool photo_store_delete(photo_store_t *store, uint32_t seq)
{
    static const uint32_t deleted = 0;
    int slot = find(store, seq);
    if (slot < 0 || !store->flash.write(store->flash.ctx, (uint32_t)slot * PHOTO_SLOT + DELETED_OFFSET,
                                        &deleted, sizeof deleted)) {
        return false;
    }
    store->seqs[slot] = 0;
    store->count--;
    return true;
}

bool photo_store_clear(photo_store_t *store)
{
    bool cleared = true;
    for (int i = 0; i < store->slots; i++) {
        if (store->seqs[i]) {
            cleared &= photo_store_delete(store, store->seqs[i]);
        }
    }
    return cleared;
}

uint32_t photo_store_previous(const photo_store_t *store, uint32_t before)
{
    uint32_t best = 0;
    for (int i = 0; i < store->slots; i++) {
        if (store->seqs[i] > best && (!before || store->seqs[i] < before)) {
            best = store->seqs[i];
        }
    }
    return best;
}

const char *photo_reason_name(photo_reason_t reason)
{
    return reason == PHOTO_WALK ? "walk" : "manual";
}

bool photo_plan_due(photo_plan_t *plan, bool walking, int64_t now_us)
{
    if (!walking) {
        plan->walking = false;
        return false;
    }
    if (!plan->walking) {
        *plan = (photo_plan_t){.walking = true};
    } else if (plan->taken >= PHOTO_WALK_LIMIT || now_us - plan->last_us < PHOTO_WALK_INTERVAL_US) {
        return false;
    }
    plan->taken++;
    plan->last_us = now_us;
    return true;
}
