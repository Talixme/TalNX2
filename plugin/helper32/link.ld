OUTPUT_FORMAT("elf32-littlearm")
OUTPUT_ARCH(arm)
PHDRS { code PT_LOAD FLAGS(5); constants PT_LOAD FLAGS(4); data PT_LOAD FLAGS(6); dynamic PT_DYNAMIC; }
SECTIONS
{
    . = 0;
    .text : { KEEP(*(.text.start)) *(.text .text.*) *(.plt) } :code
    . = ALIGN(0x1000);
    .rodata : { *(.rodata .rodata.*) } :constants
    .hash : { *(.hash) } :constants
    .dynsym : { *(.dynsym) } :constants
    .dynstr : { *(.dynstr) } :constants
    .rel.dyn : { *(.rel.dyn) *(.rel.*) } :constants
    . = ALIGN(0x1000);
    .data : { KEEP(*(.data.link)) *(.data .data.*) *(.got.plt) *(.got) } :data
    .dynamic : { *(.dynamic) } :data :dynamic
    . = ALIGN(16);
    g_BssStart = .;
    .bss : { *(.bss .bss.*) *(COMMON) . = ALIGN(16); g_ModuleObject = .; . += 0x400; } :data
    g_BssEnd = .;
    /DISCARD/ : { *(.ARM.*) *(.comment) *(.note*) *(.interp) }
}
