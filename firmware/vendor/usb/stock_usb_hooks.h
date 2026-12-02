/* Typed boundary between the Nordic HID class and reconstructed Valve logic. */
#ifndef STOCK_USB_HOOKS_H
#define STOCK_USB_HOOKS_H
#include "app_usbd_hid_generic.h"
ret_code_t stock_hid_sdk_get_report(app_usbd_class_inst_t const *instance,
                                    app_usbd_setup_evt_t const *event);
#endif
