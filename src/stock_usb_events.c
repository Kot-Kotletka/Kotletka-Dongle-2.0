/* Stock USB state callback 0x4950c. Event numbers are SDK 15.2 short enums. */
#include "air_host.h"
#include "app.h"
#include "stock_usb.h"
#include "stock_usb_transport.h"

void stock_usb_event(uint32_t event)
{
    switch (event) {
    case 0: /* SOF, counted but not used for proprietary-radio synchronization */
        ++usb_event_counts[0];
        break;
    case 1:
        ++usb_event_counts[1];
        nrf_log_frontend_std_0(AIR_LOG_INFO, "^^^ APP_USBD_EVT_DRV_RESET");
        if (!app_suspended) {
            app_enter_suspend_state(0);
        }
        air_reports_enabled = 0;
        serialization_schedule_stop();
        break;
    case 2:
        ++usb_event_counts[2];
        nrf_log_frontend_std_0(AIR_LOG_INFO, "^^^ APP_USBD_EVT_DRV_SUSPEND");
        air_reports_enabled = 0;
        app_enter_suspend_state(0);
        serialization_schedule_stop();
        break;
    case 3:
        ++usb_event_counts[3];
        nrf_log_frontend_std_0(AIR_LOG_INFO, "^^^ APP_USBD_EVT_DRV_RESUME");
        if (app_usbd_core_state_get() == 5) {
            app_enter_active_state();
        }
        break;
    case 4:
        nrf_log_frontend_std_0(AIR_LOG_INFO, "^^^ APP_USBD_EVT_DRV_WUREQ");
        break;
    case 8:
        ++usb_event_counts[6];
        nrf_log_frontend_std_0(AIR_LOG_INFO, "^^^ APP_USBD_EVT_POWER_DETECTED");
        if (!nrf_drv_usbd_is_enabled()) {
            app_usbd_enable();
        }
        break;
    case 9:
        ++usb_event_counts[7];
        nrf_log_frontend_std_0(AIR_LOG_INFO, "^^^ APP_USBD_EVT_POWER_REMOVED");
        app_usbd_stop();
        break;
    case 10:
        ++usb_event_counts[8];
        nrf_log_frontend_std_0(AIR_LOG_INFO, "^^^ APP_USBD_EVT_POWER_READY");
        app_usbd_start();
        break;
    case 11:
        nrf_log_frontend_std_0(AIR_LOG_INFO, "^^^ APP_USBD_EVT_INST_APPEND");
        break;
    case 12:
        nrf_log_frontend_std_0(AIR_LOG_INFO, "^^^ APP_USBD_EVT_INST_REMOVE");
        break;
    case 13:
        nrf_log_frontend_std_0(AIR_LOG_INFO, "^^^ APP_USBD_EVT_STARTED");
        usb_started = 1;
        ++usb_event_counts[4];
        break;
    case 14:
        nrf_log_frontend_std_0(AIR_LOG_INFO, "^^^ APP_USBD_EVT_STOPPED");
        ++usb_event_counts[5];
        break;
    case 15: {
        uint32_t state = app_usbd_core_state_get();
        nrf_log_frontend_std_1(AIR_LOG_INFO, "^^^ APP_USBD_EVT_STATE_CHANGED state=%d", state);
        if (app_usbd_core_state_get() == 5 && app_suspended) {
            app_enter_active_state();
        }
        break;
    }
    case 0x81:
        nrf_log_frontend_std_0(AIR_LOG_INFO, "^^^ APP_USBD_EVT_START_REQ");
        break;
    case 0x82:
        nrf_log_frontend_std_0(AIR_LOG_INFO, "^^^ APP_USBD_EVT_STOP_REQ");
        break;
    case 0x83:
        nrf_log_frontend_std_0(AIR_LOG_INFO, "^^^ APP_USBD_EVT_SUSPEND_REQ");
        break;
    case 0x84:
        nrf_log_frontend_std_0(AIR_LOG_INFO, "^^^ APP_USBD_EVT_WAKEUP_REQ");
        break;
    case 0x85:
        nrf_log_frontend_std_0(AIR_LOG_INFO, "^^^ APP_USBD_EVT_SETUP_SETADDRESS");
        break;
    default:
        ++usb_event_counts[9];
        nrf_log_frontend_std_1(AIR_LOG_INFO, "^^^ unknown %d", event);
        break;
    }
}
