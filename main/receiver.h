#pragma once
#include <stdbool.h>

typedef void (*reply_fn)(bool usb, const char *message);
void receiver_init(reply_fn reply);
bool receiver_busy(void);
void receiver_start(bool usb);
void receiver_stop(bool usb);
void receiver_poll(void);
