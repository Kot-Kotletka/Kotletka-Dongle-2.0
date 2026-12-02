OUTPUT_FORMAT("elf32-littlearm")
OUTPUT_ARCH(arm)
ENTRY(cat_flash_service)
MEMORY {
    CODE (rx) : ORIGIN = 0x100000, LENGTH = 0x10000
    RAM (rwx) : ORIGIN = 0x20010000, LENGTH = 0x10000
}
SECTIONS {
    .text : { *(.text*) *(.rodata*) } > CODE
    .data : { *(.data*) *(.ramfunc*) } > RAM
    .bss (NOLOAD) : { *(.bss*) *(COMMON) } > RAM
    /DISCARD/ : { *(.ARM.exidx*) *(.ARM.attributes) *(.comment) *(.note*) }
}
