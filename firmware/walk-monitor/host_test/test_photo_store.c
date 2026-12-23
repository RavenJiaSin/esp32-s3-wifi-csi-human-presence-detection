/* Host tests for photo_store on simulated NOR flash. Run through tests/test_photo_store.py. */
#include <stdio.h>
#include <string.h>

#include "photo_store.h"

static int failures;

#define CHECK(condition)                                                        \
    do {                                                                        \
        if (!(condition)) {                                                     \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);         \
            failures++;                                                         \
        }                                                                       \
    } while (0)

/* ---- flash: erase sets bits, write only clears them, power can fail mid-write ---- */

#define SLOTS 4
static uint8_t flash[SLOTS * PHOTO_SLOT];
static long write_budget = -1;  /* bytes until the power fails; -1 never */

static bool flash_read(void *ctx, uint32_t offset, void *data, size_t length)
{
    (void)ctx;
    if (offset + length > sizeof flash) {
        return false;
    }
    memcpy(data, flash + offset, length);
    return true;
}

static bool flash_write(void *ctx, uint32_t offset, const void *data, size_t length)
{
    (void)ctx;
    if (offset + length > sizeof flash) {
        return false;
    }
    for (size_t i = 0; i < length; i++) {
        if (!write_budget) {
            return false;
        }
        if (write_budget > 0) {
            write_budget--;
        }
        flash[offset + i] &= ((const uint8_t *)data)[i];
    }
    return true;
}

static bool flash_erase(void *ctx, uint32_t offset, size_t length)
{
    (void)ctx;
    if (offset % PHOTO_SECTOR || length % PHOTO_SECTOR || offset + length > sizeof flash) {
        return false;
    }
    memset(flash + offset, 0xFF, length);
    return true;
}

static uint32_t seqs[SLOTS];

static photo_store_t mount(void)
{
    photo_store_t store;
    photo_flash_t io = {flash_read, flash_write, flash_erase, NULL};
    write_budget = -1;
    memset(seqs, 0xAA, sizeof seqs);
    photo_store_init(&store, io, seqs, SLOTS);
    return store;
}

static photo_store_t fresh(void)
{
    memset(flash, 0xFF, sizeof flash);
    return mount();
}

static uint32_t add(photo_store_t *store, uint8_t fill, size_t length)
{
    static uint8_t jpeg[PHOTO_MAX_BYTES];
    memset(jpeg, fill, sizeof jpeg);
    photo_info_t info = {.time = 1766480000 + fill, .reason = PHOTO_WALK, .score_db = 0.5f};
    return photo_store_add(store, &info, jpeg, length) ? info.seq : 0;
}

static bool holds(const photo_store_t *store, uint32_t seq, uint8_t fill, size_t length)
{
    static uint8_t data[PHOTO_MAX_BYTES];
    photo_info_t info;
    if (!photo_store_info(store, seq, &info) || info.seq != seq || info.length != length ||
        info.time != 1766480000 + fill || !photo_store_read(store, seq, 0, data, length / 2) ||
        !photo_store_read(store, seq, length / 2, data + length / 2, length - length / 2)) {
        return false;
    }
    for (size_t i = 0; i < length; i++) {
        if (data[i] != fill) {
            return false;
        }
    }
    return true;
}

/* ---- store ---- */

static void test_blank_and_foreign_flash_hold_no_photos(void)
{
    photo_store_t store = fresh();
    CHECK(store.count == 0 && photo_store_previous(&store, 0) == 0);
    for (size_t i = 0; i < sizeof flash; i++) {
        flash[i] = (uint8_t)(i * 31 + i / 256);
    }
    store = mount();
    CHECK(store.count == 0);
    CHECK(add(&store, 7, 1000) == 1);
    CHECK(holds(&store, 1, 7, 1000));
}

static void test_photo_survives_restart(void)
{
    photo_store_t store = fresh();
    CHECK(add(&store, 1, 1) == 1);
    CHECK(add(&store, 2, PHOTO_MAX_BYTES) == 2);
    store = mount();
    CHECK(store.count == 2);
    CHECK(holds(&store, 1, 1, 1));
    CHECK(holds(&store, 2, 2, PHOTO_MAX_BYTES));
    CHECK(add(&store, 3, 500) == 3);
}

static void test_full_store_overwrites_oldest(void)
{
    photo_store_t store = fresh();
    for (uint8_t i = 1; i <= SLOTS + 2; i++) {
        CHECK(add(&store, i, 100u * i) == i);
    }
    for (int restart = 0; restart < 2; restart++) {
        CHECK(store.count == SLOTS);
        CHECK(!holds(&store, 2, 2, 200));
        for (uint8_t i = 3; i <= SLOTS + 2; i++) {
            CHECK(holds(&store, i, i, 100u * i));
        }
        store = mount();
    }
    CHECK(add(&store, 9, 900) == SLOTS + 3);
    CHECK(!holds(&store, 3, 3, 300) && holds(&store, 4, 4, 400));
}

