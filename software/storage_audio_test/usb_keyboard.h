#ifndef USB_KEYBOARD_H
#define USB_KEYBOARD_H

#include <stdint.h>

#define USB_KEYBOARD_MAX_KEYS 6u

typedef struct {
    uint8_t modifiers;
    uint8_t keycodes[USB_KEYBOARD_MAX_KEYS];
} usb_keyboard_report_t;

#ifdef __cplusplus
extern "C" {
#endif

int usb_keyboard_init(void);
int usb_keyboard_poll(uint8_t *first_keycode);
int usb_keyboard_poll_playback(uint8_t *first_keycode);
int usb_keyboard_poll_report(usb_keyboard_report_t *report);
int usb_keyboard_poll_report_playback(usb_keyboard_report_t *report);
const char *usb_keyboard_last_error(void);

#ifdef __cplusplus
}
#endif

#endif
