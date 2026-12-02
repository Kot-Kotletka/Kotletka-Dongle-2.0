/* Stock feature SET 0x3db60 and GET 0x3d74c, including the asynchronous
 * tracker request/reply state machine. USB transport integration is separate.
 * This is a faithful reconstruction, not validation-hardening: several stock
 * commands deliberately accept odd lengths. USB-BOUNDS-001 is the exception:
 * data[] has 64 bytes, and no length byte may make a command read past them.
 */
#include "air_host.h"
#include "stock_usb.h"
#include "cat_runtime.h"
#include "cat_keys.h"
#include "cat_control.h"
#include "cat_diagnostic_usb.h"

#define DEBUG_FEATURES 0x08u
#define DEBUG_SET 0x20u

/* Candidate-only cold management codegen. Normal input streaming and all
 * RADIO/ACK/timer code remain compiled with their original flags. */
#pragma GCC optimize ("Oz")

uint32_t wm_stock_hid_report_parser(uint32_t report_id, uint32_t interface,
                                   const uint8_t *data)
{
    (void)interface;
    air_reports_enabled = 1;
    if (report_id == CAT_DIAGNOSTIC_REPORT_ID && cat_runtime_active())
        return cat_diagnostic_usb_set(data) ? STOCK_FEATURE_COMPLETE : STOCK_FEATURE_WAIT;
    if (air_debug_flags & DEBUG_SET) {
        nrf_log_frontend_std_1(AIR_LOG_INFO, "=== hid_set_feature_report:report_id=%d", report_id);
    }
    if (report_id != 0xff) {
        uint32_t length = 64;
        gfr_report_id = 0;
        gfr_state = 0xff;
        switch (report_id) {
        case 5: length = 53; break;
        case 10: case 11: length = 4; break;
        case 16: length = 9; break;
        default: break;
        }
        if (!air_host_device_connected(0)) {
            return STOCK_FEATURE_WAIT;
        }
        return air_host_send(2, data, length) ? STOCK_FEATURE_COMPLETE : STOCK_FEATURE_WAIT;
    }

    if (cat_runtime_active() && cat_control_owns(data[1])) {
        usb_feature_command = data[1];
        return cat_control_set(data[1], data+3, data[2]) ? STOCK_FEATURE_COMPLETE : STOCK_FEATURE_WAIT;
    }
    uint32_t length = (uint8_t)(data[2] + 2u);
    const uint8_t *command = data + 1;
    if (length > 63) { /* USB-BOUNDS-001: command starts at data[1] */
        nrf_log_frontend_std_1(0x000d0001u, "len>64: %d", length);
        length = 63;
    }
    usb_feature_command = command[0];
    if ((command[0] == 0xad || command[0] == 0xaf || command[0] == 0x86 || command[0] == 0xb0) &&
        !cat_runtime_keys_writable()) return STOCK_FEATURE_WAIT;
    switch (command[0]) {
    case 0x90:
        if (!cat_runtime_maintenance_ready() || cat_control_pending()) return STOCK_FEATURE_WAIT;
        if (command[1] != 4 || memcmp(command + 2, usb_boot_request_key, 4) != 0) {
            return STOCK_FEATURE_WAIT;
        }
        bootloader_enter();
        break;
    case 0xad:
        if (command[1] == 3) {
            uint16_t timeout = (uint16_t)command[3] | ((uint16_t)command[4] << 8);
            air_pairing_schedule(command[2] != 0, timeout);
        }
        break;
    case 0x86: case 0xaf:
        if (command[1] != 4 || memcmp(command + 2, usb_pairing_erase_key, 4) != 0) {
            return STOCK_FEATURE_WAIT;
        }
        if (command[0] == 0x86) {
            air_host_factory_reset_pending = 1;
        }
        air_host_stop();
        if (!cat_keys_clear()) return STOCK_FEATURE_WAIT;
        air_host_start();
        break;
    case 0xb0: {
        if (command[1] != 24) {
            return STOCK_FEATURE_WAIT;
        }
        air_pairing_store_write(command + 2, command + 10);
        const uint8_t *key = air_pairing_store_find(command + 2);
        if (key == NULL || memcmp(key, command + 10, 16) != 0) {
            return STOCK_FEATURE_WAIT;
        }
        break;
    }
    case 0xb5:
        if (!cat_runtime_keys_writable()) return STOCK_FEATURE_WAIT;
        if (command[1] != 1) {
            return STOCK_FEATURE_WAIT;
        }
        if (command[2] == 0) {
            nrf_log_frontend_std_0(AIR_LOG_INFO, "RADIO_SET_MODE: SZ STOP REQUESTED");
            serialization_schedule_stop();
        } else if (command[2] == 1) {
            nrf_log_frontend_std_0(AIR_LOG_INFO, "RADIO_SET_MODE: SZ START REQUESTED");
            serialization_schedule_start();
        } else {
            return STOCK_FEATURE_WAIT;
        }
        break;
    case 0xb1:
        if (command[1] != 2) {
            return STOCK_FEATURE_WAIT;
        }
        radio_set_parameter(command[2], command[3]);
        break;
    case 0x82: case 0x83: case 0x84:
    case 0x89: case 0x8a: case 0x8b: case 0x8c:
        if (!air_host_device_connected(0) || gfr_reply_state == 0) {
            break;
        }
        if (command[0] == gfr_report_id && gfr_state == 0) {
            gfr_ticks_left = 0x42;
        } else if (air_host_send(2, command, length)) {
            gfr_ticks_left = 0x42;
            gfr_report_id = command[0];
            gfr_state = 0;
            if (gfr_reply_state == 0) {
                gfr_reply_state = 0xff;
            }
        }
        return STOCK_FEATURE_WAIT;
    case 0x8f:
        if (air_host_device_connected(0)) {
            (void)air_host_send(2, command, length);
        }
        break;
    case 0x96: case 0xa1:
        break;
    case 0x9b:
        if (!cat_runtime_maintenance_ready() || cat_control_pending()) return STOCK_FEATURE_WAIT;
        if (data[2] == 3 && data[3] == 'D') {
            if (data[4] == 'T' && data[5] == 'M') {
                air_host_stop();
                dtm_reset_request();
            }
        } else if (data[2] == 3 && data[3] == 'E') {
            if (data[4] == 'M' && data[5] == 'C') {
                air_host_stop();
                emc_reset_request();
            }
        } else if (data[2] >= 3 && data[2] <= 61 && /* USB-BOUNDS-001 */
                   data[3] == 'C' && data[4] == 'L' && data[5] == 'I') {
            (void)cli_command_write(data + 6, (uint32_t)data[2] - 3u);
        }
        break;
    default:
        if (air_host_device_connected(0) && !air_host_send(2, command, length)) {
            return STOCK_FEATURE_WAIT;
        }
        break;
    }
    return STOCK_FEATURE_COMPLETE;
}

