/* Stock active/suspend and serialization request flags. */
#include "air_host.h"
#include "app.h"
#include "stock_usb.h"

uint32_t air_host_device_connected(uint32_t device) /* 0x29ae4 */
{
    return air_pipe_crypto[device + AIR_PIPE_FIRST_DEVICE].state & 1u;
}

void app_enter_active_state(void) /* 0x2aa50 */
{
    if (app_suspended) {
        nrf_log_frontend_std_0(AIR_LOG_INFO, "*** app_enter_active_state");
        app_suspended = 0;
        air_host_start();
        app_suspended_radio_on = 0;
    }
}

void app_enter_suspend_state(uint32_t leave_radio_on) /* 0x2aaa4 */
{
    if (app_suspended) {
        nrf_log_frontend_std_0(0x000d0001u, "!!! app_enter_suspend_state while suspended");
        return;
    }
    nrf_log_frontend_std_0(AIR_LOG_INFO, "*** app_enter_suspend_state");
    app_suspended_radio_on = leave_radio_on != 0;
    app_suspended = 1;
    (void)air_host_take_wakeup();
    if (!leave_radio_on) {
        air_host_stop();
    }
}

void air_host_shutdown(void) /* 0x29950 */
{
    air_host_stop();
    air_host_initialized = 0;
}

uint32_t serialization_is_running(void) /* 0x3bfb4 */
{
    return nrf_sdh_is_enabled() && serialization_state[0];
}

void serialization_schedule_start(void) /* 0x3bfd0 */
{
    serialization_state[2] = 1;
    serialization_state[0] = 1;
}

void serialization_schedule_stop(void) /* 0x3c120 */
{
    serialization_state[0] = 0;
    serialization_state[2] = 0;
}

void radio_set_parameter(uint32_t first, uint32_t second) /* 0x2b298: bx lr */
{
    (void)first;
    (void)second;
}

void hal_usb_wakeup(void) /* 0x3c65c: stock only logs, no remote wake */
{
    nrf_log_frontend_std_1(AIR_LOG_INFO, "DUMMY hal_usb_wakeup", 0);
}
