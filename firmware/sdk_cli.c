/* Valve's polling RTT and HID CLI transports (not the SDK timer-driven RTT
 * transport). Original interface objects: 0x4afdc / 0x4b020. */
#include "nrf.h"
#include "nrf_cli.h"
#include "nrf_ringbuf.h"
#include "nrf_log.h"
#include "app_error.h"
#include "SEGGER_RTT.h"

typedef struct {
    nrf_cli_transport_handler_t handler;
    void *context;
    bool timer_created;
} cli_transport_state_t;
typedef struct {
    nrf_cli_transport_t transport;
    cli_transport_state_t *state;
    const void *unused_timer;
} cli_transport_instance_t;

NRF_RINGBUF_DEF(stock_cli_input, 64);
NRF_RINGBUF_DEF(stock_cli_output, 4096);
static cli_transport_state_t hid_state, rtt_state;
static bool rtt_enabled;
static const nrf_cli_transport_t *rtt_instance;
uint32_t stock_cli_reset_reason;

static ret_code_t hid_init(const nrf_cli_transport_t *t, const void *config,
                          nrf_cli_transport_handler_t handler, void *context)
{
    (void)config;
    cli_transport_state_t *s = ((const cli_transport_instance_t *)t)->state;
    s->handler = handler;
    s->context = context;
    nrf_ringbuf_init(&stock_cli_input);
    nrf_ringbuf_init(&stock_cli_output);
    return 0;
}
static ret_code_t hid_enable(const nrf_cli_transport_t *t, bool blocking)
{ (void)t; (void)blocking; return 0; } /* stock 0x36bb4 */
static ret_code_t hid_uninit(const nrf_cli_transport_t *t)
{ (void)t; return 0; } /* stock 0x36c4c */
static ret_code_t hid_read(const nrf_cli_transport_t *t, void *data, size_t length, size_t *count)
{
    (void)t;
    if (!count) { assert_nrf_callback(0x36, (const uint8_t *)"CLI\\gd_cli_mem.c"); }
    *count = nrf_ringbuf_cpy_get(&stock_cli_input, data, &length) ? 0 : length;
    return 0;
}
static ret_code_t hid_write(const nrf_cli_transport_t *t, const void *data, size_t length, size_t *count)
{
    (void)t;
    if (!count) { assert_nrf_callback(0x53, (const uint8_t *)"CLI\\gd_cli_mem.c"); }
    size_t actual = length;
    if (nrf_ringbuf_cpy_put(&stock_cli_output, data, &actual) || actual != length) {
        NRF_LOG_ERROR("cli_mem_write buffer overflow");
    }
    *count = length; /* Stock consumes the request even if the ring was full. */
    return 0;
}
static ret_code_t rtt_init(const nrf_cli_transport_t *t, const void *config,
                          nrf_cli_transport_handler_t handler, void *context)
{
    (void)config;
    cli_transport_state_t *s = ((const cli_transport_instance_t *)t)->state;
    s->handler = handler;
    s->context = context;
    s->timer_created = false;
    rtt_instance = t;
    rtt_enabled = false;
    return 0;
}
static ret_code_t rtt_enable(const nrf_cli_transport_t *t, bool blocking)
{ (void)t; (void)blocking; rtt_enabled = true; return 0; }
static ret_code_t rtt_uninit(const nrf_cli_transport_t *t)
{ (void)t; rtt_enabled = false; rtt_instance = NULL; return 0; }
static ret_code_t rtt_read(const nrf_cli_transport_t *t, void *data, size_t length, size_t *count)
{
    (void)t;
    if (!count) { assert_nrf_callback(0x72, (const uint8_t *)"port\\gd_cli_rtt.c"); }
    *count = SEGGER_RTT_Read(0, data, length);
    return 0;
}
static ret_code_t rtt_write(const nrf_cli_transport_t *t, const void *data, size_t length, size_t *count)
{
    (void)t;
    if (!count) { assert_nrf_callback(0x80, (const uint8_t *)"port\\gd_cli_rtt.c"); }
    size_t written = 0;
    if (CoreDebug->DHCSR & CoreDebug_DHCSR_C_DEBUGEN_Msk) {
        do {
            unsigned done = SEGGER_RTT_Write(0, (const uint8_t *)data + written, length);
            if (!done) { break; }
            written += done;
            length -= done;
        } while (length);
    }
    *count = written ? written : length;
    return 0;
}

static const nrf_cli_transport_api_t hid_api = {hid_init, hid_uninit, hid_enable, hid_write, hid_read};
static const nrf_cli_transport_api_t rtt_api = {rtt_init, rtt_uninit, rtt_enable, rtt_write, rtt_read};
static const cli_transport_instance_t hid_transport = {{&hid_api}, &hid_state, NULL};
static const cli_transport_instance_t rtt_transport = {{&rtt_api}, &rtt_state, NULL};
NRF_CLI_DEF(stock_cli_rtt, "", &rtt_transport.transport, '\n', 0);
NRF_CLI_DEF(stock_cli_hid, "", &hid_transport.transport, '\n', 0);
STATIC_ASSERT(sizeof(nrf_cli_ctx_t) == 0x1ac);
STATIC_ASSERT(sizeof(nrf_cli_t) == 28);

void cli_init(void)
{
    uint32_t error = nrf_cli_init(&stock_cli_rtt, NULL, true, true, NRF_LOG_SEVERITY_INFO);
    if (error) { app_error_handler(error, 0x4a, (const uint8_t *)"CLI\\cli.c"); }
    error = nrf_cli_init(&stock_cli_hid, NULL, false, false, NRF_LOG_SEVERITY_INFO);
    if (error) { app_error_handler(error, 0x4d, (const uint8_t *)"CLI\\cli.c"); }
}
void cli_start(void)
{
    uint32_t error = nrf_cli_start(&stock_cli_rtt);
    if (error) { app_error_handler(error, 0x39, (const uint8_t *)"CLI\\cli.c"); }
    error = nrf_cli_start(&stock_cli_hid);
    if (error) { app_error_handler(error, 0x3c, (const uint8_t *)"CLI\\cli.c"); }
}
void cli_process(void)
{ nrf_cli_process(&stock_cli_rtt); nrf_cli_process(&stock_cli_hid); }
void cli_process_rtt(void)
{ nrf_cli_process(&stock_cli_rtt); }
void cli_set_reset_reason(uint32_t reason)
{ stock_cli_reset_reason = reason; }
uint32_t cli_response_read(uint8_t *data, uint32_t capacity)
{ size_t size = capacity; return nrf_ringbuf_cpy_get(&stock_cli_output, data, &size) ? 0 : size; }
uint32_t cli_command_write(const uint8_t *data, uint32_t length)
{ size_t size = length; return nrf_ringbuf_cpy_put(&stock_cli_input, data, &size); }
