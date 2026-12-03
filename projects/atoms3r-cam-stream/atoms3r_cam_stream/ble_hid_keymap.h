// SPDX-License-Identifier: MIT
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* USB HID Keyboard modifier bitmask (HID Usage Tables 1.12, Section 8.3) */
#define BLE_HID_MOD_NONE   0x00
#define BLE_HID_MOD_LCTRL  0x01
#define BLE_HID_MOD_LSHIFT 0x02
#define BLE_HID_MOD_LALT   0x04
#define BLE_HID_MOD_LGUI   0x08

/* Special USB HID Keyboard usage IDs (Usage Page 0x07) */
#define BLE_HID_KEY_NONE      0x00
#define BLE_HID_KEY_A         0x04
#define BLE_HID_KEY_ENTER     0x28
#define BLE_HID_KEY_ESC       0x29
#define BLE_HID_KEY_BACKSPACE 0x2A
#define BLE_HID_KEY_TAB       0x2B
#define BLE_HID_KEY_SPACE     0x2C

typedef struct {
    uint8_t modifier;
    uint8_t keycode;
} ble_hid_key_t;

/* Map a printable ASCII character (0x20..0x7E) using standard US QWERTY layout.
 * Returns true if supported and writes modifier + keycode into *out. */
static inline bool ble_hid_ascii_to_key(uint8_t ch, ble_hid_key_t *out)
{
    if (!out) {
        return false;
    }
    if (ch >= 'a' && ch <= 'z') {
        out->modifier = BLE_HID_MOD_NONE;
        out->keycode = (uint8_t)(0x04 + (ch - 'a'));
        return true;
    }
    if (ch >= 'A' && ch <= 'Z') {
        out->modifier = BLE_HID_MOD_LSHIFT;
        out->keycode = (uint8_t)(0x04 + (ch - 'A'));
        return true;
    }
    if (ch >= '1' && ch <= '9') {
        out->modifier = BLE_HID_MOD_NONE;
        out->keycode = (uint8_t)(0x1E + (ch - '1'));
        return true;
    }
    if (ch == '0') {
        out->modifier = BLE_HID_MOD_NONE;
        out->keycode = 0x27;
        return true;
    }

    switch (ch) {
    case ' ':  out->modifier = BLE_HID_MOD_NONE;   out->keycode = 0x2C; return true;
    case '!':  out->modifier = BLE_HID_MOD_LSHIFT; out->keycode = 0x1E; return true;
    case '@':  out->modifier = BLE_HID_MOD_LSHIFT; out->keycode = 0x1F; return true;
    case '#':  out->modifier = BLE_HID_MOD_LSHIFT; out->keycode = 0x20; return true;
    case '$':  out->modifier = BLE_HID_MOD_LSHIFT; out->keycode = 0x21; return true;
    case '%':  out->modifier = BLE_HID_MOD_LSHIFT; out->keycode = 0x22; return true;
    case '^':  out->modifier = BLE_HID_MOD_LSHIFT; out->keycode = 0x23; return true;
    case '&':  out->modifier = BLE_HID_MOD_LSHIFT; out->keycode = 0x24; return true;
    case '*':  out->modifier = BLE_HID_MOD_LSHIFT; out->keycode = 0x25; return true;
    case '(':  out->modifier = BLE_HID_MOD_LSHIFT; out->keycode = 0x26; return true;
    case ')':  out->modifier = BLE_HID_MOD_LSHIFT; out->keycode = 0x27; return true;
    case '-':  out->modifier = BLE_HID_MOD_NONE;   out->keycode = 0x2D; return true;
    case '_':  out->modifier = BLE_HID_MOD_LSHIFT; out->keycode = 0x2D; return true;
    case '=':  out->modifier = BLE_HID_MOD_NONE;   out->keycode = 0x2E; return true;
    case '+':  out->modifier = BLE_HID_MOD_LSHIFT; out->keycode = 0x2E; return true;
    case '[':  out->modifier = BLE_HID_MOD_NONE;   out->keycode = 0x2F; return true;
    case '{':  out->modifier = BLE_HID_MOD_LSHIFT; out->keycode = 0x2F; return true;
    case ']':  out->modifier = BLE_HID_MOD_NONE;   out->keycode = 0x30; return true;
    case '}':  out->modifier = BLE_HID_MOD_LSHIFT; out->keycode = 0x30; return true;
    case '\\': out->modifier = BLE_HID_MOD_NONE;   out->keycode = 0x31; return true;
    case '|':  out->modifier = BLE_HID_MOD_LSHIFT; out->keycode = 0x31; return true;
    case ';':  out->modifier = BLE_HID_MOD_NONE;   out->keycode = 0x33; return true;
    case ':':  out->modifier = BLE_HID_MOD_LSHIFT; out->keycode = 0x33; return true;
    case '\'': out->modifier = BLE_HID_MOD_NONE;   out->keycode = 0x34; return true;
    case '"':  out->modifier = BLE_HID_MOD_LSHIFT; out->keycode = 0x34; return true;
    case '`':  out->modifier = BLE_HID_MOD_NONE;   out->keycode = 0x35; return true;
    case '~':  out->modifier = BLE_HID_MOD_LSHIFT; out->keycode = 0x35; return true;
    case ',':  out->modifier = BLE_HID_MOD_NONE;   out->keycode = 0x36; return true;
    case '<':  out->modifier = BLE_HID_MOD_LSHIFT; out->keycode = 0x36; return true;
    case '.':  out->modifier = BLE_HID_MOD_NONE;   out->keycode = 0x37; return true;
    case '>':  out->modifier = BLE_HID_MOD_LSHIFT; out->keycode = 0x37; return true;
    case '/':  out->modifier = BLE_HID_MOD_NONE;   out->keycode = 0x38; return true;
    case '?':  out->modifier = BLE_HID_MOD_LSHIFT; out->keycode = 0x38; return true;
    default:
        return false;
    }
}

static inline bool ble_hid_validate_password(const char *pwd, size_t max_len)
{
    if (!pwd) {
        return false;
    }
    size_t len = 0;
    ble_hid_key_t key;
    while (pwd[len] != '\0') {
        if (len >= max_len) {
            return false;
        }
        if (!ble_hid_ascii_to_key((uint8_t)pwd[len], &key)) {
            return false;
        }
        len++;
    }
    return len > 0;
}

#ifdef __cplusplus
}
#endif
