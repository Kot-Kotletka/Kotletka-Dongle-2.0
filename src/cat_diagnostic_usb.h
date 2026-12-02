#ifndef CAT_DIAGNOSTIC_USB_H
#define CAT_DIAGNOSTIC_USB_H
#include <stdbool.h>
#include <stdint.h>
#define CAT_DIAGNOSTIC_REPORT_ID 0xfcu
#define CAT_USB_REPORT_DESCRIPTOR_SIZE (1467u+11u)
bool cat_diagnostic_usb_set(const uint8_t *data);
bool cat_diagnostic_usb_get(const uint8_t **data,uint8_t *length);
#endif