static void test_listing_runs_from_newest_to_oldest(void)
{
    photo_store_t store = fresh();
    for (uint8_t i = 1; i <= SLOTS + 1; i++) {
        add(&store, i, 10);
    }
    photo_store_delete(&store, 4);
    CHECK(photo_store_previous(&store, 0) == 5);
    CHECK(photo_store_previous(&store, 5) == 3);
    CHECK(photo_store_previous(&store, 4) == 3);
    CHECK(photo_store_previous(&store, 3) == 2);
    CHECK(photo_store_previous(&store, 2) == 0);
}

static void test_deleted_photo_stays_deleted_and_its_number_is_not_reused(void)
{
    photo_store_t store = fresh();
    add(&store, 1, 10);
    add(&store, 2, 10);
    CHECK(photo_store_delete(&store, 2));
    CHECK(!photo_store_delete(&store, 2));
    CHECK(!photo_store_delete(&store, 99));
    CHECK(!photo_store_delete(&store, 0));
    store = mount();
    CHECK(store.count == 1 && !holds(&store, 2, 2, 10) && holds(&store, 1, 1, 10));
    CHECK(add(&store, 3, 10) == 3);
}

static void test_clear_removes_everything_for_good(void)
{
    photo_store_t store = fresh();
    for (uint8_t i = 1; i <= 3; i++) {
        add(&store, i, 10);
    }
    CHECK(photo_store_clear(&store) && store.count == 0);
    store = mount();
    CHECK(store.count == 0 && add(&store, 4, 10) == 4);
}

static void test_power_loss_loses_only_the_photo_being_written(void)
{
    /* Fail inside the image, just before the header, and inside the header. */
    static const long budgets[] = {1, 999, 1000, 1010, 1040};
    for (size_t i = 0; i < sizeof budgets / sizeof budgets[0]; i++) {
        photo_store_t store = fresh();
        add(&store, 1, 1000);
        write_budget = budgets[i];
        CHECK(add(&store, 2, 1000) == 0);
        CHECK(store.count == 1);
        store = mount();
        CHECK(store.count == 1 && holds(&store, 1, 1, 1000));
        uint32_t seq = add(&store, 3, 1000);
        CHECK(seq > 1 && holds(&store, seq, 3, 1000));
    }
}

static void test_empty_or_oversized_photo_is_rejected(void)
{
    photo_store_t store = fresh();
    CHECK(add(&store, 1, 0) == 0);
    photo_info_t info = {0};
    uint8_t byte = 0;
    CHECK(!photo_store_add(&store, &info, &byte, PHOTO_MAX_BYTES + 1));
    CHECK(store.count == 0);
}

static void test_reading_past_the_slot_is_rejected(void)
{
    photo_store_t store = fresh();
    uint8_t bytes[2];
    add(&store, 1, PHOTO_MAX_BYTES);
    CHECK(photo_store_read(&store, 1, PHOTO_MAX_BYTES - 1, bytes, 1));
    CHECK(!photo_store_read(&store, 1, PHOTO_MAX_BYTES - 1, bytes, 2));
    CHECK(!photo_store_read(&store, 1, PHOTO_MAX_BYTES + 1, bytes, 0));
}

/* ---- plan ---- */

static void test_walk_gets_a_photo_at_once_then_every_ten_seconds_up_to_five(void)
{
    photo_plan_t plan = {0};
    int taken = 0;
    CHECK(!photo_plan_due(&plan, false, 0));
    CHECK(photo_plan_due(&plan, true, 1000000));
    CHECK(!photo_plan_due(&plan, true, 10999999));
    CHECK(photo_plan_due(&plan, true, 11000000));
    for (int64_t t = 11000001; t < 200000000; t += 50000) {
        taken += photo_plan_due(&plan, true, t);
    }
    CHECK(taken == PHOTO_WALK_LIMIT - 2);
}

static void test_next_walk_starts_over(void)
{
    photo_plan_t plan = {0};
    CHECK(photo_plan_due(&plan, true, 0));
    CHECK(!photo_plan_due(&plan, false, 1));
    CHECK(photo_plan_due(&plan, true, 2));
}

int main(void)
{
    test_blank_and_foreign_flash_hold_no_photos();
    test_photo_survives_restart();
    test_full_store_overwrites_oldest();
    test_listing_runs_from_newest_to_oldest();
    test_deleted_photo_stays_deleted_and_its_number_is_not_reused();
    test_clear_removes_everything_for_good();
    test_power_loss_loses_only_the_photo_being_written();
    test_empty_or_oversized_photo_is_rejected();
    test_reading_past_the_slot_is_rejected();
    test_walk_gets_a_photo_at_once_then_every_ten_seconds_up_to_five();
    test_next_walk_starts_over();
    if (failures) {
        printf("%d check(s) failed\n", failures);
        return 1;
    }
    printf("all photo_store checks passed\n");
    return 0;
}
