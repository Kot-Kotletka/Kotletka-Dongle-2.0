#include "cat_runtime.h"
#include "cat_storage.h"
#include "cat_power.h"
#include "cat_sync.h"
#include "cat_keys.h"
#include "cat_flash.h"
#include "cat_fem.h"
#include "cat_radio.h"
#include "cat_diag.h"
#include "cat_rx_window.h"
#include "cat_control.h"
#include "air_host.h"

static uint32_t initialized, radio_allowed, last_storage_state;
static volatile uint32_t sof_count;

bool cat_runtime_active(void) { return initialized != 0; }
uint32_t cat_runtime_sof_count(void) { return sof_count; }
void cat_runtime_usb_sof(void)
{
    if (!initialized) return;
    ++sof_count;
    cat_sync_after_sof();
}

void cat_runtime_boot(void)
{
    initialized = 1;
    radio_allowed = 0;
    cat_storage_open();
    while (cat_storage_status() == CAT_STORAGE_RECOVERING) {
        cat_storage_service();
    }
    /* A damaged journal leaves USB management available, but never permits a
     * partially erased key page to be selected as valid radio identity. */
    radio_allowed = cat_storage_end_boot() && cat_config.error != CAT_CONFIG_UNSUPPORTED_ROLE;
    cat_power_restore_committed();
    cat_sync_reset();
    cat_fem_reset();
    cat_radio_reset();
    cat_diag_reset();
    cat_rx_window_reset();
    cat_control_reset();
    last_storage_state = cat_storage_status();
}

bool cat_runtime_radio_allowed(void)
{
    /* Pre-application/DTM code keeps the stock semantics. In normal main this
     * hook is initialized before USB can invoke air_host_start. */
    return !initialized || (radio_allowed && !cat_keys_error() && !cat_fem_error());
}

bool cat_runtime_keys_writable(void)
{
    return !initialized || (radio_allowed && !cat_keys_error() && !cat_fem_error() && !cat_keys_busy() && !cat_control_pending() &&
                             cat_storage_status() == CAT_STORAGE_IDLE);
}

bool cat_runtime_maintenance_ready(void)
{
    if (!initialized) return true;
    uint32_t state = cat_storage_status();
    return (state == CAT_STORAGE_IDLE || state == CAT_STORAGE_RESET_REQUIRED || state == CAT_STORAGE_ERROR) &&
        (!cat_keys_busy() || cat_keys_error()) && cat_flash_status() != CAT_FLASH_BUSY;
}

void cat_runtime_service(void)
{
    cat_flash_observe();
    cat_storage_service();
    cat_keys_service();
    if ((cat_keys_error() || cat_fem_error()) && air_host_running) air_host_stop();
    uint32_t state = cat_storage_status();
    if (state != last_storage_state &&
        (state == CAT_STORAGE_ERROR || state == CAT_STORAGE_IDLE)) cat_power_restore_committed();
    last_storage_state = state;
    cat_control_service();
}
