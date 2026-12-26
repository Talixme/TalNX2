/* a file for nx2-flow's game loader. addresses count from the page that it puts before the file */
ENTRY(NxhStart)
PHDRS { code PT_LOAD FLAGS(5); constants PT_LOAD FLAGS(4); data PT_LOAD FLAGS(6); dynamic PT_DYNAMIC; }
SECTIONS
{
    . = 0x1000;
    .text : { *(.text .text.*) } :code
    . = ALIGN(0x1000);
    g_Constants = .;
    .rodata : { *(.rodata .rodata.*) } :constants
    .hash : { *(.hash) } :constants
    .dynsym : { *(.dynsym) } :constants
    .dynstr : { *(.dynstr) } :constants
    .rela.dyn : { *(.rela.dyn .rela.plt) } :constants
    . = ALIGN(0x1000);
    g_Data = .;
    .data : { KEEP(*(.data.link)) *(.data .data.*) } :data
    .got : { *(.got.plt) *(.got) } :data
    .dynamic : { *(.dynamic) } :data :dynamic
    . = ALIGN(0x1000);
    g_Bss = .;
    .bss : { *(.bss .bss.*) *(COMMON) } :data
    . = ALIGN(0x1000);
    g_End = .;
    /DISCARD/ : { *(.interp) *(.comment) *(.eh_frame*) *(.note*) }
}