uint32_t usb_feature_get(uint32_t report_id, uint32_t interface,
                         const uint8_t **data, uint8_t *length)
{
    (void)interface;
    if (report_id == CAT_DIAGNOSTIC_REPORT_ID && cat_runtime_active())
        return cat_diagnostic_usb_get(data,length) ? STOCK_FEATURE_DATA : STOCK_FEATURE_WAIT;
    ++gfr_get_calls;
    air_reports_enabled = 1;
    uint32_t debug = air_debug_flags;
    if (report_id == 0xff && cat_runtime_active() && cat_control_owns(usb_feature_command))
        return cat_control_get(usb_feature_command, data, length) ? STOCK_FEATURE_DATA : STOCK_FEATURE_WAIT;
    if (report_id == 0xff) {
        gfr_state = 0xff;
        gfr_report_id = 0;
        if (gfr_reply_state == 0 && usb_feature_buffer[0] == 0xff) {
            if (debug & DEBUG_FEATURES) {
                nrf_log_frontend_std_1(AIR_LOG_INFO, "GFR 0xFF live report from device: %d, DATA", 0);
            }
            gfr_reply_state = 0xff;
            *data = usb_feature_buffer;
            *length = 64;
            return STOCK_FEATURE_DATA;
        }
        __aeabi_memclr4(usb_feature_buffer, 64);
        usb_feature_buffer[0] = 0xff;
        usb_feature_buffer[1] = usb_feature_command;
        switch (usb_feature_command) {
        case 0x91: case 0x92: case 0x93: case 0x95: case 0x98: case 0x99:
            if (debug & DEBUG_FEATURES) {
                nrf_log_frontend_std_0(AIR_LOG_INFO, "GFR 0xFF fw update, DATA");
            }
            usb_feature_buffer[1] = 0x94;
            usb_feature_buffer[2] = 2;
            usb_feature_buffer[3] = 2;
            usb_feature_buffer[4] = 0;
            break;
        case 0x94: case 0x97:
            if (debug & DEBUG_FEATURES) {
                nrf_log_frontend_std_0(AIR_LOG_INFO, "GFR 0xFF fw update radio or ack, DATA");
            }
            usb_feature_buffer[1] = 0x94;
            usb_feature_buffer[2] = 2;
            usb_feature_buffer[3] = usb_feature_buffer[4] = 0;
            break;
        case 0xb6:
            if (debug & DEBUG_FEATURES) {
                nrf_log_frontend_std_0(AIR_LOG_INFO, "GFR 0xFF ID_RADIO_GET_MODE, DATA");
            }
            usb_feature_buffer[1] = 0xb6;
            usb_feature_buffer[2] = 1;
            usb_feature_buffer[3] = serialization_is_running();
            break;
        case 0xa1: {
            if (debug & DEBUG_FEATURES) {
                nrf_log_frontend_std_0(AIR_LOG_INFO, "GFR 0xFF ID_GET_DEVICE_INFO, DATA");
            }
            usb_feature_buffer[1] = 0xa1;
            usb_feature_buffer[2] = 34;
            uint32_t valid = stock_image_stamp_valid();
            uint32_t stamp = firmware_build_time;
            if (!valid) {
                --stamp;
            }
            for (uint32_t i = 0; i < 4; ++i) {
                usb_feature_buffer[3 + i] = stamp >> ((3u - i) * 8u);
            }
            /* Stock reads every other byte here, despite the serial builder
             * using ASCII. Preserve it pending explicit scope change. */
            for (uint32_t i = 0; i < 10; ++i) {
                usb_feature_buffer[7 + i] = usb_identity_text[2 + i * 2];
            }
            break;
        }
        case 0x9b:
            if (debug & DEBUG_FEATURES) {
                nrf_log_frontend_std_0(AIR_LOG_INFO, "GFR 0xFF ID_RADIO_ENABLE_TEST_MODE, DATA");
            }
            usb_feature_buffer[1] = 0x9b;
            usb_feature_buffer[2] = cli_response_read(usb_feature_buffer + 3, 60);
            break;
        default:
            if (debug & DEBUG_FEATURES) {
                nrf_log_frontend_std_1(AIR_LOG_INFO, "GFR 0xFF unhandled LSFT: %d, DATA", usb_feature_command);
            }
            break;
        }
        *data = usb_feature_buffer;
        *length = 63;
        return STOCK_FEATURE_DATA;
    }
    if (gfr_reply_state == 0 && gfr_report_id == report_id) {
        if (debug & DEBUG_FEATURES) {
            nrf_log_frontend_std_2(AIR_LOG_INFO, "GFR %x live report from device: %d, DATA", report_id, 0);
        }
        gfr_reply_state = gfr_state = 0xff;
        gfr_report_id = 0;
        *data = usb_feature_buffer;
        *length = 64;
        return STOCK_FEATURE_DATA;
    }
    if (!air_host_device_connected(0)) {
        if (gfr_get_calls != gfr_last_no_device_call + 1 && (air_debug_flags & DEBUG_FEATURES)) {
            nrf_log_frontend_std_1(AIR_LOG_INFO, "GFR %d device not connected, STALL", report_id);
        }
        gfr_last_no_device_call = gfr_get_calls;
        gfr_state = 0xff;
        gfr_report_id = 0;
        return STOCK_FEATURE_WAIT;
    }
    if (gfr_report_id == report_id && gfr_state == 0) {
        if (gfr_get_calls != gfr_last_wait_call + 1 && (air_debug_flags & DEBUG_FEATURES)) {
            nrf_log_frontend_std_2(AIR_LOG_INFO, "GFR rid: %d device: %d dup, STALL", report_id, 0);
        }
        gfr_last_wait_call = gfr_get_calls;
        return STOCK_FEATURE_WAIT;
    }
    if (air_debug_flags & DEBUG_FEATURES) {
        nrf_log_frontend_std_1(AIR_LOG_INFO, "GFR %d send over air, STALL", report_id);
    }
    uint8_t request = report_id;
    if (air_host_send(2, &request, 1)) {
        gfr_ticks_left = 0x42;
        gfr_report_id = report_id;
        gfr_state = 0;
        if (gfr_reply_state == 0) {
            gfr_reply_state = 0xff;
        }
    }
    return STOCK_FEATURE_WAIT;
}
