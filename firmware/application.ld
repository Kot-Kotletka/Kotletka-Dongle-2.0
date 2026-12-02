/* CAT application only. Legacy settings, WCF2 and recovery journal are NOT payload. */
OUTPUT_FORMAT("elf32-littlearm")
OUTPUT_ARCH(arm)
ENTRY(Reset_Handler)

MEMORY
{
    FLASH (rx) : ORIGIN = 0x00026000, LENGTH = 0x0002d000
    RAM (rwx) : ORIGIN = 0x2001b000, LENGTH = 0x00024ff8
    RETAINED (rw) : ORIGIN = 0x2003fff8, LENGTH = 8
}

SECTIONS
{
    .vectors ORIGIN(FLASH) : { KEEP(*(.isr_vector)) } > FLASH
    .header_helpers ORIGIN(FLASH) + 0x100 :
    {
        __header_helpers_start__ = .;
        KEEP(*(.header_helpers))
        __header_helpers_end__ = .;
    } > FLASH
    .stock_stamp ORIGIN(FLASH) + 0x1e4 : { KEEP(*(.stock_build_stamp)) } > FLASH
    .stamp_helpers ORIGIN(FLASH) + 0x1e8 :
    {
        __stamp_helpers_start__ = .;
        KEEP(*(.stamp_helpers))
        __stamp_helpers_end__ = .;
    } > FLASH
    .text ORIGIN(FLASH) + 0x200 :
    {
        /* Pack by alignment only; no feature or boundary changes. */
        *(SORT_BY_ALIGNMENT(.text*))
        *(SORT_BY_ALIGNMENT(.rodata*))
        . = ALIGN(4);
    } > FLASH
    .ARM.exidx : { *(.ARM.exidx*) } > FLASH
    .sdk_registries :
    {
        . = ALIGN(4);
        __start_log_const_data = .; KEEP(*(SORT(.log_const_data*))) __stop_log_const_data = .;
        __start_log_backends = .; KEEP(*(.log_backends)) __stop_log_backends = .;
        __start_nrf_balloc = .; KEEP(*(.nrf_balloc)) __stop_nrf_balloc = .;
        __start_nrf_queue = .; KEEP(*(.nrf_queue)) __stop_nrf_queue = .;
        __start_cli_command = .; KEEP(*(.cli_command)) __stop_cli_command = .;
        __start_sdh_req_observers = .; KEEP(*(SORT(.sdh_req_observers*))) __stop_sdh_req_observers = .;
        __start_sdh_state_observers = .; KEEP(*(SORT(.sdh_state_observers*))) __stop_sdh_state_observers = .;
        __start_sdh_stack_observers = .; KEEP(*(SORT(.sdh_stack_observers*))) __stop_sdh_stack_observers = .;
        __start_sdh_ble_observers = .; KEEP(*(SORT(.sdh_ble_observers*))) __stop_sdh_ble_observers = .;
        __start_sdh_soc_observers = .; KEEP(*(SORT(.sdh_soc_observers*))) __stop_sdh_soc_observers = .;
    } > FLASH
    .crypto_backends :
    {
        __start_crypto_data = .;
        KEEP(*(crypto_data))
        __stop_crypto_data = .;
    } > FLASH
    .data :
    {
        . = ALIGN(4);
        __data_start__ = .;
        *(.data*)
        __start_log_dynamic_data = .; KEEP(*(.log_dynamic_data*))
        KEEP(*(.log_filter_data*))
        __start_fs_data = .; KEEP(*(.fs_data)) __stop_fs_data = .;
        . = ALIGN(4);
        __ramfunc_start__ = .;
        *(.ramfunc*)
        __ramfunc_end__ = .;
        . = ALIGN(4);
        __data_end__ = .;
    } > RAM AT> FLASH
    __data_load__ = LOADADDR(.data);
    .bss (NOLOAD) :
    {
        . = ALIGN(4);
        __bss_start__ = .;
        __start_cli_sorted_cmd_ptrs = .; KEEP(*(.cli_sorted_cmd_ptrs)) __stop_cli_sorted_cmd_ptrs = .;
        *(.bss*) *(COMMON)
        . = ALIGN(4);
        __bss_end__ = .;
    } > RAM
    .retained (NOLOAD) : { KEEP(*(.retained.dtm)) } > RETAINED
    __StackTop = ORIGIN(RETAINED);
    __StackLimit = __StackTop - 0x8000;
    __HeapBase = __bss_end__;
    __HeapLimit = __StackLimit;
    /DISCARD/ : { *(.comment) *(.note*) }
}

ASSERT(SIZEOF(.vectors) == 0x100, "Expected the stock 64-vector prefix")
ASSERT(SIZEOF(.stock_stamp) == 4, "Missing stock application build stamp")
ASSERT(__header_helpers_end__ <= ORIGIN(FLASH) + 0x1e4, "Header helpers overlap fixed stock stamp")
ASSERT(__stamp_helpers_end__ <= ORIGIN(FLASH) + 0x200, "Stamp helpers overlap normal text")
ASSERT(SIZEOF(.retained) == 8, "DTM retained marker must remain two words")
ASSERT(SIZEOF(.crypto_backends) == 0, "Stock has no automatic crypto backend initialization")
ASSERT((__stop_cli_command - __start_cli_command) / 8 ==
       (__stop_cli_sorted_cmd_ptrs - __start_cli_sorted_cmd_ptrs) / 4, "CLI index/table size mismatch")
ASSERT(__bss_end__ <= __StackLimit, "Application RAM overlaps stack")
ASSERT(LOADADDR(.data) + SIZEOF(.data) <= 0x00053000, "Image overlaps legacy settings, WCF2 or recovery journal")
