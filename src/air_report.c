/*
 * Dongle: reports of the device on their way from the radio to USB.
 *
 * Source: temp_app_stamped.bin (stock Valve dongle firmware)
 *   air_report_push            0x2AE6C
 *   air_report_send            0x2B2EC (body at 0x2B1B4)
 *   usb_hid_report_buffer_get  0x3C1C4
 *   usb_hid_report_send        0x3C1F0
 *   usb_hid_in_queue_is_empty  0x48CAC
 * All names in this file are invented.
 * Readiness: compiles; checked by emulation against the original
 * (Watchman Stock Firmware, tests/test_stock.py).
 *
 * air_report_push runs in the event interrupt of nrf_esb (SWI1, priority 3), once
 * for every new report packet.  air_report_send runs in the main loop.  Between
 * them is a ring of four places, of which three can be used.  Nothing is locked:
 * the interrupt alone moves air_report_write, and it does so after the place is
 * filled; the main loop alone moves air_report_read.
 *
 * When the ring is full, the new report is thrown away and only
 * air_count_report_fill[3] tells.  The PC sees a gap in the device's own packet
 * counter, exactly as if the packet had been lost on the air.
 */
#include "air_host.h"
#include "nrf_esb_valve.h"

#define REPORT_TIME_PERIOD 55225u /* the same number as in air_tick_timers */
#define AIR_DEBUG_USB_ERRORS 0x20u


/*
 * Keep the report that is in air_rx_packet.
 *
 * The first data byte of a report is the device's time.  When it wraps, the upper
 * byte kept by the dongle goes up; report_time_phase makes the tick do the same
 * while no packets come (air_tick_timers).
 */
void air_report_push(uint32_t device)
{
    uint8_t next = (uint8_t)((air_report_write + 1u) & (AIR_REPORT_RING_SIZE - 1u));
    uint8_t time_low = air_rx_packet.data[0];

    (void)device; /* the caller passes the pipe number minus 2; nothing uses it */

    if (time_low < report_time_low) {
        report_time_high++;
    }
    report_time_low = time_low;
    report_time_phase = REPORT_TIME_PERIOD;

    air_count_report_fill[(air_report_write - air_report_read) & (AIR_REPORT_RING_SIZE - 1u)]++;

    if (next != air_report_read) {
        air_report_t *report = &air_report_ring[air_report_write];

        report->time_high = report_time_high;
        report->length = air_rx_packet.length;
        __aeabi_memcpy(report->data, air_rx_packet.data, AIR_REPORT_DATA_SIZE);
        air_report_write = next;
    }
}

/*
 * One pass of the main loop: hand to USB what has gathered, two reports at most.
 *
 * Nothing is sent while the USB stack still holds the previous report, so reports
 * leave at the pace of the PC's polling of the interrupt endpoint.
 */
void air_report_send(void)
{
    uint8_t *report;
    uint8_t count;

    if (!air_reports_enabled) {
        air_report_read = air_report_write;
        return;
    }
    if (air_report_read == air_report_write && air_report_status == 0) {
        return;
    }
    report = usb_hid_report_buffer_get();
    usb_hid_report = report;
    if (report == NULL) {
        return;
    }

    if (air_report_status != 0) {
        report[0] = USB_REPORT_STATUS;
        report[1] = air_report_status;
        usb_hid_report_size = 2;
        usb_hid_report_send(usb_hid_report, 2);
        air_report_status = 0;
        return;
    }

    for (count = 0; air_report_read != air_report_write && count < 2; count++) {
        __aeabi_memcpy(report + 1 + count * sizeof(air_report_t), &air_report_ring[air_report_read],
                       sizeof(air_report_t));
        air_report_read = (uint8_t)((air_report_read + 1u) & (AIR_REPORT_RING_SIZE - 1u));
    }
    air_count_report_passes++;

    if (count == 1) {
        report[0] = USB_REPORT_ONE;
        usb_hid_report_size = 1 + sizeof(air_report_t);
        usb_hid_report_send(usb_hid_report, 1 + sizeof(air_report_t));
        air_count_report_one++;
    } else if (count == 2) {
        report[0] = USB_REPORT_TWO;
        usb_hid_report_size = 1 + 2 * sizeof(air_report_t);
        usb_hid_report_send(usb_hid_report, 1 + 2 * sizeof(air_report_t));
        air_count_report_two++;
    }
}

/*
 * A buffer for the next report, or NULL while the previous report has not left.
 * There are two buffers, used in turn: the USB stack keeps a pointer to the one it
 * is sending.
 */
uint8_t *usb_hid_report_buffer_get(void)
{
    if (!usb_hid_in_queue_is_empty()) {
        return NULL;
    }
    usb_hid_report_toggle = usb_hid_report_toggle == 0;
    return usb_hid_report_buffers[usb_hid_report_toggle];
}

void usb_hid_report_send(const uint8_t *report, uint32_t size)
{
    if (app_usbd_hid_generic_in_report_set(usb_hid_generic, report, size) != NRF_SUCCESS &&
        (air_debug_flags & AIR_DEBUG_USB_ERRORS)) {
        nrf_log_frontend_std_0(AIR_LOG_INFO, "!!! app_usbd_hid_generic_in_report_set failed");
    }
}

uint32_t usb_hid_in_queue_is_empty(void)
{
    return nrf_queue_is_empty(usb_hid_in_queue);
}
