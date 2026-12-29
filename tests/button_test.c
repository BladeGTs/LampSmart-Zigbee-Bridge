#include "button.h"

#include <assert.h>
#include <stdio.h>

static void arm(button_t *key, int64_t now)
{
    assert(button_sample(key, false, now) == KEY_NONE);
    assert(button_sample(key, false, now + 299) == KEY_NONE);
    assert(!key->armed);
    assert(button_sample(key, false, now + 300) == KEY_NONE);
    assert(key->armed && !key->down);
}

static void press(button_t *key, int64_t now)
{
    assert(button_sample(key, true, now) == KEY_NONE);
    assert(button_sample(key, true, now + 49) == KEY_NONE);
    assert(!key->down);
    assert(button_sample(key, true, now + 50) == KEY_NONE);
    assert(key->down && key->preview == KEY_NONE);
}

static void release(button_t *key, int64_t now, key_action_t expected)
{
    assert(button_sample(key, false, now) == KEY_NONE);
    assert(button_sample(key, false, now + 49) == KEY_NONE);
    assert(key->down);
    assert(button_sample(key, false, now + 50) == expected);
    assert(!key->down && key->preview == KEY_NONE);
    assert(button_sample(key, false, now + 100) == KEY_NONE);
    assert(button_sample(key, false, now + 500) == KEY_NONE);
}

static void check_thresholds(void)
{
    static const struct {
        int64_t ms;
        key_action_t action;
    } cases[] = {
        {50, KEY_NONE}, {99, KEY_NONE}, {100, KEY_TAP}, {101, KEY_TAP},
        {1499, KEY_TAP}, {1500, KEY_TAP}, {1501, KEY_NONE},
        {4999, KEY_NONE}, {5000, KEY_LAMP}, {5001, KEY_LAMP},
        {9999, KEY_LAMP}, {10000, KEY_REMOTE}, {10001, KEY_REMOTE},
        {14999, KEY_REMOTE}, {15000, KEY_ZIGBEE}, {15001, KEY_ZIGBEE},
        {19999, KEY_ZIGBEE}, {20000, KEY_CANCEL}, {20001, KEY_CANCEL},
        {INT64_C(4294967296) + 5000, KEY_CANCEL},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        button_t key = {0};
        const int64_t start = INT64_C(4294967296) - 70;
        arm(&key, start - 400);
        press(&key, start);
        // The extra 50 ms needed to confirm release must not change the mode.
        release(&key, start + cases[i].ms, cases[i].action);
    }
}

static void check_held_at_boot(void)
{
    button_t key = {0};
    assert(button_sample(&key, true, 0) == KEY_NONE);
    assert(button_sample(&key, true, 25000) == KEY_NONE);
    assert(button_sample(&key, false, 25100) == KEY_NONE);
    assert(button_sample(&key, false, 25399) == KEY_NONE);
    assert(button_sample(&key, true, 25400) == KEY_NONE);
    assert(button_sample(&key, true, 31400) == KEY_NONE);
    assert(!key.armed && !key.down && key.preview == KEY_NONE);
    arm(&key, 31500);
    press(&key, 31900);
    release(&key, 32100, KEY_TAP);
}

static void check_bounce(void)
{
    button_t key = {0};
    arm(&key, 0);
    assert(button_sample(&key, true, 350) == KEY_NONE);
    assert(button_sample(&key, false, 399) == KEY_NONE);
    assert(button_sample(&key, false, 450) == KEY_NONE);
    assert(!key.down);
    press(&key, 500);
    // A brief opening during a hold must not act or restart the timer.
    assert(button_sample(&key, false, 750) == KEY_NONE);
    assert(button_sample(&key, false, 798) == KEY_NONE);
    assert(button_sample(&key, true, 799) == KEY_NONE);
    assert(button_sample(&key, true, 5500) == KEY_NONE);
    assert(key.preview == KEY_LAMP);
    release(&key, 5501, KEY_LAMP);
    press(&key, 6100);
    release(&key, 6200, KEY_TAP);
}

static void check_preview(void)
{
    button_t key = {0};
    const int64_t start = INT64_C(5000000000);
    arm(&key, start - 400);
    press(&key, start);
    for (int ms = 51; ms <= 21000; ++ms) {
        key_action_t stage = ms < 5000 ? KEY_NONE : ms < 10000 ? KEY_LAMP :
                             ms < 15000 ? KEY_REMOTE : ms < 20000 ? KEY_ZIGBEE : KEY_CANCEL;
        assert(button_sample(&key, true, start + ms) == KEY_NONE);
        assert(key.preview == stage);
    }
    release(&key, start + 21001, KEY_CANCEL);
}

int main(void)
{
    check_thresholds();
    check_held_at_boot();
    check_bounce();
    check_preview();
    puts("PASS: BOOT debounce, startup lockout, hold thresholds and release actions");
}
