ENTRY(mvpu_vm_main)
SECTIONS {
    . = 0x00004140;
    .text : {
        *(.text.entry)
        *(.text .text.*)
        *(.rodata .rodata.* .srodata .srodata.*)
    }
    /DISCARD/ : {
        *(.comment)
        *(.eh_frame*)
        *(.riscv.attributes)
        *(.note*)
    }
}
